#include "TiffSupport.h"
#include "support/FakeRenderDevice.h"
#include "support/Fixtures.h"
#include "support/LensFixtures.h"
#include "support/Lensfun.h"
#include "support/TempDir.h"
#include "support/TestImages.h"

#include <DevelopState.h>
#include <Diagnostics.h>
#include <EditSession.h>
#include <ExifInfo.h>
#include <ExportBatch.h>
#include <ExportNaming.h>
#include <ImageExport.h>
#include <ImageImport.h>
#include <LensResolution.h>
#include <MarksFilter.h>
#include <Photo.h>
#include <Progress.h>
#include <Renderer.h>
#include <Sidecar.h>
#include <Snapshots.h>

#include <QFile>
#include <QImage>
#include <QString>

#include <catch2/catch_test_macros.hpp>
#include <exiv2/exiv2.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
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

namespace {

/// @brief A folder holding copies of one DNG under several names.
struct Shoot {
    /// @brief Folder of the photographs and, by default, of their exports.
    test::TempDir directory;

    /// @brief Makes a photograph.
    /// @param name File name.
    /// @param rating Rating to give it in a sidecar; a photograph with 0 has none.
    /// @return Its path.
    fs::path photo(const std::string& name, int rating = 0) const {
        const fs::path path = directory.file(name);
        fs::copy_file(test::fixture("linear-32x24-neutral.dng"), path);
        if (rating != 0) {
            EditSession session(openDocument(path));
            session.setMarks({.rating = rating});
        }
        return path;
    }

    /// @brief Makes an item that is named by the spec.
    static ExportItem item(const fs::path& path) {
        return {.input = path};
    }
};

/// @brief A spec naming files in a folder, refusing what is in the way.
ExportSpec batchSpec(const fs::path& folder) {
    ExportSpec spec = pngSpec();
    spec.naming = {.folder = folder, .format = ImageFileFormat::Png};
    return spec;
}

/// @brief Counts the files in a folder.
std::size_t filesIn(const fs::path& folder) {
    return static_cast<std::size_t>(std::ranges::distance(fs::directory_iterator(folder)));
}

} // namespace

TEST_CASE("A batch continues past a failing file and reports each one", "[export][batch]") {
    const Shoot shoot;
    const test::TempDir out;
    const std::vector<ExportItem> items{Shoot::item(shoot.photo("a.dng")),
                                        Shoot::item(shoot.directory.file("absent.dng")),
                                        Shoot::item(shoot.photo("c.dng"))};
    Renderer renderer = cpuRenderer();
    std::vector<std::size_t> told;
    const ExportBatchResult batch = runExportBatch(
        items, batchSpec(out.path()), renderer,
        {.onFile = [&](const ExportFileResult& file) { told.push_back(file.index); }});
    REQUIRE(batch.files.size() == 3);
    CHECK(batch.files[0].status == ExportStatus::Written);
    CHECK(batch.files[1].status == ExportStatus::Failed);
    CHECK(batch.files[1].problem == ExportProblem::Other);
    CHECK(batch.files[2].status == ExportStatus::Written);
    CHECK(batch.written == 2);
    CHECK(batch.failed == 1);
    CHECK(told == std::vector<std::size_t>{0, 1, 2});
    CHECK(fs::exists(out.file("a.png")));
    CHECK(fs::exists(out.file("c.png")));
}

TEST_CASE("A destination is refused only once an earlier file has really written it",
          "[export][batch]") {
    const Shoot shoot;
    const test::TempDir out;
    const fs::path destination = out.file("one.png");
    Renderer renderer = cpuRenderer();
    const ExportSpec spec = batchSpec(out.path());

    SECTION("an earlier file that failed leaves the destination free") {
        const std::vector<ExportItem> items{
            {.input = shoot.directory.file("absent.dng"), .destination = destination},
            {.input = shoot.photo("b.dng"), .destination = destination}};
        const ExportBatchResult batch = runExportBatch(items, spec, renderer);
        CHECK(batch.files[0].status == ExportStatus::Failed);
        CHECK(batch.files[1].status == ExportStatus::Written);
    }
    SECTION("an earlier file that was written takes it") {
        const fs::path first = shoot.photo("a.dng");
        const std::vector<ExportItem> items{
            {.input = first, .destination = destination},
            {.input = shoot.photo("b.dng"), .destination = destination}};
        const ExportBatchResult batch = runExportBatch(items, spec, renderer);
        CHECK(batch.files[0].status == ExportStatus::Written);
        CHECK(batch.files[1].status == ExportStatus::Failed);
        CHECK(batch.files[1].problem == ExportProblem::DestinationWrittenEarlier);
        CHECK(batch.files[1].conflict == first);
    }
}

