#include "PhotoView.h"

#include "ClippingMask.h"
#include "CropOverlay.h"
#include "MaskOverlay.h"
#include "SpotOverlay.h"

#include <QCursor>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QPalette>
#include <QResizeEvent>
#include <QWheelEvent>

#include <cmath>

namespace arraw::app {

namespace {

/// Zoom factor of one wheel notch.
constexpr double wheelStep = 1.15;

/// Angle a wheel notch reports, in eighths of a degree.
constexpr double notchAngle = 120.0;

} // namespace

PhotoView::PhotoView(QWidget* parent) : QWidget(parent) {
    // The view takes the room the window gives it; the image must not decide
    // the window's minimum size, or the photograph could never be fitted smaller.
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    setMinimumSize(1, 1);
    // Takes the focus when the panel gives it back, and no key of its own: the arrow keys
    // reach the window's actions, which step between photographs.
    setFocusPolicy(Qt::ClickFocus);
    setAutoFillBackground(false);
    setMouseTracking(true);
    crop_ = new CropOverlay(this);
    crop_->hide();
    mask_ = new MaskOverlay(this);
    mask_->hide();
    spot_ = new SpotOverlay(this);
    spot_->hide();
    updateCursor();
}

void PhotoView::showOverlay(QWidget* shown) {
    // The view takes the focus before an overlay hides: hiding the focused widget would pass
    // the focus on to the next one in the chain, such as a spin box of the panel, which would
    // then take the keys meant for the window (C, M, Ctrl+Z).
    for (QWidget* hidden : {static_cast<QWidget*>(crop_), static_cast<QWidget*>(mask_),
                            static_cast<QWidget*>(spot_)}) {
        if (hidden == shown || hidden->isHidden()) {
            continue;
        }
        const bool focused = hidden->hasFocus();
        setFocusProxy(nullptr);
        if (focused) {
            setFocus();
        }
        hidden->hide();
    }
    shown->setGeometry(rect());
    shown->show();
    shown->raise();
    // Whatever gives the view the focus back, such as Enter in a spin box, gives it to
    // the overlay, which claims the mode's keys (ADR 040).
    setFocusProxy(shown);
    shown->setFocus();
}

void PhotoView::setCropMode(bool cropping) {
    if (cropping == isCropMode()) {
        return;
    }
    crop_->setGeometry(rect());
    if (cropping) {
        showOverlay(crop_);
        return;
    }
    const bool focused = crop_->hasFocus();
    setFocusProxy(nullptr);
    if (focused) {
        setFocus();
    }
    crop_->hide();
    // The overlay owned the pointer; read what is under it now, if it is over the view.
    const QPoint at = mapFromGlobal(QCursor::pos());
    pointer_ = rect().contains(at) ? std::optional<QPointF>(at) : std::nullopt;
    refreshPointerColour();
}

void PhotoView::setMaskMode(bool masking) {
    if (masking == isMaskMode()) {
        return;
    }
    mask_->setGeometry(rect());
    if (masking) {
        showOverlay(mask_);
        return;
    }
    const bool focused = mask_->hasFocus();
    setFocusProxy(nullptr);
    if (focused) {
        setFocus();
    }
    mask_->hide();
}

bool PhotoView::isMaskMode() const {
    return !mask_->isHidden();
}

void PhotoView::setSpotMode(bool spotting) {
    if (spotting == isSpotMode()) {
        return;
    }
    spot_->setGeometry(rect());
    if (spotting) {
        showOverlay(spot_);
        return;
    }
    const bool focused = spot_->hasFocus();
    setFocusProxy(nullptr);
    if (focused) {
        setFocus();
    }
    spot_->hide();
}

bool PhotoView::isSpotMode() const {
    return !spot_->isHidden();
}

void PhotoView::panBy(QPointF delta) {
    if (frame_.isEmpty()) {
        return;
    }
    adopt(transform().panned(delta * devicePixelRatioF()), fit_, true);
}

QImage PhotoView::wholeFrameImage() const {
    constexpr double tolerance = 1e-3;
    const bool whole = !image_.isNull() && imageRegion_.left() <= tolerance &&
                       imageRegion_.top() <= tolerance && imageRegion_.right() >= 1.0 - tolerance &&
                       imageRegion_.bottom() >= 1.0 - tolerance;
    return whole ? image_ : background_;
}

bool PhotoView::isCropMode() const {
    return !crop_->isHidden();
}

QSize PhotoView::devicePixels() const {
    return (size() * devicePixelRatioF()).expandedTo({1, 1});
}

ViewTransform PhotoView::transform() const {
    const QSizeF frame(frame_);
    const QSizeF view(devicePixels());
    return fit_ ? ViewTransform::fitted(frame, view) : ViewTransform(frame, view, zoom_, centre_);
}

double PhotoView::zoom() const {
    return transform().zoom();
}

void PhotoView::adopt(const ViewTransform& next, bool fit, bool user) {
    const bool zoomMoved = fit != fit_ || next.zoom() != zoom_;
    const bool moved = zoomMoved || next.centre() != centre_;
    fit_ = fit;
    zoom_ = next.zoom();
    centre_ = next.centre();
    if (moved) {
        update();
        emit transformChanged();
        refreshPointerColour();
    }
    if (zoomMoved) {
        emit zoomChanged();
    }
    if (moved && user) {
        emit viewChanged();
    }
}

void PhotoView::setFrameSize(QSize frame) {
    if (frame == frame_) {
        return;
    }
    frame_ = frame;
    adopt(transform(), fit_, false);
    updateCursor();
    emit transformChanged();
}

void PhotoView::setStandIn(const QImage& standIn) {
    standIn_ = standIn;
    update();
}

void PhotoView::setImage(const QImage& image, const QRectF& region, const QImage& background) {
    standIn_ = {};
    background_ = background;
    image_ = image;
    imageRegion_ = region;
    updateCursor();
    update();
    refreshPointerColour();
}

void PhotoView::setBackground(const QImage& background) {
    background_ = background;
    update();
    refreshPointerColour();
}

void PhotoView::setClippingShown(bool shadows, bool highlights) {
    if (shadows == clipShadows_ && highlights == clipHighlights_) {
        return;
    }
    clipShadows_ = shadows;
    clipHighlights_ = highlights;
    if (!shadows && !highlights) {
        imageMask_ = {};
    }
    update();
}

const QImage& PhotoView::maskOf(const QImage& picture, CachedMask& cache) const {
    if (cache.key != picture.cacheKey() || cache.shadows != clipShadows_ ||
        cache.highlights != clipHighlights_) {
        cache = {picture.cacheKey(), clipShadows_, clipHighlights_,
                 clippingMask(picture, clipShadows_, clipHighlights_)};
    }
    return cache.mask;
}

void PhotoView::resetView() {
    image_ = {};
    background_ = {};
    standIn_ = {};
    update();
    adopt(ViewTransform::fitted(QSizeF(frame_), QSizeF(devicePixels())), true, false);
    emit transformChanged();
}

void PhotoView::setPicking(bool picking) {
    picking_ = picking;
    updateCursor();
}

void PhotoView::zoomToFit() {
    adopt(ViewTransform::fitted(QSizeF(frame_), QSizeF(devicePixels())), true, true);
}

void PhotoView::zoomTo(double zoom) {
    const ViewTransform current = transform();
    const QPointF middle(current.view().width() / 2.0, current.view().height() / 2.0);
    const ViewTransform next = current.zoomedAbout(zoom, middle);
    adopt(next, next.isFit(), true);
}

void PhotoView::zoomBy(double factor) {
    zoomTo(transform().zoom() * factor);
}

void PhotoView::paintEvent(QPaintEvent* /*event*/) {
    QPainter painter(this);
    painter.fillRect(rect(), palette().color(QPalette::Window));
    if (frame_.isEmpty()) {
        return;
    }
    const ViewTransform t = transform();
    const double ratio = devicePixelRatioF();
    if (image_.isNull() || imageRegion_.isEmpty()) {
        if (!standIn_.isNull()) {
            // Fitted inside the frame with its own shape, which the caller keeps close to it.
            const QRectF frame(t.viewFromFrame({0.0, 0.0}) / ratio,
                               t.viewFromFrame({1.0, 1.0}) / ratio);
            QSizeF fitted = QSizeF(standIn_.size()).scaled(frame.size(), Qt::KeepAspectRatio);
            QRectF target(QPointF(), fitted);
            target.moveCenter(frame.center());
            painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
            painter.drawImage(target, standIn_);
        }
        return;
    }
    const QPointF topLeft = t.viewFromFrame(imageRegion_.topLeft());
    const QPointF bottomRight = t.viewFromFrame(imageRegion_.bottomRight());
    // Whole device pixels at the edges: at 1:1 the render then lands on the
    // screen's pixels, and is not resampled by a fraction of one.
    const QRectF target(
        QPointF(std::round(topLeft.x()) / ratio, std::round(topLeft.y()) / ratio),
        QPointF(std::round(bottomRight.x()) / ratio, std::round(bottomRight.y()) / ratio));
    // Past 1:1 the pixels of the photograph are shown as they are.
    painter.setRenderHint(QPainter::SmoothPixmapTransform, t.zoom() <= 1.0);
    if (!background_.isNull()) {
        painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
        painter.drawImage(
            QRectF(t.viewFromFrame({0.0, 0.0}) / ratio, t.viewFromFrame({1.0, 1.0}) / ratio),
            background_);
        painter.setRenderHint(QPainter::SmoothPixmapTransform, t.zoom() <= 1.0);
    }
    painter.drawImage(target, image_);
    if ((clipShadows_ || clipHighlights_) && !isCropMode()) {
        // Only the render's mask, over the render and through the same rectangle, so every mark
        // belongs to the pixel beneath it. The fallback is never masked: it is a reduced and
        // possibly older picture, and its marks would not belong to the render over it, nor, at
        // its own edges, to the picture it shows then (ADR 055, section 5). Never smoothed.
        painter.setRenderHint(QPainter::SmoothPixmapTransform, false);
        painter.drawImage(target, maskOf(image_, imageMask_));
    }
}

void PhotoView::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    crop_->setGeometry(rect());
    mask_->setGeometry(rect());
    spot_->setGeometry(rect());
    // Fitting follows the size; a zoom is kept, with the centre clamped anew.
    adopt(transform(), fit_, false);
    emit transformChanged();
}

