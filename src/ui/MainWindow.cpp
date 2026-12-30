#include "ui/MainWindow.h"

#include "core/RsyncCapabilities.h"

#include <QApplication>
#include <QCheckBox>
#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusMessage>
#include <QCloseEvent>
#include <QStandardPaths>
#include <QDialogButtonBox>
#include <QDebug>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QDesktopServices>
#include <QFileDialog>
#include <QUrl>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QActionGroup>
#include <QHash>
#include <QMenu>
#include <QPainter>
#include <QStyleOptionToolButton>
#include <QStylePainter>
#include <QPolygon>
#include <QMenuBar>
#include <QMessageBox>

#include <csignal>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QProcessEnvironment>
#include <QPointer>
#include <QProcess>
#include <QTime>
#include <QPlainTextEdit>
#include <QTextCharFormat>
#include <QTextBlock>
#include <QTextBlockUserData>
#include <QTextCursor>
#include <QProgressBar>
#include <QPushButton>
#include <QShortcut>
#include <QRegularExpression>
#include <QScrollBar>
#include <QSet>
#include <QSizePolicy>
#include <QSplitter>
#include <QStackedWidget>
#include <QStatusBar>

#include <functional>
#include <map>
#include <memory>
#include <utility>
#include <QDateTime>
#include <QTimer>
#include <QTimeZone>
#include <QComboBox>
#include <QToolButton>
#include <QTreeView>
#include <QVBoxLayout>

#include "core/Command.h"
#include "core/Filter.h"
#include "core/Parser.h"
#include "core/Perf.h"
#include "core/ExternalTools.h"
#include "core/Paths.h"
#include "core/Storage.h"
#include "ui/ComparisonView.h"
#include "ui/FilterEditorWidget.h"
#include "ui/LineFormat.h"
#include "ui/OverviewPane.h"
#include "ui/ProfileEditorDialog.h"
#include "ui/SettingsDialog.h"
#include "ui/RsyncOutputWindow.h"
#include "ui/SyncDialog.h"
#include "ui/DialogGeometry.h"
#include "ui/WindowHints.h"
#include "ui/UseAsLocationDialog.h"
#include "ui/LockedProfileDialog.h"
#include "ui/Icons.h"

namespace qt_rsync::ui {
namespace {

class PreviewBlockData : public QTextBlockUserData {};

// The context menu sees one ordered list: the fixed diff tool first, then
// the user's external tools.
QVector<core::ExternalTool> loadMenuTools() {
  QVector<core::ExternalTool> tools;
  tools.append(core::loadDiffTool());
  tools.append(core::loadExternalTools());
  return tools;
}

// The live-output window shows rsync's own lines in readable form: an
// itemized record in the internal out-format becomes "<code> <path>".
// Progress, summary, tree-basis and stderr lines pass through unchanged.
// This runs per line on a big sync, so it is a plain field split, not a full
// record parse.
QString liveOutputDisplayLine(const QString& clean) {
  if (!core::looksLikeItemizedRecord(clean)) return clean;
  const QStringList fields = clean.split(QStringLiteral("|qt-rsync|"));
  if (fields.size() != 4) return clean;
  QString code = fields.at(0).trimmed();
  // A record glued onto a progress update keeps only its last 11 chars.
  if (code.size() > 11 && code.at(code.size() - 12) == QLatin1Char(')')) {
    code = code.right(11);
  }
  return code + QLatin1Char(' ') + fields.at(3);
}

struct TerminalInvocation {
  QString program;
  QStringList arguments;
};

bool buildTerminalInvocation(const QStringList& command,
                             TerminalInvocation* invocation, QString* error) {
  struct Candidate {
    const char* name;
    const char* option;
  };
  // Debian's alternatives wrapper first; the rest are common fallbacks.
  // Each accepts the command as separate argv items after its option.
  static const Candidate candidates[] = {
      {"x-terminal-emulator", "-e"}, {"konsole", "-e"},
      {"xfce4-terminal", "-x"},     {"gnome-terminal", "--"},
      {"xterm", "-e"},              {"kitty", "--"},
      {"alacritty", "-e"},
  };
  for (const Candidate& candidate : candidates) {
    const QString program =
        QStandardPaths::findExecutable(QString::fromLatin1(candidate.name));
    if (program.isEmpty()) continue;
    invocation->program = program;
    invocation->arguments = {QString::fromLatin1(candidate.option)};
    invocation->arguments += command;
    return true;
  }
  if (error != nullptr) {
    *error = QStringLiteral(
        "No terminal emulator found. Install x-terminal-emulator, konsole, "
        "xfce4-terminal, gnome-terminal or xterm.");
  }
  return false;
}

// Small chevron marks buttons that also carry a right-click menu.
// A checkable toolbar toggle drawn like a plain button: the badge on its icon
// (see updateStateIcons()) carries the state instead of a pressed-in look.
class IndicatorToolButton : public QToolButton {
 public:
  using QToolButton::QToolButton;

 protected:
  void paintEvent(QPaintEvent*) override {
    QStylePainter painter(this);
    QStyleOptionToolButton option;
    initStyleOption(&option);
    // QToolButton marks a checked button On and not Raised; draw it as an
    // unchecked one. A pressed button still looks pressed.
    option.state &= ~QStyle::State_On;
    if (!isDown()) option.state |= QStyle::State_Raised;
    painter.drawComplexControl(QStyle::CC_ToolButton, option);
  }
};

class MenuToolButton : public QToolButton {
 public:
  using QToolButton::QToolButton;

 protected:
  void paintEvent(QPaintEvent* event) override {
    QToolButton::paintEvent(event);
    QPainter painter(this);
    const int x = 2;
    const int y = height() - 9;
    painter.setPen(palette().color(QPalette::Text));
    painter.setBrush(palette().color(QPalette::Text));
    QPolygon triangle;
    triangle << QPoint(x, y) << QPoint(x + 5, y) << QPoint(x + 2, y + 5);
    painter.drawPolygon(triangle);
  }
};

class KeyedMenu : public QMenu {
 public:
  using QMenu::QMenu;

  QAction* addKeyedAction(const QString& text, Qt::Key key) {
    QAction* action = addAction(
        text + QLatin1Char('\t') + QKeySequence(key).toString());
    bindKey(key, action);
    return action;
  }
  void bindKey(Qt::Key key, QAction* action) { actions_.insert(key, action); }
  void clearKeys() { actions_.clear(); }

 protected:
  void keyPressEvent(QKeyEvent* event) override {
    if (event->key() == Qt::Key_Escape) {
      close();
      event->accept();
      return;
    }
    const auto found = actions_.constFind(
        static_cast<Qt::Key>(event->key()));
    if (found != actions_.cend() && found.value() != nullptr &&
        found.value()->isEnabled()) {
      QAction* action = found.value();
      action->trigger();
      close();
      event->accept();
      return;
    }
    QMenu::keyPressEvent(event);
  }

 private:
  QHash<Qt::Key, QAction*> actions_;
};


// qpy updates the item label every thousand parsed records; doing it for
// every rsync line is visible work in the GUI on a large comparison.
constexpr int kCompareProgressBatch = 1000;

QString withTrailingSlash(QString path) {
  if (!path.trimmed().isEmpty() && !path.endsWith('/')) path += '/';
  return path;
}

QFrame* verticalSeparator(QWidget* parent) {
  auto* line = new QFrame(parent);
  line->setFrameShape(QFrame::VLine);
  line->setFrameShadow(QFrame::Plain);
  line->setFixedWidth(1);
  line->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
  return line;
}

void playCompletionSoundNow(const QString& kind) {
  // Prefer the desktop's freedesktop sound. canberra needs the sound theme;
  // when it is absent, play the same files through a lightweight backend.
  QStringList names;
  if (kind == QLatin1String("error")) {
    names = {QStringLiteral("dialog-error"), QStringLiteral("bell")};
  } else if (kind == QLatin1String("warning")) {
    names = {QStringLiteral("dialog-warning"), QStringLiteral("bell")};
  } else {
    names = {QStringLiteral("complete"), QStringLiteral("ok"),
             QStringLiteral("bell")};
  }
  const QString canberra =
      QStandardPaths::findExecutable(QStringLiteral("canberra-gtk-play"));
  if (!canberra.isEmpty()) {
    for (const QString& name : names) {
      if (QProcess::startDetached(canberra, {QStringLiteral("-i"), name})) {
        return;
      }
    }
  }

  const QString player = [] {
    for (const char* name : {"pw-play", "paplay"}) {
      const QString path = QStandardPaths::findExecutable(
          QString::fromLatin1(name));
      if (!path.isEmpty()) return path;
    }
    return QString();
  }();
  if (!player.isEmpty()) {
    const QStringList directories = {
        QStringLiteral("/usr/share/sounds/freedesktop/stereo"),
        QStringLiteral("/usr/share/sounds/ocean/stereo"),
        QStringLiteral("/usr/share/sounds/oxygen/stereo")};
    QStringList files;
    if (kind == QLatin1String("error")) {
      files = {QStringLiteral("dialog-error.oga"),
               QStringLiteral("dialog-error.ogg"),
               QStringLiteral("bell.oga"), QStringLiteral("bell.ogg")};
    } else {
      files = {QStringLiteral("complete.oga"), QStringLiteral("complete.ogg"),
               QStringLiteral("complete-media-burn.ogg"),
               QStringLiteral("bell.oga"), QStringLiteral("bell.ogg")};
    }
    for (const QString& directory : directories) {
      for (const QString& file : files) {
        const QString path = directory + QLatin1Char('/') + file;
        if (QFileInfo::exists(path) &&
            QProcess::startDetached(player, {path})) {
          return;
        }
      }
    }
  }
  QApplication::beep();
}

QHash<QString, QPair<qlonglong, QString>> parseListingMetadata(
    const QString& text) {
  QHash<QString, QPair<qlonglong, QString>> metadata;
  const QStringView all(text);
  qsizetype start = 0;
  while (start <= all.size()) {
    qsizetype end = all.indexOf(u'\n', start);
    if (end < 0) end = all.size();
    const auto entry = core::parseListingLine(all.mid(start, end - start));
    start = end + 1;
    if (!entry.has_value()) continue;
    QStringView path = entry->name.trimmed();
    while (path.endsWith(u'/') && path.size() > 1) path.chop(1);
    // Keep destination cache keys identical to inventory keys: rsync prints
    // symlinks as "link -> target" and qpy strips the target before matching.
    const qsizetype arrow = path.indexOf(QLatin1String(" -> "));
    if (arrow >= 0) path = path.left(arrow);
    bool ok = false;
    const qlonglong size = entry->size.toString().remove(',').toLongLong(&ok);
    QString when;
    when.reserve(entry->date.size() + 1 + entry->time.size());
    when.append(entry->date).append(QLatin1Char('-')).append(entry->time);
    metadata.insert(path.toString(), {ok ? size : 0, when});
  }
  return metadata;
}

void setProcessEnvironment(const core::ProcessSpec& spec, QProcess* process) {
  QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
  for (auto it = spec.environment.cbegin(); it != spec.environment.cend(); ++it) {
    environment.insert(it.key(), it.value());
  }
  process->setProcessEnvironment(environment);
}

// Ask the desktop file manager to reveal a file through the freedesktop
// FileManager1 interface. If the service is unavailable or the call fails,
// open the parent directory instead.
void revealFileInFileManager(const QString& filePath) {
  const QFileInfo info(filePath);
  const QString uri = QUrl::fromLocalFile(info.absoluteFilePath()).toString();
  QDBusInterface iface(QStringLiteral("org.freedesktop.FileManager1"),
                       QStringLiteral("/org/freedesktop/FileManager1"),
                       QStringLiteral("org.freedesktop.FileManager1"),
                       QDBusConnection::sessionBus());
  if (iface.isValid()) {
    const QDBusMessage reply =
        iface.call(QStringLiteral("ShowItems"), QStringList{uri}, QString());
    if (reply.type() != QDBusMessage::ErrorMessage) return;
  }
  QDesktopServices::openUrl(QUrl::fromLocalFile(info.absolutePath()));
}

}  // namespace

// rsync writes its stdout to a temporary file instead of a pipe. A pipe
// holds about 64 KB and QProcess drains it only from the GUI thread's event
// loop, so whenever the GUI thread was busy (painting, model work, a slow
// machine) rsync blocked on its next write: with the GUI busy half of the
// time a 40 MB dry run took 29 s instead of 0.6 s to drain. A file never
// blocks; the GUI reads what rsync wrote so far on a short timer.
class OutputSpool {
 public:
  // Before QProcess::start(): redirect stdout to a fresh spool file inside the
  // process-wide temp root. Each rsync run gets its own numbered path.
  bool attach(QProcess* process, const QString& path) {
    detach();
    file_ = std::make_unique<QFile>(path);
    if (!file_->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
      file_.reset();
      process->setStandardOutputFile(QString());
      return false;
    }
    file_->close();  // keep the name; rsync and the reader open it themselves
    process->setStandardOutputFile(path, QIODevice::Truncate);
    reader_.setFileName(path);
    return true;
  }
  bool active() const { return file_ != nullptr; }
  // What rsync wrote since the previous call.
  QByteArray takeNew() {
    if (!file_) return {};
    if (!reader_.isOpen() && !reader_.open(QIODevice::ReadOnly | QIODevice::Unbuffered)) {
      return {};
    }
    QByteArray bytes;
    char buffer[1 << 16];
    for (;;) {
      const qint64 count = reader_.read(buffer, sizeof buffer);
      if (count <= 0) break;
      bytes.append(buffer, count);
    }
    return bytes;
  }
  void detach() {
    reader_.close();
    if (file_ != nullptr) {
      QFile::remove(file_->fileName());
      file_.reset();  // removes the spool file
    }
  }

