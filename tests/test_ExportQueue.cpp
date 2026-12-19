#include "AppSettings.h"
#include "ExportQueue.h"
#include "support/FakeRenderDevice.h"
#include "support/Fixtures.h"
#include "support/LensFixtures.h"
#include "support/Lensfun.h"
#include "support/TempDir.h"
#include "support/TestImages.h"

#include <Develop.h>
#include <ExifInfo.h>
#include <ExportBatch.h>
#include <ExportNaming.h>
#include <ImageExport.h>
#include <ImageImport.h>
#include <LensResolution.h>
#include <Photo.h>
#include <Sidecar.h>

#include <QImage>
#include <QString>

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace arraw;
using namespace std::chrono_literals;

namespace {

/// Bound on every wait, so a hang fails the test instead of the run.
constexpr auto timeout = 60s;

/// Results and ends of jobs delivered by a queue's callbacks, collected for the test thread.
class Collector {
public:
    /// One end of a job: its identifier, and how many results had arrived before it.
    struct Finished {
        std::uint64_t id;
        std::size_t resultsBefore;
    };

    /// Callback to give the queue.
    [[nodiscard]] std::function<void(app::ExportResult)> callback() {
        return [this](app::ExportResult result) {
            {
                const std::scoped_lock lock(mutex_);
                results_.push_back(std::move(result));
            }
            changed_.notify_all();
        };
    }

    /// Callback for the ends of jobs to give the queue.
    [[nodiscard]] app::ExportFinishedCallback finishedCallback() {
        return [this](std::uint64_t id) {
            {
                const std::scoped_lock lock(mutex_);
                finished_.push_back({id, results_.size()});
            }
            changed_.notify_all();
        };
    }

    /// Waits until @p count results have arrived.
    [[nodiscard]] bool waitFor(std::size_t count) {
        std::unique_lock lock(mutex_);
        return changed_.wait_for(lock, timeout, [&] { return results_.size() >= count; });
    }

    /// Waits until @p count jobs have said they finished.
    [[nodiscard]] bool waitForFinished(std::size_t count) {
        std::unique_lock lock(mutex_);
        return changed_.wait_for(lock, timeout, [&] { return finished_.size() >= count; });
    }

    [[nodiscard]] std::vector<app::ExportResult> results() {
        const std::scoped_lock lock(mutex_);
        return results_;
    }

    [[nodiscard]] std::vector<Finished> finished() {
        const std::scoped_lock lock(mutex_);
        return finished_;
    }

private:
    std::mutex mutex_;
    std::condition_variable changed_;
    std::vector<app::ExportResult> results_;
    std::vector<Finished> finished_;
};

/// A queue on the CPU reporting to @p collector, with @p onProgress for the files' progress.
std::unique_ptr<app::ExportQueue> queueFor(Collector& collector,
                                           app::ExportProgressCallback onProgress = {}) {
    return std::make_unique<app::ExportQueue>(
        collector.callback(), DevicePolicy{.preference = DevicePreference::Cpu},
        RenderDeviceFactory{}, app::LensDatabaseSource{}, currentDeviceEnvironment(),
        std::move(onProgress), collector.finishedCallback());
}

/// Gate that holds the worker until the test opens it.
class Gate {
public:
    /// Marks that the worker has arrived, and holds it until open() or the timeout.
    void hold() {
        std::unique_lock lock(mutex_);
        arrived_ = true;
        changed_.notify_all();
        changed_.wait_for(lock, timeout, [&] { return open_; });
    }

    /// Waits until the worker is held.
    [[nodiscard]] bool waitArrived() {
        std::unique_lock lock(mutex_);
        return changed_.wait_for(lock, timeout, [&] { return arrived_; });
    }

