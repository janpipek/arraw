// The spots in the state JSON document (ADR 058, section 8).

#include "support/SpotStates.h"

#include <DevelopState.h>
#include <Diagnostics.h>
#include <SettingsJson.h>
#include <Spots.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>

using namespace arraw;
using Catch::Matchers::ContainsSubstring;

namespace {

constexpr std::string_view spotOne =
    R"({"id": 1, "mode": "heal", "destination": [0.25, 0.5], "source": [0.375, 0.5], )"
    R"("radius": 0.02, "feather": 0.5})";

std::size_t count(const CollectedDiagnostics& log, Notice notice) {
    std::size_t total = 0;
    for (const Diagnostic& entry : log.entries()) {
        total += entry.notice == notice ? 1 : 0;
    }
    return total;
}

/// A state document holding only the spots object as given.
std::string documentWith(const std::string& spots) {
    return R"({"arraw": 1, "settings": {}, "spots": )" + spots + "}";
}

/// One spot the way the document spells it, with a field replaced or added.
std::string spotJson(int id, const std::string& replaced = "") {
    std::string text = R"({"id": )" + std::to_string(id) +
                       R"(, "mode": "heal", "destination": [0.25, 0.5], )"
                       R"("source": [0.375, 0.5], "radius": 0.02, "feather": 0.5)";
    return text + replaced + "}";
}

std::string listWith(const std::string& entries, const std::string& next = "50") {
    return R"({"nextId": )" + next + R"(, "spots": [)" + entries + "]}";
}

DevelopState applied(const std::string& json, CollectedDiagnostics& log,
                     const DevelopState& base = {}) {
    return applyStateJson(json, base, log);
}

} // namespace

TEST_CASE("The state document always carries the spots, one a line", "[spots][json]") {
    CHECK_THAT(stateToJson(DevelopState{}),
               ContainsSubstring("\"spots\": {\"nextId\": 1, \"spots\": []}"));
    const std::string text = stateToJson(test::stateWithSpots());
    CHECK_THAT(text, ContainsSubstring("\"spots\": {\"nextId\": 4, \"spots\": [\n    " +
                                       std::string(spotOne) + ",\n    "));
    CHECK_THAT(text, ContainsSubstring("\n  ]}\n}\n"));
}

TEST_CASE("The spots object is written on one line for keys", "[spots][json]") {
    const std::string line = spotsToJson(test::stateWithSpots());
    CHECK(line == R"({"nextId": 4, "spots": [)" + std::string(spotOne) +
                      R"(, {"id": 3, "mode": "clone", "destination": [0.75, 0.25], )"
                      R"("source": [0.625, 0.25], "radius": 0.0625, "feather": 0}]})");
    CHECK(spotsToJson(DevelopState{}) == R"({"nextId": 1, "spots": []})");

    DevelopState bad = test::stateWithSpots();
    bad.spots[0].radius = 1.0F;
    CHECK_THROWS_AS(spotsToJson(bad), std::invalid_argument);
    CHECK_THROWS_AS(stateToJson(bad), std::invalid_argument);
}

TEST_CASE("Spots round trip, replace the base's list whole, and stay when absent",
          "[spots][json]") {
    const DevelopState state = test::stateWithSpots();
    SECTION("a written state reads back equal") {
        CollectedDiagnostics log;
        CHECK(applied(stateToJson(state), log) == state);
        CHECK(log.entries().empty());
    }
    SECTION("the list replaces another list") {
        CollectedDiagnostics log;
        DevelopState base;
        base.spots = {Spot{.id = SpotId{7}}};
        base.nextSpotId = SpotId{8};
        const DevelopState read = applied(stateToJson(state), log, base);
        CHECK(read.spots == state.spots);
        CHECK(read.nextSpotId == state.nextSpotId);
    }
    SECTION("a document without spots keeps the base's") {
        CollectedDiagnostics log;
        const DevelopState read = applied(R"({"arraw": 1, "settings": {}})", log, state);
        CHECK(read == state);
        CHECK(log.entries().empty());
    }
}

