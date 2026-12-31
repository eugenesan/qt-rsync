#include "ui/RsyncOutputWindow.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QCloseEvent>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMessageBox>
#include <QLineEdit>
#include <QPalette>
#include <QPlainTextEdit>
#include <QShortcut>
#include <QPushButton>
#include <QScrollBar>
#include <QSizePolicy>
#include <QStyle>
#include <QTextBlock>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWidget>

#include "core/Parser.h"
#include "core/Storage.h"
#include "model/DataStore.h"
#include "ui/DialogGeometry.h"
#include "ui/Icons.h"
#include "ui/LineFormat.h"
#include "ui/WindowHints.h"

namespace qt_rsync::ui {

namespace {
// Same defaults as Settings → General decision colours.
const QVector<QString>& defaultActionColours() {
  static const QVector<QString> colours{QStringLiteral("#208020"),
                                        QStringLiteral("#eab308"),
                                        QStringLiteral("#7c3aed"),
                                        QStringLiteral("#ef4444"),
                                        QStringLiteral("#a05020")};
  return colours;
}
// The view document is capped (see setMaximumBlockCount in the ctor), so
// loading or appending more lines than that only feeds the per-insert
// front-drop, which is quadratic. Viewer loads keep the newest lines that
// fit; poll chunks are capped the same way.
constexpr int kMaxDocumentBlocks = 10000;
constexpr int kMaxViewerLines = 8000;
constexpr int kMaxPollLines = 4000;

// One existing-log line in display form: journal timestamps are dropped and
// a raw itemized record becomes "<code> <path>", as in the live tail. This
// runs per line over potentially huge logs, so it is a manual stamp check
// and a plain field split, not a regex plus a full record parse. (For a
// symlink the fourth field already carries " -> target" from %n%L.)
QString viewerDisplayLine(const QString& rawLine) {
  QString line = rawLine;
  if (line.size() > 11 && line.at(4) == QLatin1Char('-') &&
      line.at(7) == QLatin1Char('-') && line.at(10) == QLatin1Char('T')) {
    bool stamp = true;
    for (int i : {0, 1, 2, 3, 5, 6, 8, 9}) {
      if (!line.at(i).isDigit()) stamp = false;
    }
    if (stamp) {
      const int space = line.indexOf(QLatin1Char(' '));
      if (space > 10) line = line.mid(space + 1);
    }
  }
  line = line.trimmed();
  if (!core::looksLikeItemizedRecord(line)) return line;
  const QStringList fields = line.split(QStringLiteral("|qt-rsync|"));
  if (fields.size() != 4) return line;
  QString code = fields.at(0).trimmed();
  if (code.size() > 11 && code.at(code.size() - 12) == QLatin1Char(')')) {
    code = code.right(11);
  }
  return code + QLatin1Char(' ') + fields.at(3);
}

bool isEntryStart(const QString& line) {
  return line.startsWith(QLatin1String("$ ")) ||
         (line.startsWith(QLatin1String("[qt-rsync:")) &&
          !line.contains(QLatin1String(":finish]"))) ||
         line.startsWith(QLatin1String("====="));
}

QString runMarkerToken(QString label) {
  label = label.toLower();
  label.replace(QLatin1Char(' '), QLatin1Char('-'));
  label.remove(QLatin1Char('('));
  label.remove(QLatin1Char(')'));
  return label;
}
}  // namespace

RsyncOutputWindow::RsyncOutputWindow(QWidget* parent, bool embedded)
    : QDialog(parent), embedded_(embedded) {
  actionColours_ = defaultActionColours();
  if (embedded_) {
    setWindowFlags(Qt::Widget);
  } else {
    setWindowTitle(QStringLiteral("rsync output"));
    setModal(false);
    applyCloseOnlyHints(*this);
    applySavedDialogSize(*this, QStringLiteral("log-viewer"), {900, 540});
    if (parent != nullptr) {
      const QRect frame = parent->window()->frameGeometry();
      move(frame.center().x() - width() / 2,
           frame.center().y() - height() / 2);
    }
  }

  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(4, 2, 4, 2);
  layout->setSpacing(2);

  const int barHeight = qMax(22, fontMetrics().height() + 4);
  auto* topBar = new QHBoxLayout();
  topBar->setContentsMargins(0, 0, 0, 0);
  topBar->setSpacing(3);

  // Left: the log path label/status. Show the file name in full and keep
  // the complete path in the tooltip so the toolbar never clips the name.
  pathLabel_ = new QLabel(this);
  pathLabel_->setObjectName(QStringLiteral("rsync-output-path"));
  pathLabel_->setTextFormat(Qt::PlainText);
  pathLabel_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
  pathLabel_->hide();
  topBar->addWidget(pathLabel_);
  logDisabledLabel_ = new QLabel(QStringLiteral("(rsync log disabled)"), this);
  logDisabledLabel_->setObjectName(QStringLiteral("rsync-output-log-disabled"));
  logDisabledLabel_->setTextFormat(Qt::PlainText);
  logDisabledLabel_->setSizePolicy(QSizePolicy::Preferred,
                                   QSizePolicy::Preferred);
  QPalette disabledPalette = logDisabledLabel_->palette();
  disabledPalette.setColor(QPalette::WindowText,
                           QColor(QStringLiteral("#D97706")));
  logDisabledLabel_->setPalette(disabledPalette);
  logDisabledLabel_->setToolTip(QStringLiteral(
      "The raw rsync log is currently disabled. Enable logging and Log raw "
      "rsync output in Settings > Logging to keep it up to date."));
  logDisabledLabel_->hide();
  topBar->addWidget(logDisabledLabel_);
  status_ = new QLabel(this);
  status_->setObjectName(QStringLiteral("rsync-output-status"));
  status_->setTextFormat(Qt::PlainText);
  status_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
  topBar->addWidget(status_);
  topBar->addStretch(1);

  // Center: the standalone search field lives in the toolbar. The docked
  // viewer hides these widgets and uses the main window's search bar.
  searchPrev_ = new QToolButton(this);
  searchPrev_->setIcon(icons::toolbarIcon(QStringLiteral("search-previous")));
  searchPrev_->setAccessibleName(QStringLiteral("Previous log search match"));
  searchPrev_->setToolTip(QStringLiteral("Previous match (Ctrl+Shift+G)"));
  searchPrev_->setIconSize(QSize(16, 16));
  searchPrev_->setFixedSize(barHeight, barHeight);
  searchPrev_->hide();
  connect(searchPrev_, &QToolButton::clicked, this,
          &RsyncOutputWindow::findPrevious);
  topBar->addWidget(searchPrev_);
  searchNext_ = new QToolButton(this);
  searchNext_->setIcon(icons::toolbarIcon(QStringLiteral("search-next")));
  searchNext_->setAccessibleName(QStringLiteral("Next log search match"));
  searchNext_->setToolTip(QStringLiteral("Next match (Ctrl+G)"));
  searchNext_->setIconSize(QSize(16, 16));
  searchNext_->setFixedSize(barHeight, barHeight);
  searchNext_->hide();
  connect(searchNext_, &QToolButton::clicked, this,
          &RsyncOutputWindow::findNext);
  topBar->addWidget(searchNext_);
  searchEdit_ = new QLineEdit(this);
  searchEdit_->setObjectName(QStringLiteral("log-search-edit"));
  searchEdit_->installEventFilter(this);
  searchEdit_->setPlaceholderText(QStringLiteral("Search the log..."));
  searchEdit_->setClearButtonEnabled(true);
  searchEdit_->setMinimumWidth(160);
  searchEdit_->setMaximumWidth(320);
  searchEdit_->setFixedHeight(barHeight);
  searchEdit_->setToolTip(
      QStringLiteral(
          "Find text in the log, as plain text or a shell pattern "
          "(* ? [ ]); with “Use regular expressions in search” on "
          "(Settings → General) it is a case-insensitive regular "
          "expression. Enter jumps to the next match, Shift+Enter to "
          "the previous one, Ctrl+G repeats it from anywhere.\n\n"
          "Shortcut: Ctrl+F"));
  topBar->addWidget(searchEdit_);
  searchStatus_ = new QLabel(this);
  searchStatus_->setObjectName(QStringLiteral("log-search-status"));
  searchStatus_->setToolTip(QStringLiteral("Search matches in the log"));
  searchStatus_->setMinimumWidth(52);
  searchStatus_->hide();
  topBar->addWidget(searchStatus_);

  // Entry navigation sits centered in the gap between the search controls
  // and Follow, away from the log path label.
  topBar->addStretch(1);
  const auto addNavButton =
      [&](QToolButton*& button, const QString& name, const QString& tip,
          QStyle::StandardPixmap icon, auto slot) {
        button = new QToolButton(this);
        button->setObjectName(name);
        button->setAccessibleName(tip);
        button->setToolTip(tip);
        button->setAutoRaise(true);
        button->setIcon(style()->standardIcon(icon));
        button->setIconSize(QSize(16, 16));
        button->setFixedSize(barHeight, barHeight);
        button->setVisible(false);
        connect(button, &QToolButton::clicked, this, slot);
        topBar->addWidget(button);
      };
  addNavButton(navStart_, QStringLiteral("log-viewer-start"),
               QStringLiteral("Jump to the beginning of the log"),
               QStyle::SP_MediaSkipBackward, [this]() { jumpToFirst(); });
  addNavButton(navPrev_, QStringLiteral("log-viewer-prev-entry"),
               QStringLiteral("Jump to the previous entry"),
               QStyle::SP_ArrowUp, [this]() { jumpEntry(-1); });
  addNavButton(navNext_, QStringLiteral("log-viewer-next-entry"),
               QStringLiteral("Jump to the next entry"),
               QStyle::SP_ArrowDown, [this]() { jumpEntry(1); });
  addNavButton(navEnd_, QStringLiteral("log-viewer-end"),
               QStringLiteral("Jump to the end of the log"),
               QStyle::SP_MediaSkipForward, [this]() { jumpToLast(); });
  topBar->addStretch(1);

  // Right: follow, reload, clear/copy/close. Follow sits before Reload.
  tailTimer_ = new QTimer(this);
  tailTimer_->setInterval(750);
  connect(tailTimer_, &QTimer::timeout, this,
          [this]() { appendNewLogData(); });
  follow_ = new QCheckBox(QStringLiteral("Follow"), this);
  follow_->setObjectName(QStringLiteral("rsync-output-follow"));
  follow_->setChecked(true);
  follow_->setMaximumHeight(barHeight);
  follow_->setToolTip(QStringLiteral(
      "Keep the newest output at the bottom. Uncheck or scroll up to read "
      "earlier output while the run continues."));
  connect(follow_, &QCheckBox::toggled, this, [this](bool on) {
    if (on) scrollToBottomIfFollowing(true);
  });
  topBar->addWidget(follow_);
  reload_ = new QPushButton(QStringLiteral("Reload"), this);
  reload_->setObjectName(QStringLiteral("log-viewer-reload"));
  reload_->setFixedHeight(barHeight);
  reload_->setToolTip(QStringLiteral(
      "Reload the log file from disk. New lines also arrive automatically "
      "while this viewer is open."));
  reload_->setVisible(false);
  connect(reload_, &QPushButton::clicked, this,
          [this]() { reloadLogFile(); });
  topBar->addWidget(reload_);
  auto* clear = new QPushButton(QStringLiteral("Clear"), this);
  clear->setObjectName(QStringLiteral("rsync-output-clear"));
  clear->setFixedHeight(barHeight);
  connect(clear, &QPushButton::clicked, this, [this]() {
    view_->clear();
    resetFormatTracker(false);
    if (!searchText_.isEmpty()) searchTimer_->start();
  });
  topBar->addWidget(clear);
  auto* copy = new QPushButton(QStringLiteral("Copy all"), this);
  copy->setObjectName(QStringLiteral("rsync-output-copy"));
  copy->setFixedHeight(barHeight);
  connect(copy, &QPushButton::clicked, this,
          [this]() { QApplication::clipboard()->setText(view_->toPlainText()); });
  topBar->addWidget(copy);
  saveButton_ = new QPushButton(QStringLiteral("Save"), this);
  saveButton_->setObjectName(QStringLiteral("rsync-output-save"));
  saveButton_->setAccessibleName(QStringLiteral("Save live rsync output"));
  saveButton_->setFixedHeight(barHeight);
  saveButton_->setToolTip(saveTooltip());
  connect(saveButton_, &QPushButton::clicked, this,
          [this]() { (void)saveLiveOutput(); });
  topBar->addWidget(saveButton_);
  auto* close = new QPushButton(QStringLiteral("Close"), this);
  close->setObjectName(QStringLiteral("rsync-output-close"));
  close->setFixedHeight(barHeight);
  connect(close, &QPushButton::clicked, this, &QDialog::close);
  topBar->addWidget(close);
  layout->addLayout(topBar);

  searchTimer_ = new QTimer(this);
  searchTimer_->setSingleShot(true);
  searchTimer_->setInterval(250);
  connect(searchTimer_, &QTimer::timeout, this, [this]() {
    refreshSearchMatches();
    if (!searchMatches_.isEmpty()) stepSearch(1, false);
  });
  connect(searchEdit_, &QLineEdit::textChanged, this,
          [this](const QString&) { searchTimer_->start(); });
  connect(searchEdit_, &QLineEdit::returnPressed, this,
          &RsyncOutputWindow::findNext);
  if (embedded_) {
    // The docked viewer shares the main window's search field and shortcuts.
    searchPrev_->hide();
    searchNext_->hide();
    searchEdit_->hide();
    searchStatus_->hide();
  } else {
    auto* focusSearch =
        new QShortcut(QKeySequence(QStringLiteral("Ctrl+F")), this);
    connect(focusSearch, &QShortcut::activated, this, [this]() {
      searchEdit_->setFocus(Qt::ShortcutFocusReason);
      searchEdit_->selectAll();
    });
    auto* nextSearch =
        new QShortcut(QKeySequence(QStringLiteral("Ctrl+G")), this);
    connect(nextSearch, &QShortcut::activated, this,
            &RsyncOutputWindow::findNext);
    auto* prevSearch =
        new QShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+G")), this);
    connect(prevSearch, &QShortcut::activated, this,
            &RsyncOutputWindow::findPrevious);
  }

  view_ = new QPlainTextEdit(this);
  view_->setObjectName(QStringLiteral("rsync-output-view"));
  view_->setReadOnly(true);
  view_->setMaximumBlockCount(kMaxDocumentBlocks);
  // No wrapping: laying out wrapped lines for a long tail is the expensive
  // part on a big sync, and a terminal-style view scrolls sideways instead.
  view_->setLineWrapMode(QPlainTextEdit::NoWrap);
  view_->setFont(QFontDatabase::systemFont(QFontDatabase::SystemFont::FixedFont));
  layout->addWidget(view_, 1);

  // One reused timer for follow-scrolls: restarting it coalesces a burst of
  // appended lines into a single scroll instead of one timer per line.
  scrollTimer_ = new QTimer(this);
  scrollTimer_->setSingleShot(true);
  connect(scrollTimer_, &QTimer::timeout, this, [this]() {
    if (!followTail()) {
      followScrollPending_ = false;
      return;
    }
    auto* bar = view_->verticalScrollBar();
    if (bar == nullptr) return;
    adjustingFollowScroll_ = true;
    bar->setValue(bar->maximum());
    adjustingFollowScroll_ = false;
    formatVisibleBlocks();
  });
  // Qt can raise the vertical range after the follow timer has run, for
  // example when the horizontal scrollbar appears and shortens the viewport.
  // Keep the newest line fully visible while a follow scroll is pending.
  auto* vertical = view_->verticalScrollBar();
  connect(vertical, &QScrollBar::rangeChanged, this,
          [this, vertical](int, int maximum) {
            if (!followTail() || !followScrollPending_) return;
            adjustingFollowScroll_ = true;
            vertical->setValue(maximum);
            adjustingFollowScroll_ = false;
          });
  connect(vertical, &QScrollBar::valueChanged, this,
          [this, vertical](int value) {
            formatVisibleBlocks();
            if (adjustingFollowScroll_ || !followScrollPending_) return;
            if (value < vertical->maximum()) followScrollPending_ = false;
          });
}

void RsyncOutputWindow::beginRun(const QString& title,
                                 const QString& commandLine) {
  discardConfirmed_ = false;
  mode_ = Mode::Tail;
  tailTimer_->stop();
  logPath_.clear();
  logOffset_ = 0;
  entryBlocks_.clear();
  entryBlocksStale_ = false;
  for (QToolButton* button : {navStart_, navPrev_, navNext_, navEnd_}) {
    button->setVisible(true);
  }
  reload_->setVisible(false);
  follow_->setVisible(true);
  saveButton_->setVisible(true);
  baseTitle_ = title;
  setWindowTitle(QStringLiteral("rsync output — %1").arg(title));
  view_->clear();
  resetFormatTracker(false);
  pathLabel_->clear();
  pathLabel_->hide();
  logDisabledLabel_->hide();
  follow_->setChecked(true);
  status_->show();
  status_->setText(QStringLiteral("Running…"));
  if (!commandLine.isEmpty()) {
    appendLine(QStringLiteral("$ ") + commandLine);
  }
  runToken_ = runMarkerToken(title.isEmpty() ? QStringLiteral("rsync") : title);
  runClock_.start();
  appendLine(QStringLiteral("[qt-rsync:%1:start] %2")
                 .arg(runToken_,
                      QDateTime::currentDateTime().toString(Qt::ISODateWithMs)));
  // Same reused-window state handling as showLogFile(): clear a stale
  // maximized/minimized flag without showing (showNormal() on a hidden
  // widget would map it at the maximized geometry), restoring the
  // captured normal size first.
  if (!isVisible() &&
      (windowState() & (Qt::WindowMaximized | Qt::WindowMinimized)) != 0) {
    const QSize normalSize = normalGeometry().size();
    setWindowState(Qt::WindowNoState);
    if (!normalSize.isEmpty()) resize(normalSize);
  }
  if (!embedded_) {
    show();
    raise();
    activateWindow();
  }
}

void RsyncOutputWindow::showLogFile(const QString& title, const QString& path,
                                    bool rsyncLoggingDisabled) {
  setRetainAllOutput(false);
  mode_ = Mode::Viewer;
  baseTitle_ = title;
  logPath_ = path;
  setWindowTitle(QStringLiteral("Log viewer — %1").arg(title));
  follow_->setVisible(true);
  follow_->setChecked(false);
  reload_->setVisible(true);
  saveButton_->setVisible(false);
  const QString nativePath = QDir::toNativeSeparators(path);
  pathLabel_->setText(
      QStringLiteral("Log: %1").arg(QFileInfo(path).fileName()));
  pathLabel_->setToolTip(nativePath);
  pathLabel_->show();
  logDisabledLabel_->setVisible(rsyncLoggingDisabled);
  status_->clear();
  status_->hide();
  for (QToolButton* button : {navStart_, navPrev_, navNext_, navEnd_}) {
    button->setVisible(true);
  }
  loadLogFile();
  tailTimer_->start();
  // No forced size: the window opens at its default size (or the size the
  // user last resized it to). Only clear a stale maximized/minimized flag
  // a hidden reused window might carry, without showing it (showNormal()
  // on a hidden widget would map it at the maximized geometry and
  // overwrite the normal geometry with it).
  if (!isVisible() &&
      (windowState() & (Qt::WindowMaximized | Qt::WindowMinimized)) != 0) {
    const QSize normalSize = normalGeometry().size();
    setWindowState(Qt::WindowNoState);
    if (!normalSize.isEmpty()) resize(normalSize);
  }
  if (!embedded_) {
    show();
    raise();
    activateWindow();
  }
}

QString RsyncOutputWindow::saveTooltip() const {
  if (saveTarget_.isEmpty()) {
    return QStringLiteral(
        "Save this live rsync output to the profile's rsync log file.");
  }
  return QStringLiteral("Save this live rsync output to the profile's rsync log:\n%1")
      .arg(QDir::toNativeSeparators(saveTarget_));
}

void RsyncOutputWindow::setSaveTarget(const QString& path) {
  saveTarget_ = path;
  if (saveButton_ != nullptr) saveButton_->setToolTip(saveTooltip());
}

bool RsyncOutputWindow::saveLiveOutput() {
  if (saveTarget_.isEmpty()) {
    QMessageBox::warning(
        this, QStringLiteral("Save rsync output"),
        QStringLiteral("This window is not attached to a profile's rsync log."));
    return false;
  }
  QString text = view_->toPlainText();
  while (text.endsWith(QLatin1Char('\n'))) text.chop(1);
  if (text.isEmpty()) return true;
  QFileInfo(saveTarget_).absoluteDir().mkpath(QStringLiteral("."));
  QByteArray prefix;
  QFile existing(saveTarget_);
  if (existing.exists() && existing.size() > 0) {
    if (existing.open(QIODevice::ReadOnly)) {
      existing.seek(qMax<qint64>(0, existing.size() - 2));
      const QByteArray tail = existing.readAll();
      existing.close();
      if (tail.endsWith("\n\n")) {
        prefix = "";
      } else if (tail.endsWith("\n")) {
        prefix = "\n";
      } else {
        prefix = "\n\n";
      }
    }
  }
  QFile file(saveTarget_);
  if (!file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
    QMessageBox::warning(
        this, QStringLiteral("Save rsync output"),
        QStringLiteral("Could not save the output to %1: %2")
            .arg(saveTarget_, file.errorString()));
    return false;
  }
  const QByteArray payload = prefix + text.toUtf8() + "\n";
  const qint64 written = file.write(payload);
  file.flush();
  file.close();
  if (written != payload.size()) {
    QMessageBox::warning(
        this, QStringLiteral("Save rsync output"),
        QStringLiteral("Could not save the output to %1: %2")
            .arg(saveTarget_, file.errorString()));
    return false;
  }
  discardConfirmed_ = true;
  status_->setText(
      QStringLiteral("Saved to %1").arg(QFileInfo(saveTarget_).fileName()));
  status_->setToolTip(saveTarget_);
  status_->show();
  return true;
}

bool RsyncOutputWindow::promptCloseOnlyCopy(QWidget* parent) {
  if (!holdsOnlyCopy()) return true;
  QMessageBox box(parent != nullptr ? parent : this);
  applyCloseOnlyHints(box);
  box.setIcon(QMessageBox::Question);
  box.setWindowTitle(QStringLiteral("Close live rsync output?"));
  box.setText(QStringLiteral(
      "This window contains the only copy of the rsync output "
      "because raw rsync logging is disabled.\n\n"
      "Save it to the profile's rsync log before closing?"));
  QPushButton* save =
      box.addButton(QStringLiteral("Save"), QMessageBox::AcceptRole);
  save->setToolTip(saveTooltip());
  QPushButton* discard =
      box.addButton(QStringLiteral("Discard"), QMessageBox::DestructiveRole);
  discard->setToolTip(QStringLiteral("Close and discard this output."));
  QPushButton* cancel =
      box.addButton(QStringLiteral("Cancel"), QMessageBox::RejectRole);
  box.setDefaultButton(cancel);
  box.setEscapeButton(cancel);
  box.exec();
  if (box.clickedButton() == save) return saveLiveOutput();
  if (box.clickedButton() == discard) {
    discardConfirmed_ = true;
    return true;
  }
  return false;
}

bool RsyncOutputWindow::holdsOnlyCopy() const {
  // Retain-all mode means this window holds the only copy of the run
  // output (raw rsync logging is disabled).
  return retainAll_ && mode_ == Mode::Tail && !discardConfirmed_ &&
         !view_->document()->isEmpty();
}

void RsyncOutputWindow::confirmDiscardClose() { discardConfirmed_ = true; }

void RsyncOutputWindow::closeEvent(QCloseEvent* event) {
  if (holdsOnlyCopy() && !promptCloseOnlyCopy(this)) {
    event->ignore();
    return;
  }
  QDialog::closeEvent(event);
  if (embedded_) emit closed();
}

void RsyncOutputWindow::keyPressEvent(QKeyEvent* event) {
  // QDialog's default Esc handling calls reject()/hide(), which closes a
  // docked viewer's widget without emitting closeEvent(). Route Esc through
  // close() so the main window can restore the comparison pane.
  // Always route Esc through close(), so both the docked pane and a modeless
  // window close consistently (and the only-copy confirmation applies).
  if (event->key() == Qt::Key_Escape) {
    event->accept();
    close();
    return;
  }
  QDialog::keyPressEvent(event);
}

void RsyncOutputWindow::loadLogFile() {
  view_->clear();
  resetFormatTracker(false);
  entryBlocks_.clear();
  logOffset_ = 0;
  QFile file(logPath_);
  if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
    status_->setText(QStringLiteral("Could not open log file"));
    status_->show();
    return;
  }
  constexpr qint64 kMaxViewerBytes = 16 * 1024 * 1024;
  bool truncated = false;
  if (file.size() > kMaxViewerBytes) {
    file.seek(file.size() - kMaxViewerBytes);
    truncated = true;
  }
  QString content = QString::fromUtf8(file.readAll());
  logOffset_ = file.pos();
  content.replace(QLatin1String("\r\n"), QStringLiteral("\n"));
  content.replace(QChar('\r'), QChar('\n'));
  QStringList lines = content.split(QLatin1Char('\n'));
  while (!lines.isEmpty() && lines.last().trimmed().isEmpty()) {
    lines.removeLast();
  }
  // Only the newest lines that fit the document cap are converted and
  // inserted; feeding a whole 16 MB tail into a 10,000-block document made
  // each insert drop a front block (quadratic) and froze the app for tens
  // of seconds on a big rsync log.
  const int firstWanted = truncated && !lines.isEmpty() ? 1 : 0;
  const int keepFrom =
      qMax(firstWanted, lines.size() - kMaxViewerLines);
  const bool lineTruncated = keepFrom > firstWanted;
  QStringList display;
  display.reserve(lines.size() - keepFrom);
  for (int i = keepFrom; i < lines.size(); ++i) {
    display.append(viewerDisplayLine(lines.at(i)));
  }
  appendLines(display);
  if (truncated || lineTruncated) {
    status_->setText(
        QStringLiteral("Showing the last %1 lines").arg(display.size()));
    status_->show();
  } else {
    status_->clear();
    status_->hide();
  }
  jumpToLast();
}

