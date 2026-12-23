#include "ExternalToolQueue.h"
#include "support/FakeRenderDevice.h"
#include "support/Fixtures.h"
#include "support/TempDir.h"

#include <ExternalToolRun.h>
#include <ExternalTools.h>
#include <Progress.h>
#include <RenderDevice.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#ifndef ARRAW_FAKE_TOOL
#error "ARRAW_FAKE_TOOL must name the arraw-fake-tool executable; see tests/CMakeLists.txt"
#endif

using namespace arraw;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

namespace {

/// Bound on every wait, so a hang fails the test instead of the run.
constexpr auto timeout = 60s;

/// Results and progress delivered by a queue's callbacks, collected for the test thread.
class Collector {
public:
    /// One report of progress, with the run it belongs to and how many results came before it.
    struct Step {
        std::uint64_t id;
        ToolProgress progress;
        std::size_t resultsBefore;
    };

    /// Callback for the ends of runs to give the queue.
    [[nodiscard]] app::ExternalToolResultCallback resultCallback() {
        return [this](std::uint64_t id, ExternalToolResult result) {
            {
                const std::scoped_lock lock(mutex_);
                results_.emplace_back(id, std::move(result));
            }
            changed_.notify_all();
        };
    }

    /// Callback for the progress of runs to give the queue.
    [[nodiscard]] app::ExternalToolProgressCallback progressCallback() {
        return [this](std::uint64_t id, const ToolProgress& progress) {
            const std::scoped_lock lock(mutex_);
            steps_.push_back({id, progress, results_.size()});
        };
    }

    /// Waits until @p count runs have reported their ends.
    [[nodiscard]] bool waitFor(std::size_t count) {
        std::unique_lock lock(mutex_);
        return changed_.wait_for(lock, timeout, [&] { return results_.size() >= count; });
    }

    [[nodiscard]] std::vector<std::pair<std::uint64_t, ExternalToolResult>> results() {
        const std::scoped_lock lock(mutex_);
        return results_;
    }

    [[nodiscard]] std::vector<Step> steps() {
        const std::scoped_lock lock(mutex_);
        return steps_;
    }

private:
    std::mutex mutex_;
    std::condition_variable changed_;
    std::vector<std::pair<std::uint64_t, ExternalToolResult>> results_;
    std::vector<Step> steps_;
};

/// A custom tool that merges by taking the first frame.
ExternalTool fakeMerge() {
    ExternalTool tool;
    tool.name = "Fake merge";
    tool.kind = ExternalToolKind::Custom;
    tool.steps = {ToolStep{{ARRAW_FAKE_TOOL, "merge", "{output}", "{first}"}}};
    tool.resultSuffix = "-merged";
    tool.resultExtension = "tif";
    tool.defaultMode = FrameMode::ApplySettings;
    tool.modes = {FrameMode::Original, FrameMode::IgnoreSettings, FrameMode::ApplySettings};
    return tool;
}

/// A tool whose first step sleeps for 30 s, deaf to a polite termination when @p deaf.
ExternalTool sleeper(bool deaf = false) {
    ExternalTool tool = fakeMerge();
    ToolStep sleep{{ARRAW_FAKE_TOOL, "sleep", "30"}};
    if (deaf) {
        sleep.argv.emplace_back("ignore-terminate");
    }
    tool.steps = {sleep, tool.steps.front()};
    return tool;
}

/// A job over @p frames, with its working folder under @p root and deleted afterwards.
ExternalToolJob jobOf(ExternalTool tool, std::vector<fs::path> frames, const fs::path& root) {
    ExternalToolJob job;
    job.tool = std::move(tool);
    job.frames = std::move(frames);
    job.workRoot = root;
    return job;
}

/// Copies the RAW fixture to a folder.
fs::path shotIn(const test::TempDir& directory, const char* name) {
    const fs::path path = directory.file(name);
    fs::copy_file(test::fixture("linear-32x24-neutral.dng"), path);
    return path;
}

/// Whether a working folder under @p root has a log that says the sleeping step started.
bool stepSleepingIn(const fs::path& root) {
    std::error_code error;
    for (const auto& entry : fs::directory_iterator(root, error)) {
        std::ifstream log(entry.path() / "tool.log");
        const std::string text{std::istreambuf_iterator<char>(log), {}};
        if (text.find("sleeping") != std::string::npos) {
            return true;
        }
    }
    return false;
}

/// Waits until the sleeping step has started under @p root.
[[nodiscard]] bool waitForSleeping(const fs::path& root) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        if (stepSleepingIn(root)) {
            return true;
        }
        std::this_thread::sleep_for(20ms);
    }
    return false;
}

