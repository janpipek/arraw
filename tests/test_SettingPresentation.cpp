#include "BrushPainting.h"
#include "CurveEditing.h"
#include "MaskPresentation.h"
#include "SettingPresentation.h"

#include <BrushStrokes.h>
#include <LocalAdjustmentEdits.h>
#include <SettingDescriptors.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <type_traits>
#include <vector>

using namespace arraw;
using namespace arraw::app;
using Catch::Approx;

/// What the develop panel derives from the descriptor table (ADR 008).

namespace {

/// Settings that no panel shows yet; deciding where a new one goes is deliberate.
///
/// The grain model and the luminance noise filter have one value so far: a choice of one is no row.
constexpr std::array<std::string_view, 2> notShownYet{"grainModel", "luminanceNoiseFilter"};

/// Settings the Treatment buttons edit; they have no slider row.
constexpr std::array<std::string_view, 1> shownByTreatment{"convertToGrayscale"};

/// Every key that has a slider row, across all groups of the panel.
std::vector<std::string_view> slidingKeys() {
    std::vector<std::string_view> keys(toneKeys().begin(), toneKeys().end());
    keys.insert(keys.end(), whiteBalanceKeys().begin(), whiteBalanceKeys().end());
    keys.insert(keys.end(), colorKeys().begin(), colorKeys().end());
    keys.insert(keys.end(), presenceKeys().begin(), presenceKeys().end());
    keys.insert(keys.end(), colorGradingKeys().begin(), colorGradingKeys().end());
    keys.insert(keys.end(), noiseReductionKeys().begin(), noiseReductionKeys().end());
    keys.insert(keys.end(), effectsKeys().begin(), effectsKeys().end());
    keys.insert(keys.end(), geometryKeys().begin(), geometryKeys().end());
    for (int page = 0; page < hslPageCount; ++page) {
        keys.insert(keys.end(), hslKeys(page).begin(), hslKeys(page).end());
    }
    keys.insert(keys.end(), blackAndWhiteKeys().begin(), blackAndWhiteKeys().end());
    return keys;
}

/// Settings the combo box of the White Balance group edits; they have no row of their own.
constexpr std::array<std::string_view, 2> shownByCombo{"whiteBalance", "baseLook"};

bool isNumber(const FieldDescriptor& descriptor) {
    return std::visit(
        [](auto accessor) {
            using Field = std::remove_cvref_t<decltype(accessor(std::declval<DevelopSettings&>()))>;
            return std::is_same_v<Field, float> || std::is_same_v<Field, double> ||
                   std::is_same_v<Field, std::optional<float>>;
        },
        descriptor.member);
}

} // namespace

TEST_CASE("Every shown key has a descriptor, a range, a numeric leaf and a presentation",
          "[SettingPresentation]") {
    for (const std::string_view key : slidingKeys()) {
        CAPTURE(key);
        const FieldDescriptor* descriptor = findDescriptor(key);
        REQUIRE(descriptor != nullptr);
        CHECK(descriptor->range.has_value());
        CHECK(isNumber(*descriptor));
        const SettingPresentation& presentation = presentationOf(key);
        CHECK(!presentation.label.isEmpty());
        CHECK(!presentation.toolTip.isEmpty());
        CHECK(presentation.step > 0.0);
        CHECK(presentation.decimals >= 0);
    }
}

TEST_CASE("Every setting is either shown, listed as not shown yet, or the photograph's own",
          "[SettingPresentation]") {
    for (const FieldDescriptor& descriptor : developSettingDescriptors) {
        CAPTURE(descriptor.key);
        // A photograph's own setting, such as its grain seed, is never shown.
        const bool own = descriptor.scope == SettingScope::Photo;
        const std::vector<std::string_view> sliding = slidingKeys();
        const bool shown =
            std::ranges::find(sliding, descriptor.key) != sliding.end() ||
            std::ranges::find(toneCurveKeys(), descriptor.key) != toneCurveKeys().end() ||
            std::ranges::find(shownByCombo, descriptor.key) != shownByCombo.end() ||
            std::ranges::find(geometryButtonKeys(), descriptor.key) != geometryButtonKeys().end() ||
            std::ranges::find(shownByTreatment, descriptor.key) != shownByTreatment.end();
        const bool listed = std::ranges::find(notShownYet, descriptor.key) != notShownYet.end();
        CHECK(int{shown} + int{listed} + int{own} == 1);
    }
    for (const std::string_view key : notShownYet) {
        CAPTURE(key);
        CHECK(findDescriptor(key) != nullptr);
    }
}