void RsyncOutputWindow::reloadLogFile() {
  if (mode_ != Mode::Viewer) return;
  const int block = followTail() ? -1 : view_->textCursor().blockNumber();
  loadLogFile();
  if (block >= 0) jumpToBlock(block);
}

void RsyncOutputWindow::appendNewLogData() {
  if (mode_ != Mode::Viewer || logPath_.isEmpty()) return;
  QFile file(logPath_);
  if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) return;
  if (file.size() < logOffset_) {
    // Cleared or rotated: start over from the current file contents.
    reloadLogFile();
    return;
  }
  if (file.size() == logOffset_) return;
  file.seek(logOffset_);
  QByteArray chunk = file.readAll();
  const int lastNewline = chunk.lastIndexOf('\n');
  if (lastNewline < 0) return;  // only a partial line so far; wait for the rest
  chunk.truncate(lastNewline + 1);
  logOffset_ += chunk.size();
  QString content = QString::fromUtf8(chunk);
  content.replace(QLatin1String("\r\n"), QStringLiteral("\n"));
  content.replace(QChar('\r'), QChar('\n'));
  const QStringList lines = content.split(QLatin1Char('\n'));
  // The chunk ends with a newline, so the final token is the empty rest;
  // internal blank lines (rsync-log block separators) are kept. Convert and
  // append as one batch (a per-line append here re-froze the GUI while a
  // compare wrote MBs of rsync output between polls), keeping only the
  // newest lines of an oversized chunk.
  QStringList display;
  const int available = lines.size() - 1;
  const int skip = qMax(0, available - kMaxPollLines);
  display.reserve(available - skip + 1);
  if (skip > 0) {
    display.append(QStringLiteral("--- skipped %1 line(s) ---").arg(skip));
  }
  for (int i = skip; i < available; ++i) {
    display.append(viewerDisplayLine(lines.at(i)));
  }
  appendLines(display);
}