TEST_CASE("Skip and Overwrite apply to existing files; Refuse fails them", "[export][batch]") {
    const Shoot shoot;
    const test::TempDir out;
    const std::vector<ExportItem> items{Shoot::item(shoot.photo("a.dng"))};
    const fs::path existing = out.file("a.png");
    std::ofstream(existing) << "old";
    Renderer renderer = cpuRenderer();
    ExportSpec spec = batchSpec(out.path());

    SECTION("Refuse") {
        spec.collisions = CollisionPolicy::Refuse;
        const ExportBatchResult batch = runExportBatch(items, spec, renderer);
        CHECK(batch.files[0].status == ExportStatus::Failed);
        CHECK(batch.files[0].problem == ExportProblem::DestinationExists);
        CHECK(batch.failed == 1);
        CHECK(bytesOf(existing) == "old");
    }
    SECTION("Skip") {
        spec.collisions = CollisionPolicy::Skip;
        const ExportBatchResult batch = runExportBatch(items, spec, renderer);
        CHECK(batch.files[0].status == ExportStatus::Skipped);
        CHECK(batch.files[0].problem == ExportProblem::DestinationExists);
        CHECK(batch.skipped == 1);
        CHECK(bytesOf(existing) == "old");
    }
    SECTION("Overwrite") {
        spec.collisions = CollisionPolicy::Overwrite;
        const ExportBatchResult batch = runExportBatch(items, spec, renderer);
        CHECK(batch.files[0].status == ExportStatus::Written);
        CHECK(batch.written == 1);
        CHECK(bytesOf(existing) != "old");
    }
}

TEST_CASE("A destination that is an input or a companion is refused under every policy",
          "[export][batch]") {
    const Shoot shoot;
    Renderer renderer = cpuRenderer();
    const fs::path photo = shoot.photo("a.dng");
    const fs::path companion = shoot.directory.file("a.png");
    std::ofstream(companion) << "camera";

    for (const CollisionPolicy policy :
         {CollisionPolicy::Refuse, CollisionPolicy::Skip, CollisionPolicy::Overwrite}) {
        CAPTURE(static_cast<int>(policy));
        ExportSpec spec = pngSpec();
        spec.naming.format = ImageFileFormat::Png;
        spec.collisions = policy;

        SECTION("a companion") {
            // Named beside the photograph: `a.png` is the camera's own file.
            const std::vector<ExportItem> items{{.input = photo, .companions = {companion}}};
            const ExportBatchResult batch = runExportBatch(items, spec, renderer);
            CHECK(batch.files[0].status == ExportStatus::Failed);
            CHECK(batch.files[0].problem == ExportProblem::DestinationIsInput);
            CHECK(batch.files[0].conflict == companion);
            CHECK(bytesOf(companion) == "camera");
        }
        SECTION("an input") {
            const std::vector<ExportItem> items{{.input = photo, .destination = photo}};
            const ExportBatchResult batch = runExportBatch(items, spec, renderer);
            CHECK(batch.files[0].status == ExportStatus::Failed);
            CHECK(batch.files[0].problem == ExportProblem::DestinationIsInput);
            CHECK(fs::file_size(photo) > 0);
        }
    }
}

TEST_CASE("A filtered-out file is neither opened nor counted as a failure", "[export][batch]") {
    const Shoot shoot;
    const test::TempDir out;
    const std::vector<ExportItem> items{
        // Not there: opening it would fail, so a filtered-out result shows it was not opened.
        Shoot::item(shoot.directory.file("absent.dng")), Shoot::item(shoot.photo("good.dng", 4)),
        Shoot::item(shoot.photo("plain.dng"))};
    ExportSpec spec = batchSpec(out.path());
    spec.filter.minRating = 3;
    Renderer renderer = cpuRenderer();
    const ExportBatchResult batch = runExportBatch(items, spec, renderer);
    CHECK(batch.files[0].status == ExportStatus::FilteredOut);
    CHECK(batch.files[1].status == ExportStatus::Written);
    CHECK(batch.files[2].status == ExportStatus::FilteredOut);
    CHECK(batch.filteredOut == 2);
    CHECK(batch.failed == 0);
    CHECK(filesIn(out.path()) == 1);
}

TEST_CASE("A repeated input is exported once", "[export][batch]") {
    const Shoot shoot;
    const test::TempDir out;
    const fs::path photo = shoot.photo("a.dng");
    const std::vector<ExportItem> items{Shoot::item(photo), Shoot::item(photo),
                                        Shoot::item(shoot.directory.path() / "." / "a.dng")};
    Renderer renderer = cpuRenderer();
    const ExportBatchResult batch = runExportBatch(items, batchSpec(out.path()), renderer);
    CHECK(batch.files.size() == 1);
    CHECK(batch.written == 1);
    CHECK(filesIn(out.path()) == 1);
}

TEST_CASE("Progress covers every file in order, and the last report is the end",
          "[export][batch]") {
    const Shoot shoot;
    const test::TempDir out;
    const std::vector<ExportItem> items{Shoot::item(shoot.photo("a.dng")),
                                        Shoot::item(shoot.photo("b.dng")),
                                        Shoot::item(shoot.photo("c.dng"))};
    struct Report {
        std::size_t index;
        std::size_t count;
        double fraction;
    };
    std::vector<Report> reports;
    std::vector<std::size_t> told;
    std::size_t reportsWhenFileTold = 0;
    Renderer renderer = cpuRenderer();
    const ExportBatchResult batch =
        runExportBatch(items, batchSpec(out.path()), renderer,
                       {.onProgress =
                            [&](std::size_t index, std::size_t count, const Progress& progress) {
                                reports.push_back({index, count, progress.fraction});
                            },
                        .onFile =
                            [&](const ExportFileResult& file) {
                                told.push_back(file.index);
                                // A file's reports all come before it is told.
                                if (file.index == 0) {
                                    reportsWhenFileTold = reports.size();
                                }
                            }});
    REQUIRE(batch.written == 3);
    REQUIRE_FALSE(reports.empty());
    CHECK(told == std::vector<std::size_t>{0, 1, 2});
    CHECK(std::ranges::is_sorted(reports, {}, &Report::index));
    for (const Report& report : reports) {
        CHECK(report.count == 3);
        CHECK(report.index < 3);
    }
    CHECK(std::ranges::all_of(reports, [&](const Report& report) {
        return report.index != 0 || &report < reports.data() + reportsWhenFileTold;
    }));
    CHECK(reports.back().index == 2);
    CHECK(reports.back().fraction == 1.0);
}