TEST_CASE("An unknown key has no presentation", "[SettingPresentation]") {
    CHECK_THROWS_AS(presentationOf("rotation"), std::out_of_range);
}

TEST_CASE("Slider ticks map to values and back", "[SettingPresentation]") {
    const SettingRange range = *findDescriptor("exposure")->range;
    constexpr double step = 0.01;

    CHECK(tickCount(range, step) == 1000);
    CHECK(tickOf(0.0, range, step) == 500);
    for (const double value : {-5.0, -1.25, 0.0, 0.37, 5.0}) {
        CAPTURE(value);
        CHECK(valueOfTick(tickOf(value, range, step), range, step) == Approx(value).margin(1e-9));
    }
    CHECK(tickOf(-9.0, range, step) == 0);
    CHECK(tickOf(9.0, range, step) == 1000);
    CHECK(valueOfTick(-3, range, step) == Approx(-5.0));
    CHECK(valueOfTick(5000, range, step) == Approx(5.0));
}

TEST_CASE("Defaults come from a default-constructed DevelopSettings", "[SettingPresentation]") {
    CHECK(defaultValueOf(*findDescriptor("exposure")) == 0.0);
    CHECK(defaultValueOf(*findDescriptor("filmicHighlights")) == 25.0);
    CHECK_THROWS_AS(defaultValueOf(*findDescriptor("rotation")), std::invalid_argument);
}

TEST_CASE("An optional number counts as a numeric row", "[SettingPresentation]") {
    for (const std::string_view key : whiteBalanceKeys()) {
        CAPTURE(key);
        const FieldDescriptor& descriptor = *findDescriptor(key);
        CHECK(descriptor.range.has_value());
        CHECK(descriptor.applies == Applicability::RawOnly);
    }
}

TEST_CASE("The temperature slider is even in mired", "[SettingPresentation]") {
    const SettingRange range = *findDescriptor("temperature")->range;
    const SettingPresentation& presentation = presentationOf("temperature");
    constexpr SliderScale scale = SliderScale::Reciprocal;
    REQUIRE(presentation.scale == scale);
    const double step = presentation.step;
    const int count = tickCount(range, step, scale);

    SECTION("the ends are the range's ends") {
        CHECK(count == reciprocalTickCount);
        CHECK(tickOf(range.minimum, range, step, scale) == 0);
        CHECK(tickOf(range.maximum, range, step, scale) == count);
        CHECK(valueOfTick(0, range, step, scale) == Approx(2000.0));
        CHECK(valueOfTick(count, range, step, scale) == Approx(12000.0));
        CHECK(tickOf(100.0, range, step, scale) == 0);
        CHECK(tickOf(90000.0, range, step, scale) == count);
        CHECK(valueOfTick(-5, range, step, scale) == Approx(2000.0));
        CHECK(valueOfTick(count + 5, range, step, scale) == Approx(12000.0));
    }
    SECTION("values rise with the tick, in whole steps") {
        double previous = 0.0;
        for (int tick = 0; tick <= count; ++tick) {
            const double value = valueOfTick(tick, range, step, scale);
            CAPTURE(tick, value);
            CHECK(value >= previous);
            CHECK(std::fmod(value, step) == Approx(0.0).margin(1e-9));
            previous = value;
        }
    }
    SECTION("the middle tick is the mired midpoint") {
        // 1e6/2000 = 500 mired, 1e6/12000 = 83.3; the middle is 291.7 mired, 3429 K.
        CHECK(valueOfTick(count / 2, range, step, scale) == Approx(3429.0).margin(step));
        CHECK(tickOf(3429.0, range, step, scale) == Approx(count / 2).margin(2));
    }
    SECTION("a tick maps back to itself or a neighbour of the same tidy value") {
        for (int tick = 0; tick <= count; tick += 7) {
            const double value = valueOfTick(tick, range, step, scale);
            CAPTURE(tick, value);
            // Rounding to the step can fold several warm ticks into one value.
            CHECK(valueOfTick(tickOf(value, range, step, scale), range, step, scale) ==
                  Approx(value).margin(1e-9));
        }
    }
    SECTION("a value maps to a tick near it") {
        for (const double value : {2000.0, 2850.0, 3800.0, 5500.0, 7500.0, 12000.0}) {
            CAPTURE(value);
            const double back = valueOfTick(tickOf(value, range, step, scale), range, step, scale);
            // One tick is 0.42 mired: 1.7 K at 2000 K and 60 K at 12000 K.
            CHECK(back == Approx(value).margin(value * value * 0.5e-6 + step));
        }
    }
}

