#include "SpotEditing.h"
#include "ui/PhotoView.h"
#include "ui/SpotOverlay.h"

#include <DevelopState.h>
#include <SpotEdits.h>
#include <Spots.h>

#include <QCoreApplication>
#include <QEvent>
#include <QFocusEvent>
#include <QImage>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QTest>
#include <QWheelEvent>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>

using namespace arraw;
using namespace arraw::app;
using Catch::Approx;

/// The spot mode's mouse and keys over the photo view, and the edits they report (ADR 058).

namespace {

constexpr ImageSize photoSize{600, 400};

/// An overlay over a photo view that fits a 600 by 400 photograph at one to one, wired to a state
/// as the window wires it.
struct Fixture {
    PhotoView view;
    SpotOverlay& overlay;
    DevelopState state;
    int started = 0;
    int updates = 0;
    int finished = 0;
    int cancelled = 0;
    int leaves = 0;
    std::vector<std::optional<SpotId>> selections;
    std::vector<bool> toggles;
    std::vector<QString> refusals;

    Fixture() : overlay(view.spotOverlay()) {
        view.resize(600, 400);
        view.setFrameSize({600, 400});
        view.resetView();
        view.setSpotMode(true);
        QObject::connect(&overlay, &SpotOverlay::editStarted, [this] { ++started; });
        QObject::connect(&overlay, &SpotOverlay::stateEdited, [this](const DevelopState& next) {
            ++updates;
            state = next;
            show();
        });
        QObject::connect(&overlay, &SpotOverlay::editFinished, [this] { ++finished; });
        QObject::connect(&overlay, &SpotOverlay::editCancelled, [this] { ++cancelled; });
        QObject::connect(&overlay, &SpotOverlay::spotSelected, [this](std::optional<SpotId> id) {
            selections.push_back(id);
            overlay.setSelection(id);
        });
        QObject::connect(&overlay, &SpotOverlay::marksToggled,
                         [this](bool shown) { toggles.push_back(shown); });
        QObject::connect(&overlay, &SpotOverlay::leaveRequested, [this] { ++leaves; });
        QObject::connect(&overlay, &SpotOverlay::refused,
                         [this](const QString& message) { refusals.push_back(message); });
        show();
    }

    void show() {
        overlay.setScene(state, SourceShape{photoSize, ImageOrientation::Normal});
    }

    void add(Spot spot) {
        state = withSpotAdded(state, spot);
        show();
    }

    [[nodiscard]] MaskViewMapping mapping() const {
        return *overlay.mapping();
    }

    [[nodiscard]] QPointF at(double u, double v) const {
        return mapping().widgetFrom(CorrectedPosition{u, v});
    }

    void mouse(QEvent::Type type, QPointF position, Qt::MouseButtons held = Qt::LeftButton,
               Qt::KeyboardModifiers modifiers = {}) {
        const Qt::MouseButton button = type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton;
        QMouseEvent event(type, position, overlay.mapToGlobal(position), button, held, modifiers);
        QCoreApplication::sendEvent(&overlay, &event);
    }

    void press(QPointF position) {
        mouse(QEvent::MouseButtonPress, position);
    }

    void move(QPointF position) {
        mouse(QEvent::MouseMove, position);
    }

    void release(QPointF position) {
        mouse(QEvent::MouseButtonRelease, position, Qt::NoButton);
    }

    void click(QPointF position) {
        press(position);
        release(position);
    }

    /// Presses, moves in four steps and releases.
    void drag(QPointF from, QPointF to) {
        press(from);
        for (int step = 1; step <= 4; ++step) {
            move(from + (to - from) * step / 4.0);
        }
        release(to);
    }

    [[nodiscard]] const Spot& spot(std::size_t index = 0) const {
        return state.spots.at(index);
    }

    [[nodiscard]] SpotMarks marks(std::size_t index = 0) const {
        return spotMarks(spot(index), mapping());
    }
};

/// A spot in the middle of the picture, its source to the right.
Spot middleSpot() {
    return Spot{.destination = {0.4F, 0.5F},
                .source = {0.6F, 0.5F},
                .radius = 0.05F,
                .feather = 0.5F,
                .mode = SpotMode::Heal};
}

/// The brightest red of the pixels around a point.
int brightestAround(const QImage& image, QPointF at) {
    int best = 0;
    for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
            const int x = static_cast<int>(std::floor(at.x())) + dx;
            const int y = static_cast<int>(std::floor(at.y())) + dy;
            if (x >= 0 && y >= 0 && x < image.width() && y < image.height()) {
                best = std::max(best, qRed(image.pixel(x, y)));
            }
        }
    }
    return best;
}

