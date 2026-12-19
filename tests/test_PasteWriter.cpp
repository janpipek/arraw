#include "PasteWriter.h"
#include "support/Fixtures.h"
#include "support/TempDir.h"

#include <DevelopState.h>
#include <Edits.h>
#include <Photo.h>
#include <Sidecar.h>
#include <SidecarPaste.h>

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace arraw;
using namespace std::chrono_literals;

/// The writer thread of pastes onto shots that are not open (src/app/PasteWriter.h, ADR 059).

namespace {

namespace fs = std::filesystem;

/// Results as they arrive on the writer's thread.
struct Inbox {
    std::mutex mutex;
    std::condition_variable arrived;
    std::vector<app::PasteWriteResult> results;

    void put(app::PasteWriteResult result) {
        {
            const std::scoped_lock lock(mutex);
            results.push_back(std::move(result));
        }
        arrived.notify_all();
    }

    bool waitFor(std::size_t count) {
        std::unique_lock lock(mutex);
        return arrived.wait_for(lock, 10s, [&] { return results.size() >= count; });
    }
};

fs::path shot(const test::TempDir& directory, const char* name) {
    const fs::path path = directory.file(name);
    fs::copy_file(test::fixture("bayer-32x24.dng"), path);
    return path;
}

app::PasteJob exposureJob(float exposure) {
    DevelopSettings settings;
    settings.tone.exposure = exposure;
    return {copiedSettingsOf(openPhoto(test::fixture("bayer-32x24.dng")).metadata(), settings),
            {CopySection::Exposure},
            nullptr};
}

} // namespace

TEST_CASE("The paste writer answers in order and numbers its batches", "[app][paste]") {
    const test::TempDir directory;
    const fs::path a = shot(directory, "a.dng");
    const fs::path b = shot(directory, "b.dng");
    Inbox inbox;
    app::PasteWriter writer([&](app::PasteWriteResult result) { inbox.put(std::move(result)); });
    const auto first = writer.submit({a, b}, exposureJob(0.5F));
    const auto second = writer.submit({a}, exposureJob(0.5F));
    CHECK(second == first + 1);
    REQUIRE(inbox.waitFor(3));
    CHECK(inbox.results[0].photo == a);
    CHECK(inbox.results[0].batch == first);
    CHECK(inbox.results[1].photo == b);
    CHECK(inbox.results[2].batch == second);
    // Written, with a stamp; then the same paste changes nothing, and has none.
    CHECK(inbox.results[0].outcome->status == SidecarPasteStatus::Written);
    CHECK(inbox.results[0].stamp.has_value());
    CHECK(inbox.results[2].outcome->status == SidecarPasteStatus::Unchanged);
    CHECK_FALSE(inbox.results[2].stamp.has_value());
    CHECK(openPhoto(b).state().settings.tone.exposure == 0.5F);
}

TEST_CASE("A shot that fails does not stop the rest", "[app][paste]") {
    const test::TempDir directory;
    const fs::path a = shot(directory, "a.dng");
    const fs::path b = shot(directory, "b.dng");
    {
        std::ofstream(sidecarPath(a), std::ios::binary)
            << "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\"><rdf:RDF "
               "xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\"><rdf:Description "
               "rdf:about=\"\" xmlns:arraw=\"http://ns.arraw.org/develop/\" arraw:version=\"99\"/>"
               "</rdf:RDF></x:xmpmeta>";
    }
    Inbox inbox;
    app::PasteWriter writer([&](app::PasteWriteResult result) { inbox.put(std::move(result)); });
    writer.submit({a, b}, exposureJob(0.5F));
    REQUIRE(inbox.waitFor(2));
    CHECK_FALSE(inbox.results[0].outcome.has_value());
    CHECK_FALSE(inbox.results[0].error.empty());
    CHECK(inbox.results[1].outcome->status == SidecarPasteStatus::Written);
}

TEST_CASE("The paste writer carries out what is queued when destroyed", "[app][paste]") {
    const test::TempDir directory;
    const std::vector<fs::path> shots{shot(directory, "a.dng"), shot(directory, "b.dng"),
                                      shot(directory, "c.dng")};
    Inbox inbox;
    std::mutex gate;
    std::condition_variable opened;
    bool released = false;
    {
        app::PasteWriter writer(
            [&](app::PasteWriteResult result) { inbox.put(std::move(result)); });
        writer.setBeforeWriteHook([&](const fs::path&) {
            std::unique_lock lock(gate);
            opened.wait(lock, [&] { return released; });
        });
        writer.submit(shots, exposureJob(0.5F));
        // Release from another thread once destruction is under way.
        std::jthread releaser([&] {
            std::this_thread::sleep_for(100ms);
            {
                const std::scoped_lock lock(gate);
                released = true;
            }
            opened.notify_all();
        });
    }
    for (const fs::path& path : shots) {
        CHECK(openPhoto(path).state().settings.tone.exposure == 0.5F);
    }
    // Nothing was delivered after destruction began.
    CHECK(inbox.results.size() < shots.size());
}