TEST_CASE("Cancelling between files leaves the rest Cancelled and writes nothing more",
          "[export][batch]") {
    const Shoot shoot;
    const test::TempDir out;
    const std::vector<ExportItem> items{Shoot::item(shoot.photo("a.dng")),
                                        Shoot::item(shoot.photo("b.dng")),
                                        Shoot::item(shoot.photo("c.dng"))};
    ProgressChannel channel;
    std::vector<ExportStatus> told;
    Renderer renderer = cpuRenderer();
    const ExportBatchResult batch = runExportBatch(items, batchSpec(out.path()), renderer,
                                                   {.onFile =
                                                        [&](const ExportFileResult& file) {
                                                            told.push_back(file.status);
                                                            if (file.index == 0) {
                                                                channel.cancel();
                                                            }
                                                        }},
                                                   discardedDiagnostics(), &channel);
    REQUIRE(batch.files.size() == 3);
    CHECK(batch.files[0].status == ExportStatus::Written);
    CHECK(batch.files[1].status == ExportStatus::Cancelled);
    CHECK(batch.files[2].status == ExportStatus::Cancelled);
    CHECK(batch.written == 1);
    CHECK(batch.cancelled == 2);
    CHECK(told.size() == 3);
    CHECK(filesIn(out.path()) == 1);
}

TEST_CASE("Cancelling during a file lets it finish and leaves the rest Cancelled",
          "[export][batch]") {
    const Shoot shoot;
    const test::TempDir out;
    const std::vector<ExportItem> items{Shoot::item(shoot.photo("a.dng")),
                                        Shoot::item(shoot.photo("b.dng")),
                                        Shoot::item(shoot.photo("c.dng"))};
    ProgressChannel channel;
    std::vector<ExportStatus> told;
    Renderer renderer = cpuRenderer();
    const ExportBatchResult batch = runExportBatch(
        items, batchSpec(out.path()), renderer,
        {.onProgress = [&](std::size_t, std::size_t, const Progress&) { channel.cancel(); },
         .onFile = [&](const ExportFileResult& file) { told.push_back(file.status); }},
        discardedDiagnostics(), &channel);
    REQUIRE(batch.files.size() == 3);
    CHECK(batch.files[0].status == ExportStatus::Written);
    CHECK(batch.files[1].status == ExportStatus::Cancelled);
    CHECK(batch.files[2].status == ExportStatus::Cancelled);
    CHECK(told.size() == 3);
    CHECK(filesIn(out.path()) == 1);
}

TEST_CASE("Two inputs of one name are both written, numbered, and the first is kept",
          "[export][batch]") {
    const test::TempDir directory;
    const test::TempDir out;
    fs::create_directories(directory.file("a"));
    fs::create_directories(directory.file("b"));
    const fs::path first = directory.file("a/IMG.dng");
    const fs::path second = directory.file("b/IMG.dng");
    fs::copy_file(test::fixture("linear-32x24-neutral.dng"), first);
    fs::copy_file(test::fixture("linear-32x24-neutral.dng"), second);
    ExportSpec spec = batchSpec(out.path());
    spec.naming.duplicates = DuplicateNames::Number;
    Renderer renderer = cpuRenderer();
    const ExportBatchResult batch =
        runExportBatch(std::vector{Shoot::item(first), Shoot::item(second)}, spec, renderer);
    CHECK(batch.written == 2);
    CHECK(batch.files[0].destination == out.file("IMG.png"));
    CHECK(batch.files[1].destination == out.file("IMG_2.png"));
    CHECK(fs::exists(out.file("IMG.png")));
    CHECK(fs::exists(out.file("IMG_2.png")));
    CHECK(filesIn(out.path()) == 2);
}

TEST_CASE("A PNG exported to its own folder never replaces the input", "[export][batch]") {
    const test::TempDir directory;
    const fs::path input = directory.file("pic.png");
    QImage image(8, 6, QImage::Format_RGB32);
    image.fill(Qt::red);
    REQUIRE(image.save(QString::fromStdString(input.string())));
    const std::string before = bytesOf(input);
    const auto stamp = fs::last_write_time(input);
    Renderer renderer = cpuRenderer();

    for (const CollisionPolicy policy :
         {CollisionPolicy::Refuse, CollisionPolicy::Skip, CollisionPolicy::Overwrite}) {
        CAPTURE(static_cast<int>(policy));
        ExportSpec spec = pngSpec();
        spec.naming.format = ImageFileFormat::Png;
        spec.collisions = policy;
        const ExportBatchResult batch =
            runExportBatch(std::vector{Shoot::item(input)}, spec, renderer);
        REQUIRE(batch.files.size() == 1);
        // Numbered clear of the input, so the input is untouched and a new file is written.
        CHECK(batch.files[0].destination != input);
        CHECK(bytesOf(input) == before);
        CHECK(fs::last_write_time(input) == stamp);
    }
}

