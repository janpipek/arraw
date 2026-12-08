#include "MaskEditing.h"
#include "SpotEditing.h"
#include "SpotRemoval.h"
#include "support/LensTables.h"
#include "support/SpotStates.h"

#include <CropGeometry.h>
#include <DevelopState.h>
#include <DevelopedFrame.h>
#include <EditSession.h>
#include <LensCorrection.h>
#include <Photo.h>
#include <SpotEdits.h>
#include <Spots.h>

#include <QPointF>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <limits>
#include <memory>
#include <random>
#include <vector>

using namespace arraw;
using namespace arraw::app;
using namespace arraw::test;
using Catch::Approx;

/// The geometry of editing spots: display, placement, drags, resizes and hits (ADR 058, section
/// 7).

namespace {

constexpr QSizeF widgetSize{800.0, 600.0};
constexpr SourceShape landscape{{3000, 2000}, ImageOrientation::Normal};

MaskViewMapping mappingFor(SourceShape source, const GeometrySettings& geometry, double zoom = 0.0,
                           QPointF centre = {0.5, 0.5}, double ratio = 1.0,
                           std::shared_ptr<const LensCorrection> lens = nullptr) {
    DevelopedFrameMap map(source, geometry);
    const QSizeF frame(map.width(), map.height());
    const QSizeF view(widgetSize.width() * ratio, widgetSize.height() * ratio);
    const double actual = zoom > 0.0 ? zoom : ViewTransform::fitZoom(frame, view);
    return MaskViewMapping(std::move(map), ViewTransform(frame, view, actual, centre), ratio,
                           std::move(lens));
}

GeometrySettings flippedAndTurned() {
    GeometrySettings geometry;
    geometry.rotation = QuarterTurn::Clockwise90;
    geometry.flipHorizontal = true;
    geometry.straighten = 7.5;
    return geometry;
}

GeometrySettings turned() {
    GeometrySettings geometry;
    geometry.rotation = QuarterTurn::Clockwise90;
    return geometry;
}

GeometrySettings flipped() {
    GeometrySettings geometry;
    geometry.flipHorizontal = true;
    return geometry;
}

GeometrySettings croppedTo(UprightCropRect rectangle) {
    GeometrySettings geometry;
    geometry.crop.rectangle = rectangle;
    return geometry;
}

std::vector<GeometrySettings> geometries() {
    return {GeometrySettings{}, turned(), flipped(), flippedAndTurned(),
            croppedTo({0.30, 0.20, 0.70, 0.80})};
}

std::shared_ptr<const LensCorrection> barrel() {
    return std::make_shared<const LensCorrection>(barrelCorrection(-0.10F, 1.5));
}

QPointF widgetAt(const MaskViewMapping& mapping, double u, double v) {
    return mapping.widgetFrom({u, v});
}

double distance(QPointF a, QPointF b) {
    return std::hypot(a.x() - b.x(), a.y() - b.y());
}

/// @brief Tells how far a spot's source disc sticks out of the corrected frame, in long-edge units.
double sourceOvershoot(const Spot& spot, const MaskViewMapping& mapping) {
    const LongEdgePoint at = mapping.frame().longEdgeFrom(mapping.correctedFromSensor(spot.source));
    const LongEdgePoint extent = mapping.frame().longEdgeFrom(CorrectedPosition{1.0, 1.0});
    const double r = spot.radius;
    double worst = 0.0;
    for (const auto& [value, limit] : {std::pair{at.x, extent.x}, std::pair{at.y, extent.y}}) {
        const double room = limit < 2.0 * r ? limit / 2.0 : r;
        worst = std::max({worst, room - value, value - (limit - room)});
    }
    return worst;
}

Photo testPhoto() {
    return {"photo.dng", ImageMetadata{ImageSize{32, 24}, workingEncoding}};
}

/// @brief Places a spot at a corrected position, in a mapping.
Spot placedAt(const MaskViewMapping& mapping, double u, double v, SpotStyle style = {}) {
    const auto spot = placedSpot(widgetAt(mapping, u, v), mapping, style);
    REQUIRE(spot.has_value());
    return *spot;
}

DevelopState stateOf(Spot spot) {
    return withSpotAdded(DevelopState{}, spot);
}

} // namespace