    /// Lets the worker go.
    void open() {
        {
            const std::scoped_lock lock(mutex_);
            open_ = true;
        }
        changed_.notify_all();
    }

private:
    std::mutex mutex_;
    std::condition_variable changed_;
    bool arrived_ = false;
    bool open_ = false;
};

std::shared_ptr<const ImageBuffer> makeSource() {
    return std::make_shared<const ImageBuffer>(
        test::rainbow({64, 32}, PixelFormat::RgbaF32, workingEncoding));
}

/// A spec writing @p format, carrying no metadata.
std::shared_ptr<ExportSpec> specOf(ImageFileFormat format) {
    auto spec = std::make_shared<ExportSpec>();
    spec->options.format = format;
    spec->metadata = std::nullopt;
    return spec;
}

/// An item of @p input written to @p destination, with @p photo as its document when given.
ExportItem itemOf(std::filesystem::path input, std::filesystem::path destination,
                  const std::optional<Photo>& photo = std::nullopt) {
    ExportItem item;
    item.input = std::move(input);
    if (photo) {
        item.document = OpenDocument{
            .photo = *photo, .snapshots = {}, .savedBase = std::nullopt, .unreadableSnapshots = 0};
    }
    item.destination = std::move(destination);
    return item;
}

/// An item of the window's pixels, standing for @p input, which is read only for its metadata.
ExportItem pixelsTo(const std::filesystem::path& path, std::filesystem::path input = {}) {
    if (input.empty()) {
        // A photograph that is never read: the document and the pixels are given.
        input = std::filesystem::path(path).replace_extension(".dng");
    }
    const Photo photo(input, ImageMetadata{ImageSize{64, 32}, workingEncoding}, DevelopState{});
    ExportItem item = itemOf(input, path, photo);
    item.pixels = SharedPixels{makeSource(), decodeOptionsFor(photo, false)};
    return item;
}

/// A job of items sharing one spec.
app::ExportJob jobOf(std::vector<ExportItem> items, std::shared_ptr<const ExportSpec> spec) {
    return {.items = std::move(items), .spec = std::move(spec)};
}

/// A job of the window's pixels alone, written as @p format.
app::ExportJob jobTo(const std::filesystem::path& path, ImageFileFormat format) {
    return jobOf({pixelsTo(path)}, specOf(format));
}

QImage load(const std::filesystem::path& path) {
    return QImage(QString::fromStdU16String(path.u16string()));
}

} // namespace

TEST_CASE("Exports run in order and write files that load back", "[app][export][queue]") {
    const test::TempDir dir;
    Collector collector;
    app::ExportQueue queue(collector.callback(), DevicePolicy{.preference = DevicePreference::Cpu});

    const auto png = dir.file("a.png");
    const auto tiff = dir.file("b.tif");
    auto resizing = specOf(ImageFileFormat::Tiff);
    resizing->request.size = RenderRequest::FitInside{32, 32};
    app::ExportJob resized = jobOf({pixelsTo(tiff)}, resizing);
    const auto first = queue.enqueue(jobTo(png, ImageFileFormat::Png));
    const auto second = queue.enqueue(std::move(resized));

    REQUIRE(collector.waitFor(2));
    const auto results = collector.results();
    REQUIRE(results[0].id == first);
    REQUIRE(results[1].id == second);
    REQUIRE(results[0].error.empty());
    REQUIRE(results[1].error.empty());
    REQUIRE_FALSE(results[0].onGpu);
    REQUIRE(results[0].path == png);

    const QImage a = load(png);
    REQUIRE_FALSE(a.isNull());
    REQUIRE(a.width() == 64);
    REQUIRE(a.height() == 32);
    const QImage b = load(tiff);
    REQUIRE_FALSE(b.isNull());
    REQUIRE(b.width() == 32);
    REQUIRE(b.height() == 16);
}

TEST_CASE("An export job carries the chosen metadata", "[app][export][queue][metadata]") {
    const test::TempDir dir;
    Collector collector;
    app::ExportQueue queue(collector.callback(), DevicePolicy{.preference = DevicePreference::Cpu});

    const auto carried = dir.file("carried.jpg");
    const auto location = dir.file("location.jpg");
    const auto none = dir.file("none.jpg");
    const auto source = test::fixture("exif-32x24.dng");
    const auto carrying = [&](const std::filesystem::path& path, MetadataSelection selection) {
        auto spec = specOf(ImageFileFormat::Jpeg);
        spec->metadata = selection;
        return jobOf({pixelsTo(path, source)}, spec);
    };
    queue.enqueue(carrying(carried, {}));
    queue.enqueue(carrying(location, {.location = true}));
    queue.enqueue(carrying(none, {.capture = false, .location = false, .descriptive = false}));

    REQUIRE(collector.waitFor(3));
    for (const auto& result : collector.results()) {
        REQUIRE(result.error.empty());
    }
    const ExifInfo info = readExif(carried);
    REQUIRE(info.model == "Fixture One");
    REQUIRE_FALSE(info.gps);
    REQUIRE(readExif(location).gps);
    const ExifInfo empty = readExif(none);
    REQUIRE_FALSE(empty.make);
    REQUIRE_FALSE(empty.model);
    REQUIRE_FALSE(empty.gps);
}