 private:
  std::unique_ptr<QFile> file_;
  QFile reader_;
};

class MainWindow::Private {
 public:
  QLineEdit* source = nullptr;
  QLineEdit* destination = nullptr;
  QToolButton* sourceOpen = nullptr;
  QToolButton* destinationOpen = nullptr;
  QToolButton* compare = nullptr;
  QToolButton* sync = nullptr;
  QToolButton* undo = nullptr;
  QToolButton* cancel = nullptr;
  QToolButton* preserve = nullptr;
  QToolButton* inventoryAfter = nullptr;
  QToolButton* filtersButton = nullptr;
  QToolButton* settingsButton = nullptr;
  QToolButton* pauseButton = nullptr;
  QToolButton* layoutButton = nullptr;
  QSplitter* mainSplitter = nullptr;
  QWidget* logPanel = nullptr;
  QSplitter* logSplitter = nullptr;
  QString layoutMode = QStringLiteral("normal");
  QAction* undoAction = nullptr;
  QAction* redoAction = nullptr;
  QAction* syncAction = nullptr;
  QComboBox* mode = nullptr;
  QLineEdit* search = nullptr;
  QLabel* searchStatus = nullptr;
  QToolButton* searchPreviousButton = nullptr;
  QToolButton* searchNextButton = nullptr;
  QToolButton* appMenuButton = nullptr;
  QStringList searchMatches;
  QString searchText;
  int searchPosition = -1;
  // Where the search was started, so Esc can put the keyboard back.
  int searchOriginPane = -1;
  QString searchOriginPath;
  bool searchOriginValid = false;
  bool cancelled = false;
  bool compareAfterSync = true;
  bool planDirty = false;
  // The last successful verification ran a second rsync dry run (rather
  // than checking the reviewed comparison); the sync dialog says which.
  bool verifiedByDryRun = false;
  // The open review dialog, told about Verify runs.
  QPointer<SyncDialog> syncDialog;
  // The last backup status journaled by updateBackupStatus().
  QString lastBackupMessage;
  // advanced/inventory_preload: the source listing was started together
  // with the destination metadata listing for this comparison, and has
  // finished while the comparison still waited for the metadata.
  bool sourcePreloaded = false;
  bool sourceListingReady = false;
  // advanced/dest_metadata_two_pass: the unfiltered listing for changed
  // paths the profile filters hid from the first, filtered one.
  bool metadataSecondPass = false;
  QSet<QString> metadataMissing;
  QTimer* settingsTimer = nullptr;
  QTimer* searchTimer = nullptr;
  QHash<QString, QVariant> pendingSettings;
  QVector<core::ExternalTool> externalTools;
  QStringList diffStagingDirs;
  // One flat temp directory per process, created in the constructor and
  // removed recursively in the destructor.
  QString tempRoot;
  int rsyncRunNumber = 0;
  int diffStagingNumber = 0;
  QLineEdit* status = nullptr;
  QLabel* stateLabel = nullptr;
  QLabel* journalHeader = nullptr;
  core::ProcessSpec compareSpec;
  core::ProcessSpec verifySpec;
  bool previewRequested = false;
  int overviewWidth = 460;
  QString locationBaselineSource;
  QString locationBaselineDestination;
  bool staleFromLocation = false;
  // What the current comparison was made with (comparisonKey()); any
  // change is compared against it, so reverting a change makes the
  // comparison current again. A synchronization makes it stale for good.
  QString comparedKey;
  QString pendingComparedKey;
  bool staleAfterSync = false;
  bool verifiedBeforeStale = false;
  bool staleBeforeLocation = false;
  bool verifiedBeforeLocation = false;
  bool suppressLocationStale = false;
  bool operationActive = false;
  ActionFilterBar* filterBar = nullptr;
  QPlainTextEdit* journal = nullptr;
  QStringList journalLines;
  QProgressBar* progress = nullptr;
  ComparisonView* comparison = nullptr;
  OverviewPane* overview = nullptr;
  QProcess* compareProcess = nullptr;
  QProcess* operationProcess = nullptr;
  QProcess* inventoryProcess = nullptr;
  QProcess* destinationInventoryProcess = nullptr;
  QVector<core::Change> inventoryChanges;
  // The unchanged items of the current comparison are already merged (and
  // shown or hidden by the Unchanged toggle); listing again is not needed.
  bool unchangedLoaded = false;
  // Earlier decisions carried over into the current comparison (blue
  // badge on Preserve).
  bool decisionsPreserved = false;
  QHash<QString, QPair<qlonglong, QString>> destinationListingCache;
  QFile* filterFile = nullptr;
  core::SyncProfile profile;
  core::SyncProfile baselineProfile;
  bool hasBaseline = false;
  QVector<core::Change> changes;
  core::ExecutionPlan plan;
  bool verified = false;
  bool stale = false;
  bool syncing = false;
  bool verifying = false;
  // Verify/sync stdout as raw bytes (decoded once, like the compare output)
  // and stderr kept apart: mixing the two streams could split an itemized
  // record with a warning, and stderr was consumed before a failure message
  // could quote it.
  QByteArray operationStdout;
  QString operationStderr;
  QString operationLineBuffer;
  // Raw compare stdout. It is decoded once when rsync finishes: decoding
  // each pipe chunk separately broke multi-byte UTF-8 names that straddled
  // a chunk boundary. compareScanned marks where the live count stopped.
  QByteArray compareBytes;
  qsizetype compareScanned = 0;
  int compareItemsFound = 0;
  int compareItemsReported = 0;
  int lastSyncPercent = -1;
  QElapsedTimer compareProgressClock;
  QElapsedTimer syncProgressClock;
  QElapsedTimer compareClock;
  QElapsedTimer compareTotalClock;
  QElapsedTimer viewClock;
  qint64 journalWriteNs = 0;
  double lastCompareSeconds = 0.0;
  int pendingCompareChanges = 0;
  bool comparisonAwaitingMetadata = false;
  // Set when a compare fails after its destination listing started; the
  // listing is stopped and its result dropped.
  bool discardDestinationListing = false;
  // Stops a post-compare destination listing that prints nothing for a
  // minute (a hung remote or network mount), so the comparison completes
  // without sizes and dates instead of saying "Comparing..." forever.
  QTimer* metadataWatchdog = nullptr;
  bool metadataTimedOut = false;
  // Appended to the next "Comparison complete" status.
  QString comparisonStatusNote;
  bool destinationInventoryForUnchanged = false;
  bool startupAborted = false;
  bool tempProfile = false;
  bool soundEnabled = false;
  // Local rsync executable: loaded once from Settings, overridden by
  // --rsync-path in applyStartupOptions(). Passed to every command builder.
  QString rsyncProgram = QStringLiteral("rsync");
  bool fuzzyTreeRequested = false;
  bool fuzzyTreeExtendedRequested = false;
  bool fuzzyTreeLinkRequested = false;
  QSet<QString> fuzzyTreeRetriedStages;
  // Optional preview run started from the review dialog. On success the real
  // synchronization follows with the stored spec.
  bool syncDryRun = false;
  bool liveOutputRequested = false;
  QPointer<RsyncOutputWindow> liveOutputWindow;
  QPointer<RsyncOutputWindow> logViewerWindow;
  QPointer<RsyncOutputWindow> embeddedLogWindow;
  QStackedWidget* comparisonStack = nullptr;
  bool logInsteadOfComparison = true;
  bool logReplacesComparison = false;
  QVector<QString> actionColours;
  bool fuzzyTreeUnavailable = false;
  bool fuzzyTreeExtendedUnavailable = false;
  bool fuzzyTreeLinkUnavailable = false;
  // Advisory basis matches from the current synchronization, journaled as
  // one aggregate line when the run ends.
  int treeBasisLinks = 0;
  int treeBasisCopies = 0;
  int treeBasisDeltas = 0;
  // A "(verify)" line is provisional; the receiver later reports the final
  // link/copy outcome. Track those paths so one match is counted once.
  int treeBasisVerify = 0;
  QSet<QString> treeBasisVerifyPaths;
  // --debug enables diagnostics for this launch without writing settings.
  bool debugForLaunch = false;
  QString profilePath;
  std::unique_ptr<core::storage::FileLock> profileLock;
  QToolButton* profileButton = nullptr;
  QToolButton* profileEditButton = nullptr;
  QToolButton* logButton = nullptr;
  QString logPath;
  QFile* logFile = nullptr;
  // Sanitized profile name shared by the journal, the raw rsync log and the
  // verification reports. "session" is used until a profile is associated.
  QString logProfile = QStringLiteral("session");
  // --no-log-file disables both persistent logs for this launch.
  bool noLogFileForLaunch = false;
  // Journal size warning (Settings > Advanced), once per opened log.
  int logSizeWarningMb = 1024;
  bool logSizeWarned = false;
  // Raw rsync logging needs the session journal enabled.
  bool rsyncLogEnabledBySettings = false;
  bool rawRsyncLogging = false;
  bool rsyncLogCompare = true;
  bool rsyncLogMetadata = true;
  bool rsyncLogSynchronization = true;
  bool rsyncLogVerification = true;
  QFile* rsyncLogFile = nullptr;
  struct RsyncRun {
    QString label;
    QElapsedTimer clock;
    qint64 records = 0;
    QByteArray partial;
    bool firstReadReported = false;
    bool firstRecordReported = false;
    bool headerWritten = false;
  };
  QHash<QProcess*, RsyncRun> rsyncRuns;
  // Listing output accumulated while it streams, with a line count for
  // the status bar.
  QHash<QProcess*, QByteArray> listingBytes;
  QHash<QProcess*, qint64> listingLines;
  // Spooled stdout per rsync process, polled by spoolTimer, and the
  // handler that consumes new output for each.
  std::map<QProcess*, OutputSpool> spools;
  QHash<QProcess*, std::function<void()>> stdoutHandlers;
  QTimer* spoolTimer = nullptr;
  QElapsedTimer listingProgressClock;
  qint64 verifyItemsFound = 0;
};

MainWindow::MainWindow(QWidget* parent)
    : MainWindow(app::StartupOptions(), parent) {}

MainWindow::MainWindow(const app::StartupOptions& startupOptions, QWidget* parent)
    : QMainWindow(parent), d_(new Private) {
  // All transient files live in one flat directory per process. The PID makes
  // it unique, so no random suffix is needed; the destructor removes it.
  d_->tempRoot = core::paths::tempRootPath();
  QDir().mkpath(d_->tempRoot);
  QDir().mkpath(core::paths::diffDirectory());
  setWindowTitle(QStringLiteral("qt-rsync"));
  resize(1280, 800);
  {
    core::storage::Settings settings;
    d_->soundEnabled =
        settings.value(QStringLiteral("sound/enabled"), false).toBool();
    d_->rsyncProgram =
        settings.value(QStringLiteral("advanced/rsync_program"),
                       QStringLiteral("rsync")).toString();
    if (d_->rsyncProgram.trimmed().isEmpty()) {
      d_->rsyncProgram = QStringLiteral("rsync");
    }
  }

  auto* root = new QWidget(this);
  setCentralWidget(root);
  auto* rootLayout = new QVBoxLayout(root);
  rootLayout->setContentsMargins(3, 2, 3, 2);
  rootLayout->setSpacing(3);

  // Row 1: application controls. qpy builds a plain row of 40x40
  // QToolButtons. A QToolBar auto-raises its buttons, and under Breeze that
  // leaves no visible frame, so the toolbar blended into the window.
  auto* toolbarRow = new QWidget(root);
  auto* toolbarLayout = new QHBoxLayout(toolbarRow);
  toolbarLayout->setContentsMargins(0, 0, 0, 0);
  toolbarLayout->setSpacing(4);
  rootLayout->addWidget(toolbarRow);

  const auto styleTool = [](QToolButton* button) {
    button->setIconSize(QSize(24, 24));
    button->setToolButtonStyle(Qt::ToolButtonIconOnly);
    button->setFixedSize(40, 40);
  };

  auto* swapButton = new QToolButton(toolbarRow);
  swapButton->setIcon(icons::toolbarIcon(QStringLiteral("swap")));
  swapButton->setToolTip(QStringLiteral("Swap Source and Destination"));
  swapButton->setAccessibleName(QStringLiteral("Swap Source and Destination"));
  styleTool(swapButton);
  connect(swapButton, &QToolButton::clicked, this, [this]() {
    const QString source = d_->source->text();
    d_->source->setText(d_->destination->text());
    d_->destination->setText(source);
    resetFuzzyTreeState();
  });
  toolbarLayout->addWidget(swapButton);

  d_->mode = new QComboBox(toolbarRow);
  d_->mode->addItem(QStringLiteral("Update"), static_cast<int>(core::SyncMode::Update));
  d_->mode->addItem(QStringLiteral("Mirror"), static_cast<int>(core::SyncMode::Mirror));
  d_->mode->addItem(QStringLiteral("New Only"), static_cast<int>(core::SyncMode::NewOnly));
  d_->mode->setToolTip(
      QStringLiteral("Mode selection\n"
                     "Update: copy new and changed items; keep destination-only "
                     "items.\n"
                     "Mirror: make Destination match Source, including "
                     "deletions.\n"
                     "New Only: copy missing items; do not update or delete "
                     "existing items.\n\n"
                     "Shortcut: F12 cycles the methods"));
  connect(d_->mode, qOverload<int>(&QComboBox::currentIndexChanged), this,
          [this](int index) {
            const auto mode =
                static_cast<core::SyncMode>(d_->mode->itemData(index).toInt());
            d_->profile.transfer.mode = mode;
            if (!d_->changes.isEmpty()) {
              refreshStaleness(QStringLiteral("synchronization mode changed"));
            } else if (mode == core::SyncMode::Mirror) {
              setStatus(QStringLiteral(
                  "Mirror can delete items that exist only in Destination. "
                  "Click Compare and review deletions."));
            }
          });
  toolbarLayout->addWidget(d_->mode);

  const auto addTool = [&](QToolButton*& button, const QString& text,
                           const QString& iconName, const QString& tip,
                           bool indicator = false) {
    button = indicator ? new IndicatorToolButton(toolbarRow) : new QToolButton(toolbarRow);
    button->setText(text);
    button->setIcon(icons::toolbarIcon(iconName));
    button->setAccessibleName(text);
    styleTool(button);
    button->setToolTip(tip);
    toolbarLayout->addWidget(button);
  };
  addTool(
      d_->compare, QStringLiteral("Compare"), QStringLiteral("compare"),
      QStringLiteral(
          "Compare Source and Destination using an rsync dry run.\n"
          "No files are changed.\n"
          "For SSH endpoints this connects to the remote host, so the remote "
          "host must be reachable and credentials must be available.\n\n"
          "Shortcut: F5"));
  addTool(d_->preserve, QStringLiteral("Preserve"), QStringLiteral("undo"),
          QStringLiteral(
              "Preserve decisions.\n"
              "When on, manual include and exclude decisions survive the next "
              "comparison, even when the reported change of an item changed.\n"
              "When off, Compare starts fresh and asks for confirmation before "
              "discarding the decisions.\n\n"
              "Green check: on.\n"
              "Blue badge: earlier decisions were carried into the current "
              "comparison."),
          true);
  d_->preserve->setCheckable(true);
  d_->preserve->setChecked(true);
  addTool(
      d_->inventoryAfter, QStringLiteral("Inventory"),
      QStringLiteral("inventory"),
      QStringLiteral(
          "Run an inventory after every comparison.\n"
          "The inventory lists Source and Destination and adds the unchanged "
          "items to the comparison, so they are shown together with the "
          "changed ones. The unchanged button then reuses this result "
          "instead of running the inventory a second time.\n\n"
          "Green check: on.\n"
          "Blue badge: the current comparison has its inventory."),
      true);
  d_->inventoryAfter->setCheckable(true);
  // The toggle is part of the profile, as in qpy; clicking it used to change
  // only the button, so Save dropped it.
  connect(d_->inventoryAfter, &QAbstractButton::toggled, this,
          [this](bool checked) {
            d_->profile.inventoryAfterCompare = checked;
            updateStateIcons();
          });

  // Toolbar: Synchronize/Cancel/Pause operation controls. Verify lives in
  // the review dialog that Synchronize opens.
  toolbarLayout->addWidget(verticalSeparator(toolbarRow));
  addTool(
      d_->sync, QStringLiteral("Synchronize"), QStringLiteral("sync"),
      QStringLiteral(
          "Open the review dialog: the exact rsync commands, the decision "
          "rules and the counts. Verify the selected decisions there, then "
          "synchronize. With verification required (Settings > Advanced), "
          "Synchronize Now waits for a successful Verify.\n\n"
          "Shortcut: F8"));
  d_->sync->setEnabled(false);
  setOperationControls(false);
  addTool(d_->cancel, QStringLiteral("Cancel"), QStringLiteral("cancel"),
          QStringLiteral(
              "Cancel the running operation\n\nShortcut: F10"));
  d_->pauseButton = new QToolButton(toolbarRow);
  d_->pauseButton->setEnabled(false);
  d_->pauseButton->setText(QStringLiteral("Pause"));
  d_->pauseButton->setAccessibleName(
      QStringLiteral("Pause the running operation"));
  d_->pauseButton->setIcon(icons::toolbarIcon(QStringLiteral("pause")));
  d_->pauseButton->setCheckable(true);
  d_->pauseButton->setToolTip(
      QStringLiteral(
          "Pause the running rsync operation.\n"
          "The transfer is suspended and continues with the same button.\n"
          "For a remote endpoint the connection stays open and the transfer "
          "resumes where it stopped.\n\n"
          "Shortcut: F11"));
  connect(d_->pauseButton, &QToolButton::toggled, this, [this](bool checked) {
    QProcess* active = nullptr;
    if (d_->operationProcess != nullptr &&
        d_->operationProcess->processId() > 0) {
      active = d_->operationProcess;
    } else if (d_->compareProcess != nullptr &&
               d_->compareProcess->processId() > 0) {
      active = d_->compareProcess;
    }
    const qint64 pid = active != nullptr ? active->processId() : 0;
    if (pid > 0) {
      ::kill(static_cast<pid_t>(pid), checked ? SIGSTOP : SIGCONT);
    }
    d_->pauseButton->setIcon(icons::toolbarIcon(
        checked ? QStringLiteral("sync") : QStringLiteral("pause")));
    d_->pauseButton->setToolTip(
        checked
            ? QStringLiteral("Continue the paused rsync operation.\n\n"
                             "Shortcut: F11")
            : QStringLiteral(
                  "Pause the running rsync operation.\n"
                  "The transfer is suspended and continues with the same "
                  "button.\n"
                  "For a remote endpoint the connection stays open and the "
                  "transfer resumes where it stopped.\n\n"
                  "Shortcut: F11"));
    appendJournalLine(checked ? QStringLiteral("Paused")
                              : QStringLiteral("Continuing..."));
  });
  styleTool(d_->pauseButton);
  toolbarLayout->addWidget(d_->pauseButton);
  setOperationControls(false);

  // Toolbar: profiles, profile edit and filters.
  toolbarLayout->addWidget(verticalSeparator(toolbarRow));
  d_->profileButton = new MenuToolButton(toolbarRow);
  d_->profileButton->setIcon(icons::toolbarIcon(QStringLiteral("profile")));
  d_->profileButton->setAccessibleName(QStringLiteral("Manage Profiles"));
  d_->profileButton->setMenu(new KeyedMenu(d_->profileButton));
  d_->profileButton->setPopupMode(QToolButton::InstantPopup);
  d_->profileButton->setToolTip(
      QStringLiteral("Manage profiles\nRight-click for more options."
                     "\n\nShortcut: F3"));
  connect(d_->profileButton->menu(), &QMenu::aboutToShow,
          this, &MainWindow::updateProfileMenu);
  styleTool(d_->profileButton);
  toolbarLayout->addWidget(d_->profileButton);

  d_->profileEditButton = new QToolButton(toolbarRow);
  d_->profileEditButton->setIcon(icons::toolbarIcon(QStringLiteral("profile-edit")));
  d_->profileEditButton->setAccessibleName(QStringLiteral("Edit Profile"));
  d_->profileEditButton->setToolTip(
      QStringLiteral("Edit the current profile\n\nShortcut: F4"));
  styleTool(d_->profileEditButton);
  connect(d_->profileEditButton, &QAbstractButton::clicked,
          this, &MainWindow::editProfile);
  toolbarLayout->addWidget(d_->profileEditButton);

  addTool(d_->filtersButton, QStringLiteral("Filters"), QStringLiteral("filters"),
          QStringLiteral(
              "Edit the filter rules stored in the current profile. Save the "
          "profile to keep them.\n\nShortcut: F2"));

  const auto openLocation = [this](bool logging) {
    if (logging) {
      if (d_->logPath.isEmpty()) {
        SettingsDialog dialog(this);
        dialog.showSection(QStringLiteral("logging"));
        if (dialog.exec() == QDialog::Accepted) {
          updateOpenButtonStates();
          applySizeFormat();
        }
        return;
      }
      QDesktopServices::openUrl(QUrl::fromLocalFile(d_->logPath));
      return;
    }
    if (d_->profile.backup.directory.trimmed().isEmpty()) {
      editProfileSection(QStringLiteral("backup"));
      return;
    }
    QDesktopServices::openUrl(QUrl::fromLocalFile(d_->profile.backup.directory));
  };
  const auto truncateLog = [](QFile*& handle, const QString& path) {
    if (handle != nullptr && handle->isOpen()) {
      handle->close();
      handle->open(QIODevice::WriteOnly | QIODevice::Truncate);
      handle->close();
      handle->open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text);
    } else {
      QFile file(path);
      if (file.exists() && file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        file.close();
      }
    }
  };
  const auto showClearLogsDialog = [this, truncateLog](bool rsyncOnly) {
    QDialog prompt(this);
    applyCloseOnlyHints(prompt);
    applySavedDialogSize(prompt, QStringLiteral("clear-logs"));
    prompt.setWindowTitle(QStringLiteral("Clear Logs"));
    auto* layout = new QVBoxLayout(&prompt);
    auto* note = new QLabel(
        QStringLiteral("Choose the logs to clear. This cannot be undone."),
        &prompt);
    note->setWordWrap(true);
    layout->addWidget(note);
    const auto journalPath = core::paths::appLogPath(d_->logProfile);
    const auto rsyncPath = core::paths::rsyncLogPath(d_->logProfile);
    auto* journalBox = new QCheckBox(
        QStringLiteral("Session journal (%1)")
            .arg(model::qpy_format_size_ui(QFileInfo(journalPath).size())),
        &prompt);
    auto* rsyncBox = new QCheckBox(
        QStringLiteral("Raw rsync log (%1)")
            .arg(model::qpy_format_size_ui(QFileInfo(rsyncPath).size())),
        &prompt);
    journalBox->setChecked(!rsyncOnly);
    rsyncBox->setChecked(true);
    layout->addWidget(journalBox);
    layout->addWidget(rsyncBox);
    auto* buttons = new QDialogButtonBox(
        QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &prompt);
    connect(buttons, &QDialogButtonBox::accepted, &prompt, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &prompt, &QDialog::reject);
    layout->addWidget(buttons);
    if (prompt.exec() != QDialog::Accepted) return;
    if (journalBox->isChecked()) {
      truncateLog(d_->logFile, journalPath);
      writeJournalHeader();
    }
    if (rsyncBox->isChecked()) truncateLog(d_->rsyncLogFile, rsyncPath);
    d_->logSizeWarned = false;
    QStringList cleared;
    if (journalBox->isChecked()) cleared << QStringLiteral("journal");
    if (rsyncBox->isChecked()) cleared << QStringLiteral("rsync log");
    setStatus(QStringLiteral("Cleared: %1.")
                  .arg(cleared.join(QStringLiteral(", "))));
  };
  const auto configureLocation = [this](bool logging) {
    if (logging) {
      SettingsDialog dialog(this);
      dialog.showSection(QStringLiteral("logging"));
      if (dialog.exec() == QDialog::Accepted) {
        core::storage::Settings settings;
        d_->soundEnabled =
            settings.value(QStringLiteral("sound/enabled"), false).toBool();
        refreshDiagnosticsSettings();
        d_->externalTools = loadMenuTools();
        d_->comparison->setExternalTools(d_->externalTools);
        applyActionColours();
        applySizeFormat();
        updateConflictUi();
      }
      return;
    }
    editProfileSection(QStringLiteral("backup"));
  };
  // A real QMenu owned by the button avoids nested menu.exec() loops: clicking
  // the other button closes this menu and opens the right one instead of
  // accidentally triggering an action of the open menu.
  const auto configureOpenMenu = [this, openLocation, showClearLogsDialog,
                                  configureLocation](QToolButton* button,
                                                     bool logging) {
    auto* keyedMenu = new KeyedMenu(button);
    keyedMenu->setToolTipsVisible(true);
    QMenu* menu = keyedMenu;
    const auto addAction = [keyedMenu, logging](const QString& text,
                                                Qt::Key key) {
      return logging ? keyedMenu->addKeyedAction(text, key)
                     : keyedMenu->addAction(text);
    };
    QAction* open = addAction(
        logging ? QStringLiteral("Open journal log")
                : QStringLiteral("Open backup directory"),
        Qt::Key_O);
    connect(open, &QAction::triggered, button,
            [openLocation, logging]() { openLocation(logging); });
    if (logging) {
      QAction* openRsync =
          addAction(QStringLiteral("Open rsync log"), Qt::Key_R);
      openRsync->setToolTip(QStringLiteral(
          "Open <profile>-rsync.log with the default text viewer. Requires "
          "Enable logging and Log raw rsync output in Settings > Logging; "
          "--no-log-file disables it for the launch."));
      connect(openRsync, &QAction::triggered, button, [this]() {
        openRsyncLog();
      });
      QAction* viewJournal =
          addAction(QStringLiteral("View journal log"), Qt::Key_J);
      viewJournal->setToolTip(QStringLiteral(
          "Show <profile>-journal.log in the log viewer, with the same "
          "colouring and operation navigation as the journal pane."));
      connect(viewJournal, &QAction::triggered, button,
              [this]() { viewJournalLog(); });
      QAction* viewRsync =
          addAction(QStringLiteral("View rsync log"), Qt::Key_V);
      viewRsync->setToolTip(QStringLiteral(
          "Show <profile>-rsync.log in the log viewer, with itemized lines "
          "shown readably and the same colouring as live output."));
      connect(viewRsync, &QAction::triggered, button,
              [this]() { viewRsyncLog(); });
      connect(menu, &QMenu::aboutToShow, button,
              [this, openRsync, viewJournal, viewRsync]() {
                const bool liveBusy = liveOutputUsesLogViewer();
                const QString journalTip = QStringLiteral(
                    "Show <profile>-journal.log in the log viewer, with the "
                    "same colouring and operation navigation as the journal "
                    "pane.");
                const QString rsyncTip = QStringLiteral(
                    "Show <profile>-rsync.log in the log viewer, with "
                    "itemized lines shown readably and the same colouring as "
                    "live output.");
                const QString busyTip = QStringLiteral(
                    "Unavailable while live output is using the log viewer.");
                openRsync->setEnabled(d_->rsyncLogEnabledBySettings);
                viewJournal->setEnabled(!liveBusy &&
                                        !d_->logPath.isEmpty() &&
                                        QFile::exists(d_->logPath));
                viewRsync->setEnabled(!liveBusy && QFile::exists(
                    core::paths::rsyncLogPath(d_->logProfile)));
                viewJournal->setToolTip(liveBusy ? busyTip : journalTip);
                viewRsync->setToolTip(liveBusy ? busyTip : rsyncTip);
              });
      menu->addSeparator();
      QAction* clearLogs =
          addAction(QStringLiteral("Clear logs..."), Qt::Key_C);
      clearLogs->setToolTip(QStringLiteral(
          "Clear the journal, the raw rsync log, or both. The dialog shows "
          "both sizes; clearing stays available after logging is disabled."));
      connect(clearLogs, &QAction::triggered, button,
              [showClearLogsDialog]() { showClearLogsDialog(false); });
      menu->addSeparator();
    }
    QAction* configure =
        logging ? keyedMenu->addKeyedAction(QStringLiteral("Logging settings..."),
                                             Qt::Key_S)
                : menu->addAction(QStringLiteral("Backup settings..."));
    connect(configure, &QAction::triggered, button,
            [configureLocation, logging]() { configureLocation(logging); });
    button->setMenu(menu);
    button->setPopupMode(QToolButton::InstantPopup);
    button->setContextMenuPolicy(Qt::NoContextMenu);
  };
  connect(d_->filtersButton, &QAbstractButton::clicked, this, [this]() {
    QDialog dialog(this);
    applyCloseOnlyHints(dialog);
    applySavedDialogSize(dialog, QStringLiteral("filters"), {640, 560});
    dialog.setWindowTitle(QStringLiteral("Filters"));
    auto* layout = new QVBoxLayout(&dialog);
    auto* note = new QLabel(
        QStringLiteral("Filter rules belong to the current profile. Save or "
                       "Save As to keep them for the next session."), &dialog);
    note->setWordWrap(true);
    layout->addWidget(note);
    auto* editor = new FilterEditorWidget(&dialog, d_->profile.filterText);
    layout->addWidget(editor, 1);
    auto* buttons = new QDialogButtonBox(
        QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&]() {
      if (editor->firstError().has_value()) {
        editor->revealError();
        QMessageBox::warning(
            &dialog, QStringLiteral("Invalid filters"),
            QStringLiteral("Correct the highlighted filter line first."));
        return;
      }
      dialog.accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    if (dialog.exec() == QDialog::Accepted) {
      d_->profile.filterText = editor->text();
      d_->profile.filters = editor->rules();
      if (!d_->changes.isEmpty()) {
        refreshStaleness(QStringLiteral("filter rules changed"));
      }
      updateStateIcons();
    }
  });

  toolbarLayout->addWidget(verticalSeparator(toolbarRow));
  d_->searchPreviousButton = new QToolButton(toolbarRow);
  d_->searchPreviousButton->setIcon(
      icons::toolbarIcon(QStringLiteral("search-previous")));
  d_->searchPreviousButton->setAccessibleName(
      QStringLiteral("Previous search match"));
  d_->searchPreviousButton->setToolTip(
      QStringLiteral("Previous match (Ctrl+Shift+G)"));
  styleTool(d_->searchPreviousButton);
  d_->searchPreviousButton->hide();
  connect(d_->searchPreviousButton, &QToolButton::clicked, this,
          &MainWindow::findPrevious);
  toolbarLayout->addWidget(d_->searchPreviousButton);
  d_->searchNextButton = new QToolButton(toolbarRow);
  d_->searchNextButton->setIcon(
      icons::toolbarIcon(QStringLiteral("search-next")));
  d_->searchNextButton->setAccessibleName(
      QStringLiteral("Next search match"));
  d_->searchNextButton->setToolTip(QStringLiteral("Next match (Ctrl+G)"));
  styleTool(d_->searchNextButton);
  d_->searchNextButton->hide();
  connect(d_->searchNextButton, &QToolButton::clicked, this,
          &MainWindow::findNext);
  toolbarLayout->addWidget(d_->searchNextButton);
  d_->search = new QLineEdit(toolbarRow);
  d_->search->setObjectName(QStringLiteral("search-edit"));
  d_->search->installEventFilter(this);
  d_->search->setPlaceholderText(QStringLiteral("Search the list..."));
  d_->search->setClearButtonEnabled(true);
  d_->search->setMinimumWidth(120);
  d_->search->setToolTip(
      QStringLiteral(
          "Find items whose name contains the text; use a slash to match "
          "the path, a trailing slash to match a directory name exactly, and "
          "* ? [ ] as globs. So 'dir/' finds only the folder named dir, "
          "while 'dir/a' finds paths ending in dir/a and '*dir/*.txt' finds "
          "matching files. With “Use regular expressions in search” on "
          "(Settings → General) the text is a case-insensitive regular "
          "expression instead. Enter jumps to the next match, Shift+Enter to the "
          "previous one, Ctrl+G repeats it from anywhere. Searching does not "
          "change the list.\n\n"
          "Shortcut: Ctrl+F"));
  toolbarLayout->addWidget(d_->search, 1);
  d_->searchStatus = new QLabel(toolbarRow);
  d_->searchStatus->setObjectName(QStringLiteral("search-status"));
  d_->searchStatus->setToolTip(
      QStringLiteral("Search matches in the visible list"));
  d_->searchStatus->setMinimumWidth(52);
  d_->searchStatus->hide();
  toolbarLayout->addWidget(d_->searchStatus);

  // The log menu sits immediately to the left of Settings.
  auto* logButton = new MenuToolButton(toolbarRow);
  d_->logButton = logButton;
  logButton->setIcon(icons::toolbarIcon(QStringLiteral("log")));
  logButton->setAccessibleName(QStringLiteral("Logs"));
  logButton->setToolTip(QStringLiteral(
      "Logs\nRight-click for more options.\n\nShortcut: F7"));
  styleTool(logButton);
  configureOpenMenu(logButton, true);
  toolbarLayout->addWidget(logButton);

  addTool(d_->settingsButton, QStringLiteral("Settings"),
          QStringLiteral("settings"), QStringLiteral("Settings\n\nShortcut: Ctrl+,"));
  connect(d_->settingsButton, &QAbstractButton::clicked, this, [this]() {
    SettingsDialog dialog(this);
    if (dialog.exec() == QDialog::Accepted) {
      core::storage::Settings settings;
      d_->soundEnabled =
          settings.value(QStringLiteral("sound/enabled"), false).toBool();
      const QString program =
          settings.value(QStringLiteral("advanced/rsync_program"),
                         QStringLiteral("rsync")).toString();
      if (program.trimmed() != d_->rsyncProgram) {
        d_->rsyncProgram = program.trimmed().isEmpty()
                               ? QStringLiteral("rsync") : program.trimmed();
        core::capabilities::clearCache();
        resetFuzzyTreeState();
      }
      reportRsyncProgram();
      refreshDiagnosticsSettings();
      d_->externalTools = loadMenuTools();
      d_->comparison->setExternalTools(d_->externalTools);
      applyActionColours();
      applySizeFormat();
      updateConflictUi();
    }
  });
  auto* layoutButton = new QToolButton(toolbarRow);
  d_->layoutButton = layoutButton;
  layoutButton->setIcon(icons::toolbarIcon(QStringLiteral("layout")));
  layoutButton->setAccessibleName(QStringLiteral("Compare layout"));
  layoutButton->setToolTip(QStringLiteral(
      "Compare layout\n\nShortcut: F6\n"
      "Ctrl+Tab next, Ctrl+Shift+Tab previous"));
  auto* layoutMenu = new KeyedMenu(layoutButton);
  const QVector<QPair<QString, QString>> layoutModes{
      {QStringLiteral("Normal"), QStringLiteral("normal")},
      {QStringLiteral("Compare only"), QStringLiteral("focus")},
      {QStringLiteral("Compare with overview"), QStringLiteral("wide")},
  };
  const QVector<Qt::Key> layoutKeys{Qt::Key_N, Qt::Key_C, Qt::Key_O};
  auto* layoutGroup = new QActionGroup(this);
  layoutGroup->setExclusive(true);
  for (int index = 0; index < layoutModes.size(); ++index) {
    const auto& mode = layoutModes.at(index);
    auto* action = layoutMenu->addKeyedAction(mode.first,
                                              layoutKeys.at(index));
    action->setCheckable(true);
    action->setChecked(mode.second == QStringLiteral("normal"));
    layoutGroup->addAction(action);
    connect(action, &QAction::triggered, this,
            [this, mode]() { applyLayoutMode(mode.second); });
  }
  layoutMenu->addSeparator();
  auto* logInstead = layoutMenu->addKeyedAction(
      QStringLiteral("Log viewer instead of comparison"), Qt::Key_L);
  logInstead->setCheckable(true);
  logInstead->setChecked(true);
  logInstead->setToolTip(QStringLiteral(
      "Show the live output or log viewer in the comparison area instead of "
      "a separate window. The comparison is hidden, not destroyed, and "
      "Close brings it back."));
  connect(logInstead, &QAction::toggled, this, [this](bool on) {
    d_->logInsteadOfComparison = on;
    if (!on && d_->logReplacesComparison) restoreComparisonFromLog();
  });
  layoutButton->setMenu(layoutMenu);
  layoutButton->setPopupMode(QToolButton::InstantPopup);
  styleTool(layoutButton);
  toolbarLayout->addWidget(layoutButton);

  d_->appMenuButton = new QToolButton(toolbarRow);
  d_->appMenuButton->setIcon(icons::toolbarIcon(QStringLiteral("appmenu")));
  d_->appMenuButton->setAccessibleName(QStringLiteral("Application menu"));
  d_->appMenuButton->setToolTip(QStringLiteral("Application menu"));
  d_->appMenuButton->setPopupMode(QToolButton::InstantPopup);
  styleTool(d_->appMenuButton);
  toolbarLayout->addWidget(d_->appMenuButton);

  // Menu bar mirrors the actions available in qpy-rsync.
  // Menu shortcuts are re-registered as window QShortcuts below (KDE global menu).
  auto* fileMenu = menuBar()->addMenu(QStringLiteral("File"));
  auto* loadAction = fileMenu->addAction(QStringLiteral("Load Profile..."));
  connect(loadAction, &QAction::triggered, this, [this]() { loadProfile(); });
  auto* saveAction = fileMenu->addAction(QStringLiteral("Save Profile"));
  connect(saveAction, &QAction::triggered, this, &MainWindow::saveCurrentProfile);
  auto* saveAsAction = fileMenu->addAction(QStringLiteral("Save Profile As..."));
  connect(saveAsAction, &QAction::triggered, this, &MainWindow::saveProfileAs);
  fileMenu->addSeparator();
  auto* quitAction = fileMenu->addAction(QStringLiteral("Quit"));
  quitAction->setShortcut(QKeySequence::Quit);
  connect(quitAction, &QAction::triggered, this, &QWidget::close);

  auto* editMenu = menuBar()->addMenu(QStringLiteral("Edit"));
  d_->undoAction = editMenu->addAction(QStringLiteral("Undo Decision"));
  d_->undoAction->setShortcut(QKeySequence::Undo);
  d_->undoAction->setEnabled(false);
  connect(d_->undoAction, &QAction::triggered, this,
          [this]() { d_->comparison->undoDecision(); });
  d_->redoAction = editMenu->addAction(QStringLiteral("Redo Decision"));
  d_->redoAction->setShortcut(
      QKeySequence(QStringLiteral("Ctrl+Shift+Z")));
  d_->redoAction->setEnabled(false);
  connect(d_->redoAction, &QAction::triggered, this,
          [this]() { d_->comparison->redoDecision(); });
  auto* resetAction = editMenu->addAction(QStringLiteral("Reset Decisions"));
  connect(resetAction, &QAction::triggered, this,
          [this]() { d_->comparison->resetAllDecisions(); });
  editMenu->addSeparator();
  auto* findAction = editMenu->addAction(QStringLiteral("Find in List"));
  findAction->setShortcut(QKeySequence::Find);
  connect(findAction, &QAction::triggered, this, [this]() {
    rememberSearchOrigin();
    d_->search->setFocus(Qt::ShortcutFocusReason);
    d_->search->selectAll();
  });
  auto* findNextAction = editMenu->addAction(QStringLiteral("Find Next"));
  findNextAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+G")));
  connect(findNextAction, &QAction::triggered, this, &MainWindow::findNext);
  auto* findPreviousAction = editMenu->addAction(QStringLiteral("Find Previous"));
  findPreviousAction->setShortcut(
      QKeySequence(QStringLiteral("Ctrl+Shift+G")));
  connect(findPreviousAction, &QAction::triggered, this,
          &MainWindow::findPrevious);
  editMenu->addSeparator();
  auto* profileAction = editMenu->addAction(QStringLiteral("Profile"));
  profileAction->setShortcut(QKeySequence(Qt::Key_F4));
  connect(profileAction, &QAction::triggered, this, &MainWindow::editProfile);
  auto* settingsAction = editMenu->addAction(QStringLiteral("Settings"));
  settingsAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+,")));
  connect(settingsAction, &QAction::triggered, d_->settingsButton,
          &QAbstractButton::click);

  auto* viewMenu = menuBar()->addMenu(QStringLiteral("View"));
  const QVector<QPair<QString, QString>> viewLayoutModes{
      {QStringLiteral("Normal"), QStringLiteral("normal")},
      {QStringLiteral("Compare only"), QStringLiteral("focus")},
      {QStringLiteral("Compare with overview"), QStringLiteral("wide")},
  };
  for (const auto& mode : viewLayoutModes) {
    auto* action = viewMenu->addAction(mode.first);
    action->setCheckable(true);
    action->setChecked(mode.second == QStringLiteral("normal"));
    layoutGroup->addAction(action);
    connect(action, &QAction::triggered, this,
            [this, mode]() { applyLayoutMode(mode.second); });
  }

  auto* actionsMenu = menuBar()->addMenu(QStringLiteral("Decisions"));
  auto* resetAllAction =
      actionsMenu->addAction(QStringLiteral("Reset All Decisions"));
  connect(resetAllAction, &QAction::triggered, this,
          [this]() { d_->comparison->resetAllDecisions(); });
  auto* methodAction = actionsMenu->addAction(QStringLiteral("Method"));
  methodAction->setShortcut(QKeySequence(Qt::Key_F12));
  connect(methodAction, &QAction::triggered, this, [this]() {
    d_->mode->setCurrentIndex((d_->mode->currentIndex() + 1) %
                              d_->mode->count());
  });
  actionsMenu->addSeparator();
  auto* compareAction = actionsMenu->addAction(QStringLiteral("Compare"));
  compareAction->setShortcut(QKeySequence(Qt::Key_F5));
  connect(compareAction, &QAction::triggered, this, &MainWindow::startCompare);
  auto* inventoryAction = actionsMenu->addAction(QStringLiteral("Inventory"));
  connect(inventoryAction, &QAction::triggered, this,
          [this]() { d_->filterBar->toggleUnchanged(); });
  auto* filtersAction = actionsMenu->addAction(QStringLiteral("Filters"));
  connect(filtersAction, &QAction::triggered, d_->filtersButton,
          &QAbstractButton::click);
  auto* syncAction = actionsMenu->addAction(QStringLiteral("Synchronize..."));
  syncAction->setEnabled(false);
  d_->syncAction = syncAction;
  syncAction->setShortcut(QKeySequence(Qt::Key_F8));
  connect(syncAction, &QAction::triggered, this, &MainWindow::synchronize);
  auto* cancelAction = actionsMenu->addAction(QStringLiteral("Cancel"));
  cancelAction->setShortcut(QKeySequence(Qt::Key_F10));
  connect(cancelAction, &QAction::triggered, this, &MainWindow::cancelOperation);
  auto* pauseAction = actionsMenu->addAction(QStringLiteral("Pause"));
  pauseAction->setShortcut(QKeySequence(Qt::Key_F11));
  connect(pauseAction, &QAction::triggered, d_->pauseButton,
          &QAbstractButton::toggle);
  actionsMenu->addSeparator();
  actionsMenu->addAction(QStringLiteral("Collapse All Folders"), this,
                         [this]() { d_->comparison->foldAll(true); });
  actionsMenu->addAction(QStringLiteral("Expand All Folders"), this,
                         [this]() { d_->comparison->foldAll(false); });

  const auto showHowTo = [this]() {
    QMessageBox box(this);
    applyCloseOnlyHints(box);
    box.setWindowTitle(QStringLiteral("How to use qt-rsync"));
    box.setTextFormat(Qt::RichText);
    box.setText(
        QStringLiteral(
            "<b>1. Choose Source and Destination.</b><br>"
            "Use local paths or <code>[user@]host:/absolute/path</code>. "
            "At most one endpoint may be remote.<br><br>"
            "<b>2. Compare.</b> Press F5 or the Compare button. The dry run "
            "never changes files.<br><br>"
            "<b>3. Decide.</b> Click the checkbox in the Decisions pane, or "
            "press Space on selected rows. Right-click for all choices. "
            "Excluded items are not synchronized.<br><br>"
            "<b>4. Synchronize.</b> Press F8 to review the commands and "
            "rules, Verify the decisions there, then Synchronize Now. The "
            "comparison becomes stale after writing.<br><br>"
            "F2 filters, F3 profiles menu, F4 profile, F5 compare, "
            "F6 layouts, F7 logs, F8 synchronize, F10 cancel, F11 pause, "
            "F12 method."));
    box.exec();
  };
  auto* helpMenu = menuBar()->addMenu(QStringLiteral("Help"));
  auto* howToAction = helpMenu->addAction(QStringLiteral("How-To"));
  howToAction->setShortcut(QKeySequence(Qt::Key_F1));
  connect(howToAction, &QAction::triggered, this, showHowTo);
  auto* aboutAction = helpMenu->addAction(QStringLiteral("About qt-rsync"));
  connect(aboutAction, &QAction::triggered, this, [this]() {
    QMessageBox::about(
        this, QStringLiteral("About qt-rsync"),
        QStringLiteral(
            "<b>qt-rsync</b> %1<br><br>"
            "A pure Qt/C++ frontend for rsync, ported from qpy-rsync.<br>"
            "Decisions, execution plans and the data store live in C++; "
            "rsync performs the comparison and transfer.")
            .arg(QCoreApplication::applicationVersion()));
  });

  // Mirror the menu bar in the toolbar button, as qpy does for desktops
  // without a global menu.
  auto* appMenu = new QMenu(d_->appMenuButton);
  for (QAction* top : menuBar()->actions()) {
    QMenu* submenu = top->menu();
    if (!submenu) continue;
    QMenu* mirror = appMenu->addMenu(
        QString(submenu->title()).remove(QLatin1Char('&')));
    for (QAction* item : submenu->actions()) {
      if (item->isSeparator()) {
        mirror->addSeparator();
      } else {
        mirror->addAction(item);
      }
    }
  }
  d_->appMenuButton->setMenu(appMenu);
  connect(d_->search, &QLineEdit::returnPressed, this,
          &MainWindow::findNext);
  connect(d_->search, &QLineEdit::textChanged, this, [this](const QString& text) {
    // A search may start by typing into the field rather than Ctrl+F.
    if (!d_->searchOriginValid && !text.trimmed().isEmpty()) rememberSearchOrigin();
    // Debounce like qpy: once the list has matches, focus the first one
    // instead of leaving the cursor on row zero.
    d_->searchTimer->start();
  });
  // Row 2: source + action filter bar + destination.
  auto* locations = new QHBoxLayout();
  auto* sourcePanel = new QWidget(root);
  auto* sourceLayout = new QHBoxLayout(sourcePanel);
  sourceLayout->setContentsMargins(0, 0, 0, 0);
  sourceLayout->setSpacing(4);
  auto* sourceOpen = new QToolButton(sourcePanel);
  d_->sourceOpen = sourceOpen;
  sourceOpen->setIcon(icons::toolbarIcon(QStringLiteral("cloud-upload")));
  sourceOpen->setAccessibleName(QStringLiteral("Open the Source directory"));
  sourceOpen->setToolTip(QStringLiteral("Open the Source directory"));
  styleTool(sourceOpen);
  connect(sourceOpen, &QToolButton::clicked, this, [this]() {
    openLocationDirectory(QStringLiteral("Source"), d_->source->text());
  });
  sourceLayout->addWidget(sourceOpen);
  d_->source = new QLineEdit(sourcePanel);
  d_->source->setObjectName(QStringLiteral("source-edit"));
  const QString endpointPlaceholder =
      QStringLiteral(
          "Local: /path or ~/path    SSH: [user@]host:/absolute/path");
  d_->source->setPlaceholderText(endpointPlaceholder);
  const QString endpointHelp =
      QStringLiteral(
          "Local examples: /home/alice/data or ~/data\n"
          "SSH examples: server:/srv/data or alice@server:/srv/data\n"
          "SSH host aliases from ~/.ssh/config are supported. At most one "
          "endpoint may be remote.");
  d_->source->setToolTip(endpointHelp +
                         QStringLiteral(" (Shortcut: Ctrl+[) (Esc ends editing)"));
  sourceLayout->addWidget(d_->source, 1);
  auto* sourceBrowse = new QToolButton(sourcePanel);
  sourceBrowse->setIcon(icons::toolbarIcon(QStringLiteral("folder-add")));
  sourceBrowse->setAccessibleName(QStringLiteral("Browse to Source location"));
  sourceBrowse->setToolTip(QStringLiteral("Browse to Source location"));
  styleTool(sourceBrowse);
  connect(sourceBrowse, &QToolButton::clicked, this, [this]() {
    const QString dir = QFileDialog::getExistingDirectory(this, QStringLiteral("Browse to Source location"));
    if (!dir.isEmpty()) d_->source->setText(dir);
  });
  sourceLayout->addWidget(sourceBrowse);
  sourceLayout->addWidget(verticalSeparator(sourcePanel));

  // The action filter bar sits between the two endpoint editors.
  auto* filterColumn = new QWidget(root);
  auto* filterLayout = new QVBoxLayout(filterColumn);
  filterLayout->setContentsMargins(0, 0, 0, 0);
  filterLayout->setSpacing(0);
  filterLayout->setAlignment(Qt::AlignBottom);
  d_->filterBar = new ActionFilterBar(filterColumn);
  filterLayout->addWidget(d_->filterBar);

  auto* destinationPanel = new QWidget(root);
  auto* destinationLayout = new QHBoxLayout(destinationPanel);
  destinationLayout->setContentsMargins(0, 0, 0, 0);
  destinationLayout->setSpacing(4);
  auto* destinationOpen = new QToolButton(destinationPanel);
  d_->destinationOpen = destinationOpen;
  destinationOpen->setIcon(icons::toolbarIcon(QStringLiteral("cloud-download")));
  destinationOpen->setAccessibleName(
      QStringLiteral("Open the Destination directory"));
  destinationOpen->setToolTip(QStringLiteral("Open the Destination directory"));
  styleTool(destinationOpen);
  connect(destinationOpen, &QToolButton::clicked, this, [this]() {
    openLocationDirectory(QStringLiteral("Destination"), d_->destination->text());
  });
  destinationLayout->addWidget(destinationOpen);
  d_->destination = new QLineEdit(destinationPanel);
  d_->destination->setObjectName(QStringLiteral("destination-edit"));
  d_->destination->setPlaceholderText(endpointPlaceholder);
  d_->destination->setToolTip(
      endpointHelp + QStringLiteral(" (Shortcut: Ctrl+]) (Esc ends editing)"));
  d_->source->installEventFilter(this);
  d_->destination->installEventFilter(this);
  destinationLayout->addWidget(d_->destination, 1);
  auto* destinationBrowse = new QToolButton(destinationPanel);
  destinationBrowse->setIcon(icons::toolbarIcon(QStringLiteral("folder-add")));
  destinationBrowse->setAccessibleName(
      QStringLiteral("Browse to Destination location"));
  destinationBrowse->setToolTip(
      QStringLiteral("Browse to Destination location"));
  styleTool(destinationBrowse);
  connect(destinationBrowse, &QToolButton::clicked, this, [this]() {
    const QString dir = QFileDialog::getExistingDirectory(this, QStringLiteral("Browse to Destination location"));
    if (!dir.isEmpty()) d_->destination->setText(dir);
  });
  destinationLayout->addWidget(destinationBrowse);

  locations->addWidget(sourcePanel, 40);
  locations->addWidget(filterColumn, 0, Qt::AlignBottom);
  locations->addWidget(destinationPanel, 40);
  rootLayout->addLayout(locations);
  // External open buttons only work for local endpoints; qpy disables them
  // for SSH operands instead of opening a bogus local path.
  const auto updateOpenStates = [this]() {
    const auto local = [](const QString& text) {
      if (text.trimmed().isEmpty()) return false;
      return core::parseEndpoint(text).kind == core::EndpointKind::Local;
    };
    d_->sourceOpen->setEnabled(local(d_->source->text()));
    d_->destinationOpen->setEnabled(local(d_->destination->text()));
  };
  connect(d_->source, &QLineEdit::textChanged, this,
          [this, updateOpenStates](const QString&) {
            updateOpenStates();
            onLocationChanged();
          });
  connect(d_->destination, &QLineEdit::textChanged, this,
          [this, updateOpenStates](const QString&) {
            updateOpenStates();
            onLocationChanged();
          });
  connect(d_->destination, &QLineEdit::returnPressed, this,
          [this]() { startCompare(); });
  updateOpenStates();

  // Row 3: comparison above, journal + overview below.
  auto* splitter = new QSplitter(Qt::Vertical, root);
  d_->mainSplitter = splitter;
  auto* comparisonStack = new QStackedWidget(splitter);
  d_->comparisonStack = comparisonStack;
  d_->comparison = new ComparisonView(comparisonStack);
  d_->comparison->setFilterBar(d_->filterBar);
  comparisonStack->addWidget(d_->comparison);
  splitter->addWidget(comparisonStack);

  // Journal and overview share a horizontal splitter under the comparison.
  auto* logPanel = new QWidget(splitter);
  d_->logPanel = logPanel;
  auto* logPanelLayout = new QHBoxLayout(logPanel);
  logPanelLayout->setContentsMargins(0, 0, 0, 0);
  logPanelLayout->setSpacing(4);
  auto* logSplitter = new QSplitter(Qt::Horizontal, logPanel);
  d_->logSplitter = logSplitter;
  logSplitter->setChildrenCollapsible(false);
  auto* logColumn = new QWidget(logSplitter);
  auto* logColumnLayout = new QVBoxLayout(logColumn);
  logColumnLayout->setContentsMargins(0, 0, 0, 0);
  logColumnLayout->setSpacing(2);

  d_->journal = new QPlainTextEdit(logColumn);
  d_->journal->setReadOnly(true);
  d_->journal->setMaximumBlockCount(5000);
  d_->journal->setLineWrapMode(QPlainTextEdit::WidgetWidth);
  // A compact header above the journal: the profile state plus navigation
  // buttons. Operation lines are the "$ " command entries.
  const int headerHeight = qMax(18, fontMetrics().height() + 4);
  auto* journalHeaderBar = new QWidget(logColumn);
  journalHeaderBar->setObjectName(QStringLiteral("journal-header-bar"));
  journalHeaderBar->setFixedHeight(headerHeight);
  journalHeaderBar->setStyleSheet(QStringLiteral(
      "QWidget#journal-header-bar { background: palette(button); "
      "border-bottom: 1px solid palette(mid); }"));
  auto* journalHeaderLayout = new QHBoxLayout(journalHeaderBar);
  journalHeaderLayout->setContentsMargins(4, 0, 2, 0);
  journalHeaderLayout->setSpacing(1);
  d_->journalHeader = new QLabel(journalHeaderBar);
  d_->journalHeader->setObjectName(QStringLiteral("journal-header"));
  d_->journalHeader->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
  d_->journalHeader->setStyleSheet(QStringLiteral(
      "QLabel { background: transparent; color: palette(text); "
      "border: none; padding: 0; }"));
  d_->journalHeader->setText(QStringLiteral("Journal of profile: none"));
  journalHeaderLayout->addWidget(d_->journalHeader, 1);
  const auto addJournalButton =
      [&](const QString& name, const QString& tip,
          QStyle::StandardPixmap icon, auto slot) {
        auto* button = new QToolButton(journalHeaderBar);
        button->setObjectName(name);
        button->setAccessibleName(tip);
        button->setToolTip(tip);
        button->setAutoRaise(true);
        button->setIcon(style()->standardIcon(icon));
        button->setIconSize(QSize(14, 14));
        button->setFixedSize(headerHeight, headerHeight);
        connect(button, &QToolButton::clicked, this, slot);
        journalHeaderLayout->addWidget(button);
      };
  addJournalButton(QStringLiteral("journal-start"),
                   QStringLiteral("Jump to the beginning of the journal"),
                   QStyle::SP_MediaSkipBackward,
                   [this]() { jumpJournalToStart(); });
  addJournalButton(QStringLiteral("journal-prev-operation"),
                   QStringLiteral("Jump to the previous operation"),
                   QStyle::SP_ArrowUp,
                   [this]() { jumpJournalToOperation(-1); });
  addJournalButton(QStringLiteral("journal-next-operation"),
                   QStringLiteral("Jump to the next operation"),
                   QStyle::SP_ArrowDown,
                   [this]() { jumpJournalToOperation(1); });
  addJournalButton(QStringLiteral("journal-end"),
                   QStringLiteral("Jump to the end of the journal"),
                   QStyle::SP_MediaSkipForward,
                   [this]() { jumpJournalToEnd(); });
  logColumnLayout->addWidget(journalHeaderBar);
  logColumnLayout->addWidget(d_->journal, 1);
  logSplitter->addWidget(logColumn);
  d_->overview = new OverviewPane(logSplitter);
  d_->overview->explicitDecisionLookup = [this](const QString& path) {
    return d_->comparison->decisions().explicitDecision(path);
  };
  d_->overview->decidableLookup = [this](const QString& path) {
    const auto& store = d_->comparison->store();
    const auto found = store.path_to_id.find(path.toStdString());
    return found != store.path_to_id.end() && store.decidable(found->second);
  };
  d_->overview->canUndoLookup = [this]() {
    return d_->undoAction != nullptr && d_->undoAction->isEnabled();
  };
  d_->overview->paneLocalLookup = [this](int pane) {
    const core::Endpoint& endpoint =
        pane == 2 ? d_->profile.destination : d_->profile.source;
    return endpoint.kind == core::EndpointKind::Local;
  };
  d_->overview->externalToolsLookup = [this]() { return d_->externalTools; };
  connect(d_->overview, &OverviewPane::folderActivated, this,
          [this](const QString& path) {
            d_->comparison->activatePath(path);
          });
  connect(d_->overview, &OverviewPane::excludeRequested, this,
          [this](const QString& path) {
            d_->comparison->applyDecision(
                path, static_cast<int>(core::Decision::Exclude));
          });
  connect(d_->overview, &OverviewPane::undoRequested, this,
          [this]() { d_->comparison->undoDecision(); });
  connect(d_->overview, &OverviewPane::resetDecisionRequested, this,
          [this](const QString& path) {
            d_->comparison->resetDecision(path);
          });
  connect(d_->overview, &OverviewPane::filterRequested, this,
          [this](const QString& pattern, const QString& path) {
            addFilterPattern(pattern, path);
          });
  connect(d_->overview, &OverviewPane::deleteFilterRequested, this,
          [this](const QString& pattern, const QString& path) {
            addFilterPattern(pattern, path);
          });
  connect(d_->overview, &OverviewPane::deleteRequested, this,
          [this](const QString& path) { d_->comparison->markDelete(path); });
  connect(d_->overview, &OverviewPane::diffRequested, this,
          [this](const QString& path) { openDiff(path); });
  connect(d_->overview, &OverviewPane::toolRequested, this,
          &MainWindow::runExternalTool);
  connect(d_->overview, &OverviewPane::openDirectoryRequested, this,
          [this](int pane, const QString& path) {
    const QString root = pane == 2 ? d_->profile.destination.path
                                   : d_->profile.source.path;
    QDesktopServices::openUrl(
        QUrl::fromLocalFile(QDir(root).filePath(path)));
  });
  connect(d_->overview, &OverviewPane::useAsLocationRequested, this,
          &MainWindow::useAsLocation);
  logSplitter->setStretchFactor(0, 1);
  logSplitter->setStretchFactor(1, 0);
  // The overview no longer needs room for a summary label, so it starts
  // narrower and the journal gets the larger share by default.
  logSplitter->setSizes({800, 460});
  logPanelLayout->addWidget(logSplitter);
  splitter->addWidget(logPanel);
  splitter->setSizes({500, 280});
  rootLayout->addWidget(splitter, 1);

  // Status bar, mirroring qpy: a "State:" label and a frameless read-only
  // field whose colour follows the severity of the last state.
  d_->stateLabel = new QLabel(QStringLiteral("State:"), this);
  d_->status = new QLineEdit(this);
  d_->status->setObjectName(QStringLiteral("status-label"));
  d_->status->setReadOnly(true);
  d_->status->setFrame(false);
  d_->status->setCursorPosition(0);
  d_->status->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
  statusBar()->setSizeGripEnabled(false);
  statusBar()->addWidget(d_->stateLabel);
  statusBar()->addWidget(d_->status, 1);
  d_->progress = new QProgressBar(statusBar());
  d_->progress->setRange(0, 100);
  d_->progress->setValue(0);
  d_->progress->setFormat(QStringLiteral("%p%"));
  d_->progress->setFixedWidth(qMax(80, width() * 15 / 100));
  d_->progress->hide();
  statusBar()->addPermanentWidget(d_->progress);

  // One QProcess per rsync operation keeps the finished/error handlers separate.
  d_->compareProcess = new QProcess(this);
  d_->operationProcess = new QProcess(this);
  d_->inventoryProcess = new QProcess(this);
  d_->destinationInventoryProcess = new QProcess(this);
  d_->compare->setAttribute(Qt::WA_Hover, true);
  d_->compare->installEventFilter(this);
  connect(d_->compare, &QAbstractButton::clicked, this, &MainWindow::startCompare);
  connect(d_->sync, &QAbstractButton::clicked, this, &MainWindow::synchronize);
  connect(d_->cancel, &QAbstractButton::clicked, this, &MainWindow::cancelOperation);
  d_->searchTimer = new QTimer(this);
  d_->searchTimer->setSingleShot(true);
  d_->searchTimer->setInterval(250);
  connect(d_->searchTimer, &QTimer::timeout, this, [this]() {
    refreshSearchMatches();
    const bool hasMatches = logDocked()
        ? d_->embeddedLogWindow->dockedSearchCount() > 0
        : !d_->searchMatches.isEmpty();
    if (hasMatches) stepSearch(1);
  });
  d_->settingsTimer = new QTimer(this);
  d_->settingsTimer->setSingleShot(true);
  d_->settingsTimer->setInterval(1000);
  connect(d_->settingsTimer, &QTimer::timeout, this, &MainWindow::flushSettings);

  connect(d_->preserve, &QAbstractButton::clicked, this, [this]() {
    queueSetting(QStringLiteral("decisions/preserve"), d_->preserve->isChecked());
    updateStateIcons();
  });
  connect(d_->filterBar, &ActionFilterBar::unchangedToggled, this,
          [this](bool enabled) {
            if (enabled && !d_->unchangedLoaded &&
                d_->inventoryProcess->state() == QProcess::NotRunning) {
              startInventory();
            }
          });
  connect(d_->filterBar, &ActionFilterBar::undoRequested, this,
          [this]() { d_->comparison->undoDecision(); });
  connect(d_->filterBar, &ActionFilterBar::resetExclusionsRequested, this,
          [this]() { d_->comparison->resetExclusions(); });
  connect(d_->comparison, &ComparisonView::undoAvailable, d_->filterBar,
          &ActionFilterBar::setUndoEnabled);
  connect(d_->comparison, &ComparisonView::undoAvailable, d_->undoAction,
          &QAction::setEnabled);
  connect(d_->comparison, &ComparisonView::redoAvailable, d_->redoAction,
          &QAction::setEnabled);
  connect(d_->compareProcess, &QProcess::finished, this, &MainWindow::onCompareFinished);
  connect(d_->compareProcess, &QProcess::errorOccurred, this, &MainWindow::onCompareError);
  connect(d_->operationProcess, &QProcess::finished, this, &MainWindow::onOperationFinished);
  connect(d_->operationProcess, &QProcess::errorOccurred, this, &MainWindow::onOperationError);
  connect(d_->inventoryProcess, &QProcess::finished, this, &MainWindow::onInventoryFinished);
  connect(d_->destinationInventoryProcess, &QProcess::finished, this,
          &MainWindow::onDestinationInventoryFinished);
  // Listings stream into a buffer with a live object count in the status
  // bar; raw lines go to the rsync log like every other rsync run.
  d_->stdoutHandlers.insert(d_->destinationInventoryProcess, [this]() {
            QProcess* process = d_->destinationInventoryProcess;
            const QByteArray chunk = readStdout(process);
            if (!chunk.isEmpty() && d_->metadataWatchdog->isActive()) {
              d_->metadataWatchdog->start();
            }
            recordRsyncOutput(process, chunk);
            reportListingProgress(
                process, chunk,
                d_->destinationInventoryForUnchanged
                    ? QStringLiteral("Gathering unchanged items (Destination): %1 objects...")
                    : QStringLiteral("Gathering destination metadata: %1 objects..."));
          });
  d_->stdoutHandlers.insert(d_->inventoryProcess, [this]() {
    QProcess* process = d_->inventoryProcess;
    const QByteArray chunk = readStdout(process);
    recordRsyncOutput(process, chunk);
    reportListingProgress(process, chunk,
                          QStringLiteral("Gathering unchanged items (Source): %1 objects..."));
  });
  for (QProcess* listing : {d_->destinationInventoryProcess, d_->inventoryProcess}) {
    connect(listing, &QProcess::readyReadStandardError, this, [this, listing]() {
      recordRsyncOutput(listing, listing->readAllStandardError());
    });
  }
  // A listing that cannot start emits no finished(); complete without it.
  connect(d_->destinationInventoryProcess, &QProcess::errorOccurred, this,
          [this](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart) {
              onDestinationInventoryFinished(-1, QProcess::CrashExit);
            }
          });

