#include "support/SpotStates.h"

#include <DevelopState.h>
#include <EditSession.h>
#include <SpotEdits.h>
#include <Spots.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <vector>

using namespace arraw;
using namespace arraw::test;
using Catch::Approx;

/// The edit rules of the spots: list operations and the description of a change (ADR 058,
/// section 7).

namespace {

Spot someSpot() {
    return Spot{.id = SpotId{99},
                .destination = {0.4F, 0.5F},
                .source = {0.6F, 0.5F},
                .radius = 0.03F,
                .feather = 0.25F,
                .mode = SpotMode::Clone};
}

} // namespace

TEST_CASE("Adding a spot takes the counter's id and ignores the incoming one", "[spots][edit]") {
    const DevelopState before = stateWithSpots();
    const DevelopState after = withSpotAdded(before, someSpot());

    REQUIRE(after.spots.size() == 3);
    CHECK(after.spots.back().id == SpotId{4});
    CHECK(after.nextSpotId == SpotId{5});
    CHECK(after.spots.back().destination == someSpot().destination);
    CHECK(after.spots[0] == before.spots[0]);
    CHECK(after.spots[1] == before.spots[1]);
    CHECK_NOTHROW(validate(after));
}

TEST_CASE("Adding a spot normalises it and refuses what cannot be", "[spots][edit]") {
    Spot wild = someSpot();
    wild.radius = 0.5F;
    wild.destination = {1.2F, 0.5F};
    wild.feather = -1.0F;
    const DevelopState state = withSpotAdded(DevelopState{}, wild);
    const Spot& spot = state.spots.front();
    CHECK(spot.radius == Approx(0.10F));
    CHECK(spot.destination.u == 1.0F);
    CHECK(spot.feather == 0.0F);

    Spot bad = someSpot();
    bad.source.v = std::numeric_limits<float>::quiet_NaN();
    const DevelopState input = stateWithSpots();
    CHECK_THROWS_AS(withSpotAdded(input, bad), std::invalid_argument);
    CHECK(input == stateWithSpots());
}

TEST_CASE("A full list or a spent counter takes no more", "[spots][edit]") {
    DevelopState full;
    for (std::size_t i = 0; i < maximumSpots; ++i) {
        full = withSpotAdded(full, someSpot());
    }
    CHECK_FALSE(canAddSpot(full));
    CHECK_THROWS_AS(withSpotAdded(full, someSpot()), std::invalid_argument);
    CHECK(canAddSpot(withSpotRemoved(full, full.spots.front().id)));

    DevelopState zero;
    zero.nextSpotId = SpotId{0};
    CHECK_FALSE(canAddSpot(zero));
    CHECK_THROWS_AS(withSpotAdded(zero, someSpot()), std::invalid_argument);
    DevelopState spent;
    spent.nextSpotId = SpotId{std::numeric_limits<std::uint32_t>::max()};
    CHECK_FALSE(canAddSpot(spent));
    CHECK_THROWS_AS(withSpotAdded(spent, someSpot()), std::invalid_argument);
    CHECK(canAddSpot(DevelopState{}));
}

TEST_CASE("Removing a spot keeps the order and the counter", "[spots][edit]") {
    DevelopState state = withSpotAdded(stateWithSpots(), someSpot());
    const DevelopState removed = withSpotRemoved(state, SpotId{3});

    REQUIRE(removed.spots.size() == 2);
    CHECK(removed.spots[0].id == SpotId{1});
    CHECK(removed.spots[1].id == SpotId{4});
    CHECK(removed.nextSpotId == state.nextSpotId);
    CHECK_THROWS_AS(withSpotRemoved(state, SpotId{77}), std::invalid_argument);
}

TEST_CASE("Replacing a spot keeps its place and normalises it", "[spots][edit]") {
    const DevelopState state = stateWithSpots();
    Spot spot = state.spots[0];
    spot.radius = 0.0F;
    spot.destination = {-0.5F, 0.3F};
    const DevelopState after = withSpotReplaced(state, spot);

    REQUIRE(after.spots.size() == 2);
    CHECK(after.spots[0].id == SpotId{1});
    CHECK(after.spots[0].radius == Approx(minimumSpotRadius));
    CHECK(after.spots[0].destination.u == 0.0F);
    CHECK(after.spots[1] == state.spots[1]);
    CHECK(after.nextSpotId == state.nextSpotId);

    spot.id = SpotId{42};
    CHECK_THROWS_AS(withSpotReplaced(state, spot), std::invalid_argument);
}

TEST_CASE("A spot is found by its id", "[spots][edit]") {
    const DevelopState state = stateWithSpots();
    const Spot* found = findSpot(state, SpotId{3});
    REQUIRE(found != nullptr);
    CHECK(*found == state.spots[1]);
    CHECK(findSpot(state, SpotId{2}) == nullptr);
}

TEST_CASE("A change description covers spots", "[spots][edit]") {
    const DevelopState base = stateWithSpots();

    SECTION("nothing changed") {
        CHECK(describeChange(base, base).spots.empty());
    }
    SECTION("added") {
        const DevelopState after = withSpotAdded(base, someSpot());
        const ChangeDescription change = describeChange(base, after);
        CHECK(change.spots.added == std::vector<SpotId>{SpotId{4}});
        CHECK(change.spots.removed.empty());
        CHECK(change.spots.changed.empty());
        CHECK_FALSE(change.spots.reordered);
        CHECK(change.keys.empty());
        CHECK(describeChange(after, base).spots.removed == std::vector<SpotId>{SpotId{4}});
    }
    SECTION("reordered") {
        DevelopState after = base;
        std::swap(after.spots[0], after.spots[1]);
        const ChangeDescription change = describeChange(base, after);
        CHECK(change.spots.reordered);
        CHECK(change.spots.added.empty());
        CHECK(change.spots.changed.empty());
        CHECK(change.keys.empty());
    }
    SECTION("each field alone") {
        const auto changeOf = [&](auto edit) {
            Spot spot = base.spots[0];
            edit(spot);
            const ChangeDescription change = describeChange(base, withSpotReplaced(base, spot));
            REQUIRE(change.spots.changed.size() == 1);
            CHECK(change.keys.empty());
            return change.spots.changed[0];
        };
        CHECK(changeOf([](Spot& s) { s.destination.u = 0.3F; }) ==
              SpotChange{.id = SpotId{1}, .destination = true});
        CHECK(changeOf([](Spot& s) { s.source.v = 0.3F; }) ==
              SpotChange{.id = SpotId{1}, .source = true});
        CHECK(changeOf([](Spot& s) { s.radius = 0.04F; }) ==
              SpotChange{.id = SpotId{1}, .radius = true});
        CHECK(changeOf([](Spot& s) { s.feather = 0.9F; }) ==
              SpotChange{.id = SpotId{1}, .feather = true});
        CHECK(changeOf([](Spot& s) { s.mode = SpotMode::Clone; }) ==
              SpotChange{.id = SpotId{1}, .mode = true});
    }
    SECTION("the counter alone") {
        DevelopState after = base;
        after.nextSpotId = SpotId{10};
        CHECK(describeChange(base, after).spots.empty());
    }
}
