#include "SpotOverlay.h"

#include "PhotoView.h"
#include "ViewTransform.h"

#include <SpotEdits.h>

#include <QCoreApplication>
#include <QCursor>
#include <QEvent>
#include <QFocusEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QPen>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <exception>

namespace arraw::app {

namespace {

/// Alpha of the link and of the source circle of a spot that is not selected.
constexpr int dimAlpha = 160;

/// Alpha of the destination circle and of the dots of a spot that is not selected.
constexpr int brightAlpha = 220;

/// Width of the link, in logical pixels.
constexpr double linkWidth = 1.0;

/// Width of the destination circle, in logical pixels.
constexpr double destinationWidth = 1.5;

/// Width of the source circle, in logical pixels.
constexpr double sourceWidth = 1.2;

/// Largest radius of a handle's dot, in logical pixels.
constexpr double dotRadiusMax = 5.0;

/// Smallest radius of a handle's dot, in logical pixels.
constexpr double dotRadiusMin = 2.5;

/// Share of a spot's radius a dot takes, so that a dot never fills a small disc.
constexpr double dotRadiusShare = 0.4;

/// Extra width of the dark rim under the selected spot's strokes, in logical pixels.
constexpr double rimExtra = 2.0;

/// Alpha of the dark rim under the selected spot's strokes.
constexpr int rimAlpha = 170;

/// Alpha of the dark rim of a dot of the selected spot.
constexpr int dotRimAlpha = 200;

/// Alpha of the feather ring of the selected spot.
constexpr int featherAlpha = 200;

QColor white(int alpha) {
    return {255, 255, 255, alpha};
}

/// @brief Strokes an ellipse or a line white, over a dark rim if @p rimmed.
void stroke(QPainter& painter, const QPointF& from, const QPointF& to, double radius, double width,
            Qt::PenStyle style, int alpha, bool rimmed, bool line) {
    const auto draw = [&] {
        if (line) {
            painter.drawLine(from, to);
        } else {
            painter.drawEllipse(from, radius, radius);
        }
    };
    painter.setBrush(Qt::NoBrush);
    if (rimmed) {
        painter.setPen(QPen(QColor(20, 20, 20, rimAlpha), width + rimExtra));
        draw();
    }
    QPen pen(white(alpha), width);
    pen.setStyle(style);
    painter.setPen(pen);
    draw();
}

/// @brief Tells whether a key is one the mode claims.
bool claimedKey(int key) {
    return key == Qt::Key_Escape || key == Qt::Key_O || key == Qt::Key_Delete ||
           key == Qt::Key_Backspace || key == Qt::Key_Space;
}

} // namespace

SpotOverlay::SpotOverlay(PhotoView* view) : QWidget(view), view_(view) {
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setAttribute(Qt::WA_NoSystemBackground);
    setAccessibleName(tr("Spots"));
    setAccessibleDescription(
        tr("Click on the photograph to remove a spot; drag a circle or its dot to move it. Esc "
           "cancels, O hides the circles, Delete removes the selected spot."));
    connect(view_, &PhotoView::transformChanged, this, [this] { update(); });
    hide();
}

void SpotOverlay::setScene(const DevelopState& state, const std::optional<SourceShape>& source) {
    state_ = state;
    source_ = source;
    frame_.reset();
    if (source_) {
        try {
            frame_.emplace(*source_, state_.settings.geometry);
        } catch (const std::exception&) {
            // A geometry the renderer will report on: nothing to place a spot in.
        }
    }
    selection_ = reconciledSpotSelection(state_, selection_);
    update();
}

void SpotOverlay::setLens(const LensCorrection& lens) {
    if ((lens_ == nullptr && !lens.active()) || (lens_ != nullptr && *lens_ == lens)) {
        return;
    }
    lens_ = lens.active() ? std::make_shared<const LensCorrection>(lens) : nullptr;
    update();
}

void SpotOverlay::setSelection(std::optional<SpotId> id) {
    const std::optional<SpotId> reconciled = reconciledSpotSelection(state_, id);
    if (reconciled == selection_) {
        return;
    }
    selection_ = reconciled;
    update();
}

void SpotOverlay::setStyle(const SpotStyle& style) {
    style_ = style;
}

void SpotOverlay::setMarksShown(bool shown) {
    marksShown_ = shown;
    update();
    updateCursor(mapFromGlobal(QCursor::pos()));
}

std::optional<MaskViewMapping> SpotOverlay::mapping() const {
    if (!frame_) {
        return std::nullopt;
    }
    return MaskViewMapping(*frame_, view_->transform(), view_->devicePixelRatioF(), lens_);
}

void SpotOverlay::abandonDrag() {
    gesture_ = Gesture::None;
}

bool SpotOverlay::cancelGesture() {
    if (gesture_ == Gesture::None) {
        return false;
    }
    const bool edit = gesture_ == Gesture::Handle;
    gesture_ = Gesture::None;
    if (edit) {
        emit editCancelled();
    }
    update();
    return true;
}

void SpotOverlay::escape() {
    if (cancelGesture()) {
        return;
    }
    if (selection_) {
        emit spotSelected(std::nullopt);
        return;
    }
    emit leaveRequested();
}

void SpotOverlay::toggleMarks() {
    setMarksShown(!marksShown_);
    emit marksToggled(marksShown_);
}

void SpotOverlay::deleteSelected() {
    if (!selection_ || gesture_ != Gesture::None) {
        return;
    }
    if (!marksShown_) {
        // No one edits what they cannot see: the press only shows the marks.
        toggleMarks();
        return;
    }
    DevelopState next;
    try {
        next = withSpotRemoved(state_, *selection_);
    } catch (const std::exception&) {
        return;
    }
    emit editStarted();
    emit stateEdited(next);
    emit editFinished();
}

bool SpotOverlay::resizeSelected(int steps) {
    if (!selection_ || gesture_ != Gesture::None) {
        return false;
    }
    if (!marksShown_) {
        // No one edits what they cannot see: the press only shows the marks.
        toggleMarks();
        return false;
    }
    const std::optional<MaskViewMapping> map = mapping();
    const Spot* spot = findSpot(state_, *selection_);
    if (!map || spot == nullptr) {
        return false;
    }
    DevelopState state;
    try {
        const Spot next = resizedSpot(*spot, steppedSpotRadius(spot->radius, steps), *map);
        if (next == *spot) {
            return false;
        }
        state = withSpotReplaced(state_, next);
    } catch (const std::exception&) {
        return false;
    }
    emit editStarted();
    emit stateEdited(state);
    emit editFinished();
    return true;
}

bool SpotOverlay::event(QEvent* event) {
    switch (event->type()) {
    case QEvent::ShortcutOverride: {
        // Claimed while the mode is on, so that no window shortcut or focused button takes them
        // first. The bracket keys and Q stay window shortcuts.
        auto* key = static_cast<QKeyEvent*>(event);
        const auto modifiers = key->modifiers() & ~Qt::KeypadModifier;
        if (modifiers == Qt::NoModifier && claimedKey(key->key())) {
            event->accept();
            return true;
        }
        break;
    }
    case QEvent::WindowDeactivate:
    case QEvent::Hide:
        // The pointer may never report its release.
        cancelGesture();
        spaceHeld_ = false;
        break;
    default:
        break;
    }
    return QWidget::event(event);
}

void SpotOverlay::focusOutEvent(QFocusEvent* event) {
    QWidget::focusOutEvent(event);
    spaceHeld_ = false;
    cancelGesture();
}

void SpotOverlay::wheelEvent(QWheelEvent* event) {
    // The view beneath zooms about the cursor; mid-gesture the mapping must hold still.
    if (gesture_ == Gesture::None) {
        QWheelEvent forwarded(event->position() + QPointF(pos()), event->globalPosition(),
                              event->pixelDelta(), event->angleDelta(), event->buttons(),
                              event->modifiers(), event->phase(), event->inverted(),
                              event->source());
        QCoreApplication::sendEvent(view_, &forwarded);
    }
    event->accept();
}

void SpotOverlay::mousePressEvent(QMouseEvent* event) {
    const std::optional<MaskViewMapping> map = mapping();
    // A middle drag, Alt with a left drag and Space with a left drag pan: the view beneath's.
    if (!map || event->button() != Qt::LeftButton || spaceHeld_ ||
        (event->modifiers() & Qt::AltModifier)) {
        event->ignore();
        return;
    }
    event->accept();
    if (gesture_ != Gesture::None) {
        return;
    }
    if (!marksShown_) {
        // Never edit what cannot be seen: the press only shows the marks again.
        setMarksShown(true);
        emit marksToggled(true);
        return;
    }
    const QPointF at = event->position();
    press_ = last_ = at;
    moved_ = false;
    lastReported_.reset();
    baseline_ = state_;
    if (const std::optional<SpotHit> hit = spotAt(state_, *map, at, selection_)) {
        atPress_ = *findSpot(state_, hit->spot);
        handle_ = hit->handle;
        gesture_ = Gesture::Handle;
        if (selection_ != hit->spot) {
            selection_ = hit->spot;
            update();
            emit spotSelected(hit->spot);
        }
        emit editStarted();
        return;
    }
    gesture_ = Gesture::Pan;
    setCursor(Qt::ClosedHandCursor);
}

void SpotOverlay::continueGesture(QPointF pointer) {
    const std::optional<MaskViewMapping> map = mapping();
    if (!map) {
        cancelGesture();
        return;
    }
    DevelopState next;
    try {
        next = withSpotReplaced(baseline_, draggedSpot(atPress_, handle_, press_, pointer, *map));
    } catch (const std::exception&) {
        // The clamps of SpotEditing should make this impossible; a lost gesture is the safe end.
        cancelGesture();
        return;
    }
    lastReported_ = pointer;
    emit stateEdited(next);
}

void SpotOverlay::mouseMoveEvent(QMouseEvent* event) {
    const QPointF at = event->position();
    if (gesture_ == Gesture::None) {
        updateCursor(at);
        event->ignore();
        return;
    }
    if (!(event->buttons() & Qt::LeftButton)) {
        // The release went elsewhere: the gesture is lost.
        cancelGesture();
        event->accept();
        return;
    }
    event->accept();
    if (std::hypot(at.x() - press_.x(), at.y() - press_.y()) > maskClickDistance) {
        moved_ = true;
    }
    if (gesture_ == Gesture::Pan) {
        view_->panBy(at - last_);
        last_ = at;
        return;
    }
    last_ = at;
    continueGesture(at);
}

void SpotOverlay::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton || gesture_ == Gesture::None) {
        event->ignore();
        return;
    }
    event->accept();
    const QPointF at = event->position();
    if (gesture_ == Gesture::Pan) {
        const bool click = !moved_;
        gesture_ = Gesture::None;
        updateCursor(at);
        const std::optional<MaskViewMapping> map = mapping();
        if (!click || !map) {
            return;
        }
        const std::optional<Spot> spot = placedSpot(press_, *map, style_);
        if (!spot) {
            // Beside the picture.
            if (selection_) {
                emit spotSelected(std::nullopt);
            }
            return;
        }
        if (!canAddSpot(baseline_)) {
            emit refused(tr("A photograph holds at most %1 spots.").arg(maximumSpots));
            return;
        }
        DevelopState next;
        try {
            next = withSpotAdded(baseline_, *spot);
        } catch (const std::exception&) {
            return;
        }
        const SpotId id = baseline_.nextSpotId;
        emit editStarted();
        emit stateEdited(next);
        emit editFinished();
        // After the finish, so that the window's state holds the spot when it is selected.
        emit spotSelected(id);
        return;
    }
    if (lastReported_ && *lastReported_ != at) {
        continueGesture(at);
        if (gesture_ == Gesture::None) {
            return; // Lost while working out the last result.
        }
    }
    gesture_ = Gesture::None;
    emit editFinished();
    updateCursor(at);
}

