#include "HistoryModel.h"
#include "SettingPresentation.h"
#include "support/LocalAdjustmentStates.h"

#include <DevelopState.h>
#include <EditSession.h>
#include <LocalAdjustmentEdits.h>
#include <SpotEdits.h>

#include <QCoreApplication>
#include <QRegularExpression>
#include <QString>

#include <catch2/catch_test_macros.hpp>

#include <optional>
#include <vector>

using namespace arraw;
using namespace arraw::app;

/// The History dock's list: its wording, order and roles (src/app/HistoryModel.h).

namespace {

/// A history from the opening state and the steps after it, each made by a change to the one
/// before.
struct Built {
    std::vector<HistoryStep> steps{HistoryStep{DevelopState{}, EditOrigin::Opened, {}, {}}};

    template <class Change>
    Built& then(Change change, EditOrigin origin = EditOrigin::Edit, std::string detail = {}) {
        DevelopState next = steps.back().state;
        change(next.settings);
        steps.push_back(HistoryStep{next, origin, std::move(detail), steps.back().negative});
        return *this;
    }
};

QString textAt(const HistoryModel& model, std::size_t index) {
    return model.index(model.rowOfIndex(index)).data(Qt::DisplayRole).toString();
}

} // namespace

TEST_CASE("Each origin has its own wording", "[app][history]") {
    Built built;
    built.then([](DevelopSettings& s) { s.tone.exposure = 1.0F; }, EditOrigin::Paste)
        .then([](DevelopSettings& s) { s.tone.contrast = 10.0F; }, EditOrigin::Preset, "Punchy")
        .then([](DevelopSettings&) {}, EditOrigin::Reset)
        .then([](DevelopSettings& s) { s.geometry.flipHorizontal = true; }, EditOrigin::Crop);
    HistoryModel model;
    model.setHistory(built.steps, 4, DevelopState{}, {}, std::nullopt);

    CHECK(textAt(model, 0) == "Opened");
    CHECK(textAt(model, 1) == "Paste Settings");
    CHECK(textAt(model, 2) == "Preset: Punchy");
    CHECK(textAt(model, 3) == "Reset");
    CHECK(textAt(model, 4) == "Crop");
}

TEST_CASE("A reset with the detail All is named Reset All", "[app][history]") {
    Built built;
    built.then([](DevelopSettings& s) { s.tone.exposure = 1.0F; }, EditOrigin::Reset,
               std::string(resetAllDetail));
    HistoryModel model;
    model.setHistory(built.steps, 1, DevelopState{}, {}, std::nullopt);
    CHECK(textAt(model, 1) == "Reset All");
}

TEST_CASE("An edit of one setting names it with its value", "[app][history]") {
    Built built;
    built.then([](DevelopSettings& s) { s.tone.exposure = 0.5F; })
        .then([](DevelopSettings& s) { s.tone.exposure = -1.25F; })
        .then([](DevelopSettings& s) { s.color.saturation = 12.0F; });
    HistoryModel model;
    model.setHistory(built.steps, 3, DevelopState{}, {}, std::nullopt);

    CHECK(textAt(model, 1) == "Exposure +0.50 EV");
    CHECK(textAt(model, 2) == "Exposure -1.25 EV");
    CHECK(textAt(model, 3).startsWith("Saturation "));
}

TEST_CASE("A change of base look names the look", "[app][history][baselook]") {
    Built built;
    built.then([](DevelopSettings& s) { s.tone.baseLook = BaseLookId{"standard"}; });
    HistoryModel model;
    model.setHistory(built.steps, 1, DevelopState{}, {}, std::nullopt);
    CHECK(textAt(model, 1) == "Base look: Standard");
}

TEST_CASE("An edit of one setting without a number gives just its name", "[app][history]") {
    Built built;
    built.then([](DevelopSettings& s) { s.geometry.flipVertical = true; });
    HistoryModel model;
    model.setHistory(built.steps, 1, DevelopState{}, {}, std::nullopt);

    const QString text = textAt(model, 1);
    CHECK_FALSE(text.isEmpty());
    CHECK_FALSE(text.contains(QRegularExpression("[0-9]")));
}

