// The spots in an XMP sidecar (ADR 058, section 8).

#include "support/Fixtures.h"
#include "support/LocalAdjustmentStates.h"
#include "support/SpotStates.h"
#include "support/TempDir.h"

#include <DevelopState.h>
#include <Diagnostics.h>
#include <Photo.h>
#include <Sidecar.h>
#include <Spots.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>

using namespace arraw;
using Catch::Matchers::ContainsSubstring;

namespace {

namespace fs = std::filesystem;

constexpr std::string_view rawFixture = "linear-32x24-neutral.dng";
constexpr std::string_view arrawNamespace = "http://ns.arraw.org/develop/";

std::string slurp(const fs::path& path) {
    std::ifstream stream(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(stream), {}};
}

void spit(const fs::path& path, const std::string& text) {
    std::ofstream(path, std::ios::binary) << text;
}

/// A raw fixture copied into a directory, so that a sidecar can sit beside it.
struct Workbench {
    test::TempDir directory;
    fs::path photo = directory.file("IMG_1.dng");
    fs::path sidecar = directory.file("IMG_1.xmp");

    Workbench() {
        fs::copy_file(test::fixture(rawFixture), photo);
    }

    void write(const DevelopState& state) const {
        writeSidecar(openPhoto(photo).with(state));
    }

    DevelopState read(CollectedDiagnostics& log) const {
        const auto contents = readSidecar(photo, log);
        REQUIRE(contents);
        REQUIRE(contents->state);
        return *contents->state;
    }

    DevelopState read() const {
        CollectedDiagnostics log;
        return read(log);
    }
};

std::size_t count(const CollectedDiagnostics& log, Notice notice) {
    std::size_t total = 0;
    for (const Diagnostic& entry : log.entries()) {
        total += entry.notice == notice ? 1 : 0;
    }
    return total;
}

/// One `arraw:` property element.
std::string field(std::string_view key, std::string_view value) {
    return "<arraw:" + std::string(key) + ">" + std::string(value) + "</arraw:" + std::string(key) +
           ">";
}

/// The fields of a spot, as child elements, with the radius and the mode to choose.
std::string spotFields(int id, std::string_view radius = "0.02", std::string_view mode = "heal",
                       const std::string& extra = "") {
    return field("id", std::to_string(id)) + field("mode", mode) + field("destinationX", "0.25") +
           field("destinationY", "0.5") + field("sourceX", "0.375") + field("sourceY", "0.5") +
           field("radius", radius) + field("feather", "0.5") + extra;
}

std::string item(const std::string& fields) {
    return R"(<rdf:li rdf:parseType="Resource">)" + fields + "</rdf:li>";
}

/// A sidecar with the arraw attributes given and the spots property as given.
std::string sidecarWith(const std::string& attributes, const std::string& spots) {
    return std::string(R"(<?xpacket begin="" id="W5M0MpCehiHzreSzNTczkc9d"?>
<x:xmpmeta xmlns:x="adobe:ns:meta/">
 <rdf:RDF xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#">
  <rdf:Description rdf:about="" xmlns:arraw=")") +
           std::string(arrawNamespace) + R"(" xmlns:xmp="http://ns.adobe.com/xap/1.0/" )" +
           attributes + ">" + spots +
           "</rdf:Description></rdf:RDF></x:xmpmeta><?xpacket end=\"w\"?>\n";
}

std::string seq(const std::string& items) {
    return "<arraw:spots><rdf:Seq>" + items + "</rdf:Seq></arraw:spots>";
}

/// Reads a hand-made sidecar.
struct Hand {
    Workbench bench;
    CollectedDiagnostics log;
    DevelopState state;

    explicit Hand(const std::string& xmp) {
        spit(bench.sidecar, xmp);
        state = bench.read(log);
    }
};

} // namespace

TEST_CASE("Spots survive a write and a read", "[spots][sidecar]") {
    const Workbench bench;
    bench.write(test::stateWithSpots());
    const std::string text = slurp(bench.sidecar);
    CHECK_THAT(text, ContainsSubstring("arraw:nextSpotId=\"4\""));
    CHECK_THAT(text, ContainsSubstring("<arraw:spots>"));
    CHECK_THAT(text, ContainsSubstring("<arraw:mode>heal</arraw:mode>"));

    CollectedDiagnostics log;
    CHECK(bench.read(log) == test::stateWithSpots());
    CHECK(log.entries().empty());
}

TEST_CASE("A state with no spots and a fresh counter leaves no trace", "[spots][sidecar]") {
    const Workbench bench;
    bench.write(DevelopState{});
    const std::string text = slurp(bench.sidecar);
    CHECK_THAT(text, !ContainsSubstring("spots"));
    CHECK_THAT(text, !ContainsSubstring("nextSpotId"));

    DevelopState emptied;
    emptied.nextSpotId = SpotId{4};
    bench.write(test::stateWithSpots());
    bench.write(emptied);
    const std::string kept = slurp(bench.sidecar);
    CHECK_THAT(kept, ContainsSubstring("arraw:nextSpotId=\"4\""));
    CHECK_THAT(kept, !ContainsSubstring("<arraw:mode>"));
    CHECK(bench.read() == emptied);
}

