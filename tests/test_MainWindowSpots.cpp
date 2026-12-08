#include "DebugLog.h"
#include "SpotEditing.h"
#include "support/GeneratedPhoto.h"
#include "support/TempDir.h"
#include "ui/DevelopPanel.h"
#include "ui/MainWindow.h"
#include "ui/MaskOverlay.h"
#include "ui/PhotoView.h"
#include "ui/SettingSlider.h"
#include "ui/SpotOverlay.h"
#include "ui/SpotsPanel.h"

#include <DevelopState.h>
#include <SpotEdits.h>

#include <QAbstractButton>
#include <QAbstractItemModel>
#include <QAction>
#include <QApplication>
#include <QCoreApplication>
#include <QDoubleSpinBox>
#include <QListView>
#include <QMouseEvent>
#include <QSettings>
#include <QTabBar>
#include <QTabWidget>
#include <QTest>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>

using namespace arraw;
using namespace arraw::app;
using Catch::Approx;

/// The spot mode inside the window: keys, gestures as history steps, selection (ADR 058).

namespace {

/// Forgets the spot style the earlier windows stored, then again when it goes out of scope.
struct SpotStyleReset {
    SpotStyleReset() {
        QSettings().remove("spots");
    }
    ~SpotStyleReset() {
        QSettings().remove("spots");
    }
};

/// A window with two generated 640 by 480 photographs, the first one shown and rendered.
struct Window {
    SpotStyleReset reset;
    test::TempDir folder;
    DebugLog debugLog;
    MainWindow window{debugLog};

    Window() {
        test::writeGeneratedPhoto(folder.file("a.png"), 640, 480);
        test::writeGeneratedPhoto(folder.file("b.png"), 640, 480);
        window.resize(1200, 800);
        window.openInitialPath(folder.file("a.png"));
        window.show();
        window.activateWindow();
        REQUIRE(QTest::qWaitForWindowActive(&window));
        REQUIRE(QTest::qWaitFor([this] { return !view().wholeFrameImage().isNull(); }, 20000));
    }

    [[nodiscard]] PhotoView& view() const {
        return *window.findChild<PhotoView*>();
    }

    [[nodiscard]] SpotOverlay& overlay() const {
        return view().spotOverlay();
    }

    [[nodiscard]] DevelopPanel& panel() const {
        return *window.findChild<DevelopPanel*>();
    }

    [[nodiscard]] SpotsPanel& spots() const {
        return *window.findChild<SpotsPanel*>();
    }

    [[nodiscard]] QTabWidget& tabs() const {
        return *window.findChild<QTabWidget*>("developTabs");
    }

    [[nodiscard]] QListView& history() const {
        return *window.findChild<QListView*>("historyList");
    }

    [[nodiscard]] QAbstractButton& button(const char* name) const {
        auto* found = spots().findChild<QAbstractButton*>(name);
        REQUIRE(found != nullptr);
        return *found;
    }

    [[nodiscard]] QAction& action(const QString& name) const {
        for (QAction* candidate : window.findChildren<QAction*>()) {
            if (candidate->objectName() == name) {
                return *candidate;
            }
        }
        FAIL("no action " << name.toStdString());
        throw;
    }

    /// Presses a key where the focus is, through the window's shortcuts as a user's key goes.
    void press(Qt::Key key, Qt::KeyboardModifiers modifiers = Qt::NoModifier) const {
        QWidget* focus = QApplication::focusWidget();
        QTest::keyClick(focus != nullptr ? focus : const_cast<MainWindow*>(&window), key,
                        modifiers);
    }

    [[nodiscard]] int steps() const {
        return history().model()->rowCount();
    }

    [[nodiscard]] QString step(int row) const {
        return history().model()->index(row, 0).data(Qt::DisplayRole).toString();
    }

    [[nodiscard]] QPointF at(double u, double v) const {
        return overlay().mapping()->widgetFrom(CorrectedPosition{u, v});
    }

    void mouse(QEvent::Type type, QPointF position, Qt::MouseButtons held = Qt::LeftButton) const {
        const Qt::MouseButton button = type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton;
        QMouseEvent event(type, position, overlay().mapToGlobal(position), button, held,
                          Qt::NoModifier);
        QCoreApplication::sendEvent(&overlay(), &event);
    }

    void click(QPointF position) const {
        mouse(QEvent::MouseButtonPress, position);
        mouse(QEvent::MouseButtonRelease, position, Qt::NoButton);
    }

