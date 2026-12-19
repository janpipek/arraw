#include "support/FakeRenderDevice.h"
#include "support/Fixtures.h"
#include "support/LensFixtures.h"
#include "support/Lensfun.h"
#include "support/TempDir.h"
#include "support/TestImages.h"

#include <DevelopState.h>
#include <Diagnostics.h>
#include <EditSession.h>
#include <ExportBatch.h>
#include <ImageExport.h>
#include <ImageImport.h>
#include <LensResolution.h>
#include <Photo.h>
#include <Progress.h>
#include <Renderer.h>
#include <Sidecar.h>
#include <Snapshots.h>

#include <QFile>
#include <QImage>
#include <QString>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

using namespace arraw;
namespace fs = std::filesystem;

namespace {

constexpr float pushed = 1.0F;

/// @brief A CPU renderer, with no device to ask for.
Renderer cpuRenderer() {
    return Renderer(DevicePolicy{.preference = DevicePreference::Cpu});
}

/// @brief A spec writing 8-bit PNGs, carrying no metadata, so that files compare byte for byte.
ExportSpec pngSpec() {
    ExportSpec spec;
    spec.options.format = ImageFileFormat::Png;
    spec.metadata = std::nullopt;
    return spec;
}

/// @brief Makes a state with an exposure and nothing else changed.
/// @param exposure Exposure in stops.
DevelopState exposed(float exposure) {
    DevelopState state;
    state.settings.tone.exposure = exposure;
    return state;
}

/// @brief Reads a whole file.
/// @param path File to read.
/// @return Its bytes.
std::string bytesOf(const fs::path& path) {
    std::ifstream stream(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}

/// @brief A RAW in a folder of its own, with a sidecar that says exposure +1 and holds two
/// snapshots: 1 (exposure -1) and 2 (exposure +2).
struct Rig {
    /// @brief Folder the photograph and its files are in.
    test::TempDir directory;

    /// @brief The photograph.
    fs::path photo = directory.file("frame.dng");

    /// @brief Makes the photograph and its sidecar.
    Rig() {
        fs::copy_file(test::fixture("linear-32x24-neutral.dng"), photo);
        EditSession session(openDocument(photo));
        session.setState(exposed(-1.0F));
        session.createSnapshot("Dark");
        session.setState(exposed(2.0F));
        session.createSnapshot("Bright");
        session.setState(exposed(pushed));
        session.save();
    }

    /// @brief Makes an item for the photograph.
    /// @param name File to write, in the rig's folder.
    [[nodiscard]] ExportItem item(const std::string& name) const {
        return {.input = photo, .destination = directory.file(name)};
    }

    /// @brief Writes what exporting a state directly gives, for comparison.
    void reference(const DevelopState& state, const fs::path& to) const {
        const Photo opened = openPhoto(photo);
        exportImage(
            develop(loadImage(photo, discardedDiagnostics(), decodeOptionsFor(opened, false)),
                    state, {}, {}),
            to, pngSpec().options);
    }
};

} // namespace

TEST_CASE("A photograph opened from its sidecar exports as the sidecar says", "[export][batch]") {
    const Rig rig;
    Renderer renderer = cpuRenderer();
    const ExportFileResult result =
        exportPhoto(rig.item("out.png"), pngSpec(), renderer, discardedDiagnostics());
    REQUIRE(result.status == ExportStatus::Written);
    CHECK(result.problem == ExportProblem::None);
    CHECK(result.error.empty());
    CHECK(result.destination == rig.directory.file("out.png"));
    CHECK_FALSE(result.onGpu);
    CHECK_FALSE(result.deviceProblem.any());

    rig.reference(exposed(pushed), rig.directory.file("reference.png"));
    CHECK(bytesOf(rig.directory.file("out.png")) == bytesOf(rig.directory.file("reference.png")));
}

TEST_CASE("A photograph is named by the spec when the item has no destination", "[export][batch]") {
    const Rig rig;
    Renderer renderer = cpuRenderer();
    ExportSpec spec = pngSpec();
    spec.naming = {.folder = rig.directory.file("named"), .format = ImageFileFormat::Png};
    fs::create_directories(spec.naming.folder);
    const ExportFileResult result = exportPhoto({.input = rig.photo}, spec, renderer);
    REQUIRE(result.status == ExportStatus::Written);
    CHECK(result.destination == spec.naming.folder / "frame.png");
    CHECK(fs::exists(result.destination));
}

TEST_CASE("A default spec writes beside the photograph when the item has no destination",
          "[export][batch]") {
    const Rig rig;
    Renderer renderer = cpuRenderer();
    ExportSpec spec = pngSpec();
    spec.naming.format = ImageFileFormat::Png;
    const ExportFileResult result = exportPhoto({.input = rig.photo}, spec, renderer);
    REQUIRE(result.status == ExportStatus::Written);
    CHECK(result.destination == rig.directory.file("frame.png"));
    CHECK(fs::exists(result.destination));
}

TEST_CASE("A given document exports its own state, not the sidecar's", "[export][batch]") {
    const Rig rig;
    Renderer renderer = cpuRenderer();
    OpenDocument document = openDocument(rig.photo);
    document.photo = document.photo.with(exposed(-2.0F));
    ExportItem item = rig.item("given.png");
    item.document = document;
    REQUIRE(exportPhoto(item, pngSpec(), renderer).status == ExportStatus::Written);

    rig.reference(exposed(-2.0F), rig.directory.file("reference.png"));
    CHECK(bytesOf(rig.directory.file("given.png")) == bytesOf(rig.directory.file("reference.png")));
}

TEST_CASE("Shared pixels are used only when the decode options match", "[export][batch]") {
    const Rig rig;
    Renderer renderer = cpuRenderer();
    const Photo opened = openPhoto(rig.photo);
    // Pixels no decode of the file would give, so that using them shows.
    const auto stand = std::make_shared<const ImageBuffer>(
        test::rainbow({8, 4}, PixelFormat::RgbaF32, workingEncoding));

    ExportItem matching = rig.item("matching.png");
    matching.pixels = SharedPixels{stand, decodeOptionsFor(opened, false)};
    REQUIRE(exportPhoto(matching, pngSpec(), renderer).status == ExportStatus::Written);
    const QImage shared(QString::fromStdU16String(rig.directory.file("matching.png").u16string()));
    CHECK(shared.width() == 8);
    CHECK(shared.height() == 4);

    ExportItem other = rig.item("other.png");
    other.pixels = SharedPixels{stand, decodeOptionsFor(opened, true)};
    REQUIRE(exportPhoto(other, pngSpec(), renderer).status == ExportStatus::Written);
    const QImage decoded(QString::fromStdU16String(rig.directory.file("other.png").u16string()));
    CHECK(decoded.width() == 32);
    CHECK(decoded.height() == 24);
}

TEST_CASE("The edit runs after the snapshot and before the lens is resolved",
          "[export][batch][lensfun]") {
    ARRAW_REQUIRE_LENSFUN_OR_SKIP();
    const Rig rig;
    Renderer renderer = cpuRenderer();
    ExportSpec spec = pngSpec();
    spec.snapshot = SnapshotId{1};
    std::vector<std::string> order;
    float seenExposure = 0.0F;
    spec.edit = [&](Photo photo, DiagnosticLog& log) {
        order.push_back("edit");
        log.record({.notice = Notice::SubstitutedWhiteBalance, .severity = Severity::Warning});
        seenExposure = photo.state().settings.tone.exposure;
        NegativeSettings negative = photo.negative();
        negative.lens.distortion = true;
        return photo.with(negative);
    };
    spec.lensDatabase = [&order]() -> const LensDatabase& {
        order.push_back("lens");
        return test::fixtureDatabase();
    };
    CollectedDiagnostics log;
    const ExportFileResult result = exportPhoto(rig.item("out.png"), spec, renderer, log);
    REQUIRE(result.status == ExportStatus::Written);
    // What the edit recorded reached the log live and the warnings.
    CHECK(std::ranges::any_of(log.entries(), [](const Diagnostic& entry) {
        return entry.notice == Notice::SubstitutedWhiteBalance;
    }));
    CHECK(std::ranges::count(result.warnings, describe({.notice = Notice::SubstitutedWhiteBalance,
                                                        .severity = Severity::Warning})) == 1);
    // The snapshot's recipe, not the sidecar's, was what the edit started from.
    CHECK(seenExposure == -1.0F);
    CHECK(order == std::vector<std::string>{"edit", "lens"});
}

TEST_CASE("A snapshot that is not there fails with SnapshotMissing and the unreadable count",
          "[export][batch]") {
    const Rig rig;
    {
        QFile file(QString::fromStdU16String(sidecarPath(rig.photo).u16string()));
        REQUIRE(file.open(QIODevice::ReadWrite));
        QByteArray text = file.readAll();
        const qsizetype list = text.indexOf("</arraw:snapshots>");
        REQUIRE(list > 0);
        const qsizetype seq = text.lastIndexOf("</rdf:Seq>", list);
        REQUIRE(seq > 0);
        text.insert(
            seq, "<rdf:li rdf:parseType=\"Resource\"><arraw:id>9</arraw:id>"
                 "<arraw:name>Bad</arraw:name><arraw:created>2026-10-23T12:00:00Z</arraw:created>"
                 "<arraw:state>{ not json</arraw:state><arraw:negative>{}</arraw:negative>"
                 "</rdf:li>");
        file.seek(0);
        file.resize(0);
        file.write(text);
    }
    Renderer renderer = cpuRenderer();
    ExportSpec spec = pngSpec();
    spec.snapshot = SnapshotId{7};
    const ExportFileResult result = exportPhoto(rig.item("out.png"), spec, renderer);
    CHECK(result.status == ExportStatus::Failed);
    CHECK(result.problem == ExportProblem::SnapshotMissing);
    CHECK(result.unreadableSnapshots == 1);
    CHECK_FALSE(result.error.empty());
    CHECK_FALSE(fs::exists(rig.directory.file("out.png")));

    spec.snapshot = SnapshotId{2};
    REQUIRE(exportPhoto(rig.item("two.png"), spec, renderer).status == ExportStatus::Written);
    rig.reference(exposed(2.0F), rig.directory.file("reference.png"));
    CHECK(bytesOf(rig.directory.file("two.png")) == bytesOf(rig.directory.file("reference.png")));
}

TEST_CASE("A snapshot without the sidecar fails with SnapshotMissing", "[export][batch]") {
    const Rig rig;
    Renderer renderer = cpuRenderer();
    ExportSpec spec = pngSpec();
    spec.snapshot = SnapshotId{1};
    spec.useSidecars = false;
    const ExportFileResult result = exportPhoto(rig.item("out.png"), spec, renderer);
    CHECK(result.status == ExportStatus::Failed);
    CHECK(result.problem == ExportProblem::SnapshotMissing);
    CHECK(result.unreadableSnapshots == 0);
    CHECK_FALSE(result.error.empty());
    CHECK_FALSE(fs::exists(rig.directory.file("out.png")));
}

TEST_CASE("A cancellation during the edit writes nothing even with shared pixels",
          "[export][batch]") {
    const Rig rig;
    Renderer renderer = cpuRenderer();
    const Photo opened = openPhoto(rig.photo);
    ProgressChannel channel;
    ExportSpec spec = pngSpec();
    spec.edit = [&channel](Photo photo, DiagnosticLog&) {
        channel.cancel();
        return photo;
    };
    ExportItem item = rig.item("out.png");
    item.pixels = SharedPixels{std::make_shared<const ImageBuffer>(
                                   test::rainbow({8, 4}, PixelFormat::RgbaF32, workingEncoding)),
                               decodeOptionsFor(opened, false)};
    const ExportFileResult result =
        exportPhoto(item, spec, renderer, discardedDiagnostics(), &channel);
    CHECK(result.status == ExportStatus::Cancelled);
    CHECK_FALSE(fs::exists(rig.directory.file("out.png")));
}

TEST_CASE("An unreadable sidecar fails the file unless sidecars are off", "[export][batch]") {
    const test::TempDir directory;
    const fs::path photo = directory.file("frame.dng");
    fs::copy_file(test::fixture("linear-32x24-neutral.dng"), photo);
    std::ofstream(directory.file("frame.xmp")) << "this is not xml <<<";
    Renderer renderer = cpuRenderer();
    ExportSpec spec = pngSpec();
    const ExportItem item{.input = photo, .destination = directory.file("out.png")};

    CollectedDiagnostics log;
    const ExportFileResult failed = exportPhoto(item, spec, renderer, log);
    CHECK(failed.status == ExportStatus::Failed);
    CHECK(failed.problem == ExportProblem::SidecarUnreadable);
    CHECK_FALSE(fs::exists(item.destination.value()));
    // The notice was said live, as it happened, and kept.
    CHECK(std::ranges::any_of(log.entries(), [](const Diagnostic& entry) {
        return entry.notice == Notice::SidecarUnreadable;
    }));
    CHECK_FALSE(failed.warnings.empty());

    spec.useSidecars = false;
    const ExportFileResult bare = exportPhoto(item, spec, renderer);
    CHECK(bare.status == ExportStatus::Written);
    CHECK(fs::exists(item.destination.value()));
}

TEST_CASE("An unreadable sidecar with a snapshot asked for fails with SidecarUnreadable",
          "[export][batch]") {
    const test::TempDir directory;
    const fs::path photo = directory.file("frame.dng");
    fs::copy_file(test::fixture("linear-32x24-neutral.dng"), photo);
    std::ofstream(directory.file("frame.xmp")) << "this is not xml <<<";
    Renderer renderer = cpuRenderer();
    ExportSpec spec = pngSpec();
    spec.snapshot = SnapshotId{1};
    const ExportItem item{.input = photo, .destination = directory.file("out.png")};

    const ExportFileResult result = exportPhoto(item, spec, renderer);
    CHECK(result.status == ExportStatus::Failed);
    CHECK(result.problem == ExportProblem::SidecarUnreadable);
    CHECK_FALSE(fs::exists(item.destination.value()));
}

TEST_CASE("Lens notices are collected and the file is still written", "[export][batch][lensfun]") {
    ARRAW_REQUIRE_LENSFUN_OR_SKIP();
    const test::TempDir directory;
    const fs::path raw = directory.file("frame.dng");
    fs::copy_file(test::fixture("lens-canon-32x24.dng"), raw);
    const Photo plain = openPhoto(raw);
    ImageMetadata unknown = plain.metadata();
    unknown.lens.lensNames = {"Nonexistent 1mm f/0.1"};
    NegativeSettings negative = plain.negative();
    negative.lens.distortion = true;
    OpenDocument document{.photo = Photo(raw, unknown, negative, plain.state())};

    ExportSpec spec = pngSpec();
    spec.lensDatabase = []() -> const LensDatabase& { return test::fixtureDatabase(); };
    Renderer renderer = cpuRenderer();
    CollectedDiagnostics log;
    const ExportFileResult result =
        exportPhoto({.input = raw, .document = document, .destination = directory.file("out.png")},
                    spec, renderer, log);
    REQUIRE(result.status == ExportStatus::Written);
    CHECK(result.lensNotices.size() == 1);
    // Said live as well, but not among the warnings.
    CHECK(std::ranges::any_of(
        log.entries(), [](const Diagnostic& entry) { return entry.severity != Severity::Info; }));
    CHECK(result.warnings.empty());
    CHECK(fs::exists(directory.file("out.png")));
}

TEST_CASE("Decode warnings are collected but not logged live", "[export][batch]") {
    const test::TempDir directory;
    const fs::path raw = directory.file("frame.dng");
    fs::copy_file(test::fixture("linear-32x24-nowb.dng"), raw);
    Renderer renderer = cpuRenderer();
    ExportSpec spec = pngSpec();
    // The photograph is given, so that opening it says nothing and only the decode can.
    ExportItem item{.input = raw, .destination = directory.file("out.png")};
    item.document = OpenDocument{.photo = openPhoto(raw)};

    CollectedDiagnostics log;
    const ExportFileResult result = exportPhoto(item, spec, renderer, log);
    REQUIRE(result.status == ExportStatus::Written);
    CHECK(std::ranges::none_of(log.entries(), [](const Diagnostic& entry) {
        return entry.notice == Notice::SubstitutedWhiteBalance;
    }));
    REQUIRE_FALSE(result.warnings.empty());
    CHECK(result.warnings.size() == 1);
}

TEST_CASE("A decode warning is said once, whether or not the file said it on opening",
          "[export][batch]") {
    const test::TempDir directory;
    const fs::path raw = directory.file("frame.dng");
    fs::copy_file(test::fixture("linear-32x24-nowb.dng"), raw);
    Renderer renderer = cpuRenderer();
    const ExportSpec spec = pngSpec();
    const ExportItem item{.input = raw, .destination = directory.file("out.png")};
    const ExportFileResult result = exportPhoto(item, spec, renderer);
    REQUIRE(result.status == ExportStatus::Written);
    CHECK(result.warnings.size() == 1);
}

TEST_CASE("Warnings keep the order things happened in", "[export][batch]") {
    const test::TempDir directory;
    const fs::path raw = directory.file("frame.dng");
    fs::copy_file(test::fixture("linear-32x24-nowb.dng"), raw);
    std::ofstream(directory.file("frame.xmp")) << "this is not xml";
    Renderer renderer = cpuRenderer();
    ExportSpec spec = pngSpec();
    spec.metadata = MetadataSelection{};
    ExportItem item{.input = raw, .destination = directory.file("out.png")};
    item.document = OpenDocument{.photo = openPhoto(raw)};
    const ExportFileResult result = exportPhoto(item, spec, renderer);
    REQUIRE(result.status == ExportStatus::Written);
    REQUIRE(result.warnings.size() == 2);
    CHECK(result.warnings[0] == describe({.notice = Notice::SubstitutedWhiteBalance,
                                          .severity = Severity::Warning,
                                          .subject = raw}));
}

TEST_CASE("Metadata that cannot be read is a warning", "[export][batch]") {
    const test::TempDir directory;
    const fs::path raw = directory.file("frame.dng");
    fs::copy_file(test::fixture("exif-32x24.dng"), raw);
    std::ofstream(directory.file("frame.xmp")) << "this is not xml";
    Renderer renderer = cpuRenderer();
    ExportSpec spec = pngSpec();
    spec.metadata = MetadataSelection{};
    // Given, so that the unreadable sidecar is the metadata's trouble alone.
    ExportItem item{.input = raw, .destination = directory.file("out.png")};
    item.document = OpenDocument{.photo = openPhoto(raw)};

    CollectedDiagnostics log;
    const ExportFileResult result = exportPhoto(item, spec, renderer, log);
    REQUIRE(result.status == ExportStatus::Written);
    CHECK(result.problem == ExportProblem::None);
    REQUIRE(result.warnings.size() == 1);
    CHECK(std::ranges::any_of(log.entries(), [](const Diagnostic& entry) {
        return entry.notice == Notice::MetadataNotCarried;
    }));
}

TEST_CASE("A cancelled export writes nothing", "[export][batch]") {
    const Rig rig;
    Renderer renderer = cpuRenderer();
    ProgressChannel channel;
    channel.cancel();
    const ExportFileResult result =
        exportPhoto(rig.item("out.png"), pngSpec(), renderer, discardedDiagnostics(), &channel);
    CHECK(result.status == ExportStatus::Cancelled);
    CHECK(result.problem == ExportProblem::None);
    CHECK(result.error.empty());
    CHECK_FALSE(fs::exists(rig.directory.file("out.png")));
}

TEST_CASE("A failure is a result, not an exception", "[export][batch]") {
    const test::TempDir directory;
    Renderer renderer = cpuRenderer();
    const ExportFileResult result = exportPhoto(
        {.input = directory.file("absent.dng"), .destination = directory.file("out.png")},
        pngSpec(), renderer);
    CHECK(result.status == ExportStatus::Failed);
    CHECK(result.problem == ExportProblem::Other);
    CHECK_FALSE(result.error.empty());
}

TEST_CASE("A fake device's failure is a fallback, not a failure, and not a warning",
          "[export][batch]") {
    const Rig rig;
    test::FakeDeviceControl control;
    control.throwOnDevelop = true;
    Renderer renderer(DevicePolicy{.preference = DevicePreference::Gpu},
                      test::fakeDeviceFactory(control), DeviceEnvironment{});
    const ExportFileResult result = exportPhoto(rig.item("out.png"), pngSpec(), renderer);
    REQUIRE(result.status == ExportStatus::Written);
    CHECK_FALSE(result.onGpu);
    CHECK(result.deviceProblem.any());
    CHECK(result.warnings.empty());
    CHECK(result.error.empty());
    rig.reference(exposed(pushed), rig.directory.file("reference.png"));
    CHECK(bytesOf(rig.directory.file("out.png")) == bytesOf(rig.directory.file("reference.png")));
}

TEST_CASE("The spec of export settings carries what the dialog chose", "[export][batch]") {
    ExportSettings settings;
    settings.format = ImageFileFormat::Tiff;
    settings.sixteenBit = true;
    settings.location = true;
    const ExportSpec spec = exportSpecOf(settings);
    CHECK(spec.options.format == ImageFileFormat::Tiff);
    CHECK(spec.options.bitDepth == 16);
    CHECK(spec.metadata == selectionOf(settings));
    CHECK(spec.naming.format == ImageFileFormat::Tiff);
    CHECK(spec.useSidecars);
    CHECK(spec.collisions == CollisionPolicy::Refuse);
}