TEST_CASE("A destination written earlier is never replaced, under any policy", "[export][batch]") {
    const Shoot shoot;
    const test::TempDir out;
    const fs::path destination = out.file("one.png");
    const fs::path first = shoot.photo("a.dng");
    const std::vector<ExportItem> items{
        {.input = first, .destination = destination},
        {.input = shoot.photo("b.dng"), .destination = destination}};
    Renderer renderer = cpuRenderer();
    ExportSpec spec = batchSpec(out.path());

    SECTION("Refuse") {
        spec.collisions = CollisionPolicy::Refuse;
        const ExportBatchResult batch = runExportBatch(items, spec, renderer);
        CHECK(batch.files[1].status == ExportStatus::Failed);
        CHECK(batch.files[1].problem == ExportProblem::DestinationWrittenEarlier);
    }
    SECTION("Overwrite") {
        spec.collisions = CollisionPolicy::Overwrite;
        const ExportBatchResult batch = runExportBatch(items, spec, renderer);
        CHECK(batch.files[1].status == ExportStatus::Failed);
        CHECK(batch.files[1].problem == ExportProblem::DestinationWrittenEarlier);
        CHECK(batch.files[1].conflict == first);
    }
    SECTION("Skip") {
        spec.collisions = CollisionPolicy::Skip;
        const ExportBatchResult batch = runExportBatch(items, spec, renderer);
        CHECK(batch.files[1].status == ExportStatus::Skipped);
        CHECK(batch.files[1].problem == ExportProblem::DestinationWrittenEarlier);
        CHECK(batch.skipped == 1);
    }
}

TEST_CASE("Destinations that differ only in letter case are both written where the file system "
          "tells them apart",
          "[export][batch]") {
    const Shoot shoot;
    const test::TempDir out;
    {
        std::ofstream(out.file("probe.x")) << "x";
        if (fs::exists(out.file("PROBE.X"))) {
            SKIP("the file system ignores letter case");
        }
        fs::remove(out.file("probe.x"));
    }
    const std::vector<ExportItem> items{
        {.input = shoot.photo("a.dng"), .destination = out.file("IMG.png")},
        {.input = shoot.photo("b.dng"), .destination = out.file("img.png")}};
    Renderer renderer = cpuRenderer();
    const ExportBatchResult batch = runExportBatch(items, batchSpec(out.path()), renderer);
    CHECK(batch.written == 2);
    CHECK(filesIn(out.path()) == 2);
}

TEST_CASE("A filter on a photograph whose sidecar cannot be read fails it", "[export][batch]") {
    const test::TempDir directory;
    const test::TempDir out;
    const fs::path photo = directory.file("frame.dng");
    fs::copy_file(test::fixture("linear-32x24-neutral.dng"), photo);
    std::ofstream(directory.file("frame.xmp")) << "this is not xml <<<";
    ExportSpec spec = batchSpec(out.path());
    spec.filter.minRating = 1;
    Renderer renderer = cpuRenderer();
    const ExportBatchResult batch = runExportBatch(std::vector{Shoot::item(photo)}, spec, renderer);
    REQUIRE(batch.files.size() == 1);
    CHECK(batch.files[0].status == ExportStatus::Failed);
    CHECK(batch.files[0].problem == ExportProblem::SidecarUnreadable);
    CHECK(batch.failed == 1);
    CHECK(filesIn(out.path()) == 0);
}

TEST_CASE("A filter uses the marks of the item's document, not the sidecar's", "[export][batch]") {
    const Shoot shoot;
    const test::TempDir out;
    // The sidecar says rating 4; the document the caller holds says none.
    const fs::path photo = shoot.photo("a.dng", 4);
    OpenDocument document = openDocument(photo);
    document.photo = document.photo.with(PhotoMarks{.rating = 0});
    ExportSpec spec = batchSpec(out.path());
    spec.filter.minRating = 3;
    Renderer renderer = cpuRenderer();
    const ExportBatchResult batch = runExportBatch(
        std::vector<ExportItem>{{.input = photo, .document = document}}, spec, renderer);
    CHECK(batch.files[0].status == ExportStatus::FilteredOut);
    CHECK(filesIn(out.path()) == 0);
}