  // Compare stdout: count itemized records here; parse them in onCompareFinished().
  d_->stdoutHandlers.insert(d_->compareProcess, [this]() {
    const QByteArray chunk = readStdout(d_->compareProcess);
    if (chunk.isEmpty()) return;
    d_->compareBytes += chunk;
    recordRsyncOutput(d_->compareProcess, chunk);
    countCompareRecords();
  });
  // Rsync writes itemized records, progress and the statistics block to the
  // same stream. Keep every line for the verification diff, but only progress
  // (as a bar/label) and the summary reach the journal.
  const auto readOperationOutput = [this](QProcess* process) {
    const QByteArray outputBytes = readStdout(process);
    const QByteArray errorBytes = process->readAllStandardError();
    d_->operationStdout += outputBytes;
    recordRsyncOutput(process, outputBytes);
    recordRsyncOutput(process, errorBytes);
    const QString errorText = core::cleanQtNoise(QString::fromLocal8Bit(errorBytes));
    d_->operationStderr += errorText;
    // Complete stdout lines only, so a record split across two reads is
    // never mistaken for a summary line. Decoding here is display-only; the
    // verification parse uses operationStdout.
    d_->operationLineBuffer += QString::fromLocal8Bit(outputBytes);
    QStringList lines = d_->operationLineBuffer.split(
        QRegularExpression(QStringLiteral("[\r\n]")));
    d_->operationLineBuffer = lines.takeLast();
    lines += errorText.split(QRegularExpression(QStringLiteral("[\r\n]+")));
    // Collect the live lines first and flush them as one batch below: a
    // per-line window insert on a big sync starved the GUI thread (and with
    // it the progress bar and Cancel).
    QStringList liveLines;
    for (const QString& line : std::as_const(lines)) {
      const QString clean = line.trimmed();
      if (clean.isEmpty()) continue;
      liveLines.append(clean);
      if (const auto progress = core::parseSyncProgress(clean)) {
        d_->progress->setValue(progress->percent);
        const bool changed = progress->percent != d_->lastSyncPercent;
        const bool timeReady = d_->syncProgressClock.elapsed() >= 250;
        if (d_->syncing && (changed || timeReady)) {
          d_->lastSyncPercent = progress->percent;
          d_->syncProgressClock.restart();
          setProgressStatus(
              QStringLiteral("Synchronizing... %1% (%2 transferred, %3 remaining)")
                  .arg(progress->percent)
                  .arg(progress->filesCompleted)
                  .arg(progress->filesRemaining));
        }
        continue;
      }
      // Itemized records are raw output (rsync log only). Checking them
      // as summary lines journaled, in red, every record whose name
      // contains "error", "failed" or "warning".
      if (core::looksLikeItemizedRecord(clean)) {
        if (d_->verifying) {
          ++d_->verifyItemsFound;
          if (d_->syncProgressClock.elapsed() >= 250) {
            d_->syncProgressClock.restart();
            setProgressStatus(QStringLiteral("Verifying... %1 item(s) checked")
                                  .arg(QLocale().toString(d_->verifyItemsFound)));
          }
        }
        continue;
      }
      if (d_->syncing || d_->syncDryRun) {
        if (const auto basis = core::parseTreeBasisLine(clean)) {
          recordTreeBasis(*basis);
          continue;
        }
      }
      if (core::isRsyncSummaryLine(clean)) appendJournalLine(clean);
    }
    appendLiveOutputLines(liveLines);
  };
  d_->stdoutHandlers.insert(d_->operationProcess, [this, readOperationOutput]() {
    readOperationOutput(d_->operationProcess);
  });
  // stdout arrives through the spool timer (or the pipe when a spool file
  // could not be created); stderr stays a pipe.
  for (auto it = d_->stdoutHandlers.cbegin(); it != d_->stdoutHandlers.cend(); ++it) {
    connect(it.key(), &QProcess::readyReadStandardOutput, this, it.value());
  }
  d_->metadataWatchdog = new QTimer(this);
  d_->metadataWatchdog->setObjectName(QStringLiteral("metadata-watchdog"));
  d_->metadataWatchdog->setSingleShot(true);
  d_->metadataWatchdog->setInterval(60000);
  connect(d_->metadataWatchdog, &QTimer::timeout, this, [this]() {
    if (!d_->comparisonAwaitingMetadata ||
        d_->destinationInventoryProcess->state() == QProcess::NotRunning) {
      return;
    }
    d_->metadataTimedOut = true;
    d_->destinationInventoryProcess->kill();
  });
  d_->spoolTimer = new QTimer(this);
  d_->spoolTimer->setInterval(100);
  connect(d_->spoolTimer, &QTimer::timeout, this, [this]() {
    bool running = false;
    for (auto& [process, spool] : d_->spools) {
      if (!spool.active()) continue;
      if (process->state() != QProcess::NotRunning) running = true;
      const auto handler = d_->stdoutHandlers.constFind(process);
      if (handler != d_->stdoutHandlers.cend()) (*handler)();
    }
    if (!running) d_->spoolTimer->stop();
  });
  connect(d_->operationProcess, &QProcess::readyReadStandardError, this,
          [this, readOperationOutput]() {
            readOperationOutput(d_->operationProcess);
          });
  // QAction shortcuts in the menu bar are not delivered on this KDE setup
  // (the menu is exported to the global menu). Window-level QShortcuts
  // below carry the keys. The actions keep their shortcuts so the menus show
  // them, but only inside the menu itself; clearing them, as before, also
  // removed every shortcut hint from the menus.
  for (QAction* top : menuBar()->actions()) {
    QMenu* submenu = top->menu();
    if (!submenu) continue;
    for (QAction* action : submenu->actions()) {
      action->setShortcutContext(Qt::WidgetShortcut);
    }
  }

  // Window shortcuts: F1-F12 actions plus Ctrl focus and layout keys.
  const auto addKey = [this](const QKeySequence& sequence, auto slot) {
    auto* shortcut = new QShortcut(sequence, this);
    connect(shortcut, &QShortcut::activated, this, slot);
  };
  addKey(QKeySequence(Qt::Key_F1), showHowTo);
  addKey(QKeySequence(Qt::Key_F2), [this]() { d_->filtersButton->click(); });
  addKey(QKeySequence(Qt::Key_F3), [this]() { d_->profileButton->showMenu(); });
  addKey(QKeySequence(Qt::Key_F4), &MainWindow::editProfile);
  addKey(QKeySequence(Qt::Key_F5), &MainWindow::startCompare);
  addKey(QKeySequence(Qt::Key_F6), [this]() { d_->layoutButton->showMenu(); });
  addKey(QKeySequence(Qt::Key_F7), [this]() { d_->logButton->showMenu(); });
  addKey(QKeySequence(Qt::Key_F8), &MainWindow::synchronize);
  addKey(QKeySequence(Qt::Key_F10), &MainWindow::cancelOperation);
  addKey(QKeySequence(Qt::Key_F11), [this]() {
    d_->pauseButton->toggle();
  });
  addKey(QKeySequence(Qt::Key_F12), [this]() {
    d_->mode->setCurrentIndex((d_->mode->currentIndex() + 1) %
                              d_->mode->count());
  });

  const auto cycleLayout = [this](int direction) {
    const QStringList modes{QStringLiteral("normal"), QStringLiteral("focus"),
                            QStringLiteral("wide")};
    const int index = modes.indexOf(d_->layoutMode);
    const int next = (index + direction + modes.size()) % modes.size();
    applyLayoutMode(modes.at(next));
  };
  const auto addPaneKey = [this](const QKeySequence& sequence, auto focus) {
    auto* shortcut = new QShortcut(sequence, this);
    shortcut->setContext(Qt::ApplicationShortcut);
    connect(shortcut, &QShortcut::activated, this, [focus]() { focus(); });
  };
  addPaneKey(QKeySequence(QStringLiteral("Ctrl+S")),
             [this]() { d_->comparison->focusPane(0); });
  addPaneKey(QKeySequence(QStringLiteral("Ctrl+D")),
             [this]() { d_->comparison->focusPane(2); });
  addPaneKey(QKeySequence(QStringLiteral("Ctrl+N")),
             [this]() { d_->comparison->focusPane(1); });
  addPaneKey(QKeySequence(QStringLiteral("Ctrl+[")), [this]() {
    d_->source->setFocus(Qt::ShortcutFocusReason);
  });
  addPaneKey(QKeySequence(QStringLiteral("Ctrl+]")), [this]() {
    d_->destination->setFocus(Qt::ShortcutFocusReason);
  });
  addPaneKey(QKeySequence(QStringLiteral("Ctrl+W")), [this]() {
    auto* tree = d_->overview->findChild<QTreeView*>();
    if (tree != nullptr) tree->setFocus(Qt::ShortcutFocusReason);
  });
  addKey(QKeySequence(QStringLiteral("Ctrl+Tab")),
         [cycleLayout]() { cycleLayout(1); });
  addKey(QKeySequence(QStringLiteral("Ctrl+Shift+Tab")),
         [cycleLayout]() { cycleLayout(-1); });
  addKey(QKeySequence::Undo, [this]() {
    d_->comparison->undoDecision();
  });
  addKey(QKeySequence(QStringLiteral("Ctrl+Shift+Z")), [this]() {
    d_->comparison->redoDecision();
  });
  addKey(QKeySequence::Find, [this]() {
    rememberSearchOrigin();
    d_->search->setFocus(Qt::ShortcutFocusReason);
    d_->search->selectAll();
  });
  addKey(QKeySequence(QStringLiteral("Ctrl+G")), &MainWindow::findNext);
  addKey(QKeySequence(QStringLiteral("Ctrl+Shift+G")),
         &MainWindow::findPrevious);
  addKey(QKeySequence(QStringLiteral("Ctrl+,")), [this]() {
    d_->settingsButton->click();
  });

  // Restore persisted filters, external tools and the last open profile.
  {
    core::storage::Settings settings;
    d_->filterBar->setFilterDirectories(
        settings.value(QStringLiteral("comparison/filter-directories"), false)
            .toBool());
  }
  connect(d_->filterBar, &ActionFilterBar::filterChanged, this, [this]() {
    queueSetting(QStringLiteral("comparison/filter-directories"),
                 d_->filterBar->filterDirectories());
  });
  {
    core::storage::Settings settings;
    d_->filterBar->setOverviewSync(
        settings.value(QStringLiteral("overview/sync-mode"), false).toBool());
    d_->overview->setSyncMode(d_->comparison->store(), d_->filterBar->overviewSync());
  }
  connect(d_->filterBar, &ActionFilterBar::overviewSyncToggled, this, [this](bool sync) {
    queueSetting(QStringLiteral("overview/sync-mode"), sync);
    d_->overview->setSyncMode(d_->comparison->store(), sync);
  });
  d_->externalTools = loadMenuTools();
  d_->comparison->setExternalTools(d_->externalTools);
  applyActionColours();
  applySizeFormat();
  updateConflictUi();
  updateStateIcons();
  const QString startupProfile = startupOptions.profile.trimmed();
  const bool hasDirLocations =
      !startupOptions.source.isEmpty() || !startupOptions.destination.isEmpty();
  const bool hasProfileOverrides =
      hasDirLocations || !startupOptions.backup.isEmpty() ||
      startupOptions.modeSet;
  if (!startupProfile.isEmpty() && hasProfileOverrides) {
    // CLI overrides on --profile work on an isolated temporary copy.
    openStartupTemporaryProfile(startupOptions);
  } else if (!startupProfile.isEmpty()) {
    if (!openProfileArgument(startupProfile) && !startupAborted()) {
      restoreProfile();
    }
  } else if (hasDirLocations) {
    // CLI locations must not be written into a recent profile. Start from a
    // "default" profile (or built-in defaults) in an isolated temp copy.
    openStartupTemporaryProfile(startupOptions);
  } else {
    restoreProfile();
  }
  updateOpenButtonStates();
  restoreWindowState();

  // View signals keep the overview, filters and actions in sync.
  connect(d_->comparison, &ComparisonView::viewChanged, this, [this]() {
    // Filters and folding never change the folders: recount in place.
    d_->overview->rebuildForDecision(d_->comparison->store());
  });
  connect(d_->comparison, &ComparisonView::decisionChanged, this, [this]() {
    d_->verified = false;
    // Signatures are needed only when the plan is executed or shown in the
    // sync dialog. Recomputing them for every decision was the bulk of the
    // cost of excluding a single item on a large comparison.
    // A single decision does not need a full plan: the plan is rebuilt
    // lazily when Sync/Verify actually uses it.
    d_->planDirty = true;
    {
      core::ScopedPerf perf("ui.decision.excludedCount");
      d_->filterBar->setExcludedCount(
          d_->comparison->decisions().excludedPaths().size());
    }
    // qpy skips the full overview rebuild for a single decision and only
    // refreshes the totals; the folder tree is rebuilt on the next full
    // refresh. That keeps exclude/undo interactive on large comparisons.
    {
      core::ScopedPerf perf("ui.decision.overviewUpdate");
      d_->overview->rebuildForDecision(d_->comparison->store());
    }
  });
  connect(d_->comparison, &ComparisonView::filterRequested, this,
          [this](const QString& pattern, const QString& path) {
            addFilterPattern(pattern, path);
          });
  connect(d_->comparison, &ComparisonView::deleteFilterRequested, this,
          [this](const QString& pattern, const QString& path) {
            addFilterPattern(pattern, path);
          });
  connect(d_->comparison, &ComparisonView::deleteRequested, this,
          [this](const QString& path) { d_->comparison->markDelete(path); });
  connect(d_->comparison, &ComparisonView::diffRequested, this,
          [this](const QString& path) { openDiff(path); });
  connect(d_->comparison, &ComparisonView::useAsLocationRequested, this,
          &MainWindow::useAsLocation);
  connect(d_->comparison, &ComparisonView::toolRequested, this,
          &MainWindow::runExternalTool);
  connect(d_->comparison, &ComparisonView::openDirectoryRequested, this,
          [this](int pane, const QString& path) {
    const QString root = pane == 2 ? d_->profile.destination.path
                                   : d_->profile.source.path;
    QDesktopServices::openUrl(
        QUrl::fromLocalFile(QDir(root).filePath(path)));
  });
  connect(d_->comparison, &ComparisonView::openFileRequested, this,
          [this](int pane, const QString& path) {
    const QString root = pane == 2 ? d_->profile.destination.path
                                   : d_->profile.source.path;
    QDesktopServices::openUrl(
        QUrl::fromLocalFile(QDir(root).filePath(path)));
  });
  connect(d_->comparison, &ComparisonView::openFileInDirectoryRequested, this,
          [this](int pane, const QString& path) {
    const QString root = pane == 2 ? d_->profile.destination.path
                                   : d_->profile.source.path;
    revealFileInFileManager(QDir(root).filePath(path));
  });
}

MainWindow::~MainWindow() {
  core::setPerfSink({});
  discardTempProfile();
  closeSessionLog();
  if (!d_->tempRoot.isEmpty()) QDir(d_->tempRoot).removeRecursively();
  delete d_;
}

void MainWindow::applyStartupOptions(const app::StartupOptions& options) {
  // --debug wins over the setting for this launch; a plain launch restores
  // the setting's value (for example when options are applied again).
  // --no-log-file turns off both persistent logs without writing settings.
  d_->debugForLaunch = options.debug;
  d_->noLogFileForLaunch = options.noLogFile;
  refreshDiagnosticsSettings();
  if (options.noLogFile) closeSessionLog();
  // Empty options mean no --dir-pair was given; keep the profile's endpoints.
  if (!options.source.isEmpty()) {
    d_->source->setText(withTrailingSlash(options.source));
  }
  if (!options.destination.isEmpty()) {
    d_->destination->setText(withTrailingSlash(options.destination));
  }
  // Startup options override the restored profile only when given. The
  // backup directory used to be assigned unconditionally, so every launch
  // without --backup cleared the profile's backup directory (and a later
  // Save wrote the empty value back).
  if (!options.backup.trimmed().isEmpty()) {
    d_->profile.backup.directory = options.backup;
    d_->profile.backup.enabledFlag = true;
  }
  // CLI wins over the setting read in the constructor; an empty value means
  // the option was not given.
  if (!options.rsyncPath.isEmpty()) {
    d_->rsyncProgram = options.rsyncPath;
    resetFuzzyTreeState();
  }
  reportRsyncProgram();
  // "update" is the default value, so it overrides only when given; any
  // other mode was given explicitly.
  if (options.modeSet || options.mode != QLatin1String("update")) {
    if (options.mode == QLatin1String("mirror")) {
      d_->profile.transfer.mode = core::SyncMode::Mirror;
    } else if (options.mode == QLatin1String("new-only")) {
      d_->profile.transfer.mode = core::SyncMode::NewOnly;
    } else {
      d_->profile.transfer.mode = core::SyncMode::Update;
    }
  }
  syncProfileControls();
  if (options.compare &&
      ((!options.source.isEmpty() && !options.destination.isEmpty()) ||
       !options.profile.isEmpty())) {
    startCompare();
    return;
  }
  // Remembered locations can disappear between sessions (an unmounted
  // drive); say so at startup instead of at the first Compare.
  if (!d_->source->text().trimmed().isEmpty() &&
      !d_->destination->text().trimmed().isEmpty() &&
      core::endpointParseError(d_->source->text()).isEmpty() &&
      core::endpointParseError(d_->destination->text()).isEmpty()) {
    core::SyncProfile shown = d_->profile;
    shown.source = core::parseEndpoint(d_->source->text());
    shown.destination = core::parseEndpoint(d_->destination->text());
    const QStringList missing = missingLocalDirectories(shown);
    if (!missing.isEmpty()) {
      setStatus(QStringLiteral("Missing: ") + missing.join(QLatin1Char(' ')));
    }
  }
  if (d_->tempProfile && !options.compare) {
    setStatus(QStringLiteral("Command-line locations loaded into %1. Click "
                             "Compare to continue.")
                  .arg(QFileInfo(d_->profilePath).fileName()));
  }
}

QStringList MainWindow::missingLocalDirectories(const core::SyncProfile& profile) {
  QStringList missing;
  const QPair<QString, const core::Endpoint*> endpoints[] = {
      {QStringLiteral("Source"), &profile.source},
      {QStringLiteral("Destination"), &profile.destination}};
  for (const auto& [title, endpoint] : endpoints) {
    if (endpoint->kind != core::EndpointKind::Local) continue;
    QString path = endpoint->path;
    if (path.startsWith(QLatin1String("~/"))) path = QDir::homePath() + path.mid(1);
    // Without the trailing slash, so a file in place of the folder reads
    // as "not a directory" rather than as missing.
    path = QDir::cleanPath(path);
    const QFileInfo info(path);
    if (!info.exists()) {
      missing.append(QStringLiteral("%1: %2 does not exist.").arg(title, path));
    } else if (!info.isDir()) {
      missing.append(QStringLiteral("%1: %2 is not a directory.").arg(title, path));
    }
  }
  return missing;
}

void MainWindow::warnMissingLocalDirectories(const QStringList& missing,
                                             const QString& action) {
  const QString detail = missing.join(QLatin1Char('\n'));
  setStatus(QStringLiteral("%1 cancelled: %2")
                .arg(action, missing.join(QLatin1Char(' '))));
  QMessageBox::warning(
      this, QStringLiteral("Location not found"),
      detail + QStringLiteral("\n\nCreate the directory or choose another location."));
}

void MainWindow::openLocationDirectory(const QString& title, const QString& text) {
  const QString parseError = core::endpointParseError(text);
  if (!parseError.isEmpty()) {
    setStatus(parseError);
    return;
  }
  const core::Endpoint endpoint = core::parseEndpoint(text);
  if (endpoint.kind != core::EndpointKind::Local) {
    setStatus(QStringLiteral(
                  "The %1 directory is remote and cannot be opened locally.")
                  .arg(title));
    return;
  }
  QString path = endpoint.path;
  if (path.startsWith(QLatin1String("~/"))) path = QDir::homePath() + path.mid(1);
  path = QDir::cleanPath(path);
  if (!QFileInfo::exists(path)) {
    setStatus(QStringLiteral("%1 directory does not exist: %2").arg(title, path));
    QMessageBox::warning(this, QStringLiteral("Location not found"),
                         QStringLiteral("%1 directory does not exist:\n%2")
                             .arg(title, path));
    return;
  }
  QDesktopServices::openUrl(QUrl::fromLocalFile(path));
}

QString MainWindow::sessionLogTimestamp() {
  // ISO 8601 local time with milliseconds and the UTC offset, as in qpy.
  const QDateTime now = QDateTime::currentDateTime();
  return now.toTimeZone(QTimeZone(now.offsetFromUtc())).toString(Qt::ISODateWithMs);
}

void MainWindow::appendJournalLine(const QString& rawLine) {
  appendJournalLineStyled(rawLine, false);
}

void MainWindow::appendAttentionJournalLine(const QString& line) {
  appendJournalLineStyled(line, true);
}