/// Whether @p root holds nothing, no working folder in particular.
bool emptyFolder(const fs::path& root) {
    return fs::is_empty(root);
}

/// Names of the entries in @p folder, sorted.
std::vector<std::string> namesIn(const fs::path& folder) {
    std::vector<std::string> names;
    for (const auto& entry : fs::directory_iterator(folder)) {
        names.push_back(entry.path().filename().string());
    }
    std::ranges::sort(names);
    return names;
}

} // namespace

TEST_CASE("A queued run reports progress and its result", "[app][tools]") {
    const test::TempDir directory;
    const test::TempDir root;
    const fs::path a = shotIn(directory, "a.dng");
    const fs::path b = shotIn(directory, "b.dng");
    const fs::path c = shotIn(directory, "c.dng");
    Collector collector;
    const auto queue = std::make_unique<app::ExternalToolQueue>(
        collector.resultCallback(), DevicePolicy{.preference = DevicePreference::Cpu},
        RenderDeviceFactory{}, collector.progressCallback());

    const std::uint64_t first = queue->enqueue(jobOf(fakeMerge(), {a, b}, root.path()));
    const std::uint64_t second = queue->enqueue(jobOf(fakeMerge(), {c, a}, root.path()));
    CHECK(second > first);
    REQUIRE(collector.waitFor(2));

    const auto results = collector.results();
    REQUIRE(results.size() == 2);
    CHECK(results[0].first == first);
    CHECK(results[1].first == second);
    REQUIRE(results[0].second.succeeded());
    REQUIRE(results[1].second.succeeded());
    CHECK(results[0].second.result == directory.file("a-merged.tif"));
    CHECK(results[1].second.result == directory.file("c-merged.tif"));
    CHECK(fs::exists(results[0].second.result));
    CHECK(emptyFolder(root.path()));

    // Each run's progress comes before its result, through the phases in order.
    const auto steps = collector.steps();
    std::vector<ToolPhase> phases;
    for (const auto& step : steps) {
        CHECK(step.resultsBefore == (step.id == first ? 0U : 1U));
        if (step.id == first && (phases.empty() || phases.back() != step.progress.phase)) {
            phases.push_back(step.progress.phase);
        }
    }
    CHECK(phases ==
          std::vector<ToolPhase>{ToolPhase::HandingOver, ToolPhase::Running, ToolPhase::Importing});
    CHECK(std::ranges::any_of(steps, [&](const auto& step) { return step.id == second; }));
}

TEST_CASE("A run the tool refuses reports the reason, and the next one still runs",
          "[app][tools]") {
    const test::TempDir directory;
    const test::TempDir root;
    const fs::path a = shotIn(directory, "a.dng");
    const fs::path b = shotIn(directory, "b.dng");
    Collector collector;
    app::ExternalToolQueue queue(collector.resultCallback(),
                                 DevicePolicy{.preference = DevicePreference::Cpu});

    // A repeated frame is refused by runExternalTool before anything is written.
    (void)queue.enqueue(jobOf(fakeMerge(), {a, a}, root.path()));
    (void)queue.enqueue(jobOf(fakeMerge(), {b}, root.path()));
    REQUIRE(collector.waitFor(2));

    const auto results = collector.results();
    REQUIRE(results.size() == 2);
    CHECK_FALSE(results[0].second.succeeded());
    CHECK_FALSE(results[0].second.cancelled);
    CHECK_FALSE(results[0].second.error.empty());
    CHECK(results[1].second.succeeded());

    // The refused run wrote no result beside its frame and left no working folder.
    CHECK(std::ranges::none_of(namesIn(directory.path()), [](const std::string& name) {
        return name.starts_with("a-merged");
    }));
    CHECK(emptyFolder(root.path()));
}

