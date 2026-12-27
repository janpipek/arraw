#pragma once

#include <Edits.h>

#include <QSettings>
#include <QString>

#include <cstddef>
#include <span>
#include <vector>

namespace arraw::app {

/// @brief CopiedSettings held for pasting, with the sections its copy chose.
struct SettingsClipboard {
    /// @brief Settings taken from the copied photograph, and whether it was a RAW.
    CopiedSettings copiedSettings;

    /// @brief Sections chosen when copying, in enumeration order.
    std::vector<CopySection> sections;
};

/// @brief Gives the name a copy section is shown under, in the words of the develop panel's groups.
/// @param section Section to name.
/// @return The translated label.
[[nodiscard]] QString copySectionLabel(CopySection section);

/// @brief Reads the sections the copy dialog had checked last time.
///
/// A missing key gives ::arraw::defaultCopySections; an empty stored list is
/// kept as "none checked". Unknown names and sections that cannot be copied
/// are dropped. A selection stored before ::arraw::CopySection::Demosaic (or
/// ::arraw::CopySection::Lens) existed gets it added, once, which is also written back: without it
/// the first copy after an update would leave the section out whatever the default says
/// (ADR 049, ADR 050).
/// @param store Settings to read.
/// @return The sections, in enumeration order, each once.
[[nodiscard]] std::vector<CopySection> restoreCopySections(QSettings& store);

/// @brief Stores the sections the copy dialog had checked, by their stable names.
/// @param sections Sections to remember.
/// @param store Settings to write.
void saveCopySections(std::span<const CopySection> sections, QSettings& store);

/// @brief Words the sections a paste could not carry.
/// @param skipped Sections ::arraw::AppliedCopiedSettings::skipped lists.
/// @return A translated sentence, or an empty string when nothing was skipped.
[[nodiscard]] QString skippedMessage(std::span<const CopySection> skipped);

/// @brief Counts of one paste onto several shots, for its summary.
struct PasteTally {
    /// @brief Shots the paste was asked for, the open one included.
    std::size_t total = 0;

    /// @brief Shots whose settings changed.
    std::size_t pasted = 0;

    /// @brief Shots that had the settings already.
    std::size_t unchanged = 0;

    /// @brief Shots that could not be read or written.
    std::size_t failed = 0;

    /// @brief Shots that left out a chosen section.
    std::size_t partial = 0;

    /// @brief Sections left out on some shot, in enumeration order, once each.
    std::vector<CopySection> skipped;

    /// @brief File name of the open photograph when it was pasted onto, else empty.
    QString openName;
};

/// @brief Words the summary of a paste onto several shots, in one line.
/// @param tally What the paste did.
/// @return The translated summary.
[[nodiscard]] QString pasteSummary(const PasteTally& tally);

/// @brief Words the summary of a deletion of settings from several shots, in one line.
/// @param tally What the deletion did: `pasted` counts the shots whose settings were deleted,
/// `unchanged` those that had none.
/// @return The translated summary.
[[nodiscard]] QString deletionSummary(const PasteTally& tally);

} // namespace arraw::app
