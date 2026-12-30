#pragma once

#include <QMainWindow>
#include <QPlainTextEdit>
#include <QProcess>

#include "app/StartupOptions.h"
#include "core/Change.h"
#include "core/Command.h"
#include "core/ExternalTools.h"
#include "core/Parser.h"
#include "core/Plan.h"
#include "ui/SyncDialog.h"
#include "core/Storage.h"
#include "ui/ActionFilterBar.h"

#include <memory>

class QLabel;
class QFile;
class QLineEdit;
class QPushButton;

namespace qt_rsync::ui {

class RsyncOutputWindow;

class MainWindow : public QMainWindow {
  Q_OBJECT
 public:
  enum class SaveChoice { Save, SaveAs, Discard, Cancel };
  static SaveChoice askSaveProfile(QWidget* parent, const QString& question,
                                   bool hasProfilePath);

  explicit MainWindow(QWidget* parent = nullptr);
  MainWindow(const app::StartupOptions& options, QWidget* parent = nullptr);
  ~MainWindow() override;

  void applyStartupOptions(const app::StartupOptions& options);
  [[nodiscard]] bool startupAborted() const;

 protected:
  void closeEvent(QCloseEvent* event) override;
  bool eventFilter(QObject* watched, QEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;

 private slots:
  void startCompare();
  void onCompareFinished(int exitCode, QProcess::ExitStatus status);
  void onCompareError(QProcess::ProcessError error);
  void startDestinationInventory();
  void onInventoryFinished(int exitCode, QProcess::ExitStatus status);
  void onDestinationInventoryFinished(int exitCode, QProcess::ExitStatus status);
  void startInventory();
  void verifyPlan();
  void synchronize();
  void onOperationFinished(int exitCode, QProcess::ExitStatus status);
  void onOperationError(QProcess::ProcessError error);
  void refreshPlan(bool quick = false);
  void setSyncEnabled(bool enabled);
  void setOperationControls(bool enabled);
  [[nodiscard]] bool operationBusy() const;
  void updateOpenButtonStates();
  void onLocationChanged();
  void queueSetting(const QString& key, const QVariant& value);
  void flushSettings();
  void refreshDiagnosticsSettings();
  // True when the profile requests --fuzzy-tree and the local rsync supports
  // it (compatibility wrapper for the resolved tree flag).
  [[nodiscard]] bool fuzzyTreeEnabled() const;
  // Resolved active fuzzy-tree mode after local capabilities and session
  // remote-rejection state.
  void resolveFuzzyTree(bool* tree, bool* extended, bool* link) const;
  void resetFuzzyTreeState();
  bool fuzzyTreeStageActive(const QString& stage) const;
  bool handleFuzzyTreeRejection(const QString& stage, bool comparison,
                                bool dryRun, QString* journalLine,
                                QString* statusLine);
  [[nodiscard]] QString activeFuzzyTreeOption() const;
  void recordTreeBasis(const core::TreeBasis& basis);
  void journalTreeBasisSummary();
  void reportRsyncProgram();
  void writeJournalHeader();
  void startSynchronization(const core::ProcessSpec& spec);
  void openRsyncLog();
  void checkLogSizes();
  [[nodiscard]] bool shouldLogRsyncRun(const QString& label) const;
  void addFilterPattern(const QString& pattern, const QString& path);
  void useAsLocation(const QString& path);
  void runExternalTool(const QString& name, const QString& path, int pane);
  void openDiff(const QString& path);
  // Starts a tool according to its terminal/journal flags. The command line
  // is always journaled; returns false when the process could not start.
  bool launchTool(const core::ExternalTool& tool, const QStringList& argv,
                  const QString& workingDirectory);
  void setStatus(const QString& text);
  void setProgressStatus(const QString& text);
  void appendJournalLine(const QString& line);
  void jumpJournalToStart();
  void jumpJournalToEnd();
  void scrollJournalCursorToTop(const QTextCursor& cursor);
  // direction < 0 jumps to the previous "$ " command, > 0 to the next.
  void jumpJournalToOperation(int direction);
  void setCommandPreview(const core::ProcessSpec& spec);
  void showCommandPreview();
  void clearCommandPreview();
  void cancelOperation();
  // One rsync run: journals the command and a start line, sends raw output
  // to the rsync log (when "Log raw rsync output" is on) and journals the
  // elapsed time and record count when it ends.
  // Starts an rsync process with its stdout spooled to a file (see
  // OutputSpool in MainWindow.cpp) and reads what it wrote so far.
  void startRsyncProcess(QProcess* process, const core::ProcessSpec& spec);
  QByteArray readStdout(QProcess* process);
  void countCompareRecords();
  void beginRsyncRun(QProcess* process, const QString& label,
                     const core::ProcessSpec& spec);
  void recordRsyncOutput(QProcess* process, const QByteArray& bytes);
  void endRsyncRun(QProcess* process);
  void openLiveOutput(const QString& title, const core::ProcessSpec& spec);
  void appendLiveOutput(const QString& line);
  void appendLiveOutputLines(const QStringList& lines);
  void finishLiveOutput(const QString& status);
  void viewJournalLog();
  void viewRsyncLog();
  void viewLogFile(const QString& path, const QString& title);
  void showLogFileView(const QString& path, const QString& title,
                       bool rsyncLoggingDisabled);
  void reportListingProgress(QProcess* process, const QByteArray& bytes,
                             const QString& format);
  QString takeListingText(QProcess* process);
  void syncProfileControls();
  void applyLoadedProfile(const core::SyncProfile& profile,
                          const QString& diagnostic = QString());
  bool openTemporaryProfileCopy(const QString& original, QString name);
  bool openStartupTemporaryProfile(const app::StartupOptions& options);
  QString resolveProfileArgument(const QString& value) const;
  bool openProfilePath(const QString& path, bool automatic = false);
  bool openProfileArgument(const QString& value, bool automatic = false);
  void openDefaultProfile();
  void editProfileSection(const QString& section);
  // Plays the completion sound unless the comparison just played its own.
  void completeUnchangedItems(bool sound = true, bool showLogAdvice = true);
  void setProfilePath(const QString& path);
  void openSessionLog(const QString& name);
  void closeSessionLog();
  void promoteTempProfile(const QString& newName);
  void discardTempProfile();
  void restoreProfile();
  void loadProfileFile(const QString& path, bool automatic = false);
  // Offers to save unsaved profile changes before switching away. Returns
  // false when the user cancels or cancels Save As.
  bool confirmProfileSwitch(const QString& action);
  void saveProfileAs();
  void saveCurrentProfile();
  void writeCurrentProfile();
  void loadProfile();
  void resetProfile();
  void updateProfileMenu();
  void editProfile();
  void findNext();
  void findPrevious();

 private:
  bool profileIsModified() const;
  void updateProfileHeader();
  void refreshSearchMatches();
  void stepSearch(int direction, bool focusResult = false);
  bool logDocked() const;
  bool liveOutputUsesLogViewer() const;
  void appendJournalLineStyled(const QString& line, bool attention);
  void appendAttentionJournalLine(const QString& line);
  void adviseInspectComparisonBehindLog(const QString& action);
  void syncSearchUiFromViewer();
  void rememberSearchOrigin();
  void restoreSearchFocus();
  void applyActionColours();
  void applySizeFormat();
  void updateConflictUi();
  void updateBackupStatus();
  void notifyVerification(SyncDialog::Outcome outcome, const QString& message,
                          bool secondDryRun);
  // Compares what the comparison was made with to the current options and
  // locations: stale when they differ (or after a sync), current again when
  // every change was reverted.
  [[nodiscard]] QString comparisonKey() const;
  void refreshStaleness(const QString& reason, const QString& restoredMessage = {});
  void updateStateIcons();
  void applyLayoutMode(const QString& mode);
  RsyncOutputWindow* ensureEmbeddedLogWindow();
  void showEmbeddedLogWindow();
  void restoreComparisonFromLog();
  void playCompletionSound(const QString& kind);
  void restoreWindowState();
  void saveWindowState();
  void filterUnchangedAgainstDestination();
  void mergeInventoryChanges();
  void finishComparison();
  // Sets the status and returns true when a spec must not start (see
  // ProcessSpec::error).
  bool refuseToStart(const core::ProcessSpec& spec);
  void finishVerification(const QVector<core::Change>& actualChanges,
                          const core::Decisions* decisions, bool secondDryRun);
  // Writes the side-by-side report and the two full lists; returns their
  // paths (report, plan list, other list) or nothing on failure.
  QStringList writeMismatchReports(const core::VerificationLists& lists,
                                   const core::PlanMismatch& mismatch, bool secondDryRun);
  static QString sessionLogTimestamp();
  // "Source: <path> does not exist." for each local endpoint that is
  // missing or not a directory; remote endpoints are not checked.
  static QStringList missingLocalDirectories(const core::SyncProfile& profile);
  void warnMissingLocalDirectories(const QStringList& missing, const QString& action);
  void openLocationDirectory(const QString& title, const QString& text);

 private:
  class Private;
  Private* d_;
};

}  // namespace qt_rsync::ui
