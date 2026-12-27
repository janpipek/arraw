// The spots of a state (ADR 058): the model, its validation, and the promise that copied settings
// never carries them.

#include "support/SpotStates.h"

#include <DevelopState.h>
#include <EditSession.h>
#include <Edits.h>
#include <Photo.h>
#include <SettingsJson.h>
#include <Spots.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

using namespace arraw;
using Catch::Matchers::ContainsSubstring;

namespace {

constexpr float notANumber = std::numeric_limits<float>::quiet_NaN();
constexpr float unbounded = std::numeric_limits<float>::infinity();

const ImageMetadata photo{ImageSize{32, 24}, workingEncoding};

/// A state with the given number of valid spots.
DevelopState withSpotCount(std::size_t count) {
    DevelopState state;
    for (std::size_t i = 0; i < count; ++i) {
        state.spots.push_back(Spot{.id = SpotId{static_cast<std::uint32_t>(i + 1)}});
    }
    state.nextSpotId = SpotId{static_cast<std::uint32_t>(count + 1)};
    return state;
}

} // namespace

TEST_CASE("A default spot is valid, and a default state has none", "[spots]") {
    const Spot spot;
    CHECK_NOTHROW(validate(spot));
    CHECK(spot.mode == SpotMode::Heal);
    CHECK(spot.radius == 0.02F);
    CHECK(spot.feather == 0.5F);
    const DevelopState state;
    CHECK(state.spots.empty());
    CHECK(state.nextSpotId == SpotId{1});
}

TEST_CASE("A spot is valid from its bounds inward, and not a hair outside them", "[spots]") {
    Spot spot;
    SECTION("the bounds are allowed") {
        for (const float edge : {0.0F, 1.0F}) {
            spot.destination = {edge, edge};
            spot.source = {edge, edge};
            CHECK_NOTHROW(validate(spot));
        }
        for (const float radius : {minimumSpotRadius, maximumSpotRadius}) {
            spot.radius = radius;
            CHECK_NOTHROW(validate(spot));
        }
        for (const float feather : {0.0F, 1.0F}) {
            spot.feather = feather;
            CHECK_NOTHROW(validate(spot));
        }
    }
    SECTION("just outside is refused") {
        const float below = std::nextafter(0.0F, -1.0F);
        const float above = std::nextafter(1.0F, 2.0F);
        for (const float value : {below, above}) {
            Spot bad = spot;
            bad.destination.u = value;
            CHECK_THROWS_AS(validate(bad), std::invalid_argument);
            bad = spot;
            bad.destination.v = value;
            CHECK_THROWS_AS(validate(bad), std::invalid_argument);
            bad = spot;
            bad.source.u = value;
            CHECK_THROWS_AS(validate(bad), std::invalid_argument);
            bad = spot;
            bad.source.v = value;
            CHECK_THROWS_AS(validate(bad), std::invalid_argument);
            bad = spot;
            bad.feather = value;
            CHECK_THROWS_AS(validate(bad), std::invalid_argument);
        }
        spot.radius = std::nextafter(minimumSpotRadius, 0.0F);
        CHECK_THROWS_AS(validate(spot), std::invalid_argument);
        spot.radius = std::nextafter(maximumSpotRadius, 1.0F);
        CHECK_THROWS_AS(validate(spot), std::invalid_argument);
    }
    SECTION("a number that is not finite is refused, field by field") {
        for (const float value : {notANumber, unbounded, -unbounded}) {
            Spot bad = spot;
            bad.destination.u = value;
            CHECK_THROWS_WITH(validate(bad), ContainsSubstring("destination.u"));
            bad = spot;
            bad.destination.v = value;
            CHECK_THROWS_WITH(validate(bad), ContainsSubstring("destination.v"));
            bad = spot;
            bad.source.u = value;
            CHECK_THROWS_WITH(validate(bad), ContainsSubstring("source.u"));
            bad = spot;
            bad.source.v = value;
            CHECK_THROWS_WITH(validate(bad), ContainsSubstring("source.v"));
            bad = spot;
            bad.radius = value;
            CHECK_THROWS_WITH(validate(bad), ContainsSubstring("radius"));
            bad = spot;
            bad.feather = value;
            CHECK_THROWS_WITH(validate(bad), ContainsSubstring("feather"));
        }
    }
    SECTION("an unknown mode is refused") {
        spot.mode = static_cast<SpotMode>(7);
        CHECK_THROWS_WITH(validate(spot), ContainsSubstring("mode"));
    }
    SECTION("the message names the field and the range") {
        spot.radius = 0.5F;
        CHECK_THROWS_WITH(validate(spot), "the spot's radius 0.5 is outside 0.001 to 0.1");
    }
}

