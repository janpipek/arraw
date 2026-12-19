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
#include <filesystem>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

using namespace arraw;
using namespace std::chrono_literals;

namespace {

/// Bound on every wait, so a hang fails the test instead of the run.
constexpr auto timeout = 60s;

/// Results delivered by a queue's callback, collected for the test thread.
class Collector {
public:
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

    /// Waits until @p count results have arrived.
    [[nodiscard]] bool waitFor(std::size_t count) {
        std::unique_lock lock(mutex_);
        return changed_.wait_for(lock, timeout, [&] { return results_.size() >= count; });
    }

    [[nodiscard]] std::vector<app::ExportResult> results() {
        const std::scoped_lock lock(mutex_);
        return results_;
    }

private:
    std::mutex mutex_;
    std::condition_variable changed_;
    std::vector<app::ExportResult> results_;
};

std::shared_ptr<const ImageBuffer> makeSource() {
    return std::make_shared<const ImageBuffer>(
        test::rainbow({64, 32}, PixelFormat::RgbaF32, workingEncoding));
}

app::ExportJob jobTo(const std::filesystem::path& path, ImageFileFormat format) {
    app::ExportJob job;
    job.source = makeSource();
    job.options.format = format;
    job.path = path;
    return job;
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
    app::ExportJob resized = jobTo(tiff, ImageFileFormat::Tiff);
    resized.request.size = RenderRequest::FitInside{32, 32};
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
    app::ExportJob a = jobTo(carried, ImageFileFormat::Jpeg);
    a.metadata = ExportMetadata{.source = source};
    app::ExportJob b = jobTo(location, ImageFileFormat::Jpeg);
    b.metadata = ExportMetadata{.source = source, .selection = {.location = true}};
    app::ExportJob c = jobTo(none, ImageFileFormat::Jpeg);
    c.metadata = ExportMetadata{
        .source = source, .selection = {.capture = false, .location = false, .descriptive = false}};
    queue.enqueue(std::move(a));
    queue.enqueue(std::move(b));
    queue.enqueue(std::move(c));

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
    app::ExportJob job = jobTo(path, ImageFileFormat::Jpeg);
    job.metadata = ExportMetadata{.source = dir.file("absent.dng")};
    queue.enqueue(std::move(job));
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
    app::ExportJob job = jobTo(dir.file("a.png"), ImageFileFormat::Png);
    job.source.reset();

    (void)queue.enqueue(std::move(job));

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
        app::ExportJob job;
        job.decode = DecodeOptions{.demosaic = negative.demosaic};
        job.input = input;
        if (shared) {
            // What the window shares when its pixels were decoded with the job's negative.
            job.source = std::make_shared<const ImageBuffer>(loadImage(
                input, discardedDiagnostics(), DecodeOptions{.demosaic = negative.demosaic}));
        }
        job.options.format = ImageFileFormat::Png;
        job.path = dir.file(name);
        return job;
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
        app::ExportJob job;
        job.decode = decodeOptionsFor(Photo(input, readImageMetadata(input),
                                            NegativeSettings{.demosaic = demosaic}, DevelopState{}),
                                      false);
        job.input = input;
        job.options.format = ImageFileFormat::Png;
        job.path = dir.file(name);
        (void)queue.enqueue(std::move(job));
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
        app::ExportJob job;
        job.state = photo.state();
        job.input = photo.path();
        job.document = photo;
        job.options.format = ImageFileFormat::Png;
        job.path = dir.file(name);
        const auto count = collector.results().size();
        queue.enqueue(std::move(job));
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

TEST_CASE("A job from saved settings develops with the sidecar's state",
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
        app::ExportJob job;
        job.fromSaved = true;
        job.input = input;
        job.options.format = ImageFileFormat::Png;
        job.path = dir.file(name);
        job.metadata = ExportMetadata{.source = input, .marks = {}, .selection = {}};
        return job;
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

TEST_CASE("A job from saved settings fails on a file that is not a photograph",
          "[app][export][queue][saved]") {
    const test::TempDir dir;
    Collector collector;
    app::ExportQueue queue(collector.callback(), DevicePolicy{.preference = DevicePreference::Cpu});
    app::ExportJob job;
    job.fromSaved = true;
    job.input = dir.file("missing.dng");
    job.path = dir.file("out.png");
    (void)queue.enqueue(std::move(job));
    REQUIRE(collector.waitFor(1));
    CHECK_FALSE(collector.results().front().error.empty());
    CHECK_FALSE(std::filesystem::exists(dir.file("out.png")));
}
