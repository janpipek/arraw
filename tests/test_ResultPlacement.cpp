#include "ResultPlacement.h"
#include "support/TempDir.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

#ifndef _WIN32
#include <sys/stat.h>
#endif

using namespace arraw;
namespace fs = std::filesystem;

namespace {

/// @brief Writes a file with the given content.
void touch(const fs::path& path, const std::string& content = "x") {
    std::ofstream(path, std::ios::binary) << content;
}

/// @brief Reads a whole file.
std::string read(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), {});
}

/// @brief Gives UTF-8 text from a char8_t literal.
std::string utf8(const std::u8string& text) {
    return {text.begin(), text.end()};
}

#ifndef _WIN32
/// @brief Removes a file when the scope ends.
struct RemoveGuard {
    fs::path path;
    ~RemoveGuard() {
        std::error_code ignored;
        fs::remove(path, ignored);
    }
};
#endif

/// @brief Counts the hidden copies left in a folder.
int hiddenCopies(const fs::path& folder) {
    return static_cast<int>(std::count_if(
        fs::directory_iterator(folder), fs::directory_iterator(), [](const fs::directory_entry& e) {
            return e.path().filename().string().rfind(".arraw-result-", 0) == 0;
        }));
}

} // namespace

TEST_CASE("A name whose stem any file or sidecar has is taken: the result gets the next _N",
          "[tools][place]") {
    test::TempDir dir;
    const fs::path result = dir.file("result.tif");

    SECTION("a free name is used as it is") {
        touch(result);
        const fs::path placed = placeResult(result, dir.path(), "IMG_1", "-pano", "dng");
        CHECK(placed == dir.file("IMG_1-pano.dng"));
        CHECK(fs::exists(placed));
        CHECK_FALSE(fs::exists(result));
    }
    SECTION("another extension takes the stem") {
        touch(dir.file("IMG_1-pano.tif"));
        touch(result);
        CHECK(placeResult(result, dir.path(), "IMG_1", "-pano", "dng") ==
              dir.file("IMG_1-pano_2.dng"));
    }
    SECTION("a sidecar takes the stem") {
        touch(dir.file("IMG_1-pano.xmp"));
        touch(dir.file("IMG_1-pano_2.dng.xmp"));
        touch(result);
        CHECK(placeResult(result, dir.path(), "IMG_1", "-pano", ".dng") ==
              dir.file("IMG_1-pano_3.dng"));
    }
    SECTION("a longer stem does not") {
        touch(dir.file("IMG_1-panorama.tif"));
        touch(result);
        CHECK(placeResult(result, dir.path(), "IMG_1", "-pano", "dng") ==
              dir.file("IMG_1-pano.dng"));
    }
}

TEST_CASE("An empty extension gives a bare name", "[tools][place]") {
    test::TempDir dir;
    touch(dir.file("result.bin"));
    CHECK(placeResult(dir.file("result.bin"), dir.path(), "a", "-s", "") == dir.file("a-s"));
}

TEST_CASE("Stems compare case-insensitively", "[tools][place]") {
    test::TempDir dir;
    touch(dir.file("img_1-PANO.TIF"));
    touch(dir.file("result.tif"));
    CHECK(placeResult(dir.file("result.tif"), dir.path(), "IMG_1", "-pano", "dng") ==
          dir.file("IMG_1-pano_2.dng"));
}

TEST_CASE("A result name taken between choosing and moving is not overwritten", "[tools][place]") {
    for (const bool noLinks : {false, true}) {
        CAPTURE(noLinks);
        test::TempDir dir;
        touch(dir.file("result.tif"), "result");
        ResultPlacementSeams seams;
        seams.noLinks = noLinks;
        bool taken = false;
        seams.beforeMove = [&](const fs::path& target) {
            if (!taken) {
                taken = true;
                touch(target, "other");
            }
        };
        const fs::path placed =
            placeResult(dir.file("result.tif"), dir.path(), "a", "-s", "tif", seams);
        CHECK(placed == dir.file("a-s_2.tif"));
        CHECK(read(dir.file("a-s.tif")) == "other");
        CHECK(read(placed) == "result");
    }
}

