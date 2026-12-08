#include "SpotPresentation.h"

#include <SpotEdits.h>

#include <QCoreApplication>

#include <cmath>
#include <stdexcept>

namespace arraw::app {

namespace {

QString tr(const char* text) {
    return QCoreApplication::translate("arraw::app::SpotPresentation", text);
}

} // namespace

QString spotDisplayName(const DevelopState& state, SpotId id) {
    for (std::size_t index = 0; index < state.spots.size(); ++index) {
        if (state.spots[index].id == id) {
            return tr("Spot %1").arg(static_cast<int>(index) + 1);
        }
    }
    throw std::invalid_argument("No spot with that id");
}

QString spotModeDisplayName(SpotMode mode) {
    return mode == SpotMode::Clone ? tr("Clone") : tr("Heal");
}

SettingRange spotRadiusRange() noexcept {
    // Rounded to the row's hundredths, as the brush's size is.
    const auto percent = [](float radius) {
        return std::round(static_cast<double>(radius) * 10000.0) / 100.0;
    };
    return {percent(minimumSpotRadius), percent(maximumSpotRadius)};
}

SettingRange spotFeatherRange() noexcept {
    return {0.0, 100.0};
}

const SettingPresentation& spotRadiusPresentation() {
    static const SettingPresentation presentation{
        tr("Radius"),
        tr(" %"),
        2,
        0.01,
        tr("Radius of the spot, as a share of the photograph's long edge ([ and ])."),
        SliderScale::Logarithmic};
    return presentation;
}

const SettingPresentation& spotFeatherPresentation() {
    static const SettingPresentation presentation{
        tr("Feather"), tr(" %"), 0, 1.0,
        tr("Share of the radius that fades into the surroundings.")};
    return presentation;
}

} // namespace arraw::app
