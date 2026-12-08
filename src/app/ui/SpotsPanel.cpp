#include "SpotsPanel.h"

#include "RowList.h"
#include "SettingSlider.h"
#include "SpotPresentation.h"
#include "SpotsModel.h"

#include <SpotEdits.h>

#include <QButtonGroup>
#include <QHBoxLayout>
#include <QItemSelectionModel>
#include <QLabel>
#include <QListView>
#include <QPalette>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <exception>

namespace arraw::app {

namespace {

/// Rows of the list kept before the tab itself scrolls.
constexpr int minimumListRows = 2;

/// @brief Makes a compact button for a row of several: as wide as its text, sharing the row.
QToolButton* compactButton(const QString& text, const QString& toolTip, const char* name,
                           QWidget* parent) {
    auto* button = new QToolButton(parent);
    button->setText(text);
    button->setObjectName(name);
    button->setToolTip(toolTip);
    button->setToolButtonStyle(Qt::ToolButtonTextOnly);
    button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    // Reached by Tab, but a click leaves the focus on the photograph, which claims the mode's
    // keys.
    button->setFocusPolicy(Qt::TabFocus);
    return button;
}

} // namespace

SpotsPanel::SpotsPanel(QWidget* parent) : QGroupBox(tr("Spots"), parent) {
    setObjectName("spotsPanel");
    auto* layout = new QVBoxLayout(this);

    clone_ = compactButton(tr("Clone"), tr("Copies the source as it is."), "spotClone", this);
    heal_ = compactButton(tr("Heal"),
                          tr("Copies the source's texture, matched to the tone around the spot."),
                          "spotHeal", this);
    overlay_ = compactButton(tr("Overlay"), tr("Shows the spots' circles on the photograph (O)."),
                             "spotOverlay", this);
    for (QToolButton* button : {clone_, heal_, overlay_}) {
        button->setCheckable(true);
    }
    overlay_->setChecked(true);
    auto* modes = new QButtonGroup(this);
    modes->setExclusive(true);
    modes->addButton(clone_);
    modes->addButton(heal_);
    auto* modeRow = new QHBoxLayout;
    modeRow->setSpacing(2);
    modeRow->addWidget(clone_, 1);
    modeRow->addWidget(heal_, 1);
    modeRow->addWidget(overlay_, 1);
    layout->addLayout(modeRow);

    model_ = new SpotsModel(this);
    list_ = new RowList(minimumListRows, false, this);
    list_->setObjectName("spotList");
    list_->setModel(model_);
    list_->setSelectionMode(QAbstractItemView::SingleSelection);
    list_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    list_->setFocusPolicy(Qt::StrongFocus);
    list_->setToolTip(
        tr("Spots are applied in this order; a later one may copy an earlier one's patch."));
    layout->addWidget(list_);

    remove_ =
        compactButton(tr("Delete"), tr("Removes the selected spot (Delete)."), "spotDelete", this);
    count_ = new QLabel(this);
    count_->setObjectName("spotCount");
    auto* actions = new QHBoxLayout;
    actions->setSpacing(2);
    actions->addWidget(remove_, 1);
    actions->addWidget(count_);
    layout->addLayout(actions);

    radius_ = new SettingSlider("spot.radius", spotRadiusRange(),
                                static_cast<double>(defaultSpotRadius) * 100.0,
                                spotRadiusPresentation(), this);
    feather_ = new SettingSlider("spot.feather", spotFeatherRange(),
                                 static_cast<double>(defaultSpotFeather) * 100.0,
                                 spotFeatherPresentation(), this);
    layout->addWidget(radius_);
    layout->addWidget(feather_);

    hint_ = new QLabel(this);
    hint_->setObjectName("spotHint");
    hint_->setWordWrap(true);
    hint_->setForegroundRole(QPalette::PlaceholderText);
    layout->addWidget(hint_);
    // Spare height goes below everything, not between the widgets.
    layout->addStretch(1);

    for (SettingSlider* row : {radius_, feather_}) {
        connect(row, &SettingSlider::editStarted, this, [this, row] {
            // One edit at a time: another row's pending edit ends before this one begins.
            finishOtherEdits(row);
            if (selected_ && findSpot(shown_, *selected_) != nullptr) {
                editSpot_ = *findSpot(shown_, *selected_);
                editing_ = true;
                emit editStarted();
            } else {
                editing_ = false;
            }
        });
        connect(row, &SettingSlider::editFinished, this, [this] {
            if (editing_) {
                editing_ = false;
                emit editFinished();
            }
        });
        connect(row, &SettingSlider::focusReleased, this, &SpotsPanel::focusReleased);
    }
    connect(radius_, &SettingSlider::valueEdited, this, [this](double value) {
        const auto radius = static_cast<float>(value / 100.0);
        if (editing_) {
            if (!selected_ || findSpot(shown_, *selected_) == nullptr) {
                return;
            }
            try {
                Spot spot = resizer_ ? resizer_(editSpot_, radius) : editSpot_;
                spot.radius = radius;
                emit stateEdited(withSpotReplaced(shown_, spot));
            } catch (const std::exception&) {
                return;
            }
        }
        SpotStyle style = style_;
        style.radius = radius;
        changeStyle(style);
    });
    connect(feather_, &SettingSlider::valueEdited, this, [this](double value) {
        const auto feather = static_cast<float>(value / 100.0);
        if (editing_) {
            if (!selected_ || findSpot(shown_, *selected_) == nullptr) {
                return;
            }
            try {
                Spot spot = editSpot_;
                spot.feather = feather;
                emit stateEdited(withSpotReplaced(shown_, spot));
            } catch (const std::exception&) {
                return;
            }
        }
        SpotStyle style = style_;
        style.feather = feather;
        changeStyle(style);
    });

    const auto chooseMode = [this](SpotMode mode) {
        const Spot* spot = selected_ ? findSpot(shown_, *selected_) : nullptr;
        if (spot != nullptr && spot->mode != mode) {
            Spot changed = *spot;
            changed.mode = mode;
            applyWhole(withSpotReplaced(shown_, changed));
        }
        SpotStyle style = style_;
        style.mode = mode;
        changeStyle(style);
        emit focusReleased();
    };
    connect(clone_, &QToolButton::clicked, this, [chooseMode] { chooseMode(SpotMode::Clone); });
    connect(heal_, &QToolButton::clicked, this, [chooseMode] { chooseMode(SpotMode::Heal); });
    connect(overlay_, &QToolButton::clicked, this, [this](bool checked) {
        emit marksToggled(checked);
        emit focusReleased();
    });
    connect(remove_, &QToolButton::clicked, this, [this] {
        if (selected_ && findSpot(shown_, *selected_) != nullptr) {
            applyWhole(withSpotRemoved(shown_, *selected_));
        }
    });

    const auto selectRow = [this](const QModelIndex& index) {
        if (showing_) {
            return;
        }
        const auto id = model_->idAt(index.isValid() ? index.row() : -1);
        if (!id) {
            return;
        }
        if (id != selected_) {
            selected_ = id;
            showSelected();
        }
        emit spotSelected(id);
    };
    connect(list_, &QListView::clicked, this, [this, selectRow](const QModelIndex& index) {
        selectRow(index);
        // A click asks to work on the photograph; the keys leave the focus where it is.
        emit spotClicked();
    });
    connect(list_, &QListView::activated, this, selectRow);
    connect(list_->selectionModel(), &QItemSelectionModel::currentChanged, this,
            [selectRow](const QModelIndex& current) { selectRow(current); });

    showState(DevelopState{});
}

void SpotsPanel::changeStyle(const SpotStyle& style) {
    style_ = style;
    emit styleChanged(style_);
}

void SpotsPanel::finishOtherEdits(const SettingSlider* keep) {
    for (SettingSlider* row : findChildren<SettingSlider*>()) {
        if (row != keep) {
            row->finishPendingEdit();
        }
    }
}

void SpotsPanel::finishPendingEdit() {
    finishOtherEdits(nullptr);
}

void SpotsPanel::applyWhole(const DevelopState& next) {
    if (next == shown_) {
        return;
    }
    finishPendingEdit();
    emit editStarted();
    emit stateEdited(next);
    emit editFinished();
}

int SpotsPanel::heightForWidth(int width) const {
    // The scroll area makes its widget at least this tall. The least height, not the preferred
    // one, lets the list shrink before the tab scrolls.
    if (!layout()->hasHeightForWidth()) {
        return QGroupBox::heightForWidth(width);
    }
    return layout()->totalMinimumHeightForWidth(width);
}

void SpotsPanel::showState(const DevelopState& state) {
    shown_ = state;
    showing_ = true;
    model_->setState(state);
    if (selected_ && findSpot(state, *selected_) == nullptr) {
        selected_.reset();
    }
    showSelected();
    showing_ = false;
}

void SpotsPanel::setSelectedSpot(std::optional<SpotId> id) {
    selected_ = id && findSpot(shown_, *id) != nullptr ? id : std::nullopt;
    showing_ = true;
    showSelected();
    showing_ = false;
}

void SpotsPanel::setStyle(const SpotStyle& style) {
    style_ = style;
    const bool was = showing_;
    showing_ = true;
    showSelected();
    showing_ = was;
}

void SpotsPanel::showSelected() {
    const bool was = showing_;
    showing_ = true;
    const Spot* spot = selected_ ? findSpot(shown_, *selected_) : nullptr;
    const int row = spot != nullptr ? model_->rowOf(spot->id) : -1;
    if (row >= 0) {
        list_->setCurrentIndex(model_->index(row));
    } else {
        list_->selectionModel()->clear();
        list_->setCurrentIndex({});
    }
    const float radius = spot != nullptr ? spot->radius : style_.radius;
    const float feather = spot != nullptr ? spot->feather : style_.feather;
    const SpotMode mode = spot != nullptr ? spot->mode : style_.mode;
    radius_->setValue(static_cast<double>(radius) * 100.0);
    feather_->setValue(static_cast<double>(feather) * 100.0);
    {
        const QSignalBlocker cloneBlocker(clone_);
        const QSignalBlocker healBlocker(heal_);
        clone_->setChecked(mode == SpotMode::Clone);
        heal_->setChecked(mode == SpotMode::Heal);
    }
    remove_->setEnabled(spot != nullptr);
    count_->setText(tr("%1 of %2").arg(model_->rowCount()).arg(maximumSpots));
    hint_->setText(canAddSpot(shown_)
                       ? tr("Click a spot of dust on the photograph to remove it; drag a circle "
                            "or its dot to move it.")
                       : tr("A photograph holds at most %1 spots.").arg(maximumSpots));
    showing_ = was;
}

void SpotsPanel::setMarksShown(bool shown) {
    const QSignalBlocker blocker(overlay_);
    overlay_->setChecked(shown);
}

void SpotsPanel::setResizer(SpotResizer resizer) {
    resizer_ = std::move(resizer);
}

int SpotsPanel::labelWidthHint() const {
    int width = 0;
    for (const SettingSlider* row : findChildren<SettingSlider*>()) {
        width = std::max(width, row->labelWidthHint());
    }
    return width;
}

void SpotsPanel::setLabelWidth(int width) {
    for (SettingSlider* row : findChildren<SettingSlider*>()) {
        row->setLabelWidth(width);
    }
}

} // namespace arraw::app
