#include "ui/SyncDialog.h"

#include "ui/DialogGeometry.h"
#include "ui/WindowHints.h"

#include <QCheckBox>
#include <QEvent>
#include <QFileInfo>
#include <QFontMetrics>
#include <QGridLayout>
#include <QLabel>
#include <QPalette>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QHBoxLayout>
#include <QResizeEvent>
#include <QShowEvent>
#include <QSizePolicy>
#include <QSplitter>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

#include "core/Command.h"
#include "model/DataStore.h"

namespace qt_rsync::ui {
namespace {

// QFormLayout/QVBoxLayout do not honour heightForWidth for word-wrapped
// labels. Reserve the height the wrapped text actually needs so the next row
// cannot paint over it.
void reserveWrappedHeight(QLabel* label, int width) {
  const QRect box = QFontMetrics(label->font()).boundingRect(
      QRect(0, 0, width, QWIDGETSIZE_MAX), Qt::TextWordWrap | Qt::AlignLeft,
      label->text());
  label->setMinimumHeight(box.height() + 2);
}

}  // namespace

SyncDialog::SyncDialog(const core::SyncProfile& profile,
                       const core::ExecutionPlan& plan,
                       const QString& filterFilePath, QWidget* parent,
                       bool verified, bool secondDryRun,
                       const QString& rsyncProgram, bool fuzzyTree,
                       bool fuzzyTreeExtended, bool fuzzyTreeLink,
                       bool comparisonHidden)
    : QDialog(parent), verified_(verified) {
  applyCloseOnlyHints(*this);
  setWindowTitle(QStringLiteral("Review synchronization"));
  // Wide rather than tall: room for long command and rule lines and for the
  // buttons, and the journal behind it stays visible.
  applySavedDialogSize(*this, QStringLiteral("sync-review"), {1180, 600});
  if (parent != nullptr) {
    const QRect frame = parent->window()->frameGeometry();
    move(frame.center().x() - width() / 2, frame.top() + 60);
  }
  auto* layout = new QVBoxLayout(this);

  const auto& summary = plan.summary;
  fingerprint_ = plan.itemsFingerprint.left(12);
  heading_ = new QLabel(this);
  heading_->setObjectName(QStringLiteral("confirmation-heading"));
  heading_->setStyleSheet(QStringLiteral("font-weight: bold;"));
  heading_->setWordWrap(true);
  layout->addWidget(heading_);

  // Endpoints and backup span the full width above both columns, so the
  // counts grid on the left and the command label on the right start level.
  // Long paths are elided in the middle; the full value stays in the tooltip.
  auto* endpoints = new QGridLayout();
  endpoints->setContentsMargins(0, 0, 0, 0);
  endpoints->setColumnStretch(1, 1);
  const auto endpointValue = [this, endpoints](int row, const QString& title,
                                               const QString& name,
                                               const QString& text) {
    endpoints->addWidget(new QLabel(title, this), row, 0);
    auto* label = new QLabel(text, this);
    label->setObjectName(name);
    label->setWordWrap(false);
    // Expanding takes the free width without inflating the dialog's sizeHint.
    label->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    label->setMinimumWidth(120);
    label->setToolTip(text);
    endpointLabels_.append(label);
    endpoints->addWidget(label, row, 1);
  };
  endpointValue(0, QStringLiteral("Source"), QStringLiteral("endpoint-source"),
                profile.source.rsyncOperand());
  endpointValue(1, QStringLiteral("Destination"),
                QStringLiteral("endpoint-destination"),
                profile.destination.rsyncOperand());
  endpointValue(2, QStringLiteral("Backup"), QStringLiteral("endpoint-backup"),
                profile.backup.directory.isEmpty() ? QStringLiteral("Disabled")
                                                   : profile.backup.directory);
  layout->addLayout(endpoints);
  layout->addSpacing(8);

  auto* body = new QHBoxLayout();
  layout->addLayout(body, 1);

  // Left: what will happen.
  auto* left = new QWidget(this);
  auto* leftLayout = new QVBoxLayout(left);
  leftLayout->setContentsMargins(0, 0, 0, 0);
  leftLayout->setSpacing(8);

  auto* grid = new QGridLayout();
  grid->setContentsMargins(0, 0, 0, 0);
  grid->setColumnStretch(1, 1);
  grid->setColumnStretch(3, 1);
  const auto addCell = [&](int row, int column, const QString& text) {
    auto* label = new QLabel(text, this);
    if (column == 0 || column == 2) {
      label->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
    }
    grid->addWidget(label, row, column);
  };
  addCell(0, 0, QStringLiteral("Included"));
  addCell(0, 1, QString::number(summary.included));
  addCell(0, 2, QStringLiteral("Create"));
  addCell(0, 3, QString::number(summary.creates));
  addCell(1, 0, QStringLiteral("Total size"));
  addCell(1, 1, model::qpy_format_size_ui(summary.includedSize));
  addCell(1, 2, QStringLiteral("Update"));
  addCell(1, 3, QString::number(summary.updates));
  addCell(2, 0, QStringLiteral("Unchecked"));
  addCell(2, 1, QString::number(summary.excluded));
  addCell(2, 2, QStringLiteral("Metadata"));
  addCell(2, 3, QString::number(summary.metadata));
  addCell(3, 0, QStringLiteral("Retained in Destination"));
  addCell(3, 1, QString::number(summary.retainedDestinationOnly));
  addCell(3, 2, QStringLiteral("Delete"));
  addCell(3, 3, QString::number(summary.deletions));
  const int leftWidth = qMax(400, grid->sizeHint().width() + 8);
  left->setFixedWidth(leftWidth);
  leftLayout->addLayout(grid);

  auto* warning = new QLabel(
      summary.destructive > 0
          ? QStringLiteral(
                "This plan contains %1 destructive operation(s). Destination "
                "files will be removed.")
                .arg(summary.destructive)
          : QStringLiteral("No destructive operations are selected."),
      this);
  warning->setStyleSheet(
      summary.destructive > 0
          ? QStringLiteral("color: #B91C1C; font-weight: bold;")
          : QStringLiteral("color: #15803D; font-weight: bold;"));
  warning->setWordWrap(true);
  reserveWrappedHeight(warning, leftWidth);
  leftLayout->addWidget(warning);
  auto* options = new QVBoxLayout();
  dryRun_ = new QCheckBox(QStringLiteral("Dry run instead of synchronizing"), this);
  dryRun_->setToolTip(QStringLiteral(
      "Run the synchronization command with --dry-run and stop there. The "
      "journal and raw log show the advisory tree-basis lines, mainly useful "
      "with --fuzzy-tree (or its extended/link variants); no files are "
      "written."));
  options->addWidget(dryRun_);
  liveOutput_ = new QCheckBox(QStringLiteral("Show live rsync output"), this);
  liveOutput_->setChecked(true);
  liveOutput_->setToolTip(QStringLiteral(
      "Shows live rsync output that tails the synchronization while it runs "
      "(in the comparison area when the log viewer is docked there, "
      "otherwise in a modeless window). Works for a dry run and a real "
      "synchronization. This does not require the raw rsync log setting."));
  options->addWidget(liveOutput_);
  compareAfter_ = new QCheckBox(QStringLiteral("Compare again after synchronization"), this);
  compareAfter_->setChecked(true);
  compareAfter_->setToolTip(QStringLiteral(
      "Run a fresh dry run as soon as the transfer completes so the "
      "comparison and overview reflect the new state."));
  options->addWidget(compareAfter_);
  connect(dryRun_, &QCheckBox::toggled, this, [this](bool) { updateButtons(); });
  // The docked log viewer replaced the comparison panes, so the user
  // cannot inspect what Verify/Synchronize will act on from here.
  comparisonHiddenNote_ = new QLabel(
      QStringLiteral(
          "The comparison is hidden behind the log viewer. Exit this "
          "dialog and close the log viewer to inspect the comparison "
          "view before synchronizing."),
      this);
  comparisonHiddenNote_->setObjectName(
      QStringLiteral("comparison-hidden-note"));
  comparisonHiddenNote_->setWordWrap(true);
  const QColor noteBase = palette().color(QPalette::Base);
  const bool noteDark =
      (noteBase.red() * 299 + noteBase.green() * 587 + noteBase.blue() * 114) / 255 <
      128;
  comparisonHiddenNote_->setStyleSheet(
      QStringLiteral("color: %1; font-weight: bold;")
          .arg(noteDark ? QStringLiteral("#FACC15")
                        : QStringLiteral("#A16207")));
  reserveWrappedHeight(comparisonHiddenNote_, leftWidth);
  comparisonHiddenNote_->setVisible(comparisonHidden);
  options->addWidget(comparisonHiddenNote_);
  leftLayout->addLayout(options);
  leftLayout->addStretch(1);
  body->addWidget(left);

  // Right: the command and the decision rules, in a splitter.
  auto* commandPanel = new QWidget(this);
  auto* commandLayout = new QVBoxLayout(commandPanel);
  commandLayout->setContentsMargins(0, 0, 0, 0);
  commandLabel_ = new QLabel(this);
  commandLabel_->setObjectName(QStringLiteral("command-label"));
  commandLabel_->setStyleSheet(QStringLiteral("font-weight: bold;"));
  commandLayout->addWidget(commandLabel_);
  command_ = new QPlainTextEdit(this);
  command_->setObjectName(QStringLiteral("command-preview"));
  command_->setReadOnly(true);
  command_->setLineWrapMode(QPlainTextEdit::WidgetWidth);
  command_->setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
  command_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  commandLayout->addWidget(command_);
  syncCommand_ = core::buildSyncSpec(profile, filterFilePath, rsyncProgram,
                                     fuzzyTree, false, fuzzyTreeExtended,
                                     fuzzyTreeLink)
                     .shellCommand();

  auto* rulesLabel = new QLabel(
      QStringLiteral("Decision rules, used by Verify and Synchronize (%1)")
          .arg(QFileInfo(filterFilePath).fileName()),
      this);
  rulesLabel->setStyleSheet(QStringLiteral("font-weight: bold;"));
  auto* rulesPanel = new QWidget(this);
  auto* rulesLayout = new QVBoxLayout(rulesPanel);
  rulesLayout->setContentsMargins(0, 0, 0, 0);
  rulesLayout->addWidget(rulesLabel);
  auto* rules = new QPlainTextEdit(this);
  rules->setObjectName(QStringLiteral("rules-preview"));
  rules->setReadOnly(true);
  rules->setLineWrapMode(QPlainTextEdit::NoWrap);
  const QString ruleText = core::decisionFilterText(plan);
  rules->setPlainText(ruleText.isEmpty()
                          ? QStringLiteral("# No rules: every compared change is selected.")
                          : ruleText);
  rulesLayout->addWidget(rules);
  auto* splitter = new QSplitter(Qt::Vertical, this);
  splitter->setObjectName(QStringLiteral("confirmation-preview-splitter"));
  splitter->setChildrenCollapsible(false);
  splitter->setHandleWidth(6);
  splitter->addWidget(commandPanel);
  splitter->addWidget(rulesPanel);
  splitter->setStretchFactor(0, 0);
  splitter->setStretchFactor(1, 1);
  splitter->setSizes({120, 360});
  body->addWidget(splitter, 1);

  // Bottom: the verification state and the buttons.
  auto* bottom = new QHBoxLayout();
  details_ = new QLabel(this);
  details_->setObjectName(QStringLiteral("confirmation-details"));
  details_->setStyleSheet(QStringLiteral("font-weight: bold;"));
  details_->setWordWrap(true);
  bottom->addWidget(details_, 1);
  state_ = new QLabel(this);
  state_->setObjectName(QStringLiteral("verification-state"));
  state_->setWordWrap(true);
  bottom->addWidget(state_, 1);
  progress_ = new QProgressBar(this);
  progress_->setRange(0, 0);
  progress_->setFixedWidth(120);
  progress_->hide();
  bottom->addWidget(progress_);
  verify_ = new QPushButton(QStringLiteral("Verify"), this);
  verify_->setObjectName(QStringLiteral("verify-button"));
  verify_->setAutoDefault(false);
  synchronize_ = new QPushButton(QStringLiteral("Synchronize Now"), this);
  synchronize_->setObjectName(QStringLiteral("synchronize-button"));
  synchronize_->setAutoDefault(false);
  synchronize_->setIcon(style()->standardIcon(QStyle::SP_DialogOkButton));
  close_ = new QPushButton(QStringLiteral("Cancel"), this);
  close_->setObjectName(QStringLiteral("close-button"));
  close_->setAutoDefault(false);
  close_->setIcon(style()->standardIcon(QStyle::SP_DialogCancelButton));
  for (QPushButton* button : {verify_, synchronize_}) {
    button->setAttribute(Qt::WA_Hover, true);
    button->installEventFilter(this);
    bottom->addWidget(button);
  }
  bottom->addWidget(close_);
  layout->addLayout(bottom);
  connect(verify_, &QPushButton::clicked, this, &SyncDialog::verifyRequested);
  connect(synchronize_, &QPushButton::clicked, this, &SyncDialog::accept);
  connect(close_, &QPushButton::clicked, this, &SyncDialog::reject);

  setDetails(secondDryRun);
  setVerification(false, QString());
}

void SyncDialog::setDetails(bool secondDryRun) {
  heading_->setText(QStringLiteral("Review %1 synchronization (fingerprint: %2)")
                        .arg(verified_ ? QStringLiteral("verified") : QStringLiteral("selected"),
                             fingerprint_));
  // Say what the verification was based on, only when one ran.
  const QString note =
      !verified_ ? QString()
      : secondDryRun
          ? QStringLiteral("This confirmation is based on a verified second dry run. ")
          : QStringLiteral(
                "This confirmation is based on decisions verified against the "
                "reviewed comparison. ");
  details_->setText(note +
                    QStringLiteral("Confirming runs write-capable rsync for the "
                                   "reviewed plan; its decision filter is temporary."));
  reserveWrappedHeight(details_, 480);
}

void SyncDialog::setVerification(bool required, const QString& verifyCommand) {
  required_ = required;
  verifyCommand_ = verifyCommand;
  verify_->setToolTip(
      verifyCommand.isEmpty()
          ? QStringLiteral("Check the selected decisions against the reviewed "
                           "comparison (no rsync run).")
          : QStringLiteral("Run a second rsync dry run with the decision rules and "
                           "compare it with the reviewed comparison."));
  synchronize_->setToolTip(QStringLiteral("Run the write-capable rsync shown above."));
  if (!verified_) {
    state_->setText(required ? QStringLiteral("Verification is required before "
                                              "synchronizing.")
                             : QStringLiteral("Verification is optional."));
    state_->setStyleSheet(QString());
  }
  // The default action: Verify while it is needed, otherwise Synchronize.
  const bool verifyFirst = required && !verified_;
  (verifyFirst ? verify_ : synchronize_)->setDefault(true);
  (verifyFirst ? synchronize_ : verify_)->setDefault(false);
  (verifyFirst ? verify_ : synchronize_)->setFocus();
  showCommand(verifyFirst);
  updateButtons();
}

void SyncDialog::showCommand(bool verify) {
  if (verify) {
    commandLabel_->setText(QStringLiteral("Verify"));
    command_->setPlainText(
        verifyCommand_.isEmpty()
            ? QStringLiteral("No rsync run: the selected decisions are checked "
                             "against the comparison you reviewed. Enable \"Verify "
                             "with a second rsync dry run\" in Settings > Advanced "
                             "for a dry run with these rules.")
            : verifyCommand_);
  } else {
    commandLabel_->setText(QStringLiteral("Synchronize: rsync command"));
    command_->setPlainText(syncCommand_);
  }
  command_->setToolTip(command_->toPlainText());
}

void SyncDialog::updateButtons() {
  verify_->setEnabled(!verifying_);
  synchronize_->setEnabled(!verifying_ && (!required_ || verified_));
  compareAfter_->setEnabled(!verifying_ && !dryRun_->isChecked());
  dryRun_->setEnabled(!verifying_);
  liveOutput_->setEnabled(!verifying_);
  close_->setText(verifying_ ? QStringLiteral("Stop") : QStringLiteral("Cancel"));
  close_->setToolTip(verifying_ ? QStringLiteral("Stop the verification.")
                                : QStringLiteral("Close without synchronizing."));
  progress_->setVisible(verifying_);
}

void SyncDialog::verificationStarted() {
  verifying_ = true;
  state_->setText(QStringLiteral("Verifying the selected decisions..."));
  state_->setStyleSheet(QString());
  updateButtons();
}

void SyncDialog::verificationFinished(Outcome outcome, const QString& message,
                                      bool secondDryRun) {
  verifying_ = false;
  verified_ = outcome == Outcome::Verified;
  static const char* colours[] = {"#15803D", "#B45309", "#B91C1C", "#6B7280"};
  state_->setText(message);
  state_->setStyleSheet(QStringLiteral("color: %1; font-weight: bold;")
                            .arg(QLatin1String(colours[static_cast<int>(outcome)])));
  setDetails(secondDryRun);
  updateButtons();
  if (verified_) {
    synchronize_->setDefault(true);
    verify_->setDefault(false);
    synchronize_->setFocus();
    showCommand(false);
  }
}

bool SyncDialog::eventFilter(QObject* watched, QEvent* event) {
  // Hovering a button shows the command it runs; leaving it shows the
  // default action's command again.
  if (event->type() == QEvent::HoverEnter) {
    if (watched == verify_) showCommand(true);
    if (watched == synchronize_) showCommand(false);
  } else if (event->type() == QEvent::HoverLeave &&
             (watched == verify_ || watched == synchronize_)) {
    showCommand(required_ && !verified_);
  }
  return QDialog::eventFilter(watched, event);
}

void SyncDialog::refreshEndpointLabels() {
  for (QLabel* label : endpointLabels_) {
    if (label == nullptr) continue;
    if (label->width() <= 0) {
      label->setText(label->toolTip());
      continue;
    }
    label->setText(QFontMetrics(label->font()).elidedText(
        label->toolTip(), Qt::ElideMiddle, label->width()));
  }
}

void SyncDialog::resizeEvent(QResizeEvent* event) {
  QDialog::resizeEvent(event);
  refreshEndpointLabels();
}

void SyncDialog::showEvent(QShowEvent* event) {
  QDialog::showEvent(event);
  // The form layout has no final field widths until the event loop runs.
  QTimer::singleShot(0, this, &SyncDialog::refreshEndpointLabels);
}

void SyncDialog::reject() {
  // Esc, the window's close button and Stop end a running verification
  // first; the dialog closes only when nothing runs.
  if (verifying_) {
    emit stopRequested();
    return;
  }
  QDialog::reject();
}

bool SyncDialog::compareAfterSync() const {
  return compareAfter_ != nullptr && compareAfter_->isChecked();
}

bool SyncDialog::dryRunRequested() const {
  return dryRun_ != nullptr && dryRun_->isEnabled() && dryRun_->isChecked();
}

bool SyncDialog::liveOutputRequested() const {
  return liveOutput_ != nullptr && liveOutput_->isEnabled() &&
         liveOutput_->isChecked();
}

}  // namespace qt_rsync::ui
