#include "Cli.h"
#include "DisplayImage.h"
#include "ExportQueue.h"
#include "ThumbnailCache.h"
#include "ThumbnailWorker.h"
#include "support/Fixtures.h"
#include "support/LensFixtures.h"
#include "support/Lensfun.h"
#include "support/TempDir.h"

#include <Develop.h>
#include <DevelopState.h>
#include <EditSession.h>
#include <ExportBatch.h>
#include <ImageExport.h>
#include <ImageImport.h>
#include <ImagePyramid.h>
#include <LensResolution.h>
#include <NegativeSettings.h>
#include <Photo.h>
#include <Sidecar.h>
#include <SnapshotThumbnails.h>
#include <SpotEdits.h>
#include <Spots.h>

#include <QCoreApplication>
#include <QImage>
#include <QString>
#include <QThread>

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

using namespace arraw;

/// Every caller renders spots through the one driver (ADR 058, section 2): the CLI's export (with
/// and without lens corrections, and of a snapshot), the app's export queue (the window's job and
/// a saved job), the film strip's thumbnails and the snapshot thumbnails each give the library's
/// render of the state, and none gives the picture without the spots.

namespace {

namespace fs = std::filesystem;

constexpr auto timeout = std::chrono::seconds(60);

/// @brief What one run of the command line gave.
struct Invocation {
    int code = -1;
    std::string out;
    std::string err;
};

/// @brief Runs the command line with both streams captured.
Invocation invoke(const std::vector<std::string>& arguments) {
    std::ostringstream out;
    std::ostringstream err;
    const int code = cli::run(arguments, out, err, [](cli::ApplicationKind) {});
    return {code, out.str(), err.str()};
}

/// @brief Exports one file to PNG on the CPU with extra flags, and loads the result.
QImage exportedPng(const fs::path& input, std::vector<std::string> flags) {
    const test::TempDir output;
    std::vector<std::string> arguments{
        "export",   input.string(), "-o",       output.path().string(),
        "--format", "png",          "--device", "cpu"};
    arguments.insert(arguments.end(), flags.begin(), flags.end());
    const auto result = invoke(arguments);
    REQUIRE(result.code == cli::Success);
    return QImage(QString::fromStdString((output.path() / input.stem()).string() + ".png"));
}

/// @brief Renders a state through the library and the PNG writer, and loads the result.
QImage libraryPng(const ImageBuffer& source, const DevelopState& state,
                  const LensCorrection& lens) {
    const test::TempDir output;
    const auto file = output.file("library.png");
    exportImage(develop(source, state, lens, {}), file, {});
    return QImage(QString::fromStdString(file.string()));
}

/// @brief Loads a PNG the export queue wrote.
QImage loadPng(const fs::path& file) {
    return QImage(QString::fromStdString(file.string()));
}

/// @brief Gives the RAW's own defaults with a clone of the left of the frame from the right.
///
/// A clone with a horizontal offset, since the fixtures are ramps that a heal would leave alone.
DevelopState spotted(const fs::path& raw) {
    return withSpotAdded(openPhoto(raw).state(), Spot{.destination = {0.25F, 0.5F},
                                                      .source = {0.75F, 0.5F},
                                                      .radius = maximumSpotRadius,
                                                      .feather = 0.5F,
                                                      .mode = SpotMode::Clone});
}

/// @brief Copies a fixture to a name in a folder.
fs::path copyFixture(const test::TempDir& directory, const std::string& fixture,
                     const std::string& name) {
    const auto path = directory.file(name);
    fs::copy_file(test::fixture(fixture), path);
    return path;
}

/// @brief Gives a photograph with the lens corrections on, as a sidecar would hold them.
Photo withAllLensCorrections(const Photo& photo) {
    NegativeSettings negative = photo.negative();
    negative.lens.distortion = true;
    negative.lens.vignettingAmount = profileVignettingAmount;
    negative.lens.lateralCa = true;
    return photo.with(negative);
}

/// @brief Export results delivered by a queue's callback, collected for the test thread.
class ExportCollector {
public:
    /// @brief Gives the callback for the queue.
    [[nodiscard]] std::function<void(app::ExportResult)> callback() {
        return [this](app::ExportResult result) {
            {
                const std::scoped_lock lock(mutex_);
                results_.push_back(std::move(result));
            }
            changed_.notify_all();
        };
    }

    /// @brief Waits until @p count results have arrived.
    [[nodiscard]] bool waitFor(std::size_t count) {
        std::unique_lock lock(mutex_);
        return changed_.wait_for(lock, timeout, [&] { return results_.size() >= count; });
    }