TEST_CASE("The straighten is worded as the panel shows it", "[app][history]") {
    DevelopState flipped;
    flipped.settings.geometry.flipHorizontal = true;
    DevelopState straightened = flipped;
    // One flip reverses the stored angle: +2 degrees on screen is stored as -2.
    straightened.settings.geometry.straighten = -2.0;
    const std::vector<HistoryStep> steps{{flipped, EditOrigin::Opened, {}},
                                         {straightened, EditOrigin::Edit, {}}};
    HistoryModel model;
    model.setHistory(steps, 1, flipped, {}, std::nullopt);

    CHECK(textAt(model, 1).contains("+2.0"));
    CHECK_FALSE(textAt(model, 1).contains("-2.0"));
}

TEST_CASE("A reset names the group it reset", "[app][history]") {
    Built built;
    built.then([](DevelopSettings& s) { s.toneCurve.luma.points = {{0.0F, 0.1F}, {1.0F, 1.0F}}; })
        .then([](DevelopSettings& s) { s.toneCurve = ToneCurveSettings{}; }, EditOrigin::Reset)
        .then(
            [](DevelopSettings& s) {
                s.geometry.flipHorizontal = true;
                s.tone.exposure = 1.0F;
            },
            EditOrigin::Reset);
    HistoryModel model;
    model.setHistory(built.steps, 3, DevelopState{}, {}, std::nullopt);

    CHECK(textAt(model, 2) == "Reset Tone Curve");
    // Two groups at once: nothing to name.
    CHECK(textAt(model, 3) == "Reset");
}

TEST_CASE("An edit of several settings in one group names the group", "[app][history]") {
    Built built;
    built.then([](DevelopSettings& s) {
        s.tone.exposure = 0.5F;
        s.tone.contrast = 20.0F;
    });
    HistoryModel model;
    model.setHistory(built.steps, 1, DevelopState{}, {}, std::nullopt);

    CHECK(textAt(model, 1) == groupDisplayName(SettingGroup::Tone));
    CHECK(textAt(model, 1) == "Tone");
}

TEST_CASE("An edit across groups counts its settings", "[app][history]") {
    Built built;
    built
        .then([](DevelopSettings& s) {
            s.tone.exposure = 0.5F;
            s.color.saturation = 10.0F;
        })
        .then([](DevelopSettings& s) {
            s.tone.contrast = 5.0F;
            s.color.vibrance = 10.0F;
            s.geometry.flipHorizontal = true;
        });
    HistoryModel model;
    model.setHistory(built.steps, 2, DevelopState{}, {}, std::nullopt);

    CHECK(textAt(model, 1) == "2 settings");
    CHECK(textAt(model, 2) == "3 settings");
}

TEST_CASE("An edit that changes nothing is worded plainly", "[app][history]") {
    Built built;
    built.then([](DevelopSettings&) {});
    HistoryModel model;
    model.setHistory(built.steps, 1, DevelopState{}, {}, std::nullopt);

    CHECK(textAt(model, 1) == "Edit");
}

TEST_CASE("Rows run newest first and map to history indices", "[app][history]") {
    Built built;
    built.then([](DevelopSettings& s) { s.tone.exposure = 1.0F; }).then([](DevelopSettings& s) {
        s.tone.contrast = 10.0F;
    });
    HistoryModel model;
    model.setHistory(built.steps, 2, DevelopState{}, {}, std::nullopt);

    REQUIRE(model.rowCount() == 3);
    CHECK(model.index(2).data(Qt::DisplayRole).toString() == "Opened");
    CHECK(model.rowOfIndex(0) == 2);
    CHECK(model.rowOfIndex(2) == 0);
    CHECK(model.indexOfRow(0) == 2);
    CHECK(model.indexOfRow(2) == 0);
    CHECK(model.indexOfRow(model.rowOfIndex(1)) == 1);
}