bool RsyncOutputWindow::isViewerMode() const { return mode_ == Mode::Viewer; }

void RsyncOutputWindow::appendLine(const QString& line) {
  appendLines(QStringList{line});
}

void RsyncOutputWindow::resetFormatTracker(bool formatted) {
  const int count =
      view_ != nullptr ? view_->document()->blockCount() : 0;
  formattedBlocks_.resize(count);
  formattedBlocks_.fill(formatted ? 1 : 0, count);
}

void RsyncOutputWindow::formatVisibleBlocks() {
  if (formattingVisible_ || view_ == nullptr) return;
  QTextDocument* document = view_->document();
  const int count = document->blockCount();
  if (count == 0) return;
  if (formattedBlocks_.size() != size_t(count)) {
    // Only the large retained live path formats lazily; anything else is
    // already formatted when inserted.
    if (!retainAll_) return;
    formattedBlocks_.resize(count);
  }
  formattingVisible_ = true;
  QTextCursor edit(document);
  edit.beginEditBlock();
  const int lineHeight = qMax(1, view_->fontMetrics().lineSpacing());
  const int visible = qMax(
      8, view_->viewport()->height() / lineHeight + 6);
  const QTextBlock first = view_->cursorForPosition(QPoint(1, 1)).block();
  const int start = first.isValid()
                        ? qMax(0, first.blockNumber() - 2)
                        : qMax(0, count - visible);
  const int end = qMin(count, start + visible);
  for (int number = start; number < end; ++number) {
    if (formattedBlocks_.at(number)) continue;
    const QTextBlock block = document->findBlockByNumber(number);
    if (!block.isValid()) continue;
    const QString text = block.text();
    formattedBlocks_[number] = 1;
    if (text.isEmpty()) continue;
    QTextCursor cursor(block);
    cursor.movePosition(QTextCursor::EndOfBlock,
                        QTextCursor::KeepAnchor);
    cursor.setCharFormat(formatForLine(text));
  }
  edit.endEditBlock();
  formattingVisible_ = false;
}