TEST_CASE("An export whose metadata cannot be read succeeds and carries the warning",
          "[app][export][queue][metadata]") {
    const test::TempDir dir;
    Collector collector;
    app::ExportQueue queue(collector.callback(), DevicePolicy{.preference = DevicePreference::Cpu});
    const auto path = dir.file("out.jpg");
    auto carrying = specOf(ImageFileFormat::Jpeg);
    carrying->metadata = MetadataSelection{};
    queue.enqueue(jobOf({pixelsTo(path, dir.file("absent.dng"))}, carrying));
    app::ExportJob fine = jobTo(dir.file("fine.jpg"), ImageFileFormat::Jpeg);
    queue.enqueue(std::move(fine));

    REQUIRE(collector.waitFor(2));
    const auto results = collector.results();
    REQUIRE(results[0].error.empty());
    REQUIRE(std::filesystem::exists(path));
    REQUIRE(results[0].warnings.size() == 1);
    REQUIRE(results[0].warnings.front().find("without some metadata") != std::string::npos);
    REQUIRE(results[1].warnings.empty());
}

TEST_CASE("A failing export reports, and the next one still runs", "[app][export][queue]") {
    const test::TempDir dir;
    Collector collector;
    app::ExportQueue queue(collector.callback(), DevicePolicy{.preference = DevicePreference::Cpu});

    (void)queue.enqueue(jobTo(dir.path() / "missing" / "a.png", ImageFileFormat::Png));
    (void)queue.enqueue(jobTo(dir.file("b.png"), ImageFileFormat::Png));

    REQUIRE(collector.waitFor(2));
    const auto results = collector.results();
    REQUIRE_FALSE(results[0].error.empty());
    REQUIRE(results[1].error.empty());
    REQUIRE_FALSE(load(dir.file("b.png")).isNull());
}

TEST_CASE("A job without a photograph fails rather than crashing", "[app][export][queue]") {
    const test::TempDir dir;
    Collector collector;
    app::ExportQueue queue(collector.callback(), DevicePolicy{.preference = DevicePreference::Cpu});
    (void)queue.enqueue(jobOf({itemOf({}, dir.file("a.png"))}, specOf(ImageFileFormat::Png)));

    REQUIRE(collector.waitFor(1));
    REQUIRE_FALSE(collector.results()[0].error.empty());
}

TEST_CASE("Dropping the queued jobs leaves the others", "[app][export][queue]") {
    const test::TempDir dir;
    Collector collector;
    std::size_t dropped = 0;
    {
        app::ExportQueue queue(collector.callback(),
                               DevicePolicy{.preference = DevicePreference::Cpu});
        for (int i = 0; i < 20; ++i) {
            (void)queue.enqueue(
                jobTo(dir.file("p" + std::to_string(i) + ".png"), ImageFileFormat::Png));
        }
        dropped = queue.cancelQueued();
        REQUIRE(dropped <= 20);
        // Those not dropped have started or are about to; each still reports.
        REQUIRE(collector.waitFor(20 - dropped));
    }
    REQUIRE(collector.results().size() == 20 - dropped);
}

TEST_CASE("Destroying a queue with jobs pending returns and leaves no partial file",
          "[app][export][queue]") {
    const test::TempDir dir;
    Collector collector;
    {
        app::ExportQueue queue(collector.callback(),
                               DevicePolicy{.preference = DevicePreference::Cpu});
        for (int i = 0; i < 20; ++i) {
            (void)queue.enqueue(
                jobTo(dir.file("p" + std::to_string(i) + ".png"), ImageFileFormat::Png));
        }
    }
    const std::size_t reported = collector.results().size();
    std::size_t files = 0;
    for (const auto& entry : std::filesystem::directory_iterator(dir.path())) {
        // A temporary of an unfinished write would not be named *.png.
        REQUIRE(entry.path().extension() == ".png");
        REQUIRE_FALSE(load(entry.path()).isNull());
        ++files;
    }
    REQUIRE(files == reported);
    REQUIRE(reported < 20);
}

TEST_CASE("Desktop CPU preference overrides automatic export rendering",
          "[app][export][queue][settings]") {
    const test::TempDir directory;
    Collector collector;
    app::ExportQueue queue(
        collector.callback(),
        app::appDevicePolicy({.cpuOnly = true, .gpu = std::nullopt}, DeviceEnvironment{}),
        app::appDeviceFactory({.cpuOnly = true, .gpu = std::nullopt}));
    const auto path = directory.file("cpu.png");
    queue.enqueue(jobTo(path, ImageFileFormat::Png));
    REQUIRE(collector.waitFor(1));
    const auto result = collector.results().front();
    REQUIRE(result.error.empty());
    REQUIRE_FALSE(result.onGpu);
    REQUIRE(result.fallbackReason.empty());
    REQUIRE_FALSE(load(path).isNull());
}

