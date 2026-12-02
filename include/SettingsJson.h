#pragma once

#include <DevelopSettings.h>
#include <DevelopState.h>
#include <Diagnostics.h>
#include <NegativeSettings.h>

#include <string>
#include <string_view>

namespace arraw {

/// @brief Newest version of the settings document this arraw reads and writes.
inline constexpr int settingsJsonVersion = 1;

/// @brief How much of a brush's strokes a local adjustments document holds.
enum class StrokeDetail {
    Points, ///< Every stroke with its points: what a document is read back from.
    Digest, ///< Only the count and the content hash: for keys, never read back.
};

/// @brief Writes settings as a JSON document.
///
/// The document is `{"arraw": 1, "settings": {...}}`, indented for people, and
/// holds every key of the descriptor table in table order. An unset optional
/// is written as `null`.
/// @param settings Settings to write.
/// @return The document.
/// @throws std::invalid_argument if @p settings fail ::arraw::validate.
[[nodiscard]] std::string settingsToJson(const DevelopSettings& settings);

/// @brief Applies the settings in a JSON document onto a base.
///
/// A key that is absent leaves the base alone; `null` unsets an optional
/// setting. Per-setting problems are warnings and leave that setting as it was:
/// an unknown key (::arraw::Notice::SettingUnknown), a value of the wrong shape
/// (::arraw::Notice::SettingMalformed), a number out of range, which is
/// clamped (::arraw::Notice::SettingClamped). A document of a newer version is
/// still read, with ::arraw::Notice::NewerSettingsVersion.
/// @param json The document.
/// @param base Settings the document's keys are applied onto.
/// @param log Where the warnings go.
/// @return The settings, valid whenever @p base was.
/// @throws std::invalid_argument if the text is not JSON, is not an object with
/// an integer `"arraw"` version of at least 1 and an object `"settings"`, or if
/// the result fails ::arraw::validate. A number too large for a double (`1e999`)
/// is not readable JSON, so it rejects the whole document rather than one setting.
/// A key repeated within an object keeps its last value, without a warning.
[[nodiscard]] DevelopSettings applySettingsJson(std::string_view json, DevelopSettings base,
                                                DiagnosticLog& log = discardedDiagnostics());

/// @brief Writes a whole develop state as a JSON document.
///
/// The settings document of ::arraw::settingsToJson plus one key (ADR 044):
/// `"localAdjustments": {"nextId": 4, "masks": [...]}`, which is always written, an
/// empty `masks` included, so that a written state applied onto any base gives that state back.
/// Each mask is `{"id", "type", "name", "enabled", "opacity", "invert", "geometry", "deltas"}`;
/// only non-zero deltas are written. A linear mask's geometry is `{"from": [x, y], "to": [x, y]}`,
/// a radial one's `{"centre": [x, y], "radius": [rx, ry], "angle": a, "feather": f}`, a brush's
/// `{"rasteriser": 1, "strokes": [{"radius", "hardness", "flow", "erase", "points": [[u, v],
/// ...]}]}`.
///
/// Then `"spots": {"nextId": 4, "spots": [...]}` (ADR 058), always written too, one spot a line:
/// `{"id", "mode", "destination": [u, v], "source": [u, v], "radius", "feather"}`, the mode being
/// `"clone"` or `"heal"`. ::arraw::settingsToJson never carries spots, and the document's version
/// stays 1: a reader ignores a top-level key it does not know.
/// @param state State to write.
/// @return The document.
/// @throws std::invalid_argument if @p state fails ::arraw::validate.
[[nodiscard]] std::string stateToJson(const DevelopState& state);

/// @brief Writes a state's local adjustments as the JSON object `stateToJson` holds under
/// `localAdjustments`, on one line.
///
/// What `info --json` lists, so that its geometry is spelled as the state document spells it.
/// @param state State whose list to write.
/// @param detail Whether a brush's strokes are written whole, or as `{"count": n, "hash": "..."}`
/// (the digest is for keys only, and is never read back).
/// @return The object, `{"nextId": n, "masks": [...]}`.
/// @throws std::invalid_argument if @p state fails ::arraw::validate.
[[nodiscard]] std::string localAdjustmentsToJson(const DevelopState& state,
                                                 StrokeDetail detail = StrokeDetail::Points);

/// @brief Writes a state's spots as the JSON object `stateToJson` holds under `spots`, on one line.
///
/// What a thumbnail key and, later, `info --json` list.
/// @param state State whose spots to write.
/// @return The object, `{"nextId": n, "spots": [...]}`.
/// @throws std::invalid_argument if @p state fails ::arraw::validate.
[[nodiscard]] std::string spotsToJson(const DevelopState& state);

/// @brief Writes a state's spots as `spotsToJson` does, with the id counter at its smallest.
///
/// The counter does not change the picture, so the smallest valid one (above every spot's id)
/// stands for it. What the thumbnail keys list.
/// @param state State whose spots to write; it has at least one.
/// @return The object, as `spotsToJson` gives it for the state with that counter.
/// @throws std::invalid_argument if the state fails ::arraw::validate.
[[nodiscard]] std::string spotsDigestJson(const DevelopState& state);

/// @brief Applies a state document onto a base.
///
/// The settings by ::arraw::applySettingsJson, with its warnings and errors. When
/// `localAdjustments` is present it replaces the base's list and counter whole; absent, they stay.
/// Per-mask problems are warnings and drop or repair that mask (see
/// ::arraw::readLocalAdjustments): an unknown type, a malformed entry, degenerate geometry, a
/// duplicate id (the later one) and every mask past 16 are dropped
/// (::arraw::Notice::LocalAdjustmentDropped), a brush with an unknown rasteriser among them;
/// a brush's unreadable or over-budget strokes are dropped and its numbers clamped
/// (::arraw::Notice::BrushStrokesTrimmed); an unknown field is ignored
/// (::arraw::Notice::LocalAdjustmentFieldIgnored); a number out of range is clamped
/// (::arraw::Notice::SettingClamped); the list has no version of its own, the document's
/// `"arraw"` governs it, and an earlier build's `"version"` in the list is ignored. The counter
/// is the stored one raised above every id kept. A `localAdjustments` that is not an object, or
/// whose `masks` is not a list, is reported (::arraw::Notice::SettingMalformed) and leaves the
/// base's list as it was.
///
/// `spots` is read the same way (ADR 058, see ::arraw::readSpots): present, it replaces the base's
/// spots and counter whole; absent, they stay. A spot with an unknown or missing mode, a missing
/// or bad id, a missing or non-finite number, a `destination` or `source` that is not a pair, a
/// duplicate id (the later one), or past the sixty-fourth is dropped
/// (::arraw::Notice::SpotDropped); an unknown field is ignored
/// (::arraw::Notice::SpotFieldIgnored); a position, radius or feather out of range is clamped
/// (::arraw::Notice::SettingClamped). Each list is read whatever the other held.
/// @param json The document.
/// @param base State the document is applied onto.
/// @param log Where the warnings go.
/// @return The state, valid whenever @p base was.
/// @throws std::invalid_argument as ::arraw::applySettingsJson.
[[nodiscard]] DevelopState applyStateJson(std::string_view json, DevelopState base,
                                          DiagnosticLog& log = discardedDiagnostics());

/// @brief Writes negative settings as a JSON object on one line.
///
/// The object that sits beside `"settings"` in the documents describing a photograph (ADR 049),
/// such as `{"demosaic": "vng"}`. It is not part of ::arraw::stateToJson. Lens corrections are
/// written as `"lens": {"distortion": true, "vignetting": 0, "lateralCa": false, "recorded":
/// {"maker": ..., "model": ..., "cropFactor": 1.6, "origin": "matched", "database": ...}}`, where
/// `"vignetting"` is the amount in percent of the profile (0 to 150), only
/// when something is on or recorded (`"recorded"` only when a lens is), so a negative without
/// lens corrections reads as it did before they existed.
/// @param negative Settings to write.
/// @return The object.
/// @throws std::invalid_argument if @p negative fails ::arraw::validate.
[[nodiscard]] std::string negativeToJson(const NegativeSettings& negative);

/// @brief Applies the negative settings in a JSON object onto a base.
///
/// A key that is absent leaves the base alone. An unknown key is skipped with
/// ::arraw::Notice::SettingUnknown, and a `demosaic` that is not one of
/// ::arraw::demosaicTokens (or not a string) with ::arraw::Notice::SettingMalformed, which
/// leaves the base's value. Likewise for the parts of `lens` (a switch that is not a boolean, a
/// recorded lens without a model or with a crop factor that is not positive, which leaves the
/// base's record; `"recorded": null` clears it). A vignetting amount outside 0 to 150 is clamped
/// with ::arraw::Notice::SettingClamped (key `lens.vignetting`), and `true` and `false` read as
/// 100 and 0.
/// @param json The object.
/// @param base Settings the object's keys are applied onto.
/// @param log Where the warnings go.
/// @return The settings.
/// @throws std::invalid_argument if the text is not a JSON object.
[[nodiscard]] NegativeSettings applyNegativeJson(std::string_view json, NegativeSettings base,
                                                 DiagnosticLog& log = discardedDiagnostics());

} // namespace arraw
