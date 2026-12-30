#include "ui/ProfileEditorDialog.h"

#include <QAbstractItemView>
#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileDialog>
#include <QFontMetrics>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QResizeEvent>
#include <QSizePolicy>
#include <QTabWidget>
#include <QTextBlock>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include <functional>

#include "core/Filter.h"
#include "ui/FilterEditorWidget.h"
#include "ui/Icons.h"
#include "ui/DialogGeometry.h"
#include "ui/WindowHints.h"

namespace qt_rsync::ui {
namespace {

class FuzzyBasisCombo : public QComboBox {
 public:
  using QComboBox::QComboBox;

  void showPopup() override {
    if (currentIndex() >= 0) {
      const QModelIndex index = model()->index(currentIndex(), 0);
      view()->setCurrentIndex(index);
      view()->scrollTo(index);
    }
    QComboBox::showPopup();
  }
};

QCheckBox* addCheck(QVBoxLayout* layout, const QString& text, bool checked,
                    const std::function<void(bool)>& changed,
                    const QString& tip = {}) {
  auto* box = new QCheckBox(text);
  box->setObjectName(text);
  box->setChecked(checked);
  if (!tip.isEmpty()) box->setToolTip(tip);
  QObject::connect(box, &QCheckBox::toggled, box, changed);
  layout->addWidget(box);
  return box;
}

void addTip(QWidget* widget, const QString& option, const QString& text) {
  widget->setToolTip(option + QLatin1Char('\n') + text);
}

QComboBox* addCombo(QFormLayout* form, const QString& label,
                    const QVector<QPair<QString, int>>& values, int current) {
  auto* combo = new QComboBox;
  combo->setObjectName(label);
  for (const auto& value : values) combo->addItem(value.first, value.second);
  const int index = combo->findData(current);
  if (index >= 0) combo->setCurrentIndex(index);
  form->addRow(label, combo);
  return combo;
}

}  // namespace

ProfileEditorDialog::ProfileEditorDialog(const core::SyncProfile& profile,
                                         QWidget* parent,
                                         const QString& section)
    : ProfileEditorDialog(profile, parent, section, false) {}

ProfileEditorDialog::ProfileEditorDialog(const core::SyncProfile& profile,
                                         QWidget* parent,
                                         const QString& section, bool snapshot)
    : QDialog(parent), profile_(profile) {
  applyCloseOnlyHints(*this);
  applySavedDialogSize(*this, QStringLiteral("profile-editor"), {640, 560});
  if (snapshot) {
    // Only the widgets are needed for the default-value snapshot.
    (void)section;
  }
  setWindowTitle(QStringLiteral("Edit profile"));
  auto* layout = new QVBoxLayout(this);
  auto* tabs = new QTabWidget(this);
  layout->addWidget(tabs, 1);

  // Options tab.
  auto* options = new QWidget(tabs);
  auto* optionsLayout = new QVBoxLayout(options);

  // Transfer: sync mode and delete timing.
  auto* transferGroup = new QGroupBox(QStringLiteral("Transfer"), options);
  auto* transferForm = new QFormLayout(transferGroup);
  auto* mode = addCombo(
      transferForm, QStringLiteral("Sync mode"),
      {{QStringLiteral("Update"), static_cast<int>(core::SyncMode::Update)},
       {QStringLiteral("Mirror"), static_cast<int>(core::SyncMode::Mirror)},
       {QStringLiteral("New only"), static_cast<int>(core::SyncMode::NewOnly)}},
      static_cast<int>(profile.transfer.mode));
  addTip(mode, QStringLiteral("--delete-* / --ignore-existing"),
         QStringLiteral(
             "Update transfers changes, Mirror also deletes destination-only "
             "items, New Only copies missing items and never updates."));
  connect(mode, qOverload<int>(&QComboBox::currentIndexChanged), this,
          [this, mode](int index) {
            profile_.transfer.mode =
                static_cast<core::SyncMode>(mode->itemData(index).toInt());
          });
  deleteTiming_ = addCombo(
      transferForm, QStringLiteral("Delete timing"),
      {{QStringLiteral("Before"), static_cast<int>(core::DeleteTiming::Before)},
       {QStringLiteral("During"), static_cast<int>(core::DeleteTiming::During)},
       {QStringLiteral("Delay"), static_cast<int>(core::DeleteTiming::Delay)},
       {QStringLiteral("After"), static_cast<int>(core::DeleteTiming::After)}},
      static_cast<int>(profile.transfer.deleteTiming));
  const auto deleteTip = [](bool forced) {
    return QStringLiteral(
               "When rsync removes destination-only items during a Mirror "
               "sync.") +
           (forced ? QStringLiteral(
                         "\n\n--fuzzy needs --delete-after so a same-directory "
                         "basis is not deleted before it is used. The choice "
                         "is forced while --fuzzy or Both is selected. The "
                         "destination can temporarily hold both old and new "
                         "data, up to about twice its size (plus backups), "
                         "until the final delete. Use --fuzzy-tree alone if "
                         "you need Before/During/Delay. See the Fuzzy basis "
                         "tooltip above.")
                   : QStringLiteral(
                         "\n\nAll modes work with --fuzzy-tree; rsync defers "
                         "deletion of a basis used by the transfer. See the "
                         "Fuzzy basis tooltip above for the --fuzzy/"
                         "--delete-after trade-off."));
  };
  addTip(deleteTiming_,
         QStringLiteral(
             "--delete-before / --delete-during / --delete-delay / --delete-after"),
         deleteTip(false));
  connect(deleteTiming_, qOverload<int>(&QComboBox::currentIndexChanged), this,
          [this](int index) {
            profile_.transfer.deleteTiming =
                static_cast<core::DeleteTiming>(
                    deleteTiming_->itemData(index).toInt());
          });
  optionsLayout->addWidget(transferGroup);

  // Transfer options: the per-run rsync switches.
  auto* behavioursGroup = new QGroupBox(QStringLiteral("Transfer options"),
                                        options);
  auto* behaviours = new QVBoxLayout(behavioursGroup);
  addCheck(behaviours, QStringLiteral("Compress data during transfer"),
           profile.transfer.compress,
           [this](bool on) { profile_.transfer.compress = on; },
           QStringLiteral("--compress / --no-compress\nCompress transfer data."));
  addCheck(behaviours, QStringLiteral("Compare files by checksum"),
           profile.transfer.checksum,
           [this](bool on) { profile_.transfer.checksum = on; },
           QStringLiteral("--checksum\nCompare whole-file checksums instead "
                          "of size and time. With --fuzzy-tree this lets files "
                          "with whole-second timestamps be adopted without "
                          "transfer after a full checksum check."));
  addCheck(behaviours,
           QStringLiteral("Keep partial files in .rsync-partial"),
           !profile.transfer.partialDir.isEmpty(),
           [this](bool on) {
             profile_.transfer.partialDir =
                 on ? QStringLiteral(".rsync-partial") : QString();
           },
           QStringLiteral(
               "--partial-dir=.rsync-partial and --partial\nKeep interrupted "
               "transfers in a side folder so they can resume."));
  addCheck(behaviours, QStringLiteral("Update files in place"),
           profile.transfer.inplace,
           [this](bool on) { profile_.transfer.inplace = on; },
           QStringLiteral("--inplace\nWrite updated files directly instead "
                          "of replacing them. With --fuzzy-tree-link, exact "
                          "matches are not linked in place."));
  auto* fuzzyRow = new QHBoxLayout();
  fuzzyRow->addWidget(new QLabel(QStringLiteral("Fuzzy basis:"), options));
  fuzzy_ = new FuzzyBasisCombo(options);
  fuzzy_->setObjectName(QStringLiteral("fuzzy-combo"));
  fuzzy_->addItem(QStringLiteral("Off"), 0);
  fuzzy_->addItem(QStringLiteral("--fuzzy (same directory)"), 1);
  fuzzy_->addItem(QStringLiteral("--fuzzy-tree (whole destination)"), 2);
  fuzzy_->addItem(QStringLiteral("Both (tree first, fuzzy fallback)"), 3);
  const int fuzzyCurrent = profile.transfer.fuzzyTree
                               ? (profile.transfer.fuzzy ? 3 : 2)
                               : (profile.transfer.fuzzy ? 1 : 0);
  fuzzy_->setCurrentIndex(fuzzy_->findData(fuzzyCurrent));
  fuzzy_->setMinimumHeight(fuzzy_->sizeHint().height());
  fuzzy_->setToolTip(QStringLiteral(
      "--fuzzy looks only in the file's own directory. --fuzzy-tree searches "
      "the whole destination tree and needs a patched rsync; the startup "
      "journal reports whether the selected binary supports it (and its "
      "extended/link variants). Both tries the tree first and falls back to "
      "--fuzzy. Both is rarely needed: the tree search also covers the same "
      "directory, except when a same-directory basis is more than 4x smaller "
      "or larger (for example a rotating log that grew a lot), or when "
      "alternate basis trees are configured with --compare-dest/--copy-dest/"
      "--link-dest and -yy (qt-rsync does not set those).\n\n"
      "Selecting --fuzzy or Both forces Delete timing to After, so a "
      "same-directory basis is not removed before use. The destination can "
      "temporarily hold both old and new data, up to about twice its size "
      "(plus backups), until the final delete. --fuzzy-tree alone keeps the "
      "selected delete timing and defers only the deletion of bases it uses.\n\n"
      "The separate --fuzzy-tree-link checkbox opts in to inode sharing: "
      "exact extraneous tree matches may be hard-linked with --delete when "
      "attributes match (not with --inplace), and same-size/same-second "
      "delta bases may be verified and linked."));
  const auto syncFuzzyDelete = [this, deleteTip]() {
    const int choice = fuzzy_->currentData().toInt();
    profile_.transfer.fuzzy = (choice == 1 || choice == 3);
    profile_.transfer.fuzzyTree = (choice == 2 || choice == 3);
    const bool forced = profile_.transfer.fuzzy;
    if (forced) {
      deleteTiming_->setCurrentIndex(
          deleteTiming_->findData(static_cast<int>(core::DeleteTiming::After)));
      profile_.transfer.deleteTiming = core::DeleteTiming::After;
    }
    deleteTiming_->setEnabled(!forced);
    addTip(deleteTiming_,
           QStringLiteral("--delete-before / --delete-during / --delete-delay / "
                          "--delete-after"),
           deleteTip(forced));
    const bool tree = profile_.transfer.fuzzyTree;
    if (fuzzyTreeLink_ != nullptr) {
      fuzzyTreeLink_->setEnabled(tree);
      if (!tree && fuzzyTreeLink_->isChecked()) {
        fuzzyTreeLink_->setChecked(false);
      }
    }
    const core::WholeFileMode wholeMode =
        wholeFileMode_ != nullptr
            ? static_cast<core::WholeFileMode>(
                  wholeFileMode_->currentData().toInt())
            : core::WholeFileMode::Auto;
    const QString wholeNote =
        wholeMode == core::WholeFileMode::Whole
            ? QStringLiteral(
                  " --whole-file is selected: files are copied whole instead "
                  "of using delta transfer.")
            : wholeMode == core::WholeFileMode::Delta
                  ? QStringLiteral(
                        " --no-whole-file is selected: delta transfer is "
                        "forced even for local copies.")
                  : QStringLiteral(
                        " No whole-file flag is added; rsync's defaults (and "
                        "the selected fuzzy-tree mode) apply.");
    if (fuzzyHint_ != nullptr) {
      if (forced) {
        fuzzyHint_->setText(
            QStringLiteral(
                "Delete timing is forced to After while --fuzzy is enabled: a "
                "same-directory basis stays until the transfer ends, and the "
                "destination can temporarily hold roughly twice its data (plus "
                "backups). Use --fuzzy-tree alone to keep Before/During/Delay.") +
            wholeNote);
      } else if (tree) {
        fuzzyHint_->setText(
            QStringLiteral("Basis deletions are deferred; the selected "
                           "delete timing remains in effect.") +
            wholeNote +
            (profile_.transfer.fuzzyTreeLink
                 ? QStringLiteral(
                       " --fuzzy-tree-link is enabled: exact extraneous matches "
                       "can be hard-linked with --delete, and same-size/"
                       "same-second bases may be verified and linked.")
                 : QString()));
      } else {
        fuzzyHint_->setText(
            QStringLiteral(
                "No fuzzy basis search. --fuzzy-tree can find moved or "
                "renamed files and keeps all delete timings.") +
            wholeNote);
      }
      fitFuzzyHint();
    }
  };
  connect(fuzzy_, qOverload<int>(&QComboBox::currentIndexChanged), this,
          [syncFuzzyDelete](int) { syncFuzzyDelete(); });
  fuzzyRow->addWidget(fuzzy_);
  fuzzyRow->addStretch(1);
  behaviours->addLayout(fuzzyRow);
  fuzzyHint_ = new QLabel(behavioursGroup);
  fuzzyHint_->setObjectName(QStringLiteral("fuzzy-hint"));
  fuzzyHint_->setWordWrap(true);
  fuzzyHint_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum);
  behaviours->addWidget(fuzzyHint_);
  syncFuzzyDelete();
  fuzzyTreeLink_ = addCheck(
      behaviours, QStringLiteral("Share inodes for tree matches (--fuzzy-tree-link)"),
      profile.transfer.fuzzyTreeLink,
      [this, syncFuzzyDelete](bool on) {
        profile_.transfer.fuzzyTreeLink = on;
        syncFuzzyDelete();
      },
      QStringLiteral(
          "--fuzzy-tree-link\nOpt-in inode sharing for whole-tree fuzzy "
          "matching (--fuzzy-tree-link implies extended/tree). Exact "
          "extraneous matches can be hard-linked when --delete is active and "
          "attributes already match; same-size/same-second delta bases may be "
          "verified and then linked. Inode sharing is visible in the "
          "destination, so it is never enabled by default and is not applied "
          "to --inplace exact matches. Disabled when there is no tree-basis "
          "search."));
  syncFuzzyDelete();
  auto* wholeRow = new QHBoxLayout();
  wholeRow->addWidget(new QLabel(QStringLiteral("Whole-file:"), options));
  wholeFileMode_ = new QComboBox(options);
  wholeFileMode_->setObjectName(QStringLiteral("whole-file-mode"));
  wholeFileMode_->addItem(
      QStringLiteral("Auto (rsync default, no flag)"),
      static_cast<int>(core::WholeFileMode::Auto));
  wholeFileMode_->addItem(
      QStringLiteral("Whole file (--whole-file)"),
      static_cast<int>(core::WholeFileMode::Whole));
  wholeFileMode_->addItem(
      QStringLiteral("Force delta (--no-whole-file)"),
      static_cast<int>(core::WholeFileMode::Delta));
  wholeFileMode_->setCurrentIndex(wholeFileMode_->findData(
      static_cast<int>(profile.transfer.wholeFileMode)));
  wholeFileMode_->setMinimumHeight(wholeFileMode_->sizeHint().height());
  addTip(wholeFileMode_, QStringLiteral("--whole-file / --no-whole-file"),
         QStringLiteral(
             "Choose Auto to pass neither flag and leave rsync and fuzzy-tree "
             "defaults intact; Whole file passes --whole-file (useful for "
             "spinning disks); Force delta passes --no-whole-file (useful "
             "for local fuzzy-tree delta transfers)."));
  wholeRow->addWidget(wholeFileMode_);
  wholeRow->addStretch(1);
  behaviours->addLayout(wholeRow);
  connect(wholeFileMode_, qOverload<int>(&QComboBox::currentIndexChanged),
          this, [this, syncFuzzyDelete](int index) {
            profile_.transfer.wholeFileMode =
                static_cast<core::WholeFileMode>(
                    wholeFileMode_->itemData(index).toInt());
            syncFuzzyDelete();
          });
  syncFuzzyDelete();
  addCheck(behaviours, QStringLiteral("Copy symlinks as copies"),
           profile.transfer.copyLinks,
           [this](bool on) { profile_.transfer.copyLinks = on; },
           QStringLiteral("--copy-links\nCopy symlink targets as files or "
                          "folders."));
  addCheck(behaviours,
           QStringLiteral("Do not cross file-system boundaries"),
           profile.transfer.oneFileSystem,
           [this](bool on) { profile_.transfer.oneFileSystem = on; },
           QStringLiteral("--one-file-system\nDo not cross mounted "
                          "file-system boundaries."));
  addCheck(behaviours, QStringLiteral("Ignore modification times"),
           profile.transfer.ignoreTimes,
           [this](bool on) { profile_.transfer.ignoreTimes = on; },
           QStringLiteral("--ignore-times\nTransfer files even when size and "
                          "time match."));
  addCheck(behaviours, QStringLiteral("Transfer sparse files efficiently"),
           profile.transfer.sparse,
           [this](bool on) { profile_.transfer.sparse = on; },
           QStringLiteral("--sparse\nStore sequences of zeroes efficiently. "
                          "With --fuzzy-tree-link this skips reflink cloning "
                          "and verify-then-link, so only network transfer is "
                          "saved."));
  optionsLayout->addWidget(behavioursGroup);