void RsyncOutputWindow::appendLines(const QStringList& lines) {
  if (lines.isEmpty()) return;
  discardConfirmed_ = false;
  QTextDocument* document = view_->document();
  const int blocksBefore = document->blockCount();
  if (formattedBlocks_.size() != size_t(blocksBefore)) {
    if (formattedBlocks_.size() > size_t(blocksBefore)) {
      formattedBlocks_.resize(blocksBefore);
    } else {
      const int missing = blocksBefore - int(formattedBlocks_.size());
      formattedBlocks_.insert(int(formattedBlocks_.size()), missing, 1);
    }
  }
  auto* bar = view_->verticalScrollBar();
  const bool wasAtBottom =
      bar == nullptr || bar->maximum() == 0 ||
      bar->value() >= bar->maximum() - 1;

  // Large retained runs: insert plain text in bulk and colour only the
  // visible blocks. Per-line rich-text insertion for a 200k-line sync
  // stalled the GUI thread for seconds on every spool tick.
  const bool lazy = retainAll_ && mode_ == Mode::Tail &&
                    blocksBefore + int(lines.size()) > kLazyFormattingAfter;
  if (lazy) {
    bool lastWasProgress =
        !document->isEmpty() &&
        core::parseSyncProgress(document->lastBlock().text()).has_value();
    QTextCursor cursor(document);
    cursor.movePosition(QTextCursor::End);
    QStringList run;
    bool documentEmpty = document->isEmpty();
    const auto flushRun = [&]() {
      if (run.isEmpty()) return;
      const QString text = run.join(QLatin1Char('\n'));
      const int added = int(run.size());
      if (!document->isEmpty()) cursor.insertBlock();
      cursor.insertText(text);
      cursor.movePosition(QTextCursor::End);
      formattedBlocks_.insert(int(formattedBlocks_.size()), added, 0);
      run.clear();
    };
    for (const QString& line : lines) {
      if (documentEmpty && line.isEmpty()) continue;
      const bool progress = core::parseSyncProgress(line).has_value();
      if (progress && lastWasProgress) {
        flushRun();
        const QTextBlock last = document->lastBlock();
        QTextCursor replace(document);
        replace.setPosition(last.position());
        replace.setPosition(last.position() + last.text().length(),
                            QTextCursor::KeepAnchor);
        replace.insertText(line, formatForLine(line));
        cursor.movePosition(QTextCursor::End);
        if (last.blockNumber() < int(formattedBlocks_.size())) {
          formattedBlocks_[last.blockNumber()] = 1;
        }
      } else if (line.isEmpty()) {
        flushRun();
        if (document->isEmpty()) continue;
        cursor.insertBlock();
        cursor.movePosition(QTextCursor::End);
        formattedBlocks_.append(0);
      } else {
        run.append(line);
      }
      lastWasProgress = progress;
      documentEmpty = document->isEmpty();
    }
    flushRun();
    if (entryBlocksStale_) {
      rebuildEntryBlocks();
    } else {
      rebuildEntryBlocksFrom(qMax(0, blocksBefore - 1));
    }
    if (searchTimer_ != nullptr && !searchText_.isEmpty()) {
      searchTimer_->start();
    }
    if (followTail() && wasAtBottom) {
      followScrollPending_ = true;
      scrollTimer_->start();
    } else {
      followScrollPending_ = false;
      formatVisibleBlocks();
    }
    return;
  }

  // One batch insert with painting off: on a big sync the spool delivers
  // thousands of lines per tick, and per-line layouts/paints froze the GUI.
  view_->setUpdatesEnabled(false);
  bool lastWasProgress =
      !document->isEmpty() &&
      core::parseSyncProgress(document->lastBlock().text()).has_value();
  // Drop excess blocks from the front in one operation before inserting.
  // Letting QPlainTextEdit enforce maximumBlockCount per insert made a
  // long batch quadratic (each insert shifted/dropped against ~10k
  // blocks), which froze log viewing on big logs.
  {
    int newBlocks = 0;
    bool progressState = lastWasProgress;
    for (const QString& line : lines) {
      const bool progress = core::parseSyncProgress(line).has_value();
      if (!(progress && progressState)) ++newBlocks;
      progressState = progress;
    }
    const int excess = retainAll_
                           ? 0
                           : document->blockCount() + newBlocks -
                                 kMaxDocumentBlocks;
    if (excess > 0) {
      const int dropTo = qMin(excess, document->blockCount() - 1);
      if (dropTo > 0) {
        const int pos = document->findBlockByNumber(dropTo).position();
        QTextCursor drop(document);
        drop.movePosition(QTextCursor::Start);
        drop.setPosition(pos, QTextCursor::KeepAnchor);
        drop.removeSelectedText();
        entryBlocksStale_ = true;
        // The retained last block decides progress replacement below.
        lastWasProgress =
            !document->isEmpty() &&
            core::parseSyncProgress(document->lastBlock().text()).has_value();
      }
    }
  }
  QTextCursor cursor(document);
  cursor.movePosition(QTextCursor::End);
  // Insert consecutive non-progress lines that share one format as a single
  // text run: a per-line insertBlock/insertText pair for a 200k-line sync
  // flooded the live viewer faster than one spool tick and froze the UI.
  QString runText;
  QTextCharFormat runFormat;
  bool haveRun = false;
  const auto sameFormat = [](const QTextCharFormat& left,
                             const QTextCharFormat& right) {
    return left.foreground() == right.foreground() &&
           left.fontWeight() == right.fontWeight() &&
           left.fontItalic() == right.fontItalic();
  };
  const auto flushRun = [&]() {
    if (!haveRun) return;
    if (!document->isEmpty()) cursor.insertBlock();
    cursor.insertText(runText, runFormat);
    cursor.movePosition(QTextCursor::End);
    runText.clear();
    haveRun = false;
  };
  for (const QString& line : lines) {
    if (document->isEmpty() && line.isEmpty()) continue;
    const bool progress = core::parseSyncProgress(line).has_value();
    if (progress && lastWasProgress) {
      flushRun();
      const QTextBlock last = document->lastBlock();
      QTextCursor replace(document);
      replace.setPosition(last.position());
      replace.setPosition(last.position() + last.text().length(),
                          QTextCursor::KeepAnchor);
      replace.insertText(line, formatForLine(line));
      cursor.movePosition(QTextCursor::End);
    } else if (line.isEmpty()) {
      flushRun();
      if (!document->isEmpty()) cursor.insertBlock();
      cursor.insertText(line, formatForLine(line));
    } else {
      const QTextCharFormat format = formatForLine(line);
      if (haveRun && sameFormat(format, runFormat)) {
        runText += QLatin1Char('\n');
        runText += line;
      } else {
        flushRun();
        runText = line;
        runFormat = format;
        haveRun = true;
      }
    }
    lastWasProgress = progress;
  }
  flushRun();
  view_->setUpdatesEnabled(true);
  // Keep entry navigation current in both the log viewer and live tail mode.
  if (entryBlocksStale_) {
    rebuildEntryBlocks();
    resetFormatTracker(true);
  } else {
    rebuildEntryBlocksFrom(qMax(0, blocksBefore - 1));
    const int added = document->blockCount() - blocksBefore;
    if (added > 0) {
      if (formattedBlocks_.size() != size_t(blocksBefore)) {
        resetFormatTracker(true);
      } else {
        formattedBlocks_.insert(int(formattedBlocks_.size()), added, 1);
      }
    }
  }
  // Growing text can change the match set; the debounced refresh keeps up
  // without rescanning the document on every spool tick.
  if (searchTimer_ != nullptr && !searchText_.isEmpty()) {
    searchTimer_->start();
  }
  scrollToBottomIfFollowing(wasAtBottom);
}

