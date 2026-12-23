#include "support/TempDir.h"

#include <ExportBatch.h>
#include <ExportNaming.h>

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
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

namespace {

ExportItem itemOf(const std::filesystem::path& input,
                  std::vector<std::filesystem::path> companions = {}) {
    ExportItem item;
    item.input = input;
    item.companions = std::move(companions);
    return item;
}

void touchFile(const std::filesystem::path& path) {
    std::ofstream(path).put('x');
}

} // namespace

TEST_CASE("Preflight marks a destination that is an input, or a companion of one",
          "[export][naming][preflight]") {
    const arraw::test::TempDir temp;
    const auto dir = temp.path();
    // A JPEG shot exported as JPEG into its own folder, and a RAW whose camera JPEG is the target.
    touchFile(dir / "a.jpg");
    touchFile(dir / "b.dng");
    touchFile(dir / "b.jpg");
    const std::vector<ExportItem> items{itemOf(dir / "a.jpg"),
                                        itemOf(dir / "b.dng", {dir / "b.jpg"})};
    const ExportNaming naming{
        .folder = dir, .format = ImageFileFormat::Jpeg, .duplicates = DuplicateNames::Refuse};
    const auto entries = preflightExports(items, naming);
    REQUIRE(entries.size() == 2);
    CHECK(entries[0].state == PreflightState::IsInput);
    CHECK(entries[0].conflict == dir / "a.jpg");
    CHECK(entries[1].state == PreflightState::IsInput);
    CHECK(entries[1].destination == dir / "b.jpg");
    CHECK(entries[1].conflict == dir / "b.jpg");

    // Another folder is clear.
    const auto elsewhere = preflightExports(
        items, ExportNaming{.folder = dir / "out", .format = ImageFileFormat::Jpeg});
    CHECK(elsewhere[0].state == PreflightState::Ready);
    CHECK(elsewhere[1].state == PreflightState::Ready);
}

TEST_CASE("Preflight marks the second file of a stem under Refuse and numbers it under Number",
          "[export][naming][preflight]") {
    const std::vector<ExportItem> items{itemOf("/a/x.nef"), itemOf("/b/x.nef")};
    const auto refused =
        preflightExports(items, ExportNaming{.folder = "/nowhere/out",
                                             .format = ImageFileFormat::Png,
                                             .duplicates = DuplicateNames::Refuse});
    CHECK(refused[0].state == PreflightState::Ready);
    CHECK(refused[1].state == PreflightState::Duplicate);
    CHECK(refused[1].destination == refused[0].destination);
    CHECK(refused[1].conflict == std::filesystem::path("/a/x.nef"));

    const auto numbered =
        preflightExports(items, ExportNaming{.folder = "/nowhere/out",
                                             .format = ImageFileFormat::Png,
                                             .duplicates = DuplicateNames::Number});
    CHECK(numbered[0].destination == std::filesystem::path("/nowhere/out/x.png"));
    CHECK(numbered[1].destination == std::filesystem::path("/nowhere/out/x_2.png"));
    CHECK(numbered[1].state == PreflightState::Ready);
}

TEST_CASE("Preflight sees an existing file", "[export][naming][preflight]") {
    const arraw::test::TempDir temp;
    touchFile(temp.path() / "x.png");
    const std::vector<ExportItem> items{itemOf("/a/x.nef"), itemOf("/a/y.nef")};
    const auto entries = preflightExports(
        items, ExportNaming{.folder = temp.path(), .format = ImageFileFormat::Png});
    CHECK(entries[0].state == PreflightState::Exists);
    CHECK(entries[1].state == PreflightState::Ready);
}

TEST_CASE("An item's own destination is used as it is", "[export][naming][preflight]") {
    const std::vector<ExportItem> items{[] {
                                            ExportItem item = itemOf("/a/x.nef");
                                            item.destination = "/out/chosen.tif";
                                            return item;
                                        }(),
                                        itemOf("/a/y.nef")};
    const auto entries = preflightExports(
        items, ExportNaming{.folder = "/nowhere/out", .format = ImageFileFormat::Png});
    CHECK(entries[0].destination == std::filesystem::path("/out/chosen.tif"));
    CHECK(entries[1].destination == std::filesystem::path("/nowhere/out/y.png"));
}

TEST_CASE("Preflight finds a destination that differs from an input only in case on a "
          "case-insensitive file system",
          "[export][naming][preflight]") {
    const arraw::test::TempDir temp;
    const auto dir = temp.path();
    touchFile(dir / "Shot.JPG");
    if (!std::filesystem::exists(dir / "shot.jpg")) {
        SKIP("the file system is case-sensitive");
    }
    const std::vector<ExportItem> items{itemOf(dir / "Shot.JPG")};
    const auto entries =
        preflightExports(items, ExportNaming{.folder = dir,
                                             .format = ImageFileFormat::Jpeg,
                                             .duplicates = DuplicateNames::Refuse});
    // The plain name is "Shot.jpg": the input under another case.
    CHECK(entries[0].state == PreflightState::IsInput);
}