    /// @brief Gives what has arrived.
    [[nodiscard]] std::vector<app::ExportResult> results() {
        const std::scoped_lock lock(mutex_);
        return results_;
    }

private:
    std::mutex mutex_;
    std::condition_variable changed_;
    std::vector<app::ExportResult> results_;
};

/// @brief Thumbnail results delivered by the worker, collected for the test thread.
class ThumbnailCollector {
public:
    /// @brief Gives the callback for the worker.
    [[nodiscard]] std::function<void(app::ThumbnailResult)> callback() {
        return [this](app::ThumbnailResult result) {
            const std::scoped_lock lock(mutex_);
            results_.push_back(std::move(result));
        };
    }

    /// @brief Gives what has arrived.
    [[nodiscard]] std::vector<app::ThumbnailResult> results() const {
        const std::scoped_lock lock(mutex_);
        return results_;
    }

    /// @brief Counts what has arrived.
    [[nodiscard]] std::size_t count() const {
        const std::scoped_lock lock(mutex_);
        return results_.size();
    }

private:
    mutable std::mutex mutex_;
    std::vector<app::ThumbnailResult> results_;
};

/// @brief Waits for a condition, running the event loop as the suite's other tests do.
bool waitUntil(const std::function<bool()>& condition) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (!condition()) {
        if (std::chrono::steady_clock::now() > deadline) {
            return false;
        }
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QThread::msleep(2);
    }
    return true;
}

/// @brief Finds the developed result of a shot.
const app::ThumbnailResult* developedOf(const std::vector<app::ThumbnailResult>& results,
                                        const fs::path& primary) {
    for (const app::ThumbnailResult& result : results) {
        if (result.primary == primary && result.kind == app::ThumbnailKind::Developed) {
            return &result;
        }
    }
    return nullptr;
}

} // namespace

TEST_CASE("The CLI's export of a sidecar with spots is the library's render", "[spots][e2e][cli]") {
    const test::TempDir directory;
    const auto raw = copyFixture(directory, "linear-32x24-neutral.dng", "frame.dng");
    writeSidecar(openPhoto(raw).with(spotted(raw)));

    const QImage exported = exportedPng(raw, {});
    REQUIRE_FALSE(exported.isNull());
    REQUIRE(exported == libraryPng(loadImage(raw), openPhoto(raw).state(), {}));
    REQUIRE(exported != exportedPng(raw, {"--no-sidecar"}));
}

TEST_CASE("The CLI maps spots through the lens corrections as the library does",
          "[spots][e2e][cli][lens][lensfun]") {
    ARRAW_REQUIRE_LENSFUN_OR_SKIP();
    const test::TempDir directory;
    const auto raw = copyFixture(directory, "lens-canon-32x24.dng", "frame.dng");
    writeSidecar(openPhoto(raw).with(spotted(raw)));
    const std::string database = test::fixture("lensfun").string();
    const std::vector<std::string> flags{"--lens-corrections", "all", "--lens-database", database};

    const Photo photo = withAllLensCorrections(openPhoto(raw));
    const LensCorrection lens = lensCorrectionFor(photo, test::fixtureDatabase());
    REQUIRE(lens.active());

    const QImage exported = exportedPng(raw, flags);
    REQUIRE(exported == libraryPng(loadImage(raw), photo.state(), lens));
    std::vector<std::string> without = flags;
    without.emplace_back("--no-sidecar");
    REQUIRE(exported != exportedPng(raw, without));
}

TEST_CASE("Export --snapshot renders the snapshot's spots", "[spots][e2e][cli][snapshots]") {
    const test::TempDir directory;
    const auto photo = copyFixture(directory, "linear-32x24-neutral.dng", "frame.dng");
    // Before the session writes a sidecar, so that nothing is read from one.
    const DevelopState withSpots = spotted(photo);
    const DevelopState plainState = openPhoto(photo).state();
    {
        EditSession session(openDocument(photo));
        session.setState(withSpots);
        session.createSnapshot("Spotted");
        session.setState(plainState);
        session.save();
    }

    const QImage snapshot = exportedPng(photo, {"--snapshot", "1"});
    REQUIRE(snapshot == libraryPng(loadImage(photo), withSpots, {}));
    REQUIRE(snapshot != exportedPng(photo, {}));
}