TEST_CASE("A queue with a failing fake device exports on the CPU and says why in the app's words",
          "[app][export][queue][device]") {
    const test::TempDir directory;
    Collector collector;
    test::FakeDeviceControl control;
    control.throwOnDevelop = true;
    app::ExportQueue queue(collector.callback(), DevicePolicy{.preference = DevicePreference::Gpu},
                           test::fakeDeviceFactory(control), {}, DeviceEnvironment{});
    const auto path = directory.file("fallback.png");
    queue.enqueue(jobTo(path, ImageFileFormat::Png));
    REQUIRE(collector.waitFor(1));
    const auto result = collector.results().front();
    REQUIRE(result.error.empty());
    REQUIRE_FALSE(result.onGpu);
    REQUIRE(result.fallbackReason == "fake device failure");
    REQUIRE_FALSE(load(path).isNull());
}

TEST_CASE("A job without a source decodes the file with the job's negative",
          "[app][export][queue][negative]") {
    const test::TempDir dir;
    Collector collector;
    app::ExportQueue queue(collector.callback(), DevicePolicy{.preference = DevicePreference::Cpu});
    const std::filesystem::path input = test::fixture("bayer-detail-32x24.dng");

    const auto exportOf = [&](const char* name, NegativeSettings negative, bool shared) {
        const Photo photo = openPhoto(input).with(negative);
        ExportItem item = itemOf(input, dir.file(name), photo);
        if (shared) {
            // What the window shares when its pixels were decoded with the job's negative.
            const DecodeOptions options = decodeOptionsFor(photo, false);
            item.pixels = SharedPixels{std::make_shared<const ImageBuffer>(
                                           loadImage(input, discardedDiagnostics(), options)),
                                       options};
        }
        return jobOf({std::move(item)}, specOf(ImageFileFormat::Png));
    };
    (void)queue.enqueue(exportOf("vng.png", {Demosaic::Vng}, false));
    (void)queue.enqueue(exportOf("ahd.png", {Demosaic::Ahd}, false));
    (void)queue.enqueue(exportOf("shared.png", {Demosaic::Ahd}, true));
    REQUIRE(collector.waitFor(3));
    for (const auto& result : collector.results()) {
        REQUIRE(result.error.empty());
    }
    const QImage vng = load(dir.file("vng.png"));
    const QImage ahd = load(dir.file("ahd.png"));
    REQUIRE_FALSE(vng.isNull());
    CHECK(vng != ahd);
    CHECK(load(dir.file("shared.png")) == ahd);
}

TEST_CASE("A job decodes a file with no mosaic as the options say, whatever the demosaic",
          "[app][export][queue][negative]") {
    const test::TempDir dir;
    Collector collector;
    app::ExportQueue queue(collector.callback(), DevicePolicy{.preference = DevicePreference::Cpu});
    const std::filesystem::path input = test::fixture("testcard-61x41-srgb8.png");

    for (const auto& [name, demosaic] :
         {std::pair{"ahd.png", Demosaic::Ahd}, std::pair{"vng.png", Demosaic::Vng}}) {
        const Photo photo(input, readImageMetadata(input), NegativeSettings{.demosaic = demosaic},
                          DevelopState{});
        (void)queue.enqueue(
            jobOf({itemOf(input, dir.file(name), photo)}, specOf(ImageFileFormat::Png)));
    }
    REQUIRE(collector.waitFor(2));
    for (const auto& result : collector.results()) {
        REQUIRE(result.error.empty());
    }
    CHECK(load(dir.file("vng.png")) == load(dir.file("ahd.png")));
}

