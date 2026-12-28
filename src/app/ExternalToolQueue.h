#pragma once

#include <Diagnostics.h>
#include <ExternalToolRun.h>
#include <Progress.h>
#include <RenderDevice.h>

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <stop_token>
#include <thread>
#include <vector>

namespace arraw::app {

/// @brief Receiver of the end of a run: the identifier ExternalToolQueue::enqueue returned for
/// it, and what came of it.
using ExternalToolResultCallback = std::function<void(std::uint64_t id, ExternalToolResult)>;

/// @brief Receiver of a run's progress: the identifier of the run, and how far it has got.
using ExternalToolProgressCallback =
    std::function<void(std::uint64_t id, const ToolProgress& progress)>;

/// @brief Worker thread that runs external tools, one run after the other.
///
/// One long-lived thread, as ExportQueue has. Runs go first in, first out, each as one
/// ::arraw::runExternalTool with the queue's device policy and factory in place of the job's:
/// the frames are handed over through a Renderer made and destroyed on this thread, which
/// releases its device before the tool's first step.
///
/// Every run that ends while the queue lives reports once, after its last progress: one that
/// ran to the end, one that failed, one ::arraw::runExternalTool refused (its error the reason)
/// and one cancel cancelled, running or waiting (::arraw::ExternalToolResult::cancelled). A run
/// the destructor cuts off or drops does not.
/// Uses no Qt signals, so it works without an event loop.
class ExternalToolQueue {
public:
    /// @brief Starts the worker thread.
    /// @param onResult Receives the end of each run, called on the worker thread; the caller
    /// marshals it where it is needed. Must not throw; what it throws is dropped. Must not
    /// destroy the queue.
    /// @param policy What the front end asked of the device; for the app, appDevicePolicy.
    /// It replaces each job's.
    /// @param factory Makes the device on the worker thread; empty for the CPU alone. It
    /// replaces each job's.
    /// @param onProgress Receives the progress of the running run, called on the worker
    /// thread; may be empty. Must not throw; what it throws is dropped. Must not destroy the
    /// queue.
    /// @param log Where the diagnostics of the frames go, from the worker thread; it must take
    /// records from any thread and outlive the queue.
    explicit ExternalToolQueue(ExternalToolResultCallback onResult, DevicePolicy policy = {},
                               RenderDeviceFactory factory = {},
                               ExternalToolProgressCallback onProgress = {},
                               DiagnosticLog& log = discardedDiagnostics());

    ExternalToolQueue(const ExternalToolQueue&) = delete;
    ExternalToolQueue& operator=(const ExternalToolQueue&) = delete;
    ExternalToolQueue(ExternalToolQueue&&) = delete;
    ExternalToolQueue& operator=(ExternalToolQueue&&) = delete;

    /// @brief Stops the worker and waits for it.
    ///
    /// Cancels the running run as cancel does: a step is ended (terminated, then killed after
    /// 2 s, its process group with it on POSIX), a frame being handed over finishes first, and
    /// the working folder is cleaned up as after any cancel. Returns once the run has; the tool
    /// is never left running. Drops the runs not yet started. Neither the cut-off run nor the
    /// dropped ones report; those cancel dropped before still do. A run that had just finished
    /// when destruction began does not report either, though its result and sidecar are
    /// already written. The callbacks are not called once this returns.
    ~ExternalToolQueue();

    /// @brief Appends a run.
    /// @param job What to run; its device policy and factory are replaced by the queue's.
    /// @return Identifier of the run, increasing with each call.
    std::uint64_t enqueue(ExternalToolJob job);

    /// @brief Cancels a run, waiting or running.
    ///
    /// A waiting run is dropped and reports as cancelled without starting. The running run is
    /// asked to stop and reports when it has, as cancelled unless it ended first. Either
    /// report comes on the worker thread.
    /// @param id Identifier enqueue returned.
    /// @return Whether the run was waiting or running; false once it has ended, or for an
    /// identifier never returned.
    bool cancel(std::uint64_t id);

private:
    /// Run waiting for the worker, with its identifier.
    struct Pending {
        std::uint64_t id;
        ExternalToolJob job;
    };

    /// @brief Serves runs until asked to stop.
    /// @param stop Raised by the destructor.
    void run(const std::stop_token& stop);

    /// @brief Hands a result to onResult_, never throwing.
    /// @param id Identifier of the run.
    /// @param result What came of it.
    void report(std::uint64_t id, ExternalToolResult result) const;

    /// @brief Reports the runs cancel dropped, oldest first.
    void reportDropped();

    /// Receiver of the end of each run, called on the worker thread.
    ExternalToolResultCallback onResult_;

    /// Receiver of each run's progress, called on the worker thread; may be empty.
    ExternalToolProgressCallback onProgress_;

    /// What the front end asked of the device; fixed before the worker starts.
    DevicePolicy policy_;

    /// Makes the worker's device, called on the worker.
    RenderDeviceFactory factory_;

    /// Where the frames' diagnostics go.
    DiagnosticLog& log_;

    /// Guard of queue_, dropped_, lastId_, runningId_ and running_.
    std::mutex mutex_;

    /// Signal that a run is queued or dropped, or the worker should stop.
    std::condition_variable_any wake_;

    /// Runs not yet started, oldest first.
    std::deque<Pending> queue_;

    /// Identifiers of the runs cancel dropped that have not reported, oldest first.
    std::vector<std::uint64_t> dropped_;

    /// Identifier of the newest run.
    std::uint64_t lastId_ = 0;

    /// Identifier of the running run; meaningful while running_ is not null.
    std::uint64_t runningId_ = 0;

    /// Channel that cancels the running run; null while none runs.
    ProgressChannel* running_ = nullptr;

    /// Declared last so that every member above exists before it starts.
    std::jthread worker_;
};

} // namespace arraw::app
