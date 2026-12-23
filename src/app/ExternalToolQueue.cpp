#include "ExternalToolQueue.h"

#include <algorithm>
#include <exception>
#include <optional>
#include <utility>

namespace arraw::app {

ExternalToolQueue::ExternalToolQueue(ExternalToolResultCallback onResult, DevicePolicy policy,
                                     RenderDeviceFactory factory,
                                     ExternalToolProgressCallback onProgress, DiagnosticLog& log)
    : onResult_(std::move(onResult)), onProgress_(std::move(onProgress)), policy_(policy),
      factory_(std::move(factory)), log_(log),
      worker_([this](const std::stop_token& stop) { run(stop); }) {}

ExternalToolQueue::~ExternalToolQueue() {
    // The worker's stop callback cancels the running run, which ends its step and returns.
    worker_.request_stop();
    worker_.join();
}

std::uint64_t ExternalToolQueue::enqueue(ExternalToolJob job) {
    job.devicePolicy = policy_;
    job.deviceFactory = factory_;
    std::uint64_t id = 0;
    {
        const std::scoped_lock lock(mutex_);
        id = ++lastId_;
        queue_.push_back(Pending{id, std::move(job)});
    }
    wake_.notify_one();
    return id;
}

bool ExternalToolQueue::cancel(std::uint64_t id) {
    {
        const std::scoped_lock lock(mutex_);
        if (running_ != nullptr && runningId_ == id) {
            running_->cancel();
            return true;
        }
        const auto waiting =
            std::ranges::find_if(queue_, [id](const Pending& pending) { return pending.id == id; });
        if (waiting == queue_.end()) {
            return false;
        }
        queue_.erase(waiting);
        dropped_.push_back(id);
    }
    // The worker reports it: at once when idle, else once the running run has ended.
    wake_.notify_one();
    return true;
}

void ExternalToolQueue::report(std::uint64_t id, ExternalToolResult result) const {
    try {
        onResult_(id, std::move(result));
    } catch (...) {
        // The callback's failure is not ours to handle, and must not end the thread.
    }
}

void ExternalToolQueue::reportDropped() {
    std::vector<std::uint64_t> dropped;
    {
        const std::scoped_lock lock(mutex_);
        dropped.swap(dropped_);
    }
    // Outside the lock, so that the callback may use the queue.
    for (const std::uint64_t id : dropped) {
        ExternalToolResult cancelled;
        cancelled.cancelled = true;
        report(id, std::move(cancelled));
    }
}

void ExternalToolQueue::run(const std::stop_token& stop) {
    while (true) {
        // The runs dropped while the last one ran are newer than it, and older than any queued.
        reportDropped();
        // Made before the run is taken, so that a cancel never falls between the two.
        ProgressChannel channel;
        std::optional<Pending> next;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, stop, [this] { return !queue_.empty() || !dropped_.empty(); });
            if (stop.stop_requested()) {
                lock.unlock();
                // Queued runs are dropped silently; those cancel dropped ended before.
                reportDropped();
                return;
            }
            if (queue_.empty()) {
                continue; // Only dropped runs, which the top of the loop reports.
            }
            next = std::move(queue_.front());
            queue_.pop_front();
            runningId_ = next->id;
            running_ = &channel;
        }
        const std::stop_callback stopping(stop, [&channel] { channel.cancel(); });
        const std::uint64_t id = next->id;

        const auto onProgress = [this, id](const ToolProgress& progress) {
            if (!onProgress_) {
                return;
            }
            try {
                onProgress_(id, progress);
            } catch (...) {
                // The callback's failure is not ours to handle, and must not stop the run.
            }
        };
        ExternalToolResult result;
        // Nothing may escape the thread, or the process terminates.
        try {
            result = runExternalTool(next->job, onProgress, log_, &channel);
        } catch (const std::exception& error) {
            // A job runExternalTool refused before starting: an invalid tool, a mode it does
            // not accept, too few frames, a repeated frame or a reference outside them.
            result = {};
            result.error = error.what();
        } catch (...) {
            result = {};
            result.error = "The tool could not be run.";
        }
        {
            const std::scoped_lock lock(mutex_);
            running_ = nullptr;
        }
        // A run the destructor cut off is dropped, as queued runs are.
        if (!stop.stop_requested()) {
            report(id, std::move(result));
        }
        // The job's frames and document are released with it, before the next wait.
        next.reset();
    }
}

} // namespace arraw::app
