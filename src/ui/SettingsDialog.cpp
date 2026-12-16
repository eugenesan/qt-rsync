#include "ui/SettingsDialog.h"

#include "ui/DialogGeometry.h"
#include "ui/WindowHints.h"

#include "core/ExternalTools.h"

#include <QCheckBox>
#include <QComboBox>
#include <QColorDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QSpinBox>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QTableWidget>
#include <QTabWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>

#include "core/Storage.h"

namespace qt_rsync::ui {
namespace {

class ExternalToolDialog : public QDialog {
 public:
  ExternalToolDialog(QWidget* parent, const core::ExternalTool* tool)
      : QDialog(parent) {
    applyCloseOnlyHints(*this);
    applySavedDialogSize(*this, QStringLiteral("external-tool"), {560, 460});
    setWindowTitle(tool != nullptr && tool->isDiff ? QStringLiteral("Diff tool")
                                                  : QStringLiteral("External tool"));
    auto* layout = new QVBoxLayout(this);
    auto* form = new QVBoxLayout();
    const auto addField = [&](const QString& label, const QString& placeholder,
                              QLineEdit** edit) {
      form->addWidget(new QLabel(label, this));
      *edit = new QLineEdit(this);
      (*edit)->setPlaceholderText(placeholder);
      form->addWidget(*edit);
    };
    addField(QStringLiteral("Name"),
             tool != nullptr && tool->isDiff ? QStringLiteral("Diff Tool")
                                             : QStringLiteral("Kate"),
             &name_);
    addField(QStringLiteral("Command"),
             tool != nullptr && tool->isDiff
                 ? QStringLiteral("empty detects the diff tool automatically")
                 : QStringLiteral("kate %d/%f"),
             &command_);
    addField(QStringLiteral("Options"), QStringLiteral("options for the tool"),
             &options_);
    layout->addLayout(form);
    enabled_ = new QCheckBox(
        QStringLiteral("Offer the tool in the context menu"), this);
    enabled_->setChecked(true);
    layout->addWidget(enabled_);
    directories_ = new QCheckBox(
        QStringLiteral("Allow the tool on directories"), this);
    directories_->setToolTip(
        QStringLiteral("Off by default: the tool is only offered for files. "
                       "Turn on for tools such as a terminal or file manager "
                       "that also accept a directory."));
    layout->addWidget(directories_);
    journal_ = new QCheckBox(
        QStringLiteral("Send the tool's output to the Journal"), this);
    journal_->setToolTip(
        QStringLiteral("Run the command in the background and append its "
                       "stdout and stderr to the session journal (and log). "
                       "Use this for non-interactive CLI tools."));
    layout->addWidget(journal_);
    terminal_ = new QCheckBox(
        QStringLiteral("Run the tool in a terminal window"), this);
    terminal_->setToolTip(
        QStringLiteral("Launch the command in the system terminal emulator "
                       "instead of detaching it without a console. Journal "
                       "output is not captured in this mode; the command line "
                       "is still journaled."));
    layout->addWidget(terminal_);
    connect(terminal_, &QCheckBox::toggled, this, [this](bool checked) {
      journal_->setEnabled(!checked);
      if (checked) journal_->setChecked(false);
    });
    // Live warning for a placeholder the tool command does not know.
    warning_ = new QLabel(this);
    warning_->setObjectName(QStringLiteral("tool-placeholder-warning"));
    warning_->setWordWrap(true);
    warning_->setVisible(false);
    layout->addWidget(warning_);

    auto* helpBox = new QGroupBox(QStringLiteral("Placeholders"), this);
    auto* helpLayout = new QVBoxLayout(helpBox);
    auto* help = new QLabel(
        QStringLiteral(
            "%a  full path in the picked pane\n"
            "%f  file name in the picked pane\n"
            "%x  extension of that file name\n"
            "%b  file name without its extension\n"
            "%d  directory in the picked pane\n"
            "%A  full path in the other pane\n"
            "%F  file name in the other pane\n"
            "%D  directory in the other pane\n"
            "%T  name of the tool\n"
            "%O  options of the tool\n"
            "%%  a literal %"),
        helpBox);
    help->setTextFormat(Qt::PlainText);
    help->setWordWrap(true);
    helpLayout->addWidget(help);
    layout->addWidget(helpBox, 1);

    auto* buttons = new QDialogButtonBox(
        QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
    if (tool != nullptr) {
      isDiff_ = tool->isDiff;
      name_->setText(tool->name);
      command_->setText(tool->command);
      options_->setText(tool->options);
      enabled_->setChecked(tool->enabled);
      directories_->setChecked(tool->directories);
      journal_->setChecked(tool->journal);
      terminal_->setChecked(tool->terminal);
      if (tool->terminal) {
        journal_->setEnabled(false);
        journal_->setChecked(false);
      }
    }
    connect(command_, &QLineEdit::textChanged, this, [this](const QString& text) {
      QStringList unknown = core::unknownPlaceholders(text);
      unknown.sort();
      warning_->setText(QStringLiteral("Unknown placeholder(s): ") +
                        unknown.join(QStringLiteral(", ")));
      warning_->setVisible(!unknown.isEmpty());
    });
  }

  core::ExternalTool tool() const {
    core::ExternalTool result;
    result.name = name_->text().trimmed();
    result.command = command_->text().trimmed();
    result.options = options_->text().trimmed();
    result.enabled = enabled_->isChecked();
    result.directories = directories_->isChecked();
    result.journal = journal_->isChecked();
    result.terminal = terminal_->isChecked();
    result.isDiff = isDiff_;
    return result;
  }

 private:
  QLineEdit* name_ = nullptr;
  QLineEdit* command_ = nullptr;
  QLineEdit* options_ = nullptr;
  QCheckBox* enabled_ = nullptr;
  QCheckBox* directories_ = nullptr;
  QCheckBox* journal_ = nullptr;
  QCheckBox* terminal_ = nullptr;
  QLabel* warning_ = nullptr;
  bool isDiff_ = false;
};

}  // namespace

void SettingsDialog::showSection(const QString& section) {
  // Tab order: general, logging, tools, advanced. An unknown section opens
  // the first tab, as in qpy.
  static const QStringList sections{QStringLiteral("general"),
                                    QStringLiteral("logging"),
                                    QStringLiteral("tools"),
                                    QStringLiteral("advanced")};
  const int index = qMax(0, static_cast<int>(sections.indexOf(section)));
  if (index < tabs_->count()) tabs_->setCurrentIndex(index);
}

SettingsDialog::SettingsDialog(QWidget* parent) : QDialog(parent) {
  applyCloseOnlyHints(*this);
  applySavedDialogSize(*this, QStringLiteral("settings"), {720, 600});
  setWindowTitle(QStringLiteral("Settings"));
  core::storage::Settings settings;

  auto* layout = new QVBoxLayout(this);
  tabs_ = new QTabWidget(this);
  auto* tabs = tabs_;
  tabs_ = tabs;
  layout->addWidget(tabs);

  // General tab: sound and decision colours.
  auto* general = new QWidget(tabs);
  auto* generalLayout = new QVBoxLayout(general);
  sound_ = new QCheckBox(
      QStringLiteral("Play a sound when a comparison or a sync finishes"),
      general);
  sound_->setChecked(settings.value(QStringLiteral("sound/enabled"), false).toBool());
  sound_->setToolTip(
      QStringLiteral(
          "Uses the desktop sound when one is installed and the terminal bell "
          "otherwise."));
  generalLayout->addWidget(sound_);
  searchRegex_ = new QCheckBox(
      QStringLiteral("Use regular expressions in search"), general);
  searchRegex_->setChecked(
      settings.value(QStringLiteral("search/regex"), false).toBool());
  searchRegex_->setToolTip(QStringLiteral(
      "When on, the main-window and log-viewer searches interpret the "
      "text as a case-insensitive regular expression. When off (the "
      "default), they match plain text with * ? [ ] as shell-pattern "
      "globs. Regular expressions can be slow on very large trees and "
      "logs."));
  generalLayout->addWidget(searchRegex_);
  auto* generalHint = new QLabel(
      QStringLiteral(
          "Logging and backup configuration live in their own tabs. The "
          "toolbar keeps a button that opens each location."),
      general);
  generalHint->setWordWrap(true);
  generalLayout->addWidget(generalHint);

  auto* sizesBox = new QGroupBox(QStringLiteral("Size format"), general);
  auto* sizesLayout = new QFormLayout(sizesBox);
  sizeBase_ = new QComboBox(sizesBox);
  sizeBase_->addItems({QStringLiteral("Binary (KiB, 1024-based)"),
                       QStringLiteral("Decimal (KB, 1000-based)")});
  sizeBase_->setCurrentIndex(
      settings.value(QStringLiteral("sizes/binary"), false).toBool() ? 0 : 1);
  sizeBase_->setToolTip(QStringLiteral(
      "Binary units divide by 1024 (KiB, MiB); decimal by 1000 (KB, MB). "
      "This choice also applies to sizes written in the journal and logs; "
      "the other size options below apply to displayed sizes only."));
  sizesLayout->addRow(QStringLiteral("Units"), sizeBase_);
  sizeDecimals_ = new QSpinBox(sizesBox);
  sizeDecimals_->setRange(0, 3);
  sizeDecimals_->setValue(
      qBound(0, settings.value(QStringLiteral("sizes/decimals"), 2).toInt(), 3));
  sizeDecimals_->setToolTip(
      QStringLiteral("Decimal places shown for sizes (0 shows whole units)."));
  sizesLayout->addRow(QStringLiteral("Decimal places"), sizeDecimals_);
  sizeMaxLength_ = new QSpinBox(sizesBox);
  sizeMaxLength_->setRange(3, 8);
  // Fall back to the previous digits key (+1 for the decimal point).
  const int storedLength =
      settings.contains(QStringLiteral("sizes/max_length"))
          ? settings.value(QStringLiteral("sizes/max_length"), 4).toInt()
          : settings.contains(QStringLiteral("sizes/max_digits"))
                ? settings.value(QStringLiteral("sizes/max_digits"), 4).toInt() + 1
                : 4;
  sizeMaxLength_->setValue(qBound(3, storedLength, 8));
  sizeMaxLength_->setToolTip(QStringLiteral(
      "Maximum length of the number itself, counting the decimal point. "
      "Longer numbers first lose decimal places instead of jumping to "
      "the next unit (with 3: 145.4 KB shows as 145 KB); the unit "
      "promotes only when the whole part alone is too long."));
  sizesLayout->addRow(QStringLiteral("Number length"), sizeMaxLength_);
  sizeSpace_ = new QCheckBox(QStringLiteral("Space between number and unit"),
                             sizesBox);
  sizeSpace_->setChecked(
      settings.value(QStringLiteral("sizes/space"), true).toBool());
  sizesLayout->addRow(QString(), sizeSpace_);
  sizeItalicUnits_ =
      new QCheckBox(QStringLiteral("Italic units"), sizesBox);
  sizeItalicUnits_->setChecked(
      settings.value(QStringLiteral("sizes/italic_units"), false).toBool());
  sizeItalicUnits_->setToolTip(QStringLiteral(
      "Show size units (KB, KiB, MB, ...) in italic in displayed sizes."));
  sizesLayout->addRow(QString(), sizeItalicUnits_);
  generalLayout->addWidget(sizesBox);

  auto* resetSizes = new QPushButton(
      QStringLiteral("Reset window and dialog sizes"), general);
  resetSizes->setToolTip(QStringLiteral(
      "Forget the saved main-window geometry, splitter and column sizes "
      "and every dialog size; defaults apply from the next start (dialogs "
      "use them when next opened)."));
  connect(resetSizes, &QPushButton::clicked, this, []() {
    core::storage::Settings settings;
    for (const QString& key :
         {QStringLiteral("main-window/geometry"),
          QStringLiteral("main-window/maximized"),
          QStringLiteral("main-window/layout-state-normal"),
          QStringLiteral("main-window/layout-state-wide"),
          QStringLiteral("main-window/layout-state-focus"),
          QStringLiteral("main-window/log-splitter"),
          QStringLiteral("main-window/overview-columns"),
          QStringLiteral("main-window/comparison-columns-source"),
          QStringLiteral("main-window/comparison-columns-destination")}) {
      settings.remove(key);
    }
    for (const QString& key : settings.allKeys()) {
      if (key.startsWith(QStringLiteral("dialogs/"))) settings.remove(key);
    }
    settings.sync();
  });
  generalLayout->addWidget(resetSizes);

  auto* coloursBox = new QGroupBox(QStringLiteral("Decision colours"), general);
  auto* coloursLayout = new QVBoxLayout(coloursBox);
  auto* coloursHint = new QLabel(
      QStringLiteral(
          "The colour marks the items of a decision in the list. Switch the "
          "marking off to leave a decision in the plain colour."),
      coloursBox);
  coloursHint->setWordWrap(true);
  coloursLayout->addWidget(coloursHint);
  colours_ = new QTableWidget(0, 3, coloursBox);
  colours_->setHorizontalHeaderLabels(
      {QStringLiteral("Decision"), QStringLiteral("Colour"), QStringLiteral("Marked")});
  colours_->verticalHeader()->setVisible(false);
  colours_->setSelectionBehavior(QAbstractItemView::SelectRows);
  colours_->horizontalHeader()->setSectionResizeMode(
      0, QHeaderView::ResizeToContents);
  colours_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
  colours_->horizontalHeader()->setSectionResizeMode(
      2, QHeaderView::ResizeToContents);
  const QVector<QPair<QString, QString>> defaultColours{
      {QStringLiteral("Create"), QStringLiteral("#208020")},
      {QStringLiteral("Update"), QStringLiteral("#eab308")},
      {QStringLiteral("Metadata only"), QStringLiteral("#7c3aed")},
      {QStringLiteral("Delete"), QStringLiteral("#ef4444")},
      {QStringLiteral("Keep in Destination"), QStringLiteral("#a05020")},
  };
  const QStringList colourKeys = core::storage::actionColourKeys();
  colours_->setRowCount(defaultColours.size());
  for (int row = 0; row < defaultColours.size(); ++row) {
    const QString value = settings
                              .value(QStringLiteral("colours/actions/") +
                                     colourKeys.at(row),
                                     defaultColours.at(row).second)
                              .toString();
    const QString colour = value.isEmpty() ? defaultColours.at(row).second : value;
    colours_->setItem(row, 0, new QTableWidgetItem(defaultColours.at(row).first));
    colours_->setItem(row, 1, new QTableWidgetItem(colour));
    colours_->item(row, 1)->setBackground(QColor(colour));
    // An empty value is the "do not mark this action" choice: show it
    // unchecked (with the default colour, used again if it is re-checked)
    // instead of turning it back into the default when saved.
    auto* marked = new QTableWidgetItem;
    marked->setFlags(Qt::ItemIsUserCheckable | Qt::ItemIsEnabled);
    marked->setCheckState(value.isEmpty() ? Qt::Unchecked : Qt::Checked);
    colours_->setItem(row, 2, marked);
  }
  connect(colours_, &QTableWidget::cellClicked, general, [this](int row, int column) {
    if (column != 1) return;
    const QColor chosen = QColorDialog::getColor(
        QColor(colours_->item(row, 1)->text()), this,
        QStringLiteral("Decision colour"));
    if (!chosen.isValid()) return;
    colours_->item(row, 1)->setText(chosen.name());
    colours_->item(row, 1)->setBackground(chosen);
  });
  coloursLayout->addWidget(colours_);
  generalLayout->addWidget(coloursBox, 1);
  generalLayout->addStretch(0);

  tabs->addTab(general, QStringLiteral("General"));

  // Logging tab: the persistent session journal and its toolbar button.
  auto* logging = new QWidget(tabs);
  auto* loggingForm = new QFormLayout(logging);
  sessionLogging_ = new QCheckBox(QStringLiteral("Enable logging"), logging);
  sessionLogging_->setChecked(
      settings.value(QStringLiteral("logging/enabled"), true).toBool());
  sessionLogging_->setToolTip(
      QStringLiteral(
          "Writes the journal to <profile>-journal.log in "
          "$XDG_CACHE_HOME/qt-rsync and allows the separate raw rsync log."));
  loggingForm->addRow(QString(), sessionLogging_);
  rawRsync_ = new QCheckBox(QStringLiteral("Log raw rsync output"), logging);
  rawRsync_->setChecked(
      settings.value(QStringLiteral("logging/rsync_output"), false).toBool());
  rawRsync_->setEnabled(sessionLogging_->isChecked());
  rawRsync_->setToolTip(QStringLiteral(
      "Off by default. Writes every rsync output line to "
      "<profile>-rsync.log beside the journal; the name comes from the same "
      "profile. Needs Enable logging, can grow very large, and is disabled "
      "for a launch by --no-log-file."));
  loggingForm->addRow(QString(), rawRsync_);
  auto* rsyncRuns = new QWidget(logging);
  auto* rsyncRunsLayout = new QVBoxLayout(rsyncRuns);
  rsyncRunsLayout->setContentsMargins(24, 0, 0, 0);
  const auto addRsyncRun = [&](QCheckBox*& box, const QString& text,
                               const QString& key, const QString& tip) {
    box = new QCheckBox(text, rsyncRuns);
    box->setChecked(settings.value(key, true).toBool());
    box->setToolTip(tip);
    rsyncRunsLayout->addWidget(box);
  };
  addRsyncRun(rsyncCompare_, QStringLiteral("Compare (dry run)"),
              QStringLiteral("logging/rsync_compare"),
              QStringLiteral("Log the rsync dry run that builds the comparison."));
  addRsyncRun(rsyncMetadata_, QStringLiteral("Destination metadata listing(s)"),
              QStringLiteral("logging/rsync_metadata"),
              QStringLiteral("Log the destination listing, including the optional "
                             "second pass for unchanged or hidden items."));
  addRsyncRun(rsyncSynchronization_, QStringLiteral("Synchronization"),
              QStringLiteral("logging/rsync_synchronization"),
              QStringLiteral("Log the write-capable synchronization run and a "
                             "sync-dialog dry run."));
  addRsyncRun(rsyncVerification_, QStringLiteral("Verification (second dry run)"),
              QStringLiteral("logging/rsync_verification"),
              QStringLiteral("Log the optional second dry run used by Verify."));
  loggingForm->addRow(QString(), rsyncRuns);
  auto* logSizeRow = new QHBoxLayout();
  logSizeRow->addWidget(new QLabel(
      QStringLiteral("Warn when this profile's logs together grow above:"),
      logging));
  logSizeWarning_ = new QSpinBox(logging);
  logSizeWarning_->setRange(1, 1000000);
  logSizeWarning_->setSuffix(QStringLiteral(" MB"));
  logSizeWarning_->setValue(
      settings.value(QStringLiteral("logging/size_warning_mb"), 1024).toInt());
  logSizeWarning_->setToolTip(QStringLiteral(
      "Per profile: write one warning when this profile's journal and raw "
      "rsync log together reach this size; the warning names both files "
      "separately. Other profiles' logs are not counted. It appears once per "
      "session; use the Log button's menu to clear either log. "
      "Default: 1024 MB."));
  logSizeRow->addWidget(logSizeWarning_);
  logSizeRow->addStretch(1);
  loggingForm->addRow(QString(), logSizeRow);
  const auto updateRsyncLogDependency = [this]() {
    const bool on = sessionLogging_->isChecked() && rawRsync_->isChecked();
    for (QCheckBox* box : {rsyncCompare_, rsyncMetadata_,
                           rsyncSynchronization_, rsyncVerification_}) {
      box->setEnabled(on);
    }
  };
  connect(sessionLogging_, &QCheckBox::toggled, this, [this, updateRsyncLogDependency](bool on) {
    rawRsync_->setEnabled(on);
    if (!on) rawRsync_->setChecked(false);
    updateRsyncLogDependency();
  });
  connect(rawRsync_, &QCheckBox::toggled, this,
          [updateRsyncLogDependency](bool) { updateRsyncLogDependency(); });
  updateRsyncLogDependency();
  auto* loggingNote = new QLabel(
      QStringLiteral(
          "The journal is <profile>-journal.log and the optional raw rsync "
          "log is <profile>-rsync.log under $XDG_CACHE_HOME/qt-rsync; the "
          "toolbar button opens the journal and its menu can open the raw "
          "log."),
      logging);
  loggingNote->setWordWrap(true);
  loggingForm->addRow(QString(), loggingNote);

  tabs->addTab(logging, QStringLiteral("Logging"));

  // Tools tab: the diff tool is the fixed first row, followed by any number
  // of external tools. Both have the same editable columns and flags.
  auto* tools = new QWidget(tabs);
  auto* toolsLayout = new QVBoxLayout(tools);
  auto* toolsCaption = new QLabel(
      QStringLiteral(
          "Tools that the context menu offers on an item. The first row is "
          "the diff tool: it cannot be removed, and an empty command uses "
          "the automatically detected diff tool."),
      tools);
  toolsCaption->setWordWrap(true);
  toolsLayout->addWidget(toolsCaption);
  tools_ = new QTableWidget(0, 7, tools);
  tools_->setHorizontalHeaderLabels(
      {QStringLiteral("Name"), QStringLiteral("Command"),
       QStringLiteral("Options"), QStringLiteral("Enabled"),
       QStringLiteral("Directories"), QStringLiteral("Journal"),
       QStringLiteral("Terminal")});
  tools_->setSelectionBehavior(QAbstractItemView::SelectRows);
  tools_->verticalHeader()->setVisible(false);
  tools_->horizontalHeader()->setSectionResizeMode(
      0, QHeaderView::ResizeToContents);
  tools_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
  tools_->horizontalHeader()->setSectionResizeMode(
      2, QHeaderView::ResizeToContents);
  tools_->horizontalHeader()->setSectionResizeMode(
      3, QHeaderView::ResizeToContents);
  tools_->horizontalHeader()->setSectionResizeMode(
      4, QHeaderView::ResizeToContents);
  tools_->horizontalHeader()->setSectionResizeMode(
      5, QHeaderView::ResizeToContents);
  tools_->horizontalHeader()->setSectionResizeMode(
      6, QHeaderView::ResizeToContents);
  toolsLayout->addWidget(tools_, 1);
  auto* toolButtons = new QHBoxLayout();
  auto* addTool = new QPushButton(QStringLiteral("Add..."), tools);
  auto* editTool = new QPushButton(QStringLiteral("Edit..."), tools);
  auto* removeTool = new QPushButton(QStringLiteral("Remove"), tools);
  toolButtons->addWidget(addTool);
  toolButtons->addWidget(editTool);
  toolButtons->addWidget(removeTool);
  toolButtons->addStretch(1);
  toolsLayout->addLayout(toolButtons);
  // These helpers bridge the table widget and core::ExternalTool. Row zero
  // is always the fixed diff tool; the rest are external tools.
  const auto readTool = [this](int row) {
    core::ExternalTool tool;
    if (row < 0 || row >= tools_->rowCount()) return tool;
    tool.name = tools_->item(row, 0)->text();
    tool.command = tools_->item(row, 1)->text();
    tool.options = tools_->item(row, 2)->text();
    tool.isDiff = row == 0;
    tool.enabled = tools_->item(row, 3) != nullptr &&
                   tools_->item(row, 3)->checkState() == Qt::Checked;
    tool.directories = tools_->item(row, 4) != nullptr &&
                       tools_->item(row, 4)->checkState() == Qt::Checked;
    tool.journal = tools_->item(row, 5) != nullptr &&
                   tools_->item(row, 5)->checkState() == Qt::Checked;
    tool.terminal = tools_->item(row, 6) != nullptr &&
                    tools_->item(row, 6)->checkState() == Qt::Checked;
    return tool;
  };
  const auto appendTool = [this](const core::ExternalTool& tool) {
    const int row = tools_->rowCount();
    tools_->insertRow(row);
    tools_->setItem(row, 0, new QTableWidgetItem(tool.name));
    tools_->setItem(row, 1, new QTableWidgetItem(tool.command));
    tools_->setItem(row, 2, new QTableWidgetItem(tool.options));
    auto* enabled = new QTableWidgetItem;
    enabled->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable |
                      Qt::ItemIsUserCheckable);
    enabled->setCheckState(tool.enabled ? Qt::Checked : Qt::Unchecked);
    tools_->setItem(row, 3, enabled);
    auto* directories = new QTableWidgetItem;
    directories->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable |
                          Qt::ItemIsUserCheckable);
    directories->setCheckState(tool.directories ? Qt::Checked : Qt::Unchecked);
    tools_->setItem(row, 4, directories);
    const auto checkItem = [](bool checked) {
      auto* item = new QTableWidgetItem;
      item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable |
                     Qt::ItemIsUserCheckable);
      item->setCheckState(checked ? Qt::Checked : Qt::Unchecked);
      return item;
    };
    tools_->setItem(row, 5, checkItem(tool.journal));
    tools_->setItem(row, 6, checkItem(tool.terminal));
  };
  const auto setTools = [this, appendTool](const core::ExternalTool& diff,
                                           const QVector<core::ExternalTool>& tools) {
    tools_->setRowCount(0);
    appendTool(diff);
    for (const core::ExternalTool& tool : tools) appendTool(tool);
    tools_->setCurrentCell(0, 0);
  };
  const auto tableDiff = [readTool]() { return readTool(0); };
  const auto tableTools = [this, readTool]() {
    QVector<core::ExternalTool> result;
    for (int row = 1; row < tools_->rowCount(); ++row) result.append(readTool(row));
    return result;
  };

  QVector<core::ExternalTool> loadedTools = core::loadExternalTools();
  if (loadedTools.isEmpty()) {
    for (const QString& command :
         settings.value(QStringLiteral("tools/commands")).toStringList()) {
      if (command.trimmed().isEmpty()) continue;
      core::ExternalTool tool;
      tool.name = command.section(' ', 0, 0);
      tool.command = command;
      loadedTools.append(tool);
    }
  }
  setTools(core::loadDiffTool(), loadedTools);

  const auto validTool = [this](const core::ExternalTool& tool) {
    if (!tool.name.isEmpty() && (!tool.command.isEmpty() || tool.isDiff)) return true;
    QMessageBox::warning(
        this, tool.isDiff ? QStringLiteral("Diff tool") : QStringLiteral("External tool"),
        tool.isDiff ? QStringLiteral("The diff tool needs a name.")
                    : QStringLiteral("A tool needs a name and a command."));
    return false;
  };
  connect(addTool, &QPushButton::clicked, tools,
          [this, setTools, tableDiff, tableTools, validTool]() {
            ExternalToolDialog dialog(this, nullptr);
            if (dialog.exec() != QDialog::Accepted) return;
            const core::ExternalTool tool = dialog.tool();
            if (!validTool(tool)) return;
            setTools(tableDiff(), tableTools() + QVector<core::ExternalTool>{tool});
          });
  const auto editSelected = [this, setTools, tableDiff, tableTools, validTool]() {
    const int row = tools_->currentRow();
    if (row < 0) return;
    const bool diff = row == 0;
    core::ExternalTool tool = diff ? tableDiff() : tableTools().at(row - 1);
    ExternalToolDialog dialog(this, &tool);
    if (dialog.exec() != QDialog::Accepted) return;
    tool = dialog.tool();
    if (!validTool(tool)) return;
    QVector<core::ExternalTool> list = tableTools();
    if (diff) {
      setTools(tool, list);
    } else {
      list[row - 1] = tool;
      setTools(tableDiff(), list);
    }
  };
  connect(editTool, &QPushButton::clicked, tools, editSelected);
  connect(tools_, &QTableWidget::cellDoubleClicked, tools,
          [editSelected](int, int) { editSelected(); });
  connect(removeTool, &QPushButton::clicked, tools,
          [this, setTools, tableDiff, tableTools]() {
            QVector<core::ExternalTool> list = tableTools();
            QList<int> rows;
            for (const QModelIndex& index : tools_->selectionModel()->selectedRows()) {
              rows.append(index.row() - 1);
            }
            std::sort(rows.begin(), rows.end(), std::greater<int>());
            for (int row : rows) {
              if (row >= 0 && row < list.size()) list.removeAt(row);
            }
            setTools(tableDiff(), list);
          });

  tabs->addTab(tools, QStringLiteral("Tools"));

  // Advanced tab: diagnostics and metadata options (all off by default).
  auto* advanced = new QWidget(tabs);
  auto* advancedLayout = new QVBoxLayout(advanced);
  const QString rsyncProgramTip = QStringLiteral(
      "The LOCAL rsync executable. A bare name is found on PATH; an absolute "
      "path (or one starting with \"~/\") must name an executable file. "
      "This is not rsync's own remote --rsync-path option. The --rsync-path "
      "startup option overrides this value for one launch.");
  auto* rsyncProgramLabel = new QLabel(
      QStringLiteral("Rsync program (local executable):"), advanced);
  rsyncProgramLabel->setToolTip(rsyncProgramTip);
  advancedLayout->addWidget(rsyncProgramLabel);
  rsyncProgram_ = new QLineEdit(advanced);
  rsyncProgram_->setObjectName(QStringLiteral("rsync-program-edit"));
  rsyncProgram_->setPlaceholderText(QStringLiteral("rsync"));
  rsyncProgram_->setText(
      settings.value(QStringLiteral("advanced/rsync_program"),
                     QStringLiteral("rsync")).toString());
  rsyncProgram_->setToolTip(rsyncProgramTip);
  advancedLayout->addWidget(rsyncProgram_);

  verification_ = new QCheckBox(
      QStringLiteral("Require verification before synchronizing"), advanced);
  verification_->setChecked(
      settings.value(QStringLiteral("verification/enabled"), false).toBool());
  verification_->setToolTip(
      QStringLiteral(
          "Off by default: Verify in the review dialog (Synchronize, F8) is "
          "optional, and a mismatch only warns. On: Synchronize Now stays "
          "disabled until Verify succeeds."));
  advancedLayout->addWidget(verification_);
  verificationRsync_ = new QCheckBox(
      QStringLiteral("Verify with a second rsync dry run"), advanced);
  verificationRsync_->setChecked(
      settings.value(QStringLiteral("verification/rsync"), false).toBool());
  verificationRsync_->setToolTip(
      QStringLiteral(
          "Off by default: Verify checks the selected decisions against the "
          "reviewed comparison, with no rsync run. On: Verify runs a second "
          "rsync dry run with the decision rules. It re-scans the live tree, "
          "so on a changing directory it reports unrelated changes; "
          "re-compare close to verification to reduce them."));
  advancedLayout->addWidget(verificationRsync_);
  detectInherited_ = new QCheckBox(
      QStringLiteral(
          "Flag new destination-only items below included folders"),
      advanced);
  detectInherited_->setChecked(
      settings.value(QStringLiteral("decisions/detect-inherited"), false).toBool());
  detectInherited_->setToolTip(
      QStringLiteral(
          "Off by default. When a folder has an INCLUDE decision, a new "
          "destination-only item below it would be deleted. This check flags "
          "that decision for review.\n"
          "A folder-wide INCLUDE is often a deliberate choice to own "
          "everything below it: rotating logs under /var/log, for example, "
          "would produce a review on every sync. Leave off unless those "
          "deletions should be confirmed explicitly."));
  advancedLayout->addWidget(detectInherited_);
  twoPass_ = new QCheckBox(
      QStringLiteral("Use two rsync runs for destination metadata"), advanced);
  twoPass_->setChecked(
      settings.value(QStringLiteral("advanced/dest_metadata_two_pass"), false).toBool());
  twoPass_->setToolTip(
      QStringLiteral(
          "Off by default: one rsync listing with the profile filters fills "
          "in destination sizes and dates after a compare; excluded subtrees "
          "are not listed. Turn on to add an unfiltered listing, run only when "
          "changed items are missing from the filtered one (filter rules that "
          "depend on the receiving side, such as per-directory merge files). "
          "It costs an extra rsync process and SSH handshake when it runs."));
  advancedLayout->addWidget(twoPass_);
  inventoryPreload_ = new QCheckBox(
      QStringLiteral("Preload the source listing for unchanged items"),
      advanced);
  inventoryPreload_->setChecked(
      settings.value(QStringLiteral("advanced/inventory_preload"), false).toBool());
  inventoryPreload_->setToolTip(
      QStringLiteral(
          "Off by default: the source is listed only when you ask to show "
          "unchanged items. Turn on to list source and destination together "
          "after each compare, so showing unchanged needs no extra rsync. "
          "Useful when you routinely browse unchanged items, but endpoint "
          "I/O contention can cancel the benefit: two listings at once may "
          "be no faster than one, and every compare pays the extra work. "
          "It also keeps roughly a million extra entries in memory."));
  advancedLayout->addWidget(inventoryPreload_);
  timing_ = new QCheckBox(
      QStringLiteral("Include diagnostics in the session log"), advanced);
  timing_->setChecked(
      settings.value(QStringLiteral("logging/timing"), false).toBool());
  timing_->setToolTip(
      QStringLiteral(
          "Off by default. Records phase timings plus rsync/SSH commands, "
          "process state, exit codes and samples of stdout and stderr in the "
          "session journal ($XDG_CACHE_HOME/qt-rsync/<profile>-journal.log) and "
          "standard error. Use this when reporting a problem: reproduce it, "
          "then attach the session log.\n\n"
          "Volume is low (a few lines per operation), so it is safe to leave "
          "on. Applies immediately; no restart needed. The --debug startup "
          "option enables it for one launch without changing this setting."));
  advancedLayout->addWidget(timing_);
  advancedLayout->addSpacing(24);
  auto* advancedHint = new QLabel(
      QStringLiteral(
          "Verify is in the review dialog that Synchronize (F8) opens. "
          "Unless it is required above, it is a diagnostic, not a gate: the "
          "review dialog remains the final check before writing."),
      advanced);
  advancedHint->setWordWrap(true);
  advancedLayout->addWidget(advancedHint);
  advancedLayout->addStretch(1);

  tabs->addTab(advanced, QStringLiteral("Advanced"));

  // Button row: Defaults restores the built-in values.
  auto* buttonRow = new QHBoxLayout();
  auto* defaults = new QPushButton(QStringLiteral("Defaults"), this);
  buttonRow->addWidget(defaults);
  buttonRow->addStretch(1);
  auto* buttons = new QDialogButtonBox(
      QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
  connect(buttons, &QDialogButtonBox::accepted, this, &SettingsDialog::save);
  connect(buttons, &QDialogButtonBox::accepted, this, &SettingsDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, this, &SettingsDialog::reject);
  buttonRow->addWidget(buttons);
  layout->addLayout(buttonRow);
  const auto resetGeneral = [this, defaultColours]() {
    sound_->setChecked(false);
    searchRegex_->setChecked(false);
    sizeBase_->setCurrentIndex(1);
    sizeDecimals_->setValue(2);
    sizeMaxLength_->setValue(4);
    sizeSpace_->setChecked(true);
    sizeItalicUnits_->setChecked(false);
    for (int row = 0; row < defaultColours.size(); ++row) {
      const QString colour = defaultColours.at(row).second;
      colours_->item(row, 1)->setText(colour);
      colours_->item(row, 1)->setBackground(QColor(colour));
      colours_->item(row, 2)->setCheckState(Qt::Checked);
    }
  };
  const auto resetLogging = [this]() {
    sessionLogging_->setChecked(true);
    rawRsync_->setEnabled(true);
    rawRsync_->setChecked(false);
    for (QCheckBox* box : {rsyncCompare_, rsyncMetadata_,
                           rsyncSynchronization_, rsyncVerification_}) {
      box->setChecked(true);
      box->setEnabled(false);
    }
    logSizeWarning_->setValue(1024);
  };
  const auto resetTools = [this, setTools]() {
    core::ExternalTool diff;
    diff.isDiff = true;
    diff.name = QStringLiteral("Diff Tool");
    setTools(diff, {});
  };
  const auto resetAdvanced = [this]() {
    verification_->setChecked(false);
    verificationRsync_->setChecked(false);
    detectInherited_->setChecked(false);
    twoPass_->setChecked(false);
    inventoryPreload_->setChecked(false);
    rsyncProgram_->setText(QStringLiteral("rsync"));
    timing_->setChecked(false);
  };
  defaults->setToolTip(
      QStringLiteral("Restore the built-in values of the current tab only. "
                     "Other tabs keep their edits; OK applies, Cancel "
                     "discards."));
  connect(defaults, &QPushButton::clicked, this,
          [tabs, resetGeneral, resetLogging, resetTools, resetAdvanced]() {
            switch (tabs->currentIndex()) {
              case 0: resetGeneral(); break;
              case 1: resetLogging(); break;
              case 2: resetTools(); break;
              case 3: resetAdvanced(); break;
              default: break;
            }
          });
}

