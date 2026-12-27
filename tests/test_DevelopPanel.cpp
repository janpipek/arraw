#include "CurveEditing.h"
#include "GeometryPlan.h"
#include "SettingPresentation.h"
#include "ui/CollapsibleSection.h"
#include "ui/CurveEditor.h"
#include "ui/DevelopPanel.h"
#include "ui/SettingSlider.h"

#include <BaseLooks.h>
#include <ColorEncoding.h>
#include <DevelopState.h>
#include <Edits.h>
#include <GeometrySettings.h>
#include <NoiseReductionSettings.h>

#include <QAbstractButton>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QSlider>
#include <QStackedWidget>
#include <QStyle>
#include <QTest>
#include <QTimer>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cstdint>
#include <initializer_list>
#include <optional>
#include <string_view>
#include <variant>
#include <vector>

using namespace arraw;
using namespace arraw::app;

/// The develop panel's wiring of the curve editor (ADR 036) and of the grain seed (ADR 038).

namespace {

/// Finds the slider row of a setting.
SettingSlider* rowOf(const DevelopPanel& panel, std::string_view key) {
    for (auto* row : panel.findChildren<SettingSlider*>()) {
        if (row->key() == key) {
            return row;
        }
    }
    return nullptr;
}

} // namespace

TEST_CASE("Turning grain on gives the photograph a seed, which later edits keep",
          "[app][panel][grain]") {
    DevelopPanel panel;
    panel.showState(DevelopState{}, PanelContext{});
    std::optional<DevelopState> edited;
    QObject::connect(&panel, &DevelopPanel::stateEdited,
                     [&](const DevelopState& next) { edited = next; });
    SettingSlider* amount = rowOf(panel, "grainAmount");
    SettingSlider* size = rowOf(panel, "grainSize");
    REQUIRE(amount != nullptr);
    REQUIRE(size != nullptr);
    // The seed has no row of its own.
    REQUIRE(rowOf(panel, "grainSeed") == nullptr);

    // Another setting leaves the seed unchosen.
    emit size->valueEdited(30.0);
    REQUIRE(edited);
    CHECK(edited->settings.effects.grain.seed == 0U);

    emit amount->valueEdited(40.0);
    REQUIRE(edited);
    const std::uint32_t seed = edited->settings.effects.grain.seed;
    CHECK(seed != 0U);
    CHECK(edited->settings.effects.grain.amount == 40.0F);

    // Shown back, as the window does, then edited again: the seed stays.
    panel.showState(*edited, PanelContext{});
    emit amount->valueEdited(0.0);
    CHECK(edited->settings.effects.grain.seed == seed);
    panel.showState(*edited, PanelContext{});
    emit amount->valueEdited(70.0);
    CHECK(edited->settings.effects.grain.seed == seed);
}

TEST_CASE("The Presence group edits Texture, Clarity and Dehaze in both treatments",
          "[app][panel][presence]") {
    DevelopPanel panel;
    for (const bool grayscale : {false, true}) {
        INFO("grayscale " << grayscale);
        DevelopState state;
        state.settings.blackAndWhite.convertToGrayscale = grayscale;
        panel.showState(state, PanelContext{});
        std::optional<DevelopState> edited;
        const auto connection = QObject::connect(&panel, &DevelopPanel::stateEdited,
                                                 [&](const DevelopState& next) { edited = next; });
        for (const std::string_view key : {"texture", "clarity", "dehaze"}) {
            SettingSlider* row = rowOf(panel, key);
            REQUIRE(row != nullptr);
            auto* group = qobject_cast<CollapsibleSection*>(row->parentWidget()->parentWidget());
            REQUIRE(group != nullptr);
            CHECK(group->title() == QStringLiteral("Presence"));
            CHECK(group->isVisibleTo(&panel));
        }
        emit rowOf(panel, "clarity")->valueEdited(35.0);
        REQUIRE(edited);
        CHECK(edited->settings.presence.clarity == 35.0F);
        CHECK(edited->settings.presence.texture == 0.0F);
        QObject::disconnect(connection);
    }
}

TEST_CASE("Grain a photograph already has keeps seed zero through other edits",
          "[app][panel][grain]") {
    // A sidecar written by hand or by the command line: grain on, no seed. It
    // renders the fixed pattern, and an unrelated edit must not re-roll it.
    DevelopState state;
    state.settings.effects.grain = {.amount = 50.0F};
    DevelopPanel panel;
    panel.showState(state, PanelContext{});
    std::optional<DevelopState> edited;
    QObject::connect(&panel, &DevelopPanel::stateEdited,
                     [&](const DevelopState& next) { edited = next; });
    SettingSlider* exposure = rowOf(panel, "exposure");
    SettingSlider* amount = rowOf(panel, "grainAmount");
    REQUIRE(exposure != nullptr);
    REQUIRE(amount != nullptr);

    emit exposure->valueEdited(0.5);
    REQUIRE(edited);
    CHECK(edited->settings.effects.grain.seed == 0U);
    panel.showState(*edited, PanelContext{});
    emit amount->valueEdited(80.0);
    CHECK(edited->settings.effects.grain.seed == 0U);

    // Turned off and on again, it is grain turned on: it gets a seed then.
    panel.showState(*edited, PanelContext{});
    emit amount->valueEdited(0.0);
    CHECK(edited->settings.effects.grain.seed == 0U);
    panel.showState(*edited, PanelContext{});
    emit amount->valueEdited(30.0);
    CHECK(edited->settings.effects.grain.seed != 0U);
}