void PhotoView::wheelEvent(QWheelEvent* event) {
    const double steps = event->angleDelta().y() / notchAngle;
    if (steps == 0.0 || frame_.isEmpty()) {
        event->ignore();
        return;
    }
    const ViewTransform current = transform();
    const ViewTransform next = current.zoomedAbout(current.zoom() * std::pow(wheelStep, steps),
                                                   event->position() * devicePixelRatioF());
    adopt(next, next.isFit(), true);
    event->accept();
}

void PhotoView::mousePressEvent(QMouseEvent* event) {
    const bool panButton = event->button() == Qt::MiddleButton ||
                           (event->button() == Qt::LeftButton &&
                            (!picking_ || (event->modifiers() & Qt::AltModifier)));
    if (event->button() == Qt::LeftButton && picking_ && !panButton) {
        const QPointF point = transform().frameFromView(event->position() * devicePixelRatioF());
        if (!frame_.isEmpty() && point.x() >= 0.0 && point.x() <= 1.0 && point.y() >= 0.0 &&
            point.y() <= 1.0) {
            emit picked(point);
        }
        event->accept();
        return;
    }
    if (panButton && !frame_.isEmpty()) {
        dragging_ = true;
        lastPosition_ = event->position();
        updateCursor();
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void PhotoView::refreshPointerColour() {
    if (pointer_ && !isCropMode()) {
        emit pointerColourChanged(colourAt(*pointer_));
    }
}

std::optional<QRgb> PhotoView::colourAt(QPointF position) const {
    if (frame_.isEmpty()) {
        return std::nullopt;
    }
    const QPointF point = transform().frameFromView(position * devicePixelRatioF());
    if (point.x() < 0.0 || point.x() >= 1.0 || point.y() < 0.0 || point.y() >= 1.0) {
        return std::nullopt;
    }
    const auto sample = [](const QImage& image, QPointF fraction) -> std::optional<QRgb> {
        const int x = static_cast<int>(fraction.x() * image.width());
        const int y = static_cast<int>(fraction.y() * image.height());
        if (image.isNull() || x < 0 || y < 0 || x >= image.width() || y >= image.height()) {
            return std::nullopt;
        }
        return image.pixel(x, y);
    };
    if (!image_.isNull() && imageRegion_.contains(point)) {
        const QPointF inRender((point.x() - imageRegion_.left()) / imageRegion_.width(),
                               (point.y() - imageRegion_.top()) / imageRegion_.height());
        return sample(image_, inRender);
    }
    return sample(background_, point);
}

void PhotoView::leaveEvent(QEvent* event) {
    QWidget::leaveEvent(event);
    pointer_.reset();
    emit pointerColourChanged(std::nullopt);
}

void PhotoView::mouseMoveEvent(QMouseEvent* event) {
    pointer_ = event->position();
    emit pointerColourChanged(colourAt(event->position()));
    if (!dragging_) {
        QWidget::mouseMoveEvent(event);
        return;
    }
    const QPointF delta = (event->position() - lastPosition_) * devicePixelRatioF();
    lastPosition_ = event->position();
    const ViewTransform next = transform().panned(delta);
    adopt(next, fit_, true);
    event->accept();
}

void PhotoView::mouseReleaseEvent(QMouseEvent* event) {
    if (dragging_ && (event->button() == Qt::LeftButton || event->button() == Qt::MiddleButton)) {
        dragging_ = false;
        updateCursor();
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

void PhotoView::updateCursor() {
    if (dragging_) {
        setCursor(Qt::ClosedHandCursor);
    } else if (picking_) {
        setCursor(Qt::CrossCursor);
    } else if (!frame_.isEmpty()) {
        setCursor(Qt::OpenHandCursor);
    } else {
        unsetCursor();
    }
}

} // namespace arraw::app