TEST_CASE("A spot is shown where the render puts it", "[app][spot-editing]") {
    const auto lens = barrel();
    for (const GeometrySettings& geometry : geometries()) {
        for (const bool withLens : {false, true}) {
            const MaskViewMapping mapping =
                mappingFor(landscape, geometry, 0.0, {0.5, 0.5}, 1.0, withLens ? lens : nullptr);
            DevelopState state = withSpotAdded(
                DevelopState{}, Spot{.destination = {0.92F, 0.1F}, .source = {0.8F, 0.1F}});
            const Spot& spot = state.spots[0];
            const CorrectedPosition destination = mapping.correctedFromSensor(spot.destination);
            const CorrectedPosition source = mapping.correctedFromSensor(spot.source);
            if (!withLens) {
                CHECK(destination == CorrectedPosition{spot.destination.u, spot.destination.v});
                CHECK(source == CorrectedPosition{spot.source.u, spot.source.v});
                continue;
            }
            const SpotsPlan plan = spotsPlanFor(state, *lens);
            REQUIRE(plan.spots.size() == 1);
            CHECK(destination.u == Approx(plan.spots[0].destination.u).margin(1e-6));
            CHECK(destination.v == Approx(plan.spots[0].destination.v).margin(1e-6));
            CHECK(source.u == Approx(plan.spots[0].source.u).margin(1e-6));
            CHECK(source.v == Approx(plan.spots[0].source.v).margin(1e-6));
            CHECK(std::abs(destination.u - spot.destination.u) > 0.001);
        }
    }
}

TEST_CASE("Sensor and corrected positions round-trip through the display", "[app][spot-editing]") {
    const auto lens = barrel();
    for (const GeometrySettings& geometry : geometries()) {
        for (const bool withLens : {false, true}) {
            for (const double zoom : {0.0, 2.0}) {
                for (const double ratio : {1.0, 2.0}) {
                    const MaskViewMapping mapping = mappingFor(
                        landscape, geometry, zoom, {0.5, 0.5}, ratio, withLens ? lens : nullptr);
                    for (const CorrectedPosition c :
                         {CorrectedPosition{0.3, 0.4}, {0.9, 0.15}, {0.05, 0.95}}) {
                        const CorrectedPosition back =
                            mapping.correctedFromSensor(mapping.sensorFrom(c));
                        CHECK(std::abs(back.u - c.u) * 3000.0 < 1e-3);
                        CHECK(std::abs(back.v - c.v) * 2000.0 < 1e-3);
                        CHECK(distance(mapping.widgetFrom(back), mapping.widgetFrom(c)) < 0.01);
                    }
                }
            }
        }
    }
}

TEST_CASE("The marks of a spot follow the mapping", "[app][spot-editing]") {
    const MaskViewMapping fit = mappingFor(landscape, {}, 1.0);
    const MaskViewMapping zoomed = mappingFor(landscape, {}, 2.0);
    const Spot spot{.id = SpotId{1},
                    .destination = {0.45F, 0.5F},
                    .source = {0.55F, 0.5F},
                    .radius = 0.03F,
                    .feather = 0.25F};
    const SpotMarks marks = spotMarks(spot, fit);
    CHECK(distance(marks.destination, fit.widgetFrom(fit.correctedFromSensor(spot.destination))) <
          1e-9);
    CHECK(distance(marks.source, fit.widgetFrom(fit.correctedFromSensor(spot.source))) < 1e-9);
    CHECK(marks.radius == Approx(0.03 * fit.scale()));
    CHECK(marks.inner == Approx(marks.radius * 0.75));
    const SpotMarks bigger = spotMarks(spot, zoomed);
    CHECK(bigger.radius == Approx(2.0 * marks.radius));
    CHECK(bigger.inner == Approx(2.0 * marks.inner));
}

TEST_CASE("A spot is placed at the sensor point under the pointer, lens on",
          "[app][spot-editing]") {
    const MaskViewMapping mapping = mappingFor(landscape, {}, 0.0, {0.5, 0.5}, 1.0, barrel());
    const QPointF press = widgetAt(mapping, 0.92, 0.1);
    const auto spot = placedSpot(press, mapping, {});
    REQUIRE(spot.has_value());
    CHECK(spot->destination == mapping.sensorFrom(mapping.correctedFrom(press)));
    CHECK(distance(spotMarks(*spot, mapping).destination, press) < 0.01);
}

