#include "DeleteSettingsDialog.h"

#include <QDialogButtonBox>
#include <QLabel>
#include <QPushButton>
#include <QRadioButton>
#include <QVBoxLayout>

namespace arraw::app {

DeleteSettingsDialog::DeleteSettingsDialog(std::size_t count, const QString& name,
                                           const QString& discardsEdits, QWidget* parent)
    : QDialog(parent) {
    setObjectName(QStringLiteral("deleteSettingsDialog"));
    setWindowTitle(tr("Delete Settings"));
    auto* layout = new QVBoxLayout(this);

    auto* question = new QLabel(
        count == 1 ? tr("Delete arraw settings of %1?").arg(name)
                   : tr("Delete arraw settings of %n photo(s)?", nullptr, static_cast<int>(count)),
        this);
    question->setObjectName(QStringLiteral("deleteSettingsQuestion"));
    QFont font = question->font();
    font.setBold(true);
    question->setFont(font);
    layout->addWidget(question);

    QString detail = tr("The old sidecars are moved to the trash.");
    if (!discardsEdits.isEmpty()) {
        detail += ' ' + tr("%1 is open: its undo history and any unsaved edits are discarded too.")
                            .arg(discardsEdits);
    }
    auto* note = new QLabel(detail, this);
    note->setWordWrap(true);
    layout->addWidget(note);

    active_ = new QRadioButton(tr("Active settings only"), this);
    active_->setObjectName(QStringLiteral("deleteSettingsActiveOption"));
    active_->setToolTip(
        tr("The settings, masks and spots go back to defaults and the photo reads as "
           "unedited. Snapshots and the demosaic and lens choices stay."));
    active_->setChecked(true);
    everything_ = new QRadioButton(tr("Everything arraw wrote"), this);
    everything_->setObjectName(QStringLiteral("deleteSettingsEverythingOption"));
    everything_->setToolTip(tr("Also deletes every snapshot and the demosaic and lens choices."));
    layout->addWidget(active_);
    layout->addWidget(everything_);
    auto* stays = new QLabel(
        tr("Rating, colour label and what other programs wrote in the sidecar always stay."), this);
    stays->setWordWrap(true);
    layout->addWidget(stays);

    auto* buttons = new QDialogButtonBox(this);
    QPushButton* remove = buttons->addButton(tr("Delete"), QDialogButtonBox::AcceptRole);
    remove->setObjectName(QStringLiteral("deleteSettingsDeleteButton"));
    QPushButton* cancel = buttons->addButton(QDialogButtonBox::Cancel);
    // Cancel is the default: the deletion cannot be undone, so Enter must not confirm it.
    remove->setAutoDefault(false);
    cancel->setAutoDefault(true);
    cancel->setDefault(true);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
}

SettingsDeletion DeleteSettingsDialog::scope() const {
    return everything_->isChecked() ? SettingsDeletion::Everything : SettingsDeletion::Active;
}

} // namespace arraw::app