TEST_CASE("Rewriting the same photograph keeps the document byte for byte", "[spots][sidecar]") {
    DevelopState both = test::stateWithMasks();
    both.spots = test::stateWithSpots().spots;
    both.nextSpotId = SpotId{4};
    DevelopState masks = test::stateWithMasks();
    DevelopState spots = test::stateWithSpots();
    for (const DevelopState& state : {masks, spots, both}) {
        const Workbench bench;
        bench.write(state);
        const std::string first = slurp(bench.sidecar);
        for (int again = 0; again < 4; ++again) {
            bench.write(state);
            CHECK(slurp(bench.sidecar) == first);
        }
        CHECK(bench.read() == state);
    }
}

TEST_CASE("The other spellings of RDF read the same spots", "[spots][sidecar]") {
    const DevelopState expected = [] {
        DevelopState state;
        state.spots = {Spot{.id = SpotId{1},
                            .destination = {0.25F, 0.5F},
                            .source = {0.375F, 0.5F},
                            .radius = 0.02F,
                            .feather = 0.5F,
                            .mode = SpotMode::Heal}};
        state.nextSpotId = SpotId{2};
        return state;
    }();
    SECTION("child elements") {
        const Hand hand(sidecarWith("", seq(item(spotFields(1)))));
        CHECK(hand.state == expected);
        CHECK(hand.log.entries().empty());
    }
    SECTION("attributes of the item") {
        const Hand hand(sidecarWith(
            "", seq(R"(<rdf:li arraw:id="1" arraw:mode="heal" arraw:destinationX="0.25")"
                    R"( arraw:destinationY="0.5" arraw:sourceX="0.375" arraw:sourceY="0.5")"
                    R"( arraw:radius="0.02" arraw:feather="0.5"/>)")));
        CHECK(hand.state == expected);
        CHECK(hand.log.entries().empty());
    }
    SECTION("a nested description") {
        const Hand hand(sidecarWith(
            "", seq("<rdf:li><rdf:Description>" + spotFields(1) + "</rdf:Description></rdf:li>")));
        CHECK(hand.state == expected);
        CHECK(hand.log.entries().empty());
    }
}

TEST_CASE("Damage in a sidecar's spots is repaired and reported", "[spots][sidecar]") {
    SECTION("a radius out of range is clamped") {
        const Hand hand(sidecarWith("", seq(item(spotFields(1, "0.5")))));
        REQUIRE(hand.state.spots.size() == 1);
        CHECK(hand.state.spots[0].radius == maximumSpotRadius);
        REQUIRE(count(hand.log, Notice::SettingClamped) == 1);
        CHECK(std::get<std::string>(hand.log.entries().front().values.at(0)) == "spots[1].radius");
    }
    SECTION("an unknown field is ignored") {
        const Hand hand(
            sidecarWith("", seq(item(spotFields(1, "0.02", "heal", field("blur", "3"))))));
        CHECK(hand.state.spots.size() == 1);
        CHECK(count(hand.log, Notice::SpotFieldIgnored) == 1);
    }
    SECTION("an unknown mode drops the spot") {
        const Hand hand(sidecarWith("", seq(item(spotFields(1, "0.02", "paint")))));
        CHECK(hand.state.spots.empty());
        CHECK(count(hand.log, Notice::SpotDropped) == 1);
    }
    SECTION("spots without a sequence are malformed, and the counter is still read") {
        const Hand hand(sidecarWith(R"(arraw:nextSpotId="6")", "<arraw:spots/>"));
        CHECK(hand.state.spots.empty());
        CHECK(hand.state.nextSpotId == SpotId{6});
        CHECK(count(hand.log, Notice::SettingMalformed) == 1);
    }
}

TEST_CASE("A sidecar holding only spots records a state", "[spots][sidecar]") {
    const Workbench bench;
    spit(bench.sidecar, sidecarWith("", seq(item(spotFields(1)))));
    const auto contents = readSidecar(bench.photo);
    REQUIRE(contents);
    CHECK(contents->state);
}

TEST_CASE("The fields of a spot are not global settings", "[spots][sidecar]") {
    const Hand hand(sidecarWith("", seq(item(spotFields(1)))));
    CHECK(count(hand.log, Notice::SettingUnknown) == 0);
    CHECK(hand.state.settings == DevelopSettings{});
}

TEST_CASE("A newer sidecar's spots are read, and then the sidecar is not written back",
          "[spots][sidecar]") {
    const Workbench bench;
    const std::string newer = sidecarWith(
        "arraw:version=\"" + std::to_string(sidecarVersion + 1) + "\"", seq(item(spotFields(1))));
    spit(bench.sidecar, newer);
    CollectedDiagnostics log;
    const DevelopState state = bench.read(log);
    CHECK(state.spots.size() == 1);
    CHECK(count(log, Notice::NewerSettingsVersion) == 1);

    CHECK_THROWS_AS(bench.write(state), std::runtime_error);
    CHECK_THROWS_AS(writeSidecarMarks(bench.photo, {.rating = 4}), std::runtime_error);
    CHECK(slurp(bench.sidecar) == newer);
}