TEST_CASE("The automatic source goes to the right on screen", "[app][spot-editing]") {
    const auto lens = barrel();
    for (const GeometrySettings& geometry : geometries()) {
        for (const bool withLens : {false, true}) {
            CAPTURE(withLens);
            const MaskViewMapping mapping =
                mappingFor(landscape, geometry, 0.0, {0.5, 0.5}, 1.0, withLens ? lens : nullptr);
            const Spot spot = placedAt(mapping, 0.5, 0.5);
            const SpotMarks marks = spotMarks(spot, mapping);
            const double tolerance = withLens ? 0.05 : 1e-3;
            CHECK(std::abs(marks.source.y() - marks.destination.y()) < tolerance);
            CHECK(marks.source.x() - marks.destination.x() ==
                  Approx(0.10 * mapping.scale()).margin(tolerance));
            CHECK(sourceOvershoot(spot, mapping) < 1e-5);
        }
    }
    const MaskViewMapping mirrored = mappingFor(landscape, flipped());
    const Spot spot = placedAt(mirrored, 0.5, 0.5);
    CHECK(spot.source.u < spot.destination.u);
    const MaskViewMapping turnedView = mappingFor(landscape, turned());
    const Spot spun = placedAt(turnedView, 0.5, 0.5);
    CHECK(spun.source.u == Approx(spun.destination.u).margin(1e-5));
    CHECK(spun.source.v != Approx(spun.destination.v).margin(1e-3));
}

TEST_CASE("The automatic source falls back when the right is no good", "[app][spot-editing]") {
    SECTION("beside the right edge it goes left") {
        const MaskViewMapping mapping = mappingFor(landscape, {});
        const Spot spot = placedAt(mapping, 0.95, 0.5);
        CHECK(spot.source.u == Approx(0.85).margin(1e-5));
        CHECK(sourceOvershoot(spot, mapping) < 1e-5);
    }
    SECTION("inside a crop it prefers a place in the crop") {
        const MaskViewMapping mapping = mappingFor(landscape, croppedTo({0.30, 0.20, 0.70, 0.80}));
        const Spot spot = placedAt(mapping, 0.65, 0.5);
        CHECK(spot.source.u == Approx(0.55).margin(1e-5));
    }
    SECTION("a narrow crop goes below, or above near the bottom") {
        const MaskViewMapping mapping = mappingFor(landscape, croppedTo({0.45, 0.10, 0.55, 0.90}));
        const Spot below = placedAt(mapping, 0.5, 0.5);
        CHECK(below.source.u == Approx(below.destination.u).margin(1e-5));
        CHECK(below.source.v > below.destination.v);
        const Spot above = placedAt(mapping, 0.5, 0.85);
        CHECK(above.source.v < above.destination.v);
        CHECK(above.source.u == Approx(above.destination.u).margin(1e-5));
    }
    SECTION("with no place in the crop it takes one in the frame") {
        const MaskViewMapping mapping = mappingFor(landscape, croppedTo({0.90, 0.45, 1.00, 0.55}));
        const Spot spot = placedAt(mapping, 0.95, 0.5);
        CHECK(spot.source.u == Approx(0.85).margin(1e-5));
        CHECK(sourceOvershoot(spot, mapping) < 1e-5);
    }
}

TEST_CASE("A large spot keeps its source clear of itself", "[app][spot-editing]") {
    const MaskViewMapping mapping = mappingFor(landscape, {});
    const Spot spot = placedAt(mapping, 0.5, 0.5, SpotStyle{.radius = 0.08F});
    const SpotMarks marks = spotMarks(spot, mapping);
    CHECK(marks.source.x() - marks.destination.x() == Approx(0.2 * mapping.scale()).margin(1e-3));
}

TEST_CASE("A click beside the picture places nothing", "[app][spot-editing]") {
    const MaskViewMapping mapping = mappingFor(landscape, {}, 0.1);
    CHECK_FALSE(placedSpot({2.0, 2.0}, mapping, {}).has_value());
    CHECK(placedSpot(widgetAt(mapping, 0.5, 0.5), mapping, {}).has_value());
}

