#pragma once

#include <ExternalTools.h>

#include <QDialog>
#include <QString>
#include <QStringList>

#include <cstddef>

class QComboBox;
class QLabel;

namespace arraw::app {

/// @brief Dialog choosing how an external tool is given its frames, and which shot leads.
///
/// Offers the modes the tool accepts, the tool's default selected, and says what each means.
class ExternalToolRunDialog : public QDialog {
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(ExternalToolRunDialog)
public:
    /// @brief Builds the dialog.
    /// @param tool Tool to run; its modes are offered.
    /// @param names File names of the shots to merge, in the order they are given to the tool.
    /// @param reference Index in @p names of the shot selected as the reference.
    /// @param parent Owning widget.
    ExternalToolRunDialog(const ExternalTool& tool, const QStringList& names, std::size_t reference,
                          QWidget* parent = nullptr);

    /// @brief Gives the mode chosen.
    /// @return One of the tool's modes.
    [[nodiscard]] FrameMode mode() const;

    /// @brief Gives the reference chosen.
    /// @return Index of the shot, as in the names given.
    [[nodiscard]] std::size_t reference() const;

    /// @brief Names a mode for a person.
    /// @param mode Mode to name.
    /// @return A short name such as "Apply settings".
    [[nodiscard]] static QString titleOf(FrameMode mode);

    /// @brief Says what a mode hands to the tool.
    /// @param mode Mode to describe.
    /// @return A sentence.
    [[nodiscard]] static QString descriptionOf(FrameMode mode);

private:
    /// @brief Shows what the chosen mode means.
    void updateDescription();

    QComboBox* modes_ = nullptr;
    QComboBox* references_ = nullptr;
    QLabel* description_ = nullptr;
};

} // namespace arraw::app