TEST_CASE("Only rendered files report progress", "[export][batch]") {
    const Shoot shoot;
    const test::TempDir out;
    std::ofstream(out.file("b.png")) << "old";
    const std::vector<ExportItem> items{Shoot::item(shoot.photo("a.dng", 1)),
                                        Shoot::item(shoot.photo("b.dng", 4)),
                                        Shoot::item(shoot.photo("c.dng", 4))};
    ExportSpec spec = batchSpec(out.path());
    spec.filter.minRating = 3;
    spec.collisions = CollisionPolicy::Skip;
    std::vector<std::size_t> reported;
    Renderer renderer = cpuRenderer();
    const ExportBatchResult batch = runExportBatch(
        items, spec, renderer, {.onProgress = [&](std::size_t index, std::size_t, const Progress&) {
            reported.push_back(index);
        }});
    CHECK(batch.files[0].status == ExportStatus::FilteredOut);
    CHECK(batch.files[1].status == ExportStatus::Skipped);
    CHECK(batch.files[2].status == ExportStatus::Written);
    REQUIRE_FALSE(reported.empty());
    CHECK(std::ranges::all_of(reported, [](std::size_t index) { return index == 2; }));
}

TEST_CASE("A result's index is the position of its first occurrence among the items",
          "[export][batch]") {
    const Shoot shoot;
    const test::TempDir out;
    const fs::path a = shoot.photo("a.dng");
    const fs::path b = shoot.photo("b.dng");
    const fs::path c = shoot.photo("c.dng");
    const std::vector<ExportItem> items{Shoot::item(a), Shoot::item(a), Shoot::item(b),
                                        Shoot::item(a), Shoot::item(c)};
    std::vector<std::size_t> progressed;
    Renderer renderer = cpuRenderer();
    const ExportBatchResult batch =
        runExportBatch(items, batchSpec(out.path()), renderer,
                       {.onProgress = [&](std::size_t index, std::size_t count, const Progress&) {
                           CHECK(count == 3);
                           progressed.push_back(index);
                       }});
    REQUIRE(batch.files.size() == 3);
    CHECK(batch.files[0].index == 0);
    CHECK(batch.files[1].index == 2);
    CHECK(batch.files[2].index == 4);
    CHECK(batch.files[2].input == c);
    CHECK(progressed.back() == 2);
}

TEST_CASE("A batch exports a RAW as linear TIFF and fails a JPEG with NeedsRaw",
          "[export][batch][linear]") {
    const Rig rig;
    const fs::path jpeg = rig.directory.file("plain.jpg");
    REQUIRE(QImage(8, 8, QImage::Format_RGB888).save(QString::fromStdString(jpeg.string())));

    ExportSettings settings{.format = ImageFileFormat::Tiff, .linear = true};
    ExportSpec spec = exportSpecOf(canonical(settings));
    spec.metadata = std::nullopt;
    CHECK(spec.request.rendering == Rendering::LinearCamera);
    CHECK(spec.options.bitDepth == 16);

    const std::vector<ExportItem> items{
        rig.item("raw.tif"), {.input = jpeg, .destination = rig.directory.file("j.tif")}};
    Renderer renderer = cpuRenderer();
    const ExportBatchResult batch = runExportBatch(items, spec, renderer);
    REQUIRE(batch.files.size() == 2);
    CHECK(batch.files[0].status == ExportStatus::Written);
    CHECK(fs::exists(rig.directory.file("raw.tif")));
    CHECK(batch.files[1].status == ExportStatus::Failed);
    CHECK(batch.files[1].problem == ExportProblem::NeedsRaw);
    CHECK_FALSE(fs::exists(rig.directory.file("j.tif")));

    const auto tiff = tiffsupport::TiffHandle::readFile(rig.directory.file("raw.tif"));
    std::uint16_t bits = 0;
    REQUIRE(TIFFGetField(tiff.get(), TIFFTAG_BITSPERSAMPLE, &bits) == 1);
    CHECK(bits == 16);
    std::uint32_t profileSize = 0;
    void* profile = nullptr;
    CHECK(TIFFGetField(tiff.get(), TIFFTAG_ICCPROFILE, &profileSize, &profile) == 0);
}

TEST_CASE("A batch exports a RAW as a float linear TIFF", "[export][batch][linear]") {
    const Rig rig;
    ExportSettings settings{.format = ImageFileFormat::Tiff, .linear = true, .floatSamples = true};
    ExportSpec spec = exportSpecOf(canonical(settings));
    spec.metadata = std::nullopt;
    CHECK(spec.options.bitDepth == 32);

    Renderer renderer = cpuRenderer();
    const ExportBatchResult batch =
        runExportBatch(std::vector<ExportItem>{rig.item("raw.tif")}, spec, renderer);
    REQUIRE(batch.files.size() == 1);
    REQUIRE(batch.files[0].status == ExportStatus::Written);

    const auto tiff = tiffsupport::TiffHandle::readFile(rig.directory.file("raw.tif"));
    std::uint16_t bits = 0;
    std::uint16_t format = 0;
    REQUIRE(TIFFGetField(tiff.get(), TIFFTAG_BITSPERSAMPLE, &bits) == 1);
    REQUIRE(TIFFGetField(tiff.get(), TIFFTAG_SAMPLEFORMAT, &format) == 1);
    CHECK(bits == 32);
    CHECK(format == SAMPLEFORMAT_IEEEFP);
}