TEST_CASE("Dragging the destination leaves the source alone", "[app][spot-editing]") {
    const auto lens = barrel();
    for (const GeometrySettings& geometry : geometries()) {
        for (const bool withLens : {false, true}) {
            const MaskViewMapping mapping =
                mappingFor(landscape, geometry, 0.0, {0.5, 0.5}, 1.0, withLens ? lens : nullptr);
            const Spot spot = placedAt(mapping, 0.5, 0.5);
            const SpotMarks before = spotMarks(spot, mapping);
            const QPointF press = before.destination;
            const QPointF pointer = press + QPointF{12.0, 7.0};
            const Spot moved = draggedSpot(spot, SpotHandle::Destination, press, pointer, mapping);
            CHECK(moved.source == spot.source);
            CHECK(moved.radius == spot.radius);
            const QPointF after = spotMarks(moved, mapping).destination;
            CHECK(distance(after, before.destination + QPointF{12.0, 7.0}) <
                  (withLens ? 0.05 : 1e-3));

            const Spot far = draggedSpot(spot, SpotHandle::Destination, press,
                                         press + QPointF{9000.0, -9000.0}, mapping);
            const CorrectedPosition corrected = mapping.correctedFromSensor(far.destination);
            CHECK(corrected.u >= -1e-6);
            CHECK(corrected.u <= 1.0 + 1e-6);
            CHECK(corrected.v >= -1e-6);
            CHECK(corrected.v <= 1.0 + 1e-6);
            const bool onEdge = std::abs(corrected.u) < 1e-4 ||
                                std::abs(corrected.u - 1.0) < 1e-4 ||
                                std::abs(corrected.v) < 1e-4 || std::abs(corrected.v - 1.0) < 1e-4;
            CHECK(onEdge);
        }
    }
    const MaskViewMapping plain = mappingFor(landscape, {});
    const Spot spot = placedAt(plain, 0.5, 0.5);
    const QPointF press = spotMarks(spot, plain).destination;
    const Spot far =
        draggedSpot(spot, SpotHandle::Destination, press, press + QPointF{9000.0, 0.0}, plain);
    CHECK(far.destination.u == Approx(1.0F));
}

TEST_CASE("Dragging the source leaves the destination alone", "[app][spot-editing]") {
    const auto lens = barrel();
    for (const GeometrySettings& geometry : geometries()) {
        for (const bool withLens : {false, true}) {
            const MaskViewMapping mapping =
                mappingFor(landscape, geometry, 0.0, {0.5, 0.5}, 1.0, withLens ? lens : nullptr);
            const Spot spot = placedAt(mapping, 0.5, 0.5);
            const SpotMarks before = spotMarks(spot, mapping);
            const QPointF press = before.source;
            const QPointF pointer = press + QPointF{-9.0, 5.0};
            const Spot moved = draggedSpot(spot, SpotHandle::Source, press, pointer, mapping);
            CHECK(moved.destination == spot.destination);
            CHECK(distance(spotMarks(moved, mapping).source, before.source + QPointF{-9.0, 5.0}) <
                  (withLens ? 0.05 : 1e-3));
        }
    }
    const MaskViewMapping plain = mappingFor(landscape, {});
    const Spot spot = placedAt(plain, 0.5, 0.5);
    const QPointF press = spotMarks(spot, plain).source;
    const Spot far =
        draggedSpot(spot, SpotHandle::Source, press, press + QPointF{9000.0, 0.0}, plain);
    CHECK(far.source.u == Approx(1.0F - spot.radius));
    CHECK(sourceOvershoot(far, plain) < 1e-5);

    const MaskViewMapping cropped = mappingFor(landscape, croppedTo({0.30, 0.20, 0.70, 0.80}));
    const Spot inCrop = placedAt(cropped, 0.5, 0.5);
    const QPointF from = spotMarks(inCrop, cropped).source;
    const Spot out =
        draggedSpot(inCrop, SpotHandle::Source, from, from + QPointF{9000.0, 0.0}, cropped);
    CHECK(out.source.u == Approx(1.0F - inCrop.radius));
}

