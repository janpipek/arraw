#include "ExternalToolRunDialog.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

namespace arraw::app {

QString ExternalToolRunDialog::titleOf(FrameMode mode) {
    switch (mode) {
    case FrameMode::Original:
        return tr("Original files");
    case FrameMode::IgnoreSettings:
        return tr("Ignore settings");
    case FrameMode::ApplySettings:
        return tr("Apply settings");
    case FrameMode::Linear:
        return tr("Linear");
    }
    return {};
}

QString ExternalToolRunDialog::descriptionOf(FrameMode mode) {
    switch (mode) {
    case FrameMode::Original:
        return tr("Each shot's file, unchanged. The result is a picture, not a RAW.");
    case FrameMode::IgnoreSettings:
        return tr("Each shot rendered from its default settings; the edits made to it are "
                  "not used.");
    case FrameMode::ApplySettings:
        return tr("Each shot rendered with its own develop settings, the open shot's unsaved "
                  "edits included.");
    case FrameMode::Linear:
        return tr("Each shot as linear camera-space data, matched in exposure. The result is "
                  "a linear DNG that carries the reference's starting state.");
    }
    return {};
}

ExternalToolRunDialog::ExternalToolRunDialog(const ExternalTool& tool, const QStringList& names,
                                             std::size_t reference, QWidget* parent)
    : QDialog(parent) {
    setWindowTitle(tr("Merge with %1").arg(QString::fromStdString(tool.name)));
    auto* layout = new QVBoxLayout(this);
    auto* form = new QFormLayout;
    layout->addLayout(form);

    modes_ = new QComboBox(this);
    modes_->setObjectName(QStringLiteral("toolModeCombo"));
    for (const FrameMode mode : tool.modes) {
        modes_->addItem(titleOf(mode), static_cast<int>(mode));
        if (mode == tool.defaultMode) {
            modes_->setCurrentIndex(modes_->count() - 1);
        }
    }
    form->addRow(tr("Frames:"), modes_);

    description_ = new QLabel(this);
    description_->setObjectName(QStringLiteral("toolModeDescription"));
    description_->setWordWrap(true);
    form->addRow(QString(), description_);

    references_ = new QComboBox(this);
    references_->setObjectName(QStringLiteral("toolReferenceCombo"));
    references_->addItems(names);
    references_->setCurrentIndex(static_cast<int>(reference));
    form->addRow(tr("Reference:"), references_);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    QPushButton* run = buttons->addButton(tr("Run"), QDialogButtonBox::AcceptRole);
    run->setObjectName(QStringLiteral("toolRunButton"));
    run->setDefault(true);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);

    connect(modes_, &QComboBox::currentIndexChanged, this,
            &ExternalToolRunDialog::updateDescription);
    updateDescription();
}

FrameMode ExternalToolRunDialog::mode() const {
    return static_cast<FrameMode>(modes_->currentData().toInt());
}

std::size_t ExternalToolRunDialog::reference() const {
    return static_cast<std::size_t>(references_->currentIndex());
}

void ExternalToolRunDialog::updateDescription() {
    description_->setText(descriptionOf(mode()));
}

} // namespace arraw::app
