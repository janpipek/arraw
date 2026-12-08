#include "SpotEditing.h"
#include "support/SpotStates.h"
#include "ui/DevelopPanel.h"
#include "ui/SettingSlider.h"
#include "ui/SpotsPanel.h"

#include <DevelopState.h>
#include <SpotEdits.h>

#include <QAbstractButton>
#include <QCoreApplication>
#include <QDoubleSpinBox>
#include <QFrame>
#include <QItemSelectionModel>
#include <QLabel>
#include <QLayout>
#include <QListView>
#include <QScrollArea>
#include <QScrollBar>
#include <QStyle>
#include <QStyleFactory>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

using namespace arraw;
using namespace arraw::app;
using Catch::Approx;

/// The Spots group of the develop panel: the list, the buttons and the selected spot's rows.

namespace {

/// A panel wired to a state as the window wires it: every edit comes back as the shown state.
struct Fixture {
    SpotsPanel panel;
    DevelopState shown;
    int started = 0;
    int updates = 0;
    int finished = 0;
    std::vector<std::optional<SpotId>> selections;
    std::vector<SpotStyle> styles;
    std::vector<bool> toggles;

    Fixture() {
        QObject::connect(&panel, &SpotsPanel::editStarted, [this] { ++started; });
        QObject::connect(&panel, &SpotsPanel::stateEdited, [this](const DevelopState& next) {
            ++updates;
            show(next);
        });
        QObject::connect(&panel, &SpotsPanel::editFinished, [this] { ++finished; });
        QObject::connect(&panel, &SpotsPanel::spotSelected, [this](std::optional<SpotId> id) {
            selections.push_back(id);
            panel.setSelectedSpot(id);
        });
        QObject::connect(&panel, &SpotsPanel::styleChanged, [this](const SpotStyle& style) {
            styles.push_back(style);
            panel.setStyle(style);
        });
        QObject::connect(&panel, &SpotsPanel::marksToggled,
                         [this](bool shown) { toggles.push_back(shown); });
    }

    void show(const DevelopState& state) {
        shown = state;
        panel.showState(state);
    }

    [[nodiscard]] SettingSlider* row(std::string_view key) const {
        for (auto* found : panel.findChildren<SettingSlider*>()) {
            if (found->key() == key) {
                return found;
            }
        }
        return nullptr;
    }

    [[nodiscard]] QDoubleSpinBox& box(std::string_view key) const {
        return *row(key)->findChild<QDoubleSpinBox*>();
    }

    [[nodiscard]] QAbstractButton& button(const char* name) const {
        auto* found = panel.findChild<QAbstractButton*>(name);
        REQUIRE(found != nullptr);
        return *found;
    }

    [[nodiscard]] QLabel& label(const char* name) const {
        return *panel.findChild<QLabel*>(name);
    }

    [[nodiscard]] QListView& list() const {
        return *panel.findChild<QListView*>("spotList");
    }

    void resetCounts() {
        started = updates = finished = 0;
    }
};

} // namespace

TEST_CASE("The group shows the list, the count and a disabled Delete", "[app][spots][panel]") {
    Fixture f;
    f.show(test::stateWithSpots());
    CHECK(f.panel.title() == "Spots");
    CHECK(f.list().model()->rowCount() == 2);
    CHECK(f.label("spotCount").text() == "2 of 64");
    CHECK_FALSE(f.button("spotDelete").isEnabled());
    CHECK(f.button("spotHeal").isChecked());
}

TEST_CASE("Selecting a row emits the selection and shows that spot's values",
          "[app][spots][panel]") {
    Fixture f;
    f.show(test::stateWithSpots());
    f.list().setCurrentIndex(f.list().model()->index(1, 0));
    REQUIRE_FALSE(f.selections.empty());
    CHECK(f.selections.back() == SpotId{3});
    CHECK(f.box("spot.radius").value() == Approx(6.25));
    CHECK(f.box("spot.feather").value() == Approx(0.0));
    CHECK(f.button("spotClone").isChecked());
    CHECK(f.button("spotDelete").isEnabled());
}

TEST_CASE("A radius edit on the selected spot is one edit through the resizer",
          "[app][spots][panel]") {
    Fixture f;
    f.show(test::stateWithSpots());
    f.panel.setSelectedSpot(SpotId{1});
    std::vector<Spot> seen;
    f.panel.setResizer([&seen](const Spot& spot, float radius) {
        seen.push_back(spot);
        Spot out = spot;
        out.radius = radius;
        return out;
    });
    const DevelopState before = f.shown;

    f.box("spot.radius").setValue(3.0);
    f.panel.finishPendingEdit();
    CHECK(f.started == 1);
    CHECK(f.finished == 1);
    REQUIRE_FALSE(seen.empty());
    // Every call works from the spot as it was when the edit began.
    for (const Spot& spot : seen) {
        CHECK(spot == before.spots[0]);
    }
    CHECK(f.shown.spots[0].radius == Approx(0.03F));
    CHECK(f.shown.spots[1] == before.spots[1]);
    REQUIRE_FALSE(f.styles.empty());
    CHECK(f.styles.back().radius == Approx(0.03F));
}