TEST_CASE("Reading spots drops, ignores and clamps by the rules", "[spots][json]") {
    CollectedDiagnostics log;
    SECTION("an unknown field is ignored and the spot kept") {
        const auto read = applied(documentWith(listWith(spotJson(1, R"(, "blur": 3)"))), log);
        CHECK(read.spots.size() == 1);
        CHECK(count(log, Notice::SpotFieldIgnored) == 1);
    }
    SECTION("a spot that cannot be read is dropped") {
        const std::string entries =
            R"({"id": 1, "mode": "paint", "destination": [0, 0], "source": [0, 0], )"
            R"("radius": 0.02, "feather": 0.5},)"
            R"({"mode": "heal", "destination": [0, 0], "source": [0, 0], )"
            R"("radius": 0.02, "feather": 0.5},)"
            R"({"id": 0, "mode": "heal", "destination": [0, 0], "source": [0, 0], )"
            R"("radius": 0.02, "feather": 0.5},)"
            R"({"id": 4, "mode": 5, "destination": [0, 0], "source": [0, 0], )"
            R"("radius": 0.02, "feather": 0.5},)"
            R"({"id": 5, "mode": "heal", "destination": [0], "source": [0, 0], )"
            R"("radius": 0.02, "feather": 0.5},)"
            R"(17)";
        const auto read = applied(documentWith(listWith(entries)), log);
        CHECK(read.spots.empty());
        CHECK(count(log, Notice::SpotDropped) == 6);
    }
    SECTION("the later of two spots with one id is dropped") {
        const auto read = applied(documentWith(listWith(spotJson(2) + "," + spotJson(2))), log);
        CHECK(read.spots.size() == 1);
        CHECK(count(log, Notice::SpotDropped) == 1);
    }
    SECTION("the sixty-fifth is dropped") {
        std::string entries;
        for (int i = 1; i <= 65; ++i) {
            entries += (i > 1 ? "," : "") + spotJson(i);
        }
        const auto read = applied(documentWith(listWith(entries, "100")), log);
        CHECK(read.spots.size() == 64);
        CHECK(count(log, Notice::SpotDropped) == 1);
    }
    SECTION("a position, radius or feather out of range is clamped") {
        const std::string entry =
            R"({"id": 1, "mode": "clone", "destination": [-1, 2], "source": [0.5, 0.5], )"
            R"("radius": 7, "feather": -1})";
        const auto read = applied(documentWith(listWith(entry)), log);
        REQUIRE(read.spots.size() == 1);
        CHECK(read.spots[0].destination == SensorPoint{0.0F, 1.0F});
        CHECK(read.spots[0].radius == maximumSpotRadius);
        CHECK(read.spots[0].feather == 0.0F);
        CHECK(count(log, Notice::SettingClamped) == 4);
        bool radius = false;
        for (const Diagnostic& entry : log.entries()) {
            radius = radius || (entry.notice == Notice::SettingClamped &&
                                std::get<std::string>(entry.values.at(0)) == "spots[1].radius");
        }
        CHECK(radius);
    }
    SECTION("the limits themselves read with no notice") {
        for (const char* radius : {"0.001", "0.1"}) {
            const std::string entry = std::string(R"({"id": 1, "mode": "heal", )") +
                                      R"("destination": [0, 1], "source": [1, 0], "radius": )" +
                                      radius + R"(, "feather": 1})";
            const auto read = applied(documentWith(listWith(entry)), log);
            CHECK(read.spots.size() == 1);
        }
        CHECK(log.entries().empty());
    }
    SECTION("the counter is repaired above the ids") {
        const auto read = applied(documentWith(listWith(spotJson(5), "2")), log);
        CHECK(read.nextSpotId == SpotId{6});
    }
    SECTION("a malformed counter is reported") {
        const auto read = applied(documentWith(listWith(spotJson(5), "\"many\"")), log);
        CHECK(read.nextSpotId == SpotId{6});
        CHECK(count(log, Notice::SettingMalformed) == 1);
    }
    SECTION("spots that are not an object, or a list that is not a list, keep the base") {
        const DevelopState base = test::stateWithSpots();
        CHECK(applied(documentWith("[]"), log, base) == base);
        CHECK(applied(documentWith(R"({"nextId": 3, "spots": {}})"), log, base) == base);
        CHECK(count(log, Notice::SettingMalformed) == 2);
    }
}

TEST_CASE("A malformed list of masks does not hide the spots", "[spots][json]") {
    CollectedDiagnostics log;
    const std::string document = R"({"arraw": 1, "settings": {}, "localAdjustments": 5, )"
                                 R"("spots": )" +
                                 listWith(spotJson(1), "2") + "}";
    const auto read = applied(document, log);
    CHECK(read.spots.size() == 1);
    CHECK(count(log, Notice::SettingMalformed) == 1);
}