TEST_CASE("Preflight writes nothing", "[export][naming][preflight]") {
    const arraw::test::TempDir temp;
    const auto dir = temp.path();
    const auto out = dir / "out";
    std::filesystem::create_directory(out);
    touchFile(dir / "x.nef");
    touchFile(dir / "x.jpg");
    touchFile(dir / "y.nef");
    touchFile(out / "y.png");
    const std::vector<ExportItem> items{itemOf(dir / "x.nef", {dir / "x.jpg"}),
                                        itemOf(dir / "y.nef")};

    const auto listing = [&] {
        std::map<std::string, std::uintmax_t> files;
        for (const auto& entry : std::filesystem::recursive_directory_iterator(dir)) {
            files[entry.path().generic_string()] =
                entry.is_directory() ? 0 : std::filesystem::file_size(entry.path());
        }
        return files;
    };
    const auto before = listing();
    const auto entries =
        preflightExports(items, ExportNaming{.folder = out, .format = ImageFileFormat::Png});
    CHECK(entries[1].state == PreflightState::Exists);
    CHECK(listing() == before);
}

TEST_CASE("Preflight compares earlier destinations normalised", "[export][naming][preflight]") {
    const arraw::test::TempDir temp;
    const auto dir = temp.path();
    ExportItem own = itemOf("/a/other.nef");
    own.destination = dir / "." / "x.png";
    const std::vector<ExportItem> items{own, itemOf("/b/x.nef")};
    const auto entries =
        preflightExports(items, ExportNaming{.folder = dir,
                                             .format = ImageFileFormat::Png,
                                             .duplicates = DuplicateNames::Refuse});
    CHECK(entries[0].state == PreflightState::Ready);
    CHECK(entries[1].state == PreflightState::Duplicate);
    CHECK(entries[1].conflict == std::filesystem::path("/a/other.nef"));
}

TEST_CASE("Numbering avoids explicit destinations", "[export][naming][preflight]") {
    ExportItem own = itemOf("/a/other.nef");
    own.destination = "/out/x.png";
    const std::vector<ExportItem> items{own, itemOf("/a/x.nef")};
    const auto entries =
        preflightExports(items, ExportNaming{.folder = "/out",
                                             .format = ImageFileFormat::Png,
                                             .duplicates = DuplicateNames::Number});
    CHECK(entries[0].destination == std::filesystem::path("/out/x.png"));
    CHECK(entries[0].state == PreflightState::Ready);
    CHECK(entries[1].destination == std::filesystem::path("/out/x_2.png"));
    CHECK(entries[1].state == PreflightState::Ready);
}

TEST_CASE("Numbering avoids the input of an item that has its own destination",
          "[export][naming][preflight]") {
    ExportItem own = itemOf("/a/x.png");
    own.destination = "/elsewhere/z.png";
    const std::vector<ExportItem> items{own, itemOf("/b/x.nef")};
    const auto entries =
        preflightExports(items, ExportNaming{.folder = "/a",
                                             .format = ImageFileFormat::Png,
                                             .duplicates = DuplicateNames::Number});
    CHECK(entries[1].destination == std::filesystem::path("/a/x_2.png"));
    CHECK(entries[1].state == PreflightState::Ready);
}

TEST_CASE("Numbering does not avoid companions", "[export][naming][preflight]") {
    const std::vector<ExportItem> items{itemOf("/a/x.nef", {"/out/x.png"})};
    const auto entries =
        preflightExports(items, ExportNaming{.folder = "/out",
                                             .format = ImageFileFormat::Png,
                                             .duplicates = DuplicateNames::Number});
    CHECK(entries[0].destination == std::filesystem::path("/out/x.png"));
    CHECK(entries[0].state == PreflightState::IsInput);
}

TEST_CASE("Preflight reports states in the order IsInput, Duplicate, Exists",
          "[export][naming][preflight]") {
    const arraw::test::TempDir temp;
    const auto dir = temp.path();
    touchFile(dir / "a.png");
    touchFile(dir / "b.png");
    // a.png is an input and an earlier destination; b.png is a repeat and exists.
    ExportItem first = itemOf(dir / "a.png");
    first.destination = dir / "a.png";
    ExportItem second = itemOf("/x/a.nef");
    const std::vector<ExportItem> items{first, second, itemOf("/x/b.nef"), itemOf("/y/b.nef")};
    const auto entries =
        preflightExports(items, ExportNaming{.folder = dir,
                                             .format = ImageFileFormat::Png,
                                             .duplicates = DuplicateNames::Refuse});
    CHECK(entries[0].state == PreflightState::IsInput);
    CHECK(entries[1].state == PreflightState::IsInput);
    CHECK(entries[2].state == PreflightState::Exists);
    CHECK(entries[3].state == PreflightState::Duplicate);
}

