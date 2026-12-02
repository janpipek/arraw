#include "SpotEditing.h"
#include "SpotPresentation.h"
#include "SpotsModel.h"
#include "support/SpotStates.h"
#include "support/TempDir.h"

#include <SpotEdits.h>

#include <QSettings>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <stdexcept>

using namespace arraw;
using namespace arraw::app;

TEST_CASE("The model shows the spots with their place and mode", "[app][spots][model]") {
    SpotsModel model;
    model.setState(test::stateWithSpots());
    REQUIRE(model.rowCount() == 2);
    CHECK(model.index(0).data().toString() == QString::fromUtf8("Spot 1 · Heal"));
    CHECK(model.index(1).data().toString() == QString::fromUtf8("Spot 2 · Clone"));
    CHECK(model.index(1).data(SpotsModel::IdRole).toUInt() == 3U);
    CHECK(model.index(0).data(SpotsModel::ModeRole).toInt() == static_cast<int>(SpotMode::Heal));
    CHECK(model.idAt(1) == SpotId{3});
    CHECK_FALSE(model.idAt(2).has_value());
    CHECK(model.rowOf(SpotId{3}) == 1);
    CHECK(model.rowOf(SpotId{9}) == -1);
    CHECK_FALSE(model.flags(model.index(0)).testFlag(Qt::ItemIsEditable));
}

TEST_CASE("The model resets only when the ids change", "[app][spots][model]") {
    SpotsModel model;
    DevelopState state = test::stateWithSpots();
    model.setState(state);
    int resets = 0;
    int changes = 0;
    QObject::connect(&model, &QAbstractItemModel::modelReset, [&] { ++resets; });
    QObject::connect(&model, &QAbstractItemModel::dataChanged, [&] { ++changes; });

    state.spots[0].mode = SpotMode::Clone;
    model.setState(state);
    CHECK(resets == 0);
    CHECK(changes == 1);
    CHECK(model.index(0).data().toString() == QString::fromUtf8("Spot 1 · Clone"));

    model.setState(withSpotRemoved(state, SpotId{1}));
    CHECK(resets == 1);
}

TEST_CASE("A spot is named for its place in the list", "[app][spots][model]") {
    DevelopState state = test::stateWithSpots();
    CHECK(spotDisplayName(state, SpotId{3}) == "Spot 2");
    state = withSpotRemoved(state, SpotId{1});
    CHECK(spotDisplayName(state, SpotId{3}) == "Spot 1");
    CHECK_THROWS_AS(spotDisplayName(state, SpotId{1}), std::invalid_argument);
}

TEST_CASE("The style of new spots round-trips through the settings", "[app][spots][model]") {
    test::TempDir dir;
    const QString path = QString::fromStdString((dir.path() / "spots.ini").string());
    {
        QSettings store(path, QSettings::IniFormat);
        SpotStyle style;
        style.radius = 0.04F;
        style.feather = 0.25F;
        style.mode = SpotMode::Clone;
        saveSpotStyle(style, store);
    }
    QSettings store(path, QSettings::IniFormat);
    const SpotStyle read = restoreSpotStyle(store);
    CHECK(read.radius == Catch::Approx(0.04F));
    CHECK(read.feather == Catch::Approx(0.25F));
    CHECK(read.mode == SpotMode::Clone);

    store.setValue("spots/radius", 5.0);
    store.setValue("spots/feather", -2.0);
    store.setValue("spots/mode", "blur");
    SpotStyle clamped = restoreSpotStyle(store);
    CHECK(clamped.radius == Catch::Approx(maximumSpotRadius));
    CHECK(clamped.feather == Catch::Approx(0.0F));
    CHECK(clamped.mode == SpotStyle{}.mode);

    store.setValue("spots/radius", "abc");
    CHECK(restoreSpotStyle(store).radius == Catch::Approx(defaultSpotRadius));
}
