#include "support/Fixtures.h"
#include "support/LensFixtures.h"
#include "support/Lensfun.h"
#include "support/LocalAdjustmentStates.h"
#include "support/SpotStates.h"
#include "support/TempDir.h"

#include <DevelopState.h>
#include <Edits.h>
#include <NegativeSettings.h>
#include <Photo.h>
#include <Sidecar.h>
#include <SidecarPaste.h>
#include <Snapshots.h>

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

using namespace arraw;

/// The headless paste of copied settings onto a photograph's sidecar (include/SidecarPaste.h, ADR
/// 059).

namespace {

namespace fs = std::filesystem;

std::string slurp(const fs::path& path) {
    std::ifstream stream(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(stream), {}};
}

void spit(const fs::path& path, const std::string& text) {
    std::ofstream(path, std::ios::binary) << text;
}

fs::path copyFixture(const test::TempDir& directory, const char* fixture, const char* name) {
    const fs::path path = directory.file(name);
    fs::copy_file(test::fixture(fixture), path);
    return path;
}

/// Copied settings whose exposure and contrast are the given ones, taken from a RAW.
CopiedSettings rawCopiedSettings(float exposure, float contrast = 0.0F) {
    DevelopSettings settings;
    settings.tone.exposure = exposure;
    settings.tone.contrast = contrast;
    return copiedSettingsOf(openPhoto(test::fixture("bayer-32x24.dng")).metadata(), settings);
}

} // namespace

TEST_CASE("Pasting onto a sidecar carries the chosen sections and keeps the rest",
          "[sidecar][paste]") {
    const test::TempDir directory;
    const fs::path path = copyFixture(directory, "bayer-32x24.dng", "IMG_1.dng");
    DevelopState state = test::stateWithMasks();
    state.spots = test::stateWithSpots().spots;
    state.nextSpotId = test::stateWithSpots().nextSpotId;
    state.settings.tone.exposure = 1.0F;
    state.settings.tone.contrast = 20.0F;
    const PhotoMarks marks{.rating = 3, .label = ColorLabel::Red};
    writeSidecar(openPhoto(path).with(state).with(marks));

    const std::vector<CopySection> sections{CopySection::Exposure};
    const SidecarPaste result =
        pasteToSidecar(path, rawCopiedSettings(0.5F, -10.0F), sections, nullptr);
    CHECK(result.status == SidecarPasteStatus::Written);
    CHECK(result.skipped.empty());

    const Photo after = openPhoto(path);
    CHECK(after.state().settings.tone.exposure == 0.5F);
    CHECK(after.state().settings.tone.contrast == 20.0F);
    CHECK(after.marks() == marks);
    CHECK(after.state().localAdjustments == state.localAdjustments);
    CHECK(after.state().spots == state.spots);
}

TEST_CASE("A photograph without a sidecar gets one, with no marks", "[sidecar][paste]") {
    const test::TempDir directory;
    const fs::path path = copyFixture(directory, "bayer-32x24.dng", "IMG_1.dng");
    REQUIRE_FALSE(fs::exists(sidecarPath(path)));

    const std::vector<CopySection> sections{CopySection::Exposure};
    CHECK(pasteToSidecar(path, rawCopiedSettings(0.5F), sections, nullptr).status ==
          SidecarPasteStatus::Written);
    const auto contents = readSidecar(path);
    REQUIRE(contents);
    REQUIRE(contents->state);
    CHECK(contents->state->settings.tone.exposure == 0.5F);
    CHECK(contents->marks == PhotoMarks{});
}

TEST_CASE("Nothing changed is nothing written", "[sidecar][paste]") {
    const test::TempDir directory;
    const std::vector<CopySection> sections{CopySection::Exposure};

    SECTION("a photograph without a sidecar keeps having none") {
        const fs::path path = copyFixture(directory, "bayer-32x24.dng", "IMG_1.dng");
        const SidecarPaste result =
            pasteToSidecar(path, rawCopiedSettings(0.0F), sections, nullptr);
        CHECK(result.status == SidecarPasteStatus::Unchanged);
        CHECK_FALSE(fs::exists(sidecarPath(path)));
    }
    SECTION("a sidecar keeps its bytes") {
        const fs::path path = copyFixture(directory, "bayer-32x24.dng", "IMG_1.dng");
        DevelopState state;
        state.settings.tone.exposure = 0.5F;
        writeSidecar(openPhoto(path).with(state));
        const std::string before = slurp(sidecarPath(path));
        const SidecarPaste result =
            pasteToSidecar(path, rawCopiedSettings(0.5F), sections, nullptr);
        CHECK(result.status == SidecarPasteStatus::Unchanged);
        CHECK(slurp(sidecarPath(path)) == before);
    }
}