TEST_CASE("Preflight sees an input through a symlink", "[export][naming][preflight]") {
    const arraw::test::TempDir temp;
    const auto dir = temp.path();
    touchFile(dir / "real.nef");
    std::filesystem::create_directory(dir / "out");
    std::error_code error;
    std::filesystem::create_symlink(dir / "real.nef", dir / "out" / "real.png", error);
    if (error) {
        SKIP("symbolic links cannot be created here");
    }
    const std::vector<ExportItem> items{itemOf(dir / "real.nef")};
    const auto entries =
        preflightExports(items, ExportNaming{.folder = dir / "out",
                                             .format = ImageFileFormat::Png,
                                             .duplicates = DuplicateNames::Refuse});
    CHECK(entries[0].state == PreflightState::IsInput);
}

TEST_CASE("An own destination that is the item's input is refused", "[export][naming][preflight]") {
    const arraw::test::TempDir temp;
    touchFile(temp.path() / "x.png");
    ExportItem item = itemOf(temp.path() / "x.png");
    item.destination = temp.path() / "x.png";
    const std::vector<ExportItem> items{item};
    const auto entries = preflightExports(items, ExportNaming{});
    CHECK(entries[0].state == PreflightState::IsInput);
}

TEST_CASE("A numbered name that exists is reported as Exists", "[export][naming][preflight]") {
    const arraw::test::TempDir temp;
    touchFile(temp.path() / "x_2.png");
    const std::vector<ExportItem> items{itemOf("/a/x.nef"), itemOf("/b/x.nef")};
    const auto entries =
        preflightExports(items, ExportNaming{.folder = temp.path(),
                                             .format = ImageFileFormat::Png,
                                             .duplicates = DuplicateNames::Number});
    CHECK(entries[0].state == PreflightState::Ready);
    CHECK(entries[1].destination == temp.path() / "x_2.png");
    CHECK(entries[1].state == PreflightState::Exists);
}

TEST_CASE("Preflight with no folder names each file beside its photograph",
          "[export][naming][preflight]") {
    const arraw::test::TempDir temp;
    const std::filesystem::path first = temp.path() / "one";
    const std::filesystem::path second = temp.path() / "two";
    std::filesystem::create_directories(first);
    std::filesystem::create_directories(second);
    touchFile(first / "a.nef");
    touchFile(second / "b.nef");
    const std::vector<ExportItem> items{itemOf(first / "a.nef"), itemOf(second / "b.nef")};
    const auto entries = preflightExports(items, ExportNaming{});
    REQUIRE(entries.size() == 2);
    CHECK(entries[0].destination == first / "a.jpg");
    CHECK(entries[0].state == PreflightState::Ready);
    CHECK(entries[1].destination == second / "b.jpg");
    CHECK(entries[1].state == PreflightState::Ready);
}

TEST_CASE("Preflight sees an input through a hard link", "[export][naming][preflight]") {
    const arraw::test::TempDir temp;
    const auto dir = temp.path();
    touchFile(dir / "real.nef");
    std::filesystem::create_directory(dir / "out");
    std::error_code error;
    std::filesystem::create_hard_link(dir / "real.nef", dir / "out" / "real.png", error);
    if (error) {
        SKIP("hard links cannot be created here");
    }
    const std::vector<ExportItem> items{itemOf(dir / "real.nef")};
    const auto entries =
        preflightExports(items, ExportNaming{.folder = dir / "out",
                                             .format = ImageFileFormat::Png,
                                             .duplicates = DuplicateNames::Refuse});
    CHECK(entries[0].state == PreflightState::IsInput);
}

TEST_CASE("A dangling symlink at the destination is reported as Exists",
          "[export][naming][preflight]") {
    const arraw::test::TempDir temp;
    std::error_code error;
    std::filesystem::create_symlink(temp.path() / "missing", temp.path() / "x.png", error);
    if (error) {
        SKIP("symbolic links cannot be created here");
    }
    const std::vector<ExportItem> items{itemOf("/a/x.nef")};
    const auto entries = preflightExports(
        items, ExportNaming{.folder = temp.path(), .format = ImageFileFormat::Png});
    CHECK(entries[0].state == PreflightState::Exists);
}
