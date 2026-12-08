#include "SpotEditing.h"

#include <SpotEdits.h>

#include <QByteArray>
#include <QString>

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
#include <utility>
#include <vector>

namespace arraw::app {

namespace {

/// Slack of comparisons against frame bounds.
constexpr double slack = 1e-9;

/// @brief Reads a float of the store, clamped, or the fallback when it is missing or not a number.
float storedFloat(QSettings& store, const QString& key, float fallback, float low, float high) {
    bool ok = false;
    const double value = store.value(key).toDouble(&ok);
    if (!ok || !std::isfinite(value)) {
        return fallback;
    }
    return static_cast<float>(
        std::clamp(value, static_cast<double>(low), static_cast<double>(high)));
}

/// @brief Converts a sensor point to long-edge units.
QPointF longEdgeOfSensor(const MaskViewMapping& m, SensorPoint p) {
    const LongEdgePoint at = m.frame().longEdgeFrom(m.correctedFromSensor(p));
    return {at.x, at.y};
}

/// @brief Converts a point in long-edge units to a sensor point.
SensorPoint sensorOfLongEdge(const MaskViewMapping& m, QPointF q) {
    return m.sensorFrom(m.frame().correctedFromLongEdge({q.x(), q.y()}));
}

/// @brief Gives the corrected frame's width and height in long-edge units.
QPointF extentOf(const MaskViewMapping& m) {
    const LongEdgePoint at = m.frame().longEdgeFrom(CorrectedPosition{1.0, 1.0});
    return {at.x, at.y};
}

/// @brief Gives the range a disc's centre may take along an axis of the given extent.
std::pair<double, double> discRange(double extent, double r) {
    if (extent < 2.0 * r) {
        return {extent / 2.0, extent / 2.0};
    }
    return {r, extent - r};
}

/// @brief Clamps a target into a range, except that an end already outside may stay or move inward.
double kept(double target, double at, double lo, double hi) {
    return std::clamp(target, std::min(lo, at), std::max(hi, at));
}

/// @brief Clamps a disc's centre so the disc lies inside the frame.
QPointF clampedDisc(QPointF c, double r, QPointF extent) {
    const auto [loX, hiX] = discRange(extent.x(), r);
    const auto [loY, hiY] = discRange(extent.y(), r);
    return {std::clamp(c.x(), loX, hiX), std::clamp(c.y(), loY, hiY)};
}

/// @brief Gives one widget pixel along a screen axis in normalised long-edge units.
QPointF screenUnit(const MaskViewMapping& m, QPointF at, bool horizontal) {
    const QPointF step = horizontal ? QPointF{1.0, 0.0} : QPointF{0.0, 1.0};
    const QPointF d = m.longEdgeFromWidget(at + step) - m.longEdgeFromWidget(at);
    const double length = std::hypot(d.x(), d.y());
    return length > 0.0 ? d / length : QPointF{horizontal ? 1.0 : 0.0, horizontal ? 0.0 : 1.0};
}

/// @brief Gives a spot if it is valid, else the fallback.
Spot checkedSpot(const Spot& s, const Spot& fallback) {
    try {
        return normalised(s);
    } catch (const std::invalid_argument&) {
        return fallback;
    }
}

/// @brief Gives how far from a spot's dot a press still hits it, in long-edge units.
double dotReach(const Spot& s, const MaskViewMapping& m, double reach) {
    return std::min(reach, std::max(spotHandleFloor, 0.5 * s.radius * m.scale()));
}

/// @brief Gives the distance between two points.
double distanceOf(QPointF a, QPointF b) {
    return std::hypot(a.x() - b.x(), a.y() - b.y());
}

/// @brief Gives the interval of deltas an end may move by along an axis, from its position and
/// range.
std::pair<double, double> deltaRange(double p, double lo, double hi) {
    return {std::min(lo - p, 0.0), std::max(hi - p, 0.0)};
}

} // namespace

/// @brief Gives the marks of a spot in widget coordinates.
SpotMarks spotMarks(const Spot& spot, const MaskViewMapping& mapping) {
    SpotMarks marks;
    marks.destination = mapping.widgetFrom(mapping.correctedFromSensor(spot.destination));
    marks.source = mapping.widgetFrom(mapping.correctedFromSensor(spot.source));
    marks.radius = spot.radius * mapping.scale();
    marks.inner = marks.radius * (1.0 - spot.feather);
    return marks;
}

std::optional<SpotHit> spotAt(const DevelopState& state, const MaskViewMapping& mapping,
                              QPointF position, std::optional<SpotId> selected, double reach) {
    std::vector<const Spot*> order;
    const Spot* first = selected ? findSpot(state, *selected) : nullptr;
    if (first != nullptr) {
        order.push_back(first);
    }
    for (auto it = state.spots.rbegin(); it != state.spots.rend(); ++it) {
        if (&*it != first) {
            order.push_back(&*it);
        }
    }
    std::vector<SpotMarks> marks;
    marks.reserve(order.size());
    for (const Spot* spot : order) {
        marks.push_back(spotMarks(*spot, mapping));
    }

    std::optional<SpotHit> best;
    double bestDistance = 0.0;
    const auto consider = [&](const Spot& spot, SpotHandle handle, QPointF dot) {
        const double distance = distanceOf(position, dot);
        if (distance > dotReach(spot, mapping, reach)) {
            return;
        }
        if (!best || distance < bestDistance - 1e-9) {
            best = SpotHit{spot.id, handle};
            bestDistance = distance;
        }
    };
    for (std::size_t i = 0; i < order.size(); ++i) {
        consider(*order[i], SpotHandle::Destination, marks[i].destination);
        consider(*order[i], SpotHandle::Source, marks[i].source);
    }
    if (best) {
        return best;
    }
    for (std::size_t i = 0; i < order.size(); ++i) {
        if (distanceOf(position, marks[i].destination) <= marks[i].radius) {
            return SpotHit{order[i]->id, SpotHandle::Body};
        }
        if (distanceOf(position, marks[i].source) <= marks[i].radius) {
            return SpotHit{order[i]->id, SpotHandle::Source};
        }
    }
    return std::nullopt;
}

std::optional<Spot> placedSpot(QPointF press, const MaskViewMapping& mapping,
                               const SpotStyle& style) {
    const CorrectedPosition c = mapping.correctedFrom(press);
    const DevelopedFrameMap& frame = mapping.frame();
    const DevelopedPoint d = frame.developedFrom(c);
    if (!(d.x >= -slack && d.x <= 1.0 + slack && d.y >= -slack && d.y <= 1.0 + slack)) {
        return std::nullopt;
    }

    const double r = std::isfinite(style.radius)
                         ? std::clamp(style.radius, minimumSpotRadius, maximumSpotRadius)
                         : defaultSpotRadius;
    const float feather =
        std::isfinite(style.feather) ? std::clamp(style.feather, 0.0F, 1.0F) : defaultSpotFeather;

    const CorrectedPosition dC{std::clamp(c.u, 0.0, 1.0), std::clamp(c.v, 0.0, 1.0)};
    const LongEdgePoint dLong = frame.longEdgeFrom(dC);
    const QPointF dL{dLong.x, dLong.y};
    const QPointF extent = extentOf(mapping);

    const double dist = std::max(spotSourceDistance, spotSourceSeparation * r);
    const QPointF right = screenUnit(mapping, press, true);
    const QPointF down = screenUnit(mapping, press, false);
    const std::array<QPointF, 4> candidates{dL + right * dist, dL - right * dist, dL + down * dist,
                                            dL - down * dist};

    const auto inFrame = [&](QPointF q) {
        return q.x() >= r - slack && q.x() <= extent.x() - r + slack && q.y() >= r - slack &&
               q.y() <= extent.y() - r + slack;
    };
    const double rx = r * frame.longEdge() / frame.width();
    const double ry = r * frame.longEdge() / frame.height();
    const auto inCrop = [&](QPointF q) {
        if (!inFrame(q)) {
            return false;
        }
        const DevelopedPoint p = frame.developedFrom(frame.correctedFromLongEdge({q.x(), q.y()}));
        return p.x >= rx - slack && p.x <= 1.0 - rx + slack && p.y >= ry - slack &&
               p.y <= 1.0 - ry + slack;
    };

    QPointF chosen = candidates[0];
    if (const auto found = std::ranges::find_if(candidates, inCrop); found != candidates.end()) {
        chosen = *found;
    } else if (const auto inside = std::ranges::find_if(candidates, inFrame);
               inside != candidates.end()) {
        chosen = *inside;
    }
    const QPointF s = clampedDisc(chosen, r, extent);

    return checkedSpot(Spot{.id = {},
                            .destination = mapping.sensorFrom(dC),
                            .source = sensorOfLongEdge(mapping, s),
                            .radius = static_cast<float>(r),
                            .feather = feather,
                            .mode = style.mode},
                       Spot{});
}

Spot draggedSpot(const Spot& atPress, SpotHandle handle, QPointF press, QPointF pointer,
                 const MaskViewMapping& mapping) {
    if (handle == SpotHandle::None || pointer == press) {
        return atPress;
    }
    const QPointF delta = mapping.longEdgeFromWidget(pointer) - mapping.longEdgeFromWidget(press);
    const QPointF e = extentOf(mapping);
    const double r = atPress.radius;
    const QPointF dL = longEdgeOfSensor(mapping, atPress.destination);
    const QPointF sL = longEdgeOfSensor(mapping, atPress.source);
    const auto [sLoX, sHiX] = discRange(e.x(), r);
    const auto [sLoY, sHiY] = discRange(e.y(), r);

    Spot result = atPress;
    switch (handle) {
    case SpotHandle::Destination:
        result.destination =
            sensorOfLongEdge(mapping, {kept(dL.x() + delta.x(), dL.x(), 0.0, e.x()),
                                       kept(dL.y() + delta.y(), dL.y(), 0.0, e.y())});
        break;
    case SpotHandle::Source:
        result.source = sensorOfLongEdge(mapping, {kept(sL.x() + delta.x(), sL.x(), sLoX, sHiX),
                                                   kept(sL.y() + delta.y(), sL.y(), sLoY, sHiY)});
        break;
    case SpotHandle::Body: {
        const auto [dxLo1, dxHi1] = deltaRange(dL.x(), 0.0, e.x());
        const auto [dxLo2, dxHi2] = deltaRange(sL.x(), sLoX, sHiX);
        const auto [dyLo1, dyHi1] = deltaRange(dL.y(), 0.0, e.y());
        const auto [dyLo2, dyHi2] = deltaRange(sL.y(), sLoY, sHiY);
        const QPointF moved{std::clamp(delta.x(), std::max(dxLo1, dxLo2), std::min(dxHi1, dxHi2)),
                            std::clamp(delta.y(), std::max(dyLo1, dyLo2), std::min(dyHi1, dyHi2))};
        if (moved.x() == 0.0 && moved.y() == 0.0) {
            return atPress;
        }
        result.destination = sensorOfLongEdge(mapping, dL + moved);
        result.source = sensorOfLongEdge(mapping, sL + moved);
        break;
    }
    case SpotHandle::None:
        break;
    }
    return checkedSpot(result, atPress);
}

Spot resizedSpot(const Spot& spot, float radius, const MaskViewMapping& mapping) {
    if (!std::isfinite(radius)) {
        return spot;
    }
    const float r = std::clamp(radius, minimumSpotRadius, maximumSpotRadius);
    const QPointF sL = longEdgeOfSensor(mapping, spot.source);
    const QPointF s2 = clampedDisc(sL, r, extentOf(mapping));
    Spot result = spot;
    result.radius = r;
    if (s2.x() != sL.x() || s2.y() != sL.y()) {
        result.source = sensorOfLongEdge(mapping, s2);
    }
    return checkedSpot(result, spot);
}

SpotStyle restoreSpotStyle(QSettings& store) {
    const SpotStyle defaults;
    SpotStyle style;
    style.radius = storedFloat(store, QStringLiteral("spots/radius"), defaults.radius,
                               minimumSpotRadius, maximumSpotRadius);
    style.feather =
        storedFloat(store, QStringLiteral("spots/feather"), defaults.feather, 0.0F, 1.0F);
    const QByteArray mode = store.value(QStringLiteral("spots/mode")).toString().toUtf8();
    style.mode = spotModeNamed(mode.toStdString()).value_or(defaults.mode);
    return style;
}

void saveSpotStyle(const SpotStyle& style, QSettings& store) {
    store.setValue(QStringLiteral("spots/radius"), static_cast<double>(style.radius));
    store.setValue(QStringLiteral("spots/feather"), static_cast<double>(style.feather));
    store.setValue(QStringLiteral("spots/mode"),
                   QString::fromUtf8(spotModeName(style.mode).data(),
                                     static_cast<qsizetype>(spotModeName(style.mode).size())));
}

float steppedSpotRadius(float radius, int steps) noexcept {
    if (!std::isfinite(radius)) {
        return defaultSpotRadius;
    }
    return std::clamp(radius * std::pow(spotResizeFactor, static_cast<float>(steps)),
                      minimumSpotRadius, maximumSpotRadius);
}

std::optional<SpotId> reconciledSpotSelection(const DevelopState& state,
                                              std::optional<SpotId> selected) {
    if (selected && findSpot(state, *selected) != nullptr) {
        return selected;
    }
    return std::nullopt;
}

} // namespace arraw::app
