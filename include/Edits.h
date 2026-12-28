#pragma once

#include <CropGeometry.h>
#include <DevelopState.h>
#include <EffectsSettings.h>
#include <GeometrySettings.h>
#include <ImageImport.h>
#include <NegativeSettings.h>
#include <Photo.h>
#include <SettingDescriptors.h>

#include <array>
#include <concepts>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace arraw {

namespace detail {

/// @brief Whether a type is a number a numeric setting takes: any arithmetic type but `bool`.
template <class T>
concept SettingNumber = std::is_arithmetic_v<T> && !std::same_as<T, bool>;

/// @brief Whether a type is a `std::optional`.
template <class T> inline constexpr bool isOptional = false;

/// @copydoc isOptional
template <class U> inline constexpr bool isOptional<std::optional<U>> = true;

/// @brief Tells whether a field of type @p Field takes a value of type @p T: the
/// type-matching rule of ::arraw::withValue.
///
/// - `float` and `double` fields take any ::arraw::detail::SettingNumber;
/// - the `std::uint32_t` grain seed takes any integral type but `bool`, since a
///   seed names a pattern and is never a fraction;
/// - an optional field takes what its value type takes, `std::nullopt`, or an
///   optional of something its value type takes, an empty one clearing it;
/// - ::arraw::CropAspect takes itself or any one of its alternatives;
/// - every other field (`bool`, the enumerations, ::arraw::ToneCurve,
///   ::arraw::UprightCropRect) takes exactly its own type, so an `int` does not
///   set a flip and a number does not name an enumerator.
template <class Field, class T> consteval bool takes() {
    if constexpr (std::same_as<Field, float> || std::same_as<Field, double>) {
        return SettingNumber<T>;
    } else if constexpr (std::same_as<Field, std::uint32_t>) {
        return std::integral<T> && !std::same_as<T, bool>;
    } else if constexpr (isOptional<Field>) {
        if constexpr (std::same_as<T, std::nullopt_t>) {
            return true;
        } else if constexpr (isOptional<T>) {
            return takes<typename Field::value_type, typename T::value_type>();
        } else {
            return takes<typename Field::value_type, T>();
        }
    } else if constexpr (std::same_as<Field, CropAspect>) {
        return std::same_as<T, CropAspect> || std::same_as<T, FreeCropAspect> ||
               std::same_as<T, OriginalCropAspect> || std::same_as<T, CropRatio>;
    } else {
        return std::same_as<T, Field>;
    }
}

/// @brief Tells whether some leaf type of ::arraw::SettingAccessor takes a value of type @p T.
template <class T, class Accessor> struct SomeSettingTakes;

/// @copydoc SomeSettingTakes
template <class T, class... Accessors>
struct SomeSettingTakes<T, std::variant<Accessors...>>
    : std::bool_constant<(
          takes<std::remove_reference_t<std::invoke_result_t<Accessors, DevelopSettings&>>, T>() ||
          ...)> {};

/// @brief Value type some setting takes, the only types ::arraw::withValue compiles for.
///
/// Derived from ::arraw::SettingAccessor, so a new leaf type is covered without
/// a change here.
template <class T>
concept SettingValue = SomeSettingTakes<T, SettingAccessor>::value;

/// @brief Finds the row of the setting a key names.
/// @param key camelCase name of the setting, such as "exposure".
/// @return The row of ::arraw::developSettingDescriptors.
/// @throws std::invalid_argument if no setting has that key.
[[nodiscard]] const FieldDescriptor& editedDescriptor(std::string_view key);

/// @brief Checks a number against the row it is for, before it is converted to the field's type.
/// @param descriptor Row of the setting.
/// @param value The number, widened to `double`.
/// @throws std::invalid_argument naming the key, the value and the range if @p value is not
/// finite or lies outside the row's range.
void checkNumber(const FieldDescriptor& descriptor, double value);

/// @brief Refuses a value whose type the setting does not take.
/// @param descriptor Row of the setting.
/// @throws std::invalid_argument naming the key and what it takes (::arraw::expectation's words).
[[noreturn]] void refuseType(const FieldDescriptor& descriptor);

/// @brief Converts a value into a field, under the rule of ::arraw::detail::takes.
/// @param descriptor Row of the setting, for the range and the messages.
/// @param field Field to set.
/// @param value Value to give it.
/// @throws std::invalid_argument if the field does not take @p T, or a number is not finite or
/// is out of range; @p field is then unchanged.
template <class Field, class T>
void assignSetting(const FieldDescriptor& descriptor, Field& field, const T& value) {
    if constexpr (!takes<Field, T>()) {
        refuseType(descriptor);
    } else if constexpr (SettingNumber<Field>) {
        // Checked as a double first: converting a number a float cannot hold is undefined.
        checkNumber(descriptor, static_cast<double>(value));
        field = static_cast<Field>(value);
    } else if constexpr (isOptional<Field> && std::same_as<T, std::nullopt_t>) {
        field.reset();
    } else if constexpr (isOptional<Field> && isOptional<T>) {
        if (value) {
            assignSetting(descriptor, field, *value);
        } else {
            field.reset();
        }
    } else if constexpr (isOptional<Field>) {
        typename Field::value_type inner{};
        assignSetting(descriptor, inner, value);
        field = inner;
    } else {
        field = value;
    }
}

/// @brief Sets the field a row describes to the value @p values holds, with its key's rule.
///
/// What ::arraw::withValue and ::arraw::withValueFrom share: the value is taken
/// from @p values as it stands, checked as ::arraw::validate checks it, and
/// applied to @p state by the rule of its key.
/// @param photo Photograph the state belongs to.
/// @param state State to edit.
/// @param descriptor Row of the setting.
/// @param values Settings holding the new value.
/// @param entropy Where a new grain seed's bits come from; empty for `std::random_device`.
/// @return The edited state.
/// @throws std::invalid_argument as ::arraw::withValue.
[[nodiscard]] DevelopState withField(const ImageMetadata& photo, DevelopState state,
                                     const FieldDescriptor& descriptor,
                                     const DevelopSettings& values, const GrainEntropy& entropy);

} // namespace detail