void RsyncOutputWindow::setRetainAllOutput(bool retain) {
  retainAll_ = retain;
  if (view_ != nullptr) {
    view_->setMaximumBlockCount(retain ? 0 : kMaxDocumentBlocks);
  }
}

void RsyncOutputWindow::setActionColours(const QVector<QString>& colours) {
  actionColours_ = defaultActionColours();
  for (int i = 0; i < colours.size() && i < actionColours_.size(); ++i) {
    actionColours_[i] = colours.at(i);
  }
}

QTextCharFormat RsyncOutputWindow::formatForLine(const QString& line) const {
  return logLineFormat(line, view_->palette(), actionColours_);
}

void RsyncOutputWindow::finishRun(const QString& status) {
  status_->setText(status);
  setWindowTitle(QStringLiteral("rsync output — %1 (finished)").arg(baseTitle_));
  const QString token =
      runToken_.isEmpty() ? runMarkerToken(baseTitle_.isEmpty()
                                               ? QStringLiteral("rsync")
                                               : baseTitle_)
                          : runToken_;
  const double elapsed = runClock_.isValid()
                             ? static_cast<double>(runClock_.elapsed()) / 1000.0
                             : 0.0;
  appendLine(QStringLiteral("[qt-rsync:%1:finish] %2 [finished in %3s]")
                 .arg(token,
                      QDateTime::currentDateTime().toString(Qt::ISODateWithMs),
                      QString::number(elapsed, 'f', 2)));
  activateView();
}