void MainWindow::appendJournalLineStyled(const QString& rawLine, bool attention) {
  // The preview is transient: any real journal entry replaces it.
  clearCommandPreview();
  QElapsedTimer writeClock;
  writeClock.start();
  static const QRegularExpression timestampPrefix(
      QStringLiteral("^\\d{2}:\\d{2}:\\d{2}\\s"));
  // Journal timestamps are rounded to whole seconds; the session log keeps
  // the full date and milliseconds.
  const auto stamp = [] {
    return QTime::currentTime().toString(QStringLiteral("HH:mm:ss"));
  };
  const QString line = timestampPrefix.match(rawLine).hasMatch()
                           ? rawLine
                           : stamp() + QLatin1Char(' ') + rawLine;
  const bool hadStamp = timestampPrefix.match(rawLine).hasMatch();
  const QString content =
      hadStamp ? rawLine.mid(rawLine.indexOf(QLatin1Char(' ')) + 1) : rawLine;
  QTextCharFormat format = logLineFormat(
      content, d_->journal->palette(), d_->actionColours);
  if (attention) {
    const QColor base = d_->journal->palette().color(QPalette::Base);
    const bool dark =
        (base.red() * 299 + base.green() * 587 + base.blue() * 114) / 255 < 128;
    format.setForeground(QColor(dark ? QStringLiteral("#FACC15")
                                     : QStringLiteral("#A16207")));
    format.setFontWeight(QFont::Bold);
  }
  QTextDocument* document = d_->journal->document();
  auto* scroll = d_->journal->verticalScrollBar();
  const int scrollValue = scroll != nullptr ? scroll->value() : 0;
  // Follow new output only when the view is already at the bottom and the
  // cursor is on the last block. Otherwise a user who jumped to an earlier
  // operation would be pulled back to the end, making "next operation" look
  // like a no-op while output is still arriving.
  const bool follow =
      (scroll == nullptr || scroll->value() >= scroll->maximum() - 1) &&
      d_->journal->textCursor().blockNumber() >= document->blockCount() - 1;
  QTextCursor cursor(document);
  cursor.movePosition(QTextCursor::End);
  if (!document->isEmpty()) cursor.insertBlock();
  // Slightly fade the timestamp against the journal background; the message
  // keeps the shared log-line colouring.
  const QColor textColour = d_->journal->palette().color(QPalette::Text);
  const QColor baseColour = d_->journal->palette().color(QPalette::Base);
  const QColor faded((textColour.red() * 3 + baseColour.red()) / 4,
                     (textColour.green() * 3 + baseColour.green()) / 4,
                     (textColour.blue() * 3 + baseColour.blue()) / 4);
  QTextCharFormat stampFormat;
  stampFormat.setForeground(faded);
  const int split = line.indexOf(QLatin1Char(' '));
  if (split > 0) {
    cursor.insertText(line.left(split + 1), stampFormat);
    cursor.insertText(line.mid(split + 1), format);
  } else {
    cursor.insertText(line, format);
  }
  if (follow) {
    d_->journal->setTextCursor(cursor);
    d_->journal->ensureCursorVisible();
    QTimer::singleShot(0, d_->journal, [journal = d_->journal]() {
      auto* bar = journal->verticalScrollBar();
      if (bar != nullptr) bar->setValue(bar->maximum());
    });
  } else if (scroll != nullptr) {
    scroll->setValue(scrollValue);
  }
  if (d_->logFile != nullptr && d_->logFile->isOpen()) {
    // The session log outlives the session: each line gets the full local
    // date and time with its UTC offset, not the journal's short stamp.
    const QString text = timestampPrefix.match(rawLine).hasMatch()
                             ? rawLine.section(QLatin1Char(' '), 1)
                             : rawLine;
    d_->logFile->write(
        (sessionLogTimestamp() + QLatin1Char(' ') + text + QLatin1Char('\n')).toUtf8());
    d_->logFile->flush();
    checkLogSizes();
  }
  d_->journalWriteNs += writeClock.nsecsElapsed();
}

void MainWindow::scrollJournalCursorToTop(const QTextCursor& cursor) {
  if (d_->journal == nullptr) return;
  auto* bar = d_->journal->verticalScrollBar();
  if (bar == nullptr) return;
  // Center the target first, then move up by half a viewport. This works
  // with wrapped lines without depending on the scrollbar's block/line unit.
  // Near the end the bar clamps to its maximum.
  bar->setValue(cursor.block().firstLineNumber());
}

void MainWindow::jumpJournalToStart() {
  if (d_->journal == nullptr) return;
  QTextCursor cursor = d_->journal->textCursor();
  cursor.movePosition(QTextCursor::Start);
  d_->journal->setTextCursor(cursor);
  if (auto* bar = d_->journal->verticalScrollBar(); bar != nullptr) {
    bar->setValue(bar->minimum());
  }
}

void MainWindow::jumpJournalToEnd() {
  if (d_->journal == nullptr) return;
  QTextCursor cursor = d_->journal->textCursor();
  cursor.movePosition(QTextCursor::End);
  d_->journal->setTextCursor(cursor);
  if (auto* bar = d_->journal->verticalScrollBar(); bar != nullptr) {
    bar->setValue(bar->maximum());
  }
}

void MainWindow::jumpJournalToOperation(int direction) {
  if (d_->journal == nullptr || direction == 0) return;
  const QTextDocument* document = d_->journal->document();
  static const QRegularExpression operationStart(
      QStringLiteral("^(?:\\d{2}:\\d{2}:\\d{2}\\s+)?\\$ "));
  const auto isOperation = [](const QString& text) {
    return operationStart.match(text).hasMatch();
  };
  const int current = d_->journal->textCursor().blockNumber();
  int target = -1;
  if (direction < 0) {
    for (int row = current - 1; row >= 0; --row) {
      if (isOperation(document->findBlockByNumber(row).text())) {
        target = row;
        break;
      }
    }
  } else {
    for (int row = current + 1; row < document->blockCount(); ++row) {
      if (isOperation(document->findBlockByNumber(row).text())) {
        target = row;
        break;
      }
    }
  }
  if (target < 0) return;
  const QTextBlock block = document->findBlockByNumber(target);
  QTextCursor cursor(block);
  cursor.movePosition(QTextCursor::StartOfBlock);
  d_->journal->setTextCursor(cursor);
  scrollJournalCursorToTop(cursor);
}

void MainWindow::setCommandPreview(const core::ProcessSpec& spec) {
  d_->compareSpec = spec;
  clearCommandPreview();
}

void MainWindow::clearCommandPreview() {
  if (d_->journal == nullptr) return;
  QTextDocument* document = d_->journal->document();
  // Remove every marked preview block so repeated hovers can never leave more
  // than one command in the journal.
  QTextBlock block = document->begin();
  while (block.isValid()) {
    QTextBlock next = block.next();
    if (dynamic_cast<PreviewBlockData*>(block.userData()) != nullptr) {
      QTextCursor cursor(document);
      const int end = next.isValid() ? next.position() : document->characterCount() - 1;
      cursor.setPosition(block.position());
      cursor.setPosition(end, QTextCursor::KeepAnchor);
      cursor.removeSelectedText();
    }
    block = next;
  }
}

void MainWindow::showCommandPreview() {
  if (!d_->previewRequested || d_->operationActive) return;
  core::ProcessSpec spec = d_->compareSpec;
  if (spec.program.isEmpty()) {
    spec = core::buildCompareSpec(d_->profile, {}, d_->rsyncProgram);
  }
  if (spec.program.isEmpty()) return;
  clearCommandPreview();
  QTextDocument* document = d_->journal->document();
  QTextCursor cursor(document);
  cursor.movePosition(QTextCursor::End);
  // Do not add a blank line when the cleared preview left an empty document.
  if (cursor.block().length() > 1) cursor.insertBlock();
  QTextCharFormat format;
  const QColor text = d_->journal->palette().color(QPalette::Text);
  const QColor base = d_->journal->palette().color(QPalette::Base);
  format.setForeground(QColor::fromRgb((text.red() + base.red()) / 2,
                                       (text.green() + base.green()) / 2,
                                       (text.blue() + base.blue()) / 2));
  format.setFontItalic(true);
  const QString marker = QStringLiteral("compare rsync preview: ");
  cursor.insertText(marker + QStringLiteral("$ ") +
                        spec.shellCommand(),
                    format);
  cursor.block().setUserData(new PreviewBlockData);
  d_->journal->setTextCursor(cursor);
  d_->journal->ensureCursorVisible();
  QTimer::singleShot(0, d_->journal, [journal = d_->journal]() {
    auto* bar = journal->verticalScrollBar();
    if (bar != nullptr) bar->setValue(bar->maximum());
  });
}

bool MainWindow::eventFilter(QObject* watched, QEvent* event) {
  if (event->type() == QEvent::KeyPress) {
    auto* key = static_cast<QKeyEvent*>(event);
    if (watched == d_->search && key->key() == Qt::Key_Escape) {
      d_->search->clear();
      d_->searchTimer->stop();
      d_->searchMatches.clear();
      d_->searchPosition = -1;
      refreshSearchMatches();
      restoreSearchFocus();
      return true;
    }
    if ((watched == d_->source || watched == d_->destination) &&
        key->key() == Qt::Key_Escape) {
      // Match qpy: Esc ends editing instead of leaving focus in the field.
      static_cast<QLineEdit*>(watched)->clearFocus();
      return true;
    }
  }
  if (event->type() == QEvent::HoverEnter) {
    if (watched != d_->compare) return QMainWindow::eventFilter(watched, event);
    d_->previewRequested = true;
    showCommandPreview();
  }
  return QMainWindow::eventFilter(watched, event);
}

void MainWindow::setProgressStatus(const QString& text) {
  // Transient progress: shown in the status bar only, never journaled, and
  // without the colour of the previous result.
  d_->status->setStyleSheet(QStringLiteral(
      "background-color: palette(window); border: none; padding: 0px 2px;"));
  d_->status->setText(text);
  d_->status->setToolTip(text);
  d_->status->setCursorPosition(0);
}

bool MainWindow::refuseToStart(const core::ProcessSpec& spec) {
  // Only an invalid rsync program sets an error; remote runs need no helper.
  if (spec.error.isEmpty()) return false;
  setStatus(QStringLiteral("Cannot start rsync: %1").arg(spec.error));
  return true;
}

void MainWindow::setStatus(const QString& text) {
  const QString lower = text.toLower();
  QString colour;
  if (lower.contains(QStringLiteral("failed")) ||
      lower.contains(QStringLiteral("error"))) {
    colour = QStringLiteral("#B91C1C");
  } else if (lower.contains(QStringLiteral("complete")) ||
             lower.contains(QStringLiteral("synchronized")) ||
             lower.contains(QStringLiteral("verified"))) {
    colour = QStringLiteral("#15803D");
  } else if (lower.contains(QStringLiteral("stale")) ||
             lower.contains(QStringLiteral("cancel"))) {
    colour = QStringLiteral("#EA580C");
  }
  d_->status->setStyleSheet(
      QStringLiteral(
          "background-color: palette(window); border: none; padding: 0px 2px;") +
      (colour.isEmpty() ? QString() : QStringLiteral(" color: %1;").arg(colour)));
  d_->status->setToolTip(text);
  d_->status->setText(text);
  d_->status->setCursorPosition(0);
  d_->journalLines.append(text);
  appendJournalLine(text);
}

void MainWindow::startCompare() {
  if (operationBusy()) {
    setStatus(QStringLiteral("Another operation is already running; wait for "
                             "it to finish or cancel it first."));
    return;
  }
  // A cancel that ended an earlier listing must not swallow this result.
  d_->cancelled = false;
  d_->suppressLocationStale = true;
  d_->source->setText(withTrailingSlash(d_->source->text()));
  d_->destination->setText(withTrailingSlash(d_->destination->text()));
  d_->locationBaselineSource = d_->source->text();
  d_->locationBaselineDestination = d_->destination->text();
  d_->suppressLocationStale = false;
  const auto endpointFromField = [](QLineEdit* field,
                                    const core::Endpoint& current) {
    const QString text = field->text();
    // A profile-loaded SSH endpoint must survive as SSH even though the field
    // only shows its operand; only reparse when the user actually edits it.
    if (!text.isEmpty() &&
        (text == current.rsyncOperand() || text == current.path)) {
      return current;
    }
    return core::parseEndpoint(text);
  };
  const QString sourceError = core::endpointParseError(d_->source->text());
  const QString destinationError = core::endpointParseError(d_->destination->text());
  if (!sourceError.isEmpty() || !destinationError.isEmpty()) {
    setStatus(QStringLiteral("Invalid location: %1")
                  .arg(sourceError.isEmpty() ? destinationError : sourceError));
    return;
  }
  d_->profile.source = endpointFromField(d_->source, d_->profile.source);
  d_->profile.destination =
      endpointFromField(d_->destination, d_->profile.destination);
  if (d_->profile.source.path.isEmpty() || d_->profile.destination.path.isEmpty()) {
    setStatus(QStringLiteral("Enter Source and Destination first."));
    return;
  }
  d_->profile.filters = core::filterTextToRules(d_->profile.filterText);
  const QStringList validation = core::validateProfile(d_->profile);
  QStringList problems;
  for (const QString& message : validation) {
    if (message.contains(QStringLiteral(".root")) ||
        message.contains(QStringLiteral("two_remote")) ||
        message.contains(QStringLiteral("remote_operand"))) {
      problems.append(message.section(QLatin1Char(':'), 1).trimmed());
    }
  }
  if (!problems.isEmpty()) {
    setStatus(QStringLiteral("Invalid profile: %1")
                  .arg(problems.join(QStringLiteral("; "))));
    return;
  }
  if (const QStringList missing = missingLocalDirectories(d_->profile);
      !missing.isEmpty()) {
    warnMissingLocalDirectories(missing, QStringLiteral("Comparison"));
    return;
  }
  bool useFuzzyTree = false;
  bool useFuzzyExtended = false;
  bool useFuzzyLink = false;
  resolveFuzzyTree(&useFuzzyTree, &useFuzzyExtended, &useFuzzyLink);
  d_->fuzzyTreeRequested = useFuzzyTree;
  d_->fuzzyTreeExtendedRequested = useFuzzyExtended;
  d_->fuzzyTreeLinkRequested = useFuzzyLink;
  d_->fuzzyTreeRetriedStages.clear();
  const core::ProcessSpec spec = core::buildCompareSpec(
      d_->profile, {}, d_->rsyncProgram, useFuzzyTree, useFuzzyExtended,
      useFuzzyLink);
  if (refuseToStart(spec)) return;
  d_->pendingComparedKey = comparisonKey();
  d_->destinationListingCache.clear();
  setProcessEnvironment(spec, d_->compareProcess);
  setCommandPreview(spec);
  beginRsyncRun(d_->compareProcess, QStringLiteral("dry run"), spec);
  appendJournalLine(QStringLiteral("STATE comparing"));
  d_->journalWriteNs = 0;
  d_->compareClock.start();
  d_->compareTotalClock.start();
  d_->compare->setEnabled(false);
  setOperationControls(true);
  d_->stateLabel->setText(QStringLiteral("State:"));
  d_->stateLabel->setStyleSheet(QString());
  setProgressStatus(QStringLiteral("Comparing..."));
  d_->compareBytes.clear();
  d_->compareScanned = 0;
  d_->compareItemsFound = 0;
  d_->unchangedLoaded = false;
  d_->decisionsPreserved = false;
  updateStateIcons();
  d_->compareItemsReported = 0;
  d_->lastSyncPercent = -1;
  d_->compareProgressClock.restart();
  d_->syncProgressClock.restart();
  d_->progress->setRange(0, 0);
  d_->progress->setValue(0);
  d_->progress->show();
  // rsync emits no itemized records while it builds the file list. Say so
  // instead of showing a zero count that looks like a stalled parser.
  setProgressStatus(QStringLiteral("Comparing... building file list"));
  d_->pauseButton->setChecked(false);
  startRsyncProcess(d_->compareProcess, spec);
}

void MainWindow::onCompareFinished(int exitCode, QProcess::ExitStatus status) {
  d_->compare->setEnabled(true);
  setOperationControls(false);
  if (d_->cancelled) {
    d_->cancelled = false;
    d_->compareBytes.clear();
    d_->compareScanned = 0;
    d_->spools[d_->compareProcess].detach();
    endRsyncRun(d_->compareProcess);
    d_->progress->setRange(0, 100);
    d_->progress->setValue(0);
    d_->progress->hide();
    d_->stateLabel->setText(QStringLiteral("State: Comparison cancelled"));
    d_->stateLabel->setStyleSheet(QStringLiteral("color: #EA580C;"));
    setProgressStatus(QStringLiteral("Comparison cancelled"));
    setStatus(QStringLiteral("Comparison cancelled"));
    return;
  }
  QByteArray output = std::move(d_->compareBytes);
  const QByteArray tail = readStdout(d_->compareProcess);
  d_->spools[d_->compareProcess].detach();
  output.append(tail);
  // A fast rsync can finish before the spool timer sees any bytes. Feed the
  // final tail through the live counter too, so the first record is reported
  // and the status stops saying "building file list".
  d_->compareBytes = output;
  countCompareRecords();
  d_->compareBytes.clear();
  d_->compareScanned = 0;
  recordRsyncOutput(d_->compareProcess, tail);
  const QByteArray errorBytes = d_->compareProcess->readAllStandardError();
  recordRsyncOutput(d_->compareProcess, errorBytes);
  endRsyncRun(d_->compareProcess);
  const QString stderr = QString::fromLocal8Bit(errorBytes);
  d_->compareBytes = QByteArray();
  d_->compareScanned = 0;
  d_->progress->setRange(0, 100);
  d_->progress->hide();
  QString stage =
      core::capabilities::rejectedFuzzyTreeOption(exitCode, stderr);
  if (stage.isEmpty() &&
      core::capabilities::fuzzyTreeBaselineFilterRefused(stderr)) {
    stage = QStringLiteral("fuzzy-tree-baseline-filter");
  }
  QString rejectionJournal;
  QString rejectionStatus;
  if (handleFuzzyTreeRejection(stage, true, false, &rejectionJournal,
                               &rejectionStatus)) {
    // The remote receiver rejected a fuzzy-tree stage during the compare dry
    // run. Retry at the next lower stage and remember the peer for this
    // session so the synchronization dialog omits it too.
    appendJournalLine(rejectionJournal);
    setStatus(rejectionStatus);
    const core::ProcessSpec retry = core::buildCompareSpec(
        d_->profile, {}, d_->rsyncProgram, d_->fuzzyTreeRequested,
        d_->fuzzyTreeExtendedRequested, d_->fuzzyTreeLinkRequested);
    if (refuseToStart(retry)) return;
    d_->destinationListingCache.clear();
    setProcessEnvironment(retry, d_->compareProcess);
    setCommandPreview(retry);
    beginRsyncRun(d_->compareProcess, QStringLiteral("dry run (retry)"), retry);
    d_->compareClock.start();
    d_->compareTotalClock.start();
    d_->compare->setEnabled(false);
    setOperationControls(true);
    d_->stateLabel->setText(QStringLiteral("State:"));
    d_->stateLabel->setStyleSheet(QString());
    d_->compareBytes.clear();
    d_->compareScanned = 0;
    d_->compareItemsFound = 0;
    d_->unchangedLoaded = false;
    d_->decisionsPreserved = false;
    updateStateIcons();
    d_->compareItemsReported = 0;
    d_->lastSyncPercent = -1;
    d_->compareProgressClock.restart();
    d_->syncProgressClock.restart();
    d_->progress->setRange(0, 0);
    d_->progress->setValue(0);
    d_->progress->show();
    setProgressStatus(QStringLiteral("Comparing... (retry without --%1)")
                          .arg(stage));
    d_->pauseButton->setChecked(false);
    startRsyncProcess(d_->compareProcess, retry);
    return;
  }
  if (status != QProcess::NormalExit || exitCode != 0) {
    setStatus(QStringLiteral("Compare failed: %1")
                            .arg(stderr.trimmed().isEmpty()
                                     ? QString::number(exitCode)
                                     : stderr.trimmed()));
    return;
  }
  if ((d_->profile.source.kind == core::EndpointKind::Ssh ||
       d_->profile.destination.kind == core::EndpointKind::Ssh)) {
    const QString option = activeFuzzyTreeOption();
    if (!option.isEmpty()) {
      appendJournalLine(
          QStringLiteral("Remote rsync %1: supported").arg(option));
    }
  }

  // Parse: journal the dry-run timings, then parse the rsync output.
  const double compareSeconds = d_->compareClock.isValid()
                                    ? d_->compareClock.elapsed() / 1000.0 : 0.0;
  const double journalSeconds = d_->journalWriteNs / 1e9;
  QString parseLine = QStringLiteral(
                          "Compare parse: %1 line(s), parsing %2 s, journal "
                          "writes %3 s.")
                          .arg(output.count('\n'));

  // endRsyncRun() journaled "rsync dry run finished in ... s." above.
  appendJournalLine(d_->preserve->isChecked()
                        ? QStringLiteral("Decisions preserved for this comparison.")
                        : QStringLiteral("Decisions reset for this comparison."));
  // Start the destination listing now, like qpy: it overlaps parsing and
  // view construction but never runs two rsync passes on the same endpoints
  // at the same time.
  startDestinationInventory();
  core::ScopedPerf parsePerf("compare.cpuPhase");
  QElapsedTimer parseClock;
  parseClock.start();
  const QString outputText = core::cleanQtNoise(QString::fromLocal8Bit(output));
  output = QByteArray();
  const core::ParseResult parsed =
      core::parseOutput(outputText, d_->profile.transfer.mirrorEnabled());
  const double parseSeconds = parseClock.elapsed() / 1000.0;
  // The parse line is prepared above and filled in here so its journal
  // position still matches qpy's log.
  appendJournalLine(parseLine.arg(parseSeconds, 0, 'f', 2)
                        .arg(journalSeconds, 0, 'f', 2));
  if (!parsed.error.isEmpty()) {
    // A malformed record means the result would be incomplete: one file
    // would be missing from the view and the plan. Fail instead, and name
    // the line so it can be found in the rsync log.
    if (d_->destinationInventoryProcess->state() != QProcess::NotRunning) {
      d_->discardDestinationListing = true;
      d_->destinationInventoryProcess->kill();
    }
    d_->comparisonAwaitingMetadata = false;
    appendJournalLine(QStringLiteral("Unparsed rsync line: ") +
                      parsed.errorLine.left(500));
    setStatus(QStringLiteral("Compare failed: could not parse rsync output: %1")
                  .arg(parsed.error));
    return;
  }

  // Build the view: label both roots and feed the parsed changes to the models.
  d_->changes = parsed.changes;
  const auto baseName = [](const QString& operand) {
    QString clean = operand.trimmed();
    while (clean.endsWith('/')) clean.chop(1);
    const QString name = clean.section('/', -1);
    return name.isEmpty() ? QStringLiteral("?") : name;
  };
  d_->comparison->setRootNames(
      baseName(d_->profile.source.path),
      baseName(d_->profile.destination.path),
      d_->profile.source.kind == core::EndpointKind::Local,
      d_->profile.destination.kind == core::EndpointKind::Local);
  core::ScopedPerf viewPerf("compare.viewBuild");
  d_->viewClock.start();
  // setChanges() emits decisionChanged, which already rebuilt the overview
  // and set the excluded count (preserved excludes are not zero).
  // The Preserve button and the opt-in inherited-conflict setting decide how
  // earlier decisions carry over; both used to be ignored (always preserve,
  // never detect).
  const bool detectInherited =
      core::storage::Settings()
          .value(QStringLiteral("decisions/detect-inherited"), false)
          .toBool();
  const int dropped = d_->comparison->setChanges(
      parsed.changes, d_->preserve->isChecked(), detectInherited);
  d_->decisionsPreserved =
      d_->preserve->isChecked() && d_->comparison->decisions().hasExplicit();
  updateStateIcons();
  if (dropped > 0) {
    appendJournalLine(QStringLiteral("%1 earlier decision(s) no longer apply and "
                                     "were dropped.")
                          .arg(dropped));
  }
  const auto conflicts = d_->comparison->decisions().conflicts();
  for (auto it = conflicts.cbegin(); it != conflicts.cend(); ++it) {
    appendJournalLine(QStringLiteral("Decision conflict: %1: %2")
                          .arg(it.key(), it.value()));
  }
  appendJournalLine(
      QStringLiteral("Comparison view built in %1 s.")
          .arg(d_->viewClock.elapsed() / 1000.0, 0, 'f', 2));

  // Build the plan summary from the parsed changes and current decisions.
  // The item list and its signatures are only needed by Verify and Sync,
  // which rebuild the full plan whenever the signatures are empty; building
  // them here cost most of a second on a half-million-row comparison.
  core::ScopedPerf planPerf("compare.planBuild");
  QElapsedTimer planClock;
  planClock.start();
  refreshPlan(true);
  appendJournalLine(
      QStringLiteral("Plan built in %1 s.")
          .arg(planClock.elapsed() / 1000.0, 0, 'f', 2));

  // Finish the compare by waiting for destination metadata.
  // The comparison is not complete until the destination metadata listing
  // finishes. Keep Compare disabled and Sync/Verify unavailable meanwhile.
  setSyncEnabled(false);
  d_->lastCompareSeconds = compareSeconds;
  d_->pendingCompareChanges = parsed.changes.size();
  const auto& summary = d_->plan.summary;
  appendJournalLine(
      QStringLiteral(
          "Selected: %1 items, %2; new %3, updated %4, metadata %5, deleted "
          "%6; kept %7, unchecked %8, modified %9, destructive %10; backup %11")
          .arg(summary.included)
          .arg(model::qpy_format_size(summary.includedSize))
          .arg(summary.creates)
          .arg(summary.updates)
          .arg(summary.metadata)
          .arg(summary.deletions)
          .arg(summary.retainedDestinationOnly)
          .arg(summary.excluded)
          .arg(summary.modified)
          .arg(summary.destructive)
          .arg(summary.backupEnabled ? QStringLiteral("on")
                                     : QStringLiteral("off")));
  // qpy keeps the progress bar hidden for a comparison; it is only shown
  // while verifying or synchronizing. Leaving a bright 100% bar on screen
  // after Compare was a visible mismatch.
  d_->comparisonAwaitingMetadata = true;
  d_->listingProgressClock.invalidate();
  // Compare stays disabled until finishComparison(): a second compare
  // started now would run alongside this listing on the same endpoints,
  // and the listing would then complete the new comparison with old data.
  // Cancel stays available for a slow remote listing.
  d_->compare->setEnabled(false);
  if (d_->cancel != nullptr) d_->cancel->setEnabled(true);
  d_->progress->hide();
  setProgressStatus(QStringLiteral("Gathering destination metadata..."));
}

void MainWindow::onCompareError(QProcess::ProcessError error) {
  Q_UNUSED(error)
  // Killing a cancelled run reports CrashExit through errorOccurred; the
  // cancelled finished handler owns the UI state.
  if (d_->cancelled) return;
  d_->compare->setEnabled(true);
  setOperationControls(false);
  d_->progress->setRange(0, 100);
  d_->progress->hide();
  setStatus(QStringLiteral("Could not start rsync: %1")
                          .arg(d_->compareProcess->errorString()));
}

void MainWindow::startDestinationInventory() {
  // The post-compare listing fills destination sizes and dates only. It must
  // not be mistaken for the source inventory, and it must not add unchanged
  // rows until the user asks for them.
  const core::ProcessSpec spec = core::buildInventorySpec(
      d_->profile, d_->profile.destination, d_->rsyncProgram);
  if (refuseToStart(spec)) return;
  d_->destinationInventoryForUnchanged = false;
  d_->discardDestinationListing = false;
  d_->metadataTimedOut = false;
  d_->metadataWatchdog->start();
  d_->listingBytes.remove(d_->destinationInventoryProcess);
  d_->listingLines.remove(d_->destinationInventoryProcess);
  d_->metadataSecondPass = false;
  d_->metadataMissing.clear();
  beginRsyncRun(d_->destinationInventoryProcess, QStringLiteral("destination listing"),
                spec);
  setProcessEnvironment(spec, d_->destinationInventoryProcess);
  startRsyncProcess(d_->destinationInventoryProcess, spec);
  // Preload: list the source at the same time, so showing unchanged items
  // needs no rsync later. Two listings at once help when the endpoints are
  // separate disks (measured: about half the wall time), and can compete on
  // a single disk, hence opt-in as in qpy.
  d_->sourcePreloaded = false;
  d_->sourceListingReady = false;
  if (!d_->unchangedLoaded &&
      core::storage::Settings()
          .value(QStringLiteral("advanced/inventory_preload"), false)
          .toBool()) {
    d_->sourcePreloaded = true;
    startInventory();
  }
}

void MainWindow::startInventory() {
  if (const QStringList missing = missingLocalDirectories(d_->profile);
      !missing.isEmpty()) {
    warnMissingLocalDirectories(missing, QStringLiteral("Inventory"));
    return;
  }
  d_->cancelled = false;
  d_->inventoryChanges.clear();
  d_->destinationInventoryForUnchanged = false;
  const core::ProcessSpec spec =
      core::buildInventorySpec(d_->profile, d_->profile.source, d_->rsyncProgram);
  if (refuseToStart(spec)) return;
  d_->listingBytes.remove(d_->inventoryProcess);
  d_->listingLines.remove(d_->inventoryProcess);
  d_->listingProgressClock.invalidate();
  beginRsyncRun(d_->inventoryProcess, QStringLiteral("source listing"), spec);
  setOperationControls(true);
  setProgressStatus(QStringLiteral("Gathering unchanged items (Source)..."));
  setProcessEnvironment(spec, d_->inventoryProcess);
  startRsyncProcess(d_->inventoryProcess, spec);
}

void MainWindow::filterUnchangedAgainstDestination() {
  // Unchanged objects are the intersection of the source and destination
  // listings, excluding paths that already changed and their ancestors. The
  // destination listing was cached during Compare, so only Source is listed
  // again when the user asks for unchanged items.
  const auto normalizedPath = [](const QString& path) {
    QString value = path;
    while (value.size() > 1 && value.endsWith(QLatin1Char('/'))) value.chop(1);
    return value;
  };
  QSet<QString> changedPaths;
  for (const core::Change& change : d_->changes) {
    changedPaths.insert(normalizedPath(change.path));
  }
  QSet<QString> ancestorPaths;
  for (const core::Change& change : d_->changes) {
    // A directory whose only change is a timestamp must not suppress NoChange
    // rows for its untouched parents: otherwise a single mtime change hides
    // the whole folder hierarchy from Show Unchanged.
    if (change.action == core::Action::UpdateMetadata ||
        change.action == core::Action::NoChange) continue;
    QString parent = normalizedPath(change.path);
    int slash = parent.lastIndexOf('/');
    while (slash > 0) {
      parent = parent.left(slash);
      ancestorPaths.insert(parent);
      slash = parent.lastIndexOf('/');
    }
  }
  QVector<core::Change> filtered;
  int prunedChanged = 0;
  int prunedAncestor = 0;
  int prunedNoDestination = 0;
  QStringList prunedExamples;
  QStringList keptExamples;
  for (core::Change change : d_->inventoryChanges) {
    if (changedPaths.contains(change.path)) {
      ++prunedChanged;
      if (prunedExamples.size() < 8) prunedExamples << change.path;
      continue;
    }
    if (ancestorPaths.contains(change.path)) {
      ++prunedAncestor;
      if (prunedExamples.size() < 8) prunedExamples << change.path;
      continue;
    }
    const auto found = d_->destinationListingCache.constFind(change.path);
    if (found == d_->destinationListingCache.constEnd()) {
      ++prunedNoDestination;
      if (prunedExamples.size() < 8) prunedExamples << change.path;
      continue;
    }
    change.action = core::Action::NoChange;
    change.destinationSize = found->first;
    change.destinationTime = found->second;
    if (keptExamples.size() < 8) keptExamples << change.path;
    filtered.append(change);
  }
  d_->inventoryChanges = filtered;
  if (core::perfEnabled()) {
    appendJournalLine(
        QStringLiteral("DEBUG unchanged filter: changed=%1 ancestor=%2 "
                       "not-in-destination=%3 kept=%4; pruned: %5; kept: %6")
            .arg(prunedChanged)
            .arg(prunedAncestor)
            .arg(prunedNoDestination)
            .arg(filtered.size())
            .arg(prunedExamples.join(QStringLiteral(", ")))
            .arg(keptExamples.join(QStringLiteral(", "))));
  }
}

void MainWindow::mergeInventoryChanges() {
  if (d_->inventoryChanges.isEmpty()) return;
  QVector<core::Change> merged = d_->changes;
  QSet<QString> present;
  for (const core::Change& existing : merged) present.insert(existing.path);
  for (const core::Change& change : d_->inventoryChanges) {
    if (present.contains(change.path)) continue;
    present.insert(change.path);
    merged.append(change);
  }
  d_->changes = merged;
  d_->comparison->setChanges(merged);
}

QString MainWindow::takeListingText(QProcess* process) {
  // Whatever the handler has not consumed yet goes through it first, so the
  // listing buffer and the rsync log see every byte in order.
  const auto handler = d_->stdoutHandlers.constFind(process);
  if (handler != d_->stdoutHandlers.cend()) (*handler)();
  QByteArray bytes = d_->listingBytes.take(process);
  d_->listingLines.remove(process);
  const QByteArray tail = readStdout(process);
  d_->spools[process].detach();
  recordRsyncOutput(process, tail);
  recordRsyncOutput(process, process->readAllStandardError());
  bytes += tail;
  endRsyncRun(process);
  return core::cleanQtNoise(QString::fromLocal8Bit(bytes));
}