TEST_CASE("A linear scale given explicitly is the old mapping", "[SettingPresentation]") {
    const SettingRange range = *findDescriptor("exposure")->range;
    for (const double value : {-5.0, -1.25, 0.0, 0.37, 5.0}) {
        CHECK(tickOf(value, range, 0.01, SliderScale::Linear) == tickOf(value, range, 0.01));
    }
    CHECK(tickCount(range, 0.01, SliderScale::Linear) == 1000);
    CHECK(valueOfTick(123, range, 0.01, SliderScale::Linear) == valueOfTick(123, range, 0.01));
}

TEST_CASE("Tint is a plain linear row", "[SettingPresentation]") {
    const SettingPresentation& presentation = presentationOf("tint");
    CHECK(presentation.scale == SliderScale::Linear);
    CHECK(presentation.decimals == 0);
    CHECK(presentation.step == 1.0);
    CHECK(presentation.unit.isEmpty());
    const SettingRange range = *findDescriptor("tint")->range;
    CHECK(tickCount(range, presentation.step) == 300);
    CHECK(tickOf(0.0, range, presentation.step) == 150);
}

TEST_CASE("The band pages list eight distinct keys each", "[SettingPresentation]") {
    std::vector<std::string_view> all;
    for (int page = 0; page < hslPageCount; ++page) {
        CHECK(hslKeys(page).size() == 8);
        all.insert(all.end(), hslKeys(page).begin(), hslKeys(page).end());
    }
    CHECK(blackAndWhiteKeys().size() == 8);
    all.insert(all.end(), blackAndWhiteKeys().begin(), blackAndWhiteKeys().end());
    std::ranges::sort(all);
    CHECK(std::ranges::adjacent_find(all) == all.end());
    CHECK_THROWS_AS(hslKeys(hslPageCount), std::out_of_range);
    CHECK_THROWS_AS(hslKeys(-1), std::out_of_range);
}

TEST_CASE("Band rows are named for their band and move in whole units", "[SettingPresentation]") {
    for (int page = 0; page < hslPageCount; ++page) {
        CHECK(presentationOf(hslKeys(page).front()).label == QString("Reds"));
        CHECK(presentationOf(hslKeys(page).back()).label == QString("Magentas"));
    }
    CHECK(presentationOf("grayAqua").label == QString("Aquas"));
    CHECK(presentationOf("saturation").label == QString("Saturation"));
    CHECK(presentationOf("vibrance").label == QString("Vibrance"));
    for (const std::string_view key : slidingKeys()) {
        if (key != "exposure" && key != "temperature" && key != "straighten") {
            CAPTURE(key);
            CHECK(presentationOf(key).step == 1.0);
            CHECK(presentationOf(key).decimals == 0);
        }
    }
}

TEST_CASE("Black and white swaps the Colour and HSL groups for the mix", "[SettingPresentation]") {
    const TreatmentVisibility colour = visibleGroups(false);
    CHECK(colour.color);
    CHECK(colour.hsl);
    CHECK_FALSE(colour.blackAndWhiteMix);

    const TreatmentVisibility grey = visibleGroups(true);
    CHECK_FALSE(grey.color);
    CHECK_FALSE(grey.hsl);
    CHECK(grey.blackAndWhiteMix);
}

