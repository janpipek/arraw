#pragma once

#include <ExternalTools.h>

#include <QDialog>
#include <QString>

#include <array>
#include <string>
#include <vector>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QPushButton;

namespace arraw::app {

/// @brief Dialog listing the external tools and editing the custom ones.
///
/// The built-in tools, and a file tool that a built-in hides, are shown read-only; they can be
/// duplicated into an editable copy. Changes go through the ::arraw::ExternalToolStore as soon
/// as Save is pressed; a tool that ::arraw::validateTool rejects cannot be saved, and the reasons
/// are shown beside the editor. Selecting another tool, Add, Duplicate and Close discard unsaved
/// edits without asking.
class ExternalToolsDialog : public QDialog {
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(ExternalToolsDialog)
public:
    /// @brief Builds the dialog from the tools file.
    /// @param store Store to read and write; it is copied.
    /// @param parent Owning widget.
    explicit ExternalToolsDialog(ExternalToolStore store, QWidget* parent = nullptr);

    /// @brief Turns steps into the text the steps editor shows.
    ///
    /// One argument per line, the program first; a blank line separates the steps.
    /// @param steps Steps to write.
    [[nodiscard]] static QString textOfSteps(const std::vector<ToolStep>& steps);

    /// @brief Reads the steps back from the text of the steps editor.
    /// @param text Text as made by ::arraw::app::ExternalToolsDialog::textOfSteps.
    [[nodiscard]] static std::vector<ToolStep> stepsOfText(const QString& text);

private:
    /// @brief Row of the list: a tool, or an entry of the file this arraw cannot use.
    struct Entry {
        ExternalTool tool;
        bool unusable = false;
        std::string reason; ///< Why an unusable entry cannot be used.
    };

    /// @brief Reads the tools file again and fills the list, selecting a tool by name.
    void reload(const QString& select);

    /// @brief Shows an entry in the editor.
    void showEntry(int row);

    /// @brief Shows a tool in the editor.
    /// @param tool Tool to show.
    /// @param editable Whether the editor accepts changes.
    void showTool(const ExternalTool& tool, bool editable);

    /// @brief Reads the tool from the editor.
    [[nodiscard]] ExternalTool toolOfEditor() const;

    /// @brief Rebuilds the default-mode list from the accepted modes.
    void updateDefaultModes(FrameMode preferred);

    /// @brief Shows the problems and the programs of the edited tool, and enables the buttons.
    void refresh();

    /// @brief Starts a new tool from a draft.
    /// @param draft Tool to show.
    /// @param autoSuffix Whether the suffix follows the name until the user edits it.
    void startDraft(const ExternalTool& draft, bool autoSuffix);

    /// @brief Tells whether a tool of the list, built-in, hidden or unusable included, has a name.
    /// @param name Name to look for, compared as the store does.
    /// @param except Name of the entry being edited, which does not count; may be empty.
    [[nodiscard]] bool nameTaken(const std::string& name, const std::string& except) const;

    /// @brief Gives the first name of "base", "base 2", ... that no tool has.
    [[nodiscard]] std::string freeName(const std::string& base) const;

    /// @brief Writes the edited tool to the store.
    void save();

    /// @brief Removes the selected entry from the store.
    void remove();

    /// @brief Duplicates the selected tool into an editable draft.
    void duplicate();

    ExternalToolStore store_;
    ExternalToolCatalog catalog_;
    std::vector<Entry> entries_;
    std::string originalName_; ///< Name the edited tool is saved under; empty for a draft.
    bool editable_ = false;
    bool stepsLost_ = false; ///< Whether the shown tool's steps do not read back from the editor.
    bool loading_ = false;
    bool suffixAuto_ = false; ///< Whether the suffix follows the name until the user edits it.

    QListWidget* list_ = nullptr;
    QLabel* fileNotice_ = nullptr;
    QLineEdit* name_ = nullptr;
    QComboBox* kind_ = nullptr;
    QPlainTextEdit* steps_ = nullptr;
    QLineEdit* suffix_ = nullptr;
    QLineEdit* extension_ = nullptr;
    std::array<QCheckBox*, 4> modes_{};
    QComboBox* defaultMode_ = nullptr;
    QComboBox* depth_ = nullptr;
    QLabel* programs_ = nullptr;
    QLabel* problems_ = nullptr;
    QPushButton* add_ = nullptr;
    QPushButton* duplicate_ = nullptr;
    QPushButton* remove_ = nullptr;
    QPushButton* save_ = nullptr;
};

} // namespace arraw::app
