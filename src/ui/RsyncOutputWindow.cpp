#include "ui/RsyncOutputWindow.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QFile>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QShortcut>
#include <QPushButton>
#include <QScrollBar>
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
constexpr int kCreate = 0;
constexpr int kUpdateContent = 1;
constexpr int kUpdateMetadata = 2;
constexpr int kDelete = 3;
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
         line.startsWith(QLatin1String("[qt-rsync:")) ||
         line.startsWith(QLatin1String("====="));
}
}  // namespace

RsyncOutputWindow::RsyncOutputWindow(QWidget* parent) : QDialog(parent) {
  actionColours_ = defaultActionColours();
  setWindowTitle(QStringLiteral("rsync output"));
  setModal(false);
  applyCloseOnlyHints(*this);
  applySavedDialogSize(*this, QStringLiteral("log-viewer"), {900, 540});
  if (parent != nullptr) {
    const QRect frame = parent->window()->frameGeometry();
    move(frame.center().x() - width() / 2, frame.center().y() - height() / 2);
  }

  auto* layout = new QVBoxLayout(this);

  // Search field, mirroring the main window's: prev/next buttons and a
  // match-count status appear while searching, typing is debounced, and
  // Enter jumps to the next match (Shift+Enter to the previous one).
  auto* searchRow = new QHBoxLayout();
  searchPrev_ = new QToolButton(this);
  searchPrev_->setIcon(icons::toolbarIcon(QStringLiteral("search-previous")));
  searchPrev_->setAccessibleName(QStringLiteral("Previous log search match"));
  searchPrev_->setToolTip(QStringLiteral("Previous match (Ctrl+Shift+G)"));
  searchPrev_->hide();
  connect(searchPrev_, &QToolButton::clicked, this,
          &RsyncOutputWindow::findPrevious);
  searchRow->addWidget(searchPrev_);
  searchNext_ = new QToolButton(this);
  searchNext_->setIcon(icons::toolbarIcon(QStringLiteral("search-next")));
  searchNext_->setAccessibleName(QStringLiteral("Next log search match"));
  searchNext_->setToolTip(QStringLiteral("Next match (Ctrl+G)"));
  searchNext_->hide();
  connect(searchNext_, &QToolButton::clicked, this,
          &RsyncOutputWindow::findNext);
  searchRow->addWidget(searchNext_);
  searchEdit_ = new QLineEdit(this);
  searchEdit_->setObjectName(QStringLiteral("log-search-edit"));
  searchEdit_->installEventFilter(this);
  searchEdit_->setPlaceholderText(QStringLiteral("Search the log..."));
  searchEdit_->setClearButtonEnabled(true);
  searchEdit_->setMinimumWidth(120);
  searchEdit_->setToolTip(
      QStringLiteral(
          "Find text in the log, as plain text or a shell pattern "
          "(* ? [ ]); with “Use regular expressions in search” on "
          "(Settings → General) it is a case-insensitive regular "
          "expression. Enter jumps to the next match, Shift+Enter to "
          "the previous one, Ctrl+G repeats it from anywhere.\n\n"
          "Shortcut: Ctrl+F"));
  searchRow->addWidget(searchEdit_, 1);
  searchStatus_ = new QLabel(this);
  searchStatus_->setObjectName(QStringLiteral("log-search-status"));
  searchStatus_->setToolTip(QStringLiteral("Search matches in the log"));
  searchStatus_->setMinimumWidth(52);
  searchStatus_->hide();
  searchRow->addWidget(searchStatus_);
  layout->addLayout(searchRow);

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
  auto* focusSearch = new QShortcut(QKeySequence(QStringLiteral("Ctrl+F")), this);
  connect(focusSearch, &QShortcut::activated, this, [this]() {
    searchEdit_->setFocus(Qt::ShortcutFocusReason);
    searchEdit_->selectAll();
  });
  auto* nextSearch = new QShortcut(QKeySequence(QStringLiteral("Ctrl+G")), this);
  connect(nextSearch, &QShortcut::activated, this,
          &RsyncOutputWindow::findNext);
  auto* prevSearch =
      new QShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+G")), this);
  connect(prevSearch, &QShortcut::activated, this,
          &RsyncOutputWindow::findPrevious);

  view_ = new QPlainTextEdit(this);
  view_->setObjectName(QStringLiteral("rsync-output-view"));
  view_->setReadOnly(true);
  view_->setMaximumBlockCount(kMaxDocumentBlocks);
  // No wrapping: laying out wrapped lines for a long tail is the expensive
  // part on a big sync, and a terminal-style view scrolls sideways instead.
  view_->setLineWrapMode(QPlainTextEdit::NoWrap);
  view_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
  layout->addWidget(view_, 1);

  // One reused timer for follow-scrolls: restarting it coalesces a burst of
  // appended lines into a single scroll instead of one timer per line.
  scrollTimer_ = new QTimer(this);
  scrollTimer_->setSingleShot(true);
  connect(scrollTimer_, &QTimer::timeout, this, [this]() {
    if (!followTail()) return;
    auto* bar = view_->verticalScrollBar();
    if (bar != nullptr) bar->setValue(bar->maximum());
  });

  auto* bottom = new QHBoxLayout();
  status_ = new QLabel(this);
  status_->setObjectName(QStringLiteral("rsync-output-status"));
  bottom->addWidget(status_, 1);
  const auto addNavButton =
      [&](QToolButton*& button, const QString& name, const QString& tip,
          QStyle::StandardPixmap icon, auto slot) {
        button = new QToolButton(this);
        button->setObjectName(name);
        button->setAccessibleName(tip);
        button->setToolTip(tip);
        button->setAutoRaise(true);
        button->setIcon(style()->standardIcon(icon));
        button->setVisible(false);
        connect(button, &QToolButton::clicked, this, slot);
        bottom->addWidget(button);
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
  reload_ = new QPushButton(QStringLiteral("Reload"), this);
  reload_->setObjectName(QStringLiteral("log-viewer-reload"));
  reload_->setToolTip(QStringLiteral(
      "Reload the log file from disk. New lines also arrive automatically "
      "while this viewer is open."));
  reload_->setVisible(false);
  connect(reload_, &QPushButton::clicked, this,
          [this]() { reloadLogFile(); });
  bottom->addWidget(reload_);
  tailTimer_ = new QTimer(this);
  tailTimer_->setInterval(750);
  connect(tailTimer_, &QTimer::timeout, this,
          [this]() { appendNewLogData(); });
  follow_ = new QCheckBox(QStringLiteral("Follow tail"), this);
  follow_->setObjectName(QStringLiteral("rsync-output-follow"));
  follow_->setChecked(true);
  follow_->setToolTip(QStringLiteral(
      "Keep the newest output at the bottom. Uncheck or scroll up to read "
      "earlier output while the run continues."));
  connect(follow_, &QCheckBox::toggled, this, [this](bool on) {
    if (on) scrollToBottomIfFollowing(true);
  });
  bottom->addWidget(follow_);
  auto* clear = new QPushButton(QStringLiteral("Clear"), this);
  clear->setObjectName(QStringLiteral("rsync-output-clear"));
  connect(clear, &QPushButton::clicked, this, [this]() {
    view_->clear();
    if (!searchText_.isEmpty()) searchTimer_->start();
  });
  bottom->addWidget(clear);
  auto* copy = new QPushButton(QStringLiteral("Copy all"), this);
  copy->setObjectName(QStringLiteral("rsync-output-copy"));
  connect(copy, &QPushButton::clicked, this,
          [this]() { QApplication::clipboard()->setText(view_->toPlainText()); });
  bottom->addWidget(copy);
  auto* close = new QPushButton(QStringLiteral("Close"), this);
  close->setObjectName(QStringLiteral("rsync-output-close"));
  connect(close, &QPushButton::clicked, this, &QDialog::close);
  bottom->addWidget(close);
  layout->addLayout(bottom);
}

void RsyncOutputWindow::beginRun(const QString& title,
                                 const QString& commandLine) {
  mode_ = Mode::Tail;
  tailTimer_->stop();
  logPath_.clear();
  logOffset_ = 0;
  entryBlocks_.clear();
  entryBlocksStale_ = false;
  for (QToolButton* button : {navStart_, navPrev_, navNext_, navEnd_}) {
    button->setVisible(false);
  }
  reload_->setVisible(false);
  follow_->setVisible(true);
  baseTitle_ = title;
  setWindowTitle(QStringLiteral("rsync output — %1").arg(title));
  view_->clear();
  follow_->setChecked(true);
  status_->setText(QStringLiteral("Running…"));
  if (!commandLine.isEmpty()) {
    appendLine(QStringLiteral("$ ") + commandLine);
  }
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
  show();
  raise();
  activateWindow();
}

void RsyncOutputWindow::showLogFile(const QString& title, const QString& path) {
  mode_ = Mode::Viewer;
  baseTitle_ = title;
  logPath_ = path;
  setWindowTitle(QStringLiteral("Log viewer — %1").arg(title));
  follow_->setVisible(true);
  follow_->setChecked(false);
  reload_->setVisible(true);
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
  show();
  raise();
  activateWindow();
}

void RsyncOutputWindow::loadLogFile() {
  view_->clear();
  entryBlocks_.clear();
  logOffset_ = 0;
  QFile file(logPath_);
  if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
    status_->setText(QStringLiteral("Could not open %1").arg(logPath_));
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
  rebuildEntryBlocks();
  status_->setText(truncated || lineTruncated
                       ? QStringLiteral("%1 (showing the last %2 lines)")
                             .arg(logPath_)
                             .arg(display.size())
                       : logPath_);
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
  const int blocksBefore = view_->document()->blockCount();
  appendLines(display);
  if (entryBlocksStale_) {
    rebuildEntryBlocks();
  } else {
    rebuildEntryBlocksFrom(qMax(0, blocksBefore - 1));
  }
}

bool RsyncOutputWindow::isViewerMode() const { return mode_ == Mode::Viewer; }

void RsyncOutputWindow::appendLine(const QString& line) {
  appendLines(QStringList{line});
}

void RsyncOutputWindow::appendLines(const QStringList& lines) {
  if (lines.isEmpty()) return;
  QTextDocument* document = view_->document();
  auto* bar = view_->verticalScrollBar();
  const bool wasAtBottom =
      bar == nullptr || bar->maximum() == 0 ||
      bar->value() >= bar->maximum() - 1;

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
    const int excess = document->blockCount() + newBlocks -
                       kMaxDocumentBlocks;
    if (excess > 0) {
      const int dropTo = qMin(excess, document->blockCount() - 1);
      if (dropTo > 0) {
        const int pos = document->findBlockByNumber(dropTo).position();
        QTextCursor drop(document);
        drop.movePosition(QTextCursor::Start);
        drop.setPosition(pos, QTextCursor::KeepAnchor);
        drop.removeSelectedText();
        if (mode_ == Mode::Viewer) entryBlocksStale_ = true;
        // The retained last block decides progress replacement below.
        lastWasProgress =
            !document->isEmpty() &&
            core::parseSyncProgress(document->lastBlock().text()).has_value();
      }
    }
  }
  QTextCursor cursor(document);
  cursor.movePosition(QTextCursor::End);
  for (const QString& line : lines) {
    if (document->isEmpty() && line.isEmpty()) continue;
    const bool progress = core::parseSyncProgress(line).has_value();
    if (progress && lastWasProgress) {
      const QTextBlock last = document->lastBlock();
      QTextCursor replace(document);
      replace.setPosition(last.position());
      replace.setPosition(last.position() + last.text().length(),
                          QTextCursor::KeepAnchor);
      replace.insertText(line, formatForLine(line));
      cursor.movePosition(QTextCursor::End);
    } else {
      if (!document->isEmpty()) cursor.insertBlock();
      cursor.insertText(line, formatForLine(line));
    }
    lastWasProgress = progress;
  }
  view_->setUpdatesEnabled(true);
  // Growing text can change the match set; the debounced refresh keeps up
  // without rescanning the document on every spool tick.
  if (searchTimer_ != nullptr && !searchText_.isEmpty()) {
    searchTimer_->start();
  }
  scrollToBottomIfFollowing(wasAtBottom);
}