TEST_CASE("An export queued after a lens toggle applies the corrections, and says what it left out",
          "[app][export][queue][lens][lensfun]") {
    ARRAW_REQUIRE_LENSFUN_OR_SKIP();
    const test::TempDir dir;
    const auto raw = dir.file("frame.dng");
    std::filesystem::copy_file(test::fixture("lens-canon-32x24.dng"), raw);
    Collector collector;
    app::ExportQueue queue(collector.callback(), DevicePolicy{.preference = DevicePreference::Cpu},
                           {}, []() -> const LensDatabase& { return test::fixtureDatabase(); });

    const auto exported = [&](const Photo& photo, const char* name) {
        const auto count = collector.results().size();
        queue.enqueue(
            jobOf({itemOf(photo.path(), dir.file(name), photo)}, specOf(ImageFileFormat::Png)));
        REQUIRE(collector.waitFor(count + 1));
        const app::ExportResult result = collector.results().back();
        REQUIRE(result.error.empty());
        return result;
    };

    const Photo plain = openPhoto(raw);
    NegativeSettings negative = plain.negative();
    negative.lens.distortion = true;
    negative.lens.vignettingAmount = profileVignettingAmount;
    negative.lens.lateralCa = true;
    const app::ExportResult off = exported(plain, "off.png");
    const app::ExportResult on = exported(plain.with(negative), "on.png");
    CHECK(off.lensNotices.empty());
    CHECK(on.lensNotices.empty());
    // The corrections are in the file, and it is the library's render.
    REQUIRE(load(dir.file("on.png")) != load(dir.file("off.png")));
    const Photo corrected = plain.with(negative);
    const LensCorrection lens = lensCorrectionFor(corrected, test::fixtureDatabase());
    REQUIRE(lens.active());
    exportImage(develop(loadImage(raw), corrected.state(), lens, {}), dir.file("library.png"), {});
    CHECK(load(dir.file("on.png")) == load(dir.file("library.png")));

    // A lens the database does not list: the export goes ahead, uncorrected, and says why.
    ImageMetadata unknown = plain.metadata();
    unknown.lens.lensNames = {"Nonexistent 1mm f/0.1"};
    const Photo lost(raw, unknown, negative, plain.state());
    const app::ExportResult missing = exported(lost, "missing.png");
    CHECK(missing.lensNotices.size() == 1);
    CHECK(load(dir.file("missing.png")) == load(dir.file("off.png")));

    // A lens the database lists without a calibration for what was asked is told as well.
    ImageMetadata bare = plain.metadata();
    bare.lens.lensNames = {"Sigma 18-35mm F1.8 DC HSM"};
    bare.lens.minFocal = 18.0;
    bare.lens.maxFocal = 35.0;
    bare.lens.maxAperture = 1.8;
    bare.lens.focalLength = 24.0;
    NegativeSettings vignettingOnly = plain.negative();
    vignettingOnly.lens.vignettingAmount = profileVignettingAmount;
    const Photo uncalibrated(raw, bare, vignettingOnly, plain.state());
    const app::ExportResult skipped = exported(uncalibrated, "uncalibrated.png");
    REQUIRE(skipped.lensNotices.size() == 1);
    CHECK(skipped.lensNotices.front().find("vignetting") != std::string::npos);
}

TEST_CASE("An item without a document develops with the sidecar's state",
          "[app][export][queue][saved]") {
    const test::TempDir dir;
    Collector collector;
    app::ExportQueue queue(collector.callback(), DevicePolicy{.preference = DevicePreference::Cpu});
    const std::filesystem::path plain = dir.file("plain.dng");
    const std::filesystem::path bright = dir.file("bright.dng");
    for (const auto& path : {plain, bright}) {
        std::filesystem::copy_file(test::fixture("bayer-32x24.dng"), path);
    }
    const Photo bare = openPhoto(bright);
    DevelopState state = bare.state();
    state.settings.tone.exposure = 2.0F;
    writeSidecar(Photo(bright, bare.metadata(), state, PhotoMarks{.rating = 4}));

    const auto saved = [&](const std::filesystem::path& input, const char* name) {
        auto spec = specOf(ImageFileFormat::Png);
        spec->metadata = MetadataSelection{};
        return jobOf({itemOf(input, dir.file(name))}, spec);
    };
    (void)queue.enqueue(saved(plain, "plain.png"));
    (void)queue.enqueue(saved(bright, "bright.png"));
    REQUIRE(collector.waitFor(2));
    for (const auto& result : collector.results()) {
        REQUIRE(result.error.empty());
    }
    const QImage a = load(dir.file("plain.png"));
    const QImage b = load(dir.file("bright.png"));
    REQUIRE_FALSE(a.isNull());
    CHECK(qGray(b.pixel(16, 12)) > qGray(a.pixel(16, 12)));
}

TEST_CASE("An item without a document fails on a file that is not a photograph",
          "[app][export][queue][saved]") {
    const test::TempDir dir;
    Collector collector;
    app::ExportQueue queue(collector.callback(), DevicePolicy{.preference = DevicePreference::Cpu});
    (void)queue.enqueue(jobOf({itemOf(dir.file("missing.dng"), dir.file("out.png"))},
                              specOf(ImageFileFormat::Png)));
    REQUIRE(collector.waitFor(1));
    CHECK_FALSE(collector.results().front().error.empty());
    CHECK_FALSE(std::filesystem::exists(dir.file("out.png")));
}