/// @brief Sets one setting, and whatever its key's rule changes with it.
///
/// The one way the GUI, the command line and (later) Python change a setting,
/// so that all three apply an edit by the same rules (looks-and-history plan,
/// §2). Most keys are a plain assignment after validation; the few that carry
/// a rule have it written beside the key in Edits.cpp:
///
/// - `temperature` or `tint`: a value makes the white balance Custom; clearing
///   both (`std::nullopt`) returns it to As Shot. In As Shot, a value left over
///   in the other half is dropped first, so it is not adopted.
/// - `whiteBalance`: As Shot clears the temperature and tint. Custom keeps the
///   values there are, dropping leftovers when coming from As Shot; Custom with
///   neither value renders as As Shot.
/// - `grainAmount`: going from zero to above zero gives grain that has no seed
///   a new one, drawn from @p entropy; ::arraw::chooseGrainSeed decides.
/// - `rotation`: the stored quarter-turn is set by ::arraw::withRotation. The
///   flips and the straighten stay; an explicit crop is carried with the
///   content it selects, and a locked ratio is reciprocated when the frame's
///   sides swap.
/// - `flipHorizontal`, `flipVertical`: a value other than the present one
///   mirrors the photograph by ::arraw::flipped, so an explicit crop is
///   mirrored with the content.
/// - `straighten`: the stored angle, before the flips (the one shown on screen
///   is ::arraw::displayedStraighten(const DevelopState&)), is set by
///   ::arraw::rotatedTo from @p state's geometry: an explicit crop keeps its
///   centre and size, shrinking about the centre only as far as rotated
///   content requires; an automatic crop stays automatic.
/// - `cropRectangle`: a rectangle frees the aspect and is then fitted inside
///   valid content by ::arraw::fittedCrop (kept exactly when it is inside;
///   else shrunk about its centre, keeping its proportions, or moved), as the
///   command line's `--crop` has always freed it. A front end that wants a
///   lock sets `cropAspect` after the rectangle. `std::nullopt` returns to
///   automatic framing and keeps the aspect (::arraw::withCropReset).
/// - `cropAspect`: set by ::arraw::withAspect: Free keeps the rectangle; a
///   ratio, or the Original aspect, fits the largest crop of that ratio inside
///   the explicit one, about its centre; an automatic crop stays automatic.
///
/// **Geometry: an unchanged value changes nothing.** A geometry key given the
/// value it already has returns @p state as it is, with no fitting or
/// shrinking, so naming a sidecar's own rotation or straighten again cannot
/// move its crop.
///
/// **Geometry: the photograph's frame.** `straighten`, `cropRectangle` and
/// `cropAspect` resolve @p state's geometry on @p photo's frame
/// (::arraw::shapeOf(const ImageMetadata&)): @p photo must declare its size,
/// and @p state's geometry must be one ::arraw::develop accepts for it (a crop
/// outside valid content is accepted and fitted; one that disagrees with its
/// locked aspect is accepted and snapped to it). The rotation and the flips do not read the frame.
///
/// **Geometry: a run of straighten edits.** A slider drag or a typed angle
/// passes the state from before the run every time, not the previous result:
/// ::arraw::rotatedTo depends on its baseline only, so the crop's shrinking is
/// undone when the angle goes back (looks-and-history plan, §2, "a drag starts
/// from its baseline"). This holds for the straighten only: a grain amount
/// dragged from a baseline without a seed would draw a new seed every time.
///
/// **Types.** The value's type must be one the setting takes
/// (::arraw::detail::takes): any number for a numeric setting; for the
/// temperature and tint also `std::nullopt` or an optional; the exact type
/// otherwise. A type no setting takes does not compile.
///
/// **Validation.** Only the edited setting is checked, not the rest of the
/// state, by the checks of ::arraw::validate. Whether the setting applies to
/// @p photo (::arraw::Applicability) is not checked: a temperature on a
/// photograph that is not a RAW is stored, and the render refuses it. The
/// result is a new state, so a throw leaves the caller's state as it was.
///
/// **Grain seeds.** Left empty, @p entropy is `std::random_device`; a test
/// passes a function returning fixed bits, as with ::arraw::chooseGrainSeed.
///
/// @tparam T Type of the value; see ::arraw::detail::SettingValue.
/// @param photo Photograph the state belongs to, as ::arraw::readImageMetadata describes it;
/// the geometry rules read its size and orientation.
/// @param state State to edit; for a run of straighten edits, the state from before the run.
/// @param key camelCase name of the setting, as in ::arraw::developSettingDescriptors.
/// @param value New value.
/// @param entropy Where a new grain seed's bits come from; empty for `std::random_device`.
/// @return @p state with the setting changed and its rule applied.
/// @throws std::invalid_argument if @p key names no setting, the setting does not take a @p T,
/// a number is not finite or lies outside the setting's range, or a curve, crop rectangle or
/// crop ratio is not well formed; for `straighten`, `cropRectangle` and `cropAspect`, also if
/// @p photo declares no size or @p state's geometry is not valid for its frame.
template <detail::SettingValue T>
[[nodiscard]] DevelopState withValue(const ImageMetadata& photo, DevelopState state,
                                     std::string_view key, const T& value,
                                     const GrainEntropy& entropy = {}) {
    const FieldDescriptor& descriptor = detail::editedDescriptor(key);
    DevelopSettings values = state.settings;
    visitField(descriptor, values,
               [&](auto& field) { detail::assignSetting(descriptor, field, value); });
    return detail::withField(photo, std::move(state), descriptor, values, entropy);
}

