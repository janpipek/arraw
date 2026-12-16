#include "HistoryModel.h"

#include "MaskPresentation.h"
#include "SettingPresentation.h"
#include "SpotPresentation.h"

#include <BaseLooks.h>
#include <LocalAdjustmentEdits.h>
#include <SpotEdits.h>

#include <QCoreApplication>
#include <QVariant>

#include <algorithm>
#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace arraw::app {

namespace {

/// @brief Counts the changes of a list of masks, a reorder as one.
std::size_t changeCount(const LocalChange& local) {
    return local.added.size() + local.removed.size() + local.changed.size() +
           (local.reordered ? 1 : 0);
}

/// @brief Counts the changes of a list of spots, a reorder as one.
std::size_t changeCount(const SpotListChange& spots) {
    return spots.added.size() + spots.removed.size() + spots.changed.size() +
           (spots.reordered ? 1 : 0);
}

/// Words an ordinary edit of exactly one setting.
QString wordSingle(std::string_view key, const DevelopState& after) {
    const FieldDescriptor& descriptor = *findDescriptor(key);
    SettingPresentation const* presentation = nullptr;
    try {
        presentation = &presentationOf(key);
    } catch (const std::out_of_range&) {
        return groupDisplayName(descriptor.group);
    }
    const std::optional<double> value = displayedValue(descriptor, after);
    if (key == "baseLook") {
        // A choice, worded with the look's name: "Base look: Standard".
        const std::string& token = after.settings.tone.baseLook.token;
        const auto look = std::ranges::find(baseLooks(), token, &BaseLookInfo::id);
        return presentation->label + QStringLiteral(": ") +
               (look == baseLooks().end()
                    ? QString::fromStdString(token)
                    : QString::fromUtf8(look->name.data(),
                                        static_cast<qsizetype>(look->name.size())));
    }
    if (!descriptor.range || !value) {
        return presentation->label;
    }
    QString number = QString::number(*value, 'f', presentation->decimals);
    if (descriptor.range->minimum < 0.0 && *value > 0.0) {
        number.prepend('+');
    }
    return QStringLiteral("%1 %2%3").arg(presentation->label, number, presentation->unit);
}

/// Words one changed delta of a mask: the control's name and the value it now has.
QString wordDelta(const LocalDescriptor& descriptor, float value) {
    const SettingPresentation& presentation = localPresentationOf(descriptor.key);
    QString number = QString::number(value, 'f', presentation.decimals);
    if (value > 0.0F) {
        number.prepend('+');
    }
    return QStringLiteral("%1 %2%3").arg(presentation.label, number, presentation.unit);
}

/// Words an ordinary edit that changed the lens corrections or the lens recorded for them.
///
/// One switch is named with where it went; several are a count of corrections, and a record alone
/// names the lens.
QString wordLens(const NegativeSettings& after, const std::vector<std::string_view>& keys) {
    const auto tr = [](const char* text) {
        return QCoreApplication::translate("arraw::app::HistoryModel", text);
    };
    struct Switch {
        std::string_view key;
        bool now;
        const char* on;
        const char* off;
    };
    const std::array switches{Switch{"lensDistortion", after.lens.distortion, "Lens: distortion on",
                                     "Lens: distortion off"},
                              Switch{"lensLateralCa", after.lens.lateralCa,
                                     "Lens: chromatic aberration on",
                                     "Lens: chromatic aberration off"}};
    const auto named = [&keys](std::string_view key) {
        return std::ranges::find(keys, key) != keys.end();
    };
    const float amount = after.lens.vignettingAmount;
    const QString vignetting = amount > 0.0F
                                   ? tr("Lens: vignetting %1%").arg(QString::number(amount, 'f', 0))
                                   : tr("Lens: vignetting off");
    std::vector<QString> changed;
    for (const Switch& one : switches) {
        if (named(one.key)) {
            changed.push_back(tr(one.now ? one.on : one.off));
        }
    }
    if (named("lensVignetting")) {
        changed.push_back(vignetting);
    }
    if (changed.size() == 1) {
        return changed.front();
    }
    if (changed.size() > 1) {
        return tr("Lens corrections");
    }
    if (after.lens.lens) {
        return QStringLiteral("%1: %2").arg(tr("Lens"),
                                            QString::fromStdString(after.lens.lens->model));
    }
    return tr("Lens: automatic");
}

/// Words an ordinary edit that changed masks and no setting.
QString wordLocal(const DevelopState& before, const DevelopState& after, const LocalChange& local) {
    const auto tr = [](const char* text) {
        return QCoreApplication::translate("arraw::app::HistoryModel", text);
    };
    const std::size_t total = local.added.size() + local.removed.size() + local.changed.size() +
                              (local.reordered ? 1 : 0);
    if (total > 1) {
        return QCoreApplication::translate("arraw::app::HistoryModel", "%n mask changes", nullptr,
                                           static_cast<int>(total));
    }
    if (!local.added.empty()) {
        return tr("Add %1").arg(maskDisplayName(after, local.added.front()));
    }
    if (!local.removed.empty()) {
        return tr("Remove %1").arg(maskDisplayName(before, local.removed.front()));
    }
    if (local.reordered) {
        return tr("Reorder Masks");
    }
    const MaskChange& change = local.changed.front();
    const QString label = maskDisplayName(after, change.id);
    const LocalAdjustment& now = *findLocalAdjustment(after, change.id);
    const int aspects = (change.name ? 1 : 0) + (change.enabled ? 1 : 0) +
                        (change.opacity ? 1 : 0) + (change.invert ? 1 : 0) +
                        (change.shape ? 1 : 0) + (change.strokes ? 1 : 0) +
                        (change.deltas.empty() ? 0 : 1);
    if (aspects == 1) {
        if (change.deltas.size() == 1) {
            const LocalDescriptor& descriptor = *findLocalDescriptor(change.deltas.front());
            return QStringLiteral("%1: %2").arg(
                label, wordDelta(descriptor, now.deltas.*descriptor.member));
        }
        if (!change.deltas.empty()) {
            return QStringLiteral("%1: %2").arg(
                label,
                QCoreApplication::translate("arraw::app::HistoryModel", "%n settings", nullptr,
                                            static_cast<int>(change.deltas.size())));
        }
        if (change.name) {
            return tr("Rename %1").arg(label);
        }
        if (change.enabled) {
            return (now.enabled ? tr("Enable %1") : tr("Disable %1")).arg(label);
        }
        if (change.invert) {
            return tr("Invert %1").arg(label);
        }
        if (change.opacity) {
            return QStringLiteral("%1: %2 %3%")
                .arg(label, tr("Opacity"), QString::number(qRound(now.opacity * 100.0F)));
        }
        if (change.strokes) {
            return tr("Paint %1").arg(label);
        }
        return tr("Move %1").arg(label);
    }
    return tr("Edit %1").arg(label);
}

/// Words an ordinary edit that changed spots and no setting.
QString wordSpots(const DevelopState& before, const DevelopState& after,
                  const SpotListChange& spots) {
    const auto tr = [](const char* text) {
        return QCoreApplication::translate("arraw::app::HistoryModel", text);
    };
    const std::size_t total = changeCount(spots);
    if (total > 1) {
        return QCoreApplication::translate("arraw::app::HistoryModel", "%n spot changes", nullptr,
                                           static_cast<int>(total));
    }
    if (!spots.added.empty()) {
        return tr("Add %1").arg(spotDisplayName(after, spots.added.front()));
    }
    if (!spots.removed.empty()) {
        return tr("Remove %1").arg(spotDisplayName(before, spots.removed.front()));
    }
    if (spots.reordered) {
        return tr("Reorder Spots");
    }
    const SpotChange& change = spots.changed.front();
    const QString label = spotDisplayName(after, change.id);
    const Spot& now = *findSpot(after, change.id);
    const bool moved = change.destination || change.source;
    if (change.radius && !change.feather && !change.mode) {
        // The source may have moved too: a resize pulls it inside the frame.
        return tr("Resize %1").arg(label);
    }
    if (moved && !change.radius && !change.feather && !change.mode) {
        return tr("Move %1").arg(label);
    }
    if (change.feather && !moved && !change.radius && !change.mode) {
        return QStringLiteral("%1: %2 %3%")
            .arg(label, tr("Feather"), QString::number(qRound(now.feather * 100.0F)));
    }
    if (change.mode && !moved && !change.radius && !change.feather) {
        return QStringLiteral("%1: %2").arg(label, spotModeDisplayName(now.mode));
    }
    return tr("Edit %1").arg(label);
}

} // namespace