QImage rendered(SpotOverlay& overlay) {
    QImage image(overlay.size(), QImage::Format_RGB32);
    image.fill(Qt::black);
    overlay.render(&image);
    return image;
}

} // namespace

TEST_CASE("A click on the picture places a spot with the style and selects it",
          "[app][spots][overlay]") {
    Fixture f;
    SpotStyle style;
    style.radius = 0.03F;
    style.feather = 0.25F;
    style.mode = SpotMode::Clone;
    f.overlay.setStyle(style);

    const QPointF where = f.at(0.3, 0.4);
    f.click(where);
    CHECK(f.started == 1);
    CHECK(f.updates == 1);
    CHECK(f.finished == 1);
    REQUIRE(f.state.spots.size() == 1);
    REQUIRE_FALSE(f.selections.empty());
    CHECK(f.selections.back() == SpotId{1});
    CHECK(f.overlay.selection() == SpotId{1});
    CHECK(f.spot().radius == Approx(0.03F));
    CHECK(f.spot().feather == Approx(0.25F));
    CHECK(f.spot().mode == SpotMode::Clone);
    // 600 by 400 at one to one: the sensor frame's fractions are the corrected ones.
    CHECK(f.spot().destination.u == Approx(0.3F).margin(0.01));
    CHECK(f.spot().destination.v == Approx(0.4F).margin(0.01));
}

TEST_CASE("A click beside the picture places nothing and clears the selection",
          "[app][spots][overlay]") {
    Fixture f;
    f.view.resize(800, 400);
    f.view.resetView();
    f.add(middleSpot());
    f.overlay.setSelection(f.spot().id);

    f.click(QPointF(5.0, 200.0));
    CHECK(f.state.spots.size() == 1);
    CHECK(f.started == 0);
    REQUIRE(f.selections.size() == 1);
    CHECK_FALSE(f.selections.back().has_value());
}

TEST_CASE("A drag from empty picture pans and places nothing", "[app][spots][overlay]") {
    Fixture f;
    f.view.zoomTo(2.0);
    const QPointF before = f.view.transform().centre();

    f.drag(QPointF(100.0, 100.0), QPointF(60.0, 80.0));
    CHECK(f.view.transform().centre() != before);
    CHECK(f.started == 0);
    CHECK(f.state.spots.empty());
}

TEST_CASE("Dragging the destination dot moves the destination alone", "[app][spots][overlay]") {
    Fixture f;
    f.add(middleSpot());
    f.overlay.setSelection(f.spot().id);
    const Spot before = f.spot();

    f.drag(f.marks().destination, f.marks().destination + QPointF(40.0, 20.0));
    CHECK(f.started == 1);
    CHECK(f.updates == 4);
    CHECK(f.finished == 1);
    CHECK(f.spot().destination != before.destination);
    CHECK(f.spot().source == before.source);
}

TEST_CASE("Dragging the body moves both ends together", "[app][spots][overlay]") {
    Fixture f;
    f.add(middleSpot());
    f.overlay.setSelection(f.spot().id);
    const Spot before = f.spot();
    const SpotMarks marks = f.marks();

    f.drag(marks.destination + QPointF(0.6 * marks.radius, 0.0),
           marks.destination + QPointF(0.6 * marks.radius + 30.0, 12.0));
    CHECK(f.finished == 1);
    const double dx = f.spot().destination.u - before.destination.u;
    const double dy = f.spot().destination.v - before.destination.v;
    CHECK(dx != 0.0);
    CHECK(f.spot().source.u - before.source.u == Approx(dx).margin(1e-6));
    CHECK(f.spot().source.v - before.source.v == Approx(dy).margin(1e-6));
}

TEST_CASE("Dragging the source disc moves the source alone", "[app][spots][overlay]") {
    Fixture f;
    f.add(middleSpot());
    f.overlay.setSelection(f.spot().id);
    const Spot before = f.spot();
    const SpotMarks marks = f.marks();

    f.drag(marks.source + QPointF(0.7 * marks.radius, 0.0),
           marks.source + QPointF(0.7 * marks.radius + 20.0, 10.0));
    CHECK(f.spot().destination == before.destination);
    CHECK(f.spot().source != before.source);
}

TEST_CASE("A press on an unselected spot selects it and drags it", "[app][spots][overlay]") {
    Fixture f;
    f.add(middleSpot());
    REQUIRE_FALSE(f.overlay.selection().has_value());

    f.drag(f.marks().destination, f.marks().destination + QPointF(30.0, 0.0));
    REQUIRE_FALSE(f.selections.empty());
    CHECK(f.selections.front() == f.spot().id);
    CHECK(f.started == 1);
    CHECK(f.finished == 1);
    CHECK(f.updates == 4);
}