/// @brief Sets one setting to the value another set of settings holds, with its key's rule.
///
/// The twin of ::arraw::withValue for a front end that already holds the value
/// in a ::arraw::DevelopSettings: the command line's flags, a pasted set of copied settings, a
/// preset. The value is validated as ::arraw::withValue validates it, so the
/// source need not be valid elsewhere.
///
/// The temperature and tint are read as @p source's white balance means them:
/// absent when @p source is As Shot, whatever it has left in them. Copying
/// either from an As Shot source therefore clears it, and a front end that
/// wants a source's temperature copied makes that source Custom.
/// @param photo Photograph the state belongs to; the geometry rules read its frame.
/// @param state State to edit.
/// @param key camelCase name of the setting.
/// @param source Settings holding the value.
/// @param entropy Where a new grain seed's bits come from; empty for `std::random_device`.
/// @return @p state with the setting copied and its rule applied.
/// @throws std::invalid_argument as ::arraw::withValue.
[[nodiscard]] DevelopState withValueFrom(const ImageMetadata& photo, DevelopState state,
                                         std::string_view key, const DevelopSettings& source,
                                         const GrainEntropy& entropy = {});

/// @brief Sets several settings from another set of settings, each with its key's rule.
///
/// The settings are applied one by one as ::arraw::withValueFrom applies them,
/// in the order of ::arraw::developSettingDescriptors and not in the order
/// given. The table's order is what makes several values at once well defined:
///
/// - the white balance mode comes before its temperature and tint, and the
///   grain's amount before its seed, so a seed named in @p keys wins over one
///   the amount chose;
/// - `rotation`, then the flips, then `straighten`: each carries the state's
///   explicit crop to the frame the next one starts from;
/// - `cropRectangle`, then `cropAspect`, last: a crop named in @p keys is
///   placed on the final frame and replaces the crop the turn, flips and
///   straighten carried. This is how the command line's `--crop` wins over a
///   sidecar's crop, and a pasted crop over the target's.
///
/// **A rectangle and an aspect together** need no rule of their own: the
/// rectangle frees the aspect and is fitted inside valid content, and the
/// aspect is then set by ::arraw::withAspect, which fits the largest crop of
/// its ratio inside the rectangle. A rectangle that disagrees with the target's
/// locked aspect, or with the aspect it comes with, is therefore never
/// refused, only fitted (review of plan step 1, L8).
///
/// A key given twice is applied once. Every key is looked up before anything is
/// applied. What ::arraw::withCopiedSettings builds on: it passes the CopiedSettings-scoped keys of
/// the chosen ::arraw::CopySection values.
/// @param photo Photograph the state belongs to; the geometry rules read its frame.
/// @param state State to edit.
/// @param keys camelCase names of the settings to set, in any order.
/// @param source Settings holding the values.
/// @param entropy Where a new grain seed's bits come from; empty for `std::random_device`.
/// @return @p state with every named setting copied and its rule applied.
/// @throws std::invalid_argument as ::arraw::withValue, for the first key that fails.
[[nodiscard]] DevelopState withValues(const ImageMetadata& photo, DevelopState state,
                                      std::span<const std::string_view> keys,
                                      const DevelopSettings& source,
                                      const GrainEntropy& entropy = {});