void MainWindow::onInventoryFinished(int, QProcess::ExitStatus) {
  if (d_->cancelled) {
    // Consume the cancel; leaving it set made the next compare or sync
    // report "cancelled" and drop its result.
    d_->cancelled = false;
    d_->listingBytes.remove(d_->inventoryProcess);
    d_->listingLines.remove(d_->inventoryProcess);
    d_->spools[d_->inventoryProcess].detach();
    endRsyncRun(d_->inventoryProcess);
    d_->progress->hide();
    setOperationControls(false);
    setStatus(QStringLiteral("Listing cancelled"));
    return;
  }
  QElapsedTimer parseClock;
  parseClock.start();
  const QString sourceText = takeListingText(d_->inventoryProcess);
  d_->inventoryChanges = core::parseInventory(sourceText);
  appendJournalLine(QStringLiteral("Source listing: %1 object(s), parsed in %2 s.")
                        .arg(d_->inventoryChanges.size())
                        .arg(parseClock.elapsed() / 1000.0, 0, 'f', 2));
  if (d_->comparisonAwaitingMetadata) {
    // A preloaded source listing finished first: matching it needs the
    // destination listing, which finishComparison() completes.
    d_->sourceListingReady = true;
    return;
  }
  if (!d_->destinationListingCache.isEmpty()) {
    completeUnchangedItems();
    d_->comparison->applyDestinationMetadata(d_->destinationListingCache);
    if (logDocked()) {
      if (d_->embeddedLogWindow != nullptr) d_->embeddedLogWindow->activateView();
    } else {
      d_->comparison->focusPane(0);
    }
    d_->overview->rebuildForDecision(d_->comparison->store());
    d_->progress->hide();
    return;
  }
  // No cached destination listing is available (for example the metadata
  // listing failed); complete the inventory with a destination listing.
  const core::ProcessSpec spec = core::buildInventorySpec(
      d_->profile, d_->profile.destination, d_->rsyncProgram);
  if (refuseToStart(spec)) {
    d_->progress->hide();
    setOperationControls(false);
    return;
  }
  d_->destinationInventoryForUnchanged = true;
  d_->listingBytes.remove(d_->destinationInventoryProcess);
  d_->listingLines.remove(d_->destinationInventoryProcess);
  d_->listingProgressClock.invalidate();
  beginRsyncRun(d_->destinationInventoryProcess, QStringLiteral("destination listing"),
                spec);
  setProgressStatus(QStringLiteral("Gathering unchanged items (Destination)..."));
  setProcessEnvironment(spec, d_->destinationInventoryProcess);
  startRsyncProcess(d_->destinationInventoryProcess, spec);
  d_->progress->hide();
}

void MainWindow::completeUnchangedItems(bool sound, bool showLogAdvice) {
  QElapsedTimer matchClock;
  matchClock.start();
  const int listed = d_->inventoryChanges.size();
  filterUnchangedAgainstDestination();
  const int matched = d_->inventoryChanges.size();
  mergeInventoryChanges();
  if (core::perfEnabled()) {
    const auto& store = d_->comparison->store();
    int noChange = 0;
    int visible = 0;
    QStringList hidden;
    for (std::size_t id = 0; id < store.actions.size(); ++id) {
      if (store.actions[id] != model::NoChange) continue;
      ++noChange;
      if (id < store.row_of_id.size() && store.row_of_id[id] >= 0) {
        ++visible;
      } else if (hidden.size() < 8) {
        hidden << QString::fromStdString(store.paths[id]);
      }
    }
    appendJournalLine(
        QStringLiteral("DEBUG unchanged rows: %1 loaded, %2 visible; "
                       "hidden: %3")
            .arg(noChange)
            .arg(visible)
            .arg(hidden.join(QStringLiteral(", "))));
  }
  d_->unchangedLoaded = true;
  updateStateIcons();
  setOperationControls(false);
  setStatus(QStringLiteral("Unchanged items: %1").arg(matched));
  appendJournalLine(QStringLiteral("Unchanged items: %1 of %2 listed object(s) match on "
                                   "both sides; matched and shown in %3 s.")
                        .arg(matched)
                        .arg(listed)
                        .arg(matchClock.elapsed() / 1000.0, 0, 'f', 2));
  if (showLogAdvice) adviseInspectComparisonBehindLog(QStringLiteral("Inventory"));
  if (sound) playCompletionSound(QStringLiteral("success"));
}

void MainWindow::onDestinationInventoryFinished(int, QProcess::ExitStatus) {
  d_->metadataWatchdog->stop();
  if (d_->metadataTimedOut) {
    d_->metadataTimedOut = false;
    d_->listingBytes.remove(d_->destinationInventoryProcess);
    d_->listingLines.remove(d_->destinationInventoryProcess);
    d_->spools[d_->destinationInventoryProcess].detach();
    endRsyncRun(d_->destinationInventoryProcess);
    appendJournalLine(QStringLiteral(
        "Destination metadata listing timed out after %1 s without output; "
        "sizes and dates are not shown.")
                          .arg(d_->metadataWatchdog->interval() / 1000));
    d_->comparisonStatusNote = QStringLiteral("; destination metadata timed out");
    finishComparison();
    return;
  }
  if (d_->discardDestinationListing) {
    // The comparison it belonged to failed; nothing waits for it.
    d_->discardDestinationListing = false;
    d_->listingBytes.remove(d_->destinationInventoryProcess);
    d_->listingLines.remove(d_->destinationInventoryProcess);
    d_->spools[d_->destinationInventoryProcess].detach();
    endRsyncRun(d_->destinationInventoryProcess);
    return;
  }
  if (d_->cancelled) {
    d_->cancelled = false;
    d_->destinationInventoryForUnchanged = false;
    d_->listingBytes.remove(d_->destinationInventoryProcess);
    d_->listingLines.remove(d_->destinationInventoryProcess);
    d_->spools[d_->destinationInventoryProcess].detach();
    endRsyncRun(d_->destinationInventoryProcess);
    // A cancelled metadata listing still completes the comparison, without
    // destination sizes and dates; otherwise Compare stayed disabled.
    if (d_->comparisonAwaitingMetadata) {
      appendJournalLine(QStringLiteral(
          "Destination metadata listing cancelled; sizes and dates are not shown."));
      finishComparison();
    } else {
      setOperationControls(false);
      setStatus(QStringLiteral("Listing cancelled"));
    }
    return;
  }
  core::ScopedPerf parsePerf("compare.destinationParse");
  QElapsedTimer parseClock;
  parseClock.start();
  const QString text = takeListingText(d_->destinationInventoryProcess);
  const auto metadata = parseListingMetadata(text);
  if (d_->metadataSecondPass) {
    // Only the paths the filtered pass missed: the cache also feeds the
    // unchanged items, and excluded objects must not show up there.
    d_->metadataSecondPass = false;
    int found = 0;
    for (const QString& path : std::as_const(d_->metadataMissing)) {
      const auto entry = metadata.constFind(path);
      if (entry == metadata.cend()) continue;
      d_->destinationListingCache.insert(path, entry.value());
      ++found;
    }
    appendJournalLine(QStringLiteral("Destination metadata, unfiltered pass: %1 of %2 "
                                     "object(s) hidden by the filters found, parsed in "
                                     "%3 s.")
                          .arg(found)
                          .arg(d_->metadataMissing.size())
                          .arg(parseClock.elapsed() / 1000.0, 0, 'f', 2));
    d_->metadataMissing.clear();
    finishComparison();
    return;
  }
  if (!metadata.isEmpty()) {
    d_->destinationListingCache = metadata;
  }
  appendJournalLine(QStringLiteral("Destination metadata: %1 object(s), parsed in %2 s.")
                        .arg(metadata.size())
                        .arg(parseClock.elapsed() / 1000.0, 0, 'f', 2));
  if (d_->destinationInventoryForUnchanged) {
    d_->destinationInventoryForUnchanged = false;
    completeUnchangedItems();
  } else if (d_->comparisonAwaitingMetadata && !d_->profile.filters.isEmpty() &&
             core::storage::Settings()
                 .value(QStringLiteral("advanced/dest_metadata_two_pass"), false)
                 .toBool()) {
    // Two passes (qpy's two_pass): rules that depend on the receiving side
    // (per-directory merge files, protect rules) can hide changed objects
    // from the filtered listing. List again without filters, only then.
    for (const core::Change& change : std::as_const(d_->changes)) {
      if (change.action != core::Action::UpdateContent &&
          change.action != core::Action::UpdateMetadata &&
          change.action != core::Action::DestinationOnly &&
          change.action != core::Action::Delete) {
        continue;
      }
      QString path = change.path;
      while (path.endsWith(QLatin1Char('/')) && path.size() > 1) path.chop(1);
      if (!d_->destinationListingCache.contains(path)) d_->metadataMissing.insert(path);
    }
    if (!d_->metadataMissing.isEmpty()) {
      core::SyncProfile unfiltered = d_->profile;
      unfiltered.filters.clear();
      const core::ProcessSpec spec = core::buildInventorySpec(
          unfiltered, unfiltered.destination, d_->rsyncProgram);
      if (refuseToStart(spec)) {
        // The second pass cannot run: finish with the filtered listing.
        d_->metadataMissing.clear();
      } else {
        d_->metadataSecondPass = true;
        d_->metadataWatchdog->start();
        d_->listingBytes.remove(d_->destinationInventoryProcess);
        d_->listingLines.remove(d_->destinationInventoryProcess);
        beginRsyncRun(d_->destinationInventoryProcess,
                      QStringLiteral("unfiltered destination listing"), spec);
        setProcessEnvironment(spec, d_->destinationInventoryProcess);
        startRsyncProcess(d_->destinationInventoryProcess, spec);
        return;
      }
    }
  }
  finishComparison();
}

void MainWindow::finishComparison() {
  if (!d_->destinationListingCache.isEmpty()) {
    QElapsedTimer metadataClock;
    metadataClock.start();
    d_->comparison->applyDestinationMetadata(d_->destinationListingCache);
    const double metadataSeconds = metadataClock.elapsed() / 1000.0;
    QElapsedTimer overviewClock;
    overviewClock.start();
    d_->overview->rebuildForDecision(d_->comparison->store());
    appendJournalLine(
        QStringLiteral("Destination metadata applied in %1 s; overview "
                       "rebuilt in %2 s.")
            .arg(metadataSeconds, 0, 'f', 2)
            .arg(overviewClock.elapsed() / 1000.0, 0, 'f', 2));
  }
  if (d_->comparisonAwaitingMetadata) {
    d_->comparisonAwaitingMetadata = false;
    d_->stale = false;
    d_->staleFromLocation = false;
    d_->staleAfterSync = false;
    d_->comparedKey = d_->pendingComparedKey;
    updateStateIcons();
    // The plan depends on decisions and filters, not on destination sizes, so
    // rebuilding it here only repeated the same work a second time. Restore
    // the controls from the existing summary instead.
    const bool actionable = d_->plan.summary.included > 0;
    setSyncEnabled(actionable);
    d_->compare->setEnabled(true);
    setOperationControls(false);
    // Keyboard work starts in the comparison. The Compare button had the
    // focus during the run (disabled), so Qt moved it to the first enabled
    // toolbar button. Behind the docked log viewer the hidden pane must
    // not take focus: the viewer keeps it so Esc can close it.
    if (logDocked()) {
      if (d_->embeddedLogWindow != nullptr) d_->embeddedLogWindow->activateView();
    } else {
      d_->comparison->focusPane(0);
    }
    d_->progress->hide();
    appendJournalLine(QStringLiteral("STATE comparison-complete changes=%1")
                          .arg(d_->pendingCompareChanges));
    setStatus(QStringLiteral("Comparison complete: %1 changed item(s)%2")
                  .arg(d_->pendingCompareChanges)
                  .arg(std::exchange(d_->comparisonStatusNote, QString())));
    const double readySeconds = d_->compareTotalClock.elapsed() / 1000.0;
    appendJournalLine(
        QStringLiteral("Comparison ready in %1 s.")
            .arg(readySeconds, 0, 'f', 2));
    playCompletionSound(QStringLiteral("success"));
    // Like qpy: the Inventory toggle gathers the unchanged items after every
    // comparison (merged hidden until Unchanged is shown), and a checked
    // Unchanged box gathers them for the new comparison too. Both toggles
    // were ignored here before.
    if (d_->sourceListingReady) {
      // The preloaded source listing is waiting for this destination
      // listing; without one (failed or timed out) it cannot be matched.
      d_->sourceListingReady = false;
      if (!d_->destinationListingCache.isEmpty()) {
        // Finishes together with the comparison, whose sound just played;
        // the comparison advice below covers the log viewer too.
        completeUnchangedItems(false, false);
        d_->comparison->applyDestinationMetadata(d_->destinationListingCache);
        if (!logDocked()) d_->comparison->focusPane(0);
        d_->overview->rebuildForDecision(d_->comparison->store());
      } else {
        setOperationControls(false);
      }
    } else if (!d_->sourcePreloaded &&
               (d_->inventoryAfter->isChecked() || d_->filterBar->showUnchanged())) {
      startInventory();
    }
    adviseInspectComparisonBehindLog(QStringLiteral("Comparison"));
  }
  d_->progress->hide();
}

void MainWindow::onLocationChanged() {
  if (!d_->suppressLocationStale) {
    // A different endpoint may be a different remote rsync; re-evaluate the
    // fuzzy-tree fallbacks on the next run instead of reusing old answers.
    resetFuzzyTreeState();
  }
  if (d_->suppressLocationStale || d_->changes.isEmpty()) return;
  refreshStaleness(QStringLiteral("locations changed"),
                   QStringLiteral("Locations restored; comparison state retained."));
}

QString MainWindow::comparisonKey() const {
  // Only compare-affecting profile options are part of the comparison key;
  // backup, transfer-strategy and UI-only settings keep the comparison fresh.
  core::SyncProfile profile = d_->profile;
  const auto endpoint = [](QLineEdit* field, const core::Endpoint& current,
                           bool* ok) {
    const QString text = withTrailingSlash(field->text());
    if (!core::endpointParseError(text).isEmpty()) {
      *ok = false;
      return current;
    }
    if (!text.isEmpty() && (text == current.rsyncOperand() || text == current.path)) {
      return current;
    }
    return core::parseEndpoint(text);
  };
  bool ok = true;
  profile.source = endpoint(d_->source, d_->profile.source, &ok);
  profile.destination = endpoint(d_->destination, d_->profile.destination, &ok);
  if (!ok) {
    return QStringLiteral("invalid\x1f") + d_->source->text() + QChar('\x1f') +
           d_->destination->text();
  }
  return profile.fingerprint();
}

void MainWindow::refreshStaleness(const QString& reason, const QString& restoredMessage) {
  if (d_->changes.isEmpty()) return;
  const bool nowStale = d_->staleAfterSync || comparisonKey() != d_->comparedKey;
  if (nowStale == d_->stale) {
    if (nowStale && !reason.isEmpty()) {
      setStatus(QStringLiteral("Stale comparison: %1. Compare again to refresh results.")
                    .arg(reason));
    }
    return;
  }
  if (nowStale) {
    d_->verifiedBeforeStale = d_->verified;
    d_->stale = true;
    d_->verified = false;
    setSyncEnabled(false);
    updateStateIcons();
    setStatus(QStringLiteral("Stale comparison: %1. Compare again to refresh results.")
                  .arg(reason));
    return;
  }
  // Every change since the comparison was reverted: it is current again,
  // and so is a verification made before the change.
  d_->stale = false;
  d_->verified = d_->verifiedBeforeStale;
  updateStateIcons();
  const bool actionable = d_->plan.summary.included > 0;
  setSyncEnabled(actionable);
  setStatus(restoredMessage.isEmpty()
                ? QStringLiteral("Comparison options restored; the comparison is current again.")
                : restoredMessage);
}

void MainWindow::updateOpenButtonStates() {
  if (d_->logButton != nullptr) {
    const bool configured = !d_->logPath.isEmpty();
    d_->logButton->setToolTip(
        configured
            ? QStringLiteral(
                  "Logs\nRight-click for more options.\n\nShortcut: F7")
            : QStringLiteral(
                  "Logs\nConfigure logging.\nRight-click for more "
                  "options.\n\nShortcut: F7"));
  }
}

void MainWindow::setOperationControls(bool enabled) {
  d_->operationActive = enabled;
  if (enabled) clearCommandPreview();
  if (d_->cancel != nullptr) d_->cancel->setEnabled(enabled);
  if (d_->pauseButton != nullptr) {
    d_->pauseButton->setEnabled(enabled);
    if (!enabled) d_->pauseButton->setChecked(false);
  }
}

bool MainWindow::operationBusy() const {
  const auto running = [](const QProcess* process) {
    return process != nullptr && process->state() != QProcess::NotRunning;
  };
  return d_->operationActive || d_->syncing || d_->verifying ||
         d_->syncDryRun || d_->cancelled || running(d_->compareProcess) ||
         running(d_->operationProcess) || running(d_->inventoryProcess) ||
         running(d_->destinationInventoryProcess);
}

void MainWindow::setSyncEnabled(bool enabled) {
  d_->sync->setEnabled(enabled);
  if (d_->syncAction != nullptr) d_->syncAction->setEnabled(enabled);
}

void MainWindow::refreshPlan(bool quick) {
  d_->planDirty = false;
  if (quick) {
    d_->plan.summary = core::buildPlanSummary(d_->profile, d_->changes,
                                              d_->comparison->decisions());
    // The item vector and signatures belong to the last full build. An empty
    // signature forces verify/sync to rebuild before using the plan.
    d_->plan.itemsFingerprint.clear();
    d_->plan.decisionSignature.clear();
    d_->plan.comparisonSignature.clear();
  } else {
    d_->plan = core::buildExecutionPlan(d_->profile, d_->changes,
                                        d_->comparison->decisions());
  }
  d_->comparison->store().modified_decisions = d_->plan.summary.modified;
  d_->comparison->refreshDecisionHeader();
  const bool actionable = d_->plan.summary.included > 0;
  setSyncEnabled(actionable);
}

void MainWindow::verifyPlan() {
  if (operationBusy()) {
    setStatus(QStringLiteral("Another operation is already running; wait for "
                             "it to finish or cancel it first."));
    return;
  }
  if (d_->planDirty || d_->plan.items.isEmpty() ||
      d_->plan.comparisonSignature.isEmpty()) {
    refreshPlan();
  }
  // Decisions only mark the plan dirty, so the buttons can still be
  // enabled when the rebuilt plan selects nothing.
  if (d_->plan.summary.included == 0) {
    setStatus(QStringLiteral("Nothing to verify: no item is selected."));
    return;
  }
  if (d_->stale) {
    setStatus(QStringLiteral(
        "Verification blocked: the comparison is stale. Compare again."));
    return;
  }
  // As in qpy, Verify checks the plan against the comparison the user
  // reviewed. A second rsync dry run re-scans the live tree and reports
  // unrelated changes (caches, browser profiles) as mismatches, so it runs
  // only with "verification/rsync".
  core::storage::Settings settings;
  const bool rsyncCheck =
      settings.value(QStringLiteral("verification/rsync"), false).toBool();
  if (!rsyncCheck) {
    appendJournalLine(QStringLiteral(
        "Verification used the existing comparison; no second rsync run."));
    finishVerification(d_->changes, &d_->comparison->decisions(), false);
    return;
  }
  // The review dialog shows the rules file Verify and Synchronize share;
  // otherwise one rules file per operation.
  if (d_->syncDialog == nullptr || d_->filterFile == nullptr) {
    delete d_->filterFile;
    d_->filterFile = new QFile(core::paths::planRulesPath(), this);
    if (!d_->filterFile->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
      setStatus(QStringLiteral("Could not write decision rules."));
      notifyVerification(SyncDialog::Outcome::Failed,
                         QStringLiteral("Could not write decision rules."), true);
      return;
    }
    d_->filterFile->write(core::decisionFilterText(d_->plan).toUtf8());
    d_->filterFile->flush();
  }
  const core::ProcessSpec spec = core::buildVerifySpec(
      d_->profile, d_->filterFile->fileName(), d_->rsyncProgram);
  if (refuseToStart(spec)) {
    notifyVerification(SyncDialog::Outcome::Failed, d_->status->text(), true);
    return;
  }
  setProcessEnvironment(spec, d_->operationProcess);
  d_->verifySpec = spec;
  clearCommandPreview();
  d_->syncing = false;
  d_->verifying = true;
  d_->cancelled = false;
  d_->operationStdout.clear();
  d_->operationStderr.clear();
  d_->operationLineBuffer.clear();
  d_->verifyItemsFound = 0;
  d_->syncProgressClock.restart();
  beginRsyncRun(d_->operationProcess, QStringLiteral("verification"), spec);
  setOperationControls(true);
  setProgressStatus(QStringLiteral("Verifying..."));
  if (d_->syncDialog != nullptr) d_->syncDialog->verificationStarted();
  startRsyncProcess(d_->operationProcess, spec);
}

void MainWindow::notifyVerification(SyncDialog::Outcome outcome, const QString& message,
                                    bool secondDryRun) {
  if (d_->syncDialog != nullptr) {
    d_->syncDialog->verificationFinished(outcome, message, secondDryRun);
  }
}

void MainWindow::synchronize() {
  if (operationBusy() || d_->syncDialog != nullptr) {
    setStatus(QStringLiteral("Another operation is already running; wait for "
                             "it to finish or cancel it first."));
    return;
  }
  if (d_->planDirty || d_->plan.items.isEmpty() || d_->stale ||
      d_->plan.comparisonSignature.isEmpty()) {
    refreshPlan();
  }
  if (d_->plan.summary.included == 0) {
    setStatus(QStringLiteral("Nothing to synchronize: no item is selected."));
    return;
  }
  delete d_->filterFile;
  d_->filterFile = new QFile(core::paths::planRulesPath(), this);
  if (!d_->filterFile->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    setStatus(QStringLiteral("Could not write decision rules."));
    return;
  }
  d_->filterFile->write(core::decisionFilterText(d_->plan).toUtf8());
  d_->filterFile->flush();

  bool useFuzzyTree = false;
  bool useFuzzyExtended = false;
  bool useFuzzyLink = false;
  resolveFuzzyTree(&useFuzzyTree, &useFuzzyExtended, &useFuzzyLink);
  d_->fuzzyTreeRequested = useFuzzyTree;
  d_->fuzzyTreeExtendedRequested = useFuzzyExtended;
  d_->fuzzyTreeLinkRequested = useFuzzyLink;
  d_->fuzzyTreeRetriedStages.clear();
  const core::ProcessSpec spec = core::buildSyncSpec(
      d_->profile, d_->filterFile->fileName(), d_->rsyncProgram, useFuzzyTree,
      false, useFuzzyExtended, useFuzzyLink);
  if (refuseToStart(spec)) return;
  updateBackupStatus();

  SyncDialog dialog(d_->profile, d_->plan, d_->filterFile->fileName(), this,
                    d_->verified, d_->verifiedByDryRun, d_->rsyncProgram,
                    useFuzzyTree, useFuzzyExtended, useFuzzyLink,
                    logDocked());
  // Verify lives here. With verification enabled in Settings it is
  // required: Synchronize Now waits for a successful Verify.
  {
    core::storage::Settings settings;
    const bool required =
        settings.value(QStringLiteral("verification/enabled"), false).toBool();
    const bool rsyncCheck =
        settings.value(QStringLiteral("verification/rsync"), false).toBool();
    dialog.setVerification(
        required,
        rsyncCheck
            ? core::buildVerifySpec(d_->profile, d_->filterFile->fileName(),
                                    d_->rsyncProgram)
                  .argv()
                  .join(QLatin1Char(' '))
            : QString());
  }
  connect(&dialog, &SyncDialog::verifyRequested, this, &MainWindow::verifyPlan);
  connect(&dialog, &SyncDialog::stopRequested, this, &MainWindow::cancelOperation);
  d_->syncDialog = &dialog;
  const int result = dialog.exec();
  d_->syncDialog = nullptr;
  if (result != QDialog::Accepted) return;
  d_->compareAfterSync = dialog.compareAfterSync();
  d_->liveOutputRequested = dialog.liveOutputRequested();
  if (dialog.dryRunRequested()) {
    // Build the dry-run variant through the command builder: for a remote
    // run the spec is `setsid --wait rsync ...`, so prepending here would
    // pass --dry-run to setsid instead of to rsync.
    const core::ProcessSpec dry = core::buildSyncSpec(
        d_->profile, d_->filterFile->fileName(), d_->rsyncProgram,
        d_->fuzzyTreeRequested, true, d_->fuzzyTreeExtendedRequested,
        d_->fuzzyTreeLinkRequested);
    d_->syncDryRun = true;
    d_->syncing = false;
    d_->verifying = false;
    d_->cancelled = false;
    d_->syncProgressClock.restart();
    d_->operationStdout.clear();
    d_->operationStderr.clear();
    d_->operationLineBuffer.clear();
    d_->treeBasisLinks = 0;
    d_->treeBasisCopies = 0;
    d_->treeBasisDeltas = 0;
    d_->treeBasisVerify = 0;
    d_->treeBasisVerifyPaths.clear();
    setProcessEnvironment(dry, d_->operationProcess);
    clearCommandPreview();
    beginRsyncRun(d_->operationProcess, QStringLiteral("synchronization dry run"),
                  dry);
    setOperationControls(true);
    d_->progress->show();
    d_->progress->setValue(0);
    setProgressStatus(QStringLiteral("Synchronization dry run..."));
    openLiveOutput(QStringLiteral("synchronization dry run"), dry);
    startRsyncProcess(d_->operationProcess, dry);
    return;
  }
  openLiveOutput(QStringLiteral("synchronization"), spec);
  startSynchronization(spec);
}

void MainWindow::startSynchronization(const core::ProcessSpec& spec) {
  d_->syncDryRun = false;
  setProcessEnvironment(spec, d_->operationProcess);
  clearCommandPreview();
  d_->syncing = true;
  d_->verifying = false;
  d_->cancelled = false;
  d_->syncProgressClock.restart();
  d_->operationStdout.clear();
  d_->operationStderr.clear();
  d_->operationLineBuffer.clear();
  d_->treeBasisLinks = 0;
  d_->treeBasisCopies = 0;
  d_->treeBasisDeltas = 0;
  d_->treeBasisVerify = 0;
  d_->treeBasisVerifyPaths.clear();
  beginRsyncRun(d_->operationProcess, QStringLiteral("synchronization"), spec);
  setOperationControls(true);
  d_->progress->show();
  d_->progress->setValue(0);
  setProgressStatus(QStringLiteral("Synchronizing..."));
  startRsyncProcess(d_->operationProcess, spec);
}

void MainWindow::openRsyncLog() {
  if (!d_->rawRsyncLogging) {
    setStatus(QStringLiteral(
        "Raw rsync logging is disabled (Settings > Logging)."));
    return;
  }
  const QString path = core::paths::rsyncLogPath(d_->logProfile);
  if (!QFile::exists(path)) {
    setStatus(QStringLiteral("The rsync log has no records yet."));
    return;
  }
  QDesktopServices::openUrl(QUrl::fromLocalFile(path));
}

bool MainWindow::shouldLogRsyncRun(const QString& label) const {
  if (label == QLatin1String("dry run")) return d_->rsyncLogCompare;
  if (label == QLatin1String("destination listing") ||
      label == QLatin1String("source listing")) {
    return d_->rsyncLogMetadata;
  }
  if (label == QLatin1String("synchronization") ||
      label == QLatin1String("synchronization (retry)")) {
    return d_->rsyncLogSynchronization;
  }
  if (label == QLatin1String("synchronization dry run")) {
    return d_->rsyncLogSynchronization;
  }
  if (label == QLatin1String("verification")) return d_->rsyncLogVerification;
  return true;
}

void MainWindow::checkLogSizes() {
  if (d_->logSizeWarned || d_->logSizeWarningMb <= 0) return;
  const auto sizeOf = [](QFile* file) -> qint64 {
    return file != nullptr && file->isOpen() ? file->size() : 0;
  };
  const qint64 journalBytes = sizeOf(d_->logFile);
  const qint64 rsyncBytes = sizeOf(d_->rsyncLogFile);
  const qint64 limit =
      static_cast<qint64>(d_->logSizeWarningMb) * 1024 * 1024;
  if (journalBytes + rsyncBytes < limit) return;
  d_->logSizeWarned = true;
  appendJournalLine(
      QStringLiteral(
          "Warning: this profile's logs reached %1 MB in total (journal %2, "
          "rsync log %3). Use the Log button's menu to clear either log.")
          .arg(d_->logSizeWarningMb)
          .arg(model::qpy_format_size(journalBytes),
               model::qpy_format_size(rsyncBytes)));
}

void MainWindow::onOperationFinished(int exitCode, QProcess::ExitStatus status) {
  setOperationControls(false);
  d_->pauseButton->setChecked(false);
  if (d_->cancelled) {
    d_->cancelled = false;
    if (d_->verifying) {
      notifyVerification(SyncDialog::Outcome::Cancelled,
                         QStringLiteral("Verification stopped."), true);
    }
    const bool wasDryRun = d_->syncDryRun;
    const QString last = d_->operationLineBuffer.trimmed();
    d_->operationLineBuffer.clear();
    if (!last.isEmpty()) appendLiveOutput(last);
    d_->syncing = false;
    d_->verifying = false;
    d_->syncDryRun = false;
    d_->progress->hide();
    d_->spools[d_->operationProcess].detach();
    endRsyncRun(d_->operationProcess);
    finishLiveOutput(QStringLiteral("Cancelled"));
    setStatus(wasDryRun ? QStringLiteral("Synchronization dry run cancelled")
                        : QStringLiteral("Operation cancelled"));
    return;
  }
  d_->progress->hide();
  // Output still in the spool (or pipe) goes through the line handler first,
  // so the closing summary lines reach the journal; then the last line
  // without a newline.
  {
    const auto handler = d_->stdoutHandlers.constFind(d_->operationProcess);
    if (handler != d_->stdoutHandlers.cend()) (*handler)();
    const QString last = d_->operationLineBuffer.trimmed();
    d_->operationLineBuffer.clear();
    if (!last.isEmpty()) {
      appendLiveOutput(last);
      bool handled = false;
      if (d_->syncing || d_->syncDryRun) {
        if (const auto basis = core::parseTreeBasisLine(last)) {
          recordTreeBasis(*basis);
          handled = true;
        }
      }
      if (!handled && !core::looksLikeItemizedRecord(last) &&
          !core::parseSyncProgress(last) && core::isRsyncSummaryLine(last)) {
        appendJournalLine(last);
      }
    }
  }
  {
    const QByteArray tail = readStdout(d_->operationProcess);
    d_->spools[d_->operationProcess].detach();
    const QByteArray errorTail = d_->operationProcess->readAllStandardError();
    d_->operationStdout += tail;
    recordRsyncOutput(d_->operationProcess, tail);
    recordRsyncOutput(d_->operationProcess, errorTail);
    d_->operationStderr += core::cleanQtNoise(QString::fromLocal8Bit(errorTail));
    // Anything flushed after the line handler ran still belongs in the
    // live window.
    appendLiveOutputLines(
        QString::fromLocal8Bit(tail)
            .split(QRegularExpression(QStringLiteral("[\\r\\n]+")),
                   Qt::SkipEmptyParts));
    appendLiveOutputLines(core::cleanQtNoise(QString::fromLocal8Bit(errorTail))
                              .split(QRegularExpression(
                                         QStringLiteral("[\\r\\n]+")),
                                     Qt::SkipEmptyParts));
  }
  endRsyncRun(d_->operationProcess);
  journalTreeBasisSummary();
  const QString stderr = d_->operationStderr.trimmed();
  const bool ok = status == QProcess::NormalExit && exitCode == 0;
  // What went wrong, like qpy: rsync's exit status explained, then stderr.
  const auto failure = [&]() {
    QString detail = status == QProcess::NormalExit
                         ? core::explainRsyncExit(exitCode)
                         : QStringLiteral("rsync terminated unexpectedly.");
    if (!stderr.isEmpty()) detail += QLatin1Char(' ') + stderr;
    return detail;
  };
  QString rejectedStage =
      core::capabilities::rejectedFuzzyTreeOption(exitCode, stderr);
  if (rejectedStage.isEmpty() &&
      core::capabilities::fuzzyTreeBaselineFilterRefused(stderr)) {
    rejectedStage = QStringLiteral("fuzzy-tree-baseline-filter");
  }
  const bool dryRun = d_->syncDryRun;
  QString rejectionJournal;
  QString rejectionStatus;
  if ((d_->syncing || dryRun) &&
      handleFuzzyTreeRejection(rejectedStage, false, dryRun,
                               &rejectionJournal, &rejectionStatus)) {
    // The remote receiver rejected the forwarded option before any transfer.
    // Retry at the next lower stage and remember the peer for this session.
    appendJournalLine(rejectionJournal);
    setStatus(rejectionStatus);
    const core::ProcessSpec retry = core::buildSyncSpec(
        d_->profile, d_->filterFile->fileName(), d_->rsyncProgram,
        d_->fuzzyTreeRequested, dryRun, d_->fuzzyTreeExtendedRequested,
        d_->fuzzyTreeLinkRequested);
    setProcessEnvironment(retry, d_->operationProcess);
    d_->operationStdout.clear();
    d_->operationStderr.clear();
    d_->operationLineBuffer.clear();
    d_->syncProgressClock.restart();
    setOperationControls(true);
    d_->progress->show();
    d_->progress->setValue(0);
    setProgressStatus(
        (dryRun ? QStringLiteral("Synchronization dry run... ")
                : QStringLiteral("Synchronizing... ")) +
        QStringLiteral("(retry without --%1)").arg(rejectedStage));
    if (d_->liveOutputWindow != nullptr) {
      d_->liveOutputWindow->appendLine(QString());
      d_->liveOutputWindow->appendLine(
          QStringLiteral("--- retry without --%1 ---").arg(rejectedStage));
      d_->liveOutputWindow->appendLine(QStringLiteral("$ ") +
                                       retry.shellCommand());
    }
    beginRsyncRun(d_->operationProcess,
                  dryRun ? QStringLiteral("synchronization dry run (retry)")
                         : QStringLiteral("synchronization (retry)"),
                  retry);
    startRsyncProcess(d_->operationProcess, retry);
    return;
  }
  if ((d_->syncing || d_->syncDryRun) && ok &&
      (d_->profile.source.kind == core::EndpointKind::Ssh ||
       d_->profile.destination.kind == core::EndpointKind::Ssh)) {
    const QString option = activeFuzzyTreeOption();
    if (!option.isEmpty()) {
      appendJournalLine(
          QStringLiteral("Remote rsync %1: supported").arg(option));
    }
  }
  if (d_->syncDryRun) {
    d_->syncDryRun = false;
    if (!ok) {
      appendJournalLine(QStringLiteral("Synchronization dry run failed: ") +
                        failure());
      setStatus(QStringLiteral("Synchronization dry run failed: %1")
                    .arg(failure()));
      finishLiveOutput(QStringLiteral("Failed"));
      return;
    }
    appendJournalLine(QStringLiteral(
        "Synchronization dry run complete; no files were written."));
    const bool omittedFuzzyTree =
        d_->fuzzyTreeUnavailable && d_->profile.transfer.fuzzyTree;
    setStatus(
        omittedFuzzyTree
            ? QStringLiteral("Dry run complete: no files were written. "
                             "Remote rsync lacks --fuzzy-tree; synchronization "
                             "will omit it.")
            : QStringLiteral("Dry run complete: no files were written."));
    finishLiveOutput(QStringLiteral("Complete"));
    return;
  }
  if (d_->syncing) {
    d_->syncing = false;
    // Writing changes the destination, so this comparison is stale whether
    // the run succeeded or failed part way (exit 23/24 still wrote files).
    // An automatic re-compare runs only after a successful run that the
    // confirmation dialog asked for.
    d_->stale = true;
    d_->staleAfterSync = true;
    d_->verified = false;
    updateStateIcons();
    setSyncEnabled(false);
    d_->stateLabel->setText(
        QStringLiteral("State: Stale after synchronization"));
    d_->stateLabel->setStyleSheet(QStringLiteral("color: #EA580C;"));
    if (!ok) {
      appendJournalLine(QStringLiteral("Synchronization failed: ") + failure());
      setStatus(QStringLiteral("Synchronization failed: %1").arg(failure()));
      playCompletionSound(QStringLiteral("error"));
      finishLiveOutput(QStringLiteral("Failed"));
      return;
    }
    const auto& summary = d_->plan.summary;
    appendJournalLine(
        QStringLiteral("Synchronized: %1 item(s), %2")
            .arg(summary.included)
            .arg(model::qpy_format_size(summary.includedSize)));
    setStatus(d_->compareAfterSync
                  ? QStringLiteral("Synchronization complete: comparing again.")
                  : QStringLiteral(
                        "Synchronization complete: click Compare to refresh results."));
    playCompletionSound(QStringLiteral("success"));
    finishLiveOutput(QStringLiteral("Complete"));
    if (d_->compareAfterSync) startCompare();
    return;
  }
  d_->verifying = false;
  if (!ok) {
    d_->verified = false;
    setStatus(QStringLiteral("Verification failed: %1").arg(failure()));
    playCompletionSound(QStringLiteral("error"));
    notifyVerification(SyncDialog::Outcome::Failed,
                       QStringLiteral("Verification failed: %1").arg(failure()), true);
    return;
  }
  const core::ParseResult parsed = core::parseOutput(
      core::cleanQtNoise(QString::fromLocal8Bit(d_->operationStdout)),
      d_->profile.transfer.mirrorEnabled());
  if (!parsed.error.isEmpty()) {
    d_->verified = false;
    updateStateIcons();
    appendJournalLine(QStringLiteral("Unparsed rsync line: ") +
                      parsed.errorLine.left(500));
    setStatus(QStringLiteral(
                  "Verification failed: could not parse rsync output: %1")
                  .arg(parsed.error));
    playCompletionSound(QStringLiteral("error"));
    notifyVerification(SyncDialog::Outcome::Failed, d_->status->text(), true);
    return;
  }
  // qpy compares the second run without decisions: the rules file already
  // left excluded items out of that run.
  finishVerification(parsed.changes, nullptr, true);
}