void RsyncOutputWindow::setActionColours(const QVector<QString>& colours) {
  actionColours_ = defaultActionColours();
  for (int i = 0; i < colours.size() && i < actionColours_.size(); ++i) {
    actionColours_[i] = colours.at(i);
  }
}

QTextCharFormat RsyncOutputWindow::formatForLine(const QString& line) const {
  QTextCharFormat format;
  format.setForeground(view_->palette().color(QPalette::Text));
  const auto setColour = [&format](const QColor& colour) {
    if (colour.isValid()) format.setForeground(colour);
  };
  const auto actionColour = [this](int index) {
    if (index < 0 || index >= actionColours_.size()) return QColor();
    const QString& hex = actionColours_.at(index);
    return hex.isEmpty() ? QColor() : QColor(hex);
  };

  if (line.startsWith(QLatin1String("$ ")) ||
      line.startsWith(QLatin1String("[qt-rsync:")) ||
      line.startsWith(QLatin1String("====="))) {
    setColour(QColor(QStringLiteral("#D97706")));
    format.setFontWeight(QFont::Bold);
    return format;
  }
  // Brighten the fixed colours on a dark palette so they stay readable
  // under Breeze Dark as well as on the light theme.
  const QColor base = view_->palette().color(QPalette::Base);
  const bool darkBackground =
      (base.red() * 299 + base.green() * 587 + base.blue() * 114) / 255 < 128;
  if (line.startsWith(QLatin1String("backed up ")) ||
      line.contains(QLatin1String("backup_dir is"))) {
    const char* hex = darkBackground ? "#F472B6" : "#DB2777";
    setColour(QColor(QLatin1String(hex)));
    return format;
  }
  if ((line.startsWith(QLatin1String("found tree basis:")) ||
       line.startsWith(QLatin1String("verified tree basis:"))) &&
      core::parseTreeBasisLine(line).has_value()) {
    const char* hex = darkBackground ? "#60A5FA" : "#2563EB";
    setColour(QColor(QLatin1String(hex)));
    return format;
  }
  if ((line.contains(QLatin1String("to-chk=")) ||
       line.contains(QLatin1String("ir-chk="))) &&
      core::parseSyncProgress(line).has_value()) {
    const char* hex = darkBackground ? "#9CA3AF" : "#6B7280";
    setColour(QColor(QLatin1String(hex)));
    format.setFontItalic(true);
    return format;
  }

  // Itemized lines reach this window as "<code> <path>".
  const int split = line.indexOf(QLatin1Char(' '));
  if (split > 0) {
    const QString code = line.left(split);
    if (code == QLatin1String("*deleting")) {
      setColour(actionColour(kDelete));
      return format;
    }
    if (code.size() >= 11) {
      const QString attributes = code.mid(2, 9);
      if (attributes.contains(QLatin1Char('+'))) {
        setColour(actionColour(kCreate));
        return format;
      }
      const QChar marker = code.at(0);
      if (marker == QLatin1Char('>') || marker == QLatin1Char('<') ||
          marker == QLatin1Char('c') || marker == QLatin1Char('h')) {
        setColour(actionColour(kUpdateContent));
        return format;
      }
      setColour(actionColour(kUpdateMetadata));
      return format;
    }
  }

  // Everything else follows the journal severity colours.
  if (line.contains(QStringLiteral("fail"), Qt::CaseInsensitive) ||
      line.contains(QStringLiteral("error"), Qt::CaseInsensitive) ||
      line.contains(QStringLiteral("cancel"), Qt::CaseInsensitive) ||
      line.contains(QStringLiteral("mismatch"), Qt::CaseInsensitive)) {
    setColour(QColor(QStringLiteral("#DC2626")));
  } else if (line.contains(QStringLiteral("complete"), Qt::CaseInsensitive) ||
             line.contains(QStringLiteral("matched"), Qt::CaseInsensitive)) {
    setColour(QColor(QStringLiteral("#15803D")));
  } else if (line.contains(QStringLiteral("warning"), Qt::CaseInsensitive)) {
    setColour(QColor(QStringLiteral("#B45309")));
  }
  return format;
}