/// @name Geometry operations
///
/// The edits of a geometry that are not one value: what the Develop panel's
/// buttons, the Photo menu and Python ask for. Each applies a rule of
/// `CropGeometry.h` to the state's geometry and leaves every other setting as
/// it is; the crop mode keeps its own gesture, run of rotations and history in
/// `app/CropEditing`, over the same rules (ADR 040). Like the setters, each
/// returns a new state, so a throw leaves the caller's state as it was.
///
/// Every operation takes the photograph, as the setters do, so a front end
/// calls them all alike. turned(), flipped() and withCropReset() do not read
/// it: their rules need no frame, and, as in `CropGeometry.h`, they do not
/// check the state against one either.
/// @{

/// @brief Turns the photograph by a quarter, as it appears on screen, carrying the crop.
///
/// ::arraw::turned(GeometrySettings, bool) on the state's geometry: the turn is
/// composed in displayed axes, so with one flip set the stored quarter-turn
/// steps the other way and the flips swap (ADR 014). An explicit crop keeps the
/// content it selects; a locked ratio is reciprocated. Unlike setting
/// `rotation` (::arraw::withValue), the picture always turns the way asked.
/// @param photo Photograph the state belongs to; not read.
/// @param state State whose geometry to turn.
/// @param clockwise Whether clockwise on screen.
/// @return @p state turned.
[[nodiscard]] DevelopState turned(const ImageMetadata& photo, DevelopState state,
                                  bool clockwise) noexcept;

/// @brief Mirrors the photograph as it appears on screen, carrying the crop.
///
/// ::arraw::flipped(GeometrySettings, bool) on the state's geometry: the stored
/// flip toggles, and an explicit crop is mirrored with the content. Setting
/// `flipHorizontal` or `flipVertical` to the other value
/// (::arraw::withValue) does the same.
/// @param photo Photograph the state belongs to; not read.
/// @param state State whose geometry to mirror.
/// @param horizontal Whether left and right swap, rather than top and bottom.
/// @return @p state mirrored.
[[nodiscard]] DevelopState flipped(const ImageMetadata& photo, DevelopState state,
                                   bool horizontal) noexcept;