void MainWindow::finishVerification(const QVector<core::Change>& actualChanges,
                                    const core::Decisions* decisions,
                                    bool secondDryRun) {
  const core::VerificationLists lists =
      core::planVerificationLists(d_->plan, actualChanges, decisions);
  const core::PlanMismatch mismatch =
      core::comparePlanToChanges(d_->plan, actualChanges, decisions);
  d_->verified = mismatch.valid();
  d_->verifiedByDryRun = d_->verified && secondDryRun;
  updateStateIcons();
  if (d_->verified) {
    const auto& summary = d_->plan.summary;
    appendJournalLine(
        QStringLiteral("Decisions verified, selected: new %1, updated %2, "
                       "metadata %3, deleted %4; %5 %6, %7")
            .arg(summary.creates)
            .arg(summary.updates)
            .arg(summary.metadata)
            .arg(summary.deletions)
            .arg(summary.included)
            .arg(summary.included == 1 ? QStringLiteral("item") : QStringLiteral("items"))
            .arg(model::qpy_format_size(summary.includedSize)));
    setStatus(QStringLiteral("Selected decisions verified."));
    playCompletionSound(QStringLiteral("success"));
    notifyVerification(SyncDialog::Outcome::Verified,
                       QStringLiteral("Selected decisions verified."), secondDryRun);
    return;
  }
  const QStringList reports = writeMismatchReports(lists, mismatch, secondDryRun);
  const QString summary = QStringLiteral("%1 missing, %2 unexpected")
                              .arg(mismatch.missing.size())
                              .arg(mismatch.unexpected.size());
  setStatus(QStringLiteral("Verification found a mismatch: %1.").arg(summary));
  if (reports.isEmpty()) {
    appendJournalLine(QStringLiteral("Could not write the verification mismatch report."));
  } else {
    appendJournalLine(QStringLiteral("Verification mismatch report: %1").arg(reports.at(0)));
    appendJournalLine(QStringLiteral("Full lists for a diff tool: %1 %2")
                          .arg(reports.at(1), reports.at(2)));
  }
  notifyVerification(SyncDialog::Outcome::Mismatch,
                     QStringLiteral("Verification found a mismatch: %1.").arg(summary),
                     secondDryRun);
  // The dialog stays short; the details are a file the user can read,
  // search and compare, not a text box with hundreds of thousands of lines.
  QMessageBox box(d_->syncDialog != nullptr ? static_cast<QWidget*>(d_->syncDialog.data())
                                            : static_cast<QWidget*>(this));
  applyCloseOnlyHints(box);
  box.setIcon(QMessageBox::Warning);
  box.setWindowTitle(QStringLiteral("Verification mismatch"));
  box.setText(secondDryRun
                  ? QStringLiteral(
                        "The second rsync run saw a different set of changes than "
                        "the comparison you reviewed. This is expected on a live "
                        "directory that changes between the two runs. "
                        "Synchronization is not blocked; review before continuing.")
                  : QStringLiteral(
                        "The selected decisions do not match the comparison you "
                        "reviewed. Synchronization is not blocked; review before "
                        "continuing."));
  box.setInformativeText(
      QStringLiteral("%1 item(s).").arg(summary) +
      (secondDryRun ? QStringLiteral(
                          "\n\nRe-compare close to verification to reduce the "
                          "difference, or disable the rsync check in Settings > "
                          "Advanced if the live tree changes too often.")
                    : QString()));
  QPushButton* details = nullptr;
  if (!reports.isEmpty()) {
    details = box.addButton(QStringLiteral("Show Details..."), QMessageBox::ActionRole);
    details->setObjectName(QStringLiteral("mismatch-details"));
    details->setToolTip(reports.at(0));
  }
  QPushButton* ok = box.addButton(QMessageBox::Ok);
  box.setDefaultButton(ok);
  // With a second button Qt picks no escape button, and Esc or closing the
  // window would do nothing.
  box.setEscapeButton(ok);
  playCompletionSound(QStringLiteral("warning"));
  box.exec();
  if (details != nullptr && box.clickedButton() == details) {
    QDesktopServices::openUrl(QUrl::fromLocalFile(reports.at(0)));
  }
}

QStringList MainWindow::writeMismatchReports(const core::VerificationLists& lists,
                                             const core::PlanMismatch& mismatch,
                                             bool secondDryRun) {
  // Temporary reports in the process-wide temp root: a side-by-side report
  // of the differences, and the two full sorted lists for a diff tool. They
  // disappear at app exit; "Show Details..." opens the path while it runs.
  QString profile = QFileInfo(d_->profilePath).completeBaseName();
  if (profile.isEmpty()) profile = d_->logProfile;
  profile = core::paths::sanitizeProfileName(profile);
  const QString directory = core::paths::tempRootPath();
  if (!QDir().mkpath(directory)) return {};
  const QString timestamp =
      QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"));
  const QString otherName =
      secondDryRun ? QStringLiteral("rsync") : QStringLiteral("comparison");
  const QStringList paths{
      core::paths::mismatchReportPath(profile, QStringLiteral("report"), timestamp),
      core::paths::mismatchReportPath(profile, QStringLiteral("plan"), timestamp),
      core::paths::mismatchReportPath(profile, otherName, timestamp)};
  // "path<US>action<US>kind" -> "action, kind" and the path.
  const auto split = [](const QString& key) {
    const QStringList parts = key.split(QChar('\x1f'));
    return parts.size() == 3
               ? std::make_pair(parts[0], parts[1] + QStringLiteral(", ") + parts[2])
               : std::make_pair(key, QString());
  };
  const auto writeList = [&split](const QString& path, const QStringList& keys) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) return false;
    QByteArray out;
    out.reserve(keys.size() * 64);
    for (const QString& key : keys) {
      const auto [itemPath, what] = split(key);
      out += (what.leftJustified(24) + QLatin1Char(' ') + itemPath + QLatin1Char('\n'))
                 .toUtf8();
    }
    return file.write(out) == out.size();
  };
  if (!writeList(paths.at(1), lists.expected) || !writeList(paths.at(2), lists.actual)) {
    return {};
  }
  // One row per path: what the plan does on the left, what the other side
  // does on the right, "-" where a side has nothing for that path.
  std::map<QString, std::pair<QStringList, QStringList>> rows;
  for (const QString& key : mismatch.missing) {
    const auto [itemPath, what] = split(key);
    rows[itemPath].first << what;
  }
  for (const QString& key : mismatch.unexpected) {
    const auto [itemPath, what] = split(key);
    rows[itemPath].second << what;
  }
  QFile report(paths.at(0));
  if (!report.open(QIODevice::WriteOnly | QIODevice::Text)) return {};
  const QString title = secondDryRun ? QStringLiteral("RSYNC") : QStringLiteral("COMPARISON");
  QString text;
  text += QStringLiteral("qt-rsync verification mismatch, %1\n")
              .arg(sessionLogTimestamp());
  text += QStringLiteral("Source:      %1\nDestination: %2\n")
              .arg(d_->profile.source.rsyncOperand(), d_->profile.destination.rsyncOperand());
  text += QStringLiteral("PLAN is what the reviewed decisions synchronize; %1 is %2.\n")
              .arg(title, secondDryRun ? QStringLiteral("what the second rsync dry run reported")
                                       : QStringLiteral("the reviewed comparison"));
  text += QStringLiteral("%1 missing (plan only), %2 unexpected (%3 only), %4 path(s) "
                         "differ.\n")
              .arg(mismatch.missing.size())
              .arg(mismatch.unexpected.size())
              .arg(title.toLower())
              .arg(rows.size());
  text += QStringLiteral("Full lists for a diff tool:\n  %1\n  %2\n\n")
              .arg(paths.at(1), paths.at(2));
  text += QStringLiteral("PLAN").leftJustified(26) + title.leftJustified(26) +
          QStringLiteral("PATH\n");
  text += QString(25, QLatin1Char('-')) + QLatin1Char(' ') + QString(25, QLatin1Char('-')) +
          QLatin1Char(' ') + QString(40, QLatin1Char('-')) + QLatin1Char('\n');
  for (const auto& [itemPath, sides] : rows) {
    const QString left = sides.first.isEmpty() ? QStringLiteral("-")
                                               : sides.first.join(QStringLiteral("; "));
    const QString right = sides.second.isEmpty() ? QStringLiteral("-")
                                                 : sides.second.join(QStringLiteral("; "));
    text += left.leftJustified(25) + QLatin1Char(' ') + right.leftJustified(25) +
            QLatin1Char(' ') + itemPath + QLatin1Char('\n');
  }
  const QByteArray bytes = text.toUtf8();
  if (report.write(bytes) != bytes.size()) return {};
  return paths;
}

void MainWindow::onOperationError(QProcess::ProcessError error) {
  Q_UNUSED(error)
  // Killing a cancelled run reports CrashExit through errorOccurred; the
  // cancelled finished handler owns the UI state.
  if (d_->cancelled) return;
  finishLiveOutput(QStringLiteral("Failed"));
  setOperationControls(false);
  setStatus(QStringLiteral("Operation failed: %1")
                          .arg(d_->operationProcess->errorString()));
  playCompletionSound(QStringLiteral("error"));
}

void MainWindow::cancelOperation() {
  QProcess* target = nullptr;
  if (d_->compareProcess->state() != QProcess::NotRunning) {
    target = d_->compareProcess;
  } else if (d_->operationProcess->state() != QProcess::NotRunning) {
    target = d_->operationProcess;
  } else if (d_->inventoryProcess->state() != QProcess::NotRunning) {
    target = d_->inventoryProcess;
  } else if (d_->destinationInventoryProcess->state() != QProcess::NotRunning) {
    target = d_->destinationInventoryProcess;
  }
  if (target == nullptr) return;
  d_->cancelled = true;
  setOperationControls(false);
  setProgressStatus(QStringLiteral("Cancelling..."));
  target->kill();
}

void MainWindow::playCompletionSound(const QString& kind) {
  if (!d_->soundEnabled) return;
  playCompletionSoundNow(kind);
}

void MainWindow::addFilterPattern(const QString& pattern, const QString& path) {
  const QString text = d_->profile.filterText;
  if (text.split('\n').contains(pattern)) return;
  d_->profile.filterText =
      text.isEmpty() ? pattern
                     : text + QStringLiteral("\n# Added from ") + path +
                           QStringLiteral("\n") + pattern;
  d_->profile.filters = core::filterTextToRules(d_->profile.filterText);
  if (!d_->changes.isEmpty()) {
    // A new filter changes the comparison's result set. Do not let an old
    // plan be synchronized with a filter the user has not compared yet.
    refreshStaleness(QStringLiteral("added the filter %1").arg(pattern));
  } else {
    setStatus(QStringLiteral("Filter added: %1").arg(pattern));
  }
  updateStateIcons();
}

void MainWindow::openDiff(const QString& path) {
  const auto& store = d_->comparison->store();
  const auto found = store.path_to_id.find(path.toStdString());
  const bool isDirectory =
      found != store.path_to_id.end() &&
      found->second < static_cast<int>(store.is_dir.size()) &&
      store.is_dir[found->second] != 0;
  if (path.isEmpty()) {
    QMessageBox::information(this, QStringLiteral("Diff tool unavailable"),
                             QStringLiteral("Choose an item to diff."));
    return;
  }

  // Files and folders can be diffed; endpoints may be local or SSH.
  const bool sourceRemote = d_->profile.source.kind == core::EndpointKind::Ssh;
  const bool destinationRemote =
      d_->profile.destination.kind == core::EndpointKind::Ssh;
  if (sourceRemote && destinationRemote) {
    QMessageBox::information(this, QStringLiteral("Diff tool unavailable"),
                             QStringLiteral("At most one endpoint may be remote."));
    return;
  }

  // Fetch a remote side into a temporary directory before diffing.
  QString source = QDir(d_->profile.source.path).filePath(path);
  QString destination = QDir(d_->profile.destination.path).filePath(path);
  if (sourceRemote || destinationRemote) {
    d_->progress->setRange(0, 0);
    d_->progress->show();
    setProgressStatus(QStringLiteral("Preparing diff for %1...").arg(path));
    QApplication::setOverrideCursor(Qt::WaitCursor);
    QApplication::processEvents();

    // One diff/ directory in the temp root, with a distinct subdirectory per
    // staged file (basename plus a counter when the name repeats).
    const QString base =
        core::paths::diffDirectory() + QLatin1Char('/') + QFileInfo(path).fileName();
    QString stage = base;
    while (QFileInfo::exists(stage)) {
      stage = base + QStringLiteral("-%1").arg(++d_->diffStagingNumber);
    }
    if (!QDir().mkpath(stage)) {
      QApplication::restoreOverrideCursor();
      d_->progress->hide();
      setStatus(QStringLiteral("Could not prepare the diff staging directory."));
      return;
    }
    d_->diffStagingDirs.append(stage);
    const QString target = stage + QLatin1Char('/') + QFileInfo(path).fileName();
    const core::Endpoint& remote =
        sourceRemote ? d_->profile.source : d_->profile.destination;
    const core::ProcessSpec spec =
        core::buildFetchSpec(d_->profile, remote, path, target, d_->rsyncProgram);
    if (!spec.error.isEmpty()) {
      QApplication::restoreOverrideCursor();
      d_->progress->hide();
      setStatus(spec.error);
      QMessageBox::information(this, QStringLiteral("Diff tool unavailable"),
                               spec.error);
      return;
    }
    appendJournalLine(QStringLiteral("$ ") + spec.shellCommand());
    QProcess fetch(this);
    setProcessEnvironment(spec, &fetch);
    fetch.start(spec.program, spec.arguments);
    if (!fetch.waitForFinished(120000) || fetch.exitCode() != 0 ||
        !QFileInfo::exists(target)) {
      const QString detail = QString::fromLocal8Bit(fetch.readAllStandardError())
                                 .trimmed();
      QApplication::restoreOverrideCursor();
      d_->progress->hide();
      QMessageBox::information(
          this, QStringLiteral("Diff tool unavailable"),
          QStringLiteral("Could not fetch %1 from the remote endpoint: %2")
              .arg(path, detail.isEmpty() ? QStringLiteral("rsync failed")
                                          : detail));
      return;
    }
    if (sourceRemote) source = target;
    else destination = target;
    QApplication::restoreOverrideCursor();
    d_->progress->hide();
  }

  // Both files must be available locally before starting the tool.
  if (!QFileInfo::exists(source) || !QFileInfo::exists(destination)) {
    QMessageBox::information(
        this, QStringLiteral("Diff tool unavailable"),
        QStringLiteral("Both sides must have the file. Choose a changed item "
                       "that exists on Source and Destination."));
    return;
  }

  // The first Tools row is the diff tool. An empty command means Git's
  // configured GUI tool or the first installed fallback; otherwise the
  // configured command decides where the two sides go.
  core::ExternalTool diffTool;
  for (const core::ExternalTool& candidate : d_->externalTools) {
    if (candidate.isDiff) {
      diffTool = candidate;
      break;
    }
  }
  QStringList argv;
  QString toolName = diffTool.name.isEmpty() ? QStringLiteral("the diff tool")
                                            : diffTool.name;
  if (diffTool.command.isEmpty()) {
    QString resolveError;
    const core::DiffTool tool = core::resolveDiffTool(&resolveError);
    if (tool.executable.isEmpty()) {
      setStatus(resolveError);
      QMessageBox::information(this, QStringLiteral("Diff tool unavailable"),
                               resolveError);
      return;
    }
    argv = QStringList{tool.executable, source, destination};
    toolName = tool.name;
  } else {
    const core::ToolContext context = core::itemContext(
        path, isDirectory, QFileInfo(source).absolutePath(),
        QFileInfo(destination).absolutePath(), d_->profile.source,
        d_->profile.destination, diffTool.name, diffTool.options);
    QString toolError;
    argv = core::buildToolCommand(diffTool.command,
                                  core::placeholderValues(context), &toolError);
    if (argv.isEmpty() || !toolError.isEmpty()) {
      QMessageBox::information(this, QStringLiteral("Diff tool unavailable"),
                               toolError);
      return;
    }
  }
  if (!launchTool(diffTool, argv, QFileInfo(source).absolutePath())) {
    QMessageBox::information(this, QStringLiteral("Diff tool unavailable"),
                             QStringLiteral("Could not start %1.").arg(argv.first()));
    return;
  }
  setStatus(QStringLiteral("Opened %1 in %2.").arg(path, toolName));
}

bool MainWindow::launchTool(const core::ExternalTool& tool,
                            const QStringList& argv,
                            const QString& workingDirectory) {
  if (argv.isEmpty()) {
    setStatus(QStringLiteral("The tool command is empty."));
    return false;
  }
  const QString name = tool.name.isEmpty() ? argv.first() : tool.name;
  appendJournalLine(QStringLiteral("$ ") + argv.join(QLatin1Char(' ')));

  if (tool.terminal) {
    TerminalInvocation invocation;
    QString error;
    if (!buildTerminalInvocation(argv, &invocation, &error)) {
      setStatus(error);
      return false;
    }
    if (!QProcess::startDetached(invocation.program, invocation.arguments,
                                 workingDirectory)) {
      setStatus(QStringLiteral("Could not start %1.").arg(invocation.program));
      return false;
    }
    setStatus(QStringLiteral("Started %1 in a terminal.").arg(name));
    return true;
  }

  if (tool.journal) {
    auto* process = new QProcess(this);
    if (!workingDirectory.isEmpty()) process->setWorkingDirectory(workingDirectory);
    process->setProcessChannelMode(QProcess::MergedChannels);
    connect(process, &QProcess::readyReadStandardOutput, this,
            [this, process, name]() {
              QByteArray buffer =
                  process->property("journal-buffer").toByteArray();
              buffer += process->readAllStandardOutput();
              int newline = -1;
              while ((newline = buffer.indexOf('\n')) >= 0) {
                const QString line =
                    QString::fromLocal8Bit(buffer.left(newline)).trimmed();
                buffer.remove(0, newline + 1);
                if (!line.isEmpty()) {
                  appendJournalLine(QStringLiteral("%1: %2").arg(name, line));
                }
              }
              process->setProperty("journal-buffer", buffer);
            });
    connect(process,
            QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, process, name](int code, QProcess::ExitStatus status) {
              const QString tail = QString::fromLocal8Bit(
                                       process->property("journal-buffer")
                                           .toByteArray())
                                       .trimmed();
              if (!tail.isEmpty()) {
                appendJournalLine(QStringLiteral("%1: %2").arg(name, tail));
              }
              appendJournalLine(
                  QStringLiteral("%1 finished (%2, exit %3)")
                      .arg(name,
                           status == QProcess::NormalExit
                               ? QStringLiteral("normal")
                               : QStringLiteral("crashed"))
                      .arg(code));
              process->deleteLater();
            });
    process->start(argv.first(), argv.mid(1));
    if (!process->waitForStarted(2000)) {
      appendJournalLine(QStringLiteral("%1 could not start: %2")
                            .arg(name, process->errorString()));
      setStatus(QStringLiteral("Could not start %1").arg(name));
      process->deleteLater();
      return false;
    }
    setStatus(QStringLiteral("Started %1; output goes to the journal.").arg(name));
    return true;
  }

  if (!QProcess::startDetached(argv.first(), argv.mid(1), workingDirectory)) {
    setStatus(QStringLiteral("Could not start %1").arg(name));
    return false;
  }
  setStatus(QStringLiteral("Started %1.").arg(name));
  return true;
}

void MainWindow::runExternalTool(const QString& name, const QString& path,
                                 int pane) {
  core::ExternalTool tool;
  bool found = false;
  for (const core::ExternalTool& candidate : d_->externalTools) {
    if (candidate.name == name && candidate.enabled) {
      tool = candidate;
      found = true;
      break;
    }
  }
  if (!found) return;
  const core::Endpoint& picked = pane == 2 ? d_->profile.destination
                                           : d_->profile.source;
  const core::Endpoint& other = pane == 2 ? d_->profile.source
                                           : d_->profile.destination;
  const auto& store = d_->comparison->store();
  const auto it = store.path_to_id.find(path.toStdString());
  const bool isDirectory =
      it != store.path_to_id.end() &&
      it->second < static_cast<int>(store.is_dir.size()) && store.is_dir[it->second];
  const core::ToolContext context = core::itemContext(
      path, isDirectory, picked.path, other.path, picked, other, tool.name,
      tool.options);
  QString error;
  const QStringList argv = core::buildToolCommand(
      tool.command, core::placeholderValues(context), &error);
  if (argv.isEmpty() || !error.isEmpty()) {
    setStatus(error.isEmpty() ? QStringLiteral("The tool command cannot be used")
                              : error);
    return;
  }
  QString workingDirectory = context.pickedDirectory;
  if (!QFileInfo(workingDirectory).isDir()) workingDirectory.clear();
  launchTool(tool, argv, workingDirectory);
}

void MainWindow::useAsLocation(const QString& path) {
  QString relative = path.trimmed();
  while (relative.endsWith('/')) relative.chop(1);
  while (relative.startsWith('/')) relative.remove(0, 1);
  if (relative.isEmpty() || relative == QLatin1String(".")) return;

  UseAsLocationDialog dialog(relative, d_->source->text(),
                             d_->destination->text(), this);
  if (dialog.exec() != QDialog::Accepted) return;
  const auto joined = [&relative](const QString& text) {
    QString base = text.trimmed();
    while (base.endsWith('/')) base.chop(1);
    return withTrailingSlash(base + QLatin1Char('/') + relative);
  };
  d_->source->setText(joined(d_->source->text()));
  d_->profile.source = core::parseEndpoint(d_->source->text());
  d_->destination->setText(joined(d_->destination->text()));
  d_->profile.destination = core::parseEndpoint(d_->destination->text());
  if (dialog.updateFilters()) {
    d_->profile.filterText =
        core::shortenFilterText(d_->profile.filterText, relative);
    d_->profile.filters = core::filterTextToRules(d_->profile.filterText);
  }

  appendJournalLine(QStringLiteral("STATE stale (locations changed to %1)")
                        .arg(relative));
  refreshStaleness(QStringLiteral("locations changed to %1").arg(relative));
  updateStateIcons();
  if (d_->changes.isEmpty()) {
    setStatus(QStringLiteral("Locations changed to %1. Compare, then Save or Save As "
                             "to persist the profile.")
                  .arg(relative));
  } else if (d_->stale) {
    setStatus(QStringLiteral(
                  "Stale comparison: locations changed to %1. Compare again, "
                  "then Save or Save As to persist the profile.")
                  .arg(relative));
  }
}

bool MainWindow::startupAborted() const {
  return d_->startupAborted;
}

void MainWindow::closeSessionLog() {
  if (d_->logFile != nullptr) {
    d_->logFile->flush();
    delete d_->logFile;
    d_->logFile = nullptr;
  }
  if (d_->rsyncLogFile != nullptr) {
    d_->rsyncLogFile->flush();
    delete d_->rsyncLogFile;
    d_->rsyncLogFile = nullptr;
  }
  d_->logPath.clear();
  updateProfileHeader();
}

QByteArray MainWindow::readStdout(QProcess* process) {
  const auto found = d_->spools.find(process);
  QByteArray bytes;
  if (found != d_->spools.end() && found->second.active()) {
    bytes = found->second.takeNew();
  } else {
    bytes = process->readAllStandardOutput();
  }
  // One-time diagnostic: how long rsync ran before the UI saw its first
  // bytes. With --debug this makes a slow file-list phase distinguishable
  // from a stalled spool reader.
  if (!bytes.isEmpty()) {
    const auto run = d_->rsyncRuns.find(process);
    if (run != d_->rsyncRuns.end() && !run->firstReadReported) {
      run->firstReadReported = true;
      if (core::perfEnabled()) {
        const qint64 elapsed = run->clock.elapsed();
        appendJournalLine(
            QStringLiteral("rsync %1: first stdout read after %2 ms")
                .arg(run->label)
                .arg(elapsed));
        const QByteArray phase =
            QStringLiteral("stdout.first-read.%1")
                .arg(run->label.simplified().replace(QLatin1Char(' '), QLatin1Char('-')))
                .toLocal8Bit();
        core::perfLog(phase.constData(), elapsed);
      }
    }
  }
  return bytes;
}

void MainWindow::countCompareRecords() {
  // Count records on complete lines only; a partial last line waits for the
  // next chunk. The check works on bytes, so nothing is decoded here.
  const char* data = d_->compareBytes.constData();
  const qsizetype size = d_->compareBytes.size();
  qsizetype start = d_->compareScanned;
  for (qsizetype index = start; index < size; ++index) {
    const char character = data[index];
    if (character != '\n' && character != '\r') continue;
    if (index > start &&
        core::looksLikeItemizedRecord(QByteArrayView(data + start, index - start))) {
      if (d_->compareItemsFound == 0 && core::perfEnabled()) {
        const auto run = d_->rsyncRuns.find(d_->compareProcess);
        if (run != d_->rsyncRuns.end() && !run->firstRecordReported) {
          run->firstRecordReported = true;
          const qint64 elapsed = run->clock.elapsed();
          appendJournalLine(
              QStringLiteral("rsync dry run: first itemized record after %1 ms")
                  .arg(elapsed));
          core::perfLog("stdout.first-record.dry-run", elapsed);
        }
      }
      ++d_->compareItemsFound;
    }
    start = index + 1;
  }
  d_->compareScanned = start;
  const bool batchReady =
      d_->compareItemsFound - d_->compareItemsReported >= kCompareProgressBatch;
  const bool timeReady = d_->compareProgressClock.elapsed() >= 250;
  if (d_->compareItemsFound != d_->compareItemsReported &&
      (batchReady || timeReady)) {
    d_->compareItemsReported = d_->compareItemsFound;
    // Progress, not a result: the journal keeps the command, the timing
    // and the summary only.
    setProgressStatus(
        QStringLiteral("Comparing... %1 item(s) found").arg(d_->compareItemsFound));
    d_->compareProgressClock.restart();
  }
}

void MainWindow::startRsyncProcess(QProcess* process, const core::ProcessSpec& spec) {
  // Falls back to the pipe when no spool file can be created. Each run gets a
  // new numbered file in the temp root; it is deleted on detach/finish/cancel.
  const QString path = core::paths::rsyncSpoolPath(++d_->rsyncRunNumber);
  if (d_->spools[process].attach(process, path)) d_->spoolTimer->start();
  process->start(spec.program, spec.arguments);
}

void MainWindow::beginRsyncRun(QProcess* process, const QString& label,
                               const core::ProcessSpec& spec) {
  appendJournalLine(QStringLiteral("$ ") + spec.shellCommand());
  appendJournalLine(QStringLiteral("rsync %1 start clock set.").arg(label));
  Private::RsyncRun run;
  run.label = label;
  run.clock.start();
  d_->rsyncRuns.insert(process, run);
}

RsyncOutputWindow* MainWindow::ensureEmbeddedLogWindow() {
  if (d_->embeddedLogWindow == nullptr) {
    auto* viewer = new RsyncOutputWindow(d_->comparisonStack, true);
    d_->embeddedLogWindow = viewer;
    if (!d_->actionColours.isEmpty()) viewer->setActionColours(d_->actionColours);
    connect(viewer, &RsyncOutputWindow::closed, this,
            [this]() { restoreComparisonFromLog(); });
    connect(viewer, &RsyncOutputWindow::searchStateChanged, this, [this]() {
      if (logDocked()) syncSearchUiFromViewer();
    });
    d_->comparisonStack->addWidget(viewer);
  }
  return d_->embeddedLogWindow;
}

void MainWindow::showEmbeddedLogWindow() {
  auto* viewer = ensureEmbeddedLogWindow();
  d_->logReplacesComparison = true;
  d_->comparisonStack->setCurrentWidget(viewer);
  viewer->show();
  d_->search->setPlaceholderText(QStringLiteral("Search the log..."));
}

void MainWindow::restoreComparisonFromLog() {
  if (d_->comparisonStack == nullptr) return;
  d_->logReplacesComparison = false;
  d_->comparisonStack->setCurrentWidget(d_->comparison);
  d_->search->setPlaceholderText(QStringLiteral("Search the list..."));
  refreshSearchMatches();
}

bool MainWindow::logDocked() const {
  return d_->logReplacesComparison && d_->comparisonStack != nullptr &&
         d_->embeddedLogWindow != nullptr &&
         d_->comparisonStack->currentWidget() == d_->embeddedLogWindow;
}

void MainWindow::adviseInspectComparisonBehindLog(const QString& action) {
  // The comparison was rebuilt while the docked viewer replaced it, so
  // nothing on screen shows the result. Journal it in bold yellow and
  // keep keyboard focus on the viewer, whose Esc closes it.
  if (!logDocked()) return;
  appendAttentionJournalLine(
      QStringLiteral("%1 finished behind the log viewer: close the log "
                     "viewer to inspect the comparison view.")
          .arg(action));
  if (d_->embeddedLogWindow != nullptr) {
    d_->embeddedLogWindow->activateView();
  }
}