TEST_CASE("The curve histogram is wanted only while the editor is on screen",
          "[app][panel][histogram]") {
    // Declared first: destroying the scroll area hides the panel, which still announces.
    std::vector<bool> announced;
    QScrollArea scroll;
    auto* panel = new DevelopPanel;
    scroll.setWidget(panel);
    scroll.setWidgetResizable(true);
    scroll.resize(320, 160);
    QObject::connect(panel, &DevelopPanel::curveHistogramWantedChanged,
                     [&](bool wanted) { announced.push_back(wanted); });
    auto* editor = panel->findChild<CurveEditor*>("curveEditor");
    REQUIRE(editor != nullptr);

    // Not shown at all.
    CHECK_FALSE(panel->curveHistogramWanted());

    // Shown, but scrolled to the top, far above the Tone Curve group.
    scroll.show();
    QCoreApplication::processEvents();
    CHECK_FALSE(panel->curveHistogramWanted());

    scroll.ensureWidgetVisible(editor);
    QCoreApplication::processEvents();
    CHECK(panel->curveHistogramWanted());

    scroll.verticalScrollBar()->setValue(0);
    QCoreApplication::processEvents();
    CHECK_FALSE(panel->curveHistogramWanted());

    scroll.ensureWidgetVisible(editor);
    QCoreApplication::processEvents();
    REQUIRE(panel->curveHistogramWanted());
    // The dock hides its contents with it.
    scroll.hide();
    CHECK_FALSE(panel->curveHistogramWanted());
    scroll.show();
    QCoreApplication::processEvents();
    CHECK(panel->curveHistogramWanted());

    CHECK(announced == std::vector<bool>{true, false, true, false, true});
}

TEST_CASE("A curve edit replaces only the curve of its channel", "[app][panel][curve]") {
    DevelopPanel panel;
    DevelopState state;
    state.settings.toneCurve.luma.points = {{0.0F, 0.0F}, {0.5F, 0.6F}, {1.0F, 1.0F}};
    state.settings.toneCurve.red.points = {{0.0F, 0.1F}, {1.0F, 1.0F}};
    state.settings.tone.exposure = 0.5F;
    panel.showState(state, PanelContext{});
    std::optional<DevelopState> edited;
    QObject::connect(&panel, &DevelopPanel::stateEdited,
                     [&](const DevelopState& next) { edited = next; });

    auto* editor = panel.findChild<CurveEditor*>("curveEditor");
    REQUIRE(editor != nullptr);
    editor->setChannel(CurveChannel::Red);
    editor->resetChannel();

    REQUIRE(edited.has_value());
    DevelopState expected = state;
    expected.settings.toneCurve.red = ToneCurve{};
    CHECK(*edited == expected);
}

TEST_CASE("The readout under the plot follows the selected point", "[app][panel][curve]") {
    DevelopPanel panel;
    auto* editor = panel.findChild<CurveEditor*>("curveEditor");
    auto* readout = panel.findChild<QLabel*>("curveReadout");
    REQUIRE(editor != nullptr);
    REQUIRE(readout != nullptr);
    CHECK(readout->text().isEmpty());
    QKeyEvent pageDown(QEvent::KeyPress, Qt::Key_PageDown, Qt::NoModifier);
    QCoreApplication::sendEvent(editor, &pageDown);
    CHECK(readout->text() == editor->readout());
    CHECK_FALSE(readout->text().isEmpty());
}

TEST_CASE("A reset restores the photograph's own default", "[app][panel][noise]") {
    // A RAW starts with colour noise reduction (ADR 039), and a double-click
    // on the row's label goes back there, not to the neutral zero.
    const auto resetValue = [](const PanelContext& context) {
        DevelopState state;
        state.settings.noiseReduction.color = 60.0F;
        DevelopPanel panel;
        panel.showState(state, context);
        std::optional<DevelopState> edited;
        QObject::connect(&panel, &DevelopPanel::stateEdited,
                         [&](const DevelopState& next) { edited = next; });
        SettingSlider* row = rowOf(panel, "colorNoiseReduction");
        REQUIRE(row != nullptr);
        auto* label = row->findChild<QLabel*>();
        REQUIRE(label != nullptr);
        QMouseEvent click(QEvent::MouseButtonDblClick, QPointF(1, 1),
                          label->mapToGlobal(QPointF(1, 1)), Qt::LeftButton, Qt::LeftButton,
                          Qt::NoModifier);
        QCoreApplication::sendEvent(label, &click);
        REQUIRE(edited);
        return edited->settings.noiseReduction.color;
    };
    PanelContext raw;
    raw.defaults = defaultStateFor(CameraNative{}).settings;
    CHECK(resetValue(raw) == rawDefaultColorNoiseReduction);
    PanelContext rendered{.raw = false};
    rendered.defaults = defaultStateFor(workingEncoding).settings;
    CHECK(resetValue(rendered) == 0.0F);
}

namespace {

/// Finds a button of the panel by its object name.
QAbstractButton* buttonOf(const DevelopPanel& panel, const char* name) {
    return panel.findChild<QAbstractButton*>(name);
}

/// Picks the entry of the aspect menu with a text, as the user would.
void chooseAspect(const DevelopPanel& panel, const QString& text) {
    auto* combo = panel.findChild<QComboBox*>("cropAspect");
    REQUIRE(combo != nullptr);
    const int index = combo->findText(text);
    REQUIRE(index >= 0);
    combo->setCurrentIndex(index);
    emit combo->activated(index);
}

} // namespace