  // Conflict policy.
  auto* conflictGroup = new QGroupBox(QStringLiteral("Conflict policy"),
                                      options);
  auto* conflictLayout = new QFormLayout(conflictGroup);
  auto* conflict = addCombo(
      conflictLayout, QStringLiteral("Policy"),
      {{QStringLiteral("Override"), static_cast<int>(core::ConflictPolicy::Override)},
       {QStringLiteral("Skip"), static_cast<int>(core::ConflictPolicy::Skip)},
       {QStringLiteral("Unselect"), static_cast<int>(core::ConflictPolicy::Unselect)}},
      static_cast<int>(profile.conflict));
  addTip(conflict, QStringLiteral("conflict policy"),
         QStringLiteral(
             "Controls what happens when a file changes on both sides between "
             "the comparison and the synchronization."));
  connect(conflict, qOverload<int>(&QComboBox::currentIndexChanged), this,
          [this, conflict](int index) {
            profile_.conflict = static_cast<core::ConflictPolicy>(
                conflict->itemData(index).toInt());
          });
  auto* conflictHint = new QLabel(
      QStringLiteral(
          "The conflict policy controls what happens when a file changes on "
          "both sides between the comparison and the synchronization."),
      conflictGroup);
  conflictHint->setWordWrap(true);
  conflictLayout->addRow(QString(), conflictHint);
  optionsLayout->addWidget(conflictGroup);

