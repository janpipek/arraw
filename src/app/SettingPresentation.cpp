#include "SettingPresentation.h"

#include "BrushPainting.h"

#include <BrushStrokes.h>
#include <Edits.h>

#include <QCoreApplication>

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

namespace arraw::app {

/// Keeps the existing translation context so current catalog entries still apply.
QString groupDisplayName(SettingGroup group) {
    switch (group) {
    case SettingGroup::Color:
        return QCoreApplication::translate("arraw::app::HistoryModel", "Colour");
    case SettingGroup::Tone:
        return QCoreApplication::translate("arraw::app::HistoryModel", "Tone");
    case SettingGroup::Geometry:
        return QCoreApplication::translate("arraw::app::HistoryModel", "Crop");
    case SettingGroup::Hsl:
        return QCoreApplication::translate("arraw::app::HistoryModel", "HSL / Colour Mix");
    case SettingGroup::BlackAndWhite:
        return QCoreApplication::translate("arraw::app::HistoryModel", "Black & White");
    case SettingGroup::ToneCurve:
        return QCoreApplication::translate("arraw::app::HistoryModel", "Tone Curve");
    case SettingGroup::ColorGrading:
        return QCoreApplication::translate("arraw::app::HistoryModel", "Colour Grading");
    case SettingGroup::Effects:
        return QCoreApplication::translate("arraw::app::HistoryModel", "Effects");
    case SettingGroup::Detail:
        return QCoreApplication::translate("arraw::app::HistoryModel", "Noise Reduction");
    case SettingGroup::Presence:
        return QCoreApplication::translate("arraw::app::HistoryModel", "Presence");
    }
    return {};
}

QString demosaicDisplayName(Demosaic demosaic) {
    switch (demosaic) {
    case Demosaic::Linear:
        return QCoreApplication::translate("arraw::app::SettingPresentation", "Linear");
    case Demosaic::Vng:
        return QStringLiteral("VNG");
    case Demosaic::Ppg:
        return QStringLiteral("PPG");
    case Demosaic::Ahd:
        return QStringLiteral("AHD");
    case Demosaic::Dcb:
        return QStringLiteral("DCB");
    case Demosaic::Dht:
        return QStringLiteral("DHT");
    case Demosaic::Aahd:
        return QStringLiteral("AAHD");
    }
    return {};
}

namespace {

constexpr std::array<std::string_view, 7> toneKeyList{
    "exposure", "contrast", "highlights", "shadows", "whites", "blacks", "filmicHighlights"};

constexpr std::array<std::string_view, 2> whiteBalanceKeyList{"temperature", "tint"};

constexpr std::array<std::string_view, 2> colorKeyList{"saturation", "vibrance"};

constexpr std::array<std::string_view, 3> presenceKeyList{"texture", "clarity", "dehaze"};

constexpr std::array<std::array<std::string_view, 8>, hslPageCount> hslKeyLists{{
    {"hueRed", "hueOrange", "hueYellow", "hueGreen", "hueAqua", "hueBlue", "huePurple",
     "hueMagenta"},
    {"saturationRed", "saturationOrange", "saturationYellow", "saturationGreen", "saturationAqua",
     "saturationBlue", "saturationPurple", "saturationMagenta"},
    {"luminanceRed", "luminanceOrange", "luminanceYellow", "luminanceGreen", "luminanceAqua",
     "luminanceBlue", "luminancePurple", "luminanceMagenta"},
}};

constexpr std::array<std::string_view, 8> blackAndWhiteKeyList{
    "grayRed",  "grayOrange", "grayYellow", "grayGreen",
    "grayAqua", "grayBlue",   "grayPurple", "grayMagenta"};

constexpr std::array<std::string_view, 8> colorGradingKeyList{
    "gradeShadowHue",    "gradeShadowSaturation",    "gradeMidtoneHue", "gradeMidtoneSaturation",
    "gradeHighlightHue", "gradeHighlightSaturation", "gradeBalance",    "gradeBlending"};

constexpr std::array<std::string_view, 6> effectsKeyList{"vignetteAmount",  "vignetteMidpoint",
                                                         "vignetteFeather", "grainAmount",
                                                         "grainSize",       "grainRoughness"};

constexpr std::array<std::string_view, 4> noiseReductionKeyList{
    "luminanceNoiseReduction", "luminanceNoiseDetail", "colorNoiseReduction",
    "colorNoiseSmoothness"};

constexpr std::array<std::string_view, 1> geometryKeyList{"straighten"};

constexpr std::array<std::string_view, 5> geometryButtonKeyList{
    "rotation", "flipHorizontal", "flipVertical", "cropRectangle", "cropAspect"};

constexpr std::array<std::string_view, 4> toneCurveKeyList{"toneCurveLuma", "toneCurveRed",
                                                           "toneCurveGreen", "toneCurveBlue"};

QString tr(const char* text) {
    return QCoreApplication::translate("SettingPresentation", text);
}

struct Row {
    std::string_view key;
    SettingPresentation presentation;
};

const std::vector<Row>& table() {
    // Built on first use, so that translations see the installed translator.
    static const std::vector<Row> rows = [] {
        std::vector<Row> built{
            {"exposure",
             {tr("Exposure"), tr(" EV"), 2, 0.01,
              tr("Brightens or darkens the whole photograph, in stops.")}},
            {"contrast",
             {tr("Contrast"),
              {},
              0,
              1.0,
              tr("Spreads the tones apart around middle grey, or gathers them together.")}},
            {"highlights",
             {tr("Highlights"), {}, 0, 1.0, tr("Recovers or brightens the bright tones.")}},
            {"shadows", {tr("Shadows"), {}, 0, 1.0, tr("Lifts or deepens the dark tones.")}},
            {"whites", {tr("Whites"), {}, 0, 1.0, tr("Moves the white point.")}},
            {"blacks", {tr("Blacks"), {}, 0, 1.0, tr("Moves the black point.")}},
            {"filmicHighlights",
             {tr("Filmic highlights"),
              {},
              0,
              1.0,
              tr("Rolls the brightest values smoothly toward white instead of "
                 "clipping them, and keeps areas the sensor blew out white. "
                 "0 turns both off.")}},
            {"baseLook",
             {tr("Base look"), {}, 0, 1.0, tr("The rendering the tone controls start from.")}},
            {"temperature",
             {tr("Temp"), tr(" K"), 0, 50.0,
              tr("The temperature of the light the photograph is balanced for. Lower is "
                 "bluer, higher is warmer. Double-click the label to follow the camera again."),
              SliderScale::Reciprocal}},
            {"tint",
             {tr("Tint"),
              {},
              0,
              1.0,
              tr("How far toward green (negative) or magenta (positive) the light is. "
                 "Double-click the label to follow the camera again.")}},
        };
        built.insert(built.end(),
                     {
                         {"saturation",
                          {tr("Saturation"),
                           {},
                           0,
                           1.0,
                           tr("Makes every colour more or less intense, keeping its lightness.")}},
                         {"vibrance",
                          {tr("Vibrance"),
                           {},
                           0,
                           1.0,
                           tr("Makes the muted colours more or less intense, leaving the vivid "
                              "ones alone.")}},
                     });
        built.insert(built.end(),
                     {
                         {"texture",
                          {tr("Texture"),
                           {},
                           0,
                           1.0,
                           tr("Brings out (positive) or smooths (negative) fine detail such as "
                              "skin, foliage and fabric. A small preview shows it coarser.")}},
                         {"clarity",
                          {tr("Clarity"),
                           {},
                           0,
                           1.0,
                           tr("Adds (positive) or takes away (negative) local contrast in the "
                              "midtones, at the scale of shapes rather than fine detail.")}},
                         {"dehaze",
                          {tr("Dehaze"),
                           {},
                           0,
                           1.0,
                           tr("Removes (positive) or adds (negative) atmospheric haze: the veil "
                              "over distant parts of a scene, with some contrast and colour.")}},
                     });
        struct Band {
            std::string_view name;
            const char* label;
        };
        const std::array<Band, 8> bands{{{"Red", QT_TR_NOOP("Reds")},
                                         {"Orange", QT_TR_NOOP("Oranges")},
                                         {"Yellow", QT_TR_NOOP("Yellows")},
                                         {"Green", QT_TR_NOOP("Greens")},
                                         {"Aqua", QT_TR_NOOP("Aquas")},
                                         {"Blue", QT_TR_NOOP("Blues")},
                                         {"Purple", QT_TR_NOOP("Purples")},
                                         {"Magenta", QT_TR_NOOP("Magentas")}}};
        const auto add = [&](const char* prefix, std::string_view name, const char* label,
                             const char* toolTip) {
            // The descriptor's key lives for the whole program, unlike a temporary string.
            const FieldDescriptor* descriptor =
                findDescriptor(std::string(prefix) + std::string(name));
            built.push_back({descriptor->key, {tr(label), {}, 0, 1.0, tr(toolTip)}});
        };
        for (const Band& band : bands) {
            add("hue", band.name, band.label,
                "Turns these hues toward their neighbours on the colour wheel.");
        }
        for (const Band& band : bands) {
            add("saturation", band.name, band.label, "Makes these colours more or less intense.");
        }
        for (const Band& band : bands) {
            add("luminance", band.name, band.label, "Makes these colours lighter or darker.");
        }
        for (const Band& band : bands) {
            add("gray", band.name, band.label,
                "How light these colours come out in black and white.");
        }
        struct Zone {
            const char* key;
            const char* hueName;
            const char* saturationName;
        };
        const std::array<Zone, 3> zones{
            {{"Shadow", QT_TR_NOOP("Shadows hue"), QT_TR_NOOP("Shadows saturation")},
             {"Midtone", QT_TR_NOOP("Midtones hue"), QT_TR_NOOP("Midtones saturation")},
             {"Highlight", QT_TR_NOOP("Highlights hue"), QT_TR_NOOP("Highlights saturation")}}};
        for (const Zone& zone : zones) {
            const FieldDescriptor* hue = findDescriptor(std::string("grade") + zone.key + "Hue");
            const FieldDescriptor* saturation =
                findDescriptor(std::string("grade") + zone.key + "Saturation");
            built.push_back({hue->key,
                             {tr(zone.hueName), tr("\u00B0"), 0, 1.0,
                              tr("The hue this tonal zone is tinted with, as an angle around the "
                                 "colour wheel."),
                              SliderScale::Linear, SliderTrack::OklabHue}});
            built.push_back({saturation->key,
                             {tr(zone.saturationName),
                              {},
                              0,
                              1.0,
                              tr("How strongly this tonal zone is tinted; zero leaves it "
                                 "untinted.")}});
        }
        built.push_back(
            {"gradeBalance",
             {tr("Balance"),
              {},
              0,
              1.0,
              tr("Gives more of the tonal range to the Shadows tint (negative) or to the "
                 "Highlights tint (positive).")}});
        built.push_back({"gradeBlending",
                         {tr("Blending"),
                          {},
                          0,
                          1.0,
                          tr("How softly the three tints melt into each other; lower is "
                             "sharper.")}});
        built.push_back({"straighten",
                         {tr("Angle"), tr("\u00B0"), 1, 0.1,
                          tr("Turns the photograph a little to level a horizon or a vertical. "
                             "Positive turns it clockwise. The crop shrinks to keep empty "
                             "corners out.")}});
        built.push_back({"vignetteAmount",
                         {tr("Post-crop vignette"),
                          {},
                          0,
                          1.0,
                          tr("Darkens (negative) or lightens (positive) the edges of the cropped "
                             "frame. It follows the crop.")}});
        built.push_back({"vignetteMidpoint",
                         {tr("Midpoint"),
                          {},
                          0,
                          1.0,
                          tr("Where the vignette begins: lower reaches further toward the "
                             "centre.")}});
        built.push_back({"vignetteFeather",
                         {tr("Feather"),
                          {},
                          0,
                          1.0,
                          tr("How softly the vignette fades in; zero is a hard edge.")}});
        built.push_back({"grainAmount",
                         {tr("Grain"),
                          {},
                          0,
                          1.0,
                          tr("Strength of a film-like grain over the cropped frame. It stays put "
                             "as you pan and zoom; a small preview shows it softer.")}});
        built.push_back({"grainSize",
                         {tr("Size"),
                          {},
                          0,
                          1.0,
                          tr("Size of the grain, relative to the cropped frame's long edge.")}});
        built.push_back({"grainRoughness",
                         {tr("Roughness"),
                          {},
                          0,
                          1.0,
                          tr("How clumped the grain is: zero is even, higher mixes in coarser "
                             "clusters.")}});
        built.push_back({"luminanceNoiseReduction",
                         {tr("Luminance"),
                          {},
                          0,
                          1.0,
                          tr("Smooths the grain of brightness noise, in the photograph as the "
                             "camera saw it. Higher is smoother and softer.")}});
        built.push_back({"luminanceNoiseDetail",
                         {tr("Detail"),
                          {},
                          0,
                          1.0,
                          tr("How much edge the luminance smoothing keeps: higher keeps more "
                             "detail and more noise.")}});
        built.push_back({"colorNoiseReduction",
                         {tr("Colour"),
                          {},
                          0,
                          1.0,
                          tr("Smooths blotches of false colour, keeping the brightness exactly "
                             "as it is.")}});
        built.push_back({"colorNoiseSmoothness",
                         {tr("Smoothness"),
                          {},
                          0,
                          1.0,
                          tr("Size of the colour blotches smoothed: higher evens out larger "
                             "ones, and can wash colour out of fine detail.")}});
        return built;
    }();
    return rows;
}

} // namespace

std::span<const std::string_view> toneKeys() noexcept {
    return toneKeyList;
}

std::span<const std::string_view> whiteBalanceKeys() noexcept {
    return whiteBalanceKeyList;
}

std::span<const std::string_view> colorKeys() noexcept {
    return colorKeyList;
}

std::span<const std::string_view> presenceKeys() noexcept {
    return presenceKeyList;
}

std::span<const std::string_view> hslKeys(int page) {
    if (page < 0 || page >= hslPageCount) {
        throw std::out_of_range("no HSL page " + std::to_string(page));
    }
    return hslKeyLists[static_cast<std::size_t>(page)];
}

std::span<const std::string_view> blackAndWhiteKeys() noexcept {
    return blackAndWhiteKeyList;
}

std::span<const std::string_view> colorGradingKeys() noexcept {
    return colorGradingKeyList;
}

std::span<const std::string_view> noiseReductionKeys() noexcept {
    return noiseReductionKeyList;
}

std::span<const std::string_view> effectsKeys() noexcept {
    return effectsKeyList;
}

std::span<const std::string_view> geometryKeys() noexcept {
    return geometryKeyList;
}

std::span<const std::string_view> geometryButtonKeys() noexcept {
    return geometryButtonKeyList;
}

std::span<const std::string_view> toneCurveKeys() noexcept {
    return toneCurveKeyList;
}

const SettingPresentation& presentationOf(std::string_view key) {
    for (const Row& row : table()) {
        if (row.key == key) {
            return row.presentation;
        }
    }
    throw std::out_of_range("no presentation for setting '" + std::string(key) + "'");
}

namespace {

/// Position of a value along a reciprocal range: 0 at the minimum, 1 at the maximum.
double reciprocalFraction(double value, const SettingRange& range) {
    const double low = 1.0 / range.minimum;
    const double high = 1.0 / range.maximum;
    return (low - 1.0 / value) / (low - high);
}

/// Position of a value along a logarithmic range: 0 at the minimum, 1 at the maximum.
double logarithmicFraction(double value, const SettingRange& range) {
    return std::log(value / range.minimum) / std::log(range.maximum / range.minimum);
}

} // namespace

int tickCount(const SettingRange& range, double step, SliderScale scale) {
    if (scale == SliderScale::Reciprocal) {
        return reciprocalTickCount;
    }
    if (scale == SliderScale::Logarithmic) {
        return logarithmicTickCount;
    }
    return static_cast<int>(std::lround((range.maximum - range.minimum) / step));
}

int tickOf(double value, const SettingRange& range, double step, SliderScale scale) {
    const int count = tickCount(range, step, scale);
    if (scale == SliderScale::Reciprocal) {
        const double clamped = std::clamp(value, range.minimum, range.maximum);
        return static_cast<int>(
            std::clamp<long>(std::lround(reciprocalFraction(clamped, range) * count), 0, count));
    }
    if (scale == SliderScale::Logarithmic) {
        const double clamped = std::clamp(value, range.minimum, range.maximum);
        return static_cast<int>(
            std::clamp<long>(std::lround(logarithmicFraction(clamped, range) * count), 0, count));
    }
    const long tick = std::lround((value - range.minimum) / step);
    return static_cast<int>(std::clamp<long>(tick, 0, count));
}

double valueOfTick(int tick, const SettingRange& range, double step, SliderScale scale) {
    if (scale == SliderScale::Reciprocal) {
        const double fraction =
            std::clamp(static_cast<double>(tick) / tickCount(range, step, scale), 0.0, 1.0);
        const double low = 1.0 / range.minimum;
        const double high = 1.0 / range.maximum;
        const double value = 1.0 / (low - fraction * (low - high));
        return std::clamp(std::round(value / step) * step, range.minimum, range.maximum);
    }
    if (scale == SliderScale::Logarithmic) {
        const int count = tickCount(range, step, scale);
        if (tick <= 0) {
            return range.minimum;
        }
        if (tick >= count) {
            return range.maximum;
        }
        const double value =
            range.minimum * std::pow(range.maximum / range.minimum,
                                     static_cast<double>(tick) / static_cast<double>(count));
        return std::clamp(std::round(value / step) * step, range.minimum, range.maximum);
    }
    return std::clamp(range.minimum + tick * step, range.minimum, range.maximum);
}

SettingRange brushSizeRange() noexcept {
    // Rounded to the row's hundredths: the float cap 0.0005F times 100 is 0.0499999989, which
    // converts back to a radius just below the cap.
    const auto percent = [](float radius) {
        return std::round(static_cast<double>(radius) * 10000.0) / 100.0;
    };
    return {percent(minimumBrushRadius), percent(maximumBrushRadius)};
}

SettingRange brushHardnessRange() noexcept {
    return {0.0, 100.0};
}

SettingRange brushFlowRange() noexcept {
    return {std::round(static_cast<double>(minimumBrushFlow) * 100.0), 100.0};
}

const SettingPresentation& brushSizePresentation() {
    static const SettingPresentation presentation{
        tr("Size"),
        tr(" %"),
        2,
        0.01,
        tr("Radius of the brush, as a share of the photograph's long edge."),
        SliderScale::Logarithmic};
    return presentation;
}

const SettingPresentation& brushHardnessPresentation() {
    static const SettingPresentation presentation{
        tr("Hardness"), tr(" %"), 0, 1.0,
        tr("Share of the radius painted at full strength; the rest fades out.")};
    return presentation;
}

const SettingPresentation& brushFlowPresentation() {
    static const SettingPresentation presentation{
        tr("Flow"), tr(" %"), 0, 1.0, tr("Strength of each dab; overlapping dabs build up.")};
    return presentation;
}

std::optional<double> displayedValue(const FieldDescriptor& descriptor, const DevelopState& state) {
    if (descriptor.key == "straighten") {
        return displayedStraighten(state);
    }
    return visitField(descriptor, state.settings, [](const auto& field) -> std::optional<double> {
        using Field = std::remove_cvref_t<decltype(field)>;
        if constexpr (std::is_same_v<Field, bool>) {
            return std::nullopt;
        } else if constexpr (std::is_arithmetic_v<Field>) {
            return static_cast<double>(field);
        } else if constexpr (std::is_same_v<Field, std::optional<float>>) {
            return field ? std::optional<double>(static_cast<double>(*field)) : std::nullopt;
        } else {
            return std::nullopt;
        }
    });
}

double defaultValueOf(const FieldDescriptor& descriptor, const DevelopSettings& defaults) {
    return visitField(descriptor, defaults, [&](const auto& field) -> double {
        using Field = std::remove_cvref_t<decltype(field)>;
        if constexpr (std::is_same_v<Field, float> || std::is_same_v<Field, double>) {
            return static_cast<double>(field);
        } else {
            throw std::invalid_argument("setting '" + std::string(descriptor.key) +
                                        "' is not a number");
        }
    });
}

} // namespace arraw::app