void SettingsDialog::save() {
  core::storage::Settings settings;
  settings.setValue(QStringLiteral("sound/enabled"), sound_->isChecked());
  settings.setValue(QStringLiteral("search/regex"), searchRegex_->isChecked());
  settings.setValue(QStringLiteral("sizes/binary"),
                    sizeBase_->currentIndex() == 0);
  settings.setValue(QStringLiteral("sizes/decimals"), sizeDecimals_->value());
  settings.setValue(QStringLiteral("sizes/max_length"),
                    sizeMaxLength_->value());
  settings.setValue(QStringLiteral("sizes/space"), sizeSpace_->isChecked());
  settings.setValue(QStringLiteral("sizes/italic_units"),
                    sizeItalicUnits_->isChecked());
  const QStringList colourKeys = core::storage::actionColourKeys();
  for (int row = 0; row < colours_->rowCount() && row < colourKeys.size(); ++row) {
    const bool marked =
        colours_->item(row, 2) != nullptr &&
        colours_->item(row, 2)->checkState() == Qt::Checked;
    settings.setValue(QStringLiteral("colours/actions/") + colourKeys.at(row),
                      marked ? colours_->item(row, 1)->text() : QString());
  }
  settings.setValue(QStringLiteral("logging/timing"), timing_->isChecked());
  settings.setValue(QStringLiteral("logging/size_warning_mb"),
                    logSizeWarning_->value());
  settings.setValue(QStringLiteral("verification/enabled"),
                    verification_->isChecked());
  settings.setValue(QStringLiteral("verification/rsync"),
                    verification_->isChecked() && verificationRsync_->isChecked());
  settings.setValue(QStringLiteral("logging/enabled"),
                    sessionLogging_->isChecked());
  const auto readRow = [this](int row) {
    core::ExternalTool tool;
    if (row < 0 || row >= tools_->rowCount()) return tool;
    tool.name = tools_->item(row, 0)->text();
    tool.command = tools_->item(row, 1)->text();
    tool.options = tools_->item(row, 2)->text();
    tool.isDiff = row == 0;
    tool.enabled = tools_->item(row, 3) != nullptr &&
                   tools_->item(row, 3)->checkState() == Qt::Checked;
    tool.directories = tools_->item(row, 4) != nullptr &&
                       tools_->item(row, 4)->checkState() == Qt::Checked;
    tool.journal = tools_->item(row, 5) != nullptr &&
                   tools_->item(row, 5)->checkState() == Qt::Checked;
    tool.terminal = tools_->item(row, 6) != nullptr &&
                    tools_->item(row, 6)->checkState() == Qt::Checked;
    return tool;
  };
  QVector<core::ExternalTool> tools;
  QStringList commands;
  for (int row = 1; row < tools_->rowCount(); ++row) {
    const core::ExternalTool tool = readRow(row);
    tools.append(tool);
    commands << tool.command;
  }
  core::ExternalTool diff = readRow(0);
  if (diff.name.isEmpty()) diff.name = QStringLiteral("Diff Tool");
  core::saveDiffTool(diff);
  core::saveExternalTools(tools);
  settings.setValue(QStringLiteral("tools/commands"), commands);
  settings.setValue(QStringLiteral("decisions/detect-inherited"), detectInherited_->isChecked());
  const bool rawRsync =
      sessionLogging_->isChecked() && rawRsync_->isChecked();
  settings.setValue(QStringLiteral("logging/rsync_output"), rawRsync);
  settings.setValue(QStringLiteral("logging/rsync_compare"),
                    rawRsync && rsyncCompare_->isChecked());
  settings.setValue(QStringLiteral("logging/rsync_metadata"),
                    rawRsync && rsyncMetadata_->isChecked());
  settings.setValue(QStringLiteral("logging/rsync_synchronization"),
                    rawRsync && rsyncSynchronization_->isChecked());
  settings.setValue(QStringLiteral("logging/rsync_verification"),
                    rawRsync && rsyncVerification_->isChecked());
  settings.setValue(QStringLiteral("advanced/dest_metadata_two_pass"), twoPass_->isChecked());
  settings.setValue(QStringLiteral("advanced/inventory_preload"), inventoryPreload_->isChecked());
  const QString program = rsyncProgram_->text().trimmed();
  settings.setValue(QStringLiteral("advanced/rsync_program"),
                    program.isEmpty() ? QStringLiteral("rsync") : program);
  settings.sync();
}

}  // namespace qt_rsync::ui