TEST_CASE("Cancelling the running job stops the tool and reports cancelled", "[app][tools]") {
    const test::TempDir directory;
    const test::TempDir root;
    const fs::path a = shotIn(directory, "a.dng");
    Collector collector;
    app::ExternalToolQueue queue(collector.resultCallback(),
                                 DevicePolicy{.preference = DevicePreference::Cpu});

    const std::uint64_t running = queue.enqueue(jobOf(sleeper(), {a}, root.path()));
    const std::uint64_t waiting = queue.enqueue(jobOf(fakeMerge(), {a}, root.path()));
    REQUIRE(waitForSleeping(root.path()));

    const auto began = std::chrono::steady_clock::now();
    CHECK(queue.cancel(waiting));
    CHECK(queue.cancel(running));
    REQUIRE(collector.waitFor(2));
    CHECK(std::chrono::steady_clock::now() - began < 20s);

    // The running run reports first, then the one that never started.
    const auto results = collector.results();
    REQUIRE(results.size() == 2);
    CHECK(results[0].first == running);
    CHECK(results[0].second.cancelled);
    CHECK(results[0].second.error.empty());
    CHECK(results[1].first == waiting);
    CHECK(results[1].second.cancelled);
    CHECK_FALSE(results[1].second.succeeded());
    CHECK(emptyFolder(root.path()));
    CHECK_FALSE(fs::exists(directory.file("a-merged.tif")));

    // Ended runs, and identifiers never given, are not cancelled again.
    CHECK_FALSE(queue.cancel(running));
    CHECK_FALSE(queue.cancel(waiting));
    CHECK_FALSE(queue.cancel(waiting + 100));
}

TEST_CASE("Destroying the queue stops a running tool and returns", "[app][tools][slow]") {
    const test::TempDir directory;
    const test::TempDir root;
    const fs::path a = shotIn(directory, "a.dng");
    const fs::path b = shotIn(directory, "b.dng");
    Collector collector;
    auto queue = std::make_unique<app::ExternalToolQueue>(
        collector.resultCallback(), DevicePolicy{.preference = DevicePreference::Cpu});

    // Deaf to a polite termination, so the destructor has to kill it.
    (void)queue->enqueue(jobOf(sleeper(true), {a}, root.path()));
    (void)queue->enqueue(jobOf(fakeMerge(), {b}, root.path()));
    REQUIRE(waitForSleeping(root.path()));

    const auto began = std::chrono::steady_clock::now();
    queue.reset();
    CHECK(std::chrono::steady_clock::now() - began < 20s);

    // Neither the cut-off run nor the waiting one reports; nothing is left behind.
    CHECK(collector.results().empty());
    CHECK(emptyFolder(root.path()));
    CHECK_FALSE(fs::exists(directory.file("a-merged.tif")));
    CHECK_FALSE(fs::exists(directory.file("b-merged.tif")));
}