/// @brief Sets the aspect constraint.
///
/// The rule of the `cropAspect` key, by ::arraw::withAspect: Free keeps the
/// rectangle; a ratio, or the Original aspect, fits the largest crop of that
/// ratio inside the explicit one, about its centre; an automatic crop stays
/// automatic and resolves at the new ratio.
/// @param photo Photograph the state belongs to; its frame is read.
/// @param state State whose aspect to set.
/// @param aspect Aspect to set.
/// @return @p state with the aspect set and its crop fitted to it.
/// @throws std::invalid_argument if @p aspect is a ratio that is not well formed, @p photo
/// declares no size, or @p state's geometry is not valid for its frame.
[[nodiscard]] DevelopState withAspect(const ImageMetadata& photo, DevelopState state,
                                      const CropAspect& aspect);

/// @brief Locks the aspect at the crop's present ratio.
///
/// ::arraw::withLockedAspect(SourceShape, GeometrySettings) on the state's
/// geometry: an explicit crop's ratio is taken from its stored edges, an
/// automatic one's from its resolved size, and an aspect already locked is
/// kept. Unlocking is ::arraw::withAspect with ::arraw::FreeCropAspect.
/// @param photo Photograph the state belongs to; its frame is read.
/// @param state State whose aspect to lock.
/// @return @p state with its aspect locked.
/// @throws std::invalid_argument if @p photo declares no size, or @p state's geometry is not
/// valid for its frame.
[[nodiscard]] DevelopState withLockedAspect(const ImageMetadata& photo, DevelopState state);

/// @brief Swaps portrait and landscape.
///
/// ::arraw::withSwappedOrientation(SourceShape, GeometrySettings) on the state's
/// geometry: a locked ratio is reciprocated, and the crop's width and height
/// swap about its centre, shrinking if they no longer fit.
/// @param photo Photograph the state belongs to; its frame is read.
/// @param state State whose crop to swap.
/// @return @p state with its crop's orientation swapped.
/// @throws std::invalid_argument if @p photo declares no size, or @p state's geometry is not
/// valid for its frame.
[[nodiscard]] DevelopState withSwappedOrientation(const ImageMetadata& photo, DevelopState state);

/// @brief Returns to automatic framing, keeping the aspect constraint.
///
/// What setting `cropRectangle` to `std::nullopt` does (::arraw::withValue).
/// @param photo Photograph the state belongs to; not read.
/// @param state State whose crop to reset.
/// @return @p state with an automatic crop.
[[nodiscard]] DevelopState withCropReset(const ImageMetadata& photo, DevelopState state) noexcept;

/// @brief Gives the straighten as it appears on screen: degrees, clockwise positive.
///
/// ::arraw::displayedStraighten(const GeometrySettings&) of the state's
/// geometry: the stored angle comes before the flips (ADR 014), so one flip
/// reverses the direction in which it appears. What the Develop panel's
/// Straighten row shows, and what Python reports as the visible angle.
/// @param state State to read.
[[nodiscard]] double displayedStraighten(const DevelopState& state) noexcept;

/// @brief Straightens to an angle as it appears on screen, by the rule of the `straighten` key.
///
/// The angle is converted to the stored one with @p state's flips
/// (::arraw::storedStraighten) and set with ::arraw::withValue, so the crop
/// shrinks as that key's rule says. What the Develop panel's Straighten row
/// calls; during a drag it passes the state from before the drag every time,
/// whose flips are the drag's too (see ::arraw::withValue, "a run of
/// straighten edits").
/// @param photo Photograph the state belongs to; its frame is read.
/// @param state State to straighten; for a run of edits, the state from before the run.
/// @param displayed Angle as it appears on screen, clockwise positive, within the straighten
/// limits.
/// @return @p state straightened, its crop fitted.
/// @throws std::invalid_argument if @p displayed is not finite or lies outside the straighten
/// limits, @p photo declares no size, or @p state's geometry is not valid for its frame.
[[nodiscard]] DevelopState withDisplayedStraighten(const ImageMetadata& photo, DevelopState state,
                                                   double displayed);

/// @}