namespace {

/// @brief A spec writing linear DNGs into a folder.
ExportSpec dngSpec(const fs::path& folder, DuplicateNames duplicates = DuplicateNames::Number) {
    ExportSpec spec = exportSpecOf(canonical({.format = ImageFileFormat::Dng}));
    spec.metadata = std::nullopt;
    spec.naming.folder = folder;
    spec.naming.duplicates = duplicates;
    return spec;
}

/// @brief Writes a small JPEG.
void writeJpeg(const fs::path& path) {
    REQUIRE(QImage(8, 8, QImage::Format_RGB888).save(QString::fromStdString(path.string())));
}

/// @brief Writes a file with nothing of interest in it.
void touch(const fs::path& path) {
    std::ofstream(path, std::ios::binary) << "x";
}

} // namespace

TEST_CASE("A RAW exports as a linear DNG that arraw opens", "[export][batch][linear][dng]") {
    const Shoot shoot;
    const test::TempDir out;
    const fs::path raw = shoot.photo("IMG_1.dng");
    const ExportSpec spec = dngSpec(out.path());
    CHECK(spec.options.format == ImageFileFormat::Dng);
    CHECK(spec.options.bitDepth == 16);
    CHECK(spec.request.rendering == Rendering::LinearCamera);

    Renderer renderer = cpuRenderer();
    const ExportBatchResult batch =
        runExportBatch(std::vector<ExportItem>{Shoot::item(raw)}, spec, renderer);
    REQUIRE(batch.files.size() == 1);
    REQUIRE(batch.files[0].status == ExportStatus::Written);
    CHECK(batch.files[0].destination == out.path() / "IMG_1.dng");

    const ImageBuffer opened = loadImage(batch.files[0].destination);
    CHECK(std::holds_alternative<CameraNative>(opened.encoding()));
    CHECK(opened.size().width == 32);
    CHECK(opened.size().height == 24);
}

TEST_CASE("A DNG beside a RAW of the same stem is numbered, and the RAW's sidecar name stays",
          "[export][batch][dng]") {
    const Shoot shoot;
    const test::TempDir out;
    const fs::path raw = shoot.photo("IMG_1.dng");
    const fs::path beside = out.file("IMG_1.CR2");
    fs::copy_file(test::fixture("linear-32x24-neutral.dng"), beside);
    {
        EditSession session(openDocument(beside));
        session.setMarks({.rating = 3});
    }
    const fs::path before = sidecarPath(beside);
    REQUIRE(before == out.file("IMG_1.xmp"));
    REQUIRE(fs::exists(before));

    Renderer renderer = cpuRenderer();
    const ExportBatchResult batch =
        runExportBatch(std::vector<ExportItem>{Shoot::item(raw)}, dngSpec(out.path()), renderer);
    REQUIRE(batch.files.size() == 1);
    CHECK(batch.files[0].status == ExportStatus::Written);
    CHECK(batch.files[0].destination == out.path() / "IMG_1_2.dng");
    CHECK(sidecarPath(beside) == before);
    CHECK(openDocument(beside).photo.marks().rating == 3);
    // The new DNG does not adopt the RAW's sidecar: it has its own name.
    CHECK(sidecarPath(batch.files[0].destination) != before);
    CHECK(openDocument(batch.files[0].destination).photo.marks().rating == 0);
    CHECK_FALSE(fs::exists(out.path() / "IMG_1.dng"));
}

TEST_CASE("A DNG beside a JPEG of the same stem is numbered, and the JPEG keeps its settings",
          "[export][batch][dng]") {
    const Shoot shoot;
    const test::TempDir out;
    const fs::path raw = shoot.photo("IMG_1.dng");
    const fs::path jpeg = out.file("IMG_1.jpg");
    writeJpeg(jpeg);
    {
        EditSession session(openDocument(jpeg));
        session.setMarks({.rating = 4});
    }
    const fs::path before = sidecarPath(jpeg);
    REQUIRE(fs::exists(before));

    Renderer renderer = cpuRenderer();
    const ExportBatchResult batch =
        runExportBatch(std::vector<ExportItem>{Shoot::item(raw)}, dngSpec(out.path()), renderer);
    REQUIRE(batch.files.size() == 1);
    CHECK(batch.files[0].status == ExportStatus::Written);
    CHECK(batch.files[0].destination == out.path() / "IMG_1_2.dng");
    CHECK(sidecarPath(jpeg) == before);
    const auto contents = readSidecar(jpeg);
    REQUIRE(contents);
    CHECK(openDocument(jpeg).photo.marks().rating == 4);
}

TEST_CASE("A TIFF export of a JPEG beside it is numbered", "[export][batch][dng]") {
    const Shoot shoot;
    const fs::path jpeg = shoot.directory.file("IMG_1.jpg");
    writeJpeg(jpeg);
    {
        EditSession session(openDocument(jpeg));
        session.setMarks({.rating = 2});
    }
    const fs::path before = sidecarPath(jpeg);
    ExportSpec spec = exportSpecOf(canonical({.format = ImageFileFormat::Tiff}));
    spec.metadata = std::nullopt;

    Renderer renderer = cpuRenderer();
    const ExportBatchResult batch =
        runExportBatch(std::vector<ExportItem>{Shoot::item(jpeg)}, spec, renderer);
    REQUIRE(batch.files.size() == 1);
    CHECK(batch.files[0].status == ExportStatus::Written);
    CHECK(batch.files[0].destination == shoot.directory.path() / "IMG_1_2.tif");
    CHECK(fs::exists(batch.files[0].destination));
    CHECK(sidecarPath(jpeg) == before);
    CHECK(openDocument(jpeg).photo.marks().rating == 2);
}