  // Comparison: fetch the unchanged inventory after a compare.
  auto* comparisonGroup = new QGroupBox(QStringLiteral("Comparison"), options);
  auto* comparisonLayout = new QVBoxLayout(comparisonGroup);
  addCheck(comparisonLayout,
           QStringLiteral(
               "Fetch the unchanged inventory automatically after a comparison"),
           profile.inventoryAfterCompare,
           [this](bool on) { profile_.inventoryAfterCompare = on; });
  optionsLayout->addWidget(comparisonGroup);
  optionsLayout->addStretch(1);
  tabs->addTab(options, QStringLiteral("Options"));

  // Preservation tab.
  auto* preservation = new QWidget(tabs);
  auto* preservationLayout = new QVBoxLayout(preservation);
  addCheck(preservationLayout, QStringLiteral("Archive mode"),
           profile.preservation.archive,
           [this](bool on) { profile_.preservation.archive = on; },
           QStringLiteral("--archive\nRecurse and preserve permissions, times, "
                          "links and devices."));
  addCheck(preservationLayout, QStringLiteral("Preserve hard links"),
           profile.preservation.hardLinks,
           [this](bool on) { profile_.preservation.hardLinks = on; },
           QStringLiteral("--hard-links\nPreserve hard links between files."));
  addCheck(preservationLayout, QStringLiteral("Preserve ACLs"),
           profile.preservation.acls,
           [this](bool on) { profile_.preservation.acls = on; },
           QStringLiteral("--acls\nPreserve POSIX access control lists."));
  addCheck(preservationLayout, QStringLiteral("Preserve extended attributes"),
           profile.preservation.xattrs,
           [this](bool on) { profile_.preservation.xattrs = on; },
           QStringLiteral("--xattrs\nPreserve extended attributes."));
  addCheck(preservationLayout, QStringLiteral("Keep numeric IDs"),
           profile.preservation.numericIds,
           [this](bool on) { profile_.preservation.numericIds = on; },
           QStringLiteral("--numeric-ids\nKeep numeric owner and group IDs."));
  preservationLayout->addStretch(1);
  tabs->addTab(preservation, QStringLiteral("Preservation"));