QString wordEdit(const HistoryStep& before, const HistoryStep& after) {
    const auto tr = [](const char* text) {
        return QCoreApplication::translate("arraw::app::HistoryModel", text);
    };
    const ChangeDescription change = describeChange(before, after);
    if (!change.negative.empty()) {
        // A step that changed the negative alone is named for it; anything more is a count.
        const std::size_t masks = changeCount(change.local);
        const std::size_t spots = changeCount(change.spots);
        const std::size_t total = change.negative.size() + change.keys.size() + masks + spots;
        if (total == 1 && change.negative.front() == "demosaic") {
            return QStringLiteral("%1: %2").arg(tr("Demosaic"),
                                                demosaicDisplayName(after.negative.demosaic));
        }
        // A correction turned on records its lens in the same step, which is still one change.
        const bool lensOnly = change.keys.empty() && masks == 0 && spots == 0 &&
                              std::ranges::all_of(change.negative, [](std::string_view key) {
                                  return key != "demosaic";
                              });
        if (lensOnly) {
            return wordLens(after.negative, change.negative);
        }
        return QCoreApplication::translate("arraw::app::HistoryModel", "%n changes", nullptr,
                                           static_cast<int>(total));
    }
    if (!change.local.empty() || !change.spots.empty()) {
        if (change.keys.empty() && change.spots.empty()) {
            return wordLocal(before.state, after.state, change.local);
        }
        if (change.keys.empty() && change.local.empty()) {
            return wordSpots(before.state, after.state, change.spots);
        }
        // Settings, masks and spots at once: nothing to name but how many.
        return QCoreApplication::translate("arraw::app::HistoryModel", "%n changes", nullptr,
                                           static_cast<int>(change.keys.size() +
                                                            changeCount(change.local) +
                                                            changeCount(change.spots)));
    }
    if (change.keys.size() == 1) {
        return wordSingle(change.keys.front(), after.state);
    }
    if (change.group) {
        return groupDisplayName(*change.group);
    }
    if (change.keys.empty()) {
        return tr("Edit");
    }
    // Several groups: the plural form needs the count.
    return QCoreApplication::translate("arraw::app::HistoryModel", "%n settings", nullptr,
                                       static_cast<int>(change.keys.size()));
}