TEST_CASE("A JPEG export beside its RAW keeps the plain name", "[export][batch][dng]") {
    const Shoot shoot;
    const fs::path raw = shoot.photo("IMG_1.dng");
    ExportSpec spec = exportSpecOf(canonical({.format = ImageFileFormat::Jpeg}));
    spec.metadata = std::nullopt;

    Renderer renderer = cpuRenderer();
    const ExportBatchResult batch =
        runExportBatch(std::vector<ExportItem>{Shoot::item(raw)}, spec, renderer);
    REQUIRE(batch.files.size() == 1);
    CHECK(batch.files[0].status == ExportStatus::Written);
    CHECK(batch.files[0].destination == shoot.directory.path() / "IMG_1.jpg");
}

TEST_CASE("Under Refuse, a destination that moves a sidecar fails with DestinationMovesSidecar",
          "[export][batch][dng]") {
    const Shoot shoot;
    const test::TempDir out;
    const fs::path raw = shoot.photo("IMG_1.dng");
    const fs::path jpeg = out.file("img_1.JPG");
    writeJpeg(jpeg);
    const ExportSpec spec = dngSpec(out.path(), DuplicateNames::Refuse);

    const std::vector<ExportItem> items{Shoot::item(raw)};
    const auto preflight = preflightExports(items, spec.naming);
    REQUIRE(preflight.size() == 1);
    CHECK(preflight[0].state == PreflightState::MovesSidecar);
    CHECK(preflight[0].conflict.filename() == "img_1.JPG");

    Renderer renderer = cpuRenderer();
    const ExportBatchResult batch = runExportBatch(items, spec, renderer);
    REQUIRE(batch.files.size() == 1);
    CHECK(batch.files[0].status == ExportStatus::Failed);
    CHECK(batch.files[0].problem == ExportProblem::DestinationMovesSidecar);
    CHECK(batch.files[0].conflict == preflight[0].conflict);
    CHECK_FALSE(fs::exists(out.path() / "IMG_1.dng"));
}

TEST_CASE("A JPEG source fails a DNG export with NeedsRaw", "[export][batch][dng]") {
    const Shoot shoot;
    const test::TempDir out;
    const fs::path jpeg = shoot.directory.file("plain.jpg");
    writeJpeg(jpeg);

    Renderer renderer = cpuRenderer();
    const ExportBatchResult batch =
        runExportBatch(std::vector<ExportItem>{Shoot::item(jpeg)}, dngSpec(out.path()), renderer);
    REQUIRE(batch.files.size() == 1);
    CHECK(batch.files[0].status == ExportStatus::Failed);
    CHECK(batch.files[0].problem == ExportProblem::NeedsRaw);
    CHECK(filesIn(out.path()) == 0);
}

TEST_CASE("An explicit destination that moves a sidecar fails and is never renumbered",
          "[export][batch][dng]") {
    const Shoot shoot;
    const test::TempDir out;
    const fs::path jpeg = out.file("IMG_1.jpg");
    writeJpeg(jpeg);
    const fs::path destination = out.file("IMG_1.tif");
    ExportSpec spec = exportSpecOf(canonical({.format = ImageFileFormat::Tiff}));
    spec.metadata = std::nullopt;
    spec.collisions = CollisionPolicy::Overwrite;
    const fs::path raw = shoot.photo("IMG_1.dng");
    ExportItem item = Shoot::item(raw);
    item.destination = destination;

    const std::vector<ExportItem> items{item};
    const auto preflight = preflightExports(items, spec.naming);
    REQUIRE(preflight.size() == 1);
    CHECK(preflight[0].destination == destination);
    CHECK(preflight[0].state == PreflightState::MovesSidecar);
    CHECK(preflight[0].conflict == jpeg);

    Renderer renderer = cpuRenderer();
    const ExportBatchResult batch = runExportBatch(items, spec, renderer);
    REQUIRE(batch.files.size() == 1);
    CHECK(batch.files[0].status == ExportStatus::Failed);
    CHECK(batch.files[0].problem == ExportProblem::DestinationMovesSidecar);
    CHECK_FALSE(fs::exists(destination));
    CHECK_FALSE(fs::exists(out.file("IMG_1_2.tif")));
}

TEST_CASE("The helpers over the sidecar rule answer for one name", "[export][naming]") {
    const test::TempDir folder;
    const fs::path jpeg = folder.file("IMG_1.jpg");
    writeJpeg(jpeg);
    CHECK(sidecarMovedBy(folder.file("IMG_1.tif")) == jpeg);
    CHECK_FALSE(sidecarMovedBy(folder.file("IMG_1.jpg")));
    CHECK_FALSE(sidecarMovedBy(folder.file("IMG_2.tif")));
    CHECK(suggestedExportPath(jpeg, ImageFileFormat::Tiff) == folder.file("IMG_1_2.tif"));
    CHECK(suggestedExportPath(jpeg, ImageFileFormat::Jpeg) == folder.file("IMG_1_2.jpg"));
    CHECK(suggestedExportPath(folder.file("IMG_5.jpg"), ImageFileFormat::Png) ==
          folder.file("IMG_5.png"));

    // An existing destination is replaced, which moves no sidecar name.
    touch(folder.file("IMG_1.tif"));
    CHECK_FALSE(sidecarMovedBy(folder.file("IMG_1.tif")));
    CHECK(suggestedExportPath(jpeg, ImageFileFormat::Tiff) == folder.file("IMG_1.tif"));
}

