#pragma once

#include <QListView>
#include <QSize>

namespace arraw::app {

/// @brief List as tall as ten rows, whatever it holds, which a short tab shrinks.
class RowList : public QListView {
public:
    /// @brief Makes a list that shrinks no further than a number of rows.
    /// @param minimumRows Fewest rows shown, at most ten.
    /// @param checkable Whether the rows carry a check box, which can make them taller.
    /// @param parent Owning widget.
    RowList(int minimumRows, bool checkable, QWidget* parent);

    /// @brief Gives the height of ten rows, which is also the most the list takes.
    [[nodiscard]] QSize sizeHint() const override;

    /// @brief Gives the height of the fewest rows.
    [[nodiscard]] QSize minimumSizeHint() const override;

private:
    /// @brief Gives the height that shows a number of rows, whatever the model holds.
    [[nodiscard]] int heightOfRows(int rows) const;

    /// Rows kept before the tab itself scrolls.
    int minimumRows_;

    /// Whether the rows carry a check box.
    bool checkable_;
};

} // namespace arraw::app