void RsyncOutputWindow::finishRun(const QString& status) {
  status_->setText(status);
  setWindowTitle(QStringLiteral("rsync output — %1 (finished)").arg(baseTitle_));
  if (!view_->document()->isEmpty()) {
    appendLine(QStringLiteral("--- %1 ---").arg(status));
  }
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
}

void RsyncOutputWindow::jumpToFirst() { jumpToBlock(0); }

void RsyncOutputWindow::jumpToLast() {
  QTextCursor cursor = view_->textCursor();
  cursor.movePosition(QTextCursor::End);
  view_->setTextCursor(cursor);
  if (auto* bar = view_->verticalScrollBar(); bar != nullptr) {
    bar->setValue(bar->maximum());
  }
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
  if (!followTail() || !wasAtBottom) return;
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
  searchStatus_->setVisible(hasText);
  if (!hasText) {
    searchStatus_->clear();
    searchPrev_->hide();
    searchNext_->hide();
    updateSearchHighlights();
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
  searchPrev_->setVisible(!searchMatches_.isEmpty());
  searchNext_->setVisible(!searchMatches_.isEmpty());
  searchStatus_->setText(
      searchMatches_.isEmpty()
          ? QStringLiteral("no match")
          : QStringLiteral("0/%1").arg(searchMatches_.size()));
  updateSearchHighlights();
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