  // Backup tab.
  auto* backup = new QWidget(tabs);
  auto* backupLayout = new QVBoxLayout(backup);
  auto* backupRow = new QHBoxLayout();
  auto* backupEdit = new QLineEdit(profile.backup.directory, backup);
  backupEdit->setObjectName(QStringLiteral("backup-directory"));
  backupEdit->setPlaceholderText(QStringLiteral("Empty disables backups"));
  addTip(backupEdit, QStringLiteral("--backup and --backup-dir=DIRECTORY"),
         QStringLiteral(
             "Keep replaced files in a destination-side backup folder."));
  backupRow->addWidget(backupEdit, 1);
  auto* browse = new QToolButton(backup);
  browse->setIcon(icons::toolbarIcon(QStringLiteral("folder-add")));
  browse->setToolTip(QStringLiteral("Browse for the backup directory"));
  browse->setAccessibleName(QStringLiteral("Browse backup directory"));
  auto* open = new QToolButton(backup);
  open->setIcon(icons::toolbarIcon(QStringLiteral("folder")));
  open->setToolTip(QStringLiteral("Open the backup directory"));
  open->setAccessibleName(QStringLiteral("Open backup directory"));
  backupRow->addWidget(browse);
  backupRow->addWidget(open);
  backupLayout->addLayout(backupRow);
  addCheck(backupLayout, QStringLiteral("Protect nested backup directory"),
           profile.backup.protectNested,
           [this](bool on) { profile_.backup.protectNested = on; },
           QStringLiteral("P /.backup/***\nProtect the nested backup folder "
                          "from deletion."));
  auto* backupHint = new QLabel(
      QStringLiteral(
          "An empty directory disables backups. The same directory is used by "
          "the backup toolbar button and by the profile."),
      backup);
  backupHint->setWordWrap(true);
  backupLayout->addWidget(backupHint);
  backupLayout->addStretch(1);
  connect(backupEdit, &QLineEdit::textChanged, this,
          [this](const QString& text) { profile_.backup.directory = text; });
  connect(browse, &QToolButton::clicked, this, [this, backupEdit]() {
    const QString chosen = QFileDialog::getExistingDirectory(
        this, QStringLiteral("Choose backup directory"),
        profile_.backup.directory);
    if (!chosen.isEmpty()) backupEdit->setText(chosen);
  });
  connect(open, &QToolButton::clicked, this, [this]() {
    if (!profile_.backup.directory.isEmpty()) {
      QDesktopServices::openUrl(
          QUrl::fromLocalFile(profile_.backup.directory));
    }
  });
  tabs->addTab(backup, QStringLiteral("Backup"));