TEST_CASE("Runs cancelled before the queue is destroyed still report", "[app][tools]") {
    const test::TempDir directory;
    const test::TempDir root;
    const fs::path a = shotIn(directory, "a.dng");
    const fs::path b = shotIn(directory, "b.dng");
    const fs::path c = shotIn(directory, "c.dng");
    Collector collector;
    auto queue = std::make_unique<app::ExternalToolQueue>(
        collector.resultCallback(), DevicePolicy{.preference = DevicePreference::Cpu});

    const std::uint64_t running = queue->enqueue(jobOf(sleeper(), {a}, root.path()));
    const std::uint64_t cancelled = queue->enqueue(jobOf(fakeMerge(), {b}, root.path()));
    const std::uint64_t waiting = queue->enqueue(jobOf(fakeMerge(), {c}, root.path()));
    REQUIRE(waitForSleeping(root.path()));

    REQUIRE(queue->cancel(cancelled));
    queue.reset();

    // Only the run cancel dropped reports; the cut-off and the waiting runs do not.
    const auto results = collector.results();
    REQUIRE(results.size() == 1);
    CHECK(results[0].first == cancelled);
    CHECK(results[0].second.cancelled);
    CHECK_FALSE(results[0].second.succeeded());
    CHECK(results[0].first != running);
    CHECK(results[0].first != waiting);
    CHECK(emptyFolder(root.path()));
    CHECK(namesIn(directory.path()) == std::vector<std::string>{"a.dng", "b.dng", "c.dng"});
}

TEST_CASE("A callback that throws does not stop the queue", "[app][tools]") {
    const test::TempDir directory;
    const test::TempDir root;
    const fs::path a = shotIn(directory, "a.dng");
    const fs::path b = shotIn(directory, "b.dng");
    Collector collector;
    const app::ExternalToolResultCallback collect = collector.resultCallback();
    auto queue = std::make_unique<app::ExternalToolQueue>(
        [&collect](std::uint64_t id, ExternalToolResult result) {
            collect(id, std::move(result));
            throw std::runtime_error("result callback failed");
        },
        DevicePolicy{.preference = DevicePreference::Cpu}, RenderDeviceFactory{},
        [](std::uint64_t, const ToolProgress&) {
            throw std::runtime_error("progress callback failed");
        });

    const std::uint64_t first = queue->enqueue(jobOf(fakeMerge(), {a}, root.path()));
    const std::uint64_t second = queue->enqueue(jobOf(fakeMerge(), {b}, root.path()));
    REQUIRE(collector.waitFor(2));

    const auto results = collector.results();
    REQUIRE(results.size() == 2);
    CHECK(results[0].first == first);
    CHECK(results[1].first == second);
    CHECK(results[1].second.succeeded());

    // The worker is still alive and joins normally.
    queue.reset();
    CHECK(queue == nullptr);
}

TEST_CASE("A CPU-only policy runs without asking for a device", "[app][tools]") {
    const test::TempDir directory;
    const test::TempDir root;
    const fs::path a = shotIn(directory, "a.dng");
    test::FakeDeviceControl control;
    Collector collector;
    app::ExternalToolQueue queue(collector.resultCallback(),
                                 DevicePolicy{.preference = DevicePreference::Cpu},
                                 test::fakeDeviceFactory(control));

    // The job's own policy asks for the GPU; the queue's replaces it.
    ExternalToolJob job = jobOf(fakeMerge(), {a}, root.path());
    job.devicePolicy = DevicePolicy{.preference = DevicePreference::Gpu, .fallBack = false};
    (void)queue.enqueue(std::move(job));
    REQUIRE(collector.waitFor(1));

    CHECK(collector.results()[0].second.succeeded());
    CHECK(control.created == 0);
    CHECK(control.developed == 0);

    // The same factory under a GPU policy is asked, so the queue does hand it on.
    Collector onGpu;
    {
        app::ExternalToolQueue gpuQueue(
            onGpu.resultCallback(),
            DevicePolicy{.preference = DevicePreference::Gpu, .fallBack = false},
            test::fakeDeviceFactory(control));
        (void)gpuQueue.enqueue(jobOf(fakeMerge(), {a}, root.path()));
        REQUIRE(onGpu.waitFor(1));
    }
    CHECK(onGpu.results()[0].second.succeeded());
    CHECK(control.created == 1);
}