TEST_CASE("Dragging the body moves both ends by one delta", "[app][spot-editing]") {
    const MaskViewMapping mapping = mappingFor(landscape, {});
    const Spot spot = placedAt(mapping, 0.5, 0.5);
    const SpotMarks before = spotMarks(spot, mapping);
    const QPointF press = before.destination + QPointF{12.0, 0.0};

    SECTION("both ends move the same") {
        const Spot moved =
            draggedSpot(spot, SpotHandle::Body, press, press + QPointF{-30.0, 20.0}, mapping);
        const SpotMarks after = spotMarks(moved, mapping);
        CHECK(distance(after.destination, before.destination + QPointF{-30.0, 20.0}) < 1e-3);
        CHECK(distance(after.source, before.source + QPointF{-30.0, 20.0}) < 1e-3);
        const QPointF offsetBefore = before.source - before.destination;
        const QPointF offsetAfter = after.source - after.destination;
        CHECK(distance(offsetBefore, offsetAfter) < 1e-3);
    }
    SECTION("an edge stops one axis and the other keeps sliding") {
        const Spot moved =
            draggedSpot(spot, SpotHandle::Body, press, press + QPointF{9000.0, 40.0}, mapping);
        const SpotMarks after = spotMarks(moved, mapping);
        CHECK(moved.source.u == Approx(1.0F - spot.radius));
        CHECK(after.destination.y() == Approx(before.destination.y() + 40.0).margin(1e-3));
        CHECK(distance(after.source - after.destination, before.source - before.destination) <
              1e-3);
    }
}

TEST_CASE("An end outside its range never jumps", "[app][spot-editing]") {
    const MaskViewMapping mapping = mappingFor(landscape, {});
    const Spot spot{.id = SpotId{1},
                    .destination = {0.9F, 0.5F},
                    .source = {0.999F, 0.5F},
                    .radius = 0.02F,
                    .feather = 0.5F};
    const QPointF press = spotMarks(spot, mapping).destination + QPointF{12.0, 0.0};

    const Spot outward =
        draggedSpot(spot, SpotHandle::Body, press, press + QPointF{5.0, 0.0}, mapping);
    CHECK(outward == spot);

    const Spot inward =
        draggedSpot(spot, SpotHandle::Body, press, press - QPointF{1.0, 0.0}, mapping);
    const double step = 1.0 / mapping.scale();
    CHECK(inward.source.u == Approx(0.999 - step).margin(1e-5));
    CHECK(inward.destination.u == Approx(0.9 - step).margin(1e-5));

    const QPointF dot = spotMarks(spot, mapping).source;
    const Spot alone = draggedSpot(spot, SpotHandle::Source, dot, dot + QPointF{5.0, 0.0}, mapping);
    CHECK(alone.source.u == spot.source.u);
}

TEST_CASE("No drag, no change", "[app][spot-editing]") {
    const MaskViewMapping mapping =
        mappingFor(landscape, flippedAndTurned(), 0.0, {0.5, 0.5}, 1.0, barrel());
    const Spot spot = placedAt(mapping, 0.5, 0.5);
    const QPointF at{300.0, 200.0};
    for (const SpotHandle handle :
         {SpotHandle::Destination, SpotHandle::Source, SpotHandle::Body}) {
        CHECK(draggedSpot(spot, handle, at, at, mapping) == spot);
    }
    CHECK(draggedSpot(spot, SpotHandle::None, at, at + QPointF{40.0, 3.0}, mapping) == spot);
}

TEST_CASE("Spots are hit by their dots, discs and order", "[app][spot-editing]") {
    const MaskViewMapping mapping = mappingFor(landscape, {});
    const Spot spot{.id = SpotId{1},
                    .destination = {0.3F, 0.5F},
                    .source = {0.6F, 0.5F},
                    .radius = 0.02F,
                    .feather = 0.5F};
    const DevelopState state = stateOf(spot);
    const SpotMarks marks = spotMarks(state.spots[0], mapping);
    const SpotId id = state.spots[0].id;
    REQUIRE(marks.radius == Approx(16.0).margin(0.5));

    CHECK(spotAt(state, mapping, marks.destination + QPointF{3.0, 0.0}, std::nullopt) ==
          SpotHit{id, SpotHandle::Destination});
    CHECK(spotAt(state, mapping, marks.source + QPointF{0.0, 3.0}, std::nullopt) ==
          SpotHit{id, SpotHandle::Source});
    CHECK(spotAt(state, mapping, marks.destination + QPointF{12.0, 0.0}, std::nullopt) ==
          SpotHit{id, SpotHandle::Body});
    CHECK(spotAt(state, mapping, marks.source + QPointF{12.0, 0.0}, std::nullopt) ==
          SpotHit{id, SpotHandle::Source});
    CHECK_FALSE(
        spotAt(state, mapping, marks.source + QPointF{60.0, 0.0}, std::nullopt).has_value());

    SECTION("the reach of a dot follows the radius") {
        CHECK(spotAt(state, mapping, marks.destination + QPointF{9.0, 0.0}, std::nullopt) ==
              SpotHit{id, SpotHandle::Body});
        CHECK(spotAt(state, mapping, marks.destination + QPointF{7.0, 0.0}, std::nullopt) ==
              SpotHit{id, SpotHandle::Destination});
    }
    SECTION("at a high zoom and ratio") {
        const MaskViewMapping big = mappingFor(landscape, {}, 4.0, {0.3, 0.5}, 2.0);
        const SpotMarks bigMarks = spotMarks(state.spots[0], big);
        CHECK(spotAt(state, big, bigMarks.destination + QPointF{9.0, 0.0}, std::nullopt) ==
              SpotHit{id, SpotHandle::Destination});
        CHECK(spotAt(state, big, bigMarks.destination + QPointF{11.0, 0.0}, std::nullopt) ==
              SpotHit{id, SpotHandle::Body});
    }
}