TEST_CASE("The export queue renders the spots of the window's job and of a saved job",
          "[spots][e2e][app][export]") {
    const test::TempDir directory;
    const auto window = copyFixture(directory, "linear-32x24-neutral.dng", "window.dng");
    const auto saved = copyFixture(directory, "linear-32x24-neutral.dng", "saved.dng");
    const auto plain = copyFixture(directory, "linear-32x24-neutral.dng", "plain.dng");
    const DevelopState withSpots = spotted(window);
    writeSidecar(openPhoto(saved).with(withSpots));

    ExportCollector collector;
    app::ExportQueue queue(collector.callback(), DevicePolicy{.preference = DevicePreference::Cpu});

    auto spec = std::make_shared<ExportSpec>();
    spec->options.format = ImageFileFormat::Png;
    spec->metadata = std::nullopt;

    // The window's job: its document and pixels.
    const Photo windowPhoto = openPhoto(window).with(withSpots);
    ExportItem windowItem;
    windowItem.input = window;
    windowItem.document = OpenDocument{
        .photo = windowPhoto, .snapshots = {}, .savedBase = std::nullopt, .unreadableSnapshots = 0};
    windowItem.pixels = SharedPixels{std::make_shared<const ImageBuffer>(loadImage(window)),
                                     decodeOptionsFor(windowPhoto, false)};
    windowItem.destination = directory.file("window.png");
    app::ExportJob windowJob;
    windowJob.items.push_back(std::move(windowItem));
    windowJob.spec = spec;
    queue.enqueue(windowJob);

    // A saved job: each shot opened from its sidecar on the export thread.
    app::ExportJob savedJob;
    for (const auto& [input, name] :
         {std::pair{saved, "saved.png"}, std::pair{plain, "plain.png"}}) {
        ExportItem item;
        item.input = input;
        item.destination = directory.file(name);
        savedJob.items.push_back(std::move(item));
    }
    savedJob.spec = spec;
    queue.enqueue(savedJob);

    REQUIRE(collector.waitFor(3));
    for (const app::ExportResult& result : collector.results()) {
        REQUIRE(result.error.empty());
    }
    const QImage expected = libraryPng(loadImage(window), withSpots, {});
    const QImage fromWindow = loadPng(directory.file("window.png"));
    REQUIRE_FALSE(fromWindow.isNull());
    REQUIRE(fromWindow == expected);
    REQUIRE(loadPng(directory.file("saved.png")) == expected);
    REQUIRE(loadPng(directory.file("plain.png")) != expected);
}

TEST_CASE("A thumbnail of a shot whose sidecar holds spots is the library's render of them",
          "[spots][e2e][app][thumbnailworker]") {
    const test::TempDir folder;
    // A fresh cache, so that what arrives is rendered and not read back from a JPEG.
    const test::TempDir cacheRoot;
    const auto spottedShot = copyFixture(folder, "linear-32x24-neutral.dng", "spotted.dng");
    const auto plainShot = copyFixture(folder, "linear-32x24-neutral.dng", "plain.dng");
    writeSidecar(openPhoto(spottedShot).with(spotted(spottedShot)));

    ThumbnailCollector collector;
    app::ThumbnailWorker worker(app::ThumbnailCache(cacheRoot.path()), collector.callback(), false);
    worker.setShots({spottedShot, plainShot});
    // The fixtures carry no camera preview, so each shot delivers its developed picture alone.
    REQUIRE(waitUntil([&] { return collector.count() == 2 && worker.pendingJobs() == 0; }));
    const auto results = collector.results();
    const auto* withSpots = developedOf(results, spottedShot);
    const auto* without = developedOf(results, plainShot);
    REQUIRE(withSpots != nullptr);
    REQUIRE(without != nullptr);

    // What the worker renders, step by step.
    const DevelopState state = openPhoto(spottedShot).state();
    ImageBuffer source = loadImage(spottedShot, discardedDiagnostics(), {.halfSize = true});
    RenderRequest request;
    request.size =
        RenderRequest::FitInside{app::ThumbnailCache::maxEdge, app::ThumbnailCache::maxEdge};
    const int level = pyramidLevelFor(source.size(), source.orientation(), state, request);
    for (int i = 0; i < level; ++i) {
        source = halved(source);
    }
    const QImage expected = app::toDisplayImage(develop(source, state, LensCorrection{}, request));

    REQUIRE(withSpots->image == expected);
    REQUIRE(withSpots->image != without->image);
}

TEST_CASE("A snapshot thumbnail renders its recipe's spots", "[spots][e2e][snapshotthumbnails]") {
    const test::TempDir directory;
    const auto raw = copyFixture(directory, "linear-32x24-neutral.dng", "frame.dng");
    const NegativeSettings negative = openPhoto(raw).negative();

    const auto with = renderSnapshotThumbnail(
        raw, SnapshotRecipe{.id = SnapshotId{1}, .state = spotted(raw), .negative = negative});
    const auto without = renderSnapshotThumbnail(
        raw,
        SnapshotRecipe{.id = SnapshotId{1}, .state = openPhoto(raw).state(), .negative = negative});
    REQUIRE(with.has_value());
    REQUIRE(without.has_value());
    REQUIRE(with->jpeg != without->jpeg);
}