TEST_CASE("A click on a handle leaves no edit", "[app][spots][overlay]") {
    Fixture f;
    f.add(middleSpot());
    f.overlay.setSelection(f.spot().id);

    f.click(f.marks().destination);
    CHECK(f.started == 1);
    CHECK(f.updates == 0);
    CHECK(f.finished == 1);
}

TEST_CASE("A gesture is cancelled when the pointer is lost", "[app][spots][overlay]") {
    Fixture f;
    f.add(middleSpot());
    f.overlay.setSelection(f.spot().id);
    const QPointF from = f.marks().destination;

    f.press(from);
    f.move(from + QPointF(20.0, 0.0));

    SECTION("hiding") {
        f.overlay.hide();
    }
    SECTION("a focus-out") {
        QFocusEvent event(QEvent::FocusOut);
        QCoreApplication::sendEvent(&f.overlay, &event);
    }
    SECTION("a move without the button") {
        f.mouse(QEvent::MouseMove, from + QPointF(30.0, 0.0), Qt::NoButton);
    }
    CHECK(f.cancelled == 1);
    CHECK(f.finished == 0);
    CHECK_FALSE(f.overlay.isDragging());
    f.release(from + QPointF(20.0, 0.0));
    CHECK(f.finished == 0);
    CHECK(f.cancelled == 1);
}

TEST_CASE("Esc cancels, then deselects, then asks to leave", "[app][spots][overlay]") {
    Fixture f;
    f.add(middleSpot());
    f.overlay.setSelection(f.spot().id);
    const QPointF from = f.marks().destination;
    f.press(from);
    f.move(from + QPointF(20.0, 0.0));

    QTest::keyClick(&f.overlay, Qt::Key_Escape);
    CHECK(f.cancelled == 1);
    CHECK(f.overlay.selection().has_value());
    CHECK(f.selections.empty());
    CHECK(f.leaves == 0);

    QTest::keyClick(&f.overlay, Qt::Key_Escape);
    REQUIRE(f.selections.size() == 1);
    CHECK_FALSE(f.selections.back().has_value());
    CHECK(f.leaves == 0);

    QTest::keyClick(&f.overlay, Qt::Key_Escape);
    CHECK(f.leaves == 1);
}

TEST_CASE("Delete removes the selected spot as one edit", "[app][spots][overlay]") {
    Fixture f;
    f.add(middleSpot());

    QTest::keyClick(&f.overlay, Qt::Key_Delete);
    CHECK(f.started == 0);
    CHECK(f.state.spots.size() == 1);

    f.overlay.setSelection(f.spot().id);
    QTest::keyClick(&f.overlay, Qt::Key_Delete);
    CHECK(f.started == 1);
    CHECK(f.updates == 1);
    CHECK(f.finished == 1);
    CHECK(f.state.spots.empty());
}

TEST_CASE("Stepping the selected spot's radius is one edit that stops at the limit",
          "[app][spots][overlay]") {
    Fixture f;
    f.add(Spot{.destination = {0.4F, 0.5F},
               .source = {0.6F, 0.5F},
               .radius = 0.02F,
               .feather = 0.5F,
               .mode = SpotMode::Heal});
    f.overlay.setSelection(f.spot().id);

    CHECK(f.overlay.resizeSelected(1));
    CHECK(f.started == 1);
    CHECK(f.updates == 1);
    CHECK(f.finished == 1);
    CHECK(f.spot().radius == Approx(0.025F));

    f.state.spots[0].radius = maximumSpotRadius;
    f.show();
    CHECK_FALSE(f.overlay.resizeSelected(1));
    CHECK(f.started == 1);
    CHECK(f.finished == 1);
}

TEST_CASE("O hides the marks, and a press shows them again without an edit",
          "[app][spots][overlay]") {
    Fixture f;
    f.add(middleSpot());

    QTest::keyClick(&f.overlay, Qt::Key_O);
    REQUIRE(f.toggles.size() == 1);
    CHECK_FALSE(f.toggles.back());
    CHECK_FALSE(f.overlay.marksShown());

    f.click(f.at(0.2, 0.2));
    REQUIRE(f.toggles.size() == 2);
    CHECK(f.toggles.back());
    CHECK(f.overlay.marksShown());
    CHECK(f.started == 0);
    CHECK(f.state.spots.size() == 1);
}

