#pragma once

#include "LensSupport.h"

#include <ExportBatch.h>
#include <Progress.h>
#include <RenderDevice.h>

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace arraw::app {

/// @brief One export job: a batch of photographs and what to do with every one of them.
///
/// Owns everything it needs, so that the photographs may be edited, or replaced, while the job
/// waits and runs. An item with a document exports that document as it was when the job was
/// made; one without is opened on the export thread with its sidecar, which a batch of many
/// would not do on the interface thread.
struct ExportJob {
    /// Photographs to export, in order.
    std::vector<ExportItem> items;
    /// What to do with each, shared by every item and possibly by other jobs; an empty lens
    /// database gives the queue's. A null spec fails every item.
    std::shared_ptr<const ExportSpec> spec;
};

/// @brief Outcome of one file of a job.
struct ExportResult {
    /// Identifier ExportQueue::enqueue returned for the job.
    std::uint64_t id = 0;
    /// Position of the file's item among the job's items.
    std::size_t index = 0;
    /// File the job was to write.
    std::filesystem::path path;
    /// How the file's export ended.
    ExportStatus status = ExportStatus::Failed;
    /// Why the file failed, or was skipped.
    ExportProblem problem = ExportProblem::None;
    /// Description of the failure; empty unless the status is ExportStatus::Failed.
    std::string error;
    /// Sentences about what the file was written without, as metadata that could not be
    /// carried; empty when nothing was left out. Meaningful only when the file was written.
    std::vector<std::string> warnings;
    /// Whether the GPU developed the photograph, rather than the CPU.
    bool onGpu = false;
    /// Why the CPU developed when the GPU was wanted, or empty when it was not.
    std::string fallbackReason;
    /// Sentences about lens corrections that were asked for and could not be applied, such as a
    /// lens that is not in the database; empty when all were applied or none asked. The export
    /// still went ahead without them. Meaningful only when the file was written.
    std::vector<std::string> lensNotices;
};

/// @brief Receiver of a job's progress: the job's identifier, the position of the file among
/// the job's distinct photographs, how many there are, and how far the file has got.
using ExportProgressCallback = std::function<void(std::uint64_t id, std::size_t index,
                                                  std::size_t count, const Progress& progress)>;

/// @brief Receiver of the end of a job: the identifier ExportQueue::enqueue returned for it.
using ExportFinishedCallback = std::function<void(std::uint64_t id)>;

/// @brief Worker thread that runs export batches, one after the other.
///
/// One long-lived thread, as PreviewRenderer has, so that a GPU device lives
/// and dies on the thread that uses it. Jobs run first in, first out, each as
/// one ::arraw::runExportBatch through a worker-local ::arraw::Renderer: on the
/// GPU when the policy allows and there is one, and on the CPU otherwise or
/// when the GPU fails it (a lost device means the CPU for good). Files are
/// written with ::arraw::exportImage, which replaces the file atomically: a
/// file that fails, or is cut off by the destructor, leaves no partial file.
/// Every job that ends while the queue lives says so once, after its last result: one that ran
/// to the end, one that failed outright and one that cancelQueued cancelled or dropped. A job
/// the destructor cuts off or drops does not.
/// Uses no Qt signals, so it works without an event loop.
class ExportQueue {
public:
    /// @brief Starts the worker thread.
    /// @param onResult Receives each file of each job as it ends, successful or not, called on
    /// the worker thread; the caller marshals it where it is needed. Must not throw; what it
    /// throws is dropped.
    /// @param policy What the front end asked of the device; for the app, appDevicePolicy.
    /// @param factory Makes the device on the worker thread; empty for the CPU alone.
    /// @param lensDatabase Gives the lens database to resolve corrections against, called on the
    /// worker when a job asks for one and its spec gives none; empty for
    /// ::arraw::app::systemLensDatabase.
    /// @param environment The switch and the platform default the policy is applied in.
    /// @param onProgress Receives the progress of the file being exported, called on the worker
    /// thread; may be empty. What it throws fails that file.
    /// @param onFinished Receives the end of each job, after its last result, called on the
    /// worker thread as onResult is; may be empty. Must not throw; what it throws is dropped.
    explicit ExportQueue(std::function<void(ExportResult)> onResult, DevicePolicy policy = {},
                         RenderDeviceFactory factory = {}, LensDatabaseSource lensDatabase = {},
                         DeviceEnvironment environment = currentDeviceEnvironment(),
                         ExportProgressCallback onProgress = {},
                         ExportFinishedCallback onFinished = {});

    ExportQueue(const ExportQueue&) = delete;
    ExportQueue& operator=(const ExportQueue&) = delete;
    ExportQueue(ExportQueue&&) = delete;
    ExportQueue& operator=(ExportQueue&&) = delete;

    /// @brief Stops the worker and waits for it.
    ///
    /// Waits for the file in progress, which cannot be interrupted (and is
    /// written atomically), leaves the rest of its job unexported and drops the
    /// jobs not yet started. Neither reports, nor says it finished; the jobs
    /// cancelQueued dropped still do. The callbacks are not called once this
    /// returns.
    ~ExportQueue();

    /// @brief Appends a job.
    /// @param job What to export.
    /// @return Identifier of the job, increasing with each call.
    std::uint64_t enqueue(ExportJob job);

    /// @brief Drops the jobs not yet started, and cancels the running one between files.
    ///
    /// The file in progress finishes; the running job's files after it report as
    /// ::arraw::ExportStatus::Cancelled. Each job, running or dropped, then says it finished,
    /// on the worker thread.
    /// @return How many jobs were dropped; the newest ones. They produce no result.
    std::size_t cancelQueued();

private:
    /// Job waiting for the worker, with its identifier.
    struct Pending {
        std::uint64_t id;
        ExportJob job;
    };

    /// @brief Serves jobs until asked to stop.
    /// @param stop Raised by the destructor.
    void run(std::stop_token stop);

    /// @brief Says that a job ended, never throwing.
    /// @param id Identifier of the job.
    void finish(std::uint64_t id) const;

    /// @brief Says that the jobs cancelQueued dropped ended, oldest first.
    void finishDropped();

    /// Receiver of each finished file, called on the worker thread.
    std::function<void(ExportResult)> onResult_;

    /// Receiver of each file's progress, called on the worker thread; may be empty.
    ExportProgressCallback onProgress_;

    /// Receiver of the end of each job, called on the worker thread; may be empty.
    ExportFinishedCallback onFinished_;

    /// What the front end asked of the device; fixed before the worker starts.
    DevicePolicy policy_;

    /// Makes the worker's device, called on the worker.
    RenderDeviceFactory factory_;

    /// The switch and the platform default.
    DeviceEnvironment environment_;

    /// Gives the lens database; called on the worker.
    LensDatabaseSource lensDatabase_;

    /// Guard of queue_, dropped_, lastId_ and running_.
    std::mutex mutex_;

    /// Signal that a job is queued or dropped, or the worker should stop.
    std::condition_variable_any wake_;

    /// Jobs not yet started, oldest first.
    std::deque<Pending> queue_;

    /// Identifiers of the jobs cancelQueued dropped that have not said they finished, oldest
    /// first.
    std::vector<std::uint64_t> dropped_;

    /// Identifier of the newest job.
    std::uint64_t lastId_ = 0;

    /// Channel that cancels the running job between files; null while none runs.
    ProgressChannel* running_ = nullptr;

    /// Declared last so that every member above exists before it starts.
    std::jthread worker_;
};

} // namespace arraw::app