TEST_CASE("Rows say whether they are current, redoable or saved", "[app][history]") {
    Built built;
    built.then([](DevelopSettings& s) { s.tone.exposure = 1.0F; }).then([](DevelopSettings& s) {
        s.tone.contrast = 10.0F;
    });
    HistoryModel model;
    // Gone back to the first edit, which is what is on disk.
    model.setHistory(built.steps, 1, built.steps[1].state, built.steps[1].negative, std::nullopt);

    const auto flag = [&](std::size_t index, int role) {
        return model.index(model.rowOfIndex(index)).data(role).toBool();
    };
    CHECK_FALSE(flag(0, HistoryModel::CurrentRole));
    CHECK(flag(1, HistoryModel::CurrentRole));
    CHECK_FALSE(flag(2, HistoryModel::CurrentRole));

    CHECK_FALSE(flag(0, HistoryModel::RedoableRole));
    CHECK_FALSE(flag(1, HistoryModel::RedoableRole));
    CHECK(flag(2, HistoryModel::RedoableRole));

    CHECK_FALSE(flag(0, HistoryModel::SavedRole));
    CHECK(flag(1, HistoryModel::SavedRole));
    CHECK_FALSE(flag(2, HistoryModel::SavedRole));
}

TEST_CASE("Clearing the model leaves no rows", "[app][history]") {
    Built built;
    HistoryModel model;
    model.setHistory(built.steps, 0, DevelopState{}, {}, std::nullopt);
    CHECK(model.rowCount() == 1);
    model.clear();
    CHECK(model.rowCount() == 0);
}

// Masks

namespace {

/// A history over states, each a change to the one before; the first is the opening state.
struct BuiltStates {
    std::vector<HistoryStep> steps;

    explicit BuiltStates(DevelopState first = {}) {
        steps.push_back({std::move(first), EditOrigin::Opened, {}});
    }

    BuiltStates& then(DevelopState next, EditOrigin origin = EditOrigin::Edit) {
        steps.push_back({std::move(next), origin, {}});
        return *this;
    }

    const DevelopState& last() const {
        return steps.back().state;
    }

    QString textOfLast() const {
        HistoryModel model;
        model.setHistory(steps, steps.size() - 1, DevelopState{}, {}, std::nullopt);
        return textAt(model, steps.size() - 1);
    }
};

LocalAdjustmentId idOf(const DevelopState& state, std::size_t index) {
    return state.localAdjustments.at(index).id;
}

} // namespace

TEST_CASE("Adding and removing a mask name it by kind and place", "[app][history][local]") {
    BuiltStates built;
    built.then(withLocalAdjustmentAdded(built.last(), RadialMask{}));
    CHECK(built.textOfLast() == "Add Radial 1");
    built.then(withLocalAdjustmentAdded(built.last(), LinearMask{}));
    CHECK(built.textOfLast() == "Add Linear 1");
    built.then(withLocalAdjustmentAdded(built.last(), LinearMask{}));
    CHECK(built.textOfLast() == "Add Linear 2");
    // The name of a mask that goes is the one it had in the state before.
    built.then(withLocalAdjustmentRemoved(built.last(), idOf(built.last(), 1)));
    CHECK(built.textOfLast() == "Remove Linear 1");
    built.then(withLocalAdjustmentRemoved(built.last(), idOf(built.last(), 1)));
    // The second linear mask became the first when the first went.
    CHECK(built.textOfLast() == "Remove Linear 1");
    built.then(withLocalAdjustmentRemoved(built.last(), idOf(built.last(), 0)));
    CHECK(built.textOfLast() == "Remove Radial 1");
}