HistoryModel::HistoryModel(QObject* parent) : QAbstractListModel(parent) {}

void HistoryModel::setHistory(const std::vector<HistoryStep>& history, std::size_t position,
                              const DevelopState& saved, const NegativeSettings& savedNegative,
                              std::optional<SnapshotId> savedBase) {
    beginResetModel();
    history_ = history;
    position_ = position;
    saved_ = saved;
    savedNegative_ = savedNegative;
    savedBase_ = savedBase;
    endResetModel();
}

void HistoryModel::clear() {
    beginResetModel();
    history_.clear();
    position_ = 0;
    saved_.reset();
    endResetModel();
}

int HistoryModel::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : static_cast<int>(history_.size());
}

QVariant HistoryModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= rowCount()) {
        return {};
    }
    const std::size_t step = indexOfRow(index.row());
    switch (role) {
    case Qt::DisplayRole:
        return textOf(step);
    case CurrentRole:
        return step == position_;
    case RedoableRole:
        return step > position_;
    case SavedRole:
        return saved_ && history_[step].state == *saved_ &&
               history_[step].negative == savedNegative_ &&
               history_[step].baseSnapshot == savedBase_;
    default:
        return {};
    }
}

int HistoryModel::rowOfIndex(std::size_t index) const noexcept {
    return static_cast<int>(history_.size() - 1 - index);
}

std::size_t HistoryModel::indexOfRow(int row) const noexcept {
    return history_.size() - 1 - static_cast<std::size_t>(row);
}

QString HistoryModel::textOf(std::size_t index) const {
    const HistoryStep& step = history_[index];
    const auto tr = [](const char* text) {
        return QCoreApplication::translate("arraw::app::HistoryModel", text);
    };
    switch (step.origin) {
    case EditOrigin::Opened:
        return tr("Opened");
    case EditOrigin::Paste:
        return tr("Paste Settings");
    case EditOrigin::Preset:
        return tr("Preset: %1").arg(QString::fromStdString(step.detail));
    case EditOrigin::Reset: {
        if (step.detail == resetAllDetail) {
            return tr("Reset All");
        }
        const ChangeDescription change =
            index == 0 ? ChangeDescription{}
                       : describeChange(history_[index - 1].state, step.state);
        if (change.group) {
            return QCoreApplication::translate("arraw::app::HistoryModel", "Reset %1")
                .arg(groupDisplayName(*change.group));
        }
        return tr("Reset");
    }
    case EditOrigin::Crop:
        return tr("Crop");
    case EditOrigin::Restore:
        return tr("Restore snapshot: %1").arg(QString::fromStdString(step.detail));
    case EditOrigin::Edit:
        break;
    }
    if (index == 0) {
        return tr("Edit");
    }
    return wordEdit(history_[index - 1], step);
}

} // namespace arraw::app