TEST_CASE("With nothing selected the rows and the mode set only the style", "[app][spots][panel]") {
    Fixture f;
    f.show(test::stateWithSpots());
    const DevelopState before = f.shown;

    f.box("spot.radius").setValue(4.0);
    f.box("spot.feather").setValue(30.0);
    f.panel.finishPendingEdit();
    f.button("spotClone").click();
    CHECK(f.started == 0);
    CHECK(f.updates == 0);
    CHECK(f.finished == 0);
    CHECK(f.shown == before);
    REQUIRE_FALSE(f.styles.empty());
    CHECK(f.panel.style().radius == Approx(0.04F));
    CHECK(f.panel.style().feather == Approx(0.3F));
    CHECK(f.panel.style().mode == SpotMode::Clone);
}

TEST_CASE("A mode click on the selected spot is one whole edit", "[app][spots][panel]") {
    Fixture f;
    f.show(test::stateWithSpots());
    f.panel.setSelectedSpot(SpotId{1});

    f.button("spotClone").click();
    CHECK(f.started == 1);
    CHECK(f.updates == 1);
    CHECK(f.finished == 1);
    CHECK(f.shown.spots[0].mode == SpotMode::Clone);
    CHECK(f.panel.style().mode == SpotMode::Clone);

    f.resetCounts();
    f.button("spotClone").click();
    CHECK(f.started == 0);
    CHECK(f.updates == 0);
}

TEST_CASE("Delete is one edit that removes the spot", "[app][spots][panel]") {
    Fixture f;
    f.show(test::stateWithSpots());
    f.panel.setSelectedSpot(SpotId{3});

    f.button("spotDelete").click();
    CHECK(f.started == 1);
    CHECK(f.updates == 1);
    CHECK(f.finished == 1);
    REQUIRE(f.shown.spots.size() == 1);
    CHECK(f.shown.spots[0].id == SpotId{1});
    CHECK_FALSE(f.button("spotDelete").isEnabled());
}

TEST_CASE("The Overlay button reports its toggle and showing it reports nothing",
          "[app][spots][panel]") {
    Fixture f;
    f.button("spotOverlay").click();
    REQUIRE(f.toggles.size() == 1);
    CHECK_FALSE(f.toggles.back());
    f.panel.setMarksShown(true);
    CHECK(f.toggles.size() == 1);
    CHECK(f.button("spotOverlay").isChecked());
}

TEST_CASE("A full list says so in the hint", "[app][spots][panel]") {
    Fixture f;
    DevelopState state;
    for (std::size_t index = 0; index < maximumSpots; ++index) {
        state = withSpotAdded(state, Spot{});
    }
    f.show(state);
    CHECK(f.label("spotHint").text().contains("at most 64 spots"));
    CHECK(f.label("spotCount").text() == "64 of 64");
}

TEST_CASE("The develop panel forwards the Spots group's edits and shares its label column",
          "[app][spots][panel]") {
    DevelopPanel panel;
    const DevelopState state = test::stateWithSpots();
    panel.showState(state, PanelContext{});
    panel.setSelectedSpot(SpotId{1});

    std::vector<DevelopState> edits;
    std::vector<SpotStyle> styles;
    int started = 0;
    int finished = 0;
    QObject::connect(&panel, &DevelopPanel::editStarted, [&] { ++started; });
    QObject::connect(&panel, &DevelopPanel::stateEdited,
                     [&](const DevelopState& next) { edits.push_back(next); });
    QObject::connect(&panel, &DevelopPanel::editFinished, [&] { ++finished; });
    QObject::connect(&panel, &DevelopPanel::spotStyleChanged,
                     [&](const SpotStyle& style) { styles.push_back(style); });

    for (auto* row : panel.spotsPanel()->findChildren<SettingSlider*>()) {
        if (row->key() == "spot.feather") {
            row->findChild<QDoubleSpinBox*>()->setValue(80.0);
        }
    }
    panel.finishPendingEdit();
    CHECK(started == 1);
    REQUIRE(edits.size() == 1);
    CHECK(edits[0].spots[0].feather == Approx(0.8F));
    CHECK(finished == 1);
    REQUIRE_FALSE(styles.empty());
    CHECK(styles.back().feather == Approx(0.8F));

    int width = -1;
    for (const auto* row : panel.spotsPanel()->findChildren<SettingSlider*>()) {
        const int own = row->findChild<QLabel*>()->width();
        width = width < 0 ? own : width;
        CHECK(own == width);
    }
    CHECK(panel.spotsPanel()->labelWidthHint() > 0);
}