TEST_CASE("A named mask is worded by its name", "[app][history][local]") {
    BuiltStates built{withLocalAdjustmentAdded(DevelopState{}, LinearMask{})};
    const LocalAdjustmentId id = idOf(built.last(), 0);
    built.then(withLocalAdjustmentRenamed(built.last(), id, "Sky"));
    CHECK(built.textOfLast() == "Rename Sky");
    built.then(withLocalDelta(built.last(), id, "exposure", 0.5));
    CHECK(built.textOfLast() == "Sky: Exposure +0.50 EV");
    built.then(withLocalAdjustmentRemoved(built.last(), id));
    CHECK(built.textOfLast() == "Remove Sky");
}

TEST_CASE("One delta of a mask is worded with its control and value", "[app][history][local]") {
    BuiltStates built{withLocalAdjustmentAdded(
        withLocalAdjustmentAdded(DevelopState{}, LinearMask{}), LinearMask{})};
    const LocalAdjustmentId second = idOf(built.last(), 1);

    built.then(withLocalDelta(built.last(), second, "exposure", 0.5));
    CHECK(built.textOfLast() == "Linear 2: Exposure +0.50 EV");
    built.then(withLocalDelta(built.last(), second, "exposure", -1.25));
    CHECK(built.textOfLast() == "Linear 2: Exposure -1.25 EV");
    built.then(withLocalDelta(built.last(), second, "dehaze", 20.0));
    CHECK(built.textOfLast() == "Linear 2: Dehaze +20");
    built.then(withLocalDelta(built.last(), second, "shadows", -35.0));
    CHECK(built.textOfLast() == "Linear 2: Shadows -35");
    built.then(withLocalDelta(built.last(), second, "relativeTemperature", 40.0));
    CHECK(built.textOfLast() == "Linear 2: Temp +40");
    built.then(withLocalDelta(built.last(), second, "relativeTint", -8.0));
    CHECK(built.textOfLast() == "Linear 2: Tint -8");
    built.then(withLocalDelta(built.last(), second, "vibrance", 12.0));
    CHECK(built.textOfLast().startsWith("Linear 2: Vibrance +12"));
    built.then(withLocalDelta(built.last(), second, "vibrance", 0.0));
    CHECK(built.textOfLast().startsWith("Linear 2: Vibrance 0"));
}

TEST_CASE("Every local control has wording", "[app][history][local]") {
    for (const LocalDescriptor& row : localAdjustmentDescriptors) {
        INFO(row.key);
        BuiltStates built{withLocalAdjustmentAdded(DevelopState{}, LinearMask{})};
        built.then(withLocalDelta(built.last(), idOf(built.last(), 0), row.key, 10.0));
        HistoryModel model;
        model.setHistory(built.steps, 1, DevelopState{}, {}, std::nullopt);
        const QString text = textAt(model, 1);
        CHECK(text.startsWith("Linear 1: "));
        CHECK(text.contains("+"));
    }
}

TEST_CASE("Several deltas of one mask are counted", "[app][history][local]") {
    BuiltStates built{withLocalAdjustmentAdded(DevelopState{}, RadialMask{})};
    const LocalAdjustmentId id = idOf(built.last(), 0);
    DevelopState next = withLocalDelta(built.last(), id, "exposure", 0.5);
    next = withLocalDelta(next, id, "clarity", 10.0);
    built.then(next);
    CHECK(built.textOfLast() == "Radial 1: 2 settings");
}

TEST_CASE("The flags, opacity and handles of a mask have their own wording",
          "[app][history][local]") {
    BuiltStates built{withLocalAdjustmentAdded(DevelopState{}, RadialMask{})};
    const LocalAdjustmentId id = idOf(built.last(), 0);

    built.then(withLocalAdjustmentEnabled(built.last(), id, false));
    CHECK(built.textOfLast() == "Disable Radial 1");
    built.then(withLocalAdjustmentEnabled(built.last(), id, true));
    CHECK(built.textOfLast() == "Enable Radial 1");
    built.then(withLocalAdjustmentInverted(built.last(), id, true));
    CHECK(built.textOfLast() == "Invert Radial 1");
    built.then(withLocalOpacity(built.last(), id, 0.5F));
    CHECK(built.textOfLast() == "Radial 1: Opacity 50%");
    built.then(withLocalShape(built.last(), id, RadialMask{.centre = {0.1F, 0.1F}}));
    CHECK(built.textOfLast() == "Move Radial 1");
    // More than one aspect of the mask at once.
    DevelopState both = withLocalOpacity(built.last(), id, 0.25F);
    both = withLocalDelta(both, id, "exposure", 1.0);
    built.then(both);
    CHECK(built.textOfLast() == "Edit Radial 1");
}