bool MainWindow::liveOutputUsesLogViewer() const {
  // The docked live tail and a log-file viewer share one embedded window.
  // Repurposing it while live output keeps streaming would append rsync
  // lines into the opened log.
  return d_->liveOutputRequested && d_->logInsteadOfComparison &&
         d_->liveOutputWindow != nullptr && d_->embeddedLogWindow != nullptr &&
         d_->liveOutputWindow == d_->embeddedLogWindow;
}

void MainWindow::syncSearchUiFromViewer() {
  if (d_->embeddedLogWindow == nullptr) return;
  const bool hasText = !d_->search->text().trimmed().isEmpty();
  const int count = d_->embeddedLogWindow->dockedSearchCount();
  const bool hasMatches = hasText && count > 0;
  d_->searchStatus->setVisible(hasText);
  d_->searchPreviousButton->setVisible(hasMatches);
  d_->searchNextButton->setVisible(hasMatches);
  if (!hasText) {
    d_->searchStatus->clear();
    return;
  }
  d_->searchStatus->setText(
      d_->embeddedLogWindow->dockedSearchStatus());
}

void MainWindow::openLiveOutput(const QString& title,
                                const core::ProcessSpec& spec) {
  if (!d_->liveOutputRequested) return;
  if (d_->logInsteadOfComparison) {
    showEmbeddedLogWindow();
    d_->liveOutputWindow = d_->embeddedLogWindow;
  } else {
    if (d_->liveOutputWindow == nullptr ||
        d_->liveOutputWindow->isEmbedded()) {
      d_->liveOutputWindow = new RsyncOutputWindow(this);
      if (!d_->actionColours.isEmpty()) {
        d_->liveOutputWindow->setActionColours(d_->actionColours);
      }
    }
  }
  d_->liveOutputWindow->setRetainAllOutput(!d_->rawRsyncLogging);
  d_->liveOutputWindow->beginRun(title, spec.shellCommand());
  if (logDocked()) refreshSearchMatches();
}

void MainWindow::appendLiveOutput(const QString& line) {
  if (!d_->liveOutputRequested || d_->liveOutputWindow == nullptr) return;
  if (!(d_->syncing || d_->syncDryRun)) return;
  d_->liveOutputWindow->appendLine(liveOutputDisplayLine(line.trimmed()));
}

void MainWindow::appendLiveOutputLines(const QStringList& lines) {
  if (!d_->liveOutputRequested || d_->liveOutputWindow == nullptr) return;
  if (!(d_->syncing || d_->syncDryRun)) return;
  QStringList display;
  display.reserve(lines.size());
  for (const QString& line : lines) {
    const QString clean = line.trimmed();
    if (!clean.isEmpty()) display.append(liveOutputDisplayLine(clean));
  }
  // A tail view does not need every line of a huge burst; keep the newest
  // chunk (with a marker) instead of letting one flush stall the GUI. With
  // raw rsync logging off this window is the only record, so retain all.
  constexpr int kMaxLiveBatch = 2000;
  if (display.size() > kMaxLiveBatch && d_->rawRsyncLogging) {
    const int skipped = display.size() - kMaxLiveBatch;
    display.remove(0, skipped);
    display.prepend(QStringLiteral("--- skipped %1 line(s) ---").arg(skipped));
  }
  d_->liveOutputWindow->appendLines(display);
}

void MainWindow::finishLiveOutput(const QString& status) {
  if (!d_->liveOutputRequested || d_->liveOutputWindow == nullptr) return;
  d_->liveOutputRequested = false;
  d_->liveOutputWindow->finishRun(status);
}

void MainWindow::viewLogFile(const QString& path, const QString& title) {
  showLogFileView(path, title, false);
}

void MainWindow::showLogFileView(const QString& path, const QString& title,
                                 bool rsyncLoggingDisabled) {
  if (path.isEmpty() || !QFile::exists(path)) {
    setStatus(QStringLiteral("The %1 log has no records yet.").arg(title));
    return;
  }
  if (liveOutputUsesLogViewer()) {
    setStatus(QStringLiteral(
        "Cannot open a log viewer while live output is active; finish or "
        "cancel the synchronization first."));
    return;
  }
  if (d_->logInsteadOfComparison) {
    showEmbeddedLogWindow();
    d_->logViewerWindow = d_->embeddedLogWindow;
  } else {
    if (d_->logViewerWindow == nullptr ||
        d_->logViewerWindow->isEmbedded()) {
      d_->logViewerWindow = new RsyncOutputWindow(this);
      if (!d_->actionColours.isEmpty()) {
        d_->logViewerWindow->setActionColours(d_->actionColours);
      }
    }
  }
  d_->logViewerWindow->showLogFile(title, path, rsyncLoggingDisabled);
  if (logDocked()) refreshSearchMatches();
}

void MainWindow::viewJournalLog() {
  viewLogFile(d_->logPath, QStringLiteral("journal log"));
}

void MainWindow::viewRsyncLog() {
  showLogFileView(core::paths::rsyncLogPath(d_->logProfile),
                  QStringLiteral("rsync log"), !d_->rawRsyncLogging);
}

namespace {

QByteArray rsyncRunToken(const QString& label) {
  if (label == QLatin1String("dry run")) return QByteArrayLiteral("dry-run");
  if (label == QLatin1String("destination listing")) {
    return QByteArrayLiteral("destination-metadata");
  }
  if (label == QLatin1String("source listing")) {
    return QByteArrayLiteral("source-metadata");
  }
  if (label == QLatin1String("synchronization dry run")) {
    return QByteArrayLiteral("synchronization-dry-run");
  }
  if (label == QLatin1String("synchronization (retry)")) {
    return QByteArrayLiteral("synchronization-retry");
  }
  QByteArray token = label.toUtf8();
  token.replace(' ', '-');
  token.replace('(', '-');
  token = token.split(')').join(QByteArray());
  return token;
}

bool fileEndsWithBlankLine(QFile* file) {
  const qint64 size = file->size();
  if (size < 2) return false;
  if (!file->seek(size - 2)) return false;
  const QByteArray tail = file->read(2);
  file->seek(size);
  return tail == QByteArrayLiteral("\n\n");
}

}  // namespace

void MainWindow::recordRsyncOutput(QProcess* process, const QByteArray& bytes) {
  if (bytes.isEmpty() || !d_->rawRsyncLogging) return;
  const auto found = d_->rsyncRuns.find(process);
  if (found == d_->rsyncRuns.end()) return;
  if (!shouldLogRsyncRun(found->label)) return;
  if (d_->rsyncLogFile == nullptr) {
    // Derived from the profile name, not from the session journal's filename:
    // the journal can be disabled while raw rsync logging stays on.
    const QString path = core::paths::rsyncLogPath(d_->logProfile);
    QFileInfo(path).absoluteDir().mkpath(QStringLiteral("."));
    d_->rsyncLogFile = new QFile(path, this);
    if (!d_->rsyncLogFile->open(QIODevice::ReadWrite | QIODevice::Append |
                                QIODevice::Text)) {
      delete d_->rsyncLogFile;
      d_->rsyncLogFile = nullptr;
      d_->rawRsyncLogging = false;
      appendJournalLine(QStringLiteral("Could not open the rsync log; raw output is not logged."));
      return;
    }
  }
  // Complete lines only. One block header per rsync run keeps the raw lines
  // exactly as rsync printed them and makes the file much smaller.
  QByteArray& partial = found->partial;
  partial += bytes;
  QByteArray out;
  if (!found->headerWritten) {
    if (d_->rsyncLogFile->size() > 0 &&
        !fileEndsWithBlankLine(d_->rsyncLogFile)) {
      out += '\n';
    }
    out += QByteArrayLiteral("[qt-rsync:");
    out += rsyncRunToken(found->label);
    out += QByteArrayLiteral(":start] ");
    out += QDateTime::currentDateTime().toString(Qt::ISODateWithMs).toUtf8();
    out += '\n';
    found->headerWritten = true;
  }
  qsizetype start = 0;
  for (qsizetype index = 0; index < partial.size(); ++index) {
    const char character = partial.at(index);
    if (character != '\n' && character != '\r') continue;
    if (index > start) {
      out += QByteArrayView(partial.constData() + start, index - start);
      out += '\n';
      ++found->records;
    }
    start = index + 1;
  }
  partial.remove(0, start);
  if (!out.isEmpty()) {
    d_->rsyncLogFile->write(out);
    d_->rsyncLogFile->flush();
    checkLogSizes();
  }
}

void MainWindow::endRsyncRun(QProcess* process) {
  const auto found = d_->rsyncRuns.find(process);
  if (found == d_->rsyncRuns.end()) return;
  if (!found->partial.isEmpty()) recordRsyncOutput(process, QByteArrayLiteral("\n"));
  if (found->headerWritten && d_->rsyncLogFile != nullptr) {
    const QString finish =
        QStringLiteral("[qt-rsync:%1:finish] %2 [finished in %3s]\n\n")
            .arg(QString::fromUtf8(rsyncRunToken(found->label)),
                 QDateTime::currentDateTime().toString(Qt::ISODateWithMs),
                 QString::number(found->clock.elapsed() / 1000.0, 'f', 2));
    d_->rsyncLogFile->write(finish.toUtf8());
  }
  if (d_->rsyncLogFile != nullptr) d_->rsyncLogFile->flush();
  appendJournalLine(QStringLiteral("rsync %1 finished in %2 s.")
                        .arg(found->label)
                        .arg(found->clock.elapsed() / 1000.0, 0, 'f', 2));
  if (found->records > 0 && d_->rsyncLogFile != nullptr) {
    appendJournalLine(QStringLiteral("%1 rsync record(s) written to %2.")
                          .arg(QLocale().toString(found->records),
                               d_->rsyncLogFile->fileName()));
  }
  d_->rsyncRuns.erase(found);
}

void MainWindow::reportListingProgress(QProcess* process, const QByteArray& bytes,
                                       const QString& format) {
  d_->listingBytes[process] += bytes;
  d_->listingLines[process] += bytes.count('\n');
  if (d_->listingProgressClock.isValid() && d_->listingProgressClock.elapsed() < 250) {
    return;
  }
  d_->listingProgressClock.restart();
  setProgressStatus(format.arg(QLocale().toString(d_->listingLines.value(process))));
}

void MainWindow::openSessionLog(const QString& name) {
  closeSessionLog();
  core::storage::Settings settings;
  // One sanitized profile basename drives every filename, including the raw
  // rsync log opened independently by recordRsyncOutput().
  d_->logProfile = core::paths::sanitizeProfileName(name);
  d_->logPath = core::paths::appLogPath(d_->logProfile);
  d_->logSizeWarned = false;
  refreshDiagnosticsSettings();
  if (d_->noLogFileForLaunch ||
      !settings.value(QStringLiteral("logging/enabled"), true).toBool()) {
    return;
  }
  QFileInfo(d_->logPath).absoluteDir().mkpath(QStringLiteral("."));
  d_->logFile = new QFile(d_->logPath, this);
  if (d_->logFile->open(QIODevice::Append | QIODevice::Text)) {
    d_->logFile->write((QStringLiteral("\n===== qt-rsync session %1 =====\n")
                               .arg(sessionLogTimestamp())).toUtf8());
    d_->logFile->flush();
  }
  updateOpenButtonStates();
  updateProfileHeader();
}

void MainWindow::promoteTempProfile(const QString& newName) {
  if (!d_->tempProfile) return;
  const QString oldName = QFileInfo(d_->profilePath).completeBaseName();
  closeSessionLog();
  const auto rename = [](const QString& from, const QString& to) {
    if (from != to && QFile::exists(from)) {
      QFile::remove(to);
      QFile::rename(from, to);
    }
  };
  rename(core::paths::appLogPath(oldName), core::paths::appLogPath(newName));
  rename(core::paths::rsyncLogPath(oldName), core::paths::rsyncLogPath(newName));
  QFile::remove(d_->profilePath);
  QFile::remove(d_->profilePath + QStringLiteral(".lock"));
  d_->profileLock.reset();
  d_->tempProfile = false;
  openSessionLog(newName);
  d_->baselineProfile = d_->profile;
  d_->hasBaseline = true;
}

void MainWindow::discardTempProfile() {
  if (!d_->tempProfile) return;
  const QString name = QFileInfo(d_->profilePath).completeBaseName();
  closeSessionLog();
  QFile::remove(core::paths::appLogPath(name));
  QFile::remove(core::paths::rsyncLogPath(name));
  QFile::remove(d_->profilePath);
  QFile::remove(d_->profilePath + QStringLiteral(".lock"));
  d_->profileLock.reset();
  d_->profilePath.clear();
  d_->tempProfile = false;
}

void MainWindow::setProfilePath(const QString& path) {
  d_->profilePath = path;
  if (!d_->tempProfile) {
    core::storage::setCurrentProfilePath(path);
    openSessionLog(QFileInfo(path).completeBaseName());
  }
  d_->profileButton->setText(QFileInfo(path).completeBaseName());
  updateStateIcons();
}

void MainWindow::applyLoadedProfile(const core::SyncProfile& profile,
                                    const QString& diagnostic) {
  // One place shows a loaded profile, like qpy's _apply_profile: locations,
  // toolbar controls and the unmodified-profile baseline. A load diagnostic
  // is journaled once; the profile itself is neither converted nor re-saved.
  if (!diagnostic.isEmpty()) appendJournalLine(diagnostic);
  d_->profile = profile;
  if (d_->profile.backup.directory.trimmed().isEmpty()) {
    d_->profile.backup.enabledFlag = false;
  }
  resetFuzzyTreeState();
  d_->suppressLocationStale = true;
  d_->source->setText(d_->profile.source.rsyncOperand());
  d_->destination->setText(d_->profile.destination.rsyncOperand());
  d_->suppressLocationStale = false;
  d_->baselineProfile = d_->profile;
  d_->hasBaseline = true;
  syncProfileControls();
  if (d_->changes.isEmpty()) {
    d_->locationBaselineSource = d_->source->text();
    d_->locationBaselineDestination = d_->destination->text();
  } else {
    // A comparison is on screen: it is stale if it compared other locations.
    onLocationChanged();
  }
}

void MainWindow::loadProfileFile(const QString& path, bool automatic) {
  if (d_->tempProfile) discardTempProfile();
  QString diagnostic;
  const core::SyncProfile profile = core::storage::loadProfile(path, &diagnostic);
  applyLoadedProfile(profile, diagnostic);
  setProfilePath(path);
  if (automatic) {
    setStatus(QStringLiteral("Profile loaded automatically: %1")
                  .arg(QFileInfo(path).completeBaseName()));
  } else {
    setStatus(
        QStringLiteral("Profile loaded: %1").arg(QFileInfo(path).fileName()));
  }
}

bool MainWindow::openTemporaryProfileCopy(const QString& original, QString name) {
  // Used by both locked-profile prompts (startup and Load...).
  if (name.isEmpty()) name = QFileInfo(original).completeBaseName() + QStringLiteral("~tmp");
  if (!name.endsWith(QLatin1String(".json"))) name += QLatin1String(".json");
  const QString path = core::paths::profilesDirectory() + '/' + name;
  auto tempLock = std::make_unique<core::storage::FileLock>(path, 0);
  if (!tempLock->acquire()) {
    setStatus(QStringLiteral("Temporary profile name is locked."));
    return false;
  }
  QString diagnostic;
  const core::SyncProfile profile =
      core::storage::loadProfile(original, &diagnostic);
  core::storage::saveProfile(path, profile);
  d_->profileLock = std::move(tempLock);
  d_->tempProfile = true;
  applyLoadedProfile(profile, diagnostic);
  d_->profilePath = path;
  d_->profileButton->setText(QFileInfo(path).completeBaseName() +
                             QStringLiteral(" (temporary)"));
  openSessionLog(QFileInfo(path).completeBaseName());
  updateStateIcons();
  setStatus(QStringLiteral("Using temporary profile: %1").arg(QFileInfo(path).fileName()));
  return true;
}

QString MainWindow::resolveProfileArgument(const QString& value) const {
  const QString text = value.trimmed();
  if (text.isEmpty()) return {};
  QString expanded = text;
  if (expanded.startsWith(QStringLiteral("~/"))) {
    expanded = QDir::homePath() + expanded.mid(1);
  }
  const QFileInfo direct(expanded);
  if (direct.isFile()) return direct.absoluteFilePath();
  QString name = text;
  if (!name.endsWith(QStringLiteral(".json"))) {
    name += QStringLiteral(".json");
  }
  const QString candidate = core::paths::profilesDirectory() + '/' +
                            QFileInfo(name).fileName();
  return QFile::exists(candidate) ? candidate : QString();
}

bool MainWindow::openProfilePath(const QString& path, bool automatic) {
  d_->profileLock.reset();
  auto lock = std::make_unique<core::storage::FileLock>(path, 0);
  if (lock->acquire()) {
    d_->profileLock = std::move(lock);
    loadProfileFile(path, automatic);
    return true;
  }
  const QString suggested = QFileInfo(path).completeBaseName() +
                            QStringLiteral("~tmp");
  auto result = promptLockedProfile(this, path, suggested);
  switch (result.choice) {
    case LockedChoice::Quit:
      d_->startupAborted = true;
      return false;
    case LockedChoice::UseOriginal:
      d_->profileLock = std::move(result.lock);
      loadProfileFile(path, automatic);
      return true;
    case LockedChoice::Temporary:
      openTemporaryProfileCopy(path, result.name);
      return true;
  }
  return false;
}

bool MainWindow::openProfileArgument(const QString& value, bool automatic) {
  const QString path = resolveProfileArgument(value);
  if (path.isEmpty()) {
    appendJournalLine(QStringLiteral("Profile not found: %1; using defaults.")
                          .arg(value));
    return false;
  }
  return openProfilePath(path, automatic);
}

void MainWindow::openDefaultProfile() {
  if (!confirmProfileSwitch(QStringLiteral("loading the default profile"))) {
    return;
  }
  const QString path =
      core::paths::profilesDirectory() + QStringLiteral("/default.json");
  if (!QFile::exists(path)) {
    core::storage::saveProfile(path, core::SyncProfile());
  }
  openProfilePath(path);
}

bool MainWindow::openStartupTemporaryProfile(const app::StartupOptions& options) {
  QString original;
  const QString requested = options.profile.trimmed();
  if (!requested.isEmpty()) {
    original = resolveProfileArgument(requested);
    if (original.isEmpty() &&
        requested != QLatin1String("default") &&
        requested != QLatin1String("default.json")) {
      appendJournalLine(
          QStringLiteral("Profile not found: %1; using defaults.").arg(requested));
    }
  }
  if (original.isEmpty()) {
    original =
        core::paths::profilesDirectory() + QStringLiteral("/default.json");
  }
  if (!QFile::exists(original)) {
    original = d_->tempRoot + QStringLiteral("/default.json");
    QFileInfo(original).absoluteDir().mkpath(QStringLiteral("."));
    core::storage::saveProfile(original, core::SyncProfile());
  }
  const QString tempName = QFileInfo(original).completeBaseName() +
                           QStringLiteral("~tmp");
  if (!openTemporaryProfileCopy(original, tempName)) {
    const QString fallback = tempName + QString::number(
        QCoreApplication::applicationPid());
    if (!openTemporaryProfileCopy(original, fallback)) {
      applyLoadedProfile(core::SyncProfile(), QString());
      return false;
    }
  }
  appendJournalLine(
      QStringLiteral("Command-line options use temporary profile %1 based on %2.")
          .arg(QFileInfo(d_->profilePath).fileName(),
               QFileInfo(original).fileName()));
  return true;
}

void MainWindow::updateBackupStatus() {
  // Journal what a sync would do to the backup folder (and any problem with
  // it), once per distinct message, as qpy does. Disabled backups say
  // nothing.
  // The endpoints as shown: the profile's own are only updated by Compare.
  core::SyncProfile shown = d_->profile;
  if (core::endpointParseError(d_->destination->text()).isEmpty() &&
      !d_->destination->text().trimmed().isEmpty()) {
    shown.destination = core::parseEndpoint(d_->destination->text());
  }
  const core::BackupDirectoryStatus status = core::inspectBackupDirectory(shown);
  if (status.state == core::BackupDirectoryState::Disabled) {
    d_->lastBackupMessage.clear();
    return;
  }
  QStringList parts;
  for (const QString& message : core::validateProfile(shown)) {
    if (!message.startsWith(QLatin1String("backup."))) continue;
    QString text = message.section(QStringLiteral(": "), 1);
    if (!text.isEmpty()) text[0] = text[0].toUpper();
    parts << text + QLatin1Char('.');
  }
  parts << status.message;
  const QString text = parts.join(QLatin1Char(' '));
  if (text == d_->lastBackupMessage) return;
  d_->lastBackupMessage = text;
  appendJournalLine(text);
}

void MainWindow::syncProfileControls() {
  // The toolbar shows the profile's method and inventory choice. Loading a
  // profile used to leave both controls as they were, so a Mirror profile
  // compared and synchronized as Mirror while the selector said Update.
  const int index = d_->mode->findData(static_cast<int>(d_->profile.transfer.mode));
  if (index >= 0 && index != d_->mode->currentIndex()) {
    const bool blocked = d_->mode->blockSignals(true);
    d_->mode->setCurrentIndex(index);
    d_->mode->blockSignals(blocked);
  }
  const bool blocked = d_->inventoryAfter->blockSignals(true);
  d_->inventoryAfter->setChecked(d_->profile.inventoryAfterCompare);
  d_->inventoryAfter->blockSignals(blocked);
  updateStateIcons();
  updateBackupStatus();
}

void MainWindow::restoreProfile() {
  const QString current = core::storage::currentProfilePath();
  if (current.isEmpty() || !QFile::exists(current)) {
    setStatus(QStringLiteral("No profile loaded"));
    return;
  }
  auto lock = std::make_unique<core::storage::FileLock>(current, 0);
  if (lock->acquire()) {
    d_->profileLock = std::move(lock);
    loadProfileFile(current, true);
    return;
  }
  const QString suggested = QFileInfo(current).completeBaseName() +
                            QStringLiteral("~tmp");
  auto result = promptLockedProfile(this, current, suggested);
  switch (result.choice) {
    case LockedChoice::Quit:
      d_->startupAborted = true;
      return;
    case LockedChoice::UseOriginal:
      d_->profileLock = std::move(result.lock);
      loadProfileFile(current);
      return;
    case LockedChoice::Temporary:
      openTemporaryProfileCopy(current, result.name);
      return;
  }
}

void MainWindow::saveProfileAs() {
  const QString path = QFileDialog::getSaveFileName(
      this, QStringLiteral("Save Profile"),
      core::paths::profilesDirectory() + QStringLiteral("/profile.json"),
      QStringLiteral("JSON (*.json)"));
  if (path.isEmpty()) return;
  d_->profileLock.reset();
  auto lock = std::make_unique<core::storage::FileLock>(path, 0);
  if (!lock->acquire()) {
    setStatus(QStringLiteral("That profile is open in another instance."));
    return;
  }
  promoteTempProfile(QFileInfo(path).completeBaseName());
  d_->tempProfile = false;
  core::storage::saveProfile(path, d_->profile);
  d_->profileLock = std::move(lock);
  setProfilePath(path);
  // A freshly saved file is the new baseline; otherwise closing immediately
  // would ask to save the profile we just wrote.
  d_->baselineProfile = d_->profile;
  d_->hasBaseline = true;
  updateStateIcons();
  setStatus(QStringLiteral("Profile saved: %1").arg(QFileInfo(path).fileName()));
}