/// @brief Copy sections ::arraw::withCopiedSettings carries, in enumeration order.
///
/// Every section. The geometry sections, ::arraw::CopySection::RotateAndFlip and
/// ::arraw::CopySection::Crop, are carried by the rules of ::arraw::withValue
/// (looks-and-history plan, step 2), so a crop frames the same content on a
/// photograph of another size or orientation, as ::arraw::withCopiedSettings describes.
/// ::arraw::CopySection::Demosaic and ::arraw::CopySection::Lens belong to the negative, not to a
/// ::arraw::DevelopState, so only the overload of ::arraw::withCopiedSettings over a ::arraw::Photo
/// carries them (ADR 049, ADR 050).
inline constexpr auto copyableSections = std::to_array<CopySection>({
    CopySection::WhiteBalance,
    CopySection::Exposure,
    CopySection::Tone,
    CopySection::Presence,
    CopySection::Color,
    CopySection::ToneCurve,
    CopySection::Hsl,
    CopySection::BlackAndWhite,
    CopySection::ColorGrading,
    CopySection::NoiseReduction,
    CopySection::Vignette,
    CopySection::Grain,
    CopySection::RotateAndFlip,
    CopySection::Crop,
    CopySection::Demosaic,
    CopySection::Lens,
    CopySection::BaseLook,
});

/// @brief Copy sections chosen until someone chooses otherwise, in enumeration order.
///
/// Every section of ::arraw::copyableSections but ::arraw::CopySection::RotateAndFlip and
/// ::arraw::CopySection::Crop: as in Lightroom, a crop rarely suits another
/// frame, so the geometry is carried only when chosen (looks-and-history
/// plan, §3). ::arraw::CopySection::Demosaic is in: copying within one shoot is the usual case,
/// and the same camera wants the same demosaic (ADR 049). So is ::arraw::CopySection::Lens, for
/// the same reason (ADR 050). So is ::arraw::CopySection::BaseLook: every tone slider is relative
/// to the look, so pasting the sliders without it reproduces the numbers and not the picture
/// (ADR 060, section 6).
inline constexpr auto defaultCopySections = std::to_array<CopySection>({
    CopySection::WhiteBalance,
    CopySection::Exposure,
    CopySection::Tone,
    CopySection::Presence,
    CopySection::Color,
    CopySection::ToneCurve,
    CopySection::Hsl,
    CopySection::BlackAndWhite,
    CopySection::ColorGrading,
    CopySection::NoiseReduction,
    CopySection::Vignette,
    CopySection::Grain,
    CopySection::Demosaic,
    CopySection::Lens,
    CopySection::BaseLook,
});

/// @brief Settings taken from one photograph, to be carried onto others.
///
/// What a copy holds, and later what a preset reads into: all of the
/// settings, of which ::arraw::withCopiedSettings takes the chosen sections, and the one
/// thing about the photograph they came from that decides which sections can
/// cross, whether it was a RAW (ADR 008).
struct CopiedSettings {
    /// @brief Settings of the photograph the copied settings were taken from.
    DevelopSettings settings{};

    /// @brief Whether the photograph the copied settings were taken from is a RAW, its encoding its
    /// camera's own.
    bool fromRaw = false;

    /// @brief Negative settings of the photograph the copied settings were taken from (ADR 049).
    ///
    /// What ::arraw::CopySection::Demosaic and ::arraw::CopySection::Lens carry (the latter the
    /// corrections only). A preset file carries the sections when it holds a `"negative"`
    /// object (::arraw::negativeToJson); copied settings built from settings alone hold the
    /// default.
    NegativeSettings negative{};

    friend bool operator==(const CopiedSettings&, const CopiedSettings&) = default;
};

/// @brief Takes the copied settings of a photograph.
///
/// A RAW is a photograph whose ::arraw::ImageMetadata::encoding is not a
/// ::arraw::NamedEncoding, as everywhere else in arraw.
/// @param photo Photograph the settings belong to.
/// @param settings Its settings, usually those of its current state.
/// @return The settings, with whether @p photo is a RAW.
[[nodiscard]] CopiedSettings copiedSettingsOf(const ImageMetadata& photo,
                                              const DevelopSettings& settings);

/// @brief Takes the copied settings of a photograph, its negative settings included.
/// @param photo Document the copied settings are taken from: its settings, those of its current
/// state.
/// @return The settings and the negative of @p photo, with whether it is a RAW.
[[nodiscard]] CopiedSettings copiedSettingsOf(const Photo& photo);