TEST_CASE("Overlapping spots are hit by selection, then by order", "[app][spot-editing]") {
    const MaskViewMapping mapping = mappingFor(landscape, {});
    DevelopState state =
        withSpotAdded(DevelopState{}, Spot{.destination = {0.5F, 0.5F}, .source = {0.7F, 0.5F}});
    state = withSpotAdded(state, Spot{.destination = {0.5F, 0.5F}, .source = {0.3F, 0.5F}});
    const SpotId first = state.spots[0].id;
    const SpotId second = state.spots[1].id;
    const QPointF press = spotMarks(state.spots[0], mapping).destination + QPointF{12.0, 0.0};

    CHECK(spotAt(state, mapping, press, std::nullopt) == SpotHit{second, SpotHandle::Body});
    CHECK(spotAt(state, mapping, press, first) == SpotHit{first, SpotHandle::Body});
    CHECK(spotAt(state, mapping, press, SpotId{77}) == SpotHit{second, SpotHandle::Body});
}

TEST_CASE("Resizing a spot keeps its source in the frame", "[app][spot-editing]") {
    const MaskViewMapping mapping = mappingFor(landscape, {});
    Spot spot{.id = SpotId{1},
              .destination = {0.5F, 0.5F},
              .source = {0.97F, 0.5F},
              .radius = 0.02F,
              .feather = 0.5F};

    CHECK(resizedSpot(spot, 0.5F, mapping).radius == 0.10F);
    CHECK(resizedSpot(spot, 0.0F, mapping).radius == minimumSpotRadius);
    CHECK(resizedSpot(spot, std::numeric_limits<float>::quiet_NaN(), mapping) == spot);

    const Spot grown = resizedSpot(spot, 0.10F, mapping);
    CHECK(grown.source.u == Approx(0.9F));
    CHECK(grown.destination == spot.destination);
    CHECK(sourceOvershoot(grown, mapping) < 1e-5);

    spot.source = {0.6F, 0.5F};
    const Spot roomy = resizedSpot(spot, 0.05F, mapping);
    CHECK(roomy.source == spot.source);
    CHECK(roomy.destination == spot.destination);
    CHECK(roomy.radius == 0.05F);
}

TEST_CASE("A radius steps by a quarter", "[app][spot-editing]") {
    CHECK(steppedSpotRadius(0.02F, 1) == Approx(0.025F));
    CHECK(steppedSpotRadius(0.02F, -1) == Approx(0.016F));
    CHECK(steppedSpotRadius(0.09F, 3) == 0.10F);
    CHECK(steppedSpotRadius(0.0015F, -3) == minimumSpotRadius);
    CHECK(steppedSpotRadius(std::numeric_limits<float>::quiet_NaN(), 1) == defaultSpotRadius);
}