TEST_CASE("The Crop group's buttons announce what they ask for", "[app][panel][crop]") {
    DevelopPanel panel;
    panel.showState(DevelopState{}, PanelContext{});
    std::vector<QString> asked;
    QObject::connect(&panel, &DevelopPanel::cropModeToggled,
                     [&](bool on) { asked.push_back(on ? "crop on" : "crop off"); });
    QObject::connect(&panel, &DevelopPanel::straighteningToggled,
                     [&](bool on) { asked.push_back(on ? "level on" : "level off"); });
    QObject::connect(&panel, &DevelopPanel::turned,
                     [&](bool cw) { asked.push_back(cw ? "right" : "left"); });
    QObject::connect(&panel, &DevelopPanel::flipped,
                     [&](bool h) { asked.push_back(h ? "flip h" : "flip v"); });
    QObject::connect(&panel, &DevelopPanel::orientationSwapped, [&] { asked.push_back("swap"); });
    QObject::connect(&panel, &DevelopPanel::lockToggled,
                     [&](bool on) { asked.push_back(on ? "lock" : "unlock"); });

    buttonOf(panel, "cropMode")->click();
    buttonOf(panel, "cropMode")->click();
    buttonOf(panel, "cropLevel")->click();
    buttonOf(panel, "cropTurnLeft")->click();
    buttonOf(panel, "cropTurnRight")->click();
    buttonOf(panel, "cropFlipHorizontal")->click();
    buttonOf(panel, "cropFlipVertical")->click();
    buttonOf(panel, "cropSwap")->click();
    buttonOf(panel, "cropLock")->click();
    buttonOf(panel, "cropLock")->click();

    const std::vector<QString> expected{"crop on", "crop off", "level on", "left", "right",
                                        "flip h",  "flip v",   "swap",     "lock", "unlock"};
    CHECK(asked == expected);
}

TEST_CASE("The panel shows the crop mode and the level tool without announcing them",
          "[app][panel][crop]") {
    DevelopPanel panel;
    int announced = 0;
    QObject::connect(&panel, &DevelopPanel::cropModeToggled, [&](bool) { ++announced; });
    QObject::connect(&panel, &DevelopPanel::straighteningToggled, [&](bool) { ++announced; });

    panel.setCropMode(true);
    panel.setStraightening(true);
    CHECK(buttonOf(panel, "cropMode")->isChecked());
    CHECK(buttonOf(panel, "cropLevel")->isChecked());
    panel.setCropMode(false);
    panel.setStraightening(false);
    CHECK_FALSE(buttonOf(panel, "cropMode")->isChecked());
    CHECK_FALSE(buttonOf(panel, "cropLevel")->isChecked());
    CHECK(announced == 0);
}

TEST_CASE("A preset of the aspect menu announces its landscape ratio", "[app][panel][crop]") {
    DevelopPanel panel;
    panel.showState(DevelopState{}, PanelContext{});
    std::optional<CropAspect> chosen;
    bool matchOrientation = false;
    QObject::connect(&panel, &DevelopPanel::aspectChosen,
                     [&](const CropAspect& aspect, bool match) {
                         chosen = aspect;
                         matchOrientation = match;
                     });

    chooseAspect(panel, "4:5");
    REQUIRE(chosen);
    REQUIRE(std::holds_alternative<CropRatio>(*chosen));
    CHECK(std::get<CropRatio>(*chosen).widthOverHeight == 1.25);
    CHECK(matchOrientation);

    chooseAspect(panel, "Original");
    CHECK(std::holds_alternative<OriginalCropAspect>(*chosen));
    CHECK_FALSE(matchOrientation);

    chooseAspect(panel, "Free");
    CHECK(std::holds_alternative<FreeCropAspect>(*chosen));
}

TEST_CASE("The Custom entry asks for a ratio and takes it as typed", "[app][panel][crop]") {
    DevelopPanel panel;
    panel.showState(DevelopState{}, PanelContext{});
    std::optional<CropAspect> chosen;
    bool matchOrientation = true;
    QObject::connect(&panel, &DevelopPanel::aspectChosen,
                     [&](const CropAspect& aspect, bool match) {
                         chosen = aspect;
                         matchOrientation = match;
                     });

    SECTION("accepted") {
        QTimer::singleShot(0, [] {
            QWidget* dialog = QApplication::activeModalWidget();
            REQUIRE(dialog != nullptr);
            dialog->findChild<QDoubleSpinBox*>("customAspectWidth")->setValue(4.0);
            dialog->findChild<QDoubleSpinBox*>("customAspectHeight")->setValue(5.0);
            static_cast<QDialog*>(dialog)->accept();
        });
        chooseAspect(panel, "Custom…");
        REQUIRE(chosen);
        CHECK(std::get<CropRatio>(*chosen).widthOverHeight == 0.8);
        CHECK_FALSE(matchOrientation);
    }
    SECTION("cancelled") {
        QTimer::singleShot(0, [] {
            REQUIRE(QApplication::activeModalWidget() != nullptr);
            static_cast<QDialog*>(QApplication::activeModalWidget())->reject();
        });
        chooseAspect(panel, "Custom…");
        CHECK_FALSE(chosen);
        // The menu describes the settings again: free.
        CHECK(panel.findChild<QComboBox*>("cropAspect")->currentText() == "Free");
    }
}