TEST_CASE("Reordering, and several masks at once, are worded", "[app][history][local]") {
    DevelopState three;
    for (int i = 0; i < 3; ++i) {
        three = withLocalAdjustmentAdded(three, i == 1 ? Mask{RadialMask{}} : Mask{LinearMask{}});
    }
    BuiltStates built{three};
    built.then(withLocalAdjustmentReordered(built.last(), idOf(built.last(), 0), 2));
    CHECK(built.textOfLast() == "Reorder Masks");

    DevelopState edited = withLocalDelta(built.last(), idOf(built.last(), 0), "exposure", 1.0);
    edited = withLocalDelta(edited, idOf(edited, 1), "exposure", 1.0);
    built.then(edited);
    CHECK(built.textOfLast() == "2 mask changes");

    BuiltStates added;
    DevelopState two = withLocalAdjustmentAdded(
        withLocalAdjustmentAdded(DevelopState{}, LinearMask{}), RadialMask{});
    added.then(two);
    CHECK(added.textOfLast() == "2 mask changes");
}

TEST_CASE("A step that changes masks and settings counts them together", "[app][history][local]") {
    BuiltStates built;
    DevelopState next = withLocalAdjustmentAdded(built.last(), LinearMask{});
    next.settings.tone.exposure = 1.0F;
    built.then(next);
    CHECK(built.textOfLast() == "2 changes");
}

TEST_CASE("A step that changes settings alone is worded as before", "[app][history][local]") {
    BuiltStates built{test::stateWithMasks()};
    DevelopState next = built.last();
    next.settings.tone.exposure = 0.5F;
    built.then(next);
    CHECK(built.textOfLast() == "Exposure +0.50 EV");
}

TEST_CASE("A brush is worded by its name, and a stroke change is Paint",
          "[app][history][local][brush]") {
    BuiltStates built;
    built.then(withLocalAdjustmentAdded(built.last(), BrushMask{}));
    CHECK(built.textOfLast() == "Add Brush 1");
    const LocalAdjustmentId id = idOf(built.last(), 0);
    built.then(withLocalDelta(built.last(), id, "exposure", 0.5));
    CHECK(built.textOfLast() == "Brush 1: Exposure +0.50 EV");
    Stroke stroke{0.02F, 0.5F, 1.0F, false, {{0.2F, 0.2F}, {0.6F, 0.5F}}};
    built.then(withStrokeAppended(built.last(), id, stroke));
    CHECK(built.textOfLast() == "Paint Brush 1");
    // Strokes and a delta in one step are several aspects.
    DevelopState both = withStrokeAppended(built.last(), id, stroke);
    both = withLocalDelta(both, id, "contrast", 10.0);
    built.then(both);
    CHECK(built.textOfLast() == "Edit Brush 1");
    built.then(withLocalAdjustmentRemoved(built.last(), id));
    CHECK(built.textOfLast() == "Remove Brush 1");
}

TEST_CASE("A negative-only step is worded for the demosaic", "[app][history][negative]") {
    Built built;
    built.then([](DevelopSettings& s) { s.tone.exposure = 1.0F; });
    HistoryStep demosaic = built.steps.back();
    demosaic.negative.demosaic = Demosaic::Vng;
    built.steps.push_back(demosaic);
    HistoryStep both = demosaic;
    both.state.settings.tone.contrast = 10.0F;
    both.negative.demosaic = Demosaic::Dcb;
    built.steps.push_back(both);

    HistoryModel model;
    model.setHistory(built.steps, 3, both.state, both.negative, std::nullopt);
    CHECK(textAt(model, 2) == "Demosaic: VNG");
    CHECK(textAt(model, 3) == "2 changes");

    const auto saved = [&](std::size_t index) {
        return model.index(model.rowOfIndex(index)).data(HistoryModel::SavedRole).toBool();
    };
    // Step 1 has the saved state's exposure only; the negative decides between 2 and 3.
    CHECK(saved(3));
    CHECK_FALSE(saved(2));
}

