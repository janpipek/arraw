#include "SpotsModel.h"

#include "SpotPresentation.h"

namespace arraw::app {

namespace {

bool sameIds(const DevelopState& a, const DevelopState& b) {
    if (a.spots.size() != b.spots.size()) {
        return false;
    }
    for (std::size_t index = 0; index < a.spots.size(); ++index) {
        if (a.spots[index].id != b.spots[index].id) {
            return false;
        }
    }
    return true;
}

} // namespace

SpotsModel::SpotsModel(QObject* parent) : QAbstractListModel(parent) {}

void SpotsModel::setState(const DevelopState& state) {
    if (sameIds(state_, state)) {
        state_ = state;
        if (!state_.spots.empty()) {
            emit dataChanged(index(0), index(rowCount() - 1));
        }
        return;
    }
    beginResetModel();
    state_ = state;
    endResetModel();
}

std::optional<SpotId> SpotsModel::idAt(int row) const {
    if (row < 0 || row >= rowCount()) {
        return std::nullopt;
    }
    return state_.spots[static_cast<std::size_t>(row)].id;
}

int SpotsModel::rowOf(SpotId id) const {
    for (std::size_t row = 0; row < state_.spots.size(); ++row) {
        if (state_.spots[row].id == id) {
            return static_cast<int>(row);
        }
    }
    return -1;
}

int SpotsModel::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : static_cast<int>(state_.spots.size());
}

QVariant SpotsModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= rowCount()) {
        return {};
    }
    const Spot& spot = state_.spots[static_cast<std::size_t>(index.row())];
    switch (role) {
    case Qt::DisplayRole:
        return tr("%1 · %2").arg(spotDisplayName(state_, spot.id), spotModeDisplayName(spot.mode));
    case IdRole:
        return spot.id.value;
    case ModeRole:
        return static_cast<int>(spot.mode);
    default:
        return {};
    }
}

Qt::ItemFlags SpotsModel::flags(const QModelIndex& index) const {
    if (!index.isValid()) {
        return Qt::NoItemFlags;
    }
    return Qt::ItemIsEnabled | Qt::ItemIsSelectable;
}

} // namespace arraw::app