/// @brief Tells whether a section can be taken from, or given to, a photograph of a kind.
///
/// A section with a setting that needs a RAW (ADR 008) cannot cross a photograph that is not
/// one; that is White Balance, whose Kelvin and tint mean nothing without a sensor, and
/// Demosaic, which a file with no mosaic to read does not have, and Lens, whose profiles are
/// found for a RAW only (ADR 050).
/// @param section Section to ask about.
/// @param raw Whether the photograph is a RAW.
[[nodiscard]] bool sectionApplies(CopySection section, bool raw) noexcept;

/// @brief Outcome of carrying copied settings onto a photograph: the new state, and what was left
/// out.
struct AppliedCopiedSettings {
    /// @brief State with the copied settings' sections carried onto it.
    DevelopState state;

    /// @brief Negative settings after the copied settings: the copied settings' demosaic when
    /// ::arraw::CopySection::Demosaic was chosen and carried, the copied settings' lens corrections
    /// when
    /// ::arraw::CopySection::Lens was, else the photograph's own. The lens recorded is always the
    /// photograph's own: it is per shot, and the session records the target's match when it
    /// commits the paste (::arraw::EditSession::setLensDatabase). Always the target's own from the
    /// overload without a photograph.
    NegativeSettings negative{};

    /// @brief Chosen sections not carried in full, because some of their settings apply to
    /// only one of the two photographs; in enumeration order, each once.
    ///
    /// Today ::arraw::CopySection::WhiteBalance, ::arraw::CopySection::Demosaic and
    /// ::arraw::CopySection::Lens, between a RAW and a photograph that is not one. A front end
    /// tells the user: nothing was wrong, but something they chose did not arrive.
    std::vector<CopySection> skipped;

    friend bool operator==(const AppliedCopiedSettings&, const AppliedCopiedSettings&) = default;
};