void RsyncOutputWindow::activateView() {
  if (!isVisible() || view_ == nullptr) return;
  // The docked pane replaces the comparison or the viewer runs as a modeless
  // window; after a run (or a compare behind it) ends it must hold keyboard
  // focus so Esc reaches it instead of the main window or a hidden pane.
  if (window() != nullptr) window()->activateWindow();
  view_->setFocus(Qt::OtherFocusReason);
}

QString RsyncOutputWindow::text() const { return view_->toPlainText(); }

bool RsyncOutputWindow::followTail() const {
  return follow_ != nullptr && follow_->isChecked();
}

void RsyncOutputWindow::rebuildEntryBlocks() {
  entryBlocks_.clear();
  entryBlocksStale_ = false;
  const QTextDocument* document = view_->document();
  for (QTextBlock block = document->begin(); block.isValid();
       block = block.next()) {
    if (isEntryStart(block.text())) {
      entryBlocks_.append(block.blockNumber());
    }
  }
}

void RsyncOutputWindow::rebuildEntryBlocksFrom(int firstBlock) {
  // Existing entries before firstBlock are still valid (no front-drop
  // happened); drop any stale entries at/after it and rescan only the tail.
  while (!entryBlocks_.isEmpty() && entryBlocks_.last() >= firstBlock) {
    entryBlocks_.removeLast();
  }
  entryBlocksStale_ = false;
  const QTextDocument* document = view_->document();
  for (QTextBlock block = document->findBlockByNumber(firstBlock);
       block.isValid(); block = block.next()) {
    if (isEntryStart(block.text())) {
      entryBlocks_.append(block.blockNumber());
    }
  }
}