    void drag(QPointF from, QPointF to) const {
        mouse(QEvent::MouseButtonPress, from);
        for (int index = 1; index <= 4; ++index) {
            mouse(QEvent::MouseMove, from + (to - from) * index / 4.0);
        }
        mouse(QEvent::MouseButtonRelease, to, Qt::NoButton);
    }

    /// Enters the spot mode and clicks a spot into (0.3, 0.4).
    void place() const {
        QTest::keyClick(const_cast<MainWindow*>(&window), Qt::Key_Q);
        REQUIRE(view().isSpotMode());
        click(at(0.3, 0.4));
        REQUIRE(overlay().selection().has_value());
    }

    void chooseTab(int index) const {
        QTest::mouseClick(tabs().tabBar(), Qt::LeftButton, Qt::NoModifier,
                          tabs().tabBar()->tabRect(index).center());
    }

    [[nodiscard]] QDoubleSpinBox& radiusBox() const {
        for (auto* row : spots().findChildren<SettingSlider*>()) {
            if (row->key() == "spot.radius") {
                return *row->findChild<QDoubleSpinBox*>();
            }
        }
        FAIL("no radius row");
        throw;
    }
};

} // namespace

TEST_CASE("Q enters the spot mode with the focus on the overlay, and leaves it",
          "[app][window][spots]") {
    Window w;
    CHECK(w.action("spotAction").isEnabled());
    CHECK_FALSE(w.view().isSpotMode());
    w.press(Qt::Key_Q);
    CHECK(w.view().isSpotMode());
    CHECK(w.action("spotAction").isChecked());
    CHECK(QApplication::focusWidget() == &w.overlay());
    CHECK(w.tabs().currentIndex() == 2);
    CHECK(w.tabs().tabText(2) == "Spots");
    w.press(Qt::Key_Q);
    CHECK_FALSE(w.view().isSpotMode());
    CHECK_FALSE(w.action("spotAction").isChecked());
    CHECK(w.tabs().currentIndex() == 0);
    CHECK(w.steps() == 1);
}

TEST_CASE("Q, M and C switch modes, one overlay at a time", "[app][window][spots]") {
    Window w;
    w.press(Qt::Key_Q);
    REQUIRE(w.view().isSpotMode());

    w.press(Qt::Key_M);
    CHECK(w.view().isMaskMode());
    CHECK_FALSE(w.view().isSpotMode());
    CHECK_FALSE(w.overlay().isVisible());
    CHECK(w.tabs().currentIndex() == 1);

    w.press(Qt::Key_Q);
    CHECK(w.view().isSpotMode());
    CHECK_FALSE(w.view().isMaskMode());
    CHECK_FALSE(w.view().maskOverlay().isVisible());
    CHECK(w.tabs().currentIndex() == 2);

    w.press(Qt::Key_C);
    CHECK(w.view().isCropMode());
    CHECK_FALSE(w.view().isSpotMode());
    CHECK(w.tabs().currentIndex() == 0);
}

TEST_CASE("Choosing the Spots tab enters the mode and Esc leaves it", "[app][window][spots]") {
    Window w;
    w.chooseTab(2);
    CHECK(w.view().isSpotMode());
    CHECK(w.overlay().hasFocus());

    w.click(w.at(0.3, 0.4));
    REQUIRE(w.overlay().selection().has_value());
    const auto selected = w.overlay().selection();
    w.chooseTab(0);
    CHECK_FALSE(w.view().isSpotMode());
    CHECK(w.overlay().selection() == selected);

    w.chooseTab(2);
    REQUIRE(w.view().isSpotMode());
    w.press(Qt::Key_Escape); // Deselects.
    CHECK(w.view().isSpotMode());
    CHECK_FALSE(w.overlay().selection().has_value());
    w.press(Qt::Key_Escape);
    CHECK_FALSE(w.view().isSpotMode());
    CHECK(w.tabs().currentIndex() == 0);
}

TEST_CASE("A click places a spot as one step and undo takes it back", "[app][window][spots]") {
    Window w;
    w.place();
    REQUIRE(w.steps() == 2);
    CHECK(w.step(0) == "Add Spot 1");
    CHECK(w.spots().selectedSpot() == w.overlay().selection());

    w.action("undoAction").trigger();
    CHECK_FALSE(w.overlay().selection().has_value());
    CHECK_FALSE(w.spots().selectedSpot().has_value());
    w.action("redoAction").trigger();
    CHECK(w.steps() == 2);
    CHECK(w.spots().findChild<QListView*>("spotList")->model()->rowCount() == 1);
}