void SpotOverlay::keyPressEvent(QKeyEvent* event) {
    if (event->modifiers() & ~Qt::KeypadModifier) {
        QWidget::keyPressEvent(event);
        return;
    }
    switch (event->key()) {
    case Qt::Key_Escape:
        escape();
        break;
    case Qt::Key_O:
        toggleMarks();
        break;
    case Qt::Key_Delete:
    case Qt::Key_Backspace:
        deleteSelected();
        break;
    case Qt::Key_Space:
        if (!event->isAutoRepeat()) {
            spaceHeld_ = true;
            updateCursor(mapFromGlobal(QCursor::pos()));
        }
        break;
    default:
        QWidget::keyPressEvent(event);
        return;
    }
    event->accept();
}

void SpotOverlay::keyReleaseEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Space && !event->isAutoRepeat()) {
        spaceHeld_ = false;
        updateCursor(mapFromGlobal(QCursor::pos()));
        event->accept();
        return;
    }
    QWidget::keyReleaseEvent(event);
}

void SpotOverlay::updateCursor(QPointF pointer) {
    if (gesture_ == Gesture::Pan) {
        setCursor(Qt::ClosedHandCursor);
        return;
    }
    if (gesture_ != Gesture::None) {
        return;
    }
    if (spaceHeld_) {
        setCursor(Qt::OpenHandCursor);
        return;
    }
    if (!marksShown_) {
        setCursor(Qt::ArrowCursor);
        return;
    }
    const std::optional<MaskViewMapping> map = mapping();
    if (map && spotAt(state_, *map, pointer, selection_)) {
        setCursor(Qt::SizeAllCursor);
        return;
    }
    if (map && placedSpot(pointer, *map, style_) && canAddSpot(state_)) {
        setCursor(Qt::CrossCursor);
        return;
    }
    setCursor(Qt::OpenHandCursor);
}

