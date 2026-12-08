#include "RowList.h"

#include <QAbstractItemDelegate>
#include <QSizePolicy>
#include <QStandardItemModel>
#include <QStyleOptionViewItem>

#include <algorithm>

namespace arraw::app {

namespace {

/// Rows of the list shown where the tab has the height for them.
constexpr int preferredRows = 10;

} // namespace

RowList::RowList(int minimumRows, bool checkable, QWidget* parent)
    : QListView(parent), minimumRows_(std::min(minimumRows, preferredRows)), checkable_(checkable) {
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Maximum);
}

QSize RowList::sizeHint() const {
    return {QListView::sizeHint().width(), heightOfRows(preferredRows)};
}

QSize RowList::minimumSizeHint() const {
    return {QListView::minimumSizeHint().width(), heightOfRows(minimumRows_)};
}

int RowList::heightOfRows(int rows) const {
    // A sample row, not one of the model's, so that the first item does not move what is below.
    QStandardItemModel sample(1, 1);
    auto* item = new QStandardItem(QStringLiteral("Ag"));
    if (checkable_) {
        item->setCheckable(true);
    }
    sample.setItem(0, item);
    ensurePolished();
    QStyleOptionViewItem option;
    initViewItemOption(&option);
    const int rowHeight = itemDelegate()->sizeHint(option, sample.index(0, 0)).height();
    return rows * rowHeight + 2 * frameWidth();
}

} // namespace arraw::app