void RsyncOutputWindow::jumpToBlock(int blockNumber) {
  const QTextBlock block = view_->document()->findBlockByNumber(blockNumber);
  if (!block.isValid()) return;
  QTextCursor cursor(block);
  cursor.movePosition(QTextCursor::StartOfBlock);
  view_->setTextCursor(cursor);
  if (auto* bar = view_->verticalScrollBar(); bar != nullptr) {
    bar->setValue(block.firstLineNumber());
  }
  formatVisibleBlocks();
}

void RsyncOutputWindow::jumpToFirst() { jumpToBlock(0); }

void RsyncOutputWindow::jumpToLast() {
  QTextCursor cursor = view_->textCursor();
  cursor.movePosition(QTextCursor::End);
  view_->setTextCursor(cursor);
  if (auto* bar = view_->verticalScrollBar(); bar != nullptr) {
    bar->setValue(bar->maximum());
  }
  formatVisibleBlocks();
}

void RsyncOutputWindow::jumpEntry(int direction) {
  if (entryBlocksStale_) rebuildEntryBlocks();
  if (direction == 0 || entryBlocks_.isEmpty()) return;
  const int current = view_->textCursor().blockNumber();
  int target = -1;
  if (direction < 0) {
    for (int i = entryBlocks_.size() - 1; i >= 0; --i) {
      if (entryBlocks_.at(i) < current) {
        target = entryBlocks_.at(i);
        break;
      }
    }
  } else {
    for (int entry : entryBlocks_) {
      if (entry > current) {
        target = entry;
        break;
      }
    }
  }
  if (target >= 0) jumpToBlock(target);
}

void RsyncOutputWindow::scrollToBottomIfFollowing(bool wasAtBottom) {
  if (!followTail() || !wasAtBottom) {
    followScrollPending_ = false;
    return;
  }
  followScrollPending_ = true;
  scrollTimer_->start();  // restart coalesces bursts into one scroll
}

