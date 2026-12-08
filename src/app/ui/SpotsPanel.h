#pragma once

#include "SpotEditing.h"

#include <DevelopState.h>
#include <Spots.h>

#include <QGroupBox>

#include <functional>
#include <optional>

class QButtonGroup;
class QLabel;
class QListView;
class QToolButton;

namespace arraw::app {

class SettingSlider;
class SpotsModel;

/// @brief Function that gives a spot another radius, keeping its source inside the frame.
using SpotResizer = std::function<Spot(const Spot& spot, float radius)>;

/// @brief The Spots group of the develop panel: the list of spots and the controls of the
/// selected one (ADR 058, section 7).
///
/// Holds no authoritative state: whoever owns the state shows it with showState() and receives
/// each edit as a new state, in the develop panel's protocol (ADR 022). A slider drag or a run of
/// keyboard changes is one edit; a mode change and a deletion are one complete edit each. The
/// mode and the two sliders edit the selected spot; with none selected they set the style of the
/// next spot, which is view state, not an edit. Selection, the style and the overlay flag are the
/// window's: the panel reports what the user chose and shows what it is told, without emitting.
class SpotsPanel : public QGroupBox {
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(SpotsPanel)
public:
    /// @brief Builds the group, empty.
    /// @param parent Owning widget.
    explicit SpotsPanel(QWidget* parent = nullptr);

    /// @brief Gives the least height the group needs at a width, its list at its shortest.
    [[nodiscard]] int heightForWidth(int width) const override;

    /// @brief Shows a state without emitting any signal.
    ///
    /// Keeps the selection while its spot is still in the list and clears it otherwise.
    /// @param state State to show; also the base of the next edit.
    void showState(const DevelopState& state);

    /// @brief Shows which spot is selected, without emitting any signal.
    /// @param id Spot to show the values of; nothing for none.
    void setSelectedSpot(std::optional<SpotId> id);

    /// @brief Gives the spot whose values are shown.
    [[nodiscard]] std::optional<SpotId> selectedSpot() const noexcept {
        return selected_;
    }

    /// @brief Shows the style of the next spot, without emitting any signal.
    ///
    /// The controls show it while no spot is selected.
    void setStyle(const SpotStyle& style);

    /// @brief Gives the style of the next spot.
    [[nodiscard]] const SpotStyle& style() const noexcept {
        return style_;
    }

    /// @brief Shows whether the marks are on, without emitting any signal.
    void setMarksShown(bool shown);

    /// @brief Sets the function that works out a spot's resize; null for the radius as it is.
    void setResizer(SpotResizer resizer);

    /// @brief Gives the width the labels of the rows need.
    [[nodiscard]] int labelWidthHint() const;

    /// @brief Sets the width of the label column, so that the rows line up with the panel's.
    void setLabelWidth(int width);

    /// @brief Ends any row's edit that is still waiting for its changes to pause.
    void finishPendingEdit();

signals:
    /// @brief Announces that an edit begins.
    void editStarted();

    /// @brief Announces the state an edit has reached.
    /// @param state Last shown state with the edit made.
    void stateEdited(const arraw::DevelopState& state);

    /// @brief Announces that the edit is over.
    void editFinished();

    /// @brief Announces a spot the user chose in the list.
    void spotSelected(std::optional<arraw::SpotId> id);

    /// @brief Announces that the user clicked a spot in the list, as opposed to moving in it by
    /// the keyboard.
    void spotClicked();

    /// @brief Announces that the style of the next spot changed by the user's hand.
    void styleChanged(const arraw::app::SpotStyle& style);

    /// @brief Announces that the user toggled the Overlay button.
    void marksToggled(bool shown);

    /// @brief Asks for the keyboard focus to go back to the photograph.
    void focusReleased();

private:
    /// @brief Reports a state as one complete edit.
    void applyWhole(const DevelopState& next);

    /// @brief Shows the selected spot's values, or the style's, and the buttons' states.
    void showSelected();

    /// @brief Ends every pending row edit but one row's.
    void finishOtherEdits(const SettingSlider* keep);

    /// @brief Reports a new style, as the user's hand made it.
    void changeStyle(const SpotStyle& style);

    /// State the panel shows.
    DevelopState shown_;
    /// Selected spot, if any.
    std::optional<SpotId> selected_;
    /// Style of the next spot placed.
    SpotStyle style_;
    /// Function that gives a spot another radius, as the overlay does.
    SpotResizer resizer_;
    /// Selected spot as it was when the row's edit began.
    Spot editSpot_;
    /// Whether the row's edit under way edits the selected spot.
    bool editing_ = false;

    /// List's model.
    SpotsModel* model_ = nullptr;
    /// List of the spots.
    QListView* list_ = nullptr;
    /// Hint shown with an empty list.
    QLabel* hint_ = nullptr;
    /// Count of spots against the limit.
    QLabel* count_ = nullptr;
    /// Button of the Clone mode.
    QToolButton* clone_ = nullptr;
    /// Button of the Heal mode.
    QToolButton* heal_ = nullptr;
    /// Button that shows or hides the marks.
    QToolButton* overlay_ = nullptr;
    /// Button that deletes the selected spot.
    QToolButton* remove_ = nullptr;
    /// Slider of the radius.
    SettingSlider* radius_ = nullptr;
    /// Slider of the feather.
    SettingSlider* feather_ = nullptr;
    /// Whether the list's selection is being set by the panel, not the user.
    bool showing_ = false;
};

} // namespace arraw::app