TEST_CASE("The curve editor's keys are curves with no slider row", "[SettingPresentation]") {
    REQUIRE(toneCurveKeys().size() == curveChannelCount);
    for (const std::string_view key : toneCurveKeys()) {
        CAPTURE(key);
        const FieldDescriptor* descriptor = findDescriptor(key);
        REQUIRE(descriptor != nullptr);
        CHECK_FALSE(descriptor->range.has_value());
        CHECK_THROWS_AS(presentationOf(key), std::out_of_range);
    }
}

TEST_CASE("Only the grading hues paint a hue track", "[SettingPresentation]") {
    for (const std::string_view key : slidingKeys()) {
        CAPTURE(key);
        const bool gradeHue =
            key == "gradeShadowHue" || key == "gradeMidtoneHue" || key == "gradeHighlightHue";
        CHECK((presentationOf(key).track == SliderTrack::OklabHue) == gradeHue);
    }
}

TEST_CASE("The Angle row moves in tenths of a degree", "[SettingPresentation]") {
    const SettingPresentation& angle = presentationOf("straighten");
    CHECK(angle.step == Approx(0.1));
    CHECK(angle.decimals == 1);
    CHECK(angle.label == QString("Angle"));
}

TEST_CASE("Every local control has a presentation that words it as its global counterpart",
          "[SettingPresentation][masks]") {
    for (const LocalDescriptor& descriptor : localAdjustmentDescriptors) {
        CAPTURE(descriptor.key);
        const SettingPresentation& local = localPresentationOf(descriptor.key);
        CHECK(!local.label.isEmpty());
        CHECK(!local.toolTip.isEmpty());
        CHECK(local.step > 0.0);
        CHECK(local.decimals >= 0);
        if (descriptor.globalKey.empty()) {
            CHECK(local.unit.isEmpty());
            CHECK(local.decimals == 0);
        } else {
            const SettingPresentation& global = presentationOf(descriptor.globalKey);
            CHECK(local.label == global.label);
            CHECK(local.unit == global.unit);
            CHECK(local.decimals == global.decimals);
            CHECK(local.step == global.step);
            CHECK(local.toolTip != global.toolTip);
        }
        // The range is the local table's, never the global one's.
        REQUIRE(descriptor.range.minimum < 0.0);
        CHECK(descriptor.range.maximum == -descriptor.range.minimum);
    }
}

TEST_CASE("The local rows have their own words and ranges", "[SettingPresentation][masks]") {
    const SettingPresentation& exposure = localPresentationOf("exposure");
    CHECK(exposure.label == "Exposure");
    CHECK(exposure.unit == " EV");
    CHECK(exposure.decimals == 2);
    CHECK(findLocalDescriptor("exposure")->range.maximum <
          findDescriptor("exposure")->range->maximum);
    CHECK(localPresentationOf("relativeTemperature").label == "Temp");
    CHECK(localPresentationOf("relativeTint").label == "Tint");
    CHECK(localPresentationOf("contrast").decimals == 0);
    CHECK_THROWS_AS(localPresentationOf("temperature"), std::out_of_range);
    CHECK_THROWS_AS(localPresentationOf("rotation"), std::out_of_range);
}

TEST_CASE("The opacity row shows a percent", "[SettingPresentation][masks]") {
    const SettingPresentation& opacity = maskOpacityPresentation();
    CHECK(opacity.label == "Opacity");
    CHECK(opacity.unit == " %");
    CHECK(opacity.decimals == 0);
    CHECK(opacity.step == 1.0);
    CHECK(!opacity.toolTip.isEmpty());
    CHECK(maskOpacityRange.minimum == 0.0);
    CHECK(maskOpacityRange.maximum == 100.0);
}