TEST_CASE("Random gestures leave valid spots", "[app][spot-editing]") {
    std::mt19937 random(20261202);
    const std::vector<GeometrySettings> geometryList = geometries();
    const auto lens = barrel();
    const auto uniform = [&](double low, double high) {
        return std::uniform_real_distribution<double>(low, high)(random);
    };
    const auto pick = [&](std::size_t count) {
        return std::uniform_int_distribution<std::size_t>(0, count - 1)(random);
    };
    for (int round = 0; round < 2000; ++round) {
        const double zoom = std::array{0.0, 1.0, 2.0}[pick(3)];
        const double ratio = std::array{1.0, 2.0}[pick(2)];
        const MaskViewMapping mapping =
            mappingFor(landscape, geometryList[pick(geometryList.size())], zoom, {0.5, 0.5}, ratio,
                       pick(2) == 0 ? nullptr : lens);
        const QPointF press{uniform(0.0, widgetSize.width()), uniform(0.0, widgetSize.height())};
        const SpotStyle style{.radius = static_cast<float>(uniform(0.001, 0.1)),
                              .feather = static_cast<float>(uniform(0.0, 1.0)),
                              .mode = pick(2) == 0 ? SpotMode::Heal : SpotMode::Clone};
        const auto placed = placedSpot(press, mapping, style);
        if (!placed) {
            continue;
        }
        const DevelopState state = withSpotAdded(DevelopState{}, *placed);
        const Spot& atPress = state.spots.back();
        CHECK(sourceOvershoot(atPress, mapping) < 1e-5);

        const QPointF pointer{uniform(-2.0 * widgetSize.width(), 3.0 * widgetSize.width()),
                              uniform(-2.0 * widgetSize.height(), 3.0 * widgetSize.height())};
        const int kind = static_cast<int>(pick(4));
        Spot result = atPress;
        if (kind == 3) {
            result = resizedSpot(atPress, static_cast<float>(uniform(0.0, 0.2)), mapping);
        } else {
            const SpotHandle handle =
                std::array{SpotHandle::Destination, SpotHandle::Source, SpotHandle::Body}[kind];
            const SpotMarks marks = spotMarks(atPress, mapping);
            const QPointF from = handle == SpotHandle::Source ? marks.source : marks.destination;
            result = draggedSpot(atPress, handle, from, pointer, mapping);
        }
        CHECK_NOTHROW(validate(result));
        CHECK_NOTHROW(validate(withSpotReplaced(state, result)));
        if (kind != 0) {
            CHECK(sourceOvershoot(result, mapping) < 1e-5);
        }
    }
}

TEST_CASE("A drag is one history step, whose change names what moved", "[app][spot-editing]") {
    const MaskViewMapping mapping = mappingFor(landscape, {});
    EditSession session(testPhoto());
    session.setState(stateWithSpots());
    REQUIRE(session.history().size() == 2);

    const DevelopState baseline = session.photo().state();
    const Spot atPress = baseline.spots[0];
    const QPointF press = spotMarks(atPress, mapping).destination + QPointF{12.0, 0.0};

    session.begin();
    for (const double step : {5.0, 12.0, -8.0, 20.0, 30.0}) {
        session.update(
            withSpotReplaced(baseline, draggedSpot(atPress, SpotHandle::Body, press,
                                                   press + QPointF{step, step / 2.0}, mapping)));
    }
    session.commit();
    REQUIRE(session.history().size() == 3);
    const ChangeDescription change = describeChange(session.history()[1], session.history()[2]);
    REQUIRE(change.spots.changed.size() == 1);
    CHECK(change.spots.changed[0].id == atPress.id);
    CHECK(change.spots.changed[0].destination);
    CHECK(change.spots.changed[0].source);
    CHECK_FALSE(change.spots.changed[0].radius);
    CHECK_FALSE(change.spots.changed[0].feather);
    CHECK_FALSE(change.spots.changed[0].mode);

    const DevelopState committed = session.photo().state();
    session.begin();
    session.update(
        withSpotReplaced(committed, draggedSpot(committed.spots[0], SpotHandle::Body, press,
                                                press + QPointF{40.0, 0.0}, mapping)));
    session.cancel();
    CHECK(session.photo().state() == committed);
    CHECK(session.history().size() == 3);

    session.begin();
    session.update(withSpotRemoved(committed, atPress.id));
    session.commit();
    REQUIRE(session.history().size() == 4);
    CHECK(describeChange(session.history()[2], session.history()[3]).spots.removed ==
          std::vector<SpotId>{atPress.id});
}

TEST_CASE("A selection lives as long as its spot", "[app][spot-editing]") {
    const DevelopState state = stateWithSpots();
    CHECK(reconciledSpotSelection(state, SpotId{3}) == SpotId{3});
    CHECK(reconciledSpotSelection(withSpotRemoved(state, SpotId{3}), SpotId{3}) == std::nullopt);
    CHECK(reconciledSpotSelection(state, std::nullopt) == std::nullopt);
}
