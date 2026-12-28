#include "PasteWriter.h"

#include "SettingsDeletion.h"
#include "ShotModel.h"

#include <Sidecar.h>

#include <QDebug>

#include <exception>
#include <utility>

namespace arraw::app {

PasteWriter::PasteWriter(std::function<void(PasteWriteResult)> onResult)
    : onResult_(std::move(onResult)), thread_([this] { run(); }) {}

PasteWriter::~PasteWriter() {
    {
        const std::scoped_lock lock(mutex_);
        delivering_ = false;
        stopping_ = true;
    }
    wake_.notify_all();
    thread_.join();
}

std::uint64_t PasteWriter::submit(std::vector<std::filesystem::path> photos, PasteJob job) {
    const auto shared = std::make_shared<const PasteJob>(std::move(job));
    std::uint64_t batch = 0;
    {
        const std::scoped_lock lock(mutex_);
        batch = ++batch_;
        for (std::filesystem::path& photo : photos) {
            queue_.push_back({batch, std::move(photo), shared});
        }
    }
    wake_.notify_one();
    return batch;
}

std::size_t PasteWriter::pending() const {
    const std::scoped_lock lock(mutex_);
    return queue_.size() + running_;
}

void PasteWriter::setBeforeWriteHook(std::function<void(const std::filesystem::path&)> hook) {
    const std::scoped_lock lock(mutex_);
    beforeWrite_ = std::move(hook);
}

void PasteWriter::run() {
    for (;;) {
        Request request;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [&] { return !queue_.empty() || stopping_; });
            if (queue_.empty()) {
                return;
            }
            request = std::move(queue_.front());
            queue_.pop_front();
            running_ = 1;
        }
        carryOut(std::move(request));
        const std::scoped_lock lock(mutex_);
        running_ = 0;
    }
}

void PasteWriter::carryOut(Request request) {
    PasteWriteResult result;
    result.batch = request.batch;
    result.photo = request.photo;
    std::function<void(const std::filesystem::path&)> hook;
    {
        const std::scoped_lock lock(mutex_);
        hook = beforeWrite_;
    }
    // Nothing may escape the thread, or the process terminates.
    try {
        if (hook) {
            hook(request.photo);
        }
        const PasteJob& job = *request.job;
        if (job.deletion) {
            result.outcome = SidecarPaste{
                .status = deleteShotSettings(request.photo, *job.deletion) == ShotDeletion::Deleted
                              ? SidecarPasteStatus::Written
                              : SidecarPasteStatus::Unchanged,
                .skipped = {}};
        } else {
            result.outcome =
                pasteToSidecar(request.photo, job.copiedSettings, job.sections, job.lensDatabase);
        }
        if (result.outcome->status == SidecarPasteStatus::Written) {
            try {
                result.stamp = fileStamp(sidecarPath(request.photo));
            } catch (const std::exception&) {
                // No stamp: the watcher will take the write for a change and the window rechecks.
            }
        }
    } catch (const std::exception& error) {
        result.outcome.reset();
        result.error = error.what();
    } catch (...) {
        result.outcome.reset();
        result.error = "unknown error";
    }
    bool deliver = false;
    {
        const std::scoped_lock lock(mutex_);
        deliver = delivering_;
    }
    if (deliver) {
        try {
            onResult_(std::move(result));
        } catch (const std::exception& error) {
            qWarning().noquote() << "A paste result was not delivered:" << error.what();
        } catch (...) {
            qWarning() << "A paste result was not delivered.";
        }
    } else if (!result.error.empty()) {
        qWarning().noquote() << "A paste was not written:"
                             << QString::fromStdString(result.photo.string() + ": " + result.error);
    }
}

} // namespace arraw::app
