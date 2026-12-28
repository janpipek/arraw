#include "ExportQueue.h"

#include "AppSettings.h"
#include "TimingTrace.h"

#include <Renderer.h>

#include <exception>
#include <optional>
#include <stop_token>
#include <utility>

namespace arraw::app {

namespace {

/// @brief Makes the app's result of one file of a job.
ExportResult resultOf(std::uint64_t id, const ExportFileResult& file) {
    return {.id = id,
            .index = file.index,
            .path = file.destination,
            .status = file.status,
            .problem = file.problem,
            .error = file.error,
            .warnings = file.warnings,
            .onGpu = file.onGpu,
            .fallbackReason = describeForApp(file.deviceProblem),
            .lensNotices = file.lensNotices};
}

} // namespace

ExportQueue::ExportQueue(std::function<void(ExportResult)> onResult, DevicePolicy policy,
                         RenderDeviceFactory factory, LensDatabaseSource lensDatabase,
                         DeviceEnvironment environment, ExportProgressCallback onProgress,
                         ExportFinishedCallback onFinished)
    : onResult_(std::move(onResult)), onProgress_(std::move(onProgress)),
      onFinished_(std::move(onFinished)), policy_(policy), factory_(std::move(factory)),
      environment_(environment),
      lensDatabase_(lensDatabase ? std::move(lensDatabase) : systemLensDatabase()),
      worker_([this](const std::stop_token& stop) { run(stop); }) {}

ExportQueue::~ExportQueue() {
    // The worker's stop callback cancels the running job between files.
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
    std::size_t dropped = 0;
    {
        const std::scoped_lock lock(mutex_);
        dropped = queue_.size();
        for (const Pending& pending : queue_) {
            dropped_.push_back(pending.id);
        }
        queue_.clear();
        if (running_ != nullptr) {
            running_->cancel();
        }
    }
    // The worker says they finished: at once when idle, else once the running job has.
    wake_.notify_one();
    return dropped;
}

void ExportQueue::finish(std::uint64_t id) const {
    if (!onFinished_) {
        return;
    }
    try {
        onFinished_(id);
    } catch (...) {
        // The callback's failure is not ours to handle, and must not end the thread.
    }
}

void ExportQueue::finishDropped() {
    std::vector<std::uint64_t> dropped;
    {
        const std::scoped_lock lock(mutex_);
        dropped.swap(dropped_);
    }
    // Outside the lock, so that the callback may use the queue.
    for (const std::uint64_t id : dropped) {
        finish(id);
    }
}

void ExportQueue::run(std::stop_token stop) {
    // The device belongs to this thread: made by the first job, and destroyed
    // when this function returns, before the thread ends.
    Renderer renderer(policy_, factory_, environment_);
    while (true) {
        // The jobs dropped while the last one ran are newer than it, and older than any queued.
        finishDropped();
        // Made before the job is taken, so that a cancellation never falls between the two.
        ProgressChannel cancel;
        std::optional<Pending> next;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, stop, [this] { return !queue_.empty() || !dropped_.empty(); });
            if (stop.stop_requested()) {
                lock.unlock();
                // Queued jobs are dropped silently; those cancelQueued dropped ended before.
                finishDropped();
                return;
            }
            if (queue_.empty()) {
                continue; // Only dropped jobs, which the top of the loop finishes.
            }
            next = std::move(queue_.front());
            queue_.pop_front();
            running_ = &cancel;
        }
        const std::stop_callback stopping(stop, [&cancel] { cancel.cancel(); });
        const std::uint64_t id = next->id;
        const detail::TimingSpan timing("export", id);

        // Whether the destructor left files of the job unexported, after which it does not say
        // it finished.
        bool cutOff = false;
        const auto report = [&](const ExportFileResult& file) {
            // Files the destructor left unexported are dropped, as queued jobs are.
            if (file.status == ExportStatus::Cancelled && stop.stop_requested()) {
                cutOff = true;
                return;
            }
            try {
                onResult_(resultOf(id, file));
            } catch (...) {
                // The callback's failure is not ours to handle, and must not end the thread.
            }
        };
        // Nothing may escape the thread, or the process terminates.
        try {
            if (!next->job.spec) {
                for (std::size_t i = 0; i < next->job.items.size(); ++i) {
                    ExportFileResult failed;
                    failed.index = i;
                    failed.input = next->job.items[i].input;
                    failed.status = ExportStatus::Failed;
                    failed.problem = ExportProblem::Other;
                    failed.error = "No export settings";
                    report(failed);
                }
            } else {
                ExportSpec spec = *next->job.spec;
                if (!spec.lensDatabase) {
                    spec.lensDatabase = lensDatabase_;
                }
                ExportBatchCallbacks callbacks{.onProgress = {}, .onFile = report};
                if (onProgress_) {
                    callbacks.onProgress = [this, id](std::size_t index, std::size_t count,
                                                      const Progress& progress) {
                        onProgress_(id, index, count, progress);
                    };
                }
                (void)runExportBatch(next->job.items, spec, renderer, callbacks,
                                     discardedDiagnostics(), &cancel);
            }
        } catch (...) {
            // runExportBatch throws only what report throws, and report throws nothing; should
            // anything escape, the job ends here and still says so.
        }
        {
            const std::scoped_lock lock(mutex_);
            running_ = nullptr;
        }
        if (!cutOff) {
            finish(id);
        }
        // The job's photographs are released with it, before the next wait.
        next.reset();
    }
}

} // namespace arraw::app