TEST_CASE("The move across file systems goes through a hidden copy", "[tools][place]") {
    test::TempDir dir;
    touch(dir.file("result.tif"), "result");

    SECTION("forced by a seam") {
        ResultPlacementSeams seams;
        seams.forceCopy = true;
        bool seenHidden = false;
        seams.beforeMove = [&](const fs::path&) {
            seenHidden = seenHidden || hiddenCopies(dir.path()) > 0;
        };
        const fs::path placed =
            placeResult(dir.file("result.tif"), dir.path(), "a", "", "tif", seams);
        CHECK(seenHidden);
        CHECK(read(placed) == "result");
        CHECK_FALSE(fs::exists(dir.file("result.tif")));
        CHECK(hiddenCopies(dir.path()) == 0);
    }
    SECTION("a taken name after the copy gives the next one") {
        ResultPlacementSeams seams;
        seams.forceCopy = true;
        int calls = 0;
        seams.beforeMove = [&](const fs::path& target) {
            if (++calls == 1) {
                touch(target);
            }
        };
        CHECK(placeResult(dir.file("result.tif"), dir.path(), "a", "", "tif", seams) ==
              dir.file("a_2.tif"));
        CHECK(hiddenCopies(dir.path()) == 0);
    }
#ifndef _WIN32
    SECTION("a real second file system") {
        const fs::path other = "/dev/shm";
        std::error_code error;
        if (!fs::is_directory(other, error)) {
            SKIP("no second file system found");
        }
        std::random_device device;
        const fs::path source = other / ("arraw-place-test-" + std::to_string(device()));
        RemoveGuard guard{source};
        {
            std::ofstream probe(source, std::ios::binary);
            probe << "far";
            if (!probe) {
                SKIP("cannot create a file in /dev/shm");
            }
        }
        struct stat shm{};
        struct stat tmp{};
        if (::stat(other.c_str(), &shm) != 0 || ::stat(dir.path().c_str(), &tmp) != 0 ||
            shm.st_dev == tmp.st_dev) {
            SKIP("the temp folder is on the same file system as /dev/shm");
        }
        const fs::path placed = placeResult(source, dir.path(), "a", "", "tif");
        CHECK(read(placed) == "far");
        CHECK_FALSE(fs::exists(source));
        CHECK(hiddenCopies(dir.path()) == 0);
    }
#endif
}

TEST_CASE("Without hard links an exclusive placeholder keeps the name", "[tools][place]") {
    test::TempDir dir;
    touch(dir.file("result.tif"), "result");
    touch(dir.file("a.tif"));
    ResultPlacementSeams seams;
    seams.noLinks = true;
    const fs::path placed = placeResult(dir.file("result.tif"), dir.path(), "a", "", "tif", seams);
    CHECK(placed == dir.file("a_2.tif"));
    CHECK(read(placed) == "result");
    CHECK_FALSE(fs::exists(dir.file("result.tif")));
}

TEST_CASE("Copying and no links combine", "[tools][place]") {
    test::TempDir dir;
    touch(dir.file("result.tif"), "result");
    touch(dir.file("a.tif"));
    ResultPlacementSeams seams;
    seams.forceCopy = true;
    seams.noLinks = true;
    const fs::path placed = placeResult(dir.file("result.tif"), dir.path(), "a", "", "tif", seams);
    CHECK(placed == dir.file("a_2.tif"));
    CHECK(read(placed) == "result");
    CHECK_FALSE(fs::exists(dir.file("result.tif")));
    CHECK(hiddenCopies(dir.path()) == 0);
}

TEST_CASE("A failed copy leaves no hidden file behind", "[tools][place]") {
    test::TempDir dir;
    ResultPlacementSeams seams;
    seams.forceCopy = true;

    SECTION("the move fails after the hidden copy exists") {
        touch(dir.file("result.tif"), "result");
        bool seenHidden = false;
        seams.beforeMove = [&](const fs::path&) {
            seenHidden = hiddenCopies(dir.path()) == 1;
            throw std::runtime_error("stop");
        };
        CHECK_THROWS_AS(placeResult(dir.file("result.tif"), dir.path(), "a", "", "tif", seams),
                        std::runtime_error);
        CHECK(seenHidden);
        CHECK(hiddenCopies(dir.path()) == 0);
        CHECK(fs::exists(dir.file("result.tif")));
        CHECK_FALSE(fs::exists(dir.file("a.tif")));
    }
    SECTION("the source is missing") {
        CHECK_THROWS_AS(placeResult(dir.file("missing.tif"), dir.path(), "a", "", "tif", seams),
                        std::runtime_error);
        CHECK(hiddenCopies(dir.path()) == 0);
        CHECK_FALSE(fs::exists(dir.file("a.tif")));
    }
}

TEST_CASE("Non-ASCII names are placed intact", "[tools][place]") {
    test::TempDir dir;
    const std::string stem = utf8(u8"Fotó_Ünï-日本");
    touch(dir.file("result.tif"), "result");
    const fs::path placed = placeResult(dir.file("result.tif"), dir.path(), stem, "-pano", "dng");
    CHECK(placed.filename().u8string() == u8"Fotó_Ünï-日本-pano.dng");
    CHECK(read(placed) == "result");

    touch(dir.file("result.tif"), "again");
    CHECK(placeResult(dir.file("result.tif"), dir.path(), stem, "-pano", "dng")
              .filename()
              .u8string() == u8"Fotó_Ünï-日本-pano_2.dng");
}

TEST_CASE("Non-ASCII stems compare case-insensitively", "[tools][place]") {
    test::TempDir dir;
    touch(dir.file(utf8(u8"FOTÓ-PANO.TIF")));
    touch(dir.file("result.tif"));
    const fs::path placed =
        placeResult(dir.file("result.tif"), dir.path(), utf8(u8"fotó"), "-pano", "dng");
    CHECK(placed.filename().u8string() == u8"fotó-pano_2.dng");
}
