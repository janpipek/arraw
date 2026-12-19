#include "support/TempDir.h"

#include <ExportNaming.h>

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <vector>

using namespace arraw;

TEST_CASE("A known image extension is replaced, any other is kept and extended",
          "[export][naming]") {
    using std::filesystem::path;
    REQUIRE(withSuffix("a/shot.png", ImageFileFormat::Jpeg) == path("a/shot.jpg"));
    REQUIRE(withSuffix("shot.TIF", ImageFileFormat::Png) == path("shot.png"));
    REQUIRE(withSuffix("shot.tiff", ImageFileFormat::Jpeg) == path("shot.jpg"));
    REQUIRE(withSuffix("shot.JPEG", ImageFileFormat::Tiff) == path("shot.tif"));
    REQUIRE(withSuffix("shot.v2", ImageFileFormat::Png) == path("shot.v2.png"));
    REQUIRE(withSuffix("shot", ImageFileFormat::Tiff) == path("shot.tif"));
}

TEST_CASE("An extension that already belongs to the format is left alone", "[export][naming]") {
    using std::filesystem::path;
    REQUIRE(withSuffix("shot.jpeg", ImageFileFormat::Jpeg) == path("shot.jpeg"));
    REQUIRE(withSuffix("shot.JPG", ImageFileFormat::Jpeg) == path("shot.JPG"));
    REQUIRE(withSuffix("shot.tiff", ImageFileFormat::Tiff) == path("shot.tiff"));
    REQUIRE(withSuffix("shot.PNG", ImageFileFormat::Png) == path("shot.PNG"));
}

TEST_CASE("The suggested name is the source's, in its folder", "[export][naming]") {
    using std::filesystem::path;
    REQUIRE(suggestedPath("/photos/day/IMG_001.CR2", ImageFileFormat::Jpeg) ==
            path("/photos/day/IMG_001.jpg"));
    REQUIRE(suggestedPath("IMG_001.dng", ImageFileFormat::Tiff) == path("IMG_001.tif"));
}

namespace {

using Paths = std::vector<std::filesystem::path>;

}

TEST_CASE("Targets are the stems in the folder with the format's suffix", "[export][naming]") {
    const Paths sources{"/a/one.nef", "/b/two.cr2"};
    const Paths targets = targetPaths(sources, "/out", ImageFileFormat::Tiff);
    CHECK(targets == Paths{"/out/one.tif", "/out/two.tif"});
    CHECK(targetPaths({}, "/out", ImageFileFormat::Jpeg).empty());
}

TEST_CASE("Targets of equal stems are numbered from 2, in the order given", "[export][naming]") {
    const Paths sources{"/a/x.nef", "/b/x.nef", "/c/x.cr2"};
    CHECK(targetPaths(sources, "/out", ImageFileFormat::Jpeg) ==
          Paths{"/out/x.jpg", "/out/x_2.jpg", "/out/x_3.jpg"});
    // Deterministic.
    CHECK(targetPaths(sources, "/out", ImageFileFormat::Jpeg) ==
          targetPaths(sources, "/out", ImageFileFormat::Jpeg));
}

TEST_CASE("Targets collide whatever the letter case of the stem", "[export][naming]") {
    const Paths sources{"/a/IMG_1.NEF", "/b/img_1.nef"};
    CHECK(targetPaths(sources, "/out", ImageFileFormat::Png) ==
          Paths{"/out/IMG_1.png", "/out/img_1_2.png"});
}

TEST_CASE("A numbered target does not take a name another stem needs", "[export][naming]") {
    const Paths sources{"/a/x.nef", "/b/x.nef", "/c/x_2.nef"};
    const Paths targets = targetPaths(sources, "/out", ImageFileFormat::Jpeg);
    CHECK(targets == Paths{"/out/x.jpg", "/out/x_2.jpg", "/out/x_2_2.jpg"});
}

TEST_CASE("A target is never one of the sources", "[export][naming]") {
    // A JPEG shot exported as JPEG into its own folder.
    const Paths sources{"/out/a.jpg", "/out/B.JPG", "/x/a.nef"};
    const Paths targets = targetPaths(sources, "/out", ImageFileFormat::Jpeg);
    CHECK(targets == Paths{"/out/a_2.jpg", "/out/B_2.jpg", "/out/a_3.jpg"});
}

// Protects Windows, where .string() would pass through the narrow code page; passes on Linux either
// way.
TEST_CASE("Names and numbering keep non-ASCII stems intact", "[export][naming]") {
    using std::filesystem::path;
    const path stem = std::filesystem::path(u8"Fotó_日本_Ünï");
    const path source = path("/a") / (stem.native() + path(".nef").native());
    const path expected = path("/out") / (stem.native() + path(".jpg").native());

    CHECK(suggestedPath(source, ImageFileFormat::Jpeg).filename() == expected.filename());
    CHECK(withSuffix(path("/out") / stem, ImageFileFormat::Jpeg) == expected);

    const Paths sources{source, path("/b") / source.filename(),
                        path("/c") / path(stem.native() + path(".NEF").native())};
    const Paths targets = targetPaths(sources, "/out", ImageFileFormat::Jpeg);
    REQUIRE(targets.size() == 3);
    CHECK(targets[0] == expected);
    CHECK(targets[1].stem().u8string() == stem.u8string() + u8"_2");
    CHECK(targets[2].stem().u8string() == stem.u8string() + u8"_3");
    CHECK(numberedPath(expected, 4).stem().u8string() == stem.u8string() + u8"_4");
    CHECK(numberedPath(expected, 1) == expected);
}

TEST_CASE("uniquePath gives the next free _N name", "[export][naming]") {
    namespace fs = std::filesystem;
    const arraw::test::TempDir temp;
    const fs::path dir = temp.path();
    const fs::path wanted = dir / "shot.jpg";
    CHECK(uniquePath(wanted) == wanted);
    std::ofstream(wanted).put('x');
    CHECK(uniquePath(wanted) == dir / "shot_2.jpg");
    std::ofstream(dir / "shot_2.jpg").put('x');
    CHECK(uniquePath(wanted) == dir / "shot_3.jpg");
}

TEST_CASE("uniquePath counts a dangling symlink as taken", "[export][naming]") {
    namespace fs = std::filesystem;
    const arraw::test::TempDir temp;
    std::error_code error;
    fs::create_symlink(temp.path() / "missing", temp.path() / "shot.jpg", error);
    if (error) {
        SKIP("cannot create symlinks here");
    }
    CHECK(uniquePath(temp.path() / "shot.jpg") == temp.path() / "shot_2.jpg");
}

TEST_CASE("uniquePath throws when a path cannot be checked", "[export][naming]") {
    namespace fs = std::filesystem;
    const arraw::test::TempDir temp;
    const fs::path sub = temp.path() / "locked";
    fs::create_directory(sub);
    fs::permissions(sub, fs::perms::none);
    std::error_code error;
    const bool readable = fs::exists(sub / "probe", error) || !error;
    if (readable) {
        fs::permissions(sub, fs::perms::owner_all);
        SKIP("the folder can be read anyway (running as root)");
    }
    CHECK_THROWS_AS(uniquePath(sub / "shot.jpg"), fs::filesystem_error);
    fs::permissions(sub, fs::perms::owner_all);
}