TEST_CASE("The aspect menu and lock show the geometry's aspect", "[app][panel][crop]") {
    DevelopPanel panel;
    auto* combo = panel.findChild<QComboBox*>("cropAspect");
    DevelopState state;

    panel.showState(state, PanelContext{});
    CHECK(combo->currentText() == "Free");
    CHECK_FALSE(buttonOf(panel, "cropLock")->isChecked());

    state.settings.geometry.crop.aspect = OriginalCropAspect{};
    panel.showState(state, PanelContext{});
    CHECK(combo->currentText() == "Original");
    CHECK(buttonOf(panel, "cropLock")->isChecked());

    // A portrait crop of a preset shows the preset.
    state.settings.geometry.crop.aspect = CropRatio{0.8};
    panel.showState(state, PanelContext{});
    CHECK(combo->currentText() == "4:5");

    state.settings.geometry.crop.aspect = CropRatio{2.5};
    panel.showState(state, PanelContext{});
    CHECK(combo->currentText() == "Custom (2.5:1)");
    CHECK(buttonOf(panel, "cropLock")->isChecked());

    state.settings.geometry.crop.aspect = FreeCropAspect{};
    panel.showState(state, PanelContext{});
    CHECK(combo->currentText() == "Free");
}

namespace {

PanelContext sizedContext() {
    PanelContext context;
    context.photo.size = ImageSize{40, 20};
    return context;
}

/// Starts an edit of the row as a drag does, then ticks it to each value.
void drag(SettingSlider* row, std::initializer_list<double> values) {
    emit row->editStarted();
    for (const double value : values) {
        emit row->valueEdited(value);
    }
    emit row->editFinished();
}

} // namespace

TEST_CASE("The Angle row edits the straighten as it appears on screen", "[app][panel][crop]") {
    DevelopPanel panel;
    panel.showState(DevelopState{}, sizedContext());
    std::optional<DevelopState> edited;
    QObject::connect(&panel, &DevelopPanel::stateEdited,
                     [&](const DevelopState& next) { edited = next; });
    SettingSlider* angle = rowOf(panel, "straighten");
    REQUIRE(angle != nullptr);

    drag(angle, {8.0});
    REQUIRE(edited);
    CHECK(edited->settings.geometry.straighten == 8.0);

    // One flip reverses the stored angle's direction on screen.
    DevelopState flipped;
    flipped.settings.geometry.flipHorizontal = true;
    flipped.settings.geometry.straighten = -5.0;
    panel.showState(flipped, sizedContext());
    CHECK(angle->findChild<QDoubleSpinBox*>()->value() == 5.0);
    drag(angle, {8.0});
    CHECK(edited->settings.geometry.straighten == -8.0);
    CHECK(edited->settings.geometry.flipHorizontal);
}

TEST_CASE("Dragging the Angle row back restores the crop", "[app][panel][crop]") {
    DevelopState start;
    start.settings.geometry.crop.rectangle = UprightCropRect{0.05, 0.05, 0.95, 0.95};
    SECTION("not mirrored, and mirrored") {
        const bool mirrored = GENERATE(false, true);
        start.settings.geometry.flipHorizontal = mirrored;
        DevelopPanel panel;
        panel.showState(start, sizedContext());
        std::optional<DevelopState> edited;
        // The owner shows each edit back, as the main window does.
        QObject::connect(&panel, &DevelopPanel::stateEdited, [&](const DevelopState& next) {
            edited = next;
            panel.showState(next, sizedContext());
        });
        SettingSlider* angle = rowOf(panel, "straighten");
        REQUIRE(angle != nullptr);

        emit angle->editStarted();
        emit angle->valueEdited(10.0);
        REQUIRE(edited);
        const auto& tilted = edited->settings.geometry.crop.rectangle;
        REQUIRE(tilted);
        CHECK(tilted->right - tilted->left < 0.9);
        CHECK(displayedStraighten(*edited) == 10.0);

        emit angle->valueEdited(0.0);
        emit angle->editFinished();
        CHECK(edited->settings.geometry.crop.rectangle == start.settings.geometry.crop.rectangle);
        CHECK(edited->settings.geometry.straighten == 0.0);
    }
}

TEST_CASE("Dragging the Angle row on a crop that disagrees with its aspect sets the angle",
          "[app][panel][crop]") {
    DevelopState start;
    start.settings.geometry.crop.rectangle = UprightCropRect{0.05, 0.05, 0.95, 0.95};
    start.settings.geometry.crop.aspect = CropRatio{1.0};
    DevelopPanel panel;
    panel.showState(start, sizedContext());
    std::optional<DevelopState> edited;
    QObject::connect(&panel, &DevelopPanel::stateEdited,
                     [&](const DevelopState& next) { edited = next; });
    SettingSlider* angle = rowOf(panel, "straighten");
    REQUIRE(angle != nullptr);

    CHECK_NOTHROW(drag(angle, {8.0}));
    REQUIRE(edited);
    CHECK(edited->settings.geometry.straighten == 8.0);
    // The crop is snapped to its aspect, which is kept.
    CHECK(edited->settings.geometry.crop.aspect == start.settings.geometry.crop.aspect);
    // The emitted rectangle is on the ratio, in pixels of the straightened frame.
    const auto& rectangle = edited->settings.geometry.crop.rectangle;
    REQUIRE(rectangle);
    const GeometryPlan plan =
        geometryPlanFor(ImageSize{40, 20}, ImageOrientation::Normal, edited->settings.geometry);
    CHECK((rectangle->right - rectangle->left) * plan.uprightWidth ==
          Catch::Approx((rectangle->bottom - rectangle->top) * plan.uprightHeight).epsilon(1e-6));
}