TEST_CASE("An existing same-stem file is a collision, not a numbered name", "[export][naming]") {
    const Shoot shoot;
    const test::TempDir out;
    writeJpeg(out.file("IMG_1.jpg"));
    touch(out.file("IMG_1.tif"));
    const fs::path raw = shoot.photo("IMG_1.dng");
    const ExportSpec spec = exportSpecOf(canonical({.format = ImageFileFormat::Tiff}));
    ExportNaming naming = spec.naming;
    naming.folder = out.path();

    const std::vector<ExportItem> items{Shoot::item(raw)};
    const auto preflight = preflightExports(items, naming);
    REQUIRE(preflight.size() == 1);
    CHECK(preflight[0].destination == out.file("IMG_1.tif"));
    CHECK(preflight[0].state == PreflightState::Exists);
}

TEST_CASE("A DNG beside a RAW whose extension differs only in case is numbered",
          "[export][batch][dng]") {
    const Shoot shoot;
    const test::TempDir out;
    const fs::path raw = shoot.photo("IMG_1.dng");
    touch(out.file("IMG_1.Dng"));

    Renderer renderer = cpuRenderer();
    const ExportBatchResult batch =
        runExportBatch(std::vector<ExportItem>{Shoot::item(raw)}, dngSpec(out.path()), renderer);
    REQUIRE(batch.files.size() == 1);
    CHECK(batch.files[0].status == ExportStatus::Written);
    CHECK(batch.files[0].destination == out.path() / "IMG_1_2.dng");
}

TEST_CASE("A DNG export carries the source's make, model and exif, and BaselineExposure 0",
          "[export][batch][dng][metadata]") {
    const Shoot shoot;
    const test::TempDir out;
    const fs::path raw = shoot.photo("IMG_1.dng");
    {
        auto file = Exiv2::ImageFactory::open(raw.string());
        file->readMetadata();
        file->exifData()["Exif.Image.Make"] = "Arraw";
        file->exifData()["Exif.Image.Model"] = "Test One";
        file->exifData()["Exif.Photo.FNumber"] = Exiv2::Rational(28, 10);
        file->writeMetadata();
    }
    ExportSpec spec = dngSpec(out.path());
    spec.metadata = MetadataSelection{};

    Renderer renderer = cpuRenderer();
    const ExportBatchResult batch =
        runExportBatch(std::vector<ExportItem>{Shoot::item(raw)}, spec, renderer);
    REQUIRE(batch.files.size() == 1);
    REQUIRE(batch.files[0].status == ExportStatus::Written);

    auto written = Exiv2::ImageFactory::open(batch.files[0].destination.string());
    written->readMetadata();
    const auto& exif = written->exifData();
    REQUIRE(exif.findKey(Exiv2::ExifKey("Exif.Image.Make")) != exif.end());
    CHECK(exif.findKey(Exiv2::ExifKey("Exif.Image.Make"))->toString() == "Arraw");
    CHECK(exif.findKey(Exiv2::ExifKey("Exif.Image.Model"))->toString() == "Test One");
    REQUIRE(exif.findKey(Exiv2::ExifKey("Exif.Photo.FNumber")) != exif.end());
    CHECK(exif.findKey(Exiv2::ExifKey("Exif.Photo.FNumber"))->toRational() ==
          Exiv2::Rational(28, 10));

    const auto tiff = tiffsupport::TiffHandle::readFile(batch.files[0].destination);
    float baseline = 99.0F;
    REQUIRE(TIFFGetField(tiff.get(), TIFFTAG_BASELINEEXPOSURE, &baseline) != 0);
    CHECK(baseline == 0.0F);
}

TEST_CASE("An item's overrides reach its file only", "[export][batch][metadata]") {
    const Rig rig;
    Renderer renderer = cpuRenderer();
    ExportSpec spec = pngSpec();
    spec.metadata = MetadataSelection{};
    ExportItem changed = rig.item("changed.png");
    changed.captureOverrides = {
        .exposureTime = URational{2, 1}, .iso = 1600, .focalLength35mm = 35};
    const ExportItem plain = rig.item("plain.png");
    REQUIRE(exportPhoto(changed, spec, renderer).status == ExportStatus::Written);
    REQUIRE(exportPhoto(plain, spec, renderer).status == ExportStatus::Written);

    const ExifInfo first = readExif(rig.directory.file("changed.png"));
    const ExifInfo second = readExif(rig.directory.file("plain.png"));
    CHECK(first.exposureTime == URational{2, 1});
    CHECK(first.photographicSensitivity == 1600);
    CHECK(first.focalLengthIn35mmFilm == 35);
    CHECK(second.exposureTime == readExif(rig.photo).exposureTime);
    CHECK(second.exposureTime != first.exposureTime);
    CHECK(second.photographicSensitivity != 1600);
}
