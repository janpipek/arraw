#include "ExportQueue.h"

#include "AppSettings.h"
#include "TimingTrace.h"

#include <Diagnostics.h>
#include <ImageImport.h>
#include <LensResolution.h>
#include <Renderer.h>

#include <exception>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

namespace arraw::app {

namespace {

/// @brief Runs one job, turning a failure into a result.
ExportResult execute(std::uint64_t id, const ExportJob& queued, Renderer& renderer,
                     const LensDatabaseSource& lensDatabase) {
    // The job as it runs; a copy only when it has to be completed from the sidecar.
    std::optional<ExportJob> resolved;
    const ExportJob* effective = &queued;
    const detail::TimingSpan timing("export", id);
    ExportResult result{.id = id,
                        .path = queued.path,
                        .error = {},
                        .warnings = {},
                        .onGpu = false,
                        .fallbackReason = {},
                        .lensNotices = {}};
    // Nothing may escape the thread, or the process terminates.
    try {
        CollectedDiagnostics log;
        if (queued.fromSaved) {
            if (queued.input.empty()) {
                throw std::invalid_argument("No photograph to export");
            }
            const Photo photo = openPhoto(queued.input, log);
            resolved = queued;
            resolved->state = photo.state();
            resolved->decode = decodeOptionsFor(photo, false);
            resolved->document = photo;
            if (resolved->metadata) {
                resolved->metadata->marks = photo.marks();
            }
            effective = &*resolved;
        }
        const ExportJob& job = *effective;
        std::shared_ptr<const ImageBuffer> source = job.source;
        if (!source) {
            if (job.input.empty()) {
                throw std::invalid_argument("No photograph to export");
            }
            // The window's pixels were made with other options: decode as the job says.
            source = std::make_shared<const ImageBuffer>(loadImage(job.input, log, job.decode));
        }
        // The corrections the photograph asks for, resolved here: loading the database may take a
        // second, and this is not the interface thread. The notices say what was left out.
        LensCorrection lens;
        if (job.document && job.document->negative().lens.any()) {
            CollectedDiagnostics lensLog;
            lens = lensCorrectionFor(*job.document, lensDatabase(), lensLog);
            for (const auto& entry : lensLog.entries()) {
                if (entry.severity != Severity::Info) {
                    result.lensNotices.push_back(describe(entry));
                }
            }
        }
        RenderOutcome outcome = renderer.develop(*source, job.state, lens, job.request);
        result.onGpu = outcome.onGpu;
        result.fallbackReason = describeForApp(outcome.problem);
        const ImageBuffer& developed = outcome.image;
        exportImage(developed, job.path, job.options, job.metadata, log);
        for (const auto& entry : log.entries()) {
            result.warnings.push_back(describe(entry));
        }
    } catch (const std::exception& error) {
        result.error = error.what();
    } catch (...) {
        result.error = "Unknown error while exporting";
    }
    return result;
}

} // namespace

ExportQueue::ExportQueue(std::function<void(ExportResult)> onResult, DevicePolicy policy,
                         RenderDeviceFactory factory, LensDatabaseSource lensDatabase,
                         DeviceEnvironment environment)
    : onResult_(std::move(onResult)), policy_(policy), factory_(std::move(factory)),
      environment_(environment),
      lensDatabase_(lensDatabase ? std::move(lensDatabase) : systemLensDatabase()),
      worker_([this](const std::stop_token& stop) { run(stop); }) {}

ExportQueue::~ExportQueue() {
    worker_.request_stop();
    worker_.join();
}

std::uint64_t ExportQueue::enqueue(ExportJob job) {
    std::uint64_t id = 0;
    {
        const std::scoped_lock lock(mutex_);
        id = ++lastId_;
        queue_.push_back(Pending{id, std::move(job)});
    }
    wake_.notify_one();
    return id;
}

std::size_t ExportQueue::cancelQueued() {
    const std::scoped_lock lock(mutex_);
    const std::size_t dropped = queue_.size();
    queue_.clear();
    return dropped;
}

void ExportQueue::run(std::stop_token stop) {
    // The device belongs to this thread: made by the first job, and destroyed
    // when this function returns, before the thread ends.
    Renderer renderer(policy_, factory_, environment_);
    while (true) {
        std::optional<Pending> next;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, stop, [this] { return !queue_.empty(); });
            if (stop.stop_requested()) {
                return; // Queued jobs are dropped.
            }
            next = std::move(queue_.front());
            queue_.pop_front();
        }
        ExportResult result = execute(next->id, next->job, renderer, lensDatabase_);
        // The job's photograph is released with it, before the next wait.
        next.reset();
        try {
            onResult_(std::move(result));
        } catch (...) {
            // The callback's failure is not ours to handle, and must not end the thread.
        }
    }
}

} // namespace arraw::app