TEST_CASE("Reset returns the geometry to its defaults as one edit", "[app][panel][crop]") {
    DevelopPanel panel;
    QAbstractButton* reset = buttonOf(panel, "cropReset");
    // An unedited photograph holds the defaults, which lock the original aspect.
    PanelContext context;
    context.defaults.geometry.crop.aspect = OriginalCropAspect{};
    DevelopState unedited;
    unedited.settings.geometry = context.defaults.geometry;
    panel.showState(unedited, context);
    CHECK_FALSE(reset->isEnabled());

    DevelopState state = unedited;
    state.settings.tone.exposure = 0.5F;
    state.settings.geometry.rotation = QuarterTurn::Clockwise90;
    state.settings.geometry.straighten = 3.0;
    state.settings.geometry.crop.rectangle = UprightCropRect{0.1, 0.1, 0.9, 0.9};
    state.settings.geometry.crop.aspect = CropRatio{1.5};
    panel.showState(state, context);
    REQUIRE(reset->isEnabled());

    std::vector<QString> events;
    std::optional<DevelopState> edited;
    QObject::connect(&panel, &DevelopPanel::editStarted, [&] { events.push_back("start"); });
    QObject::connect(&panel, &DevelopPanel::stateEdited, [&](const DevelopState& next) {
        events.push_back("edit");
        edited = next;
    });
    QObject::connect(&panel, &DevelopPanel::editFinished, [&] { events.push_back("finish"); });
    reset->click();

    const std::vector<QString> expected{"start", "edit", "finish"};
    CHECK(events == expected);
    REQUIRE(edited);
    CHECK(edited->settings.geometry == context.defaults.geometry);
    CHECK(std::holds_alternative<OriginalCropAspect>(edited->settings.geometry.crop.aspect));
    // Only the geometry went back.
    CHECK(edited->settings.tone.exposure == 0.5F);
}

TEST_CASE("The Crop group's controls leave the focus where it is", "[app][panel][crop]") {
    DevelopPanel panel;
    // In the crop mode the overlay keeps the focus, and with it Enter, Esc, O and X (ADR 040).
    for (const char* name :
         {"cropMode", "cropLevel", "cropLock", "cropSwap", "cropTurnLeft", "cropTurnRight",
          "cropFlipHorizontal", "cropFlipVertical", "cropReset"}) {
        INFO(name);
        REQUIRE(buttonOf(panel, name) != nullptr);
        CHECK(buttonOf(panel, name)->focusPolicy() == Qt::NoFocus);
    }
    CHECK(panel.findChild<QComboBox*>("cropAspect")->focusPolicy() == Qt::NoFocus);
}

TEST_CASE("The crop mode disables every group but Crop", "[app][panel][crop]") {
    DevelopPanel panel;
    panel.showState(DevelopState{}, PanelContext{});
    const auto enabled = [&](const QString& title) {
        for (const auto* group : panel.findChildren<CollapsibleSection*>()) {
            if (group->title() == title) {
                return group->isEnabled();
            }
        }
        FAIL("no group " << title.toStdString());
        return false;
    };
    panel.setCropMode(true);
    CHECK(enabled("Crop"));
    for (const char* title : {"White Balance", "Tone", "Tone Curve", "Colour", "Colour Grading",
                              "Noise Reduction", "Effects"}) {
        INFO(title);
        CHECK_FALSE(enabled(title));
    }
    CHECK_FALSE(buttonOf(panel, "treatmentColour")->isEnabled());
    panel.setCropMode(false);
    CHECK(enabled("Tone"));
    CHECK(buttonOf(panel, "treatmentColour")->isEnabled());
}

TEST_CASE("The panel fits the develop dock's default width", "[app][panel]") {
    // As the window holds it: in a scroll area, as wide as the dock opens, and tall enough
    // to need a vertical scroll bar. Nothing may scroll sideways.
    QScrollArea scroll;
    auto* panel = new DevelopPanel;
    scroll.setWidget(panel);
    scroll.setWidgetResizable(true);
    scroll.setFrameShape(QFrame::NoFrame);
    panel->showState(DevelopState{}, PanelContext{});
    const int width = panel->defaultDockWidth();
    const int scrollBar = scroll.style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr,
                                                      scroll.verticalScrollBar());
    INFO("panel minimum " << panel->minimumSizeHint().width() << ", scroll bar " << scrollBar
                          << ", dock " << width);
    CHECK(panel->minimumSizeHint().width() + scrollBar <= width);

    scroll.resize(width, 400);
    scroll.show();
    QCoreApplication::processEvents();
    CHECK(scroll.verticalScrollBar()->isVisible());
    CHECK(scroll.horizontalScrollBar()->maximum() == 0);
}

TEST_CASE("Every slider keeps its minimum track at the dock's minimum and default width",
          "[app][panel]") {
    for (const bool atMinimum : {true, false}) {
        QScrollArea scroll;
        auto* panel = new DevelopPanel;
        scroll.setWidget(panel);
        scroll.setWidgetResizable(true);
        scroll.setFrameShape(QFrame::NoFrame);
        panel->showState(DevelopState{}, PanelContext{});
        const int width = atMinimum ? panel->minimumDockWidth() : panel->defaultDockWidth();
        INFO((atMinimum ? "minimum " : "default ") << width);
        scroll.resize(width, 400);
        scroll.show();
        QCoreApplication::processEvents();
        CHECK(scroll.verticalScrollBar()->isVisible());
        CHECK(scroll.horizontalScrollBar()->maximum() == 0);
        // A hidden slider is not laid out, and would pass by keeping its minimum: each page of
        // a stack (the HSL group's) is shown in turn, and only the visible sliders are checked.
        const auto stacks = panel->findChildren<QStackedWidget*>();
        CHECK_FALSE(stacks.isEmpty());
        for (QStackedWidget* stack : stacks) {
            for (int page = 0; page < stack->count(); ++page) {
                stack->setCurrentIndex(page);
                QCoreApplication::processEvents();
                CHECK(scroll.horizontalScrollBar()->maximum() == 0);
                int checked = 0;
                for (const QSlider* slider : panel->findChildren<QSlider*>()) {
                    if (slider->objectName() != "slider" || !slider->isVisibleTo(panel)) {
                        continue;
                    }
                    ++checked;
                    INFO("page " << page << ", slider width " << slider->width());
                    CHECK(slider->width() >= SettingSlider::minimumSliderLength);
                }
                CHECK(checked > 0);
            }
        }
    }
}