  // Filters tab.
  auto* filters = new QWidget(tabs);
  auto* filtersLayout = new QVBoxLayout(filters);
  filtersLayout->setContentsMargins(0, 0, 0, 0);
  auto* filterWidget = new FilterEditorWidget(filters, profile.filterText);
  filterWidget->editor()->setObjectName(QStringLiteral("filter-editor"));
  filtersLayout->addWidget(filterWidget, 1);
  connect(filterWidget->editor(), &QPlainTextEdit::textChanged, this,
          [this, filterWidget]() {
            profile_.filterText = filterWidget->text();
            profile_.filters = filterWidget->rules();
          });
  tabs->addTab(filters, QStringLiteral("Filters"));

  if (!snapshot) {
    // Values from a dialog built from a default profile. Widget object names
    // are their labels/text, so the same widgets in this dialog can be reset
    // without touching the other tabs.
    ProfileEditorDialog defaults(core::SyncProfile(), nullptr,
                                 QStringLiteral("options"), true);
    const auto capture = [this](QObject* object) {
      const QString key = object->objectName();
      if (key.isEmpty()) return;
      if (auto* box = qobject_cast<QCheckBox*>(object)) {
        widgetDefaults_.insert(key, box->isChecked());
      } else if (auto* combo = qobject_cast<QComboBox*>(object)) {
        widgetDefaults_.insert(key, combo->currentIndex());
      } else if (auto* edit = qobject_cast<QLineEdit*>(object)) {
        widgetDefaults_.insert(key, edit->text());
      } else if (auto* edit = qobject_cast<QPlainTextEdit*>(object)) {
        widgetDefaults_.insert(key, edit->toPlainText());
      }
    };
    for (QCheckBox* box : defaults.findChildren<QCheckBox*>()) capture(box);
    for (QComboBox* combo : defaults.findChildren<QComboBox*>()) capture(combo);
    for (QLineEdit* edit : defaults.findChildren<QLineEdit*>()) capture(edit);
    for (QPlainTextEdit* edit : defaults.findChildren<QPlainTextEdit*>()) {
      capture(edit);
    }
  }