/// @brief Carries chosen sections of copied settings onto a photograph's state.
///
/// The one function behind pasting settings and applying a preset
/// (looks-and-history plan, §3). Every ::arraw::SettingScope::CopiedSettings setting of
/// each chosen section is copied from @p copiedSettings through ::arraw::withValues, so
/// the rules of ::arraw::withValue apply as if each had been set by hand:
///
/// - **A section is replaced, not merged.** All of its copyable settings take the
///   copied settings' values, defaults included: copied settings with the tone curves flat
///   flattens the target's curves.
/// - **The photograph's own settings stay.** ::arraw::SettingScope::Photo
///   settings (the grain seed) are never copied, whatever the sections.
/// - **Grain turned on gets a seed.** When the copied settings' grain amount turns the
///   target's grain on and the target has no seed, one is drawn from
///   @p entropy (::arraw::chooseGrainSeed); a target that had a seed keeps it,
///   so its pattern does not change.
/// - **Settings that apply on one side only do not cross (ADR 008).** A
///   setting is copied only when it applies (::arraw::Applicability) both to
///   the photograph the copied settings came from and to @p photo. A chosen section that
///   loses a setting because it applies on one side and not the other is
///   listed in AppliedCopiedSettings::skipped, and the target keeps its own values of
///   what was not copied. Today this means the white balance does not cross
///   between a RAW and a photograph that is not one; between two that are
///   not RAWs it applies to neither, is not copied, and is not reported.
/// - **The white balance is carried as the copied settings' mode means it.** Copied settings in
///   As Shot gives As Shot, whatever it has left in its temperature and tint
///   (::arraw::withValueFrom). Between two RAWs, As Shot means each camera's
///   own reading, not the source's Kelvin.
///
/// A section given twice is applied once, and the order of @p sections does
/// not matter. An empty @p sections leaves the state as it was, with nothing skipped.
///
/// **Geometry.** Neither ::arraw::CopySection::RotateAndFlip nor
/// ::arraw::CopySection::Crop is in ::arraw::defaultCopySections: a frame
/// rarely suits another photograph, so they are carried only when chosen.
/// They are carried as follows.
///
/// - **Rotate & Flip** sets the copied settings' `rotation`, flips and `straighten`
///   through their setters, in that order. The target's own explicit crop is
///   carried by each: turned, mirrored, then shrunk about its centre as far as
///   the straighten requires. When Crop is chosen too, the copied settings' crop then
///   replaces it.
/// - **Crop: normalised, then fitted** (ADR 014, amended 2026-10-07). The
///   copied settings' ::arraw::UprightCropRect is normalised already: its edges are
///   fractions of the source's uncropped upright frame. The same fractions are
///   taken of the target's uncropped upright frame, as it stands once Rotate &
///   Flip (if chosen) is applied, with the aspect free; ::arraw::fittedCrop
///   then puts the rectangle inside the target's valid content, keeping it
///   exactly when it is inside, else shrinking it about its centre with its
///   proportions in that frame, or moving it. The copied settings' aspect is then set by
///   ::arraw::withAspect: Free keeps the fitted rectangle; a ratio keeps its
///   literal value, landscape or portrait as stored, and fits the largest crop
///   of that ratio inside the rectangle, about its centre; the Original aspect
///   resolves against the target's own frame. Copied settings with an automatic crop
///   give automatic framing with the copied settings' aspect. These are the setters'
///   rules for `cropRectangle` then `cropAspect` (::arraw::withValues); Crop
///   adds none of its own.
/// - **What that means for a free crop.** Between frames of different
///   proportions, a free crop's physical proportions follow the frame: a
///   square free crop on a 3:2 landscape is not square on a 2:3 portrait. A
///   locked ratio keeps them. ADR 014's earlier transfer rule (the crop's
///   centre and long-edge fraction, its physical aspect kept) needs the source
///   frame, which a CopiedSettings does not carry (review of plan step 1, U1, option a).
///
/// A crop the command line names wins over a preset's: `export --preset`
/// applies the preset first and the flags after (looks-and-history plan, §3).
///
/// **Errors.** Every section is checked before anything is applied, and the
/// result is a new state, so a throw leaves the caller's state as it was. The
/// copied settings' values are validated as ::arraw::withValue validates them, so settings
/// read from a damaged file is refused rather than pasted.
/// @param photo Photograph the state belongs to, as ::arraw::readImageMetadata describes it:
/// whether it is a RAW decides what crosses, and the geometry rules read its frame.
/// @param state State to carry the copied settings onto.
/// @param copiedSettings Settings to carry, and whether they came from a RAW.
/// @param sections Sections of @p copiedSettings to carry, in any order.
/// @param entropy Where a new grain seed's bits come from; empty for `std::random_device`.
/// @return @p state with the sections carried onto it, and the sections left out.
/// @throws std::invalid_argument naming the section if @p sections holds one not in
/// ::arraw::copyableSections, or ::arraw::CopySection::Demosaic or ::arraw::CopySection::Lens,
/// which need a photograph (use the overload below); as ::arraw::withValue if a value of @p
/// copiedSettings is not valid, or, with a geometry section chosen, if @p photo declares no size or
/// @p state's geometry is not valid for its frame.
[[nodiscard]] AppliedCopiedSettings withCopiedSettings(const ImageMetadata& photo,
                                                       DevelopState state,
                                                       const CopiedSettings& copiedSettings,
                                                       std::span<const CopySection> sections,
                                                       const GrainEntropy& entropy = {});

/// @brief Carries chosen sections of copied settings onto a photograph, its negative included.
///
/// As the overload over a state, applied to `photo.state()`, and also
/// ::arraw::CopySection::Demosaic, which replaces the photograph's demosaic by the copied settings'
/// (ADR 049), and ::arraw::CopySection::Lens, which replaces its lens corrections and leaves
/// the lens recorded for it alone (ADR 050). Between a RAW and a photograph that is not one each
/// is skipped and listed in ::arraw::AppliedCopiedSettings::skipped, as the white balance is;
/// between two that are not RAWs it applies to neither, is not carried, and is not reported. A
/// caller makes a single history step of the result (::arraw::EditSession::setState), and
/// re-decodes only when the negative differs from the one the photograph was decoded with.
/// @param photo Document to carry the copied settings onto.
/// @param copiedSettings Settings and negative to carry.
/// @param sections Sections of @p copiedSettings to carry, in any order.
/// @param entropy Where a new grain seed's bits come from; empty for `std::random_device`.
/// @return The state and negative to give @p photo, and the sections left out.
/// @throws std::invalid_argument as the overload over a state, except for Demosaic and Lens.
[[nodiscard]] AppliedCopiedSettings withCopiedSettings(const Photo& photo,
                                                       const CopiedSettings& copiedSettings,
                                                       std::span<const CopySection> sections,
                                                       const GrainEntropy& entropy = {});

} // namespace arraw
