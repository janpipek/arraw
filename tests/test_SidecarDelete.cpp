// Deleting the develop settings from a sidecar (ADR 059's amendment).

#include "support/Fixtures.h"
#include "support/LocalAdjustmentStates.h"
#include "support/SpotStates.h"
#include "support/TempDir.h"

#include <DevelopState.h>
#include <Photo.h>
#include <Sidecar.h>

#include <QLockFile>
#include <QString>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

using namespace arraw;
using Catch::Matchers::ContainsSubstring;

namespace {

namespace fs = std::filesystem;

std::string slurp(const fs::path& path) {
    std::ifstream stream(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(stream), {}};
}

/// A raw beside a sidecar that holds an edited state, a negative, a snapshot and marks.
struct Edited {
    test::TempDir directory;
    fs::path photo = directory.file("IMG_1.dng");

    explicit Edited(const PhotoMarks& marks = {.rating = 4, .label = ColorLabel::Green}) {
        fs::copy_file(test::fixture("bayer-32x24.dng"), photo);
        const Photo bare = openPhoto(photo);
        DevelopState state = test::stateWithMasks();
        state.spots = test::stateWithSpots().spots;
        state.nextSpotId = test::stateWithSpots().nextSpotId;
        state.settings.tone.exposure = 1.25F;
        NegativeSettings negative;
        negative.demosaic = Demosaic::Vng;
        negative.lens.distortion = true;
        writeSidecar(Photo(photo, bare.metadata(), state).with(negative).with(marks));
        Snapshot draft;
        draft.name = "look";
        draft.created = std::chrono::sys_seconds{std::chrono::seconds{1'790'000'000}};
        draft.state.settings.tone.exposure = 0.5F;
        const auto update = addSnapshot(photo, readSidecar(photo)->snapshots.revision, draft);
        writeSidecar(openPhoto(photo), update.collection.entries.front().id);
    }
};

/// Adds a foreign property to the sidecar's description.
void addForeign(const fs::path& sidecar) {
    std::string text = slurp(sidecar);
    const auto at = text.find("<rdf:Description");
    REQUIRE(at != std::string::npos);
    text.insert(
        at + std::string("<rdf:Description").size(),
        " xmlns:crs=\"http://ns.adobe.com/camera-raw-settings/1.0/\" crs:Exposure2012=\"+0.5\"");
    std::ofstream(sidecar, std::ios::binary) << text;
}

} // namespace

TEST_CASE("Deleting the active settings leaves no recorded state and keeps the rest",
          "[sidecar][delete]") {
    Edited shot;
    addForeign(sidecarPath(shot.photo));
    REQUIRE(deleteDevelopSettings(shot.photo, SettingsDeletion::Active));
    const auto after = readSidecar(shot.photo);
    REQUIRE(after);
    CHECK_FALSE(after->state);
    CHECK(after->marks.rating == 4);
    CHECK(after->marks.label == ColorLabel::Green);
    CHECK(after->snapshots.entries.size() == 1);
    REQUIRE(after->negative);
    CHECK(after->negative->demosaic == Demosaic::Vng);
    CHECK(after->negative->lens.distortion);
    const std::string text = slurp(sidecarPath(shot.photo));
    CHECK_THAT(text, ContainsSubstring("crs:Exposure2012"));
    CHECK_THAT(text, !ContainsSubstring("arraw:exposure"));
    CHECK_THAT(text, !ContainsSubstring("arraw:nextLocalAdjustmentId"));
    CHECK_THAT(text, !ContainsSubstring("arraw:nextSpotId"));
    CHECK_THAT(text, !ContainsSubstring("arraw:localAdjustments"));
    CHECK_THAT(text, !ContainsSubstring("arraw:spots"));
    // The photograph starts from what its kind does.
    CHECK(openPhoto(shot.photo).state() ==
          defaultStateFor(openPhoto(shot.photo).metadata().encoding));
}

TEST_CASE("Deleting everything also takes the snapshots and the negative", "[sidecar][delete]") {
    Edited shot;
    addForeign(sidecarPath(shot.photo));
    REQUIRE(deleteDevelopSettings(shot.photo, SettingsDeletion::Everything));
    const auto after = readSidecar(shot.photo);
    REQUIRE(after);
    CHECK_FALSE(after->state);
    CHECK_FALSE(after->negative);
    CHECK(after->snapshots.entries.empty());
    CHECK_FALSE(after->savedBase);
    CHECK(after->marks.rating == 4);
    CHECK(after->marks.label == ColorLabel::Green);
    const std::string text = slurp(sidecarPath(shot.photo));
    CHECK_THAT(text, ContainsSubstring("crs:Exposure2012"));
    CHECK_THAT(text, !ContainsSubstring("arraw:snapshots"));
    CHECK_THAT(text, !ContainsSubstring("savedBase"));
    CHECK_THAT(text, ContainsSubstring("snapshotRevision"));
    CHECK_THAT(text, !ContainsSubstring("demosaic"));
    CHECK_THAT(text, !ContainsSubstring("lensDistortion"));
}

TEST_CASE("Deleting everything keeps the snapshot counter and raises the revision",
          "[sidecar][delete]") {
    Edited shot(PhotoMarks{.rating = 2});
    const auto before = readSidecar(shot.photo)->snapshots;
    REQUIRE_FALSE(before.entries.empty());
    REQUIRE(deleteDevelopSettings(shot.photo, SettingsDeletion::Everything));
    const auto after = readSidecar(shot.photo)->snapshots;
    CHECK(after.entries.empty());
    CHECK(after.revision == before.revision + 1);
    CHECK(after.nextId >= before.nextId);
    // A stale session still holding the old revision is refused.
    CHECK_THROWS_AS(addSnapshot(shot.photo, before.revision, Snapshot{.name = "late"}),
                    SnapshotRevisionConflict);
}

TEST_CASE("Content outside the descriptions or without a namespace keeps the file",
          "[sidecar][delete]") {
    test::TempDir directory;
    const fs::path photo = directory.file("IMG_1.dng");
    fs::copy_file(test::fixture("bayer-32x24.dng"), photo);
    const Photo bare = openPhoto(photo);
    DevelopState state;
    state.settings.tone.exposure = 1.0F;
    writeSidecar(Photo(photo, bare.metadata(), state));
    std::string text = slurp(sidecarPath(photo));
    SECTION("an element of the packet") {
        const auto at = text.find("</rdf:RDF>");
        REQUIRE(at != std::string::npos);
        text.insert(at, "<foo:Other xmlns:foo=\"urn:x\"/>");
    }
    SECTION("an attribute without a namespace") {
        const auto at = text.find("<rdf:Description");
        REQUIRE(at != std::string::npos);
        text.insert(at + std::string("<rdf:Description").size(), " plain=\"1\"");
    }
    std::ofstream(sidecarPath(photo), std::ios::binary) << text;
    CHECK(deleteDevelopSettings(photo, SettingsDeletion::Everything));
    REQUIRE(fs::exists(sidecarPath(photo)));
    CHECK_FALSE(readSidecar(photo)->state);
}

TEST_CASE("A sidecar left with nothing is deleted", "[sidecar][delete]") {
    test::TempDir directory;
    const fs::path photo = directory.file("IMG_1.dng");
    fs::copy_file(test::fixture("bayer-32x24.dng"), photo);
    const Photo bare = openPhoto(photo);
    DevelopState state;
    state.settings.tone.exposure = 1.0F;

    SECTION("active only, no snapshots") {
        writeSidecar(Photo(photo, bare.metadata(), state));
        REQUIRE(fs::exists(sidecarPath(photo)));
        CHECK(deleteDevelopSettings(photo, SettingsDeletion::Active));
        CHECK_FALSE(fs::exists(sidecarPath(photo)));
        CHECK_FALSE(fs::exists(sidecarPath(photo).string() + ".lock"));
    }
    SECTION("everything") {
        const Edited shot(PhotoMarks{});
        REQUIRE(deleteDevelopSettings(shot.photo, SettingsDeletion::Everything));
        CHECK_FALSE(fs::exists(sidecarPath(shot.photo)));
    }
    SECTION("a mark keeps the file") {
        writeSidecar(Photo(photo, bare.metadata(), state).with(PhotoMarks{.rating = 2}));
        CHECK(deleteDevelopSettings(photo, SettingsDeletion::Everything));
        REQUIRE(fs::exists(sidecarPath(photo)));
        CHECK(readSidecar(photo)->marks.rating == 2);
    }
}

TEST_CASE("Without a sidecar or settings there is nothing to delete", "[sidecar][delete]") {
    test::TempDir directory;
    const fs::path photo = directory.file("IMG_1.dng");
    fs::copy_file(test::fixture("bayer-32x24.dng"), photo);
    CHECK_FALSE(deleteDevelopSettings(photo, SettingsDeletion::Everything));
    CHECK_FALSE(fs::exists(sidecarPath(photo)));

    writeSidecarMarks(photo, PhotoMarks{.rating = 3});
    const std::string bytes = slurp(sidecarPath(photo));
    CHECK_FALSE(deleteDevelopSettings(photo, SettingsDeletion::Everything));
    CHECK(slurp(sidecarPath(photo)) == bytes);
}

TEST_CASE("A sidecar of a newer version or one that is not XMP is refused", "[sidecar][delete]") {
    test::TempDir directory;
    const fs::path photo = directory.file("IMG_1.dng");
    fs::copy_file(test::fixture("bayer-32x24.dng"), photo);
    const fs::path sidecar = directory.file("IMG_1.xmp");

    SECTION("newer version") {
        std::ofstream(sidecar, std::ios::binary)
            << "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\"><rdf:RDF "
               "xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\"><rdf:Description "
               "rdf:about=\"\" xmlns:arraw=\"http://ns.arraw.org/develop/\" arraw:version=\"99\" "
               "arraw:exposure=\"1\"/></rdf:RDF></x:xmpmeta>";
        const std::string bytes = slurp(sidecar);
        CHECK_THROWS_WITH(deleteDevelopSettings(photo, SettingsDeletion::Active),
                          ContainsSubstring("newer"));
        CHECK(slurp(sidecar) == bytes);
    }
    SECTION("not XMP") {
        std::ofstream(sidecar, std::ios::binary) << "<note>hello</note>";
        CHECK_THROWS_AS(deleteDevelopSettings(photo, SettingsDeletion::Active), std::runtime_error);
        CHECK(slurp(sidecar) == "<note>hello</note>");
    }
}

TEST_CASE("Deleting waits for the sidecar's lock", "[sidecar][delete]") {
    Edited shot;
    const std::string bytes = slurp(sidecarPath(shot.photo));
    QLockFile lock(QString::fromStdString(sidecarPath(shot.photo).string() + ".lock"));
    REQUIRE(lock.tryLock());
    CHECK_THROWS_AS(deleteDevelopSettings(shot.photo, SettingsDeletion::Everything),
                    SidecarLockTimeout);
    CHECK(slurp(sidecarPath(shot.photo)) == bytes);
}