TEST_CASE("A mask is shown under its name or its kind and place among that kind",
          "[SettingPresentation][masks]") {
    DevelopState state;
    state = withLocalAdjustmentAdded(state, LinearMask{});
    state = withLocalAdjustmentAdded(state, RadialMask{});
    state = withLocalAdjustmentAdded(state, LinearMask{});
    const auto id = [&state](std::size_t index) { return state.localAdjustments[index].id; };
    CHECK(maskDisplayName(state, id(0)) == "Linear 1");
    CHECK(maskDisplayName(state, id(1)) == "Radial 1");
    CHECK(maskDisplayName(state, id(2)) == "Linear 2");
    state = withLocalAdjustmentRenamed(state, id(2), "Sky");
    CHECK(maskDisplayName(state, id(2)) == "Sky");
    CHECK_THROWS_AS(maskDisplayName(state, LocalAdjustmentId{99}), std::invalid_argument);
}

TEST_CASE("The brush size slider is even in the logarithm", "[SettingPresentation]") {
    const SettingRange range = brushSizeRange();
    CHECK(range.minimum == Approx(0.05));
    CHECK(range.maximum == Approx(100.0));
    const SettingPresentation& presentation = brushSizePresentation();
    constexpr SliderScale scale = SliderScale::Logarithmic;
    REQUIRE(presentation.scale == scale);
    const double step = presentation.step;
    const int count = tickCount(range, step, scale);
    CHECK(count == logarithmicTickCount);

    SECTION("the ends are exact") {
        CHECK(valueOfTick(0, range, step, scale) == range.minimum);
        CHECK(valueOfTick(count, range, step, scale) == range.maximum);
        CHECK(valueOfTick(-3, range, step, scale) == range.minimum);
        CHECK(valueOfTick(count + 3, range, step, scale) == range.maximum);
        CHECK(tickOf(range.minimum, range, step, scale) == 0);
        CHECK(tickOf(range.maximum, range, step, scale) == count);
        CHECK(tickOf(0.001, range, step, scale) == 0);
        CHECK(tickOf(1000.0, range, step, scale) == count);
    }
    SECTION("values rise with the tick") {
        double previous = 0.0;
        for (int tick = 0; tick <= count; ++tick) {
            const double value = valueOfTick(tick, range, step, scale);
            CAPTURE(tick, value);
            CHECK(value >= previous);
            CHECK(value >= range.minimum);
            CHECK(value <= range.maximum);
            previous = value;
        }
    }
    SECTION("the middle tick is the geometric mean") {
        CHECK(valueOfTick(count / 2, range, step, scale) ==
              Approx(std::sqrt(0.05 * 100.0)).epsilon(0.01));
    }
    SECTION("a value maps back to nearly itself") {
        for (const double value : {0.05, 0.3, 2.0, 15.0, 100.0}) {
            CAPTURE(value);
            const double back = valueOfTick(tickOf(value, range, step, scale), range, step, scale);
            CHECK(back == Approx(value).epsilon(0.01).margin(step));
        }
    }
}

TEST_CASE("The brush rows are presented", "[SettingPresentation]") {
    for (const SettingPresentation* presentation :
         {&brushSizePresentation(), &brushHardnessPresentation(), &brushFlowPresentation()}) {
        CHECK(!presentation->label.isEmpty());
        CHECK(!presentation->toolTip.isEmpty());
        CHECK(presentation->step > 0.0);
        CHECK(presentation->unit == QString(" %"));
    }
    CHECK(brushSizePresentation().decimals == 2);
    CHECK(brushSizeRange().minimum == 0.05);
    CHECK(static_cast<float>(brushSizeRange().minimum / 100.0) == minimumBrushRadius);
    CHECK(static_cast<float>(brushSizeRange().maximum / 100.0) == maximumBrushRadius);
    CHECK(brushHardnessRange().minimum == 0.0);
    CHECK(brushHardnessRange().maximum == 100.0);
    CHECK(brushFlowRange().minimum == 1.0);
    CHECK(static_cast<float>(brushFlowRange().minimum / 100.0) == minimumBrushFlow);
    CHECK(brushFlowRange().maximum == 100.0);
    CHECK(brushHardnessPresentation().scale == SliderScale::Linear);
    CHECK(brushFlowPresentation().scale == SliderScale::Linear);
}