TEST_CASE("A batch job reports each file and shares one spec", "[app][export][queue][batch]") {
    const test::TempDir dir;
    Collector collector;
    app::ExportQueue queue(collector.callback(), DevicePolicy{.preference = DevicePreference::Cpu});
    auto spec = specOf(ImageFileFormat::Png);
    spec->request.size = RenderRequest::FitInside{32, 32};
    const std::shared_ptr<const ExportSpec> shared = spec;

    const auto batch = queue.enqueue(jobOf(
        {pixelsTo(dir.file("a.png")), pixelsTo(dir.file("b.png")), pixelsTo(dir.file("c.png"))},
        shared));
    const auto single = queue.enqueue(jobOf({pixelsTo(dir.file("d.png"))}, shared));

    REQUIRE(collector.waitFor(4));
    const auto results = collector.results();
    REQUIRE(results.size() == 4);
    for (std::size_t i = 0; i < 3; ++i) {
        CHECK(results[i].id == batch);
        CHECK(results[i].index == i);
        CHECK(results[i].status == ExportStatus::Written);
        CHECK(results[i].error.empty());
    }
    CHECK(results[3].id == single);
    CHECK(results[3].index == 0);
    CHECK(results[0].path == dir.file("a.png"));
    CHECK(results[2].path == dir.file("c.png"));
    for (const char* name : {"a.png", "b.png", "c.png", "d.png"}) {
        const QImage image = load(dir.file(name));
        REQUIRE_FALSE(image.isNull());
        CHECK(image.width() == 32);
        CHECK(image.height() == 16);
    }
    // The queue gives its lens database to its own copy, not to the spec it shares.
    CHECK_FALSE(shared->lensDatabase);
}

TEST_CASE("Cancelling a running batch finishes the current file and cancels the rest",
          "[app][export][queue][batch]") {
    const test::TempDir dir;
    const test::TempDir out;
    std::vector<ExportItem> items;
    for (const char* name : {"a.dng", "b.dng", "c.dng"}) {
        std::filesystem::copy_file(test::fixture("linear-32x24-neutral.dng"), dir.file(name));
        ExportItem item; // Named by the spec.
        item.input = dir.file(name);
        items.push_back(std::move(item));
    }
    auto spec = specOf(ImageFileFormat::Png);
    spec->naming = {.folder = out.path(), .format = ImageFileFormat::Png};

    // The first file's progress holds the worker until the test has cancelled.
    std::mutex mutex;
    std::condition_variable changed;
    bool started = false;
    bool released = false;
    const auto onProgress = [&](std::uint64_t, std::size_t index, std::size_t, const Progress&) {
        if (index != 0) {
            return;
        }
        std::unique_lock lock(mutex);
        started = true;
        changed.notify_all();
        changed.wait_for(lock, timeout, [&] { return released; });
    };
    Collector collector;
    std::size_t dropped = 0;
    {
        app::ExportQueue queue(collector.callback(),
                               DevicePolicy{.preference = DevicePreference::Cpu}, {}, {},
                               currentDeviceEnvironment(), onProgress);
        const auto running = queue.enqueue(jobOf(items, spec));
        (void)queue.enqueue(jobTo(out.file("queued.png"), ImageFileFormat::Png));
        {
            std::unique_lock lock(mutex);
            REQUIRE(changed.wait_for(lock, timeout, [&] { return started; }));
        }
        dropped = queue.cancelQueued();
        {
            const std::scoped_lock lock(mutex);
            released = true;
        }
        changed.notify_all();
        REQUIRE(collector.waitFor(3));
        const auto results = collector.results();
        CHECK(results[0].id == running);
        CHECK(results[0].status == ExportStatus::Written);
        CHECK(results[1].status == ExportStatus::Cancelled);
        CHECK(results[1].index == 1);
        CHECK(results[2].status == ExportStatus::Cancelled);
        CHECK(results[2].index == 2);
    }
    CHECK(dropped == 1);
    // The dropped job never reports, and nothing after the first file was written.
    CHECK(collector.results().size() == 3);
    CHECK(std::filesystem::exists(out.file("a.png")));
    CHECK_FALSE(std::filesystem::exists(out.file("b.png")));
    CHECK_FALSE(std::filesystem::exists(out.file("c.png")));
    CHECK_FALSE(std::filesystem::exists(out.file("queued.png")));
}