TEST_CASE("What does not cross is skipped and reported", "[sidecar][paste]") {
    const test::TempDir directory;
    const fs::path path = copyFixture(directory, "testcard-61x41-srgb8.png", "shot.png");
    const std::vector<CopySection> sections{CopySection::WhiteBalance, CopySection::Exposure};
    DevelopSettings settings;
    settings.tone.exposure = 0.75F;
    settings.color.temperature = 7000.0F;
    const CopiedSettings copiedSettings =
        copiedSettingsOf(openPhoto(test::fixture("bayer-32x24.dng")).metadata(), settings);

    const SidecarPaste result = pasteToSidecar(path, copiedSettings, sections, nullptr);
    CHECK(result.status == SidecarPasteStatus::Written);
    CHECK(result.skipped == std::vector<CopySection>{CopySection::WhiteBalance});
    CHECK(openPhoto(path).state().settings.tone.exposure == 0.75F);
}

TEST_CASE("Snapshots and the saved base stay", "[sidecar][paste]") {
    const test::TempDir directory;
    const fs::path path = copyFixture(directory, "bayer-32x24.dng", "IMG_1.dng");
    writeSidecar(openPhoto(path));
    Snapshot draft;
    draft.name = "first";
    draft.created = std::chrono::sys_seconds{std::chrono::seconds{1'790'000'000}};
    draft.state.settings.tone.exposure = 0.25F;
    SnapshotUpdate update = addSnapshot(path, readSidecar(path)->snapshots.revision, draft);
    draft.name = "second";
    update = addSnapshot(path, update.collection.revision, draft);
    const SnapshotId base = update.collection.entries.front().id;
    writeSidecar(openPhoto(path), base);
    const auto before = readSidecar(path);
    REQUIRE(before);
    REQUIRE(before->snapshots.entries.size() == 2);
    REQUIRE(before->savedBase == base);

    const std::vector<CopySection> sections{CopySection::Exposure};
    REQUIRE(pasteToSidecar(path, rawCopiedSettings(1.5F), sections, nullptr).status ==
            SidecarPasteStatus::Written);
    const auto after = readSidecar(path);
    REQUIRE(after);
    CHECK(after->snapshots == before->snapshots);
    CHECK(after->savedBase == base);
    CHECK(after->state->settings.tone.exposure == 1.5F);
}

TEST_CASE("Foreign content stays", "[sidecar][paste]") {
    const test::TempDir directory;
    const fs::path path = copyFixture(directory, "bayer-32x24.dng", "IMG_1.dng");
    fs::copy_file(test::fixture("sidecar-foreign.xmp"), sidecarPath(path));
    const auto before = readSidecar(path);
    REQUIRE(before);
    REQUIRE_FALSE(before->others.empty());

    const std::vector<CopySection> sections{CopySection::Exposure};
    REQUIRE(pasteToSidecar(path, rawCopiedSettings(-0.5F), sections, nullptr).status ==
            SidecarPasteStatus::Written);
    const auto after = readSidecar(path);
    REQUIRE(after);
    CHECK(after->others == before->others);
    CHECK(after->creatorTool == before->creatorTool);
    CHECK(after->marks == before->marks);
}

namespace {

/// Copied settings from a RAW with distortion correction on and a chosen lens recorded.
CopiedSettings lensCopiedSettings() {
    const Photo source = openPhoto(test::fixture("bayer-32x24.dng"));
    NegativeSettings negative = source.negative();
    negative.lens.distortion = true;
    negative.lens.lens = RecordedLens{"Canon", "Canon EF-S 18-135mm f/3.5-5.6 IS USM", 1.6,
                                      LensOrigin::Chosen, "an old stamp"};
    return copiedSettingsOf(source.with(negative));
}

} // namespace

TEST_CASE("The lens is the target's own, matched and recorded", "[sidecar][paste][lensfun]") {
    ARRAW_REQUIRE_LENSFUN_OR_SKIP();
    const test::TempDir directory;
    const fs::path path = copyFixture(directory, "lens-canon-32x24.dng", "IMG_1.dng");
    const std::vector<CopySection> sections{CopySection::Lens};

    const SidecarPaste result =
        pasteToSidecar(path, lensCopiedSettings(), sections, &test::fixtureDatabase());
    CHECK(result.status == SidecarPasteStatus::Written);
    const NegativeSettings saved = openPhoto(path).negative();
    CHECK(saved.lens.distortion);
    REQUIRE(saved.lens.lens);
    CHECK(saved.lens.lens->origin == LensOrigin::Matched);
    CHECK(saved.lens.lens->database == test::fixtureDatabase().stamp());
}

TEST_CASE("Without a database a paste that needs one writes nothing", "[sidecar][paste][lensfun]") {
    ARRAW_REQUIRE_LENSFUN_OR_SKIP();
    const test::TempDir directory;
    const std::vector<CopySection> sections{CopySection::Lens};

    SECTION("no sidecar stays none") {
        const fs::path path = copyFixture(directory, "lens-canon-32x24.dng", "IMG_1.dng");
        const SidecarPaste result = pasteToSidecar(path, lensCopiedSettings(), sections, nullptr);
        CHECK(result.status == SidecarPasteStatus::LensDatabaseNeeded);
        CHECK_FALSE(fs::exists(sidecarPath(path)));
    }
    SECTION("a sidecar keeps its bytes") {
        const fs::path path = copyFixture(directory, "lens-canon-32x24.dng", "IMG_1.dng");
        DevelopState state;
        state.settings.tone.exposure = 0.5F;
        writeSidecar(openPhoto(path).with(state));
        const std::string before = slurp(sidecarPath(path));
        CHECK(pasteToSidecar(path, lensCopiedSettings(), sections, nullptr).status ==
              SidecarPasteStatus::LensDatabaseNeeded);
        CHECK(slurp(sidecarPath(path)) == before);
    }
}

TEST_CASE("A sidecar of a newer version is not written over", "[sidecar][paste]") {
    const test::TempDir directory;
    const fs::path path = copyFixture(directory, "bayer-32x24.dng", "IMG_1.dng");
    const std::string newer =
        "<?xpacket begin=\"\" id=\"W5M0MpCehiHzreSzNTczkc9d\"?>"
        "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\"><rdf:RDF "
        "xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\"><rdf:Description "
        "rdf:about=\"\" xmlns:arraw=\"http://ns.arraw.org/develop/\" arraw:version=\"99\" "
        "arraw:exposure=\"3\"/></rdf:RDF></x:xmpmeta>";
    spit(sidecarPath(path), newer);

    const std::vector<CopySection> sections{CopySection::Exposure};
    CHECK_THROWS_AS(pasteToSidecar(path, rawCopiedSettings(0.5F), sections, nullptr),
                    std::runtime_error);
    CHECK(slurp(sidecarPath(path)) == newer);
}

TEST_CASE("A file that is not a photograph throws", "[sidecar][paste]") {
    const test::TempDir directory;
    const fs::path path = directory.file("x.dng");
    spit(path, "this is not a photograph");
    const std::vector<CopySection> sections{CopySection::Exposure};
    CHECK_THROWS_AS(pasteToSidecar(path, rawCopiedSettings(0.5F), sections, nullptr),
                    std::runtime_error);
    CHECK_FALSE(fs::exists(sidecarPath(path)));
}

TEST_CASE("Copied settings that are not valid are refused before anything is written",
          "[sidecar][paste]") {
    const test::TempDir directory;
    const fs::path path = copyFixture(directory, "bayer-32x24.dng", "IMG_1.dng");

    SECTION("a value out of range") {
        CopiedSettings copiedSettings = rawCopiedSettings(0.5F);
        copiedSettings.settings.tone.exposure = 1000.0F;
        const std::vector<CopySection> sections{CopySection::Exposure};
        CHECK_THROWS_AS(pasteToSidecar(path, copiedSettings, sections, nullptr),
                        std::invalid_argument);
    }
    SECTION("a section that cannot be copied") {
        const std::vector<CopySection> sections{static_cast<CopySection>(250)};
        CHECK_THROWS_AS(pasteToSidecar(path, rawCopiedSettings(0.5F), sections, nullptr),
                        std::invalid_argument);
    }
    CHECK_FALSE(fs::exists(sidecarPath(path)));
}

TEST_CASE("Grain turned on gets a seed, one already there is kept", "[sidecar][paste]") {
    const test::TempDir directory;
    const fs::path fresh = copyFixture(directory, "bayer-32x24.dng", "IMG_1.dng");
    const fs::path seeded = copyFixture(directory, "bayer-32x24.dng", "IMG_2.dng");
    DevelopState state;
    state.settings.effects.grain.amount = 10.0F;
    state.settings.effects.grain.seed = 77;
    writeSidecar(openPhoto(seeded).with(state));

    DevelopSettings settings;
    settings.effects.grain.amount = 40.0F;
    const CopiedSettings copiedSettings =
        copiedSettingsOf(openPhoto(test::fixture("bayer-32x24.dng")).metadata(), settings);
    const std::vector<CopySection> sections{CopySection::Grain};
    const GrainEntropy entropy = [] { return std::uint32_t{12345}; };

    REQUIRE(
        pasteToSidecar(fresh, copiedSettings, sections, nullptr, discardedDiagnostics(), entropy)
            .status == SidecarPasteStatus::Written);
    REQUIRE(
        pasteToSidecar(seeded, copiedSettings, sections, nullptr, discardedDiagnostics(), entropy)
            .status == SidecarPasteStatus::Written);
    const auto grainOf = [](const fs::path& p) {
        return openPhoto(p).state().settings.effects.grain;
    };
    CHECK(grainOf(fresh).amount == 40.0F);
    CHECK(grainOf(fresh).seed != 0);
    CHECK(grainOf(seeded).amount == 40.0F);
    CHECK(grainOf(seeded).seed == 77);
}