TEST_CASE("The panel titles its groups as the history names them", "[app][panel][history]") {
    DevelopPanel panel;
    QStringList titles;
    for (const auto* group : panel.findChildren<CollapsibleSection*>()) {
        titles.push_back(group->title());
    }
    for (const SettingGroup group :
         {SettingGroup::Color, SettingGroup::Tone, SettingGroup::Geometry, SettingGroup::Hsl,
          SettingGroup::BlackAndWhite, SettingGroup::ToneCurve, SettingGroup::ColorGrading,
          SettingGroup::Effects, SettingGroup::Detail, SettingGroup::Presence}) {
        INFO(groupDisplayName(group).toStdString());
        CHECK(titles.contains(groupDisplayName(group)));
    }
}

namespace {

/// Forgets what the sections remember, before and after a case, so cases do not meet.
struct CleanSections {
    static void clear() {
        QSettings settings;
        settings.remove("developSections");
    }

    CleanSections() {
        clear();
    }

    ~CleanSections() {
        clear();
    }
};

CollapsibleSection* sectionOf(const DevelopPanel& panel, const QString& id) {
    return panel.findChild<CollapsibleSection*>("section_" + id);
}

QAbstractButton* headerOf(const CollapsibleSection* section) {
    return section->findChild<QAbstractButton*>("sectionHeader");
}

} // namespace

TEST_CASE("The develop groups are open at first and open and close from their title row",
          "[app][panel][sections]") {
    const CleanSections clean;
    DevelopPanel panel;
    panel.show();
    const auto sections = panel.findChildren<CollapsibleSection*>();
    CHECK(sections.size() == 12);
    for (const CollapsibleSection* section : sections) {
        INFO(section->title().toStdString());
        CHECK(section->isOpen());
    }

    CollapsibleSection* tone = sectionOf(panel, "tone");
    REQUIRE(tone != nullptr);
    QAbstractButton* header = headerOf(tone);
    REQUIRE(header != nullptr);
    CHECK(header->text().startsWith(QString(QChar(u'▾'))));
    CHECK(rowOf(panel, "exposure")->isVisible());

    // The whole row takes the click, not only the arrow or the words.
    QTest::mouseClick(header, Qt::LeftButton, Qt::NoModifier,
                      QPoint(header->width() - 3, header->height() / 2));
    CHECK_FALSE(tone->isOpen());
    CHECK_FALSE(rowOf(panel, "exposure")->isVisible());
    CHECK(header->text().startsWith(QString(QChar(u'▸'))));
    // The others are as they were.
    CHECK(sectionOf(panel, "color")->isOpen());

    QTest::mouseClick(header, Qt::LeftButton);
    CHECK(tone->isOpen());
    CHECK(rowOf(panel, "exposure")->isVisible());
}

TEST_CASE("A title row is reached by Tab, flipped by Space, and never takes a click's focus",
          "[app][panel][sections]") {
    const CleanSections clean;
    DevelopPanel panel;
    panel.show();
    CollapsibleSection* tone = sectionOf(panel, "tone");
    QAbstractButton* header = headerOf(tone);
    REQUIRE(header != nullptr);
    // Tab only: a click would take the keys from the photograph or the crop overlay (ADR 040).
    CHECK(header->focusPolicy() == Qt::TabFocus);
    header->setFocus(Qt::TabFocusReason);
    QTest::keyClick(header, Qt::Key_Space);
    CHECK_FALSE(tone->isOpen());
    QTest::keyClick(header, Qt::Key_Space);
    CHECK(tone->isOpen());
}

TEST_CASE("Which groups are closed is kept across runs under the group's identifier",
          "[app][panel][sections]") {
    const CleanSections clean;
    {
        DevelopPanel panel;
        sectionOf(panel, "toneCurve")->setOpen(false);
        sectionOf(panel, "hsl")->setOpen(false);
        sectionOf(panel, "hsl")->setOpen(true);
    }
    // Kept under the stable identifier, not the title, which is translated.
    CHECK(QSettings().value("developSections/toneCurve/open").toBool() == false);
    CHECK(QSettings().value("developSections/hsl/open").toBool() == true);

    DevelopPanel again;
    again.show();
    CHECK_FALSE(sectionOf(again, "toneCurve")->isOpen());
    CHECK_FALSE(again.findChild<CurveEditor*>()->isVisible());
    CHECK(sectionOf(again, "hsl")->isOpen());
    CHECK(sectionOf(again, "tone")->isOpen());
}

TEST_CASE("Closed groups do not narrow the dock", "[app][panel][sections]") {
    const CleanSections clean;
    const DevelopPanel open;
    const int openWidth = open.minimumDockWidth();
    for (CollapsibleSection* section : open.findChildren<CollapsibleSection*>()) {
        section->setOpen(false);
    }
    // A panel built with every group closed, as the next run is, is as wide at least.
    DevelopPanel closed;
    for (const CollapsibleSection* section : closed.findChildren<CollapsibleSection*>()) {
        CHECK_FALSE(section->isOpen());
    }
    CHECK(closed.minimumDockWidth() == openWidth);
}