TEST_CASE("A full list refuses a click", "[app][spots][overlay]") {
    Fixture f;
    // On a grid of 8 by 8, away from where the click lands.
    for (int row = 0; row < 8; ++row) {
        for (int column = 0; column < 8; ++column) {
            f.state = withSpotAdded(f.state,
                                    Spot{.destination = {0.2F + 0.08F * column, 0.1F + 0.04F * row},
                                         .source = {0.2F + 0.08F * column, 0.1F + 0.04F * row},
                                         .radius = 0.002F});
        }
    }
    f.show();
    REQUIRE(f.state.spots.size() == maximumSpots);

    f.click(f.at(0.05, 0.9));
    CHECK(f.refusals.size() == 1);
    CHECK(f.refusals.front().contains("64"));
    CHECK(f.started == 0);
    CHECK(f.state.spots.size() == maximumSpots);
}

TEST_CASE("Space with a drag pans, and the wheel zooms", "[app][spots][overlay]") {
    Fixture f;
    f.add(middleSpot());
    f.overlay.setSelection(f.spot().id);
    f.view.zoomTo(2.0);
    const QPointF before = f.view.transform().centre();

    const QPointF onHandle = f.marks().destination;
    QTest::keyPress(&f.overlay, Qt::Key_Space);
    f.drag(onHandle, onHandle + QPointF(-40.0, -30.0));
    QTest::keyRelease(&f.overlay, Qt::Key_Space);
    CHECK(f.view.transform().centre() != before);
    CHECK(f.started == 0);

    const double zoom = f.view.zoom();
    const QPointF where(200.0, 150.0);
    QWheelEvent wheel(where, f.overlay.mapToGlobal(where), QPoint(), QPoint(0, 120), Qt::NoButton,
                      Qt::NoModifier, Qt::NoScrollPhase, false);
    QCoreApplication::sendEvent(&f.overlay, &wheel);
    CHECK(f.view.zoom() > zoom);
}

TEST_CASE("The overlay draws the spot, brighter when selected", "[app][spots][overlay]") {
    Fixture f;
    // The ring crosses the middle of a pixel, so that its strokes are not split between two.
    Spot spot = middleSpot();
    spot.destination = {240.5F / 600.0F, 0.5F};
    f.add(spot);
    const SpotMarks marks = f.marks();
    const QPointF ring = marks.destination + QPointF(marks.radius, 0.0);
    const QPointF inside = marks.destination + QPointF(0.5 * marks.radius, 0.5 * marks.radius);

    const QImage plain = rendered(f.overlay);
    CHECK(brightestAround(plain, ring) >= 200);
    CHECK(brightestAround(plain, ring) <= 235);
    CHECK(qRed(plain.pixel(inside.toPoint())) == 0);

    f.overlay.setSelection(f.spot().id);
    const QImage selected = rendered(f.overlay);
    CHECK(brightestAround(selected, ring) >= 250);

    f.overlay.setMarksShown(false);
    const QImage hidden = rendered(f.overlay);
    bool dark = true;
    for (int y = 0; y < hidden.height() && dark; ++y) {
        for (int x = 0; x < hidden.width(); ++x) {
            if (hidden.pixel(x, y) != qRgb(0, 0, 0)) {
                dark = false;
                break;
            }
        }
    }
    CHECK(dark);
}

TEST_CASE("With the marks hidden, Delete and the radius steps only show them",
          "[app][spots][overlay]") {
    Fixture f;
    f.add(middleSpot());
    f.overlay.setSelection(f.spot().id);
    const float radius = f.spot().radius;

    QTest::keyClick(&f.overlay, Qt::Key_O);
    REQUIRE_FALSE(f.overlay.marksShown());
    QTest::keyClick(&f.overlay, Qt::Key_Delete);
    CHECK(f.overlay.marksShown());
    CHECK(f.started == 0);
    CHECK(f.state.spots.size() == 1);

    QTest::keyClick(&f.overlay, Qt::Key_O);
    QTest::keyClick(&f.overlay, Qt::Key_Backspace);
    CHECK(f.overlay.marksShown());
    CHECK(f.started == 0);
    CHECK(f.state.spots.size() == 1);

    QTest::keyClick(&f.overlay, Qt::Key_O);
    CHECK_FALSE(f.overlay.resizeSelected(1));
    CHECK(f.overlay.marksShown());
    CHECK(f.started == 0);
    CHECK(f.spot().radius == Approx(radius));

    // Shown again, the same keys edit.
    CHECK(f.overlay.resizeSelected(1));
    CHECK(f.started == 1);
    QTest::keyClick(&f.overlay, Qt::Key_Delete);
    CHECK(f.state.spots.empty());
}
