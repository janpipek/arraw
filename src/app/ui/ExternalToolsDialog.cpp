#include "ExternalToolsDialog.h"

#include "ExternalToolRunDialog.h"

#include <ExportPresets.h>

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include <algorithm>
#include <cctype>
#include <exception>
#include <string_view>

namespace arraw::app {

namespace {

constexpr std::array<FrameMode, 4> allModes = {FrameMode::Original, FrameMode::IgnoreSettings,
                                               FrameMode::ApplySettings, FrameMode::Linear};

/// @brief Position of FrameMode::Linear in allModes.
constexpr std::size_t linearIndex =
    static_cast<std::size_t>(std::ranges::find(allModes, FrameMode::Linear) - allModes.begin());

QString toQString(const std::filesystem::path& path) {
    return QDir::toNativeSeparators(QString::fromStdU16String(path.generic_u16string()));
}

/// @brief Gives the suffix a tool of that name proposes: "-" and the name as lower-case ASCII
/// letters and digits, words joined by "-".
std::string suffixOf(const std::string& name) {
    std::string slug;
    for (const char c : name) {
        const auto u = static_cast<unsigned char>(c);
        if (u < 0x80 && std::isalnum(u) != 0) {
            slug += static_cast<char>(std::tolower(u));
        } else if (!slug.empty() && slug.back() != '-') {
            slug += '-';
        }
    }
    while (!slug.empty() && slug.back() == '-') {
        slug.pop_back();
    }
    return "-" + (slug.empty() ? std::string("tool") : slug);
}

} // namespace

QString ExternalToolsDialog::textOfSteps(const std::vector<ToolStep>& steps) {
    QStringList blocks;
    for (const ToolStep& step : steps) {
        QStringList lines;
        for (const std::string& argument : step.argv) {
            lines << QString::fromStdString(argument);
        }
        blocks << lines.join(QLatin1Char('\n'));
    }
    return blocks.join(QStringLiteral("\n\n"));
}

std::vector<ToolStep> ExternalToolsDialog::stepsOfText(const QString& text) {
    std::vector<ToolStep> steps;
    ToolStep current;
    for (QString line : text.split(QLatin1Char('\n'))) {
        if (line.endsWith(QLatin1Char('\r'))) {
            line.chop(1);
        }
        if (line.trimmed().isEmpty()) {
            if (!current.argv.empty()) {
                steps.push_back(std::move(current));
                current = {};
            }
        } else {
            current.argv.push_back(line.toStdString());
        }
    }
    if (!current.argv.empty()) {
        steps.push_back(std::move(current));
    }
    return steps;
}

namespace {

/// @brief Tells whether the steps do not read back from their text unchanged.
///
/// That is the case for an empty or whitespace-only argument and for one with a line break.
bool losesSteps(const std::vector<ToolStep>& steps) {
    const std::vector<ToolStep> back =
        ExternalToolsDialog::stepsOfText(ExternalToolsDialog::textOfSteps(steps));
    return !std::ranges::equal(back, steps, {}, &ToolStep::argv, &ToolStep::argv);
}

} // namespace

ExternalToolsDialog::ExternalToolsDialog(ExternalToolStore store, QWidget* parent)
    : QDialog(parent), store_(std::move(store)) {
    setWindowTitle(tr("Manage Tools"));
    setObjectName(QStringLiteral("externalToolsDialog"));
    resize(900, 560);

    auto* outer = new QVBoxLayout(this);
    fileNotice_ = new QLabel(this);
    fileNotice_->setObjectName(QStringLiteral("toolsFileNotice"));
    fileNotice_->setWordWrap(true);
    fileNotice_->hide();
    outer->addWidget(fileNotice_);

    auto* body = new QHBoxLayout;
    outer->addLayout(body, 1);

    // The left column: the tools and what can be done to the list.
    auto* left = new QVBoxLayout;
    body->addLayout(left);
    list_ = new QListWidget(this);
    list_->setObjectName(QStringLiteral("toolList"));
    left->addWidget(list_, 1);
    auto* listButtons = new QHBoxLayout;
    add_ = new QPushButton(tr("Add"), this);
    add_->setObjectName(QStringLiteral("toolAddButton"));
    duplicate_ = new QPushButton(tr("Duplicate"), this);
    duplicate_->setObjectName(QStringLiteral("toolDuplicateButton"));
    remove_ = new QPushButton(tr("Remove"), this);
    remove_->setObjectName(QStringLiteral("toolRemoveButton"));
    listButtons->addWidget(add_);
    listButtons->addWidget(duplicate_);
    listButtons->addWidget(remove_);
    left->addLayout(listButtons);

    // The right column: the editor.
    auto* form = new QFormLayout;
    body->addLayout(form, 1);
    name_ = new QLineEdit(this);
    name_->setObjectName(QStringLiteral("toolNameEdit"));
    form->addRow(tr("Name:"), name_);

    kind_ = new QComboBox(this);
    kind_->setObjectName(QStringLiteral("toolKindCombo"));
    kind_->addItem(tr("Custom"), static_cast<int>(ExternalToolKind::Custom));
    kind_->addItem(tr("Panorama"), static_cast<int>(ExternalToolKind::Panorama));
    kind_->addItem(tr("Focus stack"), static_cast<int>(ExternalToolKind::FocusStack));
    form->addRow(tr("Kind:"), kind_);

    steps_ = new QPlainTextEdit(this);
    steps_->setObjectName(QStringLiteral("toolStepsEdit"));
    steps_->setLineWrapMode(QPlainTextEdit::NoWrap);
    steps_->setPlaceholderText(
        tr("One line per argument, the program first. A blank line starts the next step."));
    form->addRow(tr("Steps:"), steps_);

    auto* placeholders = new QLabel(
        tr("Placeholders: {inputs} {first} {output} {workdir} {files:PATTERN}; {{ and }} stand "
           "for braces."),
        this);
    placeholders->setObjectName(QStringLiteral("toolPlaceholders"));
    placeholders->setWordWrap(true);
    form->addRow(QString(), placeholders);

    suffix_ = new QLineEdit(this);
    suffix_->setObjectName(QStringLiteral("toolSuffixEdit"));
    form->addRow(tr("Result suffix:"), suffix_);
    extension_ = new QLineEdit(this);
    extension_->setObjectName(QStringLiteral("toolExtensionEdit"));
    form->addRow(tr("Result extension:"), extension_);

    auto* modes = new QHBoxLayout;
    for (std::size_t i = 0; i < allModes.size(); ++i) {
        modes_[i] = new QCheckBox(ExternalToolRunDialog::titleOf(allModes[i]), this);
        const std::string_view token = tokenOf(allModes[i]);
        modes_[i]->setObjectName(
            QStringLiteral("toolMode_") +
            QString::fromLatin1(token.data(), static_cast<qsizetype>(token.size())));
        modes->addWidget(modes_[i]);
    }
    form->addRow(tr("Accepts:"), modes);
    defaultMode_ = new QComboBox(this);
    defaultMode_->setObjectName(QStringLiteral("toolDefaultModeCombo"));
    form->addRow(tr("Default:"), defaultMode_);
    depth_ = new QComboBox(this);
    depth_->setObjectName(QStringLiteral("toolDepthCombo"));
    depth_->addItem(tr("Float (32 bits)"), 32);
    depth_->addItem(tr("16 bits"), 16);
    form->addRow(tr("Linear frames:"), depth_);

    programs_ = new QLabel(this);
    programs_->setObjectName(QStringLiteral("toolPrograms"));
    programs_->setTextFormat(Qt::PlainText);
    form->addRow(tr("Programs:"), programs_);
    problems_ = new QLabel(this);
    problems_->setObjectName(QStringLiteral("toolProblems"));
    problems_->setTextFormat(Qt::PlainText);
    problems_->setWordWrap(true);
    form->addRow(QString(), problems_);

    auto* buttons = new QDialogButtonBox(this);
    save_ = buttons->addButton(tr("Save"), QDialogButtonBox::AcceptRole);
    save_->setObjectName(QStringLiteral("toolSaveButton"));
    // Return in a field saves; it must not press Add, Duplicate or Remove.
    add_->setAutoDefault(false);
    duplicate_->setAutoDefault(false);
    remove_->setAutoDefault(false);
    save_->setDefault(true);
    QPushButton* close = buttons->addButton(QDialogButtonBox::Close);
    connect(save_, &QPushButton::clicked, this, &ExternalToolsDialog::save);
    connect(close, &QPushButton::clicked, this, &QDialog::accept);
    outer->addWidget(buttons);

    connect(list_, &QListWidget::currentRowChanged, this, &ExternalToolsDialog::showEntry);
    connect(add_, &QPushButton::clicked, this, [this] {
        ExternalTool draft;
        draft.name = freeName(tr("New tool").toStdString());
        draft.resultSuffix = suffixOf(draft.name);
        startDraft(draft, true);
    });
    connect(duplicate_, &QPushButton::clicked, this, &ExternalToolsDialog::duplicate);
    connect(remove_, &QPushButton::clicked, this, &ExternalToolsDialog::remove);

    const auto changed = [this] {
        if (!loading_) {
            refresh();
        }
    };
    connect(name_, &QLineEdit::textChanged, this, changed);
    connect(steps_, &QPlainTextEdit::textChanged, this, changed);
    connect(name_, &QLineEdit::textChanged, this, [this] {
        if (!loading_ && editable_ && suffixAuto_) {
            suffix_->setText(QString::fromStdString(suffixOf(name_->text().toStdString())));
        }
    });
    connect(suffix_, &QLineEdit::textEdited, this, [this] { suffixAuto_ = false; });
    connect(suffix_, &QLineEdit::textChanged, this, changed);
    connect(extension_, &QLineEdit::textChanged, this, changed);
    connect(kind_, &QComboBox::currentIndexChanged, this, changed);
    connect(defaultMode_, &QComboBox::currentIndexChanged, this, changed);
    connect(depth_, &QComboBox::currentIndexChanged, this, changed);
    for (QCheckBox* box : modes_) {
        connect(box, &QCheckBox::toggled, this, [this] {
            if (!loading_) {
                updateDefaultModes(static_cast<FrameMode>(defaultMode_->currentData().toInt()));
                refresh();
            }
        });
    }

    reload(QString());
}

void ExternalToolsDialog::reload(const QString& select) {
    DiagnosticLog& log = discardedDiagnostics();
    catalog_ = store_.read(log);
    entries_.clear();
    for (const ExternalTool& tool : catalog_.tools) {
        entries_.push_back({tool, false, {}});
    }
    for (const UnusableExternalTool& tool : catalog_.unusable) {
        ExternalTool placeholder;
        placeholder.name = tool.name;
        entries_.push_back({placeholder, true, tool.reason});
    }

    QString notice;
    if (catalog_.state == ExportPresetFileState::Unreadable) {
        notice = tr("The tools file cannot be read, so it is not changed: %1")
                     .arg(QString::fromStdString(catalog_.problem));
    } else if (catalog_.state == ExportPresetFileState::Newer) {
        notice = tr("A newer arraw wrote the tools file, so it is not changed.");
    }
    fileNotice_->setText(notice);
    fileNotice_->setVisible(!notice.isEmpty());

    {
        const QSignalBlocker blocker(list_);
        list_->clear();
        for (const Entry& entry : entries_) {
            QString text = QString::fromStdString(entry.tool.name);
            if (text.isEmpty()) {
                text = tr("(unnamed)");
            }
            if (entry.tool.builtIn) {
                text += tr(" (built-in)");
            } else if (entry.tool.shadowed) {
                text += tr(" (hidden)");
            } else if (entry.unusable) {
                text += tr(" (unusable)");
            }
            list_->addItem(text);
        }
    }
    int row = list_->count() > 0 ? 0 : -1;
    for (int i = 0; i < static_cast<int>(entries_.size()); ++i) {
        if (!select.isEmpty() &&
            QString::fromStdString(entries_[static_cast<std::size_t>(i)].tool.name) == select &&
            !entries_[static_cast<std::size_t>(i)].tool.shadowed) {
            row = i;
        }
    }
    list_->setCurrentRow(row);
    showEntry(row);
}

void ExternalToolsDialog::showEntry(int row) {
    suffixAuto_ = false;
    if (row < 0 || row >= static_cast<int>(entries_.size())) {
        originalName_.clear();
        showTool({}, false);
        return;
    }
    const Entry& entry = entries_[static_cast<std::size_t>(row)];
    originalName_ = entry.tool.name;
    const bool fileUsable = catalog_.state != ExportPresetFileState::Unreadable &&
                            catalog_.state != ExportPresetFileState::Newer;
    const bool lossy = !entry.unusable && losesSteps(entry.tool.steps);
    showTool(entry.tool, !entry.tool.builtIn && !entry.tool.shadowed && !entry.unusable &&
                             fileUsable && !lossy);
    if (lossy) {
        problems_->setText(tr("This tool has an empty argument or one with a line break, which "
                              "the editor cannot show; change it in the tools file."));
    } else if (entry.unusable) {
        problems_->setText(QString::fromStdString(entry.reason));
    } else if (entry.tool.shadowed) {
        problems_->setText(tr("Hidden by the built-in tool of the same name; duplicate it to "
                              "keep its steps under another name."));
    } else if (entry.tool.builtIn) {
        problems_->setText(tr("Built-in tools cannot be changed; duplicate one to edit a copy."));
    }
    const bool removable =
        !entry.tool.builtIn && fileUsable && !(entry.unusable && entry.tool.name.empty());
    remove_->setEnabled(removable);
    duplicate_->setEnabled(!entry.unusable && !lossy);
}

void ExternalToolsDialog::showTool(const ExternalTool& tool, bool editable) {
    loading_ = true;
    editable_ = editable;
    stepsLost_ = losesSteps(tool.steps);
    name_->setText(QString::fromStdString(tool.name));
    kind_->setCurrentIndex(std::max(0, kind_->findData(static_cast<int>(tool.kind))));
    steps_->setPlainText(textOfSteps(tool.steps));
    suffix_->setText(QString::fromStdString(tool.resultSuffix));
    extension_->setText(QString::fromStdString(tool.resultExtension));
    for (std::size_t i = 0; i < allModes.size(); ++i) {
        modes_[i]->setChecked(std::ranges::find(tool.modes, allModes[i]) != tool.modes.end());
    }
    updateDefaultModes(tool.defaultMode);
    depth_->setCurrentIndex(std::max(0, depth_->findData(tool.linearDepth)));

    name_->setReadOnly(!editable);
    steps_->setReadOnly(!editable);
    suffix_->setReadOnly(!editable);
    extension_->setReadOnly(!editable);
    kind_->setEnabled(editable);
    defaultMode_->setEnabled(editable);
    for (QCheckBox* box : modes_) {
        box->setEnabled(editable);
    }
    loading_ = false;
    remove_->setEnabled(false);
    duplicate_->setEnabled(true);
    refresh();
}

ExternalTool ExternalToolsDialog::toolOfEditor() const {
    ExternalTool tool;
    tool.name = name_->text().toStdString();
    tool.kind = static_cast<ExternalToolKind>(kind_->currentData().toInt());
    tool.steps = stepsOfText(steps_->toPlainText());
    tool.resultSuffix = suffix_->text().toStdString();
    tool.resultExtension = extension_->text().toStdString();
    tool.modes.clear();
    for (std::size_t i = 0; i < allModes.size(); ++i) {
        if (modes_[i]->isChecked()) {
            tool.modes.push_back(allModes[i]);
        }
    }
    if (defaultMode_->currentIndex() >= 0) {
        tool.defaultMode = static_cast<FrameMode>(defaultMode_->currentData().toInt());
    }
    tool.linearDepth = depth_->currentData().toInt();
    return tool;
}

void ExternalToolsDialog::updateDefaultModes(FrameMode preferred) {
    const bool wasLoading = loading_;
    loading_ = true;
    defaultMode_->clear();
    for (std::size_t i = 0; i < allModes.size(); ++i) {
        if (modes_[i]->isChecked()) {
            defaultMode_->addItem(ExternalToolRunDialog::titleOf(allModes[i]),
                                  static_cast<int>(allModes[i]));
            if (allModes[i] == preferred) {
                defaultMode_->setCurrentIndex(defaultMode_->count() - 1);
            }
        }
    }
    depth_->setEnabled(editable_ && modes_[linearIndex]->isChecked());
    loading_ = wasLoading;
}

void ExternalToolsDialog::refresh() {
    problems_->clear();
    const ExternalTool tool = toolOfEditor();
    QStringList lines;
    for (const ProgramLocation& program : findPrograms(tool, catalog_.searchPaths)) {
        const QString name = QString::fromStdString(program.program);
        lines << (program.found() ? tr("%1: %2").arg(name, toQString(program.path))
                                  : tr("%1: not found").arg(name));
    }
    programs_->setText(lines.join(QLatin1Char('\n')));
    if (!editable_) {
        save_->setEnabled(false);
        return;
    }
    std::vector<std::string> problems = validateTool(tool);
    if (stepsLost_) {
        problems.push_back("the steps have an empty argument or one with a line break");
    }
    const std::string name = normalizedPresetName(tool.name).value_or(tool.name);
    if (!name.empty() && nameTaken(name, originalName_)) {
        problems.push_back("a tool named " + name + " already exists");
    }
    QStringList text;
    for (const std::string& problem : problems) {
        text << QString::fromStdString(problem);
    }
    problems_->setText(text.join(QLatin1Char('\n')));
    save_->setEnabled(problems.empty());
}

bool ExternalToolsDialog::nameTaken(const std::string& name, const std::string& except) const {
    const auto same = [&](const std::string& other) {
        return presetNamesEqual(other, name) &&
               (except.empty() || !presetNamesEqual(other, except));
    };
    return std::ranges::any_of(catalog_.tools,
                               [&](const ExternalTool& tool) { return same(tool.name); }) ||
           std::ranges::any_of(catalog_.unusable,
                               [&](const UnusableExternalTool& tool) { return same(tool.name); });
}

std::string ExternalToolsDialog::freeName(const std::string& base) const {
    std::string name = base;
    for (int n = 2; nameTaken(name, {}); ++n) {
        name = base + " " + std::to_string(n);
    }
    return name;
}

void ExternalToolsDialog::startDraft(const ExternalTool& draft, bool autoSuffix) {
    {
        const QSignalBlocker blocker(list_);
        list_->clearSelection();
        list_->setCurrentRow(-1);
    }
    originalName_.clear();
    const bool fileUsable = catalog_.state != ExportPresetFileState::Unreadable &&
                            catalog_.state != ExportPresetFileState::Newer;
    suffixAuto_ = autoSuffix;
    showTool(draft, fileUsable);
    remove_->setEnabled(false);
    name_->setFocus();
    name_->selectAll();
}

void ExternalToolsDialog::save() {
    ExternalTool tool = toolOfEditor();
    try {
        store_.save(tool, originalName_);
    } catch (const std::exception& error) {
        problems_->setText(QString::fromUtf8(error.what()));
        return;
    }
    reload(QString::fromStdString(normalizedPresetName(tool.name).value_or(tool.name)));
}

void ExternalToolsDialog::remove() {
    const int row = list_->currentRow();
    if (row < 0 || row >= static_cast<int>(entries_.size())) {
        return;
    }
    try {
        store_.remove(entries_[static_cast<std::size_t>(row)].tool.name);
    } catch (const std::exception& error) {
        problems_->setText(QString::fromUtf8(error.what()));
        return;
    }
    reload(QString());
}

void ExternalToolsDialog::duplicate() {
    const int row = list_->currentRow();
    ExternalTool copy;
    if (row >= 0 && row < static_cast<int>(entries_.size())) {
        copy = entries_[static_cast<std::size_t>(row)].tool;
    } else {
        copy = toolOfEditor();
    }
    copy.builtIn = false;
    copy.shadowed = false;
    copy.name = freeName(tr("%1 copy").arg(QString::fromStdString(copy.name)).toStdString());
    startDraft(copy, false);
}

} // namespace arraw::app