bool RsyncOutputWindow::eventFilter(QObject* watched, QEvent* event) {
  if (watched == searchEdit_ && event->type() == QEvent::KeyPress) {
    auto* key = static_cast<QKeyEvent*>(event);
    if (key->key() == Qt::Key_Escape) {
      searchTimer_->stop();
      searchEdit_->clear();
      searchMatches_.clear();
      searchPosition_ = -1;
      refreshSearchMatches();
      view_->setFocus();
      return true;
    }
    if (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) {
      if (key->modifiers() & Qt::ShiftModifier) {
        findPrevious();
      } else {
        findNext();
      }
      return true;
    }
  }
  return QDialog::eventFilter(watched, event);
}

void RsyncOutputWindow::refreshSearchMatches() {
  const QString text = searchEdit_->text();
  searchText_ = text.trimmed().toLower();
  searchMatches_.clear();
  searchPosition_ = -1;
  const bool hasText = !searchText_.isEmpty();
  if (!embedded_) searchStatus_->setVisible(hasText);
  if (!hasText) {
    searchStatus_->clear();
    if (!embedded_) {
      searchPrev_->hide();
      searchNext_->hide();
    }
    updateSearchHighlights();
    emit searchStateChanged();
    return;
  }
  QTextDocument* document = view_->document();
  const QString pattern = text.trimmed();
  const bool regexMode =
      core::storage::Settings().value(QStringLiteral("search/regex"), false).toBool();
  const bool glob = pattern.contains(QLatin1Char('*')) ||
                    pattern.contains(QLatin1Char('?')) ||
                    pattern.contains(QLatin1Char('['));
  if (!regexMode && !glob) {
    int position = 0;
    while (position < document->characterCount()) {
      const QTextCursor found = document->find(searchText_, position);
      if (found.isNull()) break;
      searchMatches_.append(
          {found.selectionStart(), found.selectionEnd() - found.selectionStart()});
      const int next = found.selectionEnd();
      if (next <= position) break;
      position = next;
    }
  } else {
    // Patterns match within a line, like the log lines themselves.
    const QRegularExpression regex(
        regexMode ? pattern : model::globPatternToRegexBody(pattern),
        QRegularExpression::CaseInsensitiveOption);
    if (regex.isValid()) {
      for (QTextBlock block = document->begin(); block.isValid();
           block = block.next()) {
        auto it = regex.globalMatch(block.text());
        while (it.hasNext()) {
          const auto match = it.next();
          if (match.capturedLength() <= 0) continue;
          searchMatches_.append(
              {static_cast<int>(block.position() + match.capturedStart()),
               static_cast<int>(match.capturedLength())});
        }
      }
    }
  }
  if (!embedded_) {
    searchPrev_->setVisible(!searchMatches_.isEmpty());
    searchNext_->setVisible(!searchMatches_.isEmpty());
  }
  searchStatus_->setText(
      searchMatches_.isEmpty()
          ? QStringLiteral("no match")
          : QStringLiteral("0/%1").arg(searchMatches_.size()));
  updateSearchHighlights();
  emit searchStateChanged();
}

void RsyncOutputWindow::stepSearch(int direction, bool focusResult) {
  if (searchMatches_.isEmpty()) {
    refreshSearchMatches();
    if (searchMatches_.isEmpty()) return;
  }
  const int count = searchMatches_.size();
  searchPosition_ = (searchPosition_ + direction + count) % count;
  const SearchMatch match = searchMatches_.at(searchPosition_);
  QTextCursor cursor(view_->document());
  // Anchor at the end, caret at the start: the match stays selected, but
  // scrolling centers on where the match begins, not its end.
  cursor.setPosition(match.position + match.length);
  cursor.setPosition(match.position, QTextCursor::KeepAnchor);
  view_->setTextCursor(cursor);
  view_->ensureCursorVisible();
  updateSearchHighlights();
  if (focusResult) view_->setFocus();
  searchStatus_->setText(
      QStringLiteral("%1/%2").arg(searchPosition_ + 1).arg(count));
  emit searchStateChanged();
}

QString RsyncOutputWindow::dockedSearchStatus() const {
  return searchStatus_->text();
}

void RsyncOutputWindow::setDockedSearchQuery(const QString& text) {
  searchTimer_->stop();
  const bool blocked = searchEdit_->blockSignals(true);
  if (searchEdit_->text() != text) searchEdit_->setText(text);
  searchEdit_->blockSignals(blocked);
  refreshSearchMatches();
}

void RsyncOutputWindow::stepDockedSearch(int direction, bool focusResult) {
  stepSearch(direction, focusResult);
}

void RsyncOutputWindow::findNext() {
  if (searchEdit_->text().trimmed().isEmpty()) {
    searchEdit_->setFocus(Qt::ShortcutFocusReason);
    searchEdit_->selectAll();
    return;
  }
  searchTimer_->stop();
  if (searchEdit_->text().trimmed().toLower() != searchText_ ||
      searchMatches_.isEmpty()) {
    refreshSearchMatches();
  }
  stepSearch(1, true);
}

void RsyncOutputWindow::findPrevious() {
  if (searchEdit_->text().trimmed().isEmpty()) {
    searchEdit_->setFocus(Qt::ShortcutFocusReason);
    searchEdit_->selectAll();
    return;
  }
  searchTimer_->stop();
  if (searchEdit_->text().trimmed().toLower() != searchText_ ||
      searchMatches_.isEmpty()) {
    refreshSearchMatches();
  }
  stepSearch(-1, true);
}

void RsyncOutputWindow::updateSearchHighlights() {
  QList<QTextEdit::ExtraSelection> selections;
  if (!searchText_.isEmpty()) {
    QTextCharFormat format;
    format.setBackground(QColor(255, 213, 79, 140));
    format.setForeground(QColor(0x1a1a1a));
    for (int i = 0; i < searchMatches_.size(); ++i) {
      const SearchMatch match = searchMatches_.at(i);
      QTextCursor cursor(view_->document());
      cursor.setPosition(match.position);
      cursor.setPosition(match.position + match.length,
                         QTextCursor::KeepAnchor);
      QTextEdit::ExtraSelection selection;
      selection.cursor = cursor;
      selection.format = format;
      if (i == searchPosition_) {
        selection.format.setBackground(QColor(255, 138, 101, 210));
      }
      selections.append(selection);
    }
  }
  view_->setExtraSelections(selections);
}

}  // namespace qt_rsync::ui