TEST_CASE("A state holds at most 64 spots with sound ids", "[spots]") {
    SECTION("64 pass and 65 are refused") {
        CHECK_NOTHROW(validate(withSpotCount(maximumSpots)));
        CHECK_THROWS_WITH(validate(withSpotCount(maximumSpots + 1)),
                          ContainsSubstring("at most 64 spots, not 65"));
    }
    SECTION("ids are not zero, not repeated and below the counter") {
        DevelopState state = test::stateWithSpots();
        state.spots[0].id = SpotId{0};
        CHECK_THROWS_AS(validate(state), std::invalid_argument);

        state = test::stateWithSpots();
        state.nextSpotId = SpotId{3};
        CHECK_THROWS_AS(validate(state), std::invalid_argument);
        state.nextSpotId = SpotId{2};
        CHECK_THROWS_AS(validate(state), std::invalid_argument);

        state = test::stateWithSpots();
        state.spots[1].id = SpotId{1};
        CHECK_THROWS_WITH(validate(state), ContainsSubstring("used twice"));

        state = test::stateWithSpots();
        state.nextSpotId = SpotId{0};
        CHECK_THROWS_AS(validate(state), std::invalid_argument);
    }
    SECTION("a bad spot is named by position and id") {
        DevelopState state = test::stateWithSpots();
        state.spots[1].radius = 5.0F;
        CHECK_THROWS_WITH(validate(state), ContainsSubstring("spot 2 (id 3)"));
    }
}

TEST_CASE("Normalising a spot brings it into range", "[spots]") {
    SECTION("each field is clamped, the id and the mode are kept") {
        const Spot wild{.id = SpotId{9},
                        .destination = {-0.5F, 1.5F},
                        .source = {2.0F, -1.0F},
                        .radius = 5.0F,
                        .feather = -3.0F,
                        .mode = SpotMode::Clone};
        const Spot tidy = normalised(wild);
        CHECK(tidy.id == SpotId{9});
        CHECK(tidy.mode == SpotMode::Clone);
        CHECK(tidy.destination == SensorPoint{0.0F, 1.0F});
        CHECK(tidy.source == SensorPoint{1.0F, 0.0F});
        CHECK(tidy.radius == maximumSpotRadius);
        CHECK(tidy.feather == 0.0F);
        CHECK_NOTHROW(validate(tidy));
        Spot small = wild;
        small.radius = 0.0F;
        CHECK(normalised(small).radius == minimumSpotRadius);
    }
    SECTION("a number that is not finite, or a mode that is unknown, throws") {
        Spot bad;
        bad.radius = notANumber;
        CHECK_THROWS_AS(normalised(bad), std::invalid_argument);
        bad = Spot{};
        bad.source.u = unbounded;
        CHECK_THROWS_AS(normalised(bad), std::invalid_argument);
        bad = Spot{};
        bad.mode = static_cast<SpotMode>(7);
        CHECK_THROWS_AS(normalised(bad), std::invalid_argument);
    }
}

TEST_CASE("A mode is spelled and read back", "[spots]") {
    for (const SpotMode mode : {SpotMode::Clone, SpotMode::Heal}) {
        CHECK(spotModeNamed(spotModeName(mode)) == mode);
    }
    CHECK(spotModeName(SpotMode::Clone) == "clone");
    CHECK(spotModeName(SpotMode::Heal) == "heal");
    CHECK_FALSE(spotModeNamed("Heal"));
    CHECK_FALSE(spotModeNamed("patch"));
    CHECK_FALSE(spotModeNamed(""));
}

TEST_CASE("Resetting clears the spots and keeps both counters", "[spots]") {
    DevelopState state = test::stateWithSpots();
    state.nextLocalAdjustmentId = LocalAdjustmentId{5};
    state.settings.tone.exposure = 1.0F;
    const DevelopState reset = resetState(state, workingEncoding);
    CHECK(reset.spots.empty());
    CHECK(reset.nextSpotId == SpotId{4});
    CHECK(reset.nextLocalAdjustmentId == LocalAdjustmentId{5});
    CHECK(reset.settings == defaultStateFor(workingEncoding).settings);
}

TEST_CASE("Copied settings leave the target's spots and counter alone", "[spots][copied]") {
    std::vector<CopySection> sections(copyableSections.begin(), copyableSections.end());
    const DevelopState target = test::stateWithSpots();
    DevelopSettings source;
    source.tone.exposure = 1.5F;
    const CopiedSettings copiedSettings = copiedSettingsOf(photo, source);

    const Photo spotted = Photo("p.dng", photo).with(target);
    const AppliedCopiedSettings applied = withCopiedSettings(spotted, copiedSettings, sections);
    CHECK(applied.state.settings.tone.exposure == 1.5F);
    CHECK(applied.state.spots == target.spots);
    CHECK(applied.state.nextSpotId == target.nextSpotId);

    // Copied settings taken from a photograph that has spots carry none of them.
    DevelopState sourceState = test::stateWithSpots();
    sourceState.settings = source;
    const CopiedSettings fromSpotted = copiedSettingsOf(Photo("p.dng", photo).with(sourceState));
    const AppliedCopiedSettings onPlain =
        withCopiedSettings(Photo("p.dng", photo), fromSpotted, sections);
    CHECK(onPlain.state.spots.empty());
    CHECK(onPlain.state.nextSpotId == SpotId{1});

    CHECK_THAT(settingsToJson(sourceState.settings), !ContainsSubstring("\"spots\""));
}

TEST_CASE("A history session undoes and redoes spots", "[spots][session]") {
    EditSession session(Photo("p.dng", photo));
    const DevelopState original = session.photo().state();
    session.setState(test::stateWithSpots());
    CHECK(session.photo().state() == test::stateWithSpots());
    session.undo();
    CHECK(session.photo().state() == original);
    session.redo();
    CHECK(session.photo().state() == test::stateWithSpots());
}