void MainWindow::saveCurrentProfile() {
  if (d_->profilePath.isEmpty()) {
    const auto answer = QMessageBox::question(
        this, QStringLiteral("Save profile"),
        QStringLiteral("No profile is open. Save the current settings as a "
                       "new profile?"),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (answer == QMessageBox::Yes) saveProfileAs();
    return;
  }
  const bool modified = profileIsModified();
  QMessageBox box(this);
  applyCloseOnlyHints(box);
  box.setWindowTitle(QStringLiteral("Save profile"));
  box.setText(
      QStringLiteral("Profile: %1\nState: %2\n\nSave the current profile settings?")
          .arg(QFileInfo(d_->profilePath).fileName(),
               modified ? QStringLiteral("Changed") : QStringLiteral("Unchanged")));
  auto* save = box.addButton(QStringLiteral("Save"), QMessageBox::AcceptRole);
  box.addButton(QStringLiteral("Cancel"), QMessageBox::RejectRole);
  box.setDefaultButton(save);
  box.exec();
  if (box.clickedButton() != save) return;
  writeCurrentProfile();
}

void MainWindow::writeCurrentProfile() {
  core::storage::saveProfile(d_->profilePath, d_->profile);
  setProfilePath(d_->profilePath);
  d_->baselineProfile = d_->profile;
  d_->hasBaseline = true;
  updateStateIcons();
  setStatus(QStringLiteral("Profile saved"));
}

bool MainWindow::confirmProfileSwitch(const QString& action) {
  if (d_->tempProfile || !profileIsModified()) return true;
  const QString name =
      d_->profilePath.isEmpty()
          ? QStringLiteral("(no profile file)")
          : QFileInfo(d_->profilePath).fileName();
  const QString question =
      QStringLiteral("Profile: %1\n\nThis profile has unsaved changes. "
                     "Save them before %2?")
          .arg(name, action);
  switch (askSaveProfile(this, question, !d_->profilePath.isEmpty())) {
    case SaveChoice::Save:
      writeCurrentProfile();
      return true;
    case SaveChoice::SaveAs:
      saveProfileAs();
      return !profileIsModified();
    case SaveChoice::Discard:
      return true;
    case SaveChoice::Cancel:
      return false;
  }
  return false;
}

void MainWindow::loadProfile() {
  if (!confirmProfileSwitch(QStringLiteral("loading another profile"))) return;
  discardTempProfile();
  const QString path = QFileDialog::getOpenFileName(
      this, QStringLiteral("Load Profile"), core::paths::profilesDirectory(),
      QStringLiteral("JSON (*.json)"));
  if (path.isEmpty()) return;
  auto lock = std::make_unique<core::storage::FileLock>(path, 0);
  if (!lock->acquire()) {
    auto result = promptLockedProfile(this, path,
                                            QFileInfo(path).completeBaseName() +
                                                QStringLiteral("~tmp"));
    if (result.choice == LockedChoice::Quit) return;
    if (result.choice == LockedChoice::UseOriginal) {
      discardTempProfile();
      d_->profileLock = std::move(result.lock);
      loadProfileFile(path);
      return;
    }
    openTemporaryProfileCopy(path, result.name);
    return;
  }
  d_->profileLock = std::move(lock);
  d_->tempProfile = false;
  loadProfileFile(path);
}

void MainWindow::resetProfile() {
  if (!confirmProfileSwitch(QStringLiteral("resetting the profile"))) return;
  d_->hasBaseline = false;
  discardTempProfile();
  closeSessionLog();
  d_->profileLock.reset();
  d_->profilePath.clear();
  d_->tempProfile = false;
  core::storage::setCurrentProfilePath(QString());
  d_->profileButton->setText(QStringLiteral("Profile"));
  d_->source->clear();
  d_->destination->clear();
  d_->profile = core::SyncProfile{};
  d_->profile.backup.enabledFlag = false;
  syncProfileControls();
  setStatus(QStringLiteral("Profile reset"));
}

void MainWindow::applyActionColours() {
  static const QStringList defaults{
      QStringLiteral("#208020"), QStringLiteral("#eab308"),
      QStringLiteral("#7c3aed"), QStringLiteral("#ef4444"),
      QStringLiteral("#a05020")};
  core::storage::Settings settings;
  const QStringList keys = core::storage::actionColourKeys();
  QVector<QString> colours;
  for (int index = 0; index < keys.size(); ++index) {
    const QString value =
        settings
            .value(QStringLiteral("colours/actions/") + keys.at(index),
                   defaults.at(index))
            .toString();
    // An empty value is the user's "do not mark this action" choice.
    colours.append(value);
  }
  d_->actionColours = colours;
  if (d_->comparison != nullptr) d_->comparison->setActionColours(colours);
  if (d_->filterBar != nullptr) d_->filterBar->setActionColours(colours);
  if (d_->overview != nullptr) d_->overview->setActionColours(colours);
  if (d_->liveOutputWindow != nullptr) {
    d_->liveOutputWindow->setActionColours(colours);
  }
  if (d_->logViewerWindow != nullptr) {
    d_->logViewerWindow->setActionColours(colours);
  }
  if (d_->embeddedLogWindow != nullptr) {
    d_->embeddedLogWindow->setActionColours(colours);
  }
}

void MainWindow::applySizeFormat() {
  core::storage::Settings settings;
  model::SizeFormatSettings& format = model::sizeFormatSettings();
  format.binary =
      settings.value(QStringLiteral("sizes/binary"), false).toBool();
  format.decimals =
      qBound(0, settings.value(QStringLiteral("sizes/decimals"), 2).toInt(), 3);
  const int storedLength =
      settings.contains(QStringLiteral("sizes/max_length"))
          ? settings.value(QStringLiteral("sizes/max_length"), 4).toInt()
          : settings.contains(QStringLiteral("sizes/max_digits"))
                ? settings.value(QStringLiteral("sizes/max_digits"), 4).toInt() + 1
                : 4;
  format.maxLength = qBound(3, storedLength, 8);
  format.space = settings.value(QStringLiteral("sizes/space"), true).toBool();
  format.italicUnits =
      settings.value(QStringLiteral("sizes/italic_units"), false).toBool();
  // Repaint the comparison sizes under the new format and rebuild the
  // overview (tree sizes, stats strip and the Total row's Δ label).
  if (d_->comparison != nullptr) {
    d_->comparison->setActionColours(d_->actionColours);
  }
  if (d_->overview != nullptr && d_->comparison != nullptr) {
    d_->overview->rebuild(d_->comparison->store());
  }
}

void MainWindow::applyLayoutMode(const QString& mode) {
  if (d_->mainSplitter == nullptr || d_->logPanel == nullptr ||
      d_->logSplitter == nullptr || d_->overview == nullptr) {
    return;
  }
  // Remember the visible width before reparenting so all layouts keep the
  // overview at the same size.
  if (d_->overview->isVisible() && d_->overview->width() > 0) {
    d_->overviewWidth = d_->overview->width();
  }
  d_->layoutMode = mode;
  if (mode == QLatin1String("focus")) {
    d_->mainSplitter->setOrientation(Qt::Vertical);
    d_->logPanel->hide();
    d_->overview->hide();
    d_->mainSplitter->setSizes({1, 0});
    return;
  }
  if (mode == QLatin1String("wide")) {
    d_->mainSplitter->setOrientation(Qt::Horizontal);
    d_->logPanel->hide();
    d_->mainSplitter->addWidget(d_->overview);
    d_->overview->setFixedWidth(d_->overviewWidth);
    d_->overview->show();
    // The hidden log panel still occupies a splitter index, so give it zero.
    d_->mainSplitter->setSizes({600, 0, d_->overviewWidth});
    return;
  }
  d_->mainSplitter->setOrientation(Qt::Vertical);
  if (d_->overview->parentWidget() != d_->logSplitter) {
    d_->logSplitter->addWidget(d_->overview);
  }
  d_->overview->setMinimumWidth(0);
  d_->overview->setMaximumWidth(16777215);
  d_->logPanel->show();
  d_->overview->show();
  d_->logSplitter->setStretchFactor(0, 1);
  d_->logSplitter->setStretchFactor(1, 0);
  const int total = qMax(d_->logSplitter->width(), d_->overviewWidth + 100);
  d_->logSplitter->setSizes({total - d_->overviewWidth, d_->overviewWidth});
  d_->overviewWidth = d_->logSplitter->sizes().value(1, d_->overviewWidth);
  d_->mainSplitter->setSizes({500, 280});
}

void MainWindow::restoreWindowState() {
  core::storage::Settings settings;
  const QList<int> geometry = core::storage::decodeIntList(
      settings.value(QStringLiteral("main-window/geometry")).toString());
  if (geometry.size() == 4) {
    setGeometry(geometry.at(0), geometry.at(1), geometry.at(2), geometry.at(3));
  }
  if (settings.value(QStringLiteral("main-window/maximized"), false).toBool()) {
    showMaximized();
  }
  const QString mode =
      settings.value(QStringLiteral("main-window/layout-mode"),
                     QStringLiteral("normal"))
          .toString();
  const QList<int> logSplitter = core::storage::decodeIntList(
      settings.value(QStringLiteral("main-window/log-splitter")).toString());
  // Seed the remembered overview width from the saved split so every
  // layout (including wide, which fixes the overview width) restores
  // the size the user chose. The saved split itself is applied verbatim
  // below: an earlier build capped it at 480px on every startup, which
  // silently discarded any wider choice.
  if (logSplitter.size() == 2) d_->overviewWidth = logSplitter.at(1);
  applyLayoutMode(mode);
  const QList<int> splitter = core::storage::decodeIntList(settings.value(
      QStringLiteral("main-window/layout-state-") +
      (d_->layoutMode.isEmpty() ? QStringLiteral("normal") : d_->layoutMode))
                                                                 .toString());
  if (!splitter.isEmpty()) d_->mainSplitter->setSizes(splitter);
  // The saved journal/overview pair only applies in the normal layout;
  // in wide/focus the overview lives elsewhere (its width comes from
  // overviewWidth above).
  if (d_->layoutMode == QStringLiteral("normal") && logSplitter.size() == 2) {
    d_->logSplitter->setSizes(logSplitter);
  }
  if (d_->overview != nullptr) {
    d_->overview->setColumnWidths(core::storage::decodeIntList(
        settings.value(QStringLiteral("main-window/overview-columns"))
            .toString()));
  }
  if (d_->comparison != nullptr) {
    d_->comparison->setSourceColumnWidths(core::storage::decodeIntList(
        settings.value(QStringLiteral("main-window/comparison-columns-source"))
            .toString()));
    d_->comparison->setDestinationColumnWidths(core::storage::decodeIntList(
        settings
            .value(QStringLiteral(
                "main-window/comparison-columns-destination"))
            .toString()));
  }
}

void MainWindow::saveWindowState() {
  core::storage::Settings settings;
  const QRect rect = geometry();
  settings.setValue(QStringLiteral("main-window/geometry"),
                    core::storage::encodeIntList(
                        {rect.x(), rect.y(), rect.width(), rect.height()}));
  settings.setValue(QStringLiteral("main-window/maximized"),
                    isMaximized());
  settings.setValue(QStringLiteral("main-window/layout-mode"), d_->layoutMode);
  settings.setValue(
      QStringLiteral("main-window/layout-state-") + d_->layoutMode,
      core::storage::encodeIntList(d_->mainSplitter->sizes()));
  // Only the normal layout has the overview inside the log splitter;
  // saving its sizes in wide/focus (one or zero visible children) would
  // overwrite the good pair with a one-element list.
  if (d_->layoutMode == QStringLiteral("normal")) {
    settings.setValue(QStringLiteral("main-window/log-splitter"),
                      core::storage::encodeIntList(d_->logSplitter->sizes()));
  }
  if (d_->overview != nullptr) {
    settings.setValue(
        QStringLiteral("main-window/overview-columns"),
        core::storage::encodeIntList(d_->overview->columnWidths()));
  }
  if (d_->comparison != nullptr) {
    settings.setValue(QStringLiteral(
                          "main-window/comparison-columns-source"),
                      core::storage::encodeIntList(
                          d_->comparison->sourceColumnWidths()));
    settings.setValue(QStringLiteral(
                          "main-window/comparison-columns-destination"),
                      core::storage::encodeIntList(
                          d_->comparison->destinationColumnWidths()));
  }
  settings.sync();
}

void MainWindow::queueSetting(const QString& key, const QVariant& value) {
  d_->pendingSettings.insert(key, value);
  d_->settingsTimer->start();
}

void MainWindow::refreshDiagnosticsSettings() {
  core::storage::Settings settings;
  // One knob; --debug only overrides it for this launch, without writing
  // settings.
  const bool diagnostics =
      settings.value(QStringLiteral("logging/timing"), false).toBool() ||
      d_->debugForLaunch;
  core::setPerfEnabled(diagnostics);
  core::setPerfLogPath(d_->noLogFileForLaunch ? QByteArray()
                                             : d_->logPath.toLocal8Bit());
  // Diagnostics are also shown in the journal; appendJournalLine writes the
  // same line to the session log, so the sink must not double-log.
  core::setPerfSink([this](const QString& line) { appendJournalLine(line); });
  // The raw rsync log is a separate checkbox but requires the session journal.
  // --no-log-file turns both off for the launch.
  d_->rsyncLogEnabledBySettings =
      !d_->noLogFileForLaunch &&
      settings.value(QStringLiteral("logging/enabled"), true).toBool() &&
      settings.value(QStringLiteral("logging/rsync_output"), false).toBool();
  d_->rsyncLogCompare =
      settings.value(QStringLiteral("logging/rsync_compare"), true).toBool();
  d_->rsyncLogMetadata = settings
                             .value(QStringLiteral("logging/rsync_metadata"), true)
                             .toBool();
  d_->rsyncLogSynchronization =
      settings.value(QStringLiteral("logging/rsync_synchronization"), true)
          .toBool();
  d_->rsyncLogVerification =
      settings.value(QStringLiteral("logging/rsync_verification"), true).toBool();
  d_->rawRsyncLogging = d_->rsyncLogEnabledBySettings;
  d_->logSizeWarningMb =
      settings.value(QStringLiteral("logging/size_warning_mb"), 1024).toInt();
}

void MainWindow::resetFuzzyTreeState() {
  d_->fuzzyTreeUnavailable = false;
  d_->fuzzyTreeExtendedUnavailable = false;
  d_->fuzzyTreeLinkUnavailable = false;
  d_->fuzzyTreeRequested = false;
  d_->fuzzyTreeExtendedRequested = false;
  d_->fuzzyTreeLinkRequested = false;
  d_->fuzzyTreeRetriedStages.clear();
}

void MainWindow::resolveFuzzyTree(bool* tree, bool* extended, bool* link) const {
  if (tree != nullptr) *tree = false;
  if (extended != nullptr) *extended = false;
  if (link != nullptr) *link = false;
  const auto& transfer = d_->profile.transfer;
  if (!transfer.fuzzyTree || d_->fuzzyTreeUnavailable) return;
  const auto capabilities = core::capabilities::fuzzyTreeCapabilities(d_->rsyncProgram);
  if (!capabilities.tree) return;
  if (tree != nullptr) *tree = true;
  if (extended != nullptr) {
    *extended = capabilities.extended && !d_->fuzzyTreeExtendedUnavailable;
  }
  if (link != nullptr) {
    *link = transfer.fuzzyTreeLink && capabilities.link &&
            !d_->fuzzyTreeLinkUnavailable &&
            !d_->fuzzyTreeExtendedUnavailable;
  }
}

bool MainWindow::fuzzyTreeEnabled() const {
  bool tree = false;
  resolveFuzzyTree(&tree, nullptr, nullptr);
  return tree;
}

bool MainWindow::fuzzyTreeStageActive(const QString& stage) const {
  if (stage == QLatin1String("fuzzy-tree-link")) return d_->fuzzyTreeLinkRequested;
  if (stage == QLatin1String("fuzzy-tree-extended")) {
    return d_->fuzzyTreeExtendedRequested;
  }
  if (stage == QLatin1String("fuzzy-tree")) return d_->fuzzyTreeRequested;
  return false;
}

bool MainWindow::handleFuzzyTreeRejection(const QString& stage, bool comparison,
                                          bool dryRun, QString* journalLine,
                                          QString* statusLine) {
  if (stage.isEmpty() || d_->fuzzyTreeRetriedStages.contains(stage)) {
    return false;
  }
  if (stage == QLatin1String("fuzzy-tree-baseline-filter")) {
    if (!d_->fuzzyTreeRequested && !d_->fuzzyTreeExtendedRequested &&
        !d_->fuzzyTreeLinkRequested) {
      return false;
    }
  } else if (!fuzzyTreeStageActive(stage)) {
    return false;
  }
  d_->fuzzyTreeRetriedStages.insert(stage);
  const QString repeatTarget = comparison
                                   ? QStringLiteral("the comparison ")
                                   : (dryRun ? QStringLiteral("the dry run ")
                                             : QString());
  if (stage == QLatin1String("fuzzy-tree-link")) {
    d_->fuzzyTreeLinkRequested = false;
    d_->fuzzyTreeLinkUnavailable = true;
    if (journalLine != nullptr) {
      *journalLine = QStringLiteral(
          "Remote rsync lacks --fuzzy-tree-link; repeating without inode sharing.");
    }
    if (statusLine != nullptr) {
      *statusLine = QStringLiteral(
                        "Remote rsync has no --fuzzy-tree-link; repeating "
                        "%1without inode sharing.")
                        .arg(repeatTarget);
    }
  } else if (stage == QLatin1String("fuzzy-tree-baseline-filter")) {
    d_->fuzzyTreeRequested = false;
    d_->fuzzyTreeExtendedRequested = false;
    d_->fuzzyTreeLinkRequested = false;
    d_->fuzzyTreeUnavailable = true;
    if (journalLine != nullptr) {
      *journalLine = QStringLiteral(
                         "Remote rsync only has baseline --fuzzy-tree, which "
                         "cannot be combined with filters; repeating %1without "
                         "tree matching.")
                         .arg(repeatTarget);
    }
    if (statusLine != nullptr) {
      *statusLine = QStringLiteral(
                        "Remote rsync only has baseline --fuzzy-tree; repeating "
                        "%1without tree matching.")
                        .arg(repeatTarget);
    }
  } else if (stage == QLatin1String("fuzzy-tree-extended")) {
    d_->fuzzyTreeRequested = false;
    d_->fuzzyTreeExtendedRequested = false;
    d_->fuzzyTreeLinkRequested = false;
    d_->fuzzyTreeExtendedUnavailable = true;
    d_->fuzzyTreeLinkUnavailable = true;
    d_->fuzzyTreeUnavailable = true;
    if (journalLine != nullptr) {
      *journalLine = QStringLiteral(
                         "Remote rsync lacks --fuzzy-tree-extended; repeating "
                         "%1without tree matching.")
                         .arg(repeatTarget);
    }
    if (statusLine != nullptr) {
      *statusLine = QStringLiteral(
                        "Remote rsync has no --fuzzy-tree-extended; repeating "
                        "%1without tree matching.")
                        .arg(repeatTarget);
    }
  } else {
    d_->fuzzyTreeRequested = false;
    d_->fuzzyTreeExtendedRequested = false;
    d_->fuzzyTreeLinkRequested = false;
    d_->fuzzyTreeUnavailable = true;
    if (journalLine != nullptr) {
      *journalLine = QStringLiteral(
                         "Remote rsync does not support tree-basis detection; "
                         "repeating %1without it.")
                         .arg(repeatTarget);
    }
    if (statusLine != nullptr) {
      *statusLine = QStringLiteral(
                        "Remote rsync has no --fuzzy-tree; repeating "
                        "%1without it.")
                        .arg(repeatTarget);
    }
  }
  return true;
}

QString MainWindow::activeFuzzyTreeOption() const {
  if (!d_->fuzzyTreeRequested) return {};
  if (d_->fuzzyTreeLinkRequested &&
      !d_->fuzzyTreeRetriedStages.contains(QStringLiteral("fuzzy-tree-link"))) {
    return QStringLiteral("--fuzzy-tree-link");
  }
  if (d_->fuzzyTreeExtendedRequested &&
      !d_->fuzzyTreeRetriedStages.contains(
          QStringLiteral("fuzzy-tree-extended"))) {
    return QStringLiteral("--fuzzy-tree-extended");
  }
  if (!d_->fuzzyTreeRetriedStages.contains(QStringLiteral("fuzzy-tree"))) {
    return QStringLiteral("--fuzzy-tree");
  }
  return {};
}

void MainWindow::recordTreeBasis(const core::TreeBasis& basis) {
  if (basis.kind == core::TreeBasis::Kind::Verify) {
    ++d_->treeBasisVerify;
    d_->treeBasisVerifyPaths.insert(basis.newPath);
    return;
  }
  // A verified final outcome supersedes the provisional "(verify)" line.
  if (d_->treeBasisVerifyPaths.remove(basis.newPath)) {
    --d_->treeBasisVerify;
  }
  switch (basis.kind) {
    case core::TreeBasis::Kind::Link: ++d_->treeBasisLinks; break;
    case core::TreeBasis::Kind::Copy: ++d_->treeBasisCopies; break;
    case core::TreeBasis::Kind::Delta: ++d_->treeBasisDeltas; break;
    case core::TreeBasis::Kind::Verify: break;
  }
}

void MainWindow::journalTreeBasisSummary() {
  // Provisional verifies with no final line were real delta bases: the
  // receiver wrote the file from them after verification failed.
  const int deltas = d_->treeBasisDeltas + d_->treeBasisVerify;
  const int total = d_->treeBasisLinks + d_->treeBasisCopies + deltas;
  if (total > 0) {
    appendJournalLine(
        QStringLiteral("Tree basis: %1 match(es) - link %2, copy %3, delta %4")
            .arg(total)
            .arg(d_->treeBasisLinks)
            .arg(d_->treeBasisCopies)
            .arg(deltas));
  }
  d_->treeBasisLinks = 0;
  d_->treeBasisCopies = 0;
  d_->treeBasisDeltas = 0;
  d_->treeBasisVerify = 0;
  d_->treeBasisVerifyPaths.clear();
}

void MainWindow::writeJournalHeader() {
  if (d_->noLogFileForLaunch) return;
  core::storage::Settings settings;
  if (!settings.value(QStringLiteral("logging/enabled"), true).toBool()) {
    return;
  }
  // openSessionLog writes the session separator and reopens the handle after
  // the truncation; the profile and program report follow as journal lines.
  openSessionLog(d_->logProfile);
  appendJournalLine(d_->profilePath.isEmpty()
                        ? QStringLiteral("No profile loaded")
                        : QStringLiteral("Profile loaded: %1")
                              .arg(QFileInfo(d_->profilePath).fileName()));
  reportRsyncProgram();
}

void MainWindow::reportRsyncProgram() {
  appendJournalLine(
      QStringLiteral("qt-rsync %1: %2")
          .arg(QCoreApplication::applicationVersion(),
               QCoreApplication::applicationFilePath()));
  const QString path = core::capabilities::resolvedProgram(d_->rsyncProgram);
  appendJournalLine(QStringLiteral("Rsync program: %1").arg(path));
  const QString version = core::capabilities::versionLine(d_->rsyncProgram);
  if (!version.isEmpty()) {
    appendJournalLine(QStringLiteral("rsync version: %1").arg(version));
  }
  const auto capabilities =
      core::capabilities::fuzzyTreeCapabilities(d_->rsyncProgram);
  for (const auto& entry :
       QList<QPair<QString, bool>>{
           {QStringLiteral("--fuzzy-tree"), capabilities.tree},
           {QStringLiteral("--fuzzy-tree-extended"), capabilities.extended},
           {QStringLiteral("--fuzzy-tree-link"), capabilities.link}}) {
    appendJournalLine(
        QStringLiteral("Local rsync %1: %2")
            .arg(entry.first,
                 entry.second ? QStringLiteral("supported")
                              : QStringLiteral("not supported")));
  }
}

void MainWindow::flushSettings() {
  d_->settingsTimer->stop();
  if (d_->pendingSettings.isEmpty()) return;
  core::storage::Settings settings;
  for (auto it = d_->pendingSettings.cbegin(); it != d_->pendingSettings.cend(); ++it) {
    settings.setValue(it.key(), it.value());
  }
  settings.sync();
  d_->pendingSettings.clear();
}

MainWindow::SaveChoice MainWindow::askSaveProfile(QWidget* parent,
                                                  const QString& question,
                                                  bool hasProfilePath) {
  QMessageBox prompt(parent);
  prompt.setIcon(QMessageBox::Question);
  prompt.setWindowTitle(QStringLiteral("Save profile"));
  prompt.setText(question);
  auto* save = prompt.addButton(QStringLiteral("Save"),
                                QMessageBox::AcceptRole);
  auto* saveAs = prompt.addButton(QStringLiteral("Save As..."),
                                  QMessageBox::ActionRole);
  auto* discard = prompt.addButton(QStringLiteral("Don't Save"),
                                   QMessageBox::DestructiveRole);
  auto* cancel = prompt.addButton(QStringLiteral("Cancel"),
                                  QMessageBox::RejectRole);
  if (!hasProfilePath) save->setEnabled(false);
  prompt.setDefaultButton(hasProfilePath ? save : saveAs);
  prompt.exec();
  // A RejectRole button also makes the window-manager close button dismiss
  // the prompt instead of leaving a modal dialog stranded on screen.
  if (prompt.clickedButton() == cancel || prompt.result() == QDialog::Rejected) {
    return SaveChoice::Cancel;
  }
  if (prompt.clickedButton() == save) return SaveChoice::Save;
  if (prompt.clickedButton() == saveAs) return SaveChoice::SaveAs;
  return SaveChoice::Discard;
}

void MainWindow::resizeEvent(QResizeEvent* event) {
  QMainWindow::resizeEvent(event);
  if (d_->progress != nullptr) {
    d_->progress->setFixedWidth(qMax(80, width() * 15 / 100));
  }
}

void MainWindow::closeEvent(QCloseEvent* event) {
  for (const QString& path : d_->diffStagingDirs) QDir(path).removeRecursively();
  d_->diffStagingDirs.clear();
  flushSettings();
  saveWindowState();
  if (!d_->tempProfile && qgetenv("QT_QPA_PLATFORM") != "offscreen" &&
      profileIsModified()) {
    QStringList changed;
    if (d_->profile.source.rsyncOperand() != d_->baselineProfile.source.rsyncOperand() ||
        d_->profile.destination.rsyncOperand() !=
            d_->baselineProfile.destination.rsyncOperand()) {
      changed << QStringLiteral("Source/Destination");
    }
    if (d_->profile.filterText != d_->baselineProfile.filterText) {
      changed << QStringLiteral("Filters");
    }
    if (d_->profile.transfer.mode != d_->baselineProfile.transfer.mode) {
      changed << QStringLiteral("Transfer mode");
    }
    if (d_->profile.backup.directory != d_->baselineProfile.backup.directory ||
        d_->profile.backup.enabledFlag !=
            d_->baselineProfile.backup.enabledFlag) {
      changed << QStringLiteral("Backup");
    }
    const QString reason = changed.isEmpty()
                               ? QStringLiteral("Profile settings changed.")
                               : QStringLiteral("Changed: %1")
                                     .arg(changed.join(QStringLiteral(", ")));
    const QString question =
        d_->profilePath.isEmpty()
            ? reason + QStringLiteral("\n\nNo profile file is associated "
                                      "with these settings. Save them as a "
                                      "new profile?")
            : reason + QStringLiteral("\n\nSave the changes to %1?")
                           .arg(QFileInfo(d_->profilePath).fileName());
    switch (askSaveProfile(this, question, !d_->profilePath.isEmpty())) {
      case SaveChoice::Save:
        // The exit prompt is already the confirmation; do not ask again.
        writeCurrentProfile();
        break;
      case SaveChoice::SaveAs:
        saveProfileAs();
        break;
      case SaveChoice::Discard:
        break;
      case SaveChoice::Cancel:
        event->ignore();
        return;
    }
  }
  if (d_->liveOutputWindow != nullptr &&
      d_->liveOutputWindow->holdsOnlyCopy()) {
    const auto answer = QMessageBox::question(
        this, QStringLiteral("Close live rsync output?"),
        QStringLiteral(
            "The live rsync output contains the only copy of this run "
            "because raw rsync logging is disabled.\n\n"
            "Close the app and discard the output?"),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (answer != QMessageBox::Yes) {
      event->ignore();
      return;
    }
    d_->liveOutputWindow->confirmDiscardClose();
    d_->liveOutputWindow->close();
  }
  QMainWindow::closeEvent(event);
}

bool MainWindow::profileIsModified() const {
  return d_->hasBaseline &&
         core::storage::profileToJson(d_->profile) !=
             core::storage::profileToJson(d_->baselineProfile);
}

void MainWindow::updateProfileHeader() {
  const QString name =
      !d_->profilePath.isEmpty()
          ? QFileInfo(d_->profilePath).completeBaseName()
          : (!d_->profile.name.trimmed().isEmpty() ? d_->profile.name.trimmed()
                                                   : QStringLiteral("none"));
  const bool loaded = !d_->profilePath.isEmpty();
  const bool modified = loaded && profileIsModified();
  if (d_->profileButton != nullptr) {
    const QColor info(QStringLiteral("#0891B2"));
    const QColor warning(QStringLiteral("#f59e0b"));
    QIcon profile = icons::toolbarIcon(QStringLiteral("profile"));
    if (loaded) profile = icons::badgedIcon(profile, modified ? warning : info);
    d_->profileButton->setIcon(profile);
    const QString fileName =
        loaded ? QFileInfo(d_->profilePath).fileName() : QStringLiteral("no profile");
    d_->profileButton->setToolTip(
        QStringLiteral("Manage profiles — %1%2\nRight-click for more options."
                       "\n\nShortcut: F3")
            .arg(fileName,
                 modified ? QStringLiteral(" (changed)") : QString()));
  }
  if (d_->journalHeader == nullptr) return;
  d_->journalHeader->setText(
      QStringLiteral("Journal of profile: %1%2")
          .arg(name,
               (modified || d_->stale) ? QStringLiteral(" modified")
                                       : QString()));
  d_->journalHeader->setToolTip(
      QStringLiteral("Journal file: %1\nProfile file: %2")
          .arg(d_->logPath.isEmpty() ? QStringLiteral("(disabled)") : d_->logPath,
               d_->profilePath.isEmpty() ? QStringLiteral("(none)")
                                         : d_->profilePath));
  if (d_->profileEditButton != nullptr) {
    d_->profileEditButton->setToolTip(
        QStringLiteral("Edit profile: %1\n\nShortcut: F4").arg(name));
  }
}

void MainWindow::updateStateIcons() {
  if (d_->comparison != nullptr) d_->comparison->setStale(d_->stale);
  const QColor info(QStringLiteral("#0891B2"));
  const QColor warning(QStringLiteral("#f59e0b"));
  QIcon compare = icons::toolbarIcon(QStringLiteral("compare"));
  if (d_->stale) {
    compare = icons::badgedIcon(compare, warning);
  } else if (!d_->changes.isEmpty()) {
    compare = icons::badgedIcon(compare, info);
  }
  d_->compare->setIcon(compare);

  // Preserve and Inventory are toggles without a pressed-in look, with two
  // independent marks: a green check while on, and the blue badge when the
  // current comparison has preserved decisions or its inventory.
  const auto toggleIcon = [&info](const QString& name, bool on, bool present) {
    QIcon icon = icons::toolbarIcon(name);
    if (on) icon = icons::checkedIcon(icon);
    if (present) icon = icons::badgedIcon(icon, info);
    return icon;
  };
  d_->preserve->setIcon(toggleIcon(QStringLiteral("undo"), d_->preserve->isChecked(),
                                   d_->decisionsPreserved));
  d_->inventoryAfter->setIcon(toggleIcon(QStringLiteral("inventory"),
                                         d_->inventoryAfter->isChecked(),
                                         d_->unchangedLoaded));

  // The verified state, formerly on the Verify button, marks Synchronize.
  QIcon sync = icons::toolbarIcon(QStringLiteral("sync"));
  if (d_->verified) sync = icons::badgedIcon(sync, info);
  d_->sync->setIcon(sync);

  QIcon filters = icons::toolbarIcon(QStringLiteral("filters"));
  if (!d_->profile.filterText.trimmed().isEmpty()) {
    filters = icons::badgedIcon(filters, info);
  }
  d_->filtersButton->setIcon(filters);
  updateProfileHeader();
}

void MainWindow::updateConflictUi() {
  // The review controls exist only for the opt-in inherited detection.
  const bool enabled = core::storage::Settings()
                           .value(QStringLiteral("decisions/detect-inherited"), false)
                           .toBool();
  d_->filterBar->setConflictsAvailable(enabled);
  d_->comparison->setConflictsVisible(enabled);
}

void MainWindow::refreshSearchMatches() {
  const QString text = d_->search->text();
  d_->searchText = text.trimmed().toLower();
  if (logDocked()) {
    d_->searchMatches.clear();
    d_->searchPosition = -1;
    d_->embeddedLogWindow->setDockedSearchQuery(text);
    syncSearchUiFromViewer();
    return;
  }
  d_->searchMatches = d_->comparison->searchMatches(text);
  d_->searchPosition = -1;
  const bool hasText = !d_->searchText.isEmpty();
  d_->searchStatus->setVisible(hasText);
  d_->searchPreviousButton->setVisible(hasText && !d_->searchMatches.isEmpty());
  d_->searchNextButton->setVisible(hasText && !d_->searchMatches.isEmpty());
  if (!hasText) {
    d_->searchStatus->clear();
    return;
  }
  d_->searchStatus->setText(
      d_->searchMatches.isEmpty()
          ? QStringLiteral("no match")
          : QStringLiteral("0/%1").arg(d_->searchMatches.size()));
}

void MainWindow::rememberSearchOrigin() {
  if (d_->searchOriginValid || logDocked()) return;
  int pane = -1;
  const QString path = d_->comparison->currentPath(&pane);
  d_->searchOriginPane = pane < 0 ? 0 : pane;
  d_->searchOriginPath = path;
  d_->searchOriginValid = true;
}

void MainWindow::restoreSearchFocus() {
  if (logDocked()) {
    d_->searchOriginValid = false;
    return;
  }
  if (!d_->searchOriginValid) return;
  d_->searchOriginValid = false;
  if (!d_->searchOriginPath.isEmpty()) {
    d_->comparison->selectPath(d_->searchOriginPath);
  }
  d_->comparison->focusPane(d_->searchOriginPane);
}

void MainWindow::stepSearch(int direction, bool focusResult) {
  if (logDocked()) {
    if (d_->embeddedLogWindow->dockedSearchCount() == 0) {
      refreshSearchMatches();
      if (d_->embeddedLogWindow->dockedSearchCount() == 0) return;
    }
    d_->embeddedLogWindow->stepDockedSearch(direction, focusResult);
    syncSearchUiFromViewer();
    return;
  }
  if (d_->searchMatches.isEmpty()) {
    refreshSearchMatches();
    if (d_->searchMatches.isEmpty()) return;
  }
  const int count = d_->searchMatches.size();
  d_->searchPosition = (d_->searchPosition + direction + count) % count;
  d_->comparison->selectPath(d_->searchMatches.at(d_->searchPosition));
  // An explicit Ctrl+G/Enter jump hands the keyboard to the list; the
  // debounced jump while typing keeps the cursor in the search field.
  if (focusResult) {
    d_->comparison->focusPane(d_->searchOriginPane < 0
                                  ? 0
                                  : d_->searchOriginPane);
  }
  d_->searchStatus->setText(
      QStringLiteral("%1/%2").arg(d_->searchPosition + 1).arg(count));
}

void MainWindow::findNext() {
  if (d_->search->text().trimmed().isEmpty()) {
    rememberSearchOrigin();
    d_->search->setFocus(Qt::ShortcutFocusReason);
    d_->search->selectAll();
    return;
  }
  d_->searchTimer->stop();
  rememberSearchOrigin();
  const bool noMatches = logDocked()
      ? d_->embeddedLogWindow->dockedSearchCount() == 0
      : d_->searchMatches.isEmpty();
  if (d_->search->text().trimmed().toLower() != d_->searchText || noMatches) {
    refreshSearchMatches();
  }
  stepSearch(1, true);
}

void MainWindow::findPrevious() {
  if (d_->search->text().trimmed().isEmpty()) {
    rememberSearchOrigin();
    d_->search->setFocus(Qt::ShortcutFocusReason);
    d_->search->selectAll();
    return;
  }
  d_->searchTimer->stop();
  rememberSearchOrigin();
  const bool noMatches = logDocked()
      ? d_->embeddedLogWindow->dockedSearchCount() == 0
      : d_->searchMatches.isEmpty();
  if (d_->search->text().trimmed().toLower() != d_->searchText || noMatches) {
    refreshSearchMatches();
  }
  stepSearch(-1, true);
}

void MainWindow::editProfile() { editProfileSection(QString()); }

void MainWindow::editProfileSection(const QString& section) {
  const QString previousFilters = d_->profile.filterText;
  ProfileEditorDialog dialog(d_->profile, this, section);
  if (dialog.exec() != QDialog::Accepted) return;
  const core::SyncProfile updated = dialog.profile();
  const bool fuzzyTreeOptionChanged =
      d_->profile.transfer.fuzzyTree != updated.transfer.fuzzyTree ||
      d_->profile.transfer.fuzzyTreeLink != updated.transfer.fuzzyTreeLink ||
      d_->profile.transfer.wholeFileMode != updated.transfer.wholeFileMode;
  if (fuzzyTreeOptionChanged) {
    resetFuzzyTreeState();
  }
  // Everything the editor can change. The conflict policy was never copied
  // back, and the editor opened from the Backup menu also dropped filter
  // and inventory edits.
  d_->profile.transfer = updated.transfer;
  d_->profile.preservation = updated.preservation;
  d_->profile.backup = updated.backup;
  d_->profile.conflict = updated.conflict;
  d_->profile.filterText = updated.filterText;
  d_->profile.filters = updated.filters;
  d_->profile.inventoryAfterCompare = updated.inventoryAfterCompare;
  // Through the selector's own signal, so a changed method marks the
  // comparison stale.
  d_->mode->setCurrentIndex(
      qMax(0, d_->mode->findData(static_cast<int>(d_->profile.transfer.mode))));
  d_->inventoryAfter->setChecked(d_->profile.inventoryAfterCompare);
  updateOpenButtonStates();
  updateBackupStatus();
  updateStateIcons();
  if (!d_->changes.isEmpty() && comparisonKey() != d_->comparedKey) {
    refreshStaleness(QStringLiteral("profile options changed"));
    return;
  }
  if (!d_->changes.isEmpty() && d_->stale) refreshStaleness(QString());
  updateStateIcons();
  refreshPlan();
  setStatus(QStringLiteral("Profile options updated."));
}

void MainWindow::updateProfileMenu() {
  auto* menu = d_->profileButton->menu();
  auto* keyed = dynamic_cast<KeyedMenu*>(menu);
  if (keyed != nullptr) keyed->clearKeys();
  menu->clear();
  const auto addAction = [menu, keyed](const QString& text, Qt::Key key) {
    return keyed != nullptr ? keyed->addKeyedAction(text, key)
                            : menu->addAction(text);
  };
  connect(addAction(QStringLiteral("Load..."), Qt::Key_L),
          &QAction::triggered, this, &MainWindow::loadProfile);
  connect(addAction(QStringLiteral("Save"), Qt::Key_S),
          &QAction::triggered, this, &MainWindow::saveCurrentProfile);
  connect(addAction(QStringLiteral("Edit..."), Qt::Key_E),
          &QAction::triggered, this, &MainWindow::editProfile);
  connect(addAction(QStringLiteral("Filters..."), Qt::Key_F),
          &QAction::triggered, d_->filtersButton,
          &QAbstractButton::click);
  menu->addSeparator();
  const QString defaultPath =
      core::paths::profilesDirectory() + QStringLiteral("/default.json");
  QAction* defaultAction = addAction(QStringLiteral("Default profile"),
                                     Qt::Key_D);
  defaultAction->setCheckable(true);
  defaultAction->setChecked(defaultPath == d_->profilePath);
  defaultAction->setToolTip(defaultPath);
  connect(defaultAction, &QAction::triggered, this,
          &MainWindow::openDefaultProfile);
  const QStringList profiles = core::storage::listProfiles();
  QStringList recent;
  for (const QString& file : profiles) {
    if (file != QStringLiteral("default.json")) recent.append(file);
  }
  if (recent.isEmpty()) {
    auto* note = menu->addAction(QStringLiteral("No recent profiles"));
    note->setEnabled(false);
  } else {
    int keyIndex = 0;
    for (const QString& file : recent) {
      const QString path = core::paths::profilesDirectory() + '/' + file;
      QAction* action = nullptr;
      if (keyed != nullptr && keyIndex < 9) {
        action = keyed->addKeyedAction(
            file, static_cast<Qt::Key>(static_cast<int>(Qt::Key_1) + keyIndex));
        ++keyIndex;
      } else {
        action = menu->addAction(file);
      }
      action->setCheckable(true);
      action->setChecked(path == d_->profilePath);
      action->setToolTip(path);
      connect(action, &QAction::triggered, this, [this, path]() {
        if (!confirmProfileSwitch(
                QStringLiteral("loading %1")
                    .arg(QFileInfo(path).completeBaseName()))) {
          return;
        }
        // loadProfileFile() discards a temporary profile once the new file
        // is locked; discarding earlier would lose the CLI session if the
        // lock could not be acquired.
        d_->profileLock.reset();
        auto lock = std::make_unique<core::storage::FileLock>(path, 0);
        if (lock->acquire()) {
          d_->profileLock = std::move(lock);
          loadProfileFile(path);
        }
      });
    }
  }
  menu->addSeparator();
  connect(addAction(QStringLiteral("Save As..."), Qt::Key_A),
          &QAction::triggered, this, &MainWindow::saveProfileAs);
  connect(addAction(QStringLiteral("Open profiles directory"), Qt::Key_O),
          &QAction::triggered, this, [this]() {
            QDesktopServices::openUrl(
                QUrl::fromLocalFile(core::paths::profilesDirectory()));
          });
  const QString backupDir = d_->profile.backup.directory.trimmed();
  if (backupDir.isEmpty()) {
    connect(addAction(QStringLiteral("Backups..."), Qt::Key_B),
            &QAction::triggered, this,
            [this]() { editProfileSection(QStringLiteral("backup")); });
  } else {
    connect(addAction(QStringLiteral("Open backup location"), Qt::Key_B),
            &QAction::triggered, this, [backupDir]() {
              QString path = backupDir;
              if (path.startsWith(QLatin1String("~/"))) {
                path = QDir::homePath() + path.mid(1);
              }
              QDesktopServices::openUrl(QUrl::fromLocalFile(path));
            });
  }
  connect(addAction(QStringLiteral("New"), Qt::Key_N),
          &QAction::triggered, this, &MainWindow::resetProfile);
}

}  // namespace qt_rsync::ui