TEST_CASE("A lens step is worded for the correction and for the lens", "[app][history][lens]") {
    Built built;
    built.then([](DevelopSettings& s) { s.tone.exposure = 1.0F; });
    const RecordedLens kit{.maker = "Canon",
                           .model = "Canon EF-S 18-135mm f/3.5-5.6 IS USM",
                           .cropFactor = 1.6,
                           .origin = LensOrigin::Matched,
                           .database = "2023-11-14T22:13:20Z"};

    // Turning a correction on records the lens in the same step, which is still one change.
    HistoryStep on = built.steps.back();
    on.negative.lens.distortion = true;
    on.negative.lens.lens = kit;
    built.steps.push_back(on);
    HistoryStep off = on;
    off.negative.lens.distortion = false;
    built.steps.push_back(off);
    HistoryStep several = off;
    several.negative.lens.vignettingAmount = profileVignettingAmount;
    several.negative.lens.lateralCa = true;
    built.steps.push_back(several);
    HistoryStep chosen = several;
    chosen.negative.lens.lens->model = "Canon EF 50mm f/1.8 STM";
    built.steps.push_back(chosen);
    HistoryStep mixed = chosen;
    mixed.state.settings.tone.contrast = 10.0F;
    mixed.negative.lens.distortion = true;
    built.steps.push_back(mixed);
    HistoryStep partial = mixed;
    partial.negative.lens.vignettingAmount = 60.0F;
    built.steps.push_back(partial);
    HistoryStep none = partial;
    none.negative.lens.vignettingAmount = 0.0F;
    built.steps.push_back(none);

    HistoryModel model;
    model.setHistory(built.steps, 8, none.state, none.negative, std::nullopt);
    CHECK(textAt(model, 2) == "Lens: distortion on");
    CHECK(textAt(model, 3) == "Lens: distortion off");
    CHECK(textAt(model, 4) == "Lens corrections");
    CHECK(textAt(model, 5) == "Lens: Canon EF 50mm f/1.8 STM");
    CHECK(textAt(model, 6) == "2 changes");
    CHECK(textAt(model, 7) == "Lens: vignetting 60%");
    CHECK(textAt(model, 8) == "Lens: vignetting off");
}

TEST_CASE("A restore step is worded with the snapshot's name", "[app][history]") {
    Built built;
    built.then([](DevelopSettings& s) { s.tone.exposure = 1.0F; }, EditOrigin::Restore, "Warm");
    HistoryModel model;
    model.setHistory(built.steps, 1, DevelopState{}, {}, std::nullopt);

    CHECK(textAt(model, 1) == "Restore snapshot: Warm");
}

TEST_CASE("The saved marker compares the base too", "[app][history]") {
    DevelopState state;
    HistoryStep opened{state, EditOrigin::Opened, {}, {}, std::nullopt};
    HistoryStep based{state, EditOrigin::Restore, "A", {}, SnapshotId{1}};
    const std::vector<HistoryStep> steps{opened, based};
    HistoryModel model;

    model.setHistory(steps, 1, state, {}, SnapshotId{1});
    CHECK_FALSE(model.data(model.index(model.rowOfIndex(0)), HistoryModel::SavedRole).toBool());
    CHECK(model.data(model.index(model.rowOfIndex(1)), HistoryModel::SavedRole).toBool());

    model.setHistory(steps, 1, state, {}, std::nullopt);
    CHECK(model.data(model.index(model.rowOfIndex(0)), HistoryModel::SavedRole).toBool());
    CHECK_FALSE(model.data(model.index(model.rowOfIndex(1)), HistoryModel::SavedRole).toBool());
}

