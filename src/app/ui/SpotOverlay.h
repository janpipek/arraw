#pragma once

#include "SpotEditing.h"

#include <CropGeometry.h>
#include <DevelopState.h>
#include <DevelopedFrame.h>
#include <LensCorrection.h>
#include <Spots.h>

#include <QPointF>
#include <QWidget>

#include <memory>
#include <optional>

class QEvent;
class QFocusEvent;
class QKeyEvent;
class QMouseEvent;
class QPaintEvent;
class QPainter;
class QWheelEvent;

namespace arraw::app {

class PhotoView;

/// @brief The spot mode: the spots' circles and handles over the photograph (ADR 058, section 7).
///
/// A transparent child of PhotoView that covers it and is shown in the spot mode only. It paints
/// every spot as a destination circle, a source circle and a link, and maps the mouse and keys to
/// edits. The geometry is SpotEditing's; this widget holds no edit itself. It reports in the
/// protocol of the develop panel (ADR 022): editStarted, a stateEdited for every change, then
/// editFinished, or editCancelled when the gesture is lost.
///
/// Mouse: a click on the picture away from every spot places one with the current style and
/// selects it; a press on a spot's dot or circle selects the spot and drags that part (one
/// edit); a drag on empty picture pans the view, and a click beside the picture clears the
/// selection. A middle drag, Alt with a left drag and a left drag while Space is held pan, and
/// the wheel always zooms: all of those are left to the photo view beneath. While the marks are
/// hidden a press only shows them again.
///
/// Keys: Esc cancels a gesture, else deselects the spot, else asks to leave the mode; O shows or
/// hides the marks; Delete and Backspace delete the selected spot; Space held turns a drag into a
/// pan. While the marks are hidden, Delete, Backspace and the radius steps only show them again.
///
/// A gesture is cancelled when the pointer is lost: the window being deactivated, the overlay
/// hidden or losing the focus, and a move without the button held, all count as lost.
class SpotOverlay : public QWidget {
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(SpotOverlay)
public:
    /// @brief Makes the overlay over a photo view; hidden until the view shows it.
    /// @param view The view it covers and whose transform it maps through.
    explicit SpotOverlay(PhotoView* view);

    /// @brief Shows the state of the photograph and where its corrected frame lies.
    ///
    /// Not an edit: a gesture in progress carries on from the state it began with.
    /// @param state State to draw the spots of; also the base of the next edit.
    /// @param source Shape of the full photograph; nothing without one, when the overlay
    /// draws and takes nothing.
    void setScene(const DevelopState& state, const std::optional<SourceShape>& source);

    /// @brief Shows the lens corrections of the render the overlay lies over.
    /// @param lens Corrections as resolved for the render; an empty one for none.
    void setLens(const LensCorrection& lens);

    /// @brief Shows which spot is selected, without emitting any signal.
    void setSelection(std::optional<SpotId> id);

    /// @brief Gives the selected spot.
    [[nodiscard]] std::optional<SpotId> selection() const noexcept {
        return selection_;
    }

    /// @brief Sets the radius, feather and mode of the next spot placed.
    void setStyle(const SpotStyle& style);

    /// @brief Gives the style of the next spot placed.
    [[nodiscard]] const SpotStyle& style() const noexcept {
        return style_;
    }

    /// @brief Shows or hides the spots' marks, without emitting any signal.
    void setMarksShown(bool shown);

    /// @brief Tells whether the marks are shown.
    [[nodiscard]] bool marksShown() const noexcept {
        return marksShown_;
    }

    /// @brief Tells whether a gesture is under way, a pan included.
    [[nodiscard]] bool isDragging() const noexcept {
        return gesture_ != Gesture::None;
    }

    /// @brief Stops tracking a gesture without reporting anything.
    ///
    /// For when the owner is about to end the edit itself, such as an undo during a drag.
    void abandonDrag();

    /// @brief Cancels a gesture under way, emitting editCancelled for an edit.
    /// @return Whether there was one.
    bool cancelGesture();

    /// @brief Does what Esc does: cancels the gesture, else deselects the spot, else asks to
    /// leave.
    void escape();

    /// @brief Shows or hides the marks, as the O key does, emitting marksToggled.
    void toggleMarks();

    /// @brief Deletes the selected spot as one edit, if there is one.
    ///
    /// With the marks hidden it shows them instead and edits nothing.
    void deleteSelected();

    /// @brief Gives the selected spot another radius by a number of steps, as one edit.
    /// @param steps Steps of ::arraw::app::steppedSpotRadius; negative to shrink.
    /// With the marks hidden it shows them instead and edits nothing.
    /// @return Whether anything changed; false at a limit, with nothing emitted.
    bool resizeSelected(int steps);

    /// @brief Gives the pointer's mapping from the corrected frame to the widget.
    /// @return Nothing without a photograph.
    [[nodiscard]] std::optional<MaskViewMapping> mapping() const;

signals:
    /// @brief Announces that an edit begins.
    void editStarted();

    /// @brief Announces the state an edit has reached.
    /// @param state Base state with the gesture's result.
    void stateEdited(const arraw::DevelopState& state);

    /// @brief Announces that the edit is over.
    void editFinished();

    /// @brief Announces that the gesture was lost and the edit is to be dropped.
    void editCancelled();

    /// @brief Announces a spot the user chose, or none by a click beside the picture.
    void spotSelected(std::optional<arraw::SpotId> id);

    /// @brief Announces that the marks were shown or hidden by the O key or by a press.
    void marksToggled(bool shown);

    /// @brief Asks the window to leave the spot mode (Esc with nothing to cancel or deselect).
    void leaveRequested();

    /// @brief Announces that a click could not place a spot because the list is full.
    /// @param message The words for the status line.
    void refused(const QString& message);

protected:
    bool event(QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void keyReleaseEvent(QKeyEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;

private:
    /// @brief Kinds of gesture.
    enum class Gesture { None, Handle, Pan };

    /// @brief Reports the dragged spot's result for a pointer position.
    void continueGesture(QPointF pointer);

    /// @brief Makes the cursor suit what is under the pointer.
    void updateCursor(QPointF pointer);

    /// @brief Paints one spot.
    void paintSpot(QPainter& painter, const Spot& spot, const MaskViewMapping& mapping,
                   bool selected) const;

    /// Photo view this covers.
    PhotoView* view_;
    /// State the spots are drawn from; also the base of the next edit.
    DevelopState state_;
    /// Shape of the full photograph; nothing without one.
    std::optional<SourceShape> source_;
    /// Corrected frame in the developed one, for the state's geometry; nothing without a source.
    std::optional<DevelopedFrameMap> frame_;
    /// Lens corrections of the render shown; null for none.
    std::shared_ptr<const LensCorrection> lens_;
    /// Selected spot, if any.
    std::optional<SpotId> selection_;
    /// Style of the next spot placed.
    SpotStyle style_;
    /// Whether the marks are drawn and take presses.
    bool marksShown_ = true;
    /// Whether Space is held, which turns a drag into a pan.
    bool spaceHeld_ = false;

    /// Gesture under way.
    Gesture gesture_ = Gesture::None;
    /// State when the gesture began: what each result is built from.
    DevelopState baseline_;
    /// Spot as it was at the press.
    Spot atPress_;
    /// Part of the spot the drag moves.
    SpotHandle handle_ = SpotHandle::None;
    /// Pointer position at the press.
    QPointF press_;
    /// Latest pointer position.
    QPointF last_;
    /// Pointer position the last result was worked out for.
    std::optional<QPointF> lastReported_;
    /// Whether the pointer has moved since the press.
    bool moved_ = false;
};

} // namespace arraw::app