TEST_CASE("A file that appears after preflight is skipped under Skip",
          "[app][export][queue][batch]") {
    const test::TempDir dir;
    const std::vector<ExportItem> items{pixelsTo(dir.file("a.png")), pixelsTo(dir.file("b.png"))};
    const ExportNaming naming{.folder = dir.path(), .format = ImageFileFormat::Png};
    for (const PreflightEntry& entry : preflightExports(items, naming)) {
        REQUIRE(entry.state == PreflightState::Ready);
    }
    auto spec = specOf(ImageFileFormat::Png);
    spec->collisions = CollisionPolicy::Skip;

    // b.png appears once a.png is written, before b's turn: the worker reports a file before it
    // starts the next.
    Collector collector;
    const auto collect = collector.callback();
    app::ExportQueue queue(
        [&](app::ExportResult result) {
            if (result.index == 0) {
                std::ofstream(dir.file("b.png")) << "x";
            }
            collect(std::move(result));
        },
        DevicePolicy{.preference = DevicePreference::Cpu});
    (void)queue.enqueue(jobOf(items, spec));

    REQUIRE(collector.waitFor(2));
    const auto results = collector.results();
    CHECK(results[0].status == ExportStatus::Written);
    CHECK(results[1].status == ExportStatus::Skipped);
    CHECK(results[1].problem == ExportProblem::DestinationExists);
    CHECK(results[1].error.empty());
    CHECK(std::filesystem::file_size(dir.file("b.png")) == 1);
    CHECK_FALSE(load(dir.file("a.png")).isNull());
}

TEST_CASE("A job says it finished once, after its last result", "[app][export][queue][finished]") {
    const test::TempDir dir;
    Collector collector;
    const auto queue = queueFor(collector);
    const auto first = queue->enqueue(jobOf(
        {pixelsTo(dir.file("a.png")), pixelsTo(dir.file("b.png"))}, specOf(ImageFileFormat::Png)));
    // A job without settings fails each file, and still finishes.
    const auto unset = queue->enqueue(jobOf({pixelsTo(dir.file("c.png"))}, nullptr));
    REQUIRE(collector.waitForFinished(2));
    const auto finished = collector.finished();
    REQUIRE(finished.size() == 2);
    CHECK(finished[0].id == first);
    CHECK(finished[0].resultsBefore == 2);
    CHECK(finished[1].id == unset);
    CHECK(finished[1].resultsBefore == 3);
    CHECK(collector.results()[2].status == ExportStatus::Failed);
}

TEST_CASE("A photograph listed twice in a job reports once, then the job finishes",
          "[app][export][queue][finished]") {
    const test::TempDir dir;
    const std::filesystem::path input = dir.file("frame.dng");
    std::filesystem::copy_file(test::fixture("bayer-32x24.dng"), input);
    Collector collector;
    const auto queue = queueFor(collector);
    const auto id = queue->enqueue(
        jobOf({itemOf(input, dir.file("first.png")), itemOf(input, dir.file("second.png"))},
              specOf(ImageFileFormat::Png)));
    REQUIRE(collector.waitForFinished(1));
    // A later job, so that anything still coming of the first would have arrived.
    const auto later = queue->enqueue(jobTo(dir.file("later.png"), ImageFileFormat::Png));
    REQUIRE(collector.waitForFinished(2));

    const auto results = collector.results();
    REQUIRE(results.size() == 2);
    CHECK(results[0].id == id);
    CHECK(results[0].index == 0);
    CHECK(results[0].status == ExportStatus::Written);
    CHECK(results[1].id == later);
    const auto finished = collector.finished();
    REQUIRE(finished.size() == 2);
    CHECK(finished[0].id == id);
    CHECK(finished[0].resultsBefore == 1);
    CHECK(finished[1].id == later);
    CHECK(std::filesystem::exists(dir.file("first.png")));
    CHECK_FALSE(std::filesystem::exists(dir.file("second.png")));
}

TEST_CASE("A batch item whose sidecar cannot be read fails, and the others export",
          "[app][export][queue][batch]") {
    const test::TempDir dir;
    const test::TempDir out;
    for (const char* name : {"a.dng", "b.dng", "c.dng"}) {
        std::filesystem::copy_file(test::fixture("bayer-32x24.dng"), dir.file(name));
    }
    std::ofstream(sidecarPath(dir.file("b.dng"))) << "this is not xml <<<";
    Collector collector;
    const auto queue = queueFor(collector);
    const auto id = queue->enqueue(jobOf({itemOf(dir.file("a.dng"), out.file("a.png")),
                                          itemOf(dir.file("b.dng"), out.file("b.png")),
                                          itemOf(dir.file("c.dng"), out.file("c.png"))},
                                         specOf(ImageFileFormat::Png)));
    REQUIRE(collector.waitForFinished(1));
    const auto results = collector.results();
    REQUIRE(results.size() == 3);
    CHECK(results[0].status == ExportStatus::Written);
    CHECK(results[1].index == 1);
    CHECK(results[1].status == ExportStatus::Failed);
    CHECK(results[1].problem == ExportProblem::SidecarUnreadable);
    CHECK_FALSE(results[1].error.empty());
    CHECK(results[2].status == ExportStatus::Written);
    CHECK(collector.finished().front().id == id);
    CHECK(std::filesystem::exists(out.file("a.png")));
    CHECK_FALSE(std::filesystem::exists(out.file("b.png")));
    CHECK(std::filesystem::exists(out.file("c.png")));
}