void SpotOverlay::paintSpot(QPainter& painter, const Spot& spot, const MaskViewMapping& map,
                            bool selected) const {
    const SpotMarks m = spotMarks(spot, map);
    const int linkAlpha = selected ? 255 : dimAlpha;
    const int destinationAlpha = selected ? 255 : brightAlpha;
    stroke(painter, m.destination, m.source, 0.0, linkWidth, Qt::DashLine, linkAlpha, selected,
           true);
    stroke(painter, m.destination, {}, m.radius, destinationWidth, Qt::SolidLine, destinationAlpha,
           selected, false);
    stroke(painter, m.source, {}, m.radius, sourceWidth, Qt::DashLine, linkAlpha, selected, false);
    if (selected && m.inner >= 1.0 && m.inner < m.radius - 0.5) {
        QPen ring(white(featherAlpha), 1.0);
        ring.setStyle(Qt::DotLine);
        painter.setPen(ring);
        painter.setBrush(Qt::NoBrush);
        painter.drawEllipse(m.destination, m.inner, m.inner);
    }
    const double dot = std::min(dotRadiusMax, std::max(dotRadiusMin, dotRadiusShare * m.radius));
    painter.setPen(selected ? QPen(QColor(20, 20, 20, dotRimAlpha), 1.5)
                            : QPen(QColor(0, 0, 0, 180), 1.0));
    painter.setBrush(white(selected ? 255 : brightAlpha));
    painter.drawEllipse(m.destination, dot, dot);
    painter.drawEllipse(m.source, dot, dot);
}

void SpotOverlay::paintEvent(QPaintEvent* /*event*/) {
    const std::optional<MaskViewMapping> map = mapping();
    if (!map || !marksShown_) {
        return;
    }
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    // Not clipped to the picture: a source may lie outside the crop (ADR 058).
    for (const Spot& spot : state_.spots) {
        if (spot.id != selection_) {
            paintSpot(painter, spot, *map, false);
        }
    }
    if (const Spot* selected = selection_ ? findSpot(state_, *selection_) : nullptr) {
        paintSpot(painter, *selected, *map, true);
    }
}

} // namespace arraw::app
