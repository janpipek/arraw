#pragma once

#include <DevelopState.h>
#include <Spots.h>

#include <QAbstractListModel>

#include <optional>

namespace arraw::app {

/// @brief A state's spots as a list, in the order they are removed in (ADR 058).
///
/// The model shows and never edits. Display is "Spot N · Heal", the place in the list and the
/// mode.
class SpotsModel : public QAbstractListModel {
    Q_OBJECT

public:
    /// @brief Roles beyond Qt's.
    enum Role {
        IdRole = Qt::UserRole + 1, ///< The spot's id number (`uint`).
        ModeRole,                  ///< The spot's mode as `int(SpotMode)`.
    };

    /// @brief Makes an empty model.
    explicit SpotsModel(QObject* parent = nullptr);

    /// @brief Shows a state's spots.
    ///
    /// When the ids and their order are those shown, only the rows' data changes, so that a view
    /// keeps its selection; otherwise the model resets.
    void setState(const DevelopState& state);

    /// @brief Gives the id of the spot in a row.
    [[nodiscard]] std::optional<SpotId> idAt(int row) const;

    /// @brief Gives the row of a spot, or -1 if it is not shown.
    [[nodiscard]] int rowOf(SpotId id) const;

    /// @brief Gives the number of spots.
    [[nodiscard]] int rowCount(const QModelIndex& parent = {}) const override;

    /// @brief Gives a row's data.
    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;

    /// @brief Gives the item flags: selectable and enabled.
    [[nodiscard]] Qt::ItemFlags flags(const QModelIndex& index) const override;

private:
    DevelopState state_;
};

} // namespace arraw::app