TEST_CASE("Destroying the queue during a job reports neither the files it cut off nor the end",
          "[app][export][queue][finished]") {
    const test::TempDir dir;
    Collector collector;
    // The first file's result holds the worker until the destructor has asked it to stop.
    std::mutex mutex;
    std::condition_variable changed;
    bool held = false;
    bool destroying = false;
    const auto collect = collector.callback();
    auto queue = std::make_unique<app::ExportQueue>(
        [&](app::ExportResult result) {
            if (result.index == 0) {
                std::unique_lock lock(mutex);
                held = true;
                changed.notify_all();
                changed.wait_for(lock, timeout, [&] { return destroying; });
                // The destructor asks for the stop as it starts; give it the time to. The test
                // depends on this timing: a slower destructor lets the next file start.
                lock.unlock();
                std::this_thread::sleep_for(200ms);
            }
            collect(std::move(result));
        },
        DevicePolicy{.preference = DevicePreference::Cpu}, RenderDeviceFactory{},
        app::LensDatabaseSource{}, currentDeviceEnvironment(), app::ExportProgressCallback{},
        collector.finishedCallback());
    std::vector<ExportItem> items;
    for (const char* name : {"a.png", "b.png", "c.png", "d.png"}) {
        items.push_back(pixelsTo(dir.file(name)));
    }
    (void)queue->enqueue(jobOf(std::move(items), specOf(ImageFileFormat::Png)));
    {
        std::unique_lock lock(mutex);
        REQUIRE(changed.wait_for(lock, timeout, [&] { return held; }));
    }
    {
        const std::scoped_lock lock(mutex);
        destroying = true;
    }
    changed.notify_all();
    queue.reset();

    const auto results = collector.results();
    REQUIRE(results.size() == 1);
    CHECK(results[0].index == 0);
    CHECK(results[0].status == ExportStatus::Written);
    CHECK(collector.finished().empty());
    CHECK_FALSE(std::filesystem::exists(dir.file("b.png")));
    CHECK_FALSE(std::filesystem::exists(dir.file("d.png")));
}

TEST_CASE("Cancelling finishes the running job and each waiting one once",
          "[app][export][queue][finished]") {
    const test::TempDir dir;
    for (const char* name : {"a.dng", "b.dng"}) {
        std::filesystem::copy_file(test::fixture("linear-32x24-neutral.dng"), dir.file(name));
    }
    Gate gate;
    Collector collector;
    const auto queue =
        queueFor(collector, [&](std::uint64_t, std::size_t index, std::size_t, const Progress&) {
            if (index == 0) {
                gate.hold();
            }
        });
    const auto running = queue->enqueue(jobOf({itemOf(dir.file("a.dng"), dir.file("a.png")),
                                               itemOf(dir.file("b.dng"), dir.file("b.png"))},
                                              specOf(ImageFileFormat::Png)));
    const auto waiting = queue->enqueue(jobTo(dir.file("c.png"), ImageFileFormat::Png));
    const auto alsoWaiting = queue->enqueue(jobTo(dir.file("d.png"), ImageFileFormat::Png));
    REQUIRE(gate.waitArrived());
    CHECK(queue->cancelQueued() == 2);
    gate.open();
    REQUIRE(collector.waitForFinished(3));
    // A job queued afterwards runs, and marks the point by which nothing else may come.
    const auto after = queue->enqueue(jobTo(dir.file("e.png"), ImageFileFormat::Png));
    REQUIRE(collector.waitForFinished(4));

    const auto results = collector.results();
    REQUIRE(results.size() == 3);
    CHECK(results[0].id == running);
    CHECK(results[0].status == ExportStatus::Written);
    CHECK(results[1].id == running);
    CHECK(results[1].status == ExportStatus::Cancelled);
    CHECK(results[2].id == after);
    const auto finished = collector.finished();
    REQUIRE(finished.size() == 4);
    CHECK(finished[0].id == running);
    CHECK(finished[0].resultsBefore == 2);
    CHECK(finished[1].id == waiting);
    CHECK(finished[2].id == alsoWaiting);
    CHECK(finished[3].id == after);
    CHECK_FALSE(std::filesystem::exists(dir.file("c.png")));
}