TEST_CASE("The lens rows report a switch as a negative choice and show what they are given",
          "[app][panel][lens]") {
    DevelopPanel panel;
    auto* distortion = panel.findChild<QCheckBox*>("lensDistortionCheck");
    auto* vignetting = rowOf(panel, "lensVignetting");
    auto* aberration = panel.findChild<QCheckBox*>("lensCaCheck");
    auto* status = panel.findChild<QLabel*>("lensStatus");
    auto* choose = panel.findChild<QPushButton*>("lensChooseButton");
    auto* reset = panel.findChild<QPushButton*>("lensResetButton");
    REQUIRE((distortion && vignetting && aberration && status && choose && reset));

    // A photograph that is not a RAW, or a database still loading: nothing can be set.
    panel.showState(DevelopState{}, PanelContext{});
    CHECK_FALSE(distortion->isEnabled());
    CHECK_FALSE(vignetting->isEnabled());
    LensStatus loading;
    loading.applicable = true;
    loading.loading = true;
    loading.text = "Loading the lens database…";
    panel.showState(DevelopState{}, PanelContext{.lens = loading});
    CHECK_FALSE(distortion->isEnabled());
    CHECK_FALSE(vignetting->isEnabled());
    CHECK_FALSE(choose->isEnabled());
    CHECK(status->text() == loading.text);

    // Ready: the switches follow the negative, and the buttons the status.
    LensStatus ready;
    ready.applicable = true;
    ready.found = true;
    ready.canChoose = true;
    ready.canReset = false;
    ready.text = "lensfun: a lens (recorded)";
    ready.note = "The database was updated.";
    NegativeSettings negative;
    negative.lens.vignettingAmount = profileVignettingAmount;
    panel.showState(DevelopState{}, PanelContext{.negative = negative, .lens = ready});
    CHECK(distortion->isEnabled());
    CHECK_FALSE(distortion->isChecked());
    CHECK(vignetting->isEnabled());
    CHECK(vignetting->findChild<QDoubleSpinBox*>()->value() == profileVignettingAmount);
    CHECK(choose->isEnabled());
    CHECK_FALSE(reset->isEnabled());
    CHECK_FALSE(panel.findChild<QLabel*>("lensNote")->isHidden());

    std::optional<NegativeSettings> chosen;
    QObject::connect(&panel, &DevelopPanel::negativeChosen,
                     [&](const NegativeSettings& next) { chosen = next; });
    distortion->click();
    REQUIRE(chosen.has_value());
    // The choice keeps the other values as last shown; the window shows the result.
    CHECK(chosen->lens.distortion);
    CHECK(chosen->lens.vignettingAmount == profileVignettingAmount);
    CHECK_FALSE(chosen->lens.lateralCa);
    // The panel holds no state of its own: until the window shows it, it is as it was.
    CHECK_FALSE(distortion->isChecked());

    bool chooseAsked = false;
    bool resetAsked = false;
    QObject::connect(&panel, &DevelopPanel::chooseLensRequested, [&] { chooseAsked = true; });
    QObject::connect(&panel, &DevelopPanel::resetLensRequested, [&] { resetAsked = true; });
    choose->click();
    CHECK(chooseAsked);
    ready.canReset = true;
    panel.showState(DevelopState{}, PanelContext{.negative = negative, .lens = ready});
    reset->click();
    CHECK(resetAsked);
}

TEST_CASE("The vignetting row is a slider over the profile's amount, a drag being one edit",
          "[app][panel][lens]") {
    DevelopPanel panel;
    SettingSlider* row = rowOf(panel, "lensVignetting");
    REQUIRE(row != nullptr);
    auto* slider = row->findChild<QSlider*>("slider");
    auto* spin = row->findChild<QDoubleSpinBox*>();
    REQUIRE((slider && spin));
    CHECK(panel.findChild<QCheckBox*>("lensVignettingCheck") == nullptr);

    // 0 to 150 in steps of 1, shown in percent, none by default.
    CHECK(spin->minimum() == minimumVignettingAmount);
    CHECK(spin->maximum() == maximumVignettingAmount);
    CHECK(spin->singleStep() == 1.0);
    CHECK(spin->decimals() == 0);
    CHECK(spin->suffix().contains('%'));
    CHECK(slider->minimum() == 0);
    CHECK(slider->maximum() == 150);
    CHECK(row->defaultValue() == minimumVignettingAmount);
    CHECK(spin->value() == 0.0);
    CHECK_FALSE(slider->toolTip().isEmpty());

    LensStatus ready;
    ready.applicable = true;
    NegativeSettings negative;
    negative.lens.distortion = true;
    panel.showState(DevelopState{}, PanelContext{.negative = negative, .lens = ready});
    REQUIRE(row->isEnabled());

    int started = 0;
    int finished = 0;
    std::vector<NegativeSettings> moves;
    int chosen = 0;
    QObject::connect(&panel, &DevelopPanel::editStarted, [&] { ++started; });
    QObject::connect(&panel, &DevelopPanel::editFinished, [&] { ++finished; });
    QObject::connect(&panel, &DevelopPanel::negativeEdited,
                     [&](const NegativeSettings& next) { moves.push_back(next); });
    QObject::connect(&panel, &DevelopPanel::negativeChosen,
                     [&](const NegativeSettings&) { ++chosen; });
    QObject::connect(&panel, &DevelopPanel::stateEdited, [&](const DevelopState&) { FAIL(); });

    drag(row, {30.0, 60.0});
    CHECK(started == 1);
    CHECK(finished == 1);
    CHECK(chosen == 0);
    REQUIRE(moves.size() == 2);
    CHECK(moves[0].lens.vignettingAmount == 30.0F);
    CHECK(moves[1].lens.vignettingAmount == 60.0F);
    // The other settings are as last shown.
    CHECK(moves[1].lens.distortion);

    // The window shows the settings again; the slider follows without a signal.
    negative.lens.vignettingAmount = 60.0F;
    panel.showState(DevelopState{}, PanelContext{.negative = negative, .lens = ready});
    CHECK(spin->value() == 60.0);
    CHECK(moves.size() == 2);

    // Not a RAW, or the database still loading: it cannot be set.
    panel.showState(DevelopState{}, PanelContext{.negative = negative});
    CHECK_FALSE(row->isEnabled());
    ready.loading = true;
    panel.showState(DevelopState{}, PanelContext{.negative = negative, .lens = ready});
    CHECK_FALSE(row->isEnabled());
}