namespace {

/// Spots of a state, the second one in a different place from the first.
DevelopState withTwoSpots() {
    DevelopState state;
    state = withSpotAdded(state, Spot{.destination = {0.2F, 0.2F}, .source = {0.4F, 0.2F}});
    state = withSpotAdded(state, Spot{.destination = {0.6F, 0.6F}, .source = {0.8F, 0.6F}});
    return state;
}

/// How the history words the step from one state to another.
QString wordOf(const DevelopState& before, const DevelopState& after) {
    return wordEdit(HistoryStep{before, EditOrigin::Edit, {}, {}},
                    HistoryStep{after, EditOrigin::Edit, {}, {}});
}

} // namespace

TEST_CASE("Spot edits are named for the spot and the change", "[app][history][spots]") {
    const DevelopState two = withTwoSpots();
    const DevelopState one = withSpotRemoved(two, two.spots[1].id);

    CHECK(wordOf(DevelopState{}, one) == "Add Spot 1");
    CHECK(wordOf(one, two) == "Add Spot 2");
    CHECK(wordOf(two, one) == "Remove Spot 2");

    const SpotId first = two.spots[0].id;
    Spot spot = two.spots[0];
    SECTION("moves") {
        Spot moved = spot;
        moved.destination = {0.3F, 0.3F};
        CHECK(wordOf(two, withSpotReplaced(two, moved)) == "Move Spot 1");
        moved = spot;
        moved.source = {0.5F, 0.3F};
        CHECK(wordOf(two, withSpotReplaced(two, moved)) == "Move Spot 1");
        moved.destination = {0.3F, 0.3F};
        CHECK(wordOf(two, withSpotReplaced(two, moved)) == "Move Spot 1");
    }
    SECTION("a resize that also pulls the source") {
        spot.radius = 0.05F;
        spot.source = {0.45F, 0.2F};
        CHECK(wordOf(two, withSpotReplaced(two, spot)) == "Resize Spot 1");
    }
    SECTION("feather and mode") {
        Spot feathered = spot;
        feathered.feather = 0.4F;
        CHECK(wordOf(two, withSpotReplaced(two, feathered)) == "Spot 1: Feather 40%");
        Spot cloned = spot;
        cloned.mode = SpotMode::Clone;
        CHECK(wordOf(two, withSpotReplaced(two, cloned)) == "Spot 1: Clone");
        cloned.radius = 0.05F;
        CHECK(wordOf(two, withSpotReplaced(two, cloned)) == "Edit Spot 1");
    }
    SECTION("several spots") {
        DevelopState both = two;
        both.spots[0].mode = SpotMode::Clone;
        both.spots[1].mode = SpotMode::Clone;
        CHECK(wordOf(two, both) == "2 spot changes");
    }
    SECTION("a spot with a mask or a setting") {
        DevelopState mixed = withSpotRemoved(two, first);
        mixed = withLocalAdjustmentAdded(mixed, Mask{LinearMask{}});
        CHECK(wordOf(two, mixed) == "2 changes");
        DevelopState setting = withSpotRemoved(two, first);
        setting.settings.tone.exposure = 1.0F;
        CHECK(wordOf(two, setting) == "2 changes");
    }
    SECTION("the counter alone") {
        DevelopState counted = two;
        counted.nextSpotId = SpotId{counted.nextSpotId.value + 5};
        CHECK(wordOf(two, counted) == "Edit");
    }
}

TEST_CASE("Reset All still reads Reset All with spots in the step", "[app][history][spots]") {
    const DevelopState two = withTwoSpots();
    HistoryModel model;
    std::vector<HistoryStep> steps{
        HistoryStep{two, EditOrigin::Opened, {}, {}},
        HistoryStep{DevelopState{}, EditOrigin::Reset, std::string(resetAllDetail), {}}};
    model.setHistory(steps, 1, DevelopState{}, {}, std::nullopt);
    CHECK(textAt(model, 1) == "Reset All");
}