  // Buttons: Defaults resets only the current tab, OK validates the filters.
  auto* buttonRow = new QHBoxLayout();
  if (!snapshot) {
    auto* defaultsButton = new QPushButton(QStringLiteral("Defaults"), this);
    defaultsButton->setToolTip(
        QStringLiteral("Restore the built-in values of the current tab only. "
                       "Other tabs keep their edits; OK applies, Cancel "
                       "discards."));
    buttonRow->addWidget(defaultsButton);
    connect(defaultsButton, &QPushButton::clicked, this, [this, tabs]() {
      const auto restore = [this](QObject* object) {
        const QVariant value = widgetDefaults_.value(object->objectName());
        if (!value.isValid()) return;
        if (auto* box = qobject_cast<QCheckBox*>(object)) {
          box->setChecked(value.toBool());
        } else if (auto* combo = qobject_cast<QComboBox*>(object)) {
          combo->setCurrentIndex(value.toInt());
        } else if (auto* edit = qobject_cast<QLineEdit*>(object)) {
          edit->setText(value.toString());
        } else if (auto* edit = qobject_cast<QPlainTextEdit*>(object)) {
          edit->setPlainText(value.toString());
        }
      };
      QWidget* current = tabs->currentWidget();
      restore(current);
      for (QObject* child : current->findChildren<QObject*>()) restore(child);
    });
  }
  buttonRow->addStretch(1);
  auto* buttons = new QDialogButtonBox(
      QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
  connect(buttons, &QDialogButtonBox::accepted, this,
          [this, filterWidget, tabs, filters]() {
            if (filterWidget->firstError().has_value()) {
              tabs->setCurrentWidget(filters);
              filterWidget->revealError();
              QMessageBox::warning(
                  this, QStringLiteral("Invalid filters"),
                  QStringLiteral(
                      "Correct the highlighted line in the Filters tab first."));
              return;
            }
            profile_.filterText = filterWidget->text();
            profile_.filters = filterWidget->rules();
            accept();
          });
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  buttonRow->addWidget(buttons);
  layout->addLayout(buttonRow);

  if (section == QLatin1String("backup")) {
    tabs->setCurrentWidget(backup);
  } else if (section == QLatin1String("filters")) {
    tabs->setCurrentWidget(filters);
  } else if (section == QLatin1String("preservation")) {
    tabs->setCurrentWidget(preservation);
  }
}

void ProfileEditorDialog::fitFuzzyHint() {
  if (fuzzyHint_ == nullptr) return;
  const int width = qMax(200, this->width() - 80);
  const QRect box = QFontMetrics(fuzzyHint_->font()).boundingRect(
      QRect(0, 0, width, QWIDGETSIZE_MAX), Qt::TextWordWrap | Qt::AlignLeft,
      fuzzyHint_->text());
  const int height = box.height() + 2;
  if (fuzzyHint_->minimumHeight() != height ||
      fuzzyHint_->maximumHeight() != height) {
    fuzzyHint_->setFixedHeight(height);
    QWidget* parent = fuzzyHint_->parentWidget();
    if (parent != nullptr && parent->layout() != nullptr) {
      parent->layout()->invalidate();
    }
  }
}

void ProfileEditorDialog::resizeEvent(QResizeEvent* event) {
  QDialog::resizeEvent(event);
  fitFuzzyHint();
}

}  // namespace qt_rsync::ui