namespace {

/// Gives the base look combo of a panel.
QComboBox* baseLookCombo(const DevelopPanel& panel) {
    return panel.findChild<QComboBox*>("baseLookCombo");
}

/// Lists the ids a combo offers.
std::vector<QString> idsOf(const QComboBox& combo) {
    std::vector<QString> ids;
    for (int i = 0; i < combo.count(); ++i) {
        ids.push_back(combo.itemData(i).toString());
    }
    return ids;
}

} // namespace

TEST_CASE("The Base Look combo offers the looks and shows the photograph's own",
          "[app][panel][baselook]") {
    DevelopPanel panel;
    DevelopState state;
    state.settings.tone.baseLook.token = "standard";
    panel.showState(state, PanelContext{});
    QComboBox* combo = baseLookCombo(panel);
    REQUIRE(combo != nullptr);
    CHECK(idsOf(*combo) == std::vector<QString>{"linear", "standard"});
    CHECK(combo->currentData().toString() == "standard");
    CHECK(combo->currentText() == "Standard");

    // A look from a newer build is shown, not hidden, and not offered to the next photograph.
    state.settings.tone.baseLook.token = "standard-9";
    panel.showState(state, PanelContext{});
    CHECK(idsOf(*combo) == std::vector<QString>{"linear", "standard", "standard-9"});
    CHECK(combo->currentData().toString() == "standard-9");
    CHECK(combo->currentText().contains("unknown"));
    state.settings.tone.baseLook.token = "linear";
    panel.showState(state, PanelContext{});
    CHECK(idsOf(*combo) == std::vector<QString>{"linear", "standard"});
}

TEST_CASE("Choosing a base look is one edit that touches nothing else", "[app][panel][baselook]") {
    DevelopPanel panel;
    DevelopState state;
    state.settings.tone.baseLook.token = "linear";
    state.settings.tone.exposure = 0.5F;
    panel.showState(state, PanelContext{});
    std::vector<char> events;
    std::optional<DevelopState> edited;
    QObject::connect(&panel, &DevelopPanel::editStarted, [&] { events.push_back('S'); });
    QObject::connect(&panel, &DevelopPanel::stateEdited, [&](const DevelopState& next) {
        events.push_back('E');
        edited = next;
    });
    QObject::connect(&panel, &DevelopPanel::editFinished, [&] { events.push_back('F'); });

    QComboBox* combo = baseLookCombo(panel);
    REQUIRE(combo != nullptr);
    const int standard = combo->findData("standard");
    REQUIRE(standard >= 0);
    emit combo->activated(standard);
    CHECK(events == std::vector<char>{'S', 'E', 'F'});
    REQUIRE(edited);
    DevelopState expected = state;
    expected.settings.tone.baseLook.token = "standard";
    CHECK(*edited == expected);

    // The look already shown is no edit.
    events.clear();
    panel.showState(*edited, PanelContext{});
    emit combo->activated(combo->findData("standard"));
    CHECK(events.empty());
}

TEST_CASE("A double-click on the Base Look label resets to the photograph's default",
          "[app][panel][baselook]") {
    DevelopPanel panel;
    panel.show();
    DevelopState state;
    state.settings.tone.baseLook.token = "linear";
    PanelContext context;
    context.defaults.tone.baseLook.token = "standard";
    panel.showState(state, context);
    std::optional<DevelopState> edited;
    QObject::connect(&panel, &DevelopPanel::stateEdited,
                     [&](const DevelopState& next) { edited = next; });
    auto* label = panel.findChild<QLabel*>("baseLookLabel");
    REQUIRE(label != nullptr);
    QTest::mouseDClick(label, Qt::LeftButton);
    REQUIRE(edited);
    CHECK(edited->settings.tone.baseLook.token == "standard");
}

TEST_CASE("A camera JPEG has no Base Look row, and a RAW does", "[app][panel][baselook]") {
    DevelopPanel panel;
    panel.show();
    auto* row = panel.findChild<QWidget*>("baseLookRow");
    REQUIRE(row != nullptr);
    panel.showState(DevelopState{}, PanelContext{});
    CHECK(row->isVisible());
    PanelContext jpeg;
    jpeg.raw = false;
    panel.showState(DevelopState{}, jpeg);
    CHECK_FALSE(row->isVisible());
    CHECK_FALSE(panel.findChild<CurveEditor*>("curveEditor")->hasBaseCurveOverlay());
}

TEST_CASE("The curve editor shows the base look's curve on the luma plot",
          "[app][panel][baselook]") {
    DevelopPanel panel;
    DevelopState state;
    state.settings.tone.baseLook.token = "standard";
    panel.showState(state, PanelContext{});
    auto* editor = panel.findChild<CurveEditor*>("curveEditor");
    REQUIRE(editor != nullptr);
    CHECK(editor->hasBaseCurveOverlay());
    state.settings.tone.baseLook.token = "linear";
    panel.showState(state, PanelContext{});
    CHECK_FALSE(editor->hasBaseCurveOverlay());
}