namespace {

/// A panel hosted as the window hosts it, in a resizable scroll area.
struct Hosted {
    Fixture f;
    QScrollArea scroll;

    Hosted() {
        f.show(test::stateWithSpots());
        scroll.setWidget(&f.panel);
        scroll.setWidgetResizable(true);
        scroll.setFrameShape(QFrame::NoFrame);
        scroll.show();
        resize(1600);
    }

    ~Hosted() {
        // The fixture owns the panel, not the scroll area.
        scroll.takeWidget()->setParent(nullptr);
    }

    void resize(int height) {
        scroll.resize(360, height);
        QCoreApplication::processEvents();
    }

    [[nodiscard]] int top(const QWidget* widget) const {
        return widget->mapTo(&f.panel, QPoint()).y();
    }

    [[nodiscard]] std::vector<int> tops() const {
        const std::vector<const QWidget*> order{&f.button("spotClone"),  &f.list(),
                                                &f.button("spotDelete"), f.row("spot.radius"),
                                                f.row("spot.feather"),   &f.label("spotHint")};
        std::vector<int> result;
        for (const QWidget* widget : order) {
            result.push_back(top(widget));
        }
        return result;
    }
};

} // namespace

TEST_CASE("The spots tab keeps its order and puts spare height at the bottom",
          "[app][spots][panel]") {
    Hosted h;
    const std::vector<int> tall = h.tops();
    CHECK(std::is_sorted(tall.begin(), tall.end()));
    CHECK(std::adjacent_find(tall.begin(), tall.end()) == tall.end());
    h.resize(2000);
    CHECK(h.tops() == tall);
    const QWidget* hint = h.f.panel.findChild<QLabel*>("spotHint");
    CHECK(h.top(hint) + hint->height() < h.f.panel.height() / 2);
}

TEST_CASE("The spots list is ten rows tall and shrinks to 2 before the tab scrolls",
          "[app][spots][panel]") {
    Hosted h;
    QListView& list = h.f.list();
    const int row = list.sizeHintForRow(0);
    REQUIRE(row > 0);
    const int frame = 2 * list.frameWidth();
    CHECK(list.sizeHint().height() == 10 * row + frame);
    CHECK(list.minimumSizeHint().height() == 2 * row + frame);
    CHECK(list.height() == list.sizeHint().height());

    const int least = h.f.panel.heightForWidth(h.scroll.viewport()->width());
    const int spare = list.sizeHint().height() - list.minimumSizeHint().height();

    h.resize(least + spare / 2);
    CHECK(h.scroll.verticalScrollBar()->maximum() == 0);
    CHECK(h.scroll.horizontalScrollBar()->maximum() == 0);
    CHECK(list.height() < list.sizeHint().height());
    CHECK(list.height() > list.minimumSizeHint().height());

    h.resize(least);
    CHECK(h.scroll.verticalScrollBar()->maximum() == 0);
    CHECK(h.scroll.horizontalScrollBar()->maximum() == 0);
    CHECK(list.height() == list.minimumSizeHint().height());
    const QWidget* hint = h.f.panel.findChild<QLabel*>("spotHint");
    CHECK(hint->height() >= hint->heightForWidth(hint->width()));

    h.resize(least - 40);
    CHECK(h.scroll.verticalScrollBar()->maximum() > 0);
    CHECK(list.height() == list.minimumSizeHint().height());
    CHECK(hint->height() >= hint->heightForWidth(hint->width()));
}

TEST_CASE("The spots list keeps its height from empty to filled at any font size",
          "[app][spots][panel]") {
    const std::unique_ptr<QStyle> fusion(QStyleFactory::create("Fusion"));
    REQUIRE(fusion);
    for (const int points : {6, 9, 11, 14}) {
        CAPTURE(points);
        Hosted h;
        QListView& list = h.f.list();
        list.setStyle(fusion.get());
        QFont font = list.font();
        font.setPointSize(points);
        list.setFont(font);
        h.f.show(DevelopState{});
        REQUIRE(list.model()->rowCount() == 0);
        const int empty = list.sizeHint().height();
        h.f.show(test::stateWithSpots());
        REQUIRE(list.model()->rowCount() > 0);
        CHECK(list.sizeHint().height() == empty);
        CHECK(empty == 10 * list.sizeHintForRow(0) + 2 * list.frameWidth());
        list.setStyle(nullptr);
    }
}
