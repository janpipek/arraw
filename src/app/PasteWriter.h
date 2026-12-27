#pragma once

#include <Edits.h>
#include <Sidecar.h>
#include <SidecarPaste.h>

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace arraw {
class LensDatabase;
} // namespace arraw

namespace arraw::app {

/// @brief Settings one batch pastes, or deletes, shared by its shots.
struct PasteJob {
    /// @brief Settings to paste, and whether they came from a RAW.
    CopiedSettings copiedSettings;

    /// @brief Sections to paste.
    std::vector<CopySection> sections;

    /// @brief Database to record lens matches in; null for none. Not owned; outlives the writer.
    const LensDatabase* lensDatabase = nullptr;

    /// @brief When set, the batch deletes the settings of its shots instead of pasting: what to
    /// delete, with the old sidecar moved to the trash first (::arraw::app::deleteShotSettings).
    /// A shot that had settings to delete is reported as written, any other as unchanged.
    std::optional<SettingsDeletion> deletion;
};

/// @brief Result of pasting onto one shot.
struct PasteWriteResult {
    /// @brief Number ::arraw::app::PasteWriter::submit gave the batch.
    std::uint64_t batch = 0;

    /// @brief Photograph pasted onto.
    std::filesystem::path photo;

    /// @brief What the paste did; nothing when it failed.
    std::optional<SidecarPaste> outcome;

    /// @brief What() of the failure; empty when there was none.
    std::string error;

    /// @brief ::arraw::app::fileStamp of the sidecar right after a write; nothing without one.
    std::optional<std::int64_t> stamp;
};

/// @brief Thread that pastes settings onto shots that are not open, one at a time, in order
/// (ADR 059).
///
/// One thread and one FIFO queue, modelled on ::arraw::app::SnapshotWriter. Results are delivered
/// in submission order on the writer's thread. The destructor delivers nothing more and carries
/// out every queued paste, which the photographer confirmed.
class PasteWriter {
public:
    /// @brief Starts the thread.
    /// @param onResult Called on the writer thread once per shot, in submission order. Must not
    /// throw. No call begins once destruction has begun.
    explicit PasteWriter(std::function<void(PasteWriteResult)> onResult);

    PasteWriter(const PasteWriter&) = delete;
    PasteWriter& operator=(const PasteWriter&) = delete;
    PasteWriter(PasteWriter&&) = delete;
    PasteWriter& operator=(PasteWriter&&) = delete;

    /// @brief Stops delivering, carries out every queued shot and joins.
    ~PasteWriter();

    /// @brief Queues a paste onto shots.
    /// @param photos Photographs to paste onto, in order.
    /// @param job What to paste.
    /// @return The batch's number, increasing by one per call.
    std::uint64_t submit(std::vector<std::filesystem::path> photos, PasteJob job);

    /// @brief Counts the shots queued or being pasted.
    /// @return Shots still owed.
    [[nodiscard]] std::size_t pending() const;

    /// @brief Sets a function called on the writer thread before each shot.
    ///
    /// A seam for tests, which block in it to hold the writer at a known point.
    /// @param hook Function, or an empty one for none.
    void setBeforeWriteHook(std::function<void(const std::filesystem::path&)> hook);

private:
    /// @brief A shot in the queue.
    struct Request {
        std::uint64_t batch = 0;
        std::filesystem::path photo;
        std::shared_ptr<const PasteJob> job;
    };

    /// @brief Serves shots until asked to stop and the queue is empty.
    void run();

    /// @brief Pastes onto one shot and delivers the result.
    void carryOut(Request request);

    /// Receiver of results, called on the writer thread.
    std::function<void(PasteWriteResult)> onResult_;

    /// Guard of the members below.
    mutable std::mutex mutex_;

    /// Signal that a shot is queued or the thread should stop.
    std::condition_variable wake_;

    /// Shots not yet taken.
    std::deque<Request> queue_;

    /// Shots being pasted onto, or delivered.
    std::size_t running_ = 0;

    /// Last batch number given.
    std::uint64_t batch_ = 0;

    /// Whether results are still delivered.
    bool delivering_ = true;

    /// Whether the thread should end once the queue is empty.
    bool stopping_ = false;

    /// Test seam, see setBeforeWriteHook().
    std::function<void(const std::filesystem::path&)> beforeWrite_;

    /// The thread; declared last so that everything above exists when it starts.
    std::jthread thread_;
};

} // namespace arraw::app