TEST_CASE("A dot drag is one step, and Esc mid-drag leaves none", "[app][window][spots]") {
    Window w;
    w.place();
    const QPointF dot = w.at(0.3, 0.4);

    w.drag(dot, dot + QPointF(30.0, 20.0));
    REQUIRE(w.steps() == 3);
    CHECK(w.step(0) == "Move Spot 1");

    w.mouse(QEvent::MouseButtonPress, dot + QPointF(30.0, 20.0));
    w.mouse(QEvent::MouseMove, dot + QPointF(50.0, 20.0));
    REQUIRE(w.overlay().isDragging());
    w.press(Qt::Key_Escape);
    CHECK_FALSE(w.overlay().isDragging());
    CHECK(w.steps() == 3);
}

TEST_CASE("Delete removes the selected spot as one step", "[app][window][spots]") {
    Window w;
    w.place();
    w.press(Qt::Key_Delete);
    REQUIRE(w.steps() == 3);
    CHECK(w.step(0) == "Remove Spot 1");
    CHECK_FALSE(w.overlay().selection().has_value());
}

TEST_CASE("The bracket keys resize the selected spot, or the style of the next one",
          "[app][window][spots]") {
    Window w;
    w.place();
    const double before = w.radiusBox().value();
    w.press(Qt::Key_BracketRight);
    REQUIRE(w.steps() == 3);
    CHECK(w.step(0) == "Resize Spot 1");
    CHECK(w.radiusBox().value() == Approx(before * 1.25).margin(0.02));

    w.press(Qt::Key_Escape); // Deselects.
    REQUIRE_FALSE(w.overlay().selection().has_value());
    const double style = w.radiusBox().value();
    w.press(Qt::Key_BracketLeft);
    CHECK(w.steps() == 3);
    CHECK(w.radiusBox().value() == Approx(style / 1.25).margin(0.02));
    CHECK(QSettings().value("spots/radius").toDouble() == Approx(style / 125.0).margin(0.0005));
}

TEST_CASE("Stepping to another photograph in the middle of a drag leaves no step",
          "[app][window][spots]") {
    Window w;
    w.place();
    // Saved, so that leaving the photograph asks nothing.
    w.action("saveAction").trigger();
    REQUIRE_FALSE(w.window.isWindowModified());
    const QPointF dot = w.at(0.3, 0.4);
    w.mouse(QEvent::MouseButtonPress, dot);
    w.mouse(QEvent::MouseMove, dot + QPointF(20.0, 0.0));
    REQUIRE(w.overlay().isDragging());

    w.press(Qt::Key_Right);
    CHECK_FALSE(w.overlay().isDragging());
    CHECK_FALSE(w.view().isSpotMode());
    CHECK(QTest::qWaitFor([&] { return w.window.windowTitle().startsWith("b.png"); }, 20000));
    CHECK(w.steps() == 1);
    // And back: the saved spot is there, the dragged edit is not.
    w.press(Qt::Key_Left);
    CHECK(QTest::qWaitFor([&] { return w.window.windowTitle().startsWith("a.png"); }, 20000));
    CHECK(w.spots().findChild<QListView*>("spotList")->model()->rowCount() == 1);
    CHECK_FALSE(w.window.isWindowModified());
}

TEST_CASE("The snapshot panel rests in the spot mode", "[app][window][spots]") {
    Window w;
    auto* panel = w.window.findChild<QWidget*>("snapshotPanel");
    REQUIRE(panel != nullptr);
    CHECK(panel->isEnabled());
    w.press(Qt::Key_Q);
    CHECK_FALSE(panel->isEnabled());
    w.press(Qt::Key_Q);
    CHECK(panel->isEnabled());
}

TEST_CASE("A clone spot on the sun removes it from the render", "[app][window][spots]") {
    Window w;
    w.press(Qt::Key_Q);
    w.button("spotClone").click();

    const auto pixel = [&] {
        const QImage image = w.view().wholeFrameImage();
        return image.pixelColor(static_cast<int>(std::lround(0.78 * (image.width() - 1))),
                                static_cast<int>(std::lround(0.22 * (image.height() - 1))));
    };
    // The first picture can be a single pixel: wait for the real one.
    REQUIRE(QTest::qWaitFor([&] { return w.view().wholeFrameImage().width() > 100; }, 20000));
    REQUIRE(pixel().red() >= pixel().blue()); // The sun is not blue.
    w.click(w.at(0.78, 0.22));
    REQUIRE(w.steps() == 2);
    CHECK(QTest::qWaitFor(
        [&] {
            const QColor colour = pixel();
            return w.view().wholeFrameImage().width() > 100 && colour.blue() > colour.red();
        },
        20000));
}
