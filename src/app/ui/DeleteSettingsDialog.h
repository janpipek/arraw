#pragma once

#include <Sidecar.h>

#include <QDialog>
#include <QString>

class QRadioButton;

namespace arraw::app {

/// @brief Question that asks whether, and how much of, the arraw settings of shots to delete.
///
/// Offers the two scopes of ::arraw::SettingsDeletion as radio buttons, the first checked, and
/// Delete and Cancel buttons; Cancel is the default, so that Enter does not delete.
class DeleteSettingsDialog : public QDialog {
    Q_OBJECT

public:
    /// @brief Makes the dialog.
    /// @param count Number of shots it is about.
    /// @param name File name of the shot when @p count is one.
    /// @param discardsEdits Name of the open photograph whose unsaved edits the deletion
    /// discards, or empty when it discards none.
    /// @param parent Window it belongs to.
    DeleteSettingsDialog(std::size_t count, const QString& name, const QString& discardsEdits,
                         QWidget* parent);

    /// @brief Scope the photographer chose.
    [[nodiscard]] SettingsDeletion scope() const;

private:
    QRadioButton* active_ = nullptr;     ///< The Active choice.
    QRadioButton* everything_ = nullptr; ///< The Everything choice.
};

} // namespace arraw::app
