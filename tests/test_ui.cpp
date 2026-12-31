#include <QtTest>

#include <QAction>
#include <QApplication>
#include <QFile>
#include <QFrame>
#include <QHBoxLayout>
#include <QGroupBox>
#include <QHeaderView>
#include <QIcon>
#include <QKeyEvent>
#include <functional>
#include <QTextBrowser>
#include <QTextEdit>
#include "ui/ActionFilterBar.h"
#include <QContextMenuEvent>
#include <QDateTime>
#include <QDir>
#include <QHoverEvent>
#include <QLabel>
#include <QAbstractButton>
#include <QPainter>
#include <QPixmap>
#include <QSplitter>
#include <QStyleOptionViewItem>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QTimer>
#include <QDialogButtonBox>
#include <QItemSelectionModel>
#include <QSpinBox>
#include <QTabWidget>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QTextBlock>
#include <QTextFragment>
#include <QTextCursor>
#include <QProcess>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollBar>
#include <QStatusBar>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QTableView>
#include <QTableWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMenuBar>
#include <QToolButton>
#include <QToolTip>
#include <QTreeView>
#include <QImage>
#include <QShortcut>

#include "ui/MainWindow.h"
#include "app/StartupOptions.h"
#include "app/Application.h"
#include "model/DataStore.h"
#include "ui/ComparisonView.h"
#include "ui/DecisionDelegate.h"
#include "ui/FilterEditorWidget.h"
#include "ui/HelpDialog.h"
#include "ui/NativeDelegate.h"
#include "ui/OverviewPane.h"
#include "ui/SettingsDialog.h"
#include "ui/ProfileEditorDialog.h"
#include "ui/RsyncOutputWindow.h"
#include "ui/SyncDialog.h"
#include "ui/UseAsLocationDialog.h"
#include "ui/StatsBar.h"
#include "ui/DialogGeometry.h"
#include "core/Parser.h"
#include "core/ExternalTools.h"
#include "core/RsyncCapabilities.h"
#include "core/Storage.h"
#include "core/Paths.h"
#include "core/Perf.h"

using namespace qt_rsync;

namespace {

// The offscreen platform plugin reports window-system features it does not
// have whenever a test shows a window or a menu. They say nothing about the
// application; drop exactly those and pass every other message to QtTest.
QtMessageHandler previousMessageHandler = nullptr;
// Existing local folders for tests that drive Compare with a fake rsync:
// Compare refuses local locations that do not exist.
QString gSrc;
QString gDst;

void filterPlatformNoise(QtMsgType type, const QMessageLogContext& context,
                         const QString& message) {
  static const QStringList offscreenNotices{
      QStringLiteral("This plugin does not support propagateSizeHints()"),
      QStringLiteral("This plugin does not support raise()"),
      QStringLiteral("This plugin does not support grabbing the keyboard"),
      QStringLiteral("This plugin does not support grabbing the mouse"),
      QStringLiteral("This plugin does not support setParent!"),
  };
  if (type == QtWarningMsg && offscreenNotices.contains(message)) return;
  if (previousMessageHandler != nullptr) previousMessageHandler(type, context, message);
}

// A fake rsync first on PATH for the lifetime of the object.
class FakeRsync {
 public:
  explicit FakeRsync(const QByteArray& script) : oldPath_(qgetenv("PATH")) {
    QFile file(dir_.path() + QStringLiteral("/rsync"));
    if (file.open(QIODevice::WriteOnly | QIODevice::Text)) {
      file.write("#!/bin/sh\n" + script);
      file.close();
    }
    file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                        QFileDevice::ExeOwner);
    qputenv("PATH", (dir_.path() + QLatin1Char(':') +
                     QString::fromLocal8Bit(oldPath_)).toLocal8Bit());
  }
  ~FakeRsync() { qputenv("PATH", oldPath_); }
  FakeRsync(const FakeRsync&) = delete;
  FakeRsync& operator=(const FakeRsync&) = delete;

 private:
  QTemporaryDir dir_;
  QByteArray oldPath_;
};

// Restores an environment variable even when a QVERIFY returns early.
class EnvGuard {
 public:
  explicit EnvGuard(const char* name) : name_(name), old_(qgetenv(name)) {}
  ~EnvGuard() { qputenv(name_, old_); }
  EnvGuard(const EnvGuard&) = delete;
  EnvGuard& operator=(const EnvGuard&) = delete;

 private:
  const char* name_;
  QByteArray old_;
};

// The three comparison panes in source/decisions/destination order.
// The panes live in a QSplitter, whose child order findChildren does
// not preserve, so identify them by their traits instead: decisions
// is fixed-width; source shows column 0; destination shows column 5.
QVector<QTableView*> comparisonPanes(const QWidget& root) {
  QVector<QTableView*> panes(3, nullptr);
  for (QTableView* table : root.findChildren<QTableView*>()) {
    if (table->minimumWidth() == table->maximumWidth() &&
        table->maximumWidth() > 0) {
      panes[1] = table;
    } else if (!table->isColumnHidden(0)) {
      panes[0] = table;
    } else if (!table->isColumnHidden(5)) {
      panes[2] = table;
    }
  }
  return panes;
}

QAbstractButton* buttonWithText(QWidget& window, const QString& text) {
  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->text() == text) return button;
  }
  return nullptr;
}

// The colour of the state badge icons::badgedIcon() puts on a toolbar icon,
// or an invalid colour when the icon has no badge.
QColor badgeColour(const QAbstractButton* button) {
  const QColor pixel = button->icon().pixmap(64, 64).toImage().pixelColor(50, 50);
  for (const char* known : {"#0891B2", "#f59e0b"}) {
    if (pixel == QColor(QString::fromLatin1(known))) return pixel;
  }
  return QColor();
}

// Whether icons::checkedIcon() put its green check on a toolbar icon.
bool hasCheckMark(const QAbstractButton* button) {
  return button->icon().pixmap(64, 64).toImage().pixelColor(10, 19) ==
         QColor(QStringLiteral("#16A34A"));
}

QString readFile(const QString& path) {
  QFile file(path);
  return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
}

QString journalText(QWidget& window) {
  for (QPlainTextEdit* edit : window.findChildren<QPlainTextEdit*>()) {
    if (edit->objectName() != QStringLiteral("command-preview-label")) {
      return edit->toPlainText();
    }
  }
  return {};
}

// Closes the next modal dialog (a message box) and records its text.
void closeNextModal(QString* text) {
  QTimer::singleShot(50, [text]() {
    QWidget* modal = QApplication::activeModalWidget();
    if (modal == nullptr) return;
    if (auto* box = qobject_cast<QMessageBox*>(modal)) {
      if (text != nullptr) *text = box->text();
    }
    modal->close();
  });
}

}  // namespace

class UiTest : public QObject {
  Q_OBJECT
  std::unique_ptr<QTemporaryDir> sandbox_;

 private slots:
  void initTestCase();
  void compareRendersFakeRsyncOutput();
  void compareKeepsNamesSplitAcrossReads();
  void spaceExcludesEverySelectedItem();
  void spaceOnSelectionIsOneDecisionStep();
  void decisionsHeaderFollowsEachDecision();
  void newComparisonSelectsFirstItem();
  void checkStateEditsGoThroughTheDecisionStore();
  void settingsDialogPersistsDiagnostics();
  void settingsDefaultsResetOnlyCurrentTab();
  void rsyncLogRequiresSessionLogging();
  void profileEditorSelectsFuzzyOption();
  void profileEditorDisablesBackupWithoutClearingPath();
  void profileDefaultsResetOnlyTheCurrentTab();
  void logMenuCanClearRsyncLogSeparately();
  void syncDialogOffersDryRunAndLogReview();
  void syncDryRunDoesNotWrite();
  void syncLiveOutputWindowTailsRuns();
  void syncRefusesToOverlapRunningOrPausedOperation();
  void syncLiveOutputHandlesManyLines();
  void liveOutputCloseAsksWhenOnlyCopy();
  void liveOutputSaveButtonWritesProfileLog();
  void closingMainWindowWarnsWhenLiveOutputIsOnlyCopy();
  void liveOutputFormatsLargeRetainedBlocksLazily();
  void logViewerShowsJournalAndRsyncLogs();
  void logViewerHandlesLargeLog();
  void logViewerReopenAfterMaximizeKeepsGeometry();
  void dialogsOfferCloseButtonOnly();
  void comparisonColumnsAreResizable();
  void startupJournalsRsyncProgramAndCapability();
  void syncJournalsTreeBasisMatches();
  void compareRetriesWithoutFuzzyTreeWhenRemoteRejects();
  void fuzzyTreeLinkFallsBackToExtendedWithoutDroppingTree();
  void fuzzyTreeBaselineFilterRefusalDropsTree();
  void syncRetriesWithoutFuzzyTreeWhenRemoteRejects();
  void syncDryRunRetriesWithoutFuzzyTreeWhenRemoteRejects();
  void syncJournalsRemoteFuzzyTreeSupport();
  void verifyAndSyncKeepComparisonStale();
  void restoresCachedProfileOnStartup();
  void legacyProfileSchemaIsJournaledWithoutMigration();
  void lockedProfileCanQuitWithoutChanges();
  void arrowKeysFoldAndExpandFolders();
  void sshProfileKeepsItsEndpointKind();
  void cancelStopsARunningCompare();
  void deleteDecisionAppearsInSyncRules();
  void mirrorModeTreatsDestinationOnlyAsDeletion();
  void realMirrorSyncDeletesDestinationOnlyFiles();
  void excludedFileIsNotTransferredByRealSync();
  void failedSyncExplainsAndMarksStale();
  void syncWithNothingSelectedDoesNotRun();
  void cancelledListingDoesNotSwallowNextCompare();
  void preserveToggleDecidesWhatACompareKeeps();
  void journalKeepsCommandsTimingsAndSummaries();
  void inventoryToggleGathersUnchangedAfterCompare();
  void temporaryProfileCopyKeepsEveryOption();
  void excludedCheckboxShowsExcludedRows();
  void unchangedOnlyShownWhenToggled();
  void layoutModesRearrangeWidgets();
  void packagingResourcesArePresent();
  void decisionCheckboxStatesAreDistinct();
  void inventoryParserKeepsSizesAndTimes();
  void filterEditorValidatesAndListsRules();
  void actionFiltersHideAndKeepAncestors();
  void filterCheckboxesOnlyTakeKeyboardFocus();
  void actionFilterBarSeparatesEveryPair();
  void sortIndicatorsAndRowsAreLinked();
  void directoryFiltersApplyOnlyWhenEnabled();
  void overviewCountsReportedDirectoriesOnly();
  void createdDirectoriesAreBlankOnDestination();
  void overviewFolderActivationEmitsPath();
  void activatePathRevealsAndFocusesFolder();
  void excludeKeepsFocusOnNearestRow();
  void excludeBatchFocusesAfterLastExcluded();
  void rootHasNoExcludeDecision();
  void overviewSpaceExcludesTheSelectedFolder();
  void homeEndJumpToTheVisibleEdges();
  void ctrlUpDownWalkTheHierarchy();
  void leftRightFoldAndNavigateFolders();
  void verticalKeysStillNavigateAfterFolding();
  void filterCheckboxesSupportInvertedClicks();
  void resetExclusionsKeepsOtherDecisions();
  void actionFilterHidesUnrelatedDirectories();
  void staleRootIsMarkedInTheComparison();
  void layoutShortcutCyclesModes();
  void startupOptionsParseAllOptions();
  void startupOptionsValidateModeAndComparePair();
  void helpDialogShowsMarkdownHowTo();
  void defaultProfileMenuCreatesAndLoadsDefaultProfile();
  void startupProfileUsesBaseAndOverrides();
  void rsyncProgramSettingAndCliSelectTheLocalRsync();
  void debugFlagEnablesDiagnosticsForLaunch();
  void menusAndShortcutsAreWired();
  void compareProgressShowsItemsFound();
  void journalEntriesHaveTimestamps();
  void metadataListingStartsBeforeViewBuild();
  void journalCommandLinesAreOperationStarts();
  void decisionsTooltipIsInformative();
  void useAsLocationDialogChoices();
  void useAsLocationMakesComparisonStale();
  void syncIsDisabledOnStartup();
  void invertedClicksCoverStateCombinations();
  void pathFiltersAndGlobsMatchVisibleRows();
  void startupActionStatesMatchPython();
  void journalSeverityColoursMatchPython();
  void journalHeaderJumpsBetweenOperations();
  void journalTimestampsAreFadedAndRounded();
  void journalNextOperationScrollsToTop();
  void staleRootTooltipAndContextMenuActions();
  void dialogRoundTripsCoverPortedFields();
  void goldenScreenshotsAreValidImages();
  void exitSavePromptOffersSaveAs();
  void headerMenuTogglesExactSections();
  void contextMenuOpenActionsFollowEndpointKind();
  void cellRolesAndPresenceMatchPython();
  void swapEndpointTexts();
  void overviewFollowsActionFilters();
  void overviewKeepsExpandedFoldersAcrossDecisions();
  void overviewStatsShowSizesAndChange();
  void overviewDeltaColumnSortsAndColumnsCanBeHidden();
  void comparisonPanesFillTheirViewport();
  void overviewSortsEachDirectoryLevel();
  void overviewContextMenuAndRestoreExclusions();
  void logViewerCanReplaceComparisonPane();
  void liveOutputFollowsBottomWithoutScrollbarClip();
  void liveOutputBlocksLogViewerDuringSync();
  void statsBarMatchesOverviewHeaderHeight();
  void sizeFormatSettingsApply();
  void toolTipsFollowAppWidthRule();
  void logViewerSearchFindsMatches();
  void searchPatternsAndRegex();
  void logViewerGlobMatchIsShortest();
  void contextMenuOffersExternalTools();
  void foldingRefreshesViewsAndOverview();
  void collapseAllKeepsTheRootAndTopLevelFolders();
  void unchangedInventoryKeepsFocusAndRows();
  void zeroChangeComparisonGathersUnchangedOnToggle();
  void dirPairStartupUsesTemporaryDefaultProfile();
  void startupRecentProfileIsLoggedOnce();
  void invertedUnchangedShowsOnlyUnchangedRows();
  void settingsUsePlainTextFormats();
  void startupControlsAndDialogDefaults();
  void commandPreviewIsTemporaryJournalEntry();
  void overviewWidthStableAcrossLayouts();
  void overviewWidthPersistsAcrossRuns();
  void overviewWidthSurvivesWideLayoutRestart();
  void columnWidthsPersistAcrossRuns();
  void destinationColumnsRefitOnShrink();
  void comparisonPanesHaveSpacing();
  void dialogSizesPersistAndReset();
  void undoRestoresSelectionAndFocus();
  void decisionsPaneFocusesWithPointer();
  void ctrl9InvertsDirectoriesFilterOnly();
  void toolbarOrderAndLocationStaleness();
  void escapeClearsSearchAndSearchSelectionReplaces();
  void paneAndFilterShortcutsWork();
  void keyboardNavigationAfterPaneShortcut();
  void tabCyclesComparisonPanes();
  void destinationContextMenuFollowsKeyboardFocus();
  void diffToolIsFirstNonRemovableToolsRow();
  void diffToolCanOpenDirectories();
  void externalToolRunsInTerminal();
  void searchResultTakesFocusAndEscapeRestoresOrigin();
  void heldShiftShowsFocusedItemTooltip();

  // Ported from qpy (batch A)
  void overviewMenuOffersUseAsLocation();
  void malformedRecordFailsTheComparison();
  void metadataWatchdogCompletesTheComparison();
  void missingLocalDirectoriesAreRefused();
  void toolDialogWarnsAboutUnknownPlaceholders();
  void settingsDialogOpensOnASection();
  void sessionLogUsesLocalTimeWithOffset();
  void unmarkedActionColourStaysUnmarked();

  // Ported from qpy (batch B)
  void verificationReusesTheReviewedComparison();
  void rsyncVerificationMismatchDoesNotBlockSync();
  void tempRootHoldsSpoolRulesDiffAndReports();
  void syncDialogSaysWhatVerificationRan();
  void conflictReviewFollowsTheDetectionSetting();
  void backupStatusIsJournaledOnce();

  // Batch C: advanced listing options
  void preloadListsSourceWithDestination();
  void twoPassListsWhatTheFiltersHid();

  // Batch C: qpy tests with no Qt counterpart until now
  void verificationFollowsDecisionsAndStaleness();
  void undoButtonFollowsDecisionHistory();
  void unknownDestinationSizeIsBlank();
  void destinationFolderSizeExcludesListingSize();
  void crashedCompareIsReportedAsAFailure();

  // Report 3
  void revertedOptionsMakeTheComparisonCurrent();
  void comparisonHasTheFocusAfterCompare();
  void preservedDecisionsKeepTheirUndoSteps();
  void overviewVisualAndSyncModes();
  void overviewVisualCountsExcludedRows();
  void unchangedItemsCannotBeExcluded();
  void foldersHoldingOnlyExcludedItemsAreHidden();
  void reviewDialogRequiresVerificationWhenEnabled();
  void reviewDialogVerifyIsOptionalAndStoppable();
  void reviewDialogEndpointsDoNotOverlap();
  void menuActionsShowTheirShortcuts();
  void profileSaveAsksForConfirmation();
  void switchingProfilePromptsForFuzzyChange();
  void exitPromptCancelReturnsCancel();
  void debugReportsFirstStdoutRead();
  void compareShowsFileListPhase();
  void profileLockReleasedWhenWindowDestroyed();
  void journalWarnsWhenLogIsLarge();
  void rsyncLogSizeIsMonitored();
};

void UiTest::initTestCase() {
  previousMessageHandler = qInstallMessageHandler(filterPlatformNoise);
  // Run the whole suite against a private configuration, state and cache.
  // Otherwise the window restores (and locks, and logs into) the user's
  // current profile, and a test's outcome depends on that profile.
  sandbox_ = std::make_unique<QTemporaryDir>();
  QVERIFY(sandbox_->isValid());
  qputenv("XDG_CONFIG_HOME", (sandbox_->path() + QStringLiteral("/config")).toUtf8());
  qputenv("XDG_STATE_HOME", (sandbox_->path() + QStringLiteral("/state")).toUtf8());
  qputenv("XDG_CACHE_HOME", (sandbox_->path() + QStringLiteral("/cache")).toUtf8());
  gSrc = sandbox_->path() + QStringLiteral("/src");
  gDst = sandbox_->path() + QStringLiteral("/dst");
  QVERIFY(QDir().mkpath(gSrc));
  QVERIFY(QDir().mkpath(gDst));
  qt_rsync::app::installTooltipStyle(*qApp);
  QCOMPARE(qApp->style()->styleHint(QStyle::SH_ToolTip_WakeUpDelay), 250);
  QCOMPARE(qApp->style()->styleHint(QStyle::SH_ToolTip_FallAsleepDelay), 0);
}

void UiTest::compareRendersFakeRsyncOutput() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString script = dir.path() + QStringLiteral("/rsync");
  QFile file(script);
  QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
  file.write("#!/bin/sh\n"
             "printf '%s\\n' "
             "'>f+++++++++|qt-rsync|123|qt-rsync|2026-11-23|qt-rsync|docs/a.txt' "
             "'*deleting|qt-rsync|0|qt-rsync||qt-rsync|old.txt' "
             "'.d..t......|qt-rsync|0|qt-rsync||qt-rsync|docs/'\n");
  file.close();
  QVERIFY(file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                              QFileDevice::ExeOwner));
  const QByteArray oldPath = qgetenv("PATH");
  qputenv("PATH", (dir.path() + ':' + QString::fromLocal8Bit(oldPath)).toLocal8Bit());

  ui::MainWindow window;
  const auto edits = QList<QLineEdit*>{window.findChild<QLineEdit*>("source-edit"),
                                       window.findChild<QLineEdit*>("destination-edit")};
  QVERIFY(edits.size() >= 2);
  edits.at(0)->setText(gSrc);
  edits.at(1)->setText(gDst);

  QAbstractButton* compare = nullptr;
  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->text() == QLatin1String("Compare")) compare = button;
  }
  QVERIFY(compare != nullptr);
  QVERIFY(compare->toolTip().contains(QStringLiteral("rsync dry run")));
  auto* mode = window.findChild<QComboBox*>();
  QVERIFY(mode != nullptr);
  QVERIFY(mode->toolTip().contains(QStringLiteral("Mirror:")));
  compare->click();
  QLineEdit* status = window.findChild<QLineEdit*>("status-label");
  QVERIFY(status != nullptr);
  QTRY_VERIFY_WITH_TIMEOUT(status->text().startsWith(QStringLiteral("Comparison complete")), 5000);
  QVERIFY(status->text().contains(QStringLiteral("3 changed item(s)")));
  QVERIFY(edits.at(0)->text().endsWith('/'));
  QVERIFY(edits.at(1)->text().endsWith('/'));
  const auto tables = comparisonPanes(window);
  QCOMPARE(tables.size(), 3);
  QVERIFY(tables.at(0)->model()->rowCount() >= 3);
  auto* progress = window.findChild<QProgressBar*>();
  QVERIFY(progress != nullptr);
  QVERIFY(progress->isHidden());
  // Any other method makes the comparison stale; do not assume which one
  // the window started with.
  mode->setCurrentIndex((mode->currentIndex() + 1) % mode->count());
  QVERIFY(status->text().contains(QStringLiteral("Stale comparison")));
  qputenv("PATH", oldPath);
}

void UiTest::compareKeepsNamesSplitAcrossReads() {
  // rsync's output reaches the window in arbitrary pipe chunks. A two-byte
  // UTF-8 character split between two reads must still decode as one
  // character, and the live count must see the record once.
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  QFile file(dir.path() + QStringLiteral("/rsync"));
  QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
  file.write("#!/bin/sh\n"
             "for a in \"$@\"; do [ \"$a\" = --list-only ] && exit 0; done\n"
             "printf '>f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|caf\\303'\n"
             "sleep 0.4\n"
             "printf '\\251.txt\\n'\n");
  file.close();
  QVERIFY(file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                              QFileDevice::ExeOwner));
  const QByteArray oldPath = qgetenv("PATH");
  qputenv("PATH", (dir.path() + ':' + QString::fromLocal8Bit(oldPath)).toLocal8Bit());
  ui::MainWindow window;
  window.findChild<QLineEdit*>("source-edit")->setText(gSrc);
  window.findChild<QLineEdit*>("destination-edit")->setText(gDst);
  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->text() == QLatin1String("Compare")) button->click();
  }
  auto* status = window.findChild<QLineEdit*>("status-label");
  QTRY_VERIFY_WITH_TIMEOUT(
      status->text().startsWith(QStringLiteral("Comparison complete")), 5000);
  QVERIFY(status->text().contains(QStringLiteral("1 changed item(s)")));
  auto* comparison = window.findChild<ui::ComparisonView*>();
  QVERIFY(comparison != nullptr);
  const std::string expected = QStringLiteral("café.txt").toStdString();
  QVERIFY(comparison->store().path_to_id.count(expected) == 1);
  qputenv("PATH", oldPath);
}

void UiTest::spaceExcludesEverySelectedItem() {
  QTemporaryDir dir;
  const QString script = dir.path() + QStringLiteral("/rsync");
  QFile file(script);
  QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
  file.write("#!/bin/sh\n"
             "printf '%s\\n' "
             "'>f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|a.txt' "
             "'>f+++++++++|qt-rsync|2|qt-rsync||qt-rsync|b.txt' "
             "'>f+++++++++|qt-rsync|3|qt-rsync||qt-rsync|c.txt'\n");
  file.close();
  file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                      QFileDevice::ExeOwner);
  const QByteArray oldPath = qgetenv("PATH");
  qputenv("PATH", (dir.path() + ':' + QString::fromLocal8Bit(oldPath)).toLocal8Bit());

  ui::MainWindow window;
  const auto edits = QList<QLineEdit*>{window.findChild<QLineEdit*>("source-edit"),
                                       window.findChild<QLineEdit*>("destination-edit")};
  edits.at(0)->setText(gSrc);
  edits.at(1)->setText(gDst);
  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->text() == QLatin1String("Compare")) button->click();
  }
  auto* status = window.findChild<QLineEdit*>("status-label");
  QTRY_VERIFY_WITH_TIMEOUT(status->text().startsWith(QStringLiteral("Comparison complete")), 5000);

  auto* comparison = window.findChild<ui::ComparisonView*>();
  QVERIFY(comparison != nullptr);
  const auto tables = comparisonPanes(window);
  auto* decisionTable = tables.at(1);
  auto* selection = decisionTable->selectionModel();
  const auto flags = QItemSelectionModel::SelectionFlag::Select |
                     QItemSelectionModel::SelectionFlag::Rows;
  QItemSelection itemSelection;
  itemSelection.select(decisionTable->model()->index(1, 4),
                       decisionTable->model()->index(3, 4));
  selection->select(itemSelection, flags);
  QVERIFY(!selection->selectedRows().isEmpty());
  QKeyEvent event(QEvent::KeyPress, Qt::Key_Space, Qt::KeyboardModifier::NoModifier);
  QApplication::sendEvent(decisionTable, &event);

  const auto items = comparison->decisions().explicitItems();
  int excluded = 0;
  for (const auto& item : items) {
    if (item.second == core::Decision::Exclude) ++excluded;
  }
  QVERIFY(excluded >= 3);
  QCheckBox* excludedToggle = nullptr;
  for (QCheckBox* box : window.findChildren<QCheckBox*>()) {
    if (box->accessibleName() == QLatin1String("Show excluded items")) {
      excludedToggle = box;
    }
  }
  QVERIFY(excludedToggle != nullptr);
  QVERIFY(!excludedToggle->text().isEmpty());
  const int hiddenRows = decisionTable->model()->rowCount();

  QAbstractButton* undo = nullptr;
  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->text() == QLatin1String("Undo")) undo = button;
  }
  QVERIFY(undo != nullptr);
  QVERIFY(undo->isEnabled());
  undo->click();
  QVERIFY(comparison->decisions().explicitItems().isEmpty());
  QVERIFY(decisionTable->model()->rowCount() > hiddenRows);
  QVERIFY(!undo->isEnabled());
  qputenv("PATH", oldPath);
}

void UiTest::spaceOnSelectionIsOneDecisionStep() {
  // A folder and one of its files are selected together. Each row toggles
  // from the state shown when Space was pressed, the views refresh once and
  // a single undo restores everything.
  ui::ComparisonView view;
  QVector<core::Change> changes;
  core::Change folder;
  folder.path = QStringLiteral("d");
  folder.action = core::Action::UpdateMetadata;
  folder.kind = core::Kind::Directory;
  core::Change first;
  first.path = QStringLiteral("d/a.txt");
  first.action = core::Action::Create;
  first.kind = core::Kind::File;
  core::Change second = first;
  second.path = QStringLiteral("d/b.txt");
  changes << folder << first << second;
  view.setChanges(changes);
  const auto tables = comparisonPanes(view);
  QCOMPARE(tables.size(), 3);
  QTableView* decisionTable = tables.at(1);
  QAbstractItemModel* model = decisionTable->model();
  int folderRow = -1;
  int fileRow = -1;
  for (int row = 0; row < model->rowCount(); ++row) {
    const QString path = model->index(row, 4).data(Qt::UserRole).toString();
    if (path == QLatin1String("d")) folderRow = row;
    if (path == QLatin1String("d/a.txt")) fileRow = row;
  }
  QVERIFY(folderRow >= 0 && fileRow >= 0);
  QItemSelection selection;
  selection.select(model->index(folderRow, 4), model->index(folderRow, 4));
  selection.select(model->index(fileRow, 4), model->index(fileRow, 4));
  decisionTable->selectionModel()->select(
      selection, QItemSelectionModel::Select | QItemSelectionModel::Rows);
  QSignalSpy changed(&view, &ui::ComparisonView::decisionChanged);
  QKeyEvent space(QEvent::KeyPress, Qt::Key_Space, Qt::NoModifier);
  QApplication::sendEvent(decisionTable, &space);
  QCOMPARE(changed.count(), 1);
  QCOMPARE(view.decisions().explicitDecision(QStringLiteral("d")),
           core::Decision::Exclude);
  QCOMPARE(view.decisions().explicitDecision(QStringLiteral("d/a.txt")),
           core::Decision::Exclude);
  QVERIFY(view.undoDecision());
  QVERIFY(!view.decisions().hasExplicit());
  QVERIFY(!view.undoDecision());
}

void UiTest::settingsDialogPersistsDiagnostics() {
  QTemporaryDir dir;
  qputenv("XDG_CONFIG_HOME", dir.path().toUtf8());
  qputenv("XDG_STATE_HOME", dir.path().toUtf8());
  ui::SettingsDialog dialog;
  QCOMPARE(dialog.findChildren<QTabWidget*>().size(), 1);
  QCOMPARE(dialog.findChildren<QCheckBox*>().size(), 16);
  bool journalNoteFound = false;
  for (QLabel* label : dialog.findChildren<QLabel*>()) {
    // The log-file setting is gone; the journal path follows the profile.
    QVERIFY2(label->text() != QLatin1String("Log file"),
             "the log-file setting must not be offered");
    if (label->text().contains(QStringLiteral("<profile>-journal.log"))) {
      journalNoteFound = true;
    }
  }
  QVERIFY(journalNoteFound);
  bool toolsTableFound = false;
  for (QTableWidget* table : dialog.findChildren<QTableWidget*>()) {
    if (table->columnCount() == 7 &&
        table->horizontalHeaderItem(0) != nullptr &&
        table->horizontalHeaderItem(0)->text() == QLatin1String("Name") &&
        table->horizontalHeaderItem(4)->text() == QLatin1String("Directories") &&
        table->horizontalHeaderItem(5)->text() == QLatin1String("Journal") &&
        table->horizontalHeaderItem(6)->text() == QLatin1String("Terminal")) {
      toolsTableFound = true;
    }
  }
  QVERIFY(toolsTableFound);
  for (QCheckBox* box : dialog.findChildren<QCheckBox*>()) {
    if (box->text().contains(QStringLiteral("diagnostics"))) box->setChecked(true);
    if (box->text().contains(QStringLiteral("Play a sound"))) {
      QVERIFY2(!box->isChecked(), "completion sounds must default to off");
    }
    if (box->text().contains(QStringLiteral("Require verification"))) {
      QVERIFY2(!box->isChecked(), "verification must default to off");
    }
  }
  for (QDialogButtonBox* buttons : dialog.findChildren<QDialogButtonBox*>()) {
    for (QAbstractButton* button : buttons->buttons()) {
      if (button->text().contains(QStringLiteral("OK"))) {
        const_cast<QAbstractButton*>(button)->click();
      }
    }
  }
  core::storage::Settings settings;
  QVERIFY(settings.value(QStringLiteral("logging/timing")).toBool());
}

void UiTest::settingsDefaultsResetOnlyCurrentTab() {
  ui::SettingsDialog dialog;
  auto* tabs = dialog.findChild<QTabWidget*>();
  QVERIFY(tabs != nullptr);
  const auto findBox = [&dialog](const QString& text) {
    for (QCheckBox* box : dialog.findChildren<QCheckBox*>()) {
      if (box->text().contains(text)) return box;
    }
    return static_cast<QCheckBox*>(nullptr);
  };
  auto* sound = findBox(QStringLiteral("Play a sound"));
  auto* raw = findBox(QStringLiteral("Log raw rsync output"));
  auto* verification = findBox(QStringLiteral("Require verification"));
  QVERIFY(sound && raw && verification);
  auto* logSize = tabs->widget(1)->findChild<QSpinBox*>();
  QVERIFY(logSize != nullptr);
  QCOMPARE(logSize->value(), 1024);
  bool perProfileLabel = false;
  for (QLabel* label : tabs->widget(1)->findChildren<QLabel*>()) {
    if (label->text().contains(QStringLiteral("this profile's logs"))) {
      perProfileLabel = true;
    }
  }
  QVERIFY(perProfileLabel);
  QVERIFY(tabs->widget(3)->findChild<QSpinBox*>() == nullptr);
  logSize->setValue(5);
  sound->setChecked(false);
  raw->setChecked(true);
  verification->setChecked(true);
  QPushButton* defaults = nullptr;
  for (QPushButton* button : dialog.findChildren<QPushButton*>()) {
    if (button->text() == QLatin1String("Defaults")) defaults = button;
  }
  QVERIFY(defaults != nullptr);

  tabs->setCurrentIndex(0);
  defaults->click();
  QVERIFY(!sound->isChecked());
  QCOMPARE(logSize->value(), 5);
  QVERIFY(raw->isChecked());
  QVERIFY(verification->isChecked());

  tabs->setCurrentIndex(1);
  defaults->click();
  QVERIFY(!raw->isChecked());
  QCOMPARE(logSize->value(), 1024);
  QVERIFY(verification->isChecked());

  tabs->setCurrentIndex(3);
  defaults->click();
  QVERIFY(!verification->isChecked());
}

void UiTest::rsyncLogRequiresSessionLogging() {
  QTemporaryDir dir;
  EnvGuard configEnv("XDG_CONFIG_HOME");
  EnvGuard stateEnv("XDG_STATE_HOME");
  EnvGuard cacheEnv("XDG_CACHE_HOME");
  qputenv("XDG_CONFIG_HOME", (dir.path() + QStringLiteral("/config")).toUtf8());
  qputenv("XDG_STATE_HOME", (dir.path() + QStringLiteral("/state")).toUtf8());
  qputenv("XDG_CACHE_HOME", (dir.path() + QStringLiteral("/cache")).toUtf8());

  ui::SettingsDialog dialog;
  const auto findBox = [&dialog](const QString& text) {
    for (QCheckBox* box : dialog.findChildren<QCheckBox*>()) {
      if (box->text() == text) return box;
    }
    return static_cast<QCheckBox*>(nullptr);
  };
  auto* session = findBox(QStringLiteral("Enable logging"));
  auto* raw = findBox(QStringLiteral("Log raw rsync output"));
  auto* compareLog = findBox(QStringLiteral("Compare (dry run)"));
  auto* metadataLog =
      findBox(QStringLiteral("Destination metadata listing(s)"));
  auto* syncLog = findBox(QStringLiteral("Synchronization"));
  auto* verifyLog = findBox(QStringLiteral("Verification (second dry run)"));
  QVERIFY(session != nullptr && raw != nullptr);
  QVERIFY(compareLog && metadataLog && syncLog && verifyLog);
  session->setChecked(true);
  raw->setChecked(true);
  QVERIFY(raw->isEnabled());
  for (QCheckBox* box : {compareLog, metadataLog, syncLog, verifyLog}) {
    QVERIFY(box->isEnabled());
  }
  session->setChecked(false);
  QVERIFY(!raw->isEnabled());
  QVERIFY(!raw->isChecked());
  for (QCheckBox* box : {compareLog, metadataLog, syncLog, verifyLog}) {
    QVERIFY(!box->isEnabled());
  }
  for (QDialogButtonBox* buttons : dialog.findChildren<QDialogButtonBox*>()) {
    for (QAbstractButton* button : buttons->buttons()) {
      if (button->text().contains(QStringLiteral("OK"))) {
        const_cast<QAbstractButton*>(button)->click();
      }
    }
  }
  core::storage::Settings settings;
  QVERIFY(!settings.value(QStringLiteral("logging/enabled")).toBool());
  QVERIFY(!settings.value(QStringLiteral("logging/rsync_output")).toBool());
  for (const char* key : {"logging/rsync_compare", "logging/rsync_metadata",
                          "logging/rsync_synchronization",
                          "logging/rsync_verification"}) {
    QVERIFY(!settings.value(QLatin1String(key)).toBool());
  }
}

void UiTest::profileEditorSelectsFuzzyOption() {
  core::SyncProfile profile;
  ui::ProfileEditorDialog dialog(profile);
  auto* combo = dialog.findChild<QComboBox*>(QStringLiteral("fuzzy-combo"));
  QVERIFY(combo != nullptr);
  QCOMPARE(combo->count(), 4);
  QCOMPARE(combo->currentData().toInt(), 0);
  QVERIFY(combo->toolTip().contains(QStringLiteral("--fuzzy-tree")));
  QVERIFY(combo->toolTip().contains(QStringLiteral("Delete timing to After")));
  QVERIFY(combo->toolTip().contains(
      QStringLiteral("whole-file selector is independent")));
  QVERIFY(combo->itemData(0, Qt::ToolTipRole).toString().contains(
      QStringLiteral("no fuzzy basis search")));
  QVERIFY(combo->itemData(1, Qt::ToolTipRole).toString().contains(
      QStringLiteral("same directory")));
  QVERIFY(combo->itemData(2, Qt::ToolTipRole).toString().contains(
      QStringLiteral("whole destination tree")));
  QVERIFY(combo->itemData(2, Qt::ToolTipRole).toString().contains(
      QStringLiteral("extended/link support")));
  QVERIFY(combo->itemData(3, Qt::ToolTipRole).toString().contains(
      QStringLiteral("Rarely needed")));
  for (QLabel* label : dialog.findChildren<QLabel*>()) {
    if (label->text() == QLatin1String("Fuzzy basis:")) {
      QVERIFY(label->toolTip().contains(QStringLiteral("Choose how rsync")));
    }
  }

  // The first group is Sync; transfer checkboxes sit at the top of the
  // Transfer options tab in two columns, and Copy symlinks lives on the
  // Preservation tab.
  QStringList groupTitles;
  for (QGroupBox* group : dialog.findChildren<QGroupBox*>()) {
    groupTitles << group->title();
  }
  QVERIFY(groupTitles.contains(QStringLiteral("Sync")));
  QVERIFY(groupTitles.contains(QStringLiteral("Transfer options")));
  QVERIFY(!groupTitles.contains(QStringLiteral("Transfer")));
  auto* tabs = dialog.findChild<QTabWidget*>();
  QVERIFY(tabs != nullptr);
  QCheckBox* copyLinks = nullptr;
  for (QCheckBox* box : dialog.findChildren<QCheckBox*>()) {
    if (box->text() == QLatin1String("Copy symlinks as copies")) copyLinks = box;
  }
  QVERIFY(copyLinks != nullptr);
  QVERIFY(tabs->widget(1)->isAncestorOf(copyLinks));
  QVERIFY(!tabs->widget(0)->isAncestorOf(copyLinks));
  dialog.show();
  QTest::qWait(10);
  auto* syncMode = dialog.findChild<QComboBox*>(QStringLiteral("Sync mode"));
  QVERIFY(syncMode != nullptr);
  auto* timing = dialog.findChild<QComboBox*>(QStringLiteral("Delete timing"));
  QVERIFY(timing != nullptr);
  const auto posOf = [&dialog](QWidget* widget) {
    return widget->mapTo(&dialog, QPoint(0, 0));
  };
  QCOMPARE(posOf(syncMode).y(), posOf(timing).y());
  QVERIFY(posOf(syncMode).x() < posOf(timing).x());
  const auto findCheck = [&dialog](const QString& text) {
    for (QCheckBox* box : dialog.findChildren<QCheckBox*>()) {
      if (box->text() == text) return box;
    }
    return static_cast<QCheckBox*>(nullptr);
  };
  auto* compressBox = findCheck(QStringLiteral("Compress data during transfer"));
  auto* checksumBox = findCheck(QStringLiteral("Compare files by checksum"));
  auto* partialBox =
      findCheck(QStringLiteral("Keep partial files in .rsync-partial"));
  auto* inplaceBox = findCheck(QStringLiteral("Update files in place"));
  auto* oneFsBox =
      findCheck(QStringLiteral("Do not cross file-system boundaries"));
  auto* ignoreBox = findCheck(QStringLiteral("Ignore modification times"));
  auto* sparseBox =
      findCheck(QStringLiteral("Transfer sparse files efficiently"));
  QVERIFY(compressBox && checksumBox && partialBox && inplaceBox &&
          oneFsBox && ignoreBox && sparseBox);
  QCOMPARE(posOf(compressBox).y(), posOf(checksumBox).y());
  QVERIFY(posOf(compressBox).x() < posOf(checksumBox).x());
  QCOMPARE(posOf(partialBox).y(), posOf(inplaceBox).y());
  QVERIFY(posOf(partialBox).x() < posOf(inplaceBox).x());
  QCOMPARE(posOf(oneFsBox).y(), posOf(ignoreBox).y());
  QVERIFY(posOf(oneFsBox).x() < posOf(ignoreBox).x());
  QVERIFY(posOf(sparseBox).y() > posOf(oneFsBox).y());
  for (QCheckBox* box :
       {compressBox, checksumBox, partialBox, inplaceBox, oneFsBox, ignoreBox,
        sparseBox}) {
    QVERIFY(posOf(box).y() < posOf(combo).y());
  }

  combo->setCurrentIndex(combo->findData(1));
  QVERIFY(dialog.profile().transfer.fuzzy);
  QVERIFY(!dialog.profile().transfer.fuzzyTree);
  QCOMPARE(timing->currentData().toInt(),
           static_cast<int>(core::DeleteTiming::After));
  QVERIFY(!timing->isEnabled());
  auto* hint = dialog.findChild<QLabel*>(QStringLiteral("fuzzy-hint"));
  QVERIFY(hint != nullptr);
  QVERIFY(hint->text().contains(QStringLiteral("Searches the same directory")));
  auto* wholeMode =
      dialog.findChild<QComboBox*>(QStringLiteral("whole-file-mode"));
  QVERIFY(wholeMode != nullptr);
  QCOMPARE(wholeMode->count(), 3);
  QCOMPARE(wholeMode->currentData().toInt(),
           static_cast<int>(core::WholeFileMode::Auto));
  QVERIFY(wholeMode->isEnabled());

  core::SyncProfile tree;
  ui::ProfileEditorDialog treeDialog(tree);
  auto* treeCombo =
      treeDialog.findChild<QComboBox*>(QStringLiteral("fuzzy-combo"));
  QVERIFY(treeCombo != nullptr);
  treeCombo->setCurrentIndex(treeCombo->findData(2));
  QVERIFY(!treeDialog.profile().transfer.fuzzy);
  QVERIFY(treeDialog.profile().transfer.fuzzyTree);
  auto* treeTiming =
      treeDialog.findChild<QComboBox*>(QStringLiteral("Delete timing"));
  QVERIFY(treeTiming != nullptr);
  QVERIFY(treeTiming->isEnabled());
  auto* treeHint = treeDialog.findChild<QLabel*>(QStringLiteral("fuzzy-hint"));
  QVERIFY(treeHint != nullptr);
  QVERIFY(treeHint->text().contains(
      QStringLiteral("Searches the whole destination tree")));
  auto* treeWhole = treeDialog.findChild<QComboBox*>(
      QStringLiteral("whole-file-mode"));
  QVERIFY(treeWhole != nullptr);
  QVERIFY(treeWhole->isEnabled());
  treeWhole->setCurrentIndex(
      treeWhole->findData(static_cast<int>(core::WholeFileMode::Whole)));
  QCOMPARE(treeDialog.profile().transfer.wholeFileMode,
           core::WholeFileMode::Whole);
  QVERIFY(treeHint->text().contains(
      QStringLiteral("Searches the whole destination tree")));
  QVERIFY(!treeHint->text().contains(QStringLiteral("--whole-file")));
  treeWhole->setCurrentIndex(
      treeWhole->findData(static_cast<int>(core::WholeFileMode::Delta)));
  QCOMPARE(treeDialog.profile().transfer.wholeFileMode,
           core::WholeFileMode::Delta);
  treeWhole->setCurrentIndex(
      treeWhole->findData(static_cast<int>(core::WholeFileMode::Auto)));
  QCOMPARE(treeDialog.profile().transfer.wholeFileMode,
           core::WholeFileMode::Auto);
  auto* linkBox = treeDialog.findChild<QCheckBox*>(
      QStringLiteral("Share inodes for tree matches (--fuzzy-tree-link)"));
  QVERIFY(linkBox != nullptr);
  QVERIFY(linkBox->isEnabled());
  QVERIFY(!linkBox->isChecked());
  QVERIFY(!treeDialog.profile().transfer.fuzzyTreeLink);
  QVERIFY(linkBox->toolTip().contains(QStringLiteral("--fuzzy-tree-link")));
  linkBox->setChecked(true);
  QVERIFY(treeDialog.profile().transfer.fuzzyTreeLink);
  QVERIFY(treeHint->text().contains(
      QStringLiteral("Searches the whole destination tree")));
  treeDialog.show();
  QTest::qWait(10);
  QVERIFY2(treeHint->geometry().bottom() < treeWhole->geometry().top(),
           qPrintable(QStringLiteral("hint bottom %1, next top %2")
                          .arg(treeHint->geometry().bottom())
                          .arg(treeWhole->geometry().top())));
  treeCombo->showPopup();
  QTest::qWait(10);
  QCOMPARE(treeCombo->view()->currentIndex().row(), 2);
  treeCombo->hidePopup();

  core::SyncProfile both;
  ui::ProfileEditorDialog bothDialog(both);
  auto* bothCombo =
      bothDialog.findChild<QComboBox*>(QStringLiteral("fuzzy-combo"));
  QVERIFY(bothCombo != nullptr);
  bothCombo->setCurrentIndex(bothCombo->findData(3));
  QVERIFY(bothDialog.profile().transfer.fuzzy);
  QVERIFY(bothDialog.profile().transfer.fuzzyTree);
  auto* bothHint = bothDialog.findChild<QLabel*>(QStringLiteral("fuzzy-hint"));
  QVERIFY(bothHint != nullptr);
  QVERIFY(bothHint->text().contains(
      QStringLiteral("Tries the destination tree first")));
  auto* bothWhole = bothDialog.findChild<QComboBox*>(
      QStringLiteral("whole-file-mode"));
  QVERIFY(bothWhole != nullptr);
  QVERIFY(bothWhole->isEnabled());
  auto* bothLink = bothDialog.findChild<QCheckBox*>(
      QStringLiteral("Share inodes for tree matches (--fuzzy-tree-link)"));
  QVERIFY(bothLink != nullptr && bothLink->isEnabled());
  bothCombo->setCurrentIndex(bothCombo->findData(0));
  QVERIFY(bothWhole->isEnabled());
  QVERIFY(!bothLink->isEnabled());
  QVERIFY(!bothLink->isChecked());
  QVERIFY(!bothDialog.profile().transfer.fuzzyTreeLink);
  QCOMPARE(bothHint->text(), QStringLiteral("No fuzzy basis search."));
}

void UiTest::syncDialogOffersDryRunAndLogReview() {
  core::SyncProfile profile;
  profile.source = core::parseEndpoint(QStringLiteral("/src/"));
  profile.destination = core::parseEndpoint(QStringLiteral("/dst/"));
  QVector<core::Change> changes(1);
  changes[0].path = QStringLiteral("a.txt");
  changes[0].action = core::Action::Create;
  changes[0].kind = core::Kind::File;
  const core::ExecutionPlan plan =
      core::buildExecutionPlan(profile, changes, core::Decisions());
  const auto findBox = [](QWidget& dialog, const QString& text) {
    for (QCheckBox* box : dialog.findChildren<QCheckBox*>()) {
      if (box->text().contains(text)) return box;
    }
    return static_cast<QCheckBox*>(nullptr);
  };

  ui::SyncDialog dialog(profile, plan, QStringLiteral("/tmp/rules"));
  dialog.show();
  QTest::qWait(10);
  auto* synchronizeNow =
      dialog.findChild<QPushButton*>(QStringLiteral("synchronize-button"));
  auto* closeButton =
      dialog.findChild<QPushButton*>(QStringLiteral("close-button"));
  QVERIFY(synchronizeNow != nullptr && !synchronizeNow->icon().isNull());
  QVERIFY(closeButton != nullptr && !closeButton->icon().isNull());
  bool sawRetained = false;
  for (QLabel* label : dialog.findChildren<QLabel*>()) {
    if (label->text() == QStringLiteral("Retained in Destination")) {
      sawRetained = true;
      QVERIFY(label->width() >= label->sizeHint().width());
    }
  }
  QVERIFY(sawRetained);
  auto* dry = findBox(dialog, QStringLiteral("Dry run instead"));
  QVERIFY(dry != nullptr);
  QVERIFY(dry->isEnabled());
  QVERIFY(dry->toolTip().contains(QStringLiteral("--fuzzy-tree")));
  QVERIFY(!dry->isChecked());
  auto* compareAgain = findBox(dialog, QStringLiteral("Compare again"));
  QVERIFY(compareAgain != nullptr && compareAgain->isEnabled());
  dry->setChecked(true);
  QVERIFY(!compareAgain->isEnabled());
  QVERIFY(findBox(dialog, QStringLiteral("Review the rsync log")) == nullptr);
  auto* live = findBox(dialog, QStringLiteral("Show live rsync output"));
  QVERIFY(live != nullptr);
  QVERIFY(live->isEnabled());
  QVERIFY(live->isChecked());
  QVERIFY(live->toolTip().contains(QStringLiteral("tails")));

  ui::SyncDialog logged(profile, plan, QStringLiteral("/tmp/rules"), nullptr,
                        false, false, QStringLiteral("rsync"), false);
  QVERIFY(findBox(logged, QStringLiteral("Review the rsync log")) == nullptr);

  auto* note = dialog.findChild<QLabel*>(
      QStringLiteral("comparison-hidden-note"));
  QVERIFY(note != nullptr && note->isHidden());
  ui::SyncDialog hidden(profile, plan, QStringLiteral("/tmp/rules"), nullptr,
                        false, false, QStringLiteral("rsync"), false, false,
                        false, true);
  hidden.show();
  QTest::qWait(10);
  auto* hiddenNote = hidden.findChild<QLabel*>(
      QStringLiteral("comparison-hidden-note"));
  QVERIFY(hiddenNote != nullptr && hiddenNote->isVisible());
  QVERIFY(hiddenNote->text().contains(
      QStringLiteral("hidden behind the log viewer")));
  QVERIFY(hiddenNote->text().contains(
      QStringLiteral("Exit this dialog and close the log viewer")));
  QVERIFY(hiddenNote->styleSheet().contains(QStringLiteral("font-weight: bold")));
  auto* compareAgainBox = findBox(hidden, QStringLiteral("Compare again"));
  QVERIFY(compareAgainBox != nullptr);
  QVERIFY(hiddenNote->y() > compareAgainBox->y());
}

void UiTest::profileEditorDisablesBackupWithoutClearingPath() {
  core::SyncProfile profile;
  profile.backup.directory = QStringLiteral("/tmp/keep-this-backup");
  ui::ProfileEditorDialog dialog(profile);
  auto* tabs = dialog.findChild<QTabWidget*>();
  QVERIFY(tabs != nullptr);
  QCheckBox* enable = nullptr;
  QCheckBox* protect = nullptr;
  for (QCheckBox* box : dialog.findChildren<QCheckBox*>()) {
    if (box->text() == QStringLiteral("Enable backups")) enable = box;
    if (box->text() == QStringLiteral("Protect nested backup directory")) {
      protect = box;
    }
  }
  QVERIFY(enable != nullptr && protect != nullptr);
  auto* backupEdit =
      dialog.findChild<QLineEdit*>(QStringLiteral("backup-directory"));
  QVERIFY(backupEdit != nullptr);
  QVERIFY(tabs->widget(2)->isAncestorOf(enable));
  QVERIFY(enable->isChecked());
  QVERIFY(backupEdit->isEnabled());
  QVERIFY(protect->isEnabled());
  enable->setChecked(false);
  QVERIFY(!dialog.profile().backup.enabled());
  QVERIFY(!dialog.profile().backup.enabledFlag);
  QCOMPARE(dialog.profile().backup.directory,
           QStringLiteral("/tmp/keep-this-backup"));
  QVERIFY(!backupEdit->isEnabled());
  QVERIFY(!protect->isEnabled());
  enable->setChecked(true);
  QVERIFY(dialog.profile().backup.enabled());
  QVERIFY(dialog.profile().backup.enabledFlag);
  QVERIFY(backupEdit->isEnabled());
  QVERIFY(protect->isEnabled());

  core::SyncProfile empty;
  ui::ProfileEditorDialog emptyDialog(empty);
  QCheckBox* emptyEnable = nullptr;
  QCheckBox* emptyProtect = nullptr;
  for (QCheckBox* box : emptyDialog.findChildren<QCheckBox*>()) {
    if (box->text() == QStringLiteral("Enable backups")) emptyEnable = box;
    if (box->text() == QStringLiteral("Protect nested backup directory")) {
      emptyProtect = box;
    }
  }
  auto* emptyEdit = emptyDialog.findChild<QLineEdit*>(
      QStringLiteral("backup-directory"));
  QVERIFY(emptyEnable && emptyProtect && emptyEdit);
  QVERIFY(!emptyEnable->isChecked());
  QVERIFY(!emptyEdit->isEnabled());
  QVERIFY(!emptyProtect->isEnabled());
  QVERIFY(!emptyDialog.profile().backup.enabled());
  QVERIFY(!emptyDialog.profile().backup.enabledFlag);
}

void UiTest::profileDefaultsResetOnlyTheCurrentTab() {
  core::SyncProfile profile;
  profile.transfer.compress = true;
  profile.preservation.archive = false;
  profile.backup.directory = QStringLiteral("/tmp/keep-this-backup");
  ui::ProfileEditorDialog dialog(profile);
  auto* tabs = dialog.findChild<QTabWidget*>();
  QVERIFY(tabs != nullptr);
  QAbstractButton* defaults = nullptr;
  for (QPushButton* button : dialog.findChildren<QPushButton*>()) {
    if (button->text() == QLatin1String("Defaults")) defaults = button;
  }
  QVERIFY(defaults != nullptr);
  QCOMPARE(tabs->currentIndex(), 0);

  defaults->click();
  QVERIFY(!dialog.profile().transfer.compress);
  QVERIFY(!dialog.profile().preservation.archive);
  QCOMPARE(dialog.profile().backup.directory,
           QStringLiteral("/tmp/keep-this-backup"));

  tabs->setCurrentIndex(1);
  defaults->click();
  QVERIFY(dialog.profile().preservation.archive);
  QCOMPARE(dialog.profile().backup.directory,
           QStringLiteral("/tmp/keep-this-backup"));
}

void UiTest::logMenuCanClearRsyncLogSeparately() {
  QTemporaryDir dir;
  EnvGuard configEnv("XDG_CONFIG_HOME");
  EnvGuard stateEnv("XDG_STATE_HOME");
  EnvGuard cacheEnv("XDG_CACHE_HOME");
  qputenv("XDG_CONFIG_HOME", (dir.path() + QStringLiteral("/config")).toUtf8());
  qputenv("XDG_STATE_HOME", (dir.path() + QStringLiteral("/state")).toUtf8());
  qputenv("XDG_CACHE_HOME", (dir.path() + QStringLiteral("/cache")).toUtf8());
  QDir().mkpath(dir.path() + QStringLiteral("/config/qt-rsync"));
  {
    QFile settings(dir.path() + QStringLiteral("/config/qt-rsync/settingsrc"));
    QVERIFY(settings.open(QIODevice::WriteOnly));
    settings.write("[logging]\nenabled=true\nrsync_output=true\n");
  }
  const QString cache = dir.path() + QStringLiteral("/cache/qt-rsync");
  QDir().mkpath(cache);
  {
    QFile journal(cache + QStringLiteral("/session-journal.log"));
    QVERIFY(journal.open(QIODevice::WriteOnly));
    journal.write(QByteArray(1024, 'j'));
    QFile raw(cache + QStringLiteral("/session-rsync.log"));
    QVERIFY(raw.open(QIODevice::WriteOnly));
    raw.write(QByteArray(4096, 'r'));
  }

  {
    core::storage::Settings settings;
    QVERIFY(settings.value(QStringLiteral("logging/enabled")).toBool());
    QVERIFY(settings.value(QStringLiteral("logging/rsync_output")).toBool());
  }
  ui::MainWindow window;
  window.applyStartupOptions(app::StartupOptions());
  QToolButton* log = nullptr;
  for (QToolButton* button : window.findChildren<QToolButton*>()) {
    if (button->accessibleName() == QLatin1String("Logs")) log = button;
  }
  QVERIFY(log != nullptr && log->menu() != nullptr);
  QAction* clearRsync = nullptr;
  for (QAction* action : log->menu()->actions()) {
    if (action->text().startsWith(QLatin1String("Clear logs..."))) clearRsync = action;
  }
  QVERIFY(clearRsync != nullptr);
  log->menu()->aboutToShow();
  QVERIFY(clearRsync->isEnabled());

  bool checked = false;
  QStringList labels;
  QTimer::singleShot(50, [&checked, &labels]() {
    QWidget* modal = QApplication::activeModalWidget();
    auto* dialog = dynamic_cast<QDialog*>(modal);
    if (dialog == nullptr) return;
    for (QCheckBox* box : dialog->findChildren<QCheckBox*>()) {
      labels << box->text();
      if (box->text().contains("Session journal")) box->setChecked(false);
      if (box->text().contains("Raw rsync log") && box->isChecked()) {
        checked = true;
      }
    }
    for (QAbstractButton* button : dialog->findChildren<QAbstractButton*>()) {
      if (button->text().contains(QStringLiteral("OK"))) button->click();
    }
  });
  clearRsync->trigger();
  QVERIFY(checked);
  const QString allLabels = labels.join(QLatin1Char('\n'));
  QVERIFY(allLabels.contains("Session journal"));
  QVERIFY(allLabels.contains("4.10 KB"));
  QFile rawFile(cache + QStringLiteral("/session-rsync.log"));
  QVERIFY(rawFile.open(QIODevice::ReadOnly));
  QCOMPARE(rawFile.size(), 0);
  QFile journalFile(cache + QStringLiteral("/session-journal.log"));
  QVERIFY(journalFile.open(QIODevice::ReadOnly));
  QCOMPARE(journalFile.size(), 1024);

  bool journalCleared = false;
  QTimer::singleShot(50, [&journalCleared]() {
    QWidget* modal = QApplication::activeModalWidget();
    auto* dialog = dynamic_cast<QDialog*>(modal);
    if (dialog == nullptr) return;
    for (QCheckBox* box : dialog->findChildren<QCheckBox*>()) {
      if (box->text().contains("Raw rsync log")) box->setChecked(false);
    }
    for (QAbstractButton* button : dialog->findChildren<QAbstractButton*>()) {
      if (button->text().contains(QStringLiteral("OK"))) button->click();
    }
    journalCleared = true;
  });
  clearRsync->trigger();
  QVERIFY(journalCleared);
  QFile journalAfter(cache + QStringLiteral("/session-journal.log"));
  QVERIFY(journalAfter.open(QIODevice::ReadOnly));
  const QString journalTextAfter = QString::fromUtf8(journalAfter.readAll());
  QVERIFY(journalTextAfter.contains("===== qt-rsync session"));
  QVERIFY(journalTextAfter.contains("No profile loaded"));
  QVERIFY(journalTextAfter.contains("Rsync program:"));
  QVERIFY(journalTextAfter.contains("rsync version:"));

  // Clearing must remain possible after raw logging is switched off, so a
  // large stale log can still be removed.
  {
    core::storage::Settings settings;
    settings.setValue(QStringLiteral("logging/enabled"), false);
    settings.sync();
  }
  window.applyStartupOptions(app::StartupOptions());
  {
    QFile raw(cache + QStringLiteral("/session-rsync.log"));
    QVERIFY(raw.open(QIODevice::WriteOnly | QIODevice::Truncate));
    raw.write(QByteArray(4096, 'r'));
  }
  bool clearedAgain = false;
  QTimer::singleShot(50, [&clearedAgain]() {
    QWidget* modal = QApplication::activeModalWidget();
    auto* dialog = dynamic_cast<QDialog*>(modal);
    if (dialog == nullptr) return;
    for (QCheckBox* box : dialog->findChildren<QCheckBox*>()) {
      if (box->text().contains("Session journal")) box->setChecked(false);
    }
    for (QAbstractButton* button : dialog->findChildren<QAbstractButton*>()) {
      if (button->text().contains(QStringLiteral("OK"))) button->click();
    }
    clearedAgain = true;
  });
  clearRsync->trigger();
  QVERIFY(clearedAgain);
  QFile rawAgain(cache + QStringLiteral("/session-rsync.log"));
  QVERIFY(rawAgain.open(QIODevice::ReadOnly));
  QCOMPARE(rawAgain.size(), 0);
}

void UiTest::syncDryRunDoesNotWrite() {
  QTemporaryDir dir;
  EnvGuard configEnv("XDG_CONFIG_HOME");
  EnvGuard stateEnv("XDG_STATE_HOME");
  EnvGuard cacheEnv("XDG_CACHE_HOME");
  qputenv("XDG_CONFIG_HOME", (dir.path() + QStringLiteral("/config")).toUtf8());
  qputenv("XDG_STATE_HOME", (dir.path() + QStringLiteral("/state")).toUtf8());
  qputenv("XDG_CACHE_HOME", (dir.path() + QStringLiteral("/cache")).toUtf8());

  QTemporaryDir bin;
  const QString counter = bin.path() + QStringLiteral("/writes");
  QFile script(bin.path() + QStringLiteral("/rsync"));
  QVERIFY(script.open(QIODevice::WriteOnly | QIODevice::Text));
  script.write("#!/bin/sh\n"
               "case \"$*\" in\n"
               "  *--list-only*) exit 0 ;;\n"
               "  *--dry-run*) printf '%s\\n' "
               "'>f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|a.txt'; exit 0 ;;\n"
               "esac\n"
               "echo write >> '" + counter.toUtf8() + "'\n"
               "printf '%s\\n' 'sent 1 bytes  received 1 bytes'\n"
               "exit 0\n");
  script.close();
  script.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                        QFileDevice::ExeOwner);
  const QByteArray oldPath = qgetenv("PATH");
  qputenv("PATH", (bin.path() + ':' + QString::fromLocal8Bit(oldPath)).toLocal8Bit());

  ui::MainWindow window;
  window.findChild<QLineEdit*>("source-edit")->setText(gSrc);
  window.findChild<QLineEdit*>("destination-edit")->setText(gDst);
  QAbstractButton* compare = nullptr;
  QAbstractButton* sync = nullptr;
  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->text() == QLatin1String("Compare")) compare = button;
    if (button->text() == QLatin1String("Synchronize")) sync = button;
  }
  QVERIFY(compare && sync);
  auto* status = window.findChild<QLineEdit*>("status-label");
  compare->click();
  QTRY_VERIFY_WITH_TIMEOUT(status->text().startsWith("Comparison complete"), 5000);
  QTimer::singleShot(200, []() {
    for (QWidget* widget : QApplication::topLevelWidgets()) {
      auto* dialog = dynamic_cast<QDialog*>(widget);
      if (dialog == nullptr ||
          !dialog->windowTitle().contains("synchronization")) {
        continue;
      }
      for (QCheckBox* box : dialog->findChildren<QCheckBox*>()) {
        if (box->text().contains("Dry run instead")) box->setChecked(true);
      }
      for (QAbstractButton* button : dialog->findChildren<QAbstractButton*>()) {
        if (button->text().contains("Synchronize")) button->click();
      }
      return;
    }
  });
  sync->click();
  QTRY_VERIFY_WITH_TIMEOUT(
      status->text().contains("Dry run complete: no files were written"), 8000);
  QVERIFY(!QFile::exists(counter));
  const QString journal = journalText(window);
  QVERIFY(journal.contains("Synchronization dry run complete; no files were written"));
  QVERIFY(journal.contains("--dry-run"));
  qputenv("PATH", oldPath);
}

void UiTest::syncLiveOutputWindowTailsRuns() {
  QTemporaryDir dir;
  EnvGuard configEnv("XDG_CONFIG_HOME");
  EnvGuard stateEnv("XDG_STATE_HOME");
  EnvGuard cacheEnv("XDG_CACHE_HOME");
  qputenv("XDG_CONFIG_HOME", (dir.path() + QStringLiteral("/config")).toUtf8());
  qputenv("XDG_STATE_HOME", (dir.path() + QStringLiteral("/state")).toUtf8());
  qputenv("XDG_CACHE_HOME", (dir.path() + QStringLiteral("/cache")).toUtf8());

  QTemporaryDir bin;
  QFile script(bin.path() + QStringLiteral("/rsync"));
  QVERIFY(script.open(QIODevice::WriteOnly | QIODevice::Text));
  script.write("#!/bin/sh\n"
               "case \"$*\" in\n"
               "  *--list-only*) exit 0 ;;\n"
               "  *--dry-run*) printf '%s\\n' "
               "'>f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|a.txt'; "
               "printf '%s\\n' '      500  50%  1.00MB/s    0:00:01 (xfr#1, to-chk=1/2)'; "
               "printf '%s\\n' "
               "'     1000 100%  1.00MB/s    0:00:00 (xfr#1, to-chk=0/2)'; "
               "printf '%s\\n' 'sent 1 bytes  received 1 bytes'; exit 0 ;;\n"
               "esac\n"
               "printf '%s\\n' "
               "'>f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|b.txt'\n"
               "printf '%s\\n' "
               "'found tree basis: old/b.txt => b.txt (copy)'\n"
               "printf '%s\\n' 'backed up b.txt to b.txt~'\n"
               "printf '%s\\n' "
               "'*deleting  |qt-rsync|0|qt-rsync|1969/12/31-17:00:00|qt-rsync|old.txt'\n"
               "printf '%s\\n' 'sent 1 bytes  received 1 bytes'\n");
  script.close();
  script.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                        QFileDevice::ExeOwner);
  const QByteArray oldPath = qgetenv("PATH");
  EnvGuard pathEnv("PATH");
  qputenv("PATH", (bin.path() + ':' + QString::fromLocal8Bit(oldPath)).toLocal8Bit());

  ui::MainWindow window;
  window.findChild<QLineEdit*>("source-edit")->setText(gSrc);
  window.findChild<QLineEdit*>("destination-edit")->setText(gDst);
  QAbstractButton* compare = nullptr;
  QAbstractButton* sync = nullptr;
  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->text() == QLatin1String("Compare")) compare = button;
    if (button->text() == QLatin1String("Synchronize")) sync = button;
  }
  QVERIFY(compare && sync);
  window.show();
  QTest::qWait(10);
  auto* status = window.findChild<QLineEdit*>("status-label");
  compare->click();
  QTRY_VERIFY_WITH_TIMEOUT(status->text().startsWith("Comparison complete"), 5000);

  const auto runDialog = [&sync, &window](bool dry) {
    auto* poll = new QTimer(&window);
    poll->setInterval(50);
    QObject::connect(poll, &QTimer::timeout, &window, [poll, dry]() {
      for (QWidget* widget : QApplication::topLevelWidgets()) {
        auto* dialog = dynamic_cast<QDialog*>(widget);
        if (dialog == nullptr ||
            dialog->windowTitle() != QLatin1String("Review synchronization")) {
          continue;
        }
        QAbstractButton* go = nullptr;
        for (QAbstractButton* button : dialog->findChildren<QAbstractButton*>()) {
          if (button->text().contains("Synchronize")) go = button;
        }
        if (go == nullptr) return;
        for (QCheckBox* box : dialog->findChildren<QCheckBox*>()) {
          if (box->text().contains("Dry run instead")) box->setChecked(dry);
          if (box->text().contains("Show live rsync output")) {
            box->setChecked(true);
          }
        }
        poll->stop();
        poll->deleteLater();
        go->click();
        return;
      }
    });
    poll->start();
    sync->click();
  };

  const auto colourOfLine = [&window](const QString& marker) {
    auto* liveWindow = window.findChild<ui::RsyncOutputWindow*>();
    auto* view = window.findChild<QPlainTextEdit*>(
        QStringLiteral("rsync-output-view"));
    if (liveWindow == nullptr || view == nullptr) return QString();
    for (QTextBlock block = view->document()->begin(); block.isValid();
         block = block.next()) {
      if (!block.text().contains(marker)) continue;
      for (QTextBlock::iterator it = block.begin(); !it.atEnd(); ++it) {
        if (it.fragment().isValid() && !it.fragment().text().trimmed().isEmpty()) {
          return it.fragment().charFormat().foreground().color().name().toLower();
        }
      }
    }
    return QString();
  };

  runDialog(true);
  QTRY_VERIFY_WITH_TIMEOUT(
      status->text().contains("Dry run complete: no files were written"), 8000);
  auto* live = window.findChild<ui::RsyncOutputWindow*>();
  QVERIFY(live != nullptr);
  QVERIFY(live->isEmbedded());
  QVERIFY(live->isVisible());
  auto* reload = window.findChild<QPushButton*>(
      QStringLiteral("log-viewer-reload"));
  QVERIFY(reload != nullptr && !reload->isVisible());
  QString text = live->text();
  QVERIFY2(text.contains(QStringLiteral("$ rsync")), qPrintable(text));
  QVERIFY(text.contains(QStringLiteral("--dry-run")));
  QVERIFY2(text.contains(QStringLiteral(">f+++++++++ a.txt")), qPrintable(text));
  QVERIFY(!text.contains(QStringLiteral(">f+++++++++|qt-rsync|")));
  QCOMPARE(text.count(QStringLiteral("to-chk=")), 1);
  QVERIFY(text.contains(QStringLiteral("100%")));
  QVERIFY(text.contains(
      QStringLiteral("[qt-rsync:synchronization-dry-run:start]")));
  QVERIFY(text.contains(
      QStringLiteral("[qt-rsync:synchronization-dry-run:finish]")));
  QVERIFY(text.contains(QStringLiteral("[finished in ")));
  QVERIFY(!text.contains(QStringLiteral("--- Complete ---")));
  QCOMPARE(colourOfLine(QStringLiteral("$ rsync")), QStringLiteral("#d97706"));
  QCOMPARE(colourOfLine(QStringLiteral(">f+++++++++ a.txt")),
           QStringLiteral("#208020"));
  QCOMPARE(colourOfLine(QStringLiteral("100%")), QStringLiteral("#6b7280"));
  // Live output uses the same header navigation as a log viewer.
  auto* navStart =
      window.findChild<QToolButton*>(QStringLiteral("log-viewer-start"));
  auto* navPrev =
      window.findChild<QToolButton*>(QStringLiteral("log-viewer-prev-entry"));
  auto* navNext =
      window.findChild<QToolButton*>(QStringLiteral("log-viewer-next-entry"));
  auto* navEnd =
      window.findChild<QToolButton*>(QStringLiteral("log-viewer-end"));
  QVERIFY(navStart && navPrev && navNext && navEnd);
  QVERIFY(navStart->isVisible() && navPrev->isVisible() &&
          navNext->isVisible() && navEnd->isVisible());
  auto* liveView = window.findChild<QPlainTextEdit*>(
      QStringLiteral("rsync-output-view"));
  QVERIFY(liveView != nullptr);
  navStart->click();
  QVERIFY(liveView->textCursor().block().text().contains(
      QStringLiteral("$ rsync")));
  navEnd->click();
  QVERIFY(liveView->textCursor().block().text().contains(
      QStringLiteral("[qt-rsync:synchronization-dry-run:finish]")));

  runDialog(false);
  QTRY_VERIFY_WITH_TIMEOUT(
      live->text().contains(QStringLiteral("backed up b.txt to b.txt~")), 8000);
  text = live->text();
  QVERIFY2(text.contains(QStringLiteral(">f+++++++++ b.txt")), qPrintable(text));
  QVERIFY(!text.contains(QStringLiteral("a.txt")));
  QVERIFY(text.contains(QStringLiteral("[qt-rsync:synchronization:start]")));
  QVERIFY(text.contains(QStringLiteral("[qt-rsync:synchronization:finish]")));
  QVERIFY(text.contains(QStringLiteral("[finished in ")));
  QCOMPARE(colourOfLine(QStringLiteral("found tree basis:")),
           QStringLiteral("#2563eb"));
  QCOMPARE(colourOfLine(QStringLiteral("backed up b.txt")),
           QStringLiteral("#db2777"));
  QCOMPARE(colourOfLine(QStringLiteral("*deleting")),
           QStringLiteral("#ef4444"));
  // Let the automatic post-sync comparison finish before the window is
  // destroyed, otherwise its rsync process can still be running.
  QTRY_VERIFY_WITH_TIMEOUT(
      status->text().startsWith(QStringLiteral("Comparison complete")), 8000);
}

void UiTest::liveOutputFormatsLargeRetainedBlocksLazily() {
  ui::RsyncOutputWindow window;
  window.setRetainAllOutput(true);
  window.resize(900, 300);
  window.beginRun(QStringLiteral("synchronization"),
                  QStringLiteral("rsync src/ dst/"));
  window.show();
  QStringList lines;
  lines.reserve(2500);
  for (int i = 0; i < 2500; ++i) {
    lines.append(QStringLiteral(">f+++++++++ file%1.txt").arg(i));
  }
  window.appendLines(lines);
  QCoreApplication::processEvents();
  auto* view = window.findChild<QPlainTextEdit*>(
      QStringLiteral("rsync-output-view"));
  QVERIFY(view != nullptr);
  QVERIFY(window.text().contains(QStringLiteral("file0.txt")));
  QVERIFY(window.text().contains(QStringLiteral("file2499.txt")));
  auto colourOf = [view](const QString& marker) {
    for (QTextBlock block = view->document()->begin(); block.isValid();
         block = block.next()) {
      if (!block.text().contains(marker)) continue;
      for (QTextBlock::iterator it = block.begin(); !it.atEnd(); ++it) {
        if (it.fragment().isValid() &&
            !it.fragment().text().trimmed().isEmpty()) {
          return it.fragment()
              .charFormat()
              .foreground()
              .color()
              .name()
              .toLower();
        }
      }
    }
    return QString();
  };
  view->verticalScrollBar()->setValue(view->verticalScrollBar()->maximum());
  QCoreApplication::processEvents();
  QCOMPARE(colourOf(QStringLiteral("file2499.txt")),
           QStringLiteral("#208020"));
  view->verticalScrollBar()->setValue(0);
  QCoreApplication::processEvents();
  QCOMPARE(colourOf(QStringLiteral("file0.txt")), QStringLiteral("#208020"));
  window.setRetainAllOutput(false);
  window.close();
}

void UiTest::liveOutputCloseAsksWhenOnlyCopy() {
  QWidget parent;
  ui::RsyncOutputWindow window(&parent);
  window.setRetainAllOutput(true);
  window.beginRun(QStringLiteral("synchronization"),
                  QStringLiteral("rsync src/ dst/"));
  window.appendLine(QStringLiteral("some output"));
  window.show();
  QVERIFY(window.isVisible());

  int stage = 0;
  QTimer timer;
  timer.setInterval(20);
  connect(&timer, &QTimer::timeout, [&timer, &stage]() {
    for (QWidget* widget : QApplication::topLevelWidgets()) {
      auto* box = qobject_cast<QMessageBox*>(widget);
      if (box == nullptr || !box->isVisible()) continue;
      const QString wanted = stage == 0 ? QStringLiteral("Cancel")
                                        : QStringLiteral("Discard");
      for (QAbstractButton* button : box->buttons()) {
        if (button->text().remove(QLatin1Char('&')) == wanted) {
          ++stage;
          button->click();
          return;
        }
      }
    }
  });
  timer.start();
  window.close();
  QVERIFY(window.isVisible());
  QVERIFY(window.text().contains(QStringLiteral("some output")));
  window.close();
  timer.stop();
  QVERIFY(!window.isVisible());
  QCOMPARE(stage, 2);
}

void UiTest::liveOutputSaveButtonWritesProfileLog() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString logPath =
      dir.path() + QStringLiteral("/profile-rsync.log");
  {
    QFile file(logPath);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
    file.write("earlier block\n");
  }
  ui::RsyncOutputWindow window;
  window.setRetainAllOutput(true);
  window.setSaveTarget(logPath);
  window.beginRun(QStringLiteral("synchronization"),
                  QStringLiteral("rsync src/ dst/"));
  window.appendLine(QStringLiteral("some output"));
  window.show();
  QTest::qWait(10);
  auto* save = window.findChild<QPushButton*>(
      QStringLiteral("rsync-output-save"));
  QVERIFY(save != nullptr && save->isVisible());
  QVERIFY(save->toolTip().contains(QStringLiteral("profile's rsync log")));
  QVERIFY(save->toolTip().contains(logPath));
  save->click();
  QVERIFY(!window.holdsOnlyCopy());
  {
    QFile file(logPath);
    QVERIFY(file.open(QIODevice::ReadOnly | QIODevice::Text));
    const QString content = QString::fromUtf8(file.readAll());
    QVERIFY2(content.startsWith(QStringLiteral("earlier block\n\n")),
             qPrintable(content));
    QVERIFY(content.contains(QStringLiteral("[qt-rsync:synchronization:start]")));
    QVERIFY(content.contains(QStringLiteral("some output")));
  }
  window.close();

  const QString secondPath =
      dir.path() + QStringLiteral("/dialog-rsync.log");
  ui::RsyncOutputWindow other;
  other.setRetainAllOutput(true);
  other.setSaveTarget(secondPath);
  other.beginRun(QStringLiteral("synchronization"),
                 QStringLiteral("rsync src/ dst/"));
  other.appendLine(QStringLiteral("dialog output"));
  other.show();
  QTest::qWait(10);
  QString saveTooltip;
  QTimer timer;
  timer.setInterval(20);
  connect(&timer, &QTimer::timeout, [&timer, &saveTooltip]() {
    for (QWidget* widget : QApplication::topLevelWidgets()) {
      auto* box = qobject_cast<QMessageBox*>(widget);
      if (box == nullptr || !box->isVisible()) continue;
      for (QAbstractButton* button : box->buttons()) {
        if (button->text().remove(QLatin1Char('&')) ==
            QStringLiteral("Save")) {
          saveTooltip = button->toolTip();
          timer.stop();
          button->click();
          return;
        }
      }
    }
  });
  timer.start();
  other.close();
  QTRY_VERIFY_WITH_TIMEOUT(!other.isVisible(), 3000);
  QVERIFY(saveTooltip.contains(QStringLiteral("profile's rsync log")));
  QVERIFY(saveTooltip.contains(secondPath));
  QFile second(secondPath);
  QVERIFY(second.open(QIODevice::ReadOnly | QIODevice::Text));
  QVERIFY(second.readAll().contains("dialog output"));
}

void UiTest::closingMainWindowWarnsWhenLiveOutputIsOnlyCopy() {
  QTemporaryDir root;
  QVERIFY(root.isValid());
  EnvGuard config("XDG_CONFIG_HOME");
  EnvGuard state("XDG_STATE_HOME");
  EnvGuard cache("XDG_CACHE_HOME");
  qputenv("XDG_CONFIG_HOME", (root.path() + QStringLiteral("/config")).toUtf8());
  qputenv("XDG_STATE_HOME", (root.path() + QStringLiteral("/state")).toUtf8());
  qputenv("XDG_CACHE_HOME", (root.path() + QStringLiteral("/cache")).toUtf8());

  QTemporaryDir bin;
  QFile script(bin.path() + QStringLiteral("/rsync"));
  QVERIFY(script.open(QIODevice::WriteOnly | QIODevice::Text));
  script.write("#!/bin/sh\n"
               "case \"$*\" in\n"
               "  *--list-only*) exit 0 ;;\n"
               "  *--dry-run*) printf '%s\\n' "
               "'>f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|a.txt'; exit 0 ;;\n"
               "esac\n"
               "exit 0\n");
  script.close();
  script.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                        QFileDevice::ExeOwner);
  const QByteArray oldPath = qgetenv("PATH");
  EnvGuard pathEnv("PATH");
  qputenv("PATH", (bin.path() + ':' + QString::fromLocal8Bit(oldPath)).toLocal8Bit());

  ui::MainWindow window;
  window.findChild<QLineEdit*>("source-edit")->setText(gSrc);
  window.findChild<QLineEdit*>("destination-edit")->setText(gDst);
  window.show();
  QTest::qWait(10);
  auto* status = window.findChild<QLineEdit*>("status-label");
  QAbstractButton* compare = nullptr;
  QAbstractButton* sync = nullptr;
  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->text() == QLatin1String("Compare")) compare = button;
    if (button->text() == QLatin1String("Synchronize")) sync = button;
  }
  QVERIFY(compare && sync);
  compare->click();
  QTRY_VERIFY_WITH_TIMEOUT(status->text().startsWith("Comparison complete"),
                           5000);

  auto* poll = new QTimer(&window);
  poll->setInterval(50);
  QObject::connect(poll, &QTimer::timeout, &window, [poll]() {
    for (QWidget* widget : QApplication::topLevelWidgets()) {
      auto* dialog = dynamic_cast<QDialog*>(widget);
      if (dialog == nullptr ||
          dialog->windowTitle() != QLatin1String("Review synchronization")) {
        continue;
      }
      QAbstractButton* go = nullptr;
      for (QAbstractButton* button : dialog->findChildren<QAbstractButton*>()) {
        if (button->text().contains(QStringLiteral("Synchronize"))) go = button;
      }
      if (go == nullptr) return;
      for (QCheckBox* box : dialog->findChildren<QCheckBox*>()) {
        if (box->text().contains(QStringLiteral("Dry run instead"))) {
          box->setChecked(true);
        }
        if (box->text().contains(QStringLiteral("Show live rsync output"))) {
          box->setChecked(true);
        }
      }
      poll->stop();
      poll->deleteLater();
      go->click();
      return;
    }
  });
  poll->start();
  sync->click();
  QTRY_VERIFY_WITH_TIMEOUT(
      status->text().contains(QStringLiteral("Dry run complete: no files were written")),
      8000);
  auto* live = window.findChild<ui::RsyncOutputWindow*>();
  QVERIFY(live != nullptr);
  QVERIFY(live->holdsOnlyCopy());

  const auto answerPrompt = [](const QString& want, int* seen) {
    QTimer::singleShot(50, [want, seen]() {
      for (QWidget* widget : QApplication::topLevelWidgets()) {
        auto* box = qobject_cast<QMessageBox*>(widget);
        if (box == nullptr || !box->isVisible()) continue;
        for (QAbstractButton* button : box->buttons()) {
          if (button->text().remove(QLatin1Char('&')) == want) {
            ++*seen;
            button->click();
            return;
          }
        }
      }
    });
  };
  int prompts = 0;
  answerPrompt(QStringLiteral("Cancel"), &prompts);
  window.close();
  QVERIFY(window.isVisible());
  QCOMPARE(prompts, 1);
  QVERIFY(live->holdsOnlyCopy());
  answerPrompt(QStringLiteral("Discard"), &prompts);
  window.close();
  QTRY_VERIFY_WITH_TIMEOUT(!window.isVisible(), 3000);
  QCOMPARE(prompts, 2);
}

void UiTest::syncLiveOutputHandlesManyLines() {
  QTemporaryDir dir;
  EnvGuard configEnv("XDG_CONFIG_HOME");
  EnvGuard stateEnv("XDG_STATE_HOME");
  EnvGuard cacheEnv("XDG_CACHE_HOME");
  qputenv("XDG_CONFIG_HOME", (dir.path() + QStringLiteral("/config")).toUtf8());
  qputenv("XDG_STATE_HOME", (dir.path() + QStringLiteral("/state")).toUtf8());
  qputenv("XDG_CACHE_HOME", (dir.path() + QStringLiteral("/cache")).toUtf8());

  QTemporaryDir bin;
  QFile script(bin.path() + QStringLiteral("/rsync"));
  QVERIFY(script.open(QIODevice::WriteOnly | QIODevice::Text));
  script.write("#!/bin/sh\n"
               "case \"$*\" in\n"
               "  *--list-only*) exit 0 ;;\n"
               "  *--dry-run*) i=0; while [ $i -lt 20000 ]; do "
               "printf '%s\\n' "
               "\">f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|f$i.txt\"; "
               "i=$((i+1)); done; exit 0 ;;\n"
               "esac\n"
               "exit 0\n");
  script.close();
  script.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                        QFileDevice::ExeOwner);
  const QByteArray oldPath = qgetenv("PATH");
  EnvGuard pathEnv("PATH");
  qputenv("PATH", (bin.path() + ':' + QString::fromLocal8Bit(oldPath)).toLocal8Bit());

  ui::MainWindow window;
  window.findChild<QLineEdit*>("source-edit")->setText(gSrc);
  window.findChild<QLineEdit*>("destination-edit")->setText(gDst);
  QAbstractButton* compare = nullptr;
  QAbstractButton* sync = nullptr;
  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->text() == QLatin1String("Compare")) compare = button;
    if (button->text() == QLatin1String("Synchronize")) sync = button;
  }
  QVERIFY(compare && sync);
  auto* status = window.findChild<QLineEdit*>("status-label");
  compare->click();
  QTRY_VERIFY_WITH_TIMEOUT(status->text().startsWith("Comparison complete"),
                           15000);

  auto* poll = new QTimer(&window);
  poll->setInterval(50);
  QObject::connect(poll, &QTimer::timeout, &window, [poll]() {
    for (QWidget* widget : QApplication::topLevelWidgets()) {
      auto* dialog = dynamic_cast<QDialog*>(widget);
      if (dialog == nullptr ||
          dialog->windowTitle() != QLatin1String("Review synchronization")) {
        continue;
      }
      QAbstractButton* go = nullptr;
      for (QAbstractButton* button : dialog->findChildren<QAbstractButton*>()) {
        if (button->text().contains("Synchronize")) go = button;
      }
      if (go == nullptr) return;
      for (QCheckBox* box : dialog->findChildren<QCheckBox*>()) {
        if (box->text().contains("Dry run instead")) box->setChecked(true);
        if (box->text().contains("Show live rsync output")) {
          box->setChecked(true);
        }
      }
      poll->stop();
      poll->deleteLater();
      go->click();
      return;
    }
  });
  poll->start();
  sync->click();
  QTRY_VERIFY_WITH_TIMEOUT(
      status->text().contains("Dry run complete: no files were written"),
      15000);
  auto* live = window.findChild<ui::RsyncOutputWindow*>();
  QVERIFY(live != nullptr);
  QVERIFY2(live->text().contains(QStringLiteral("f19999.txt")),
           qPrintable(live->text().right(500)));
  // Raw logging is off in this profile, so the live window is the only
  // record and must retain the whole run, not just the newest lines.
  QVERIFY2(live->retainAllOutput(), "live output should retain all lines");
  QVERIFY(live->text().contains(QStringLiteral("f0.txt")));
  QVERIFY(live->text().contains(
      QStringLiteral("[qt-rsync:synchronization-dry-run:finish]")));
}

void UiTest::syncRefusesToOverlapRunningOrPausedOperation() {
  QTemporaryDir dir;
  EnvGuard configEnv("XDG_CONFIG_HOME");
  EnvGuard stateEnv("XDG_STATE_HOME");
  EnvGuard cacheEnv("XDG_CACHE_HOME");
  qputenv("XDG_CONFIG_HOME", (dir.path() + QStringLiteral("/config")).toUtf8());
  qputenv("XDG_STATE_HOME", (dir.path() + QStringLiteral("/state")).toUtf8());
  qputenv("XDG_CACHE_HOME", (dir.path() + QStringLiteral("/cache")).toUtf8());

  QTemporaryDir bin;
  QFile script(bin.path() + QStringLiteral("/rsync"));
  QVERIFY(script.open(QIODevice::WriteOnly | QIODevice::Text));
  script.write("#!/bin/sh\n"
               "case \"$*\" in\n"
               "  *--list-only*) exit 0 ;;\n"
               "  *--stats*)\n"
               "    printf '%s\\n' "
               "'>f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|a.txt'\n"
               "    exec sleep 30 ;;\n"
               "  *--dry-run*)\n"
               "    printf '%s\\n' "
               "'>f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|a.txt'\n"
               "    exit 0 ;;\n"
               "esac\n"
               "exit 0\n");
  script.close();
  script.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                        QFileDevice::ExeOwner);
  const QByteArray oldPath = qgetenv("PATH");
  EnvGuard pathEnv("PATH");
  qputenv("PATH", (bin.path() + ':' + QString::fromLocal8Bit(oldPath)).toLocal8Bit());

  ui::MainWindow window;
  window.show();
  QTest::qWait(10);
  window.findChild<QLineEdit*>("source-edit")->setText(gSrc);
  window.findChild<QLineEdit*>("destination-edit")->setText(gDst);
  QAbstractButton* compare = nullptr;
  QAbstractButton* sync = nullptr;
  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->text() == QLatin1String("Compare")) compare = button;
    if (button->text() == QLatin1String("Synchronize")) sync = button;
  }
  QVERIFY(compare && sync);
  auto* status = window.findChild<QLineEdit*>("status-label");
  compare->click();
  QTRY_VERIFY_WITH_TIMEOUT(status->text().startsWith("Comparison complete"),
                           8000);

  QTimer dialogPoll;
  dialogPoll.setInterval(50);
  QObject::connect(&dialogPoll, &QTimer::timeout, &window, [&dialogPoll]() {
    for (QWidget* widget : QApplication::topLevelWidgets()) {
      auto* dialog = dynamic_cast<QDialog*>(widget);
      if (dialog == nullptr ||
          dialog->windowTitle() != QLatin1String("Review synchronization")) {
        continue;
      }
      QAbstractButton* go = nullptr;
      for (QAbstractButton* button : dialog->findChildren<QAbstractButton*>()) {
        if (button->text().contains(QStringLiteral("Synchronize"))) go = button;
      }
      if (go == nullptr) return;
      for (QCheckBox* box : dialog->findChildren<QCheckBox*>()) {
        if (box->text().contains(QStringLiteral("Dry run instead"))) {
          box->setChecked(true);
        }
      }
      dialogPoll.stop();
      go->click();
      return;
    }
  });
  dialogPoll.start();
  sync->click();
  QTRY_VERIFY_WITH_TIMEOUT(
      journalText(window).contains(
          QStringLiteral("synchronization dry run start clock set.")),
      8000);

  QAbstractButton* pause = nullptr;
  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->text() == QLatin1String("Pause")) pause = button;
  }
  QVERIFY(pause != nullptr && pause->isEnabled());
  pause->click();
  QVERIFY(journalText(window).contains(QStringLiteral("Paused")));

  // A second Synchronize (or Compare) must not open another dialog or start
  // a parallel dry run while the first operation is paused.
  bool sawSecondDialog = false;
  QTimer rejectDialog;
  rejectDialog.setInterval(20);
  QObject::connect(&rejectDialog, &QTimer::timeout, &window,
                   [&sawSecondDialog]() {
                     for (QWidget* widget : QApplication::topLevelWidgets()) {
                       auto* dialog = dynamic_cast<QDialog*>(widget);
                       if (dialog == nullptr || !dialog->isVisible()) continue;
                       if (dialog->windowTitle() ==
                           QLatin1String("Review synchronization")) {
                         sawSecondDialog = true;
                         dialog->reject();
                       }
                     }
                   });
  rejectDialog.start();
  QMetaObject::invokeMethod(&window, "synchronize");
  rejectDialog.stop();
  QVERIFY(!sawSecondDialog);
  QVERIFY2(status->text().contains(
               QStringLiteral("Another operation is already running")),
           qPrintable(status->text()));
  const QString beforeCompare = journalText(window);
  QMetaObject::invokeMethod(&window, "startCompare");
  const QString afterCompare = journalText(window);
  QVERIFY2(!afterCompare.mid(beforeCompare.size())
                .contains(QStringLiteral("STATE comparing")),
           qPrintable(afterCompare.right(400)));
  QVERIFY(status->text().contains(
      QStringLiteral("Another operation is already running")));

  QMetaObject::invokeMethod(&window, "cancelOperation");
  QTRY_VERIFY_WITH_TIMEOUT(
      status->text().contains(QStringLiteral("cancelled")), 8000);
  for (ui::RsyncOutputWindow* viewer :
       window.findChildren<ui::RsyncOutputWindow*>()) {
    viewer->confirmDiscardClose();
  }
  window.close();
}

void UiTest::logViewerShowsJournalAndRsyncLogs() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  EnvGuard configEnv("XDG_CONFIG_HOME");
  EnvGuard stateEnv("XDG_STATE_HOME");
  EnvGuard cacheEnv("XDG_CACHE_HOME");
  qputenv("XDG_CONFIG_HOME", (dir.path() + QStringLiteral("/config")).toUtf8());
  qputenv("XDG_STATE_HOME", (dir.path() + QStringLiteral("/state")).toUtf8());
  qputenv("XDG_CACHE_HOME", (dir.path() + QStringLiteral("/cache")).toUtf8());

  core::SyncProfile profile;
  profile.name = QStringLiteral("viewer");
  profile.source = core::parseEndpoint(QStringLiteral("/src"));
  profile.destination = core::parseEndpoint(QStringLiteral("/dst"));
  const QString profilePath =
      core::paths::profilesDirectory() + QStringLiteral("/viewer.json");
  core::storage::saveProfile(profilePath, profile);

  const QString journalPath = core::paths::appLogPath(QStringLiteral("viewer"));
  const QString rsyncPath = core::paths::rsyncLogPath(QStringLiteral("viewer"));
  QDir().mkpath(QFileInfo(journalPath).absolutePath());
  {
    QFile file(journalPath);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
    file.write("\n===== qt-rsync session 2026-12-06T13:00:00.000-07:00 =====\n"
               "2026-12-06T13:00:01.000-07:00 $ rsync --dry-run -- src/ dst/\n"
               "2026-12-06T13:00:02.000-07:00 detail one\n"
               "2026-12-06T13:00:03.000-07:00 $ rsync --itemize-changes src/ dst/\n"
               "2026-12-06T13:00:04.000-07:00 backed up b.txt to b.txt~\n");
  }
  {
    QFile file(rsyncPath);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
    file.write("[qt-rsync:synchronization:start] 2026-12-06T13:00:03.000-07:00\n"
               ">f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|b.txt\n"
               "backed up b.txt to b.txt~\n"
               "[qt-rsync:synchronization:finish] 2026-12-06T13:00:14.040-07:00 "
               "[finished in 11.04s]\n"
               "\n"
               "[qt-rsync:dry-run:start] 2026-12-06T13:01:00.000-07:00\n"
               "*deleting  |qt-rsync|0|qt-rsync|1969/12/31-17:00:00|qt-rsync|old.txt\n");
  }

  ui::MainWindow window;
  window.show();
  QTest::qWait(10);
  QVERIFY(QMetaObject::invokeMethod(&window, "loadProfileFile",
                                    Q_ARG(QString, profilePath)));
  QToolButton* log = nullptr;
  for (QToolButton* button : window.findChildren<QToolButton*>()) {
    if (button->accessibleName() == QLatin1String("Logs")) {
      log = button;
    }
  }
  QVERIFY(log != nullptr && log->menu() != nullptr);
  const auto action = [&log](const QString& text) {
    for (QAction* candidate : log->menu()->actions()) {
      if (candidate->text() == text ||
          candidate->text().startsWith(text + QLatin1Char('\t'))) {
        return candidate;
      }
    }
    return static_cast<QAction*>(nullptr);
  };
  log->menu()->aboutToShow();
  QAction* viewJournal = action(QStringLiteral("View journal log"));
  QAction* viewRsync = action(QStringLiteral("View rsync log"));
  QVERIFY(viewJournal != nullptr && viewRsync != nullptr);
  QVERIFY(viewJournal->isEnabled());
  QVERIFY(viewRsync->isEnabled());
  // The log viewer is docked in the comparison area by default. Turn that
  // off here to exercise the standalone dialog's geometry and controls.
  QAction* dockLog = nullptr;
  for (QAction* candidate : window.findChildren<QAction*>()) {
    if (candidate->text().startsWith(
            QLatin1String("Log viewer instead of comparison"))) {
      dockLog = candidate;
    }
  }
  QVERIFY(dockLog != nullptr);
  QVERIFY(dockLog->isChecked());
  dockLog->setChecked(false);

  viewJournal->trigger();
  auto* viewer = window.findChild<ui::RsyncOutputWindow*>();
  QVERIFY(viewer != nullptr);
  QVERIFY(!viewer->isEmbedded());
  QCOMPARE(viewer->width(), 900);  // default size; no forced app width
  QVERIFY(viewer->isViewerMode());
  QVERIFY(viewer->isVisible());
  QString text = viewer->text();
  QVERIFY2(text.contains(QStringLiteral("$ rsync --dry-run")), qPrintable(text));
  QVERIFY(text.contains(QStringLiteral("backed up b.txt to b.txt~")));
  QVERIFY(!text.contains(QStringLiteral("2026-12-06T13:00:01")));
  auto* view = window.findChild<QPlainTextEdit*>(
      QStringLiteral("rsync-output-view"));
  QVERIFY(view != nullptr);
  auto* follow = window.findChild<QCheckBox*>(
      QStringLiteral("rsync-output-follow"));
  QVERIFY(follow != nullptr && follow->isVisible() && !follow->isChecked());
  QCOMPARE(follow->text(), QStringLiteral("Follow"));
  auto* reload = window.findChild<QPushButton*>(
      QStringLiteral("log-viewer-reload"));
  QVERIFY(reload != nullptr && reload->isVisible());
  // The toolbar is above the log, label the log path, and Follow sits before
  // Reload (swapped from the old order).
  QVERIFY(reload->geometry().left() > follow->geometry().right());
  auto* pathLabel =
      window.findChild<QLabel*>(QStringLiteral("rsync-output-path"));
  QVERIFY(pathLabel != nullptr && pathLabel->isVisible());
  QCOMPARE(pathLabel->text(),
           QStringLiteral("Log: ") + QFileInfo(journalPath).fileName());
  QVERIFY(pathLabel->toolTip().contains(journalPath));
  QVERIFY(pathLabel->width() >= pathLabel->sizeHint().width());
  auto* logDisabled =
      window.findChild<QLabel*>(QStringLiteral("rsync-output-log-disabled"));
  QVERIFY(logDisabled != nullptr && logDisabled->isHidden());
  auto* standaloneSearch =
      window.findChild<QLineEdit*>(QStringLiteral("log-search-edit"));
  QVERIFY(standaloneSearch != nullptr && standaloneSearch->isVisible());
  QVERIFY(qAbs(standaloneSearch->geometry().center().y() -
               follow->geometry().center().y()) <= 2);
  QVERIFY(standaloneSearch->geometry().left() > pathLabel->geometry().right());
  QVERIFY(standaloneSearch->geometry().right() < follow->geometry().left());
  QVERIFY(qAbs(standaloneSearch->geometry().center().x() -
               viewer->contentsRect().center().x()) < viewer->width() / 3);
  QVERIFY(standaloneSearch->geometry().bottom() < view->geometry().top());
  auto* startBtn = window.findChild<QToolButton*>(
      QStringLiteral("log-viewer-start"));
  auto* prevBtn = window.findChild<QToolButton*>(
      QStringLiteral("log-viewer-prev-entry"));
  auto* nextBtn = window.findChild<QToolButton*>(
      QStringLiteral("log-viewer-next-entry"));
  auto* endBtn = window.findChild<QToolButton*>(
      QStringLiteral("log-viewer-end"));
  QVERIFY(startBtn && prevBtn && nextBtn && endBtn);
  QVERIFY(startBtn->isVisible() && nextBtn->isVisible());
  // Entry navigation is centered in the gap between search and Follow,
  // clear of the log-path label.
  QVERIFY(startBtn->geometry().left() > standaloneSearch->geometry().right());
  QVERIFY(endBtn->geometry().right() < follow->geometry().left());
  const int gapCenter = (standaloneSearch->geometry().right() +
                         follow->geometry().left()) / 2;
  const int navCenter =
      (startBtn->geometry().left() + endBtn->geometry().right()) / 2;
  QVERIFY(qAbs(gapCenter - navCenter) <= 4);

  startBtn->click();
  QVERIFY(view->textCursor().block().text().contains(
      QStringLiteral("qt-rsync session")));
  nextBtn->click();
  QVERIFY(view->textCursor().block().text().contains(
      QStringLiteral("$ rsync --dry-run")));
  nextBtn->click();
  QVERIFY(view->textCursor().block().text().contains(
      QStringLiteral("$ rsync --itemize-changes")));
  prevBtn->click();
  QVERIFY(view->textCursor().block().text().contains(
      QStringLiteral("$ rsync --dry-run")));
  endBtn->click();
  // Loading the profile appended its own header after the seeded lines.
  QVERIFY(view->textCursor().block().text().contains(
      QStringLiteral("Profile loaded: viewer.json")));

  viewRsync->trigger();
  // The raw rsync log is disabled by default; viewing an existing log says so
  // in orange right after the file name.
  QVERIFY(logDisabled->isVisible());
  QCOMPARE(logDisabled->text(), QStringLiteral("(rsync log disabled)"));
  QCOMPARE(logDisabled->palette().color(QPalette::WindowText).name(),
           QStringLiteral("#d97706"));
  QVERIFY(logDisabled->geometry().left() > pathLabel->geometry().right());
  QVERIFY(logDisabled->width() >= logDisabled->sizeHint().width());
  QVERIFY(pathLabel->width() >= pathLabel->sizeHint().width());
  text = viewer->text();
  QVERIFY2(text.contains(QStringLiteral(">f+++++++++ b.txt")), qPrintable(text));
  QVERIFY(!text.contains(QStringLiteral(">f+++++++++|qt-rsync|")));
  QVERIFY(text.contains(QStringLiteral("[qt-rsync:synchronization:start]")));
  QVERIFY(text.contains(QStringLiteral("[finished in 11.04s]")));
  startBtn->click();
  nextBtn->click();
  QVERIFY(view->textCursor().block().text().contains(
      QStringLiteral("[qt-rsync:dry-run:start]")));

  // Lines appended while the viewer is open arrive on their own; a partial
  // last line waits until its newline lands.
  {
    QFile file(rsyncPath);
    QVERIFY(file.open(QIODevice::Append | QIODevice::Text));
    file.write("[qt-rsync:watch:start] 2026-12-06T13:02:00.000-07:00\n"
               "watch-marker-line\n");
  }
  QTRY_VERIFY_WITH_TIMEOUT(viewer->text().contains(
                               QStringLiteral("watch-marker-line")),
                           4000);
  {
    QFile file(rsyncPath);
    QVERIFY(file.open(QIODevice::Append | QIODevice::Text));
    file.write("PARTIAL-TAIL-MARKER");
  }
  QTest::qWait(1000);
  QVERIFY(!viewer->text().contains(QStringLiteral("PARTIAL-TAIL-MARKER")));
  {
    QFile file(rsyncPath);
    QVERIFY(file.open(QIODevice::Append | QIODevice::Text));
    file.write(" completed\n");
  }
  QTRY_VERIFY_WITH_TIMEOUT(viewer->text().contains(
                               QStringLiteral("PARTIAL-TAIL-MARKER completed")),
                           4000);
  reload->click();
  QVERIFY(viewer->text().contains(QStringLiteral("PARTIAL-TAIL-MARKER completed")));
  // With raw rsync logging on, the note disappears.
  viewer->showLogFile(QStringLiteral("rsync log"), rsyncPath, false);
  QVERIFY(logDisabled->isHidden());
  // A truncation/status note must not be squeezed to a clipped stub.
  auto* statusLabel =
      viewer->findChild<QLabel*>(QStringLiteral("rsync-output-status"));
  QVERIFY(statusLabel != nullptr);
  statusLabel->setText(QStringLiteral("Showing the last 4200 lines"));
  statusLabel->show();
  QTest::qWait(10);
  QVERIFY(statusLabel->width() >= statusLabel->sizeHint().width());
}

void UiTest::logViewerCanReplaceComparisonPane() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  EnvGuard configEnv("XDG_CONFIG_HOME");
  EnvGuard stateEnv("XDG_STATE_HOME");
  EnvGuard cacheEnv("XDG_CACHE_HOME");
  qputenv("XDG_CONFIG_HOME", (dir.path() + QStringLiteral("/config")).toUtf8());
  qputenv("XDG_STATE_HOME", (dir.path() + QStringLiteral("/state")).toUtf8());
  qputenv("XDG_CACHE_HOME", (dir.path() + QStringLiteral("/cache")).toUtf8());
  const QString logPath = dir.path() + QStringLiteral("/journal.log");
  {
    QFile file(logPath);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
    file.write("===== qpy-rsync session =====\n"
               "embedded-log-marker\n");
  }
  ui::MainWindow window;
  window.show();
  QTest::qWait(20);
  auto* comparison = window.findChild<ui::ComparisonView*>();
  QVERIFY(comparison != nullptr);
  QAction* logInstead = nullptr;
  for (QAction* candidate : window.findChildren<QAction*>()) {
    if (candidate->text().startsWith(
            QLatin1String("Log viewer instead of comparison"))) {
      logInstead = candidate;
    }
  }
  QVERIFY(logInstead != nullptr);
  QVERIFY(logInstead->isChecked());
  QVERIFY(!comparison->isHidden());
  QVERIFY(QMetaObject::invokeMethod(
      &window, "viewLogFile", Q_ARG(QString, logPath),
      Q_ARG(QString, QStringLiteral("journal log"))));
  QTest::qWait(20);
  ui::RsyncOutputWindow* embedded = nullptr;
  for (ui::RsyncOutputWindow* candidate :
       window.findChildren<ui::RsyncOutputWindow*>()) {
    if (candidate->isEmbedded()) embedded = candidate;
  }
  QVERIFY(embedded != nullptr);
  QVERIFY(embedded->isVisible());
  QVERIFY(comparison->isHidden());
  QVERIFY(embedded->text().contains(QStringLiteral("embedded-log-marker")));
  // The main window search bar drives the docked viewer; the viewer's own
  // search row and shortcuts are not competing with it.
  auto* search = window.findChild<QLineEdit*>(QStringLiteral("search-edit"));
  auto* searchStatus =
      window.findChild<QLabel*>(QStringLiteral("search-status"));
  auto* logSearch =
      embedded->findChild<QLineEdit*>(QStringLiteral("log-search-edit"));
  QVERIFY(search != nullptr && searchStatus != nullptr && logSearch != nullptr);
  QVERIFY(logSearch->isHidden());
  auto* logDisabled =
      embedded->findChild<QLabel*>(QStringLiteral("rsync-output-log-disabled"));
  QVERIFY(logDisabled != nullptr && logDisabled->isHidden());
  {
    QFile file(logPath);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
    file.write("===== qpy-rsync session =====\n"
               "first needle line\n"
               "second needle line\n");
  }
  QVERIFY(QMetaObject::invokeMethod(
      &window, "viewLogFile", Q_ARG(QString, logPath),
      Q_ARG(QString, QStringLiteral("journal log"))));
  search->setText(QStringLiteral("needle"));
  QTRY_VERIFY_WITH_TIMEOUT(searchStatus->text() == QStringLiteral("1/2"),
                           3000);
  auto* view = embedded->findChild<QPlainTextEdit*>(
      QStringLiteral("rsync-output-view"));
  QVERIFY(view != nullptr);
  QVERIFY(view->textCursor().selectedText().contains(
      QStringLiteral("needle")));
  for (QAction* candidate : window.findChildren<QAction*>()) {
    if (candidate->text() == QStringLiteral("Find Next")) {
      candidate->trigger();
      break;
    }
  }
  QTRY_VERIFY_WITH_TIMEOUT(searchStatus->text() == QStringLiteral("2/2"),
                           3000);
  // Close returns to the hidden (not destroyed) comparison.
  auto* close = embedded->findChild<QPushButton*>(
      QStringLiteral("rsync-output-close"));
  QVERIFY(close != nullptr);
  close->click();
  QTest::qWait(20);
  QVERIFY(!comparison->isHidden());
  QVERIFY(!embedded->isVisible());

  // Esc in the docked viewer also returns to the comparison pane instead of
  // merely hiding the stacked page.
  QVERIFY(QMetaObject::invokeMethod(
      &window, "viewLogFile", Q_ARG(QString, logPath),
      Q_ARG(QString, QStringLiteral("journal log"))));
  QTest::qWait(20);
  QVERIFY(embedded->isVisible());
  QVERIFY(comparison->isHidden());
  view->setFocus();
  QTest::keyClick(view, Qt::Key_Escape);
  QTest::qWait(20);
  QVERIFY(!comparison->isHidden());
  QVERIFY(!embedded->isVisible());

  // A compare (and then its inventory) finishing behind the docked viewer
  // advises closing it in bold yellow, and the viewer keeps focus so Esc
  // still closes it afterwards.
  {
    QFile script(dir.path() + QStringLiteral("/rsync"));
    QVERIFY(script.open(QIODevice::WriteOnly | QIODevice::Text));
    script.write("#!/bin/sh\n"
                 "case \"$*\" in\n"
                 "  *--list-only*) printf '%s\\n' "
                 "'-rw-r--r--          7 2026/11/20 10:00:00 same.txt' ;;\n"
                 "  *--dry-run*) printf '%s\\n' "
                 "'>f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|new.txt' ;;\n"
                 "esac\n");
    script.close();
    QVERIFY(script.setPermissions(QFileDevice::ReadOwner |
                                  QFileDevice::WriteOwner |
                                  QFileDevice::ExeOwner));
    const QByteArray oldPath = qgetenv("PATH");
    qputenv("PATH", (dir.path() + ':' + QString::fromLocal8Bit(oldPath)).toLocal8Bit());

    window.findChild<QLineEdit*>(QStringLiteral("source-edit"))
        ->setText(gSrc);
    window.findChild<QLineEdit*>(QStringLiteral("destination-edit"))
        ->setText(gDst);
    QPlainTextEdit* journal = nullptr;
    for (QPlainTextEdit* edit : window.findChildren<QPlainTextEdit*>()) {
      if (edit->objectName() != QStringLiteral("command-preview-label") &&
          edit->objectName() != QStringLiteral("rsync-output-view")) {
        journal = edit;
      }
    }
    QVERIFY(journal != nullptr);
    journal->clear();
    QVERIFY(QMetaObject::invokeMethod(
        &window, "viewLogFile", Q_ARG(QString, logPath),
        Q_ARG(QString, QStringLiteral("journal log"))));
    QTest::qWait(20);
    QVERIFY(embedded->isVisible());
    QVERIFY(comparison->isHidden());
    QAbstractButton* compare = buttonWithText(window, QStringLiteral("Compare"));
    QVERIFY(compare != nullptr);
    compare->click();
    auto* status =
        window.findChild<QLineEdit*>(QStringLiteral("status-label"));
    QVERIFY(status != nullptr);
    QTRY_VERIFY_WITH_TIMEOUT(
        status->text().startsWith(QStringLiteral("Comparison complete")),
        8000);
    QTRY_VERIFY_WITH_TIMEOUT(
        journal->toPlainText().contains(
            QStringLiteral("Comparison finished behind the log viewer")),
        3000);
    QVERIFY(journal->toPlainText().contains(
        QStringLiteral("close the log viewer to inspect the comparison view")));
    QCOMPARE(QApplication::focusWidget(), view);
    bool sawBoldYellow = false;
    for (int row = 0; row < journal->document()->blockCount(); ++row) {
      const QTextBlock block = journal->document()->findBlockByNumber(row);
      if (!block.text().contains(QStringLiteral("finished behind the log viewer"))) {
        continue;
      }
      QTextBlock::iterator it = block.begin();
      while (!it.atEnd()) {
        const QTextFragment fragment = it.fragment();
        if (fragment.isValid() &&
            fragment.text().contains(QStringLiteral("finished behind"))) {
          const QTextCharFormat format = fragment.charFormat();
          sawBoldYellow =
              format.fontWeight() == QFont::Bold &&
              (format.foreground().color().name().toLower() ==
                   QStringLiteral("#a16207") ||
               format.foreground().color().name().toLower() ==
                   QStringLiteral("#facc15"));
        }
        ++it;
      }
    }
    QVERIFY(sawBoldYellow);

    auto* unchanged = window.findChild<QCheckBox*>(
        QStringLiteral("unchanged-checkbox"));
    QVERIFY(unchanged != nullptr);
    unchanged->setChecked(true);
    QTRY_VERIFY_WITH_TIMEOUT(
        status->text().startsWith(QStringLiteral("Unchanged items: 1")),
        8000);
    QTRY_VERIFY_WITH_TIMEOUT(
        journal->toPlainText().contains(
            QStringLiteral("Inventory finished behind the log viewer")),
        3000);
    QCOMPARE(QApplication::focusWidget(), view);
    QTest::keyClick(view, Qt::Key_Escape);
    QTest::qWait(20);
    QVERIFY(!comparison->isHidden());
    QVERIFY(!embedded->isVisible());
    qputenv("PATH", oldPath);
  }
}

void UiTest::liveOutputFollowsBottomWithoutScrollbarClip() {
  ui::RsyncOutputWindow viewer;
  viewer.resize(480, 220);
  viewer.show();
  QTest::qWait(10);
  viewer.beginRun(QStringLiteral("sync"), QStringLiteral("rsync"));
  QStringList lines;
  // A long line turns on the horizontal scrollbar in the same batch; the
  // newest lines must still end fully above the viewport edge.
  lines << QStringLiteral("long-line ") + QString(5000, QLatin1Char('x'));
  for (int i = 0; i < 120; ++i) {
    lines << QStringLiteral("line %1").arg(i);
  }
  viewer.appendLines(lines);
  QTest::qWait(30);
  auto* view = viewer.findChild<QPlainTextEdit*>(
      QStringLiteral("rsync-output-view"));
  QVERIFY(view != nullptr);
  auto* bar = view->verticalScrollBar();
  QVERIFY(bar != nullptr);
  QCOMPARE(bar->value(), bar->maximum());
  const QTextBlock last = view->document()->lastBlock();
  QVERIFY(last.isValid());
  const QRect cursor = view->cursorRect(QTextCursor(last));
  QVERIFY2(cursor.bottom() <= view->viewport()->height(),
           qPrintable(QStringLiteral("last line bottom %1, viewport height %2")
                          .arg(cursor.bottom())
                          .arg(view->viewport()->height())));
  // A standalone viewer after a failed run also takes focus and answers Esc.
  viewer.finishRun(QStringLiteral("Failed"));
  QTRY_COMPARE(QApplication::focusWidget(), view);
  QTest::keyClick(view, Qt::Key_Escape);
  QTRY_VERIFY(!viewer.isVisible());
}

void UiTest::liveOutputBlocksLogViewerDuringSync() {
  QTemporaryDir dir;
  EnvGuard configEnv("XDG_CONFIG_HOME");
  EnvGuard stateEnv("XDG_STATE_HOME");
  EnvGuard cacheEnv("XDG_CACHE_HOME");
  qputenv("XDG_CONFIG_HOME", (dir.path() + QStringLiteral("/config")).toUtf8());
  qputenv("XDG_STATE_HOME", (dir.path() + QStringLiteral("/state")).toUtf8());
  qputenv("XDG_CACHE_HOME", (dir.path() + QStringLiteral("/cache")).toUtf8());
  core::SyncProfile profile;
  profile.name = QStringLiteral("live-conflict");
  profile.source = core::parseEndpoint(gSrc + QLatin1Char('/'));
  profile.destination = core::parseEndpoint(gDst + QLatin1Char('/'));
  const QString profilePath = core::paths::profilesDirectory() +
                              QStringLiteral("/live-conflict.json");
  core::storage::saveProfile(profilePath, profile);
  const QString journalPath = core::paths::appLogPath(profile.name);
  QDir().mkpath(QFileInfo(journalPath).absolutePath());
  {
    QFile journal(journalPath);
    QVERIFY(journal.open(QIODevice::WriteOnly | QIODevice::Text));
    journal.write("journal-marker\n");
  }
  QTemporaryDir bin;
  QFile script(bin.path() + QStringLiteral("/rsync"));
  QVERIFY(script.open(QIODevice::WriteOnly | QIODevice::Text));
  script.write(
      "#!/bin/sh\n"
      "case \"$*\" in\n"
      "  *--help*) echo '--fuzzy-tree'; exit 0 ;;\n"
      "  *--list-only*) exit 0 ;;\n"
      "  *--dry-run*) printf '%s\\n' "
      "'>f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|a.txt'; exit 0 ;;\n"
      "esac\n"
      "printf '%s\\n' '>f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|a.txt'\n"
      "printf '%s\\n' 'backed up error.log to /tmp/warning/error.log~'\n"
      "printf '%s\\n' '(new) backup_dir is /tmp/warning-bak'\n"
      "sleep 10\n");
  script.close();
  script.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                        QFileDevice::ExeOwner);
  const QByteArray oldPath = qgetenv("PATH");
  qputenv("PATH", (bin.path() + ':' + QString::fromLocal8Bit(oldPath)).toLocal8Bit());
  core::capabilities::clearCache();

  ui::MainWindow window;
  window.show();
  QTest::qWait(10);
  QMetaObject::invokeMethod(&window, "loadProfileFile",
                            Q_ARG(QString, profilePath));
  window.findChild<QLineEdit*>("source-edit")->setText(gSrc);
  window.findChild<QLineEdit*>("destination-edit")->setText(gDst);
  QAbstractButton* compare = nullptr;
  QAbstractButton* sync = nullptr;
  QAbstractButton* cancel = nullptr;
  QToolButton* log = nullptr;
  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->text() == QLatin1String("Compare")) compare = button;
    if (button->text() == QLatin1String("Synchronize")) sync = button;
    if (button->text() == QLatin1String("Cancel")) cancel = button;
  }
  for (QToolButton* button : window.findChildren<QToolButton*>()) {
    if (button->accessibleName() == QLatin1String("Logs")) log = button;
  }
  QVERIFY(compare && sync && cancel && log);
  auto* status = window.findChild<QLineEdit*>("status-label");
  compare->click();
  QTRY_VERIFY_WITH_TIMEOUT(status->text().startsWith(QStringLiteral("Comparison complete")), 5000);
  QTimer::singleShot(200, []() {
    for (QWidget* widget : QApplication::topLevelWidgets()) {
      auto* dialog = dynamic_cast<QDialog*>(widget);
      if (dialog == nullptr ||
          !dialog->windowTitle().contains(QStringLiteral("synchronization"))) {
        continue;
      }
      for (QCheckBox* box : dialog->findChildren<QCheckBox*>()) {
        if (box->text().contains(QStringLiteral("Compare again"))) box->setChecked(false);
        if (box->text().contains(QStringLiteral("Show live rsync output"))) {
          box->setChecked(true);
        }
      }
      for (QAbstractButton* button : dialog->findChildren<QAbstractButton*>()) {
        if (button->text().contains(QStringLiteral("Synchronize"))) button->click();
      }
      return;
    }
  });
  sync->click();
  QTRY_VERIFY_WITH_TIMEOUT(
      status->text().contains(QStringLiteral("Synchronizing")), 5000);
  ui::RsyncOutputWindow* live = nullptr;
  for (ui::RsyncOutputWindow* candidate :
       window.findChildren<ui::RsyncOutputWindow*>()) {
    if (candidate->isEmbedded()) live = candidate;
  }
  QVERIFY(live != nullptr);
  QTRY_VERIFY_WITH_TIMEOUT(
      live->text().contains(QStringLiteral("backed up error.log")), 5000);
  QVERIFY(!live->isViewerMode());
  // Viewing a log file is blocked while the embedded viewer carries live
  // output, so rsync lines cannot be appended into the opened log.
  QMetaObject::invokeMethod(log->menu(), "aboutToShow");
  QAction* viewJournal = nullptr;
  for (QAction* action : log->menu()->actions()) {
    if (action->text().startsWith(QStringLiteral("View journal log"))) {
      viewJournal = action;
    }
  }
  QVERIFY(viewJournal != nullptr && !viewJournal->isEnabled());
  QVERIFY(log->menu()->toolTipsVisible());
  QCOMPARE(viewJournal->toolTip(),
           QStringLiteral("Unavailable while live output is using the log viewer."));
  QMetaObject::invokeMethod(&window, "viewJournalLog");
  QVERIFY(status->text().contains(QStringLiteral("live output is active")));
  QVERIFY(!live->isViewerMode());
  QVERIFY(live->text().contains(QStringLiteral("backed up error.log")));
  QVERIFY(!live->text().contains(QStringLiteral("journal-marker")));
  cancel->click();
  QTRY_VERIFY_WITH_TIMEOUT(
      status->text().contains(QStringLiteral("cancelled")), 5000);
  QPlainTextEdit* journal = nullptr;
  for (QPlainTextEdit* edit : window.findChildren<QPlainTextEdit*>()) {
    if (edit->objectName() != QStringLiteral("command-preview-label") &&
        edit->objectName() != QStringLiteral("rsync-output-view")) {
      journal = edit;
    }
  }
  QVERIFY(journal != nullptr);
  const QString journalText = journal->toPlainText();
  QVERIFY2(!journalText.contains(QStringLiteral("backed up error.log")),
           qPrintable(journalText));
  QVERIFY2(!journalText.contains(QStringLiteral("(new) backup_dir is")),
           qPrintable(journalText));
  QVERIFY2(!journalText.contains(QStringLiteral("Process crashed")),
           qPrintable(journalText));
  QVERIFY2(!journalText.contains(QStringLiteral("Operation failed")),
           qPrintable(journalText));
  // The finished docked pane holds keyboard focus so Esc can close it.
  auto* liveView = live->findChild<QPlainTextEdit*>(
      QStringLiteral("rsync-output-view"));
  QVERIFY(liveView != nullptr);
  QCOMPARE(QApplication::focusWidget(), liveView);
  qputenv("PATH", oldPath);
  core::capabilities::clearCache();
}

void UiTest::logViewerReopenAfterMaximizeKeepsGeometry() {
  // Regression: the viewer is a reused window. A maximized state carried
  // across a close/reopen cycle corrupted its geometry (window came back
  // off-screen or at the wrong size and could not be resized). The
  // close-only guard now prevents the maximized state entirely, and a
  // reopen keeps the previous normal geometry.
  QTemporaryDir dir;
  EnvGuard configEnv("XDG_CONFIG_HOME");
  EnvGuard stateEnv("XDG_STATE_HOME");
  EnvGuard cacheEnv("XDG_CACHE_HOME");
  qputenv("XDG_CONFIG_HOME", (dir.path() + QStringLiteral("/config")).toUtf8());
  qputenv("XDG_STATE_HOME", (dir.path() + QStringLiteral("/state")).toUtf8());
  qputenv("XDG_CACHE_HOME", (dir.path() + QStringLiteral("/cache")).toUtf8());
  core::SyncProfile profile;
  profile.name = QStringLiteral("viewer");
  profile.source = core::parseEndpoint(QStringLiteral("/src"));
  profile.destination = core::parseEndpoint(QStringLiteral("/dst"));
  const QString profilePath =
      core::paths::profilesDirectory() + QStringLiteral("/viewer.json");
  core::storage::saveProfile(profilePath, profile);
  const QString journalPath = core::paths::appLogPath(QStringLiteral("viewer"));
  QDir().mkpath(QFileInfo(journalPath).absolutePath());
  {
    QFile file(journalPath);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
    file.write("\n===== qt-rsync session 2026-12-06T13:00:00.000-07:00 =====\n");
  }
  ui::MainWindow window;
  window.show();
  QTest::qWait(10);
  QVERIFY(QMetaObject::invokeMethod(&window, "loadProfileFile",
                                    Q_ARG(QString, profilePath)));
  auto* viewer = window.findChild<ui::RsyncOutputWindow*>();
  QVERIFY(viewer == nullptr);
  // Open the viewer through the Log menu, as a user does.
  QToolButton* log = nullptr;
  for (QToolButton* button : window.findChildren<QToolButton*>()) {
    if (button->accessibleName() == QLatin1String("Logs")) {
      log = button;
    }
  }
  QVERIFY(log != nullptr && log->menu() != nullptr);
  QAction* viewJournal = nullptr;
  for (QAction* candidate : log->menu()->actions()) {
    if (candidate->text().startsWith(
            QLatin1String("View journal log"))) {
      viewJournal = candidate;
    }
  }
  QVERIFY(viewJournal != nullptr);
  // Exercise the standalone dialog rather than the default docked viewer.
  for (QAction* candidate : window.findChildren<QAction*>()) {
    if (candidate->text().startsWith(
            QLatin1String("Log viewer instead of comparison"))) {
      candidate->setChecked(false);
    }
  }
  log->menu()->aboutToShow();
  viewJournal->trigger();
  viewer = window.findChild<ui::RsyncOutputWindow*>();
  QVERIFY(viewer != nullptr && !viewer->isEmbedded() && viewer->isVisible());
  const QRect normalBefore = viewer->geometry();
  // The close-only guard reverts any maximize attempt right away, so the
  // window can never enter the maximized state that used to corrupt its
  // geometry across a close/reopen cycle.
  viewer->showMaximized();
  QTest::qWait(10);
  QVERIFY(!(viewer->windowState() & Qt::WindowMaximized));
  viewer->close();
  QVERIFY(!viewer->isVisible());
  log->menu()->aboutToShow();
  viewJournal->trigger();
  QVERIFY(viewer->isVisible());
  QVERIFY(!(viewer->windowState() & Qt::WindowMaximized));
  QCOMPARE(viewer->geometry().size(), normalBefore.size());
  QCOMPARE(viewer->geometry().x(), normalBefore.x());
}

void UiTest::dialogsOfferCloseButtonOnly() {
  // Every dialog is a dependent window of the main window: it must offer
  // only the close button in its decoration (no minimize/maximize, whose
  // maximized transient state overrides the app and restores badly),
  // while staying resizable by its borders.
  const auto closeOnly = [](const QWidget& window) {
    const Qt::WindowFlags flags = window.windowFlags();
    return flags.testFlag(Qt::WindowCloseButtonHint) &&
           !flags.testFlag(Qt::WindowMinimizeButtonHint) &&
           !flags.testFlag(Qt::WindowMaximizeButtonHint);
  };
  ui::RsyncOutputWindow viewer;
  QVERIFY(closeOnly(viewer));
  // KWin draws min/max buttons on resizable dialogs regardless of the
  // hints, so the state changes themselves are reverted immediately.
  viewer.showMaximized();
  QTest::qWait(10);
  QVERIFY(!(viewer.windowState() & Qt::WindowMaximized));
  viewer.showMinimized();
  QTest::qWait(10);
  QVERIFY(!(viewer.windowState() & Qt::WindowMinimized));

  core::SyncProfile profile;
  profile.name = QStringLiteral("flags");
  const core::ExecutionPlan plan;
  ui::SyncDialog sync(profile, plan, QStringLiteral("/nonexistent/filters"));
  QVERIFY(closeOnly(sync));

  ui::SettingsDialog settings;
  QVERIFY(closeOnly(settings));

  ui::ProfileEditorDialog editor(profile);
  QVERIFY(closeOnly(editor));

  ui::UseAsLocationDialog useAs(QStringLiteral("sub"), QStringLiteral("/src"),
                                QStringLiteral("/dst"));
  QVERIFY(closeOnly(useAs));

  ui::HelpDialog help;
  QVERIFY(closeOnly(help));
}

void UiTest::logViewerHandlesLargeLog() {
  // Regression: opening a big log fed every line into the capped document
  // (per-insert front-drops made it quadratic and froze the GUI for tens
  // of seconds, e.g. mid-compare). The load keeps only the newest lines.
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.path() + QStringLiteral("/big-rsync.log");
  {
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
    file.write("2026-12-06T13:00:00.000-07:00 "
               ">f+++++++++|qt-rsync|100|qt-rsync||qt-rsync|first-file.bin\n");
    for (int i = 1; i < 120000; ++i) {
      file.write(QStringLiteral(
                     "2026-12-06T13:00:00.000-07:00 "
                     ">f+++++++++|qt-rsync|100|qt-rsync||qt-rsync|dir/"
                     "file%1.bin\n")
                     .arg(i)
                     .toUtf8());
    }
    file.write("2026-12-06T13:00:00.000-07:00 "
               ">f+++++++++|qt-rsync|100|qt-rsync||qt-rsync|last-file.bin\n");
  }
  ui::RsyncOutputWindow viewer;
  QElapsedTimer clock;
  clock.start();
  viewer.showLogFile(QStringLiteral("rsync log"), path);
  QVERIFY2(clock.elapsed() < 4000,
           qPrintable(QStringLiteral("load took %1 ms").arg(clock.elapsed())));
  const QString loaded = viewer.text();
  QVERIFY(loaded.contains(QStringLiteral(">f+++++++++ last-file.bin")));
  QVERIFY(!loaded.contains(QStringLiteral("first-file.bin")));
  QVERIFY(!loaded.contains(QStringLiteral("2026-12-06T13:00:00")));

  // A huge chunk appended between polls (a running compare writing rsync
  // output) arrives as one capped batch instead of stalling the GUI.
  {
    QFile file(path);
    QVERIFY(file.open(QIODevice::Append | QIODevice::Text));
    for (int i = 0; i < 20000; ++i) {
      file.write(QStringLiteral("poll-line-%1\n").arg(i).toUtf8());
    }
    file.write("poll-last-line\n");
  }
  QTRY_VERIFY_WITH_TIMEOUT(
      viewer.text().contains(QStringLiteral("poll-last-line")), 5000);
  QVERIFY(viewer.text().contains(QStringLiteral("--- skipped ")));
  // Entry navigation still works after the capped appends.
  auto* view = viewer.findChild<QPlainTextEdit*>(
      QStringLiteral("rsync-output-view"));
  QVERIFY(view != nullptr);
  auto* startBtn = viewer.findChild<QToolButton*>(
      QStringLiteral("log-viewer-start"));
  QVERIFY(startBtn != nullptr);
  startBtn->click();
  QVERIFY(view->textCursor().block().isValid());
}

void UiTest::comparisonColumnsAreResizable() {
  ui::ComparisonView view;
  core::Change file;
  file.path = QStringLiteral("a.txt");
  file.action = core::Action::Create;
  file.kind = core::Kind::File;
  file.size = 1;
  view.setChanges({file});
  view.show();
  QTest::qWait(10);
  const auto tables = comparisonPanes(view);
  QCOMPARE(tables.size(), 3);
  for (int pane : {0, 2}) {
    QHeaderView* header = tables.at(pane)->horizontalHeader();
    const int nameColumn = pane == 0 ? 0 : 5;
    const int itemsColumn = pane == 0 ? 1 : 6;
    const int sizeColumn = pane == 0 ? 2 : 7;
    QCOMPARE(header->sectionResizeMode(nameColumn),
             QHeaderView::Interactive);
    QCOMPARE(header->sectionResizeMode(itemsColumn),
             QHeaderView::Interactive);
    QCOMPARE(header->sectionResizeMode(sizeColumn),
             QHeaderView::Interactive);
    header->resizeSection(itemsColumn, 90);
    QCOMPARE(header->sectionSize(itemsColumn), 90);
    header->resizeSection(sizeColumn, 110);
    QCOMPARE(header->sectionSize(sizeColumn), 110);
  }

  ui::OverviewPane overview;
  overview.show();
  QTest::qWait(10);
  auto* tree = overview.findChild<QTreeView*>();
  QVERIFY(tree != nullptr);
  for (int column = 0; column < 4; ++column) {
    QCOMPARE(tree->header()->sectionResizeMode(column),
             QHeaderView::Interactive);
  }
  tree->header()->resizeSection(2, 80);
  QCOMPARE(tree->header()->sectionSize(2), 80);
}

void UiTest::startupJournalsRsyncProgramAndCapability() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  EnvGuard configEnv("XDG_CONFIG_HOME");
  EnvGuard stateEnv("XDG_STATE_HOME");
  EnvGuard cacheEnv("XDG_CACHE_HOME");
  EnvGuard pathEnv("PATH");
  qputenv("XDG_CONFIG_HOME", (dir.path() + QStringLiteral("/config")).toUtf8());
  qputenv("XDG_STATE_HOME", (dir.path() + QStringLiteral("/state")).toUtf8());
  qputenv("XDG_CACHE_HOME", (dir.path() + QStringLiteral("/cache")).toUtf8());

  const QString capable = dir.path() + QStringLiteral("/capable-rsync");
  QFile script(capable);
  QVERIFY(script.open(QIODevice::WriteOnly | QIODevice::Text));
  script.write("#!/bin/sh\n"
               "if [ \"$1\" = '--help' ]; then echo '--fuzzy-tree'; fi\n"
               "if [ \"$1\" = '--version' ]; then echo "
               "'rsync  version 3.5.2  protocol version 33'; fi\n"
               "exit 0\n");
  script.close();
  script.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                        QFileDevice::ExeOwner);
  qputenv("PATH", (dir.path() + QLatin1Char(':') +
                   QString::fromLocal8Bit(qgetenv("PATH"))).toLocal8Bit());
  QDir().mkpath(dir.path() + QStringLiteral("/config/qt-rsync"));
  QFile settingsFile(dir.path() +
                     QStringLiteral("/config/qt-rsync/settingsrc"));
  QVERIFY(settingsFile.open(QIODevice::WriteOnly | QIODevice::Text));
  settingsFile.write("[advanced]\nrsync_program=" + capable.toUtf8() + "\n");
  settingsFile.close();
  core::capabilities::clearCache();

  ui::MainWindow window;
  // app::run() calls this after construction; do the same in the test.
  window.applyStartupOptions(app::StartupOptions());
  QString journal = journalText(window);
  QVERIFY2(journal.contains(QStringLiteral("Rsync program: ") + capable),
           qPrintable(journal));
  QVERIFY(journal.contains(QStringLiteral("Local rsync --fuzzy-tree: supported")));
  QVERIFY(journal.contains(
      QStringLiteral("rsync version: rsync  version 3.5.2  protocol version 33")));

  const QString plain = dir.path() + QStringLiteral("/plain-rsync");
  QFile other(plain);
  QVERIFY(other.open(QIODevice::WriteOnly | QIODevice::Text));
  other.write("#!/bin/sh\nexit 0\n");
  other.close();
  other.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                       QFileDevice::ExeOwner);
  core::capabilities::clearCache();
  app::StartupOptions options;
  options.rsyncPath = plain;
  window.applyStartupOptions(options);
  journal = journalText(window);
  QVERIFY(journal.contains(QStringLiteral("Rsync program: ") + plain));
  QVERIFY(journal.contains(QStringLiteral("Local rsync --fuzzy-tree: not supported")));
  core::capabilities::clearCache();
}

void UiTest::syncJournalsTreeBasisMatches() {
  QTemporaryDir dir;
  EnvGuard configEnv("XDG_CONFIG_HOME");
  EnvGuard stateEnv("XDG_STATE_HOME");
  EnvGuard cacheEnv("XDG_CACHE_HOME");
  qputenv("XDG_CONFIG_HOME", (dir.path() + QStringLiteral("/config")).toUtf8());
  qputenv("XDG_STATE_HOME", (dir.path() + QStringLiteral("/state")).toUtf8());
  qputenv("XDG_CACHE_HOME", (dir.path() + QStringLiteral("/cache")).toUtf8());
  core::SyncProfile profile;
  profile.name = QStringLiteral("fuzzy-journal-ui");
  profile.source = core::parseEndpoint(gSrc + QLatin1Char('/'));
  profile.destination = core::parseEndpoint(gDst + QLatin1Char('/'));
  profile.transfer.fuzzyTree = true;
  const QString profilePath = core::paths::profilesDirectory() +
                              QStringLiteral("/fuzzy-journal-ui.json");
  core::storage::saveProfile(profilePath, profile);
  QTemporaryDir bin;
  QFile file(bin.path() + QStringLiteral("/rsync"));
  QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
  file.write("#!/bin/sh\n"
             "case \"$*\" in\n"
             "  *--help*) echo '--fuzzy-tree'; exit 0 ;;\n"
             "  *--list-only*) exit 0 ;;\n"
             "  *--dry-run*) printf '%s\\n' "
             "'>f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|a.txt'; exit 0 ;;\n"
             "esac\n"
             "printf '%s\\n' "
             "'found tree basis: old/a.txt => new/a.txt (link)' "
             "'found tree basis: old/b.dat => new/b.dat (delta)' "
             "'found tree basis: old/c.bin => new/c.bin (verify)' "
             "'verified tree basis: old/c.bin => new/c.bin (link)' "
             "'Number of 4 KiB logical blocks touched: 3' "
             "'sent 1 bytes  received 1 bytes'\n"
             "exit 0\n");
  file.close();
  file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                      QFileDevice::ExeOwner);
  const QByteArray oldPath = qgetenv("PATH");
  qputenv("PATH", (bin.path() + ':' + QString::fromLocal8Bit(oldPath)).toLocal8Bit());
  core::capabilities::clearCache();

  ui::MainWindow window;
  QMetaObject::invokeMethod(&window, "loadProfileFile",
                            Q_ARG(QString, profilePath));
  window.findChild<QLineEdit*>("source-edit")->setText(gSrc);
  window.findChild<QLineEdit*>("destination-edit")->setText(gDst);
  QAbstractButton* compare = nullptr;
  QAbstractButton* sync = nullptr;
  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->text() == QLatin1String("Compare")) compare = button;
    if (button->text() == QLatin1String("Synchronize")) sync = button;
  }
  QVERIFY(compare && sync);
  auto* status = window.findChild<QLineEdit*>("status-label");
  compare->click();
  QTRY_VERIFY_WITH_TIMEOUT(status->text().startsWith("Comparison complete"), 5000);
  QTimer::singleShot(200, []() {
    for (QWidget* widget : QApplication::topLevelWidgets()) {
      auto* dialog = dynamic_cast<QDialog*>(widget);
      if (dialog == nullptr ||
          !dialog->windowTitle().contains("synchronization")) {
        continue;
      }
      for (QCheckBox* box : dialog->findChildren<QCheckBox*>()) {
        if (box->text().contains("Compare again")) box->setChecked(false);
      }
      for (QAbstractButton* button : dialog->findChildren<QAbstractButton*>()) {
        if (button->text().contains("Synchronize")) button->click();
      }
      return;
    }
  });
  sync->click();
  QTRY_VERIFY_WITH_TIMEOUT(status->text().contains("Synchronization complete"), 5000);
  const QString journal = journalText(window);
  QVERIFY2(journal.contains("Tree basis: 3 match(es) - link 2, copy 0, delta 1"),
           qPrintable(journal));
  QVERIFY(!journal.contains("old/a.txt => new/a.txt"));
  QVERIFY(!journal.contains("old/b.dat => new/b.dat"));
  QVERIFY(journal.contains("Number of 4 KiB logical blocks touched: 3"));
  qputenv("PATH", oldPath);
  core::capabilities::clearCache();
}

void UiTest::compareRetriesWithoutFuzzyTreeWhenRemoteRejects() {
  QTemporaryDir dir;
  EnvGuard configEnv("XDG_CONFIG_HOME");
  EnvGuard stateEnv("XDG_STATE_HOME");
  EnvGuard cacheEnv("XDG_CACHE_HOME");
  qputenv("XDG_CONFIG_HOME", (dir.path() + QStringLiteral("/config")).toUtf8());
  qputenv("XDG_STATE_HOME", (dir.path() + QStringLiteral("/state")).toUtf8());
  qputenv("XDG_CACHE_HOME", (dir.path() + QStringLiteral("/cache")).toUtf8());
  core::SyncProfile profile;
  profile.name = QStringLiteral("fuzzy-compare-fallback-ui");
  profile.source = core::parseEndpoint(
      QStringLiteral("server:/tmp/qt-rsync-fuzzy-src"));
  profile.destination = core::parseEndpoint(gDst + QLatin1Char('/'));
  profile.transfer.fuzzyTree = true;
  const QString profilePath = core::paths::profilesDirectory() +
                              QStringLiteral("/fuzzy-compare-fallback-ui.json");
  core::storage::saveProfile(profilePath, profile);
  QTemporaryDir bin;
  const QString counter = bin.path() + QStringLiteral("/compare-count");
  QFile script(bin.path() + QStringLiteral("/rsync"));
  QVERIFY(script.open(QIODevice::WriteOnly | QIODevice::Text));
  script.write(
      "#!/bin/sh\n"
      "case \"$*\" in\n"
      "  *--help*) echo '--fuzzy-tree'; exit 0 ;;\n"
      "  *--list-only*) exit 0 ;;\n"
      "  *--dry-run*--fuzzy-tree*)\n"
      "    echo fuzzy >> '" + counter.toUtf8() + "'\n"
      "    echo 'rsync: on remote machine: --fuzzy-tree: unknown option' >&2\n"
      "    exit 12 ;;\n"
      "  *--dry-run*)\n"
      "    echo retry >> '" + counter.toUtf8() + "'\n"
      "    printf '%s\\n' '>f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|a.txt'\n"
      "    exit 0 ;;\n"
      "esac\n"
      "exit 1\n");
  script.close();
  script.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                        QFileDevice::ExeOwner);
  const QByteArray oldPath = qgetenv("PATH");
  qputenv("PATH", (bin.path() + ':' + QString::fromLocal8Bit(oldPath)).toLocal8Bit());
  core::capabilities::clearCache();

  ui::MainWindow window;
  QMetaObject::invokeMethod(&window, "loadProfileFile",
                            Q_ARG(QString, profilePath));
  QAbstractButton* compare = nullptr;
  QAbstractButton* sync = nullptr;
  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->text() == QLatin1String("Compare")) compare = button;
    if (button->text() == QLatin1String("Synchronize")) sync = button;
  }
  QVERIFY(compare && sync);
  auto* status = window.findChild<QLineEdit*>("status-label");
  compare->click();
  QTRY_VERIFY_WITH_TIMEOUT(status->text().startsWith(QStringLiteral("Comparison complete")), 8000);
  QFile countFile(counter);
  QVERIFY(countFile.open(QIODevice::ReadOnly));
  const QByteArray runs = countFile.readAll();
  QVERIFY2(runs.contains("fuzzy"), qPrintable(QString::fromUtf8(runs)));
  QVERIFY2(runs.contains("retry"), qPrintable(QString::fromUtf8(runs)));
  const QString journal = journalText(window);
  QVERIFY(journal.contains(QStringLiteral("--fuzzy-tree")));
  QVERIFY(journal.contains(
      QStringLiteral("repeating the comparison without it")));
  QVERIFY(journal.contains(QStringLiteral("dry run (retry)")));
  qputenv("PATH", oldPath);
  core::capabilities::clearCache();
}

void UiTest::fuzzyTreeLinkFallsBackToExtendedWithoutDroppingTree() {
  QTemporaryDir dir;
  EnvGuard configEnv("XDG_CONFIG_HOME");
  EnvGuard stateEnv("XDG_STATE_HOME");
  EnvGuard cacheEnv("XDG_CACHE_HOME");
  qputenv("XDG_CONFIG_HOME", (dir.path() + QStringLiteral("/config")).toUtf8());
  qputenv("XDG_STATE_HOME", (dir.path() + QStringLiteral("/state")).toUtf8());
  qputenv("XDG_CACHE_HOME", (dir.path() + QStringLiteral("/cache")).toUtf8());
  core::SyncProfile profile;
  profile.name = QStringLiteral("fuzzy-link-fallback-ui");
  profile.source = core::parseEndpoint(
      QStringLiteral("server:/tmp/qt-rsync-fuzzy-link-src"));
  profile.destination = core::parseEndpoint(gDst + QLatin1Char('/'));
  profile.transfer.fuzzyTree = true;
  profile.transfer.fuzzyTreeLink = true;
  const QString profilePath = core::paths::profilesDirectory() +
                              QStringLiteral("/fuzzy-link-fallback-ui.json");
  core::storage::saveProfile(profilePath, profile);
  QTemporaryDir bin;
  const QString counter = bin.path() + QStringLiteral("/link-count");
  QFile script(bin.path() + QStringLiteral("/rsync"));
  QVERIFY(script.open(QIODevice::WriteOnly | QIODevice::Text));
  script.write(
      "#!/bin/sh\n"
      "if [ \"$2\" = '--help' ]; then echo 'Usage: rsync'; exit 0; fi\n"
      "case \"$1\" in --help) echo 'Usage: rsync'; exit 0;; esac\n"
      "case \"$*\" in\n"
      "  *--list-only*) exit 0 ;;\n"
      "  *--dry-run*--fuzzy-tree-link*)\n"
      "    echo link-rejected >> '" + counter.toUtf8() + "'\n"
      "    echo 'rsync: on remote machine: --fuzzy-tree-link: unknown option' >&2\n"
      "    exit 12 ;;\n"
      "  *--dry-run*--fuzzy-tree-extended*)\n"
      "    echo extended-accepted >> '" + counter.toUtf8() + "'\n"
      "    printf '%s\\n' '>f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|a.txt'\n"
      "    exit 0 ;;\n"
      "esac\n"
      "exit 1\n");
  script.close();
  script.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                        QFileDevice::ExeOwner);
  const QByteArray oldPath = qgetenv("PATH");
  qputenv("PATH", (bin.path() + ':' + QString::fromLocal8Bit(oldPath)).toLocal8Bit());
  core::capabilities::clearCache();

  ui::MainWindow window;
  QMetaObject::invokeMethod(&window, "loadProfileFile",
                            Q_ARG(QString, profilePath));
  QAbstractButton* compare = nullptr;
  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->text() == QLatin1String("Compare")) compare = button;
  }
  QVERIFY(compare != nullptr);
  auto* status = window.findChild<QLineEdit*>("status-label");
  compare->click();
  QTRY_VERIFY_WITH_TIMEOUT(
      status->text().startsWith(QStringLiteral("Comparison complete")), 8000);
  QFile countFile(counter);
  QVERIFY(countFile.open(QIODevice::ReadOnly));
  const QByteArray runs = countFile.readAll();
  QVERIFY2(runs.contains("link-rejected"), qPrintable(QString::fromUtf8(runs)));
  QVERIFY2(runs.contains("extended-accepted"), qPrintable(QString::fromUtf8(runs)));
  const QString journal = journalText(window);
  QVERIFY(journal.contains(QStringLiteral("lacks --fuzzy-tree-link")));
  QVERIFY(journal.contains(QStringLiteral("Remote rsync --fuzzy-tree-extended: supported")));
  QVERIFY(!journal.contains(QStringLiteral("Remote rsync --fuzzy-tree-link: supported")));
  qputenv("PATH", oldPath);
  core::capabilities::clearCache();
}

void UiTest::fuzzyTreeBaselineFilterRefusalDropsTree() {
  QTemporaryDir dir;
  EnvGuard configEnv("XDG_CONFIG_HOME");
  EnvGuard stateEnv("XDG_STATE_HOME");
  EnvGuard cacheEnv("XDG_CACHE_HOME");
  qputenv("XDG_CONFIG_HOME", (dir.path() + QStringLiteral("/config")).toUtf8());
  qputenv("XDG_STATE_HOME", (dir.path() + QStringLiteral("/state")).toUtf8());
  qputenv("XDG_CACHE_HOME", (dir.path() + QStringLiteral("/cache")).toUtf8());
  core::SyncProfile profile;
  profile.name = QStringLiteral("fuzzy-baseline-filter-ui");
  profile.source = core::parseEndpoint(
      QStringLiteral("server:/tmp/qt-rsync-fuzzy-baseline-src"));
  profile.destination = core::parseEndpoint(gDst + QLatin1Char('/'));
  profile.transfer.fuzzyTree = true;
  const QString profilePath = core::paths::profilesDirectory() +
                              QStringLiteral("/fuzzy-baseline-filter-ui.json");
  core::storage::saveProfile(profilePath, profile);
  QTemporaryDir bin;
  const QString counter = bin.path() + QStringLiteral("/baseline-count");
  QFile script(bin.path() + QStringLiteral("/rsync"));
  QVERIFY(script.open(QIODevice::WriteOnly | QIODevice::Text));
  script.write(
      "#!/bin/sh\n"
      "if [ \"$2\" = '--help' ]; then echo 'Usage: rsync'; exit 0; fi\n"
      "case \"$1\" in --help) echo 'Usage: rsync'; exit 0;; esac\n"
      "case \"$*\" in\n"
      "  *--list-only*) exit 0 ;;\n"
      "  *--dry-run*--fuzzy-tree-extended*)\n"
      "    echo baseline-refused >> '" + counter.toUtf8() + "'\n"
      "    echo 'rsync: on remote machine: --fuzzy-tree cannot be combined with filters, --files-from or directory markers' >&2\n"
      "    exit 12 ;;\n"
      "  *--dry-run*)\n"
      "    echo retry >> '" + counter.toUtf8() + "'\n"
      "    printf '%s\\n' '>f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|a.txt'\n"
      "    exit 0 ;;\n"
      "esac\n"
      "exit 1\n");
  script.close();
  script.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                        QFileDevice::ExeOwner);
  const QByteArray oldPath = qgetenv("PATH");
  qputenv("PATH", (bin.path() + ':' + QString::fromLocal8Bit(oldPath)).toLocal8Bit());
  core::capabilities::clearCache();

  ui::MainWindow window;
  QMetaObject::invokeMethod(&window, "loadProfileFile",
                            Q_ARG(QString, profilePath));
  QAbstractButton* compare = nullptr;
  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->text() == QLatin1String("Compare")) compare = button;
  }
  QVERIFY(compare != nullptr);
  auto* status = window.findChild<QLineEdit*>("status-label");
  compare->click();
  QTRY_VERIFY_WITH_TIMEOUT(
      status->text().startsWith(QStringLiteral("Comparison complete")), 8000);
  QFile countFile(counter);
  QVERIFY(countFile.open(QIODevice::ReadOnly));
  const QByteArray runs = countFile.readAll();
  QVERIFY2(runs.contains("baseline-refused"), qPrintable(QString::fromUtf8(runs)));
  QVERIFY2(runs.contains("retry"), qPrintable(QString::fromUtf8(runs)));
  const QString journal = journalText(window);
  QVERIFY(journal.contains(QStringLiteral("only has baseline --fuzzy-tree")));
  QVERIFY(journal.contains(QStringLiteral("without tree matching")));
  QVERIFY(!journal.contains(
      QStringLiteral("Remote rsync --fuzzy-tree-extended: supported")));
  qputenv("PATH", oldPath);
  core::capabilities::clearCache();
}

void UiTest::syncRetriesWithoutFuzzyTreeWhenRemoteRejects() {
  QTemporaryDir dir;
  EnvGuard configEnv("XDG_CONFIG_HOME");
  EnvGuard stateEnv("XDG_STATE_HOME");
  EnvGuard cacheEnv("XDG_CACHE_HOME");
  qputenv("XDG_CONFIG_HOME", (dir.path() + QStringLiteral("/config")).toUtf8());
  qputenv("XDG_STATE_HOME", (dir.path() + QStringLiteral("/state")).toUtf8());
  qputenv("XDG_CACHE_HOME", (dir.path() + QStringLiteral("/cache")).toUtf8());
  core::SyncProfile profile;
  profile.name = QStringLiteral("fuzzy-fallback-ui");
  profile.source = core::parseEndpoint(gSrc + QLatin1Char('/'));
  profile.destination = core::parseEndpoint(
      QStringLiteral("server:/tmp/qt-rsync-fuzzy-dst"));
  profile.transfer.fuzzyTree = true;
  const QString profilePath = core::paths::profilesDirectory() +
                              QStringLiteral("/fuzzy-fallback-ui.json");
  core::storage::saveProfile(profilePath, profile);
  QTemporaryDir bin;
  const QString counter = bin.path() + QStringLiteral("/sync-count");
  QFile script(bin.path() + QStringLiteral("/rsync"));
  QVERIFY(script.open(QIODevice::WriteOnly | QIODevice::Text));
  script.write(
      "#!/bin/sh\n"
      "case \"$*\" in\n"
      "  *--help*) echo '--fuzzy-tree'; exit 0 ;;\n"
      "  *--list-only*) exit 0 ;;\n"
      "  *--dry-run*) printf '%s\\n' "
      "'>f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|a.txt'; exit 0 ;;\n"
      "esac\n"
      "echo x >> '" + counter.toUtf8() + "'\n"
      "case \"$*\" in\n"
      "  *--fuzzy-tree*) echo 'rsync: on remote machine: --fuzzy-tree: unknown option' >&2; exit 12 ;;\n"
      "esac\n"
      "printf '%s\\n' 'sent 1 bytes  received 1 bytes'\n"
      "exit 0\n");
  script.close();
  script.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                        QFileDevice::ExeOwner);
  const QByteArray oldPath = qgetenv("PATH");
  qputenv("PATH", (bin.path() + ':' + QString::fromLocal8Bit(oldPath)).toLocal8Bit());
  core::capabilities::clearCache();

  ui::MainWindow window;
  QMetaObject::invokeMethod(&window, "loadProfileFile",
                            Q_ARG(QString, profilePath));
  window.findChild<QLineEdit*>("source-edit")->setText(gSrc);
  window.findChild<QLineEdit*>("destination-edit")
      ->setText(QStringLiteral("server:/tmp/qt-rsync-fuzzy-dst"));
  QAbstractButton* compare = nullptr;
  QAbstractButton* sync = nullptr;
  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->text() == QLatin1String("Compare")) compare = button;
    if (button->text() == QLatin1String("Synchronize")) sync = button;
  }
  QVERIFY(compare && sync);
  auto* status = window.findChild<QLineEdit*>("status-label");
  compare->click();
  QTRY_VERIFY_WITH_TIMEOUT(status->text().startsWith("Comparison complete"), 5000);
  QTimer::singleShot(200, []() {
    for (QWidget* widget : QApplication::topLevelWidgets()) {
      auto* dialog = dynamic_cast<QDialog*>(widget);
      if (dialog == nullptr ||
          !dialog->windowTitle().contains("synchronization")) {
        continue;
      }
      for (QCheckBox* box : dialog->findChildren<QCheckBox*>()) {
        if (box->text().contains("Compare again")) box->setChecked(false);
      }
      for (QAbstractButton* button : dialog->findChildren<QAbstractButton*>()) {
        if (button->text().contains("Synchronize")) button->click();
      }
      return;
    }
  });
  sync->click();
  QTRY_VERIFY_WITH_TIMEOUT(status->text().contains("Synchronization complete"), 5000);
  QFile countFile(counter);
  QVERIFY(countFile.open(QIODevice::ReadOnly));
  QCOMPARE(countFile.readAll().count('\n'), 2);
  const QString journal = journalText(window);
  QVERIFY(journal.contains("--fuzzy-tree"));
  QVERIFY(journal.contains("Remote rsync does not support tree-basis detection"));
  QVERIFY(journal.contains("synchronization (retry)"));
  qputenv("PATH", oldPath);
  core::capabilities::clearCache();
}

void UiTest::syncDryRunRetriesWithoutFuzzyTreeWhenRemoteRejects() {
  QTemporaryDir dir;
  EnvGuard configEnv("XDG_CONFIG_HOME");
  EnvGuard stateEnv("XDG_STATE_HOME");
  EnvGuard cacheEnv("XDG_CACHE_HOME");
  qputenv("XDG_CONFIG_HOME", (dir.path() + QStringLiteral("/config")).toUtf8());
  qputenv("XDG_STATE_HOME", (dir.path() + QStringLiteral("/state")).toUtf8());
  qputenv("XDG_CACHE_HOME", (dir.path() + QStringLiteral("/cache")).toUtf8());
  core::SyncProfile profile;
  profile.name = QStringLiteral("fuzzy-fallback-dryrun-ui");
  profile.source = core::parseEndpoint(gSrc + QLatin1Char('/'));
  profile.destination = core::parseEndpoint(
      QStringLiteral("server:/tmp/qt-rsync-fuzzy-dst"));
  profile.transfer.fuzzyTree = true;
  const QString profilePath = core::paths::profilesDirectory() +
                              QStringLiteral("/fuzzy-fallback-dryrun-ui.json");
  core::storage::saveProfile(profilePath, profile);
  QTemporaryDir bin;
  const QString counter = bin.path() + QStringLiteral("/run-count");
  QFile script(bin.path() + QStringLiteral("/rsync"));
  QVERIFY(script.open(QIODevice::WriteOnly | QIODevice::Text));
  script.write(
      "#!/bin/sh\n"
      "case \"$*\" in\n"
      "  *--help*) echo '--fuzzy-tree'; exit 0 ;;\n"
      "  *--list-only*) exit 0 ;;\n"
      "  *--dry-run*--stats*--fuzzy-tree*qt-rsync-fuzzy-dst*)\n"
      "    echo fuzzy >> '" + counter.toUtf8() + "'\n"
      "    echo 'rsync: on remote machine: --fuzzy-tree: unknown option' >&2\n"
      "    exit 12 ;;\n"
      "  *--dry-run*--stats*--fuzzy-tree*)\n"
      "    echo accepted >> '" + counter.toUtf8() + "'\n"
      "    printf '%s\\n' '>f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|a.txt'\n"
      "    exit 0 ;;\n"
      "  *--dry-run*--stats*)\n"
      "    echo retry >> '" + counter.toUtf8() + "'\n"
      "    printf '%s\\n' '>f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|a.txt'\n"
      "    exit 0 ;;\n"
      "  *--dry-run*)\n"
      "    printf '%s\\n' '>f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|a.txt'\n"
      "    exit 0 ;;\n"
      "esac\n"
      "exit 1\n");
  script.close();
  script.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                        QFileDevice::ExeOwner);
  const QByteArray oldPath = qgetenv("PATH");
  qputenv("PATH", (bin.path() + ':' + QString::fromLocal8Bit(oldPath)).toLocal8Bit());
  core::capabilities::clearCache();

  ui::MainWindow window;
  QMetaObject::invokeMethod(&window, "loadProfileFile",
                            Q_ARG(QString, profilePath));
  window.findChild<QLineEdit*>("source-edit")->setText(gSrc);
  window.findChild<QLineEdit*>("destination-edit")
      ->setText(QStringLiteral("server:/tmp/qt-rsync-fuzzy-dst"));
  QAbstractButton* compare = nullptr;
  QAbstractButton* sync = nullptr;
  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->text() == QLatin1String("Compare")) compare = button;
    if (button->text() == QLatin1String("Synchronize")) sync = button;
  }
  QVERIFY(compare && sync);
  auto* status = window.findChild<QLineEdit*>("status-label");
  compare->click();
  QTRY_VERIFY_WITH_TIMEOUT(status->text().startsWith(QStringLiteral("Comparison complete")), 5000);
  QTimer::singleShot(200, []() {
    for (QWidget* widget : QApplication::topLevelWidgets()) {
      auto* dialog = dynamic_cast<QDialog*>(widget);
      if (dialog == nullptr ||
          !dialog->windowTitle().contains(QStringLiteral("synchronization"))) {
        continue;
      }
      for (QCheckBox* box : dialog->findChildren<QCheckBox*>()) {
        if (box->text().contains(QStringLiteral("Dry run instead"))) {
          box->setChecked(true);
        }
        if (box->text().contains(QStringLiteral("Compare again"))) {
          box->setChecked(false);
        }
      }
      for (QAbstractButton* button : dialog->findChildren<QAbstractButton*>()) {
        if (button->text().contains(QStringLiteral("Synchronize"))) button->click();
      }
      return;
    }
  });
  sync->click();
  QTRY_VERIFY_WITH_TIMEOUT(
      status->text().contains(QStringLiteral("Dry run complete: no files were written")),
      8000);
  QVERIFY(status->text().contains(QStringLiteral("omit it")));
  QFile countFile(counter);
  QVERIFY(countFile.open(QIODevice::ReadOnly));
  const QByteArray runs = countFile.readAll();
  QVERIFY2(runs.contains("fuzzy"), qPrintable(QString::fromUtf8(runs)));
  QVERIFY2(runs.contains("retry"), qPrintable(QString::fromUtf8(runs)));
  const QString journal = journalText(window);
  QVERIFY(journal.contains(QStringLiteral("--fuzzy-tree")));
  QVERIFY(journal.contains(QStringLiteral(
      "repeating the dry run without it")));
  QVERIFY(journal.contains(QStringLiteral("synchronization dry run (retry)")));

  // After the peer changes, the cached negative result must be cleared so
  // the next dry run sends --fuzzy-tree again and checks the new remote.
  window.findChild<QLineEdit*>("destination-edit")
      ->setText(QStringLiteral("server:/tmp/qt-rsync-fuzzy-good"));
  compare->click();
  QTRY_VERIFY_WITH_TIMEOUT(status->text().startsWith(QStringLiteral("Comparison complete")), 5000);
  QTimer::singleShot(200, []() {
    for (QWidget* widget : QApplication::topLevelWidgets()) {
      auto* dialog = dynamic_cast<QDialog*>(widget);
      if (dialog == nullptr ||
          !dialog->windowTitle().contains(QStringLiteral("synchronization"))) {
        continue;
      }
      for (QCheckBox* box : dialog->findChildren<QCheckBox*>()) {
        if (box->text().contains(QStringLiteral("Dry run instead"))) {
          box->setChecked(true);
        }
        if (box->text().contains(QStringLiteral("Compare again"))) {
          box->setChecked(false);
        }
      }
      for (QAbstractButton* button : dialog->findChildren<QAbstractButton*>()) {
        if (button->text().contains(QStringLiteral("Synchronize"))) button->click();
      }
      return;
    }
  });
  sync->click();
  QTRY_VERIFY_WITH_TIMEOUT(
      status->text().contains(QStringLiteral("Dry run complete: no files were written")),
      8000);
  QVERIFY(!status->text().contains(QStringLiteral("omit it")));
  QVERIFY(countFile.isOpen());
  countFile.close();
  QVERIFY(countFile.open(QIODevice::ReadOnly));
  const QByteArray allRuns = countFile.readAll();
  QVERIFY2(allRuns.contains("accepted"), qPrintable(QString::fromUtf8(allRuns)));
  const QString updatedJournal = journalText(window);
  QVERIFY(updatedJournal.contains(
      QStringLiteral("Remote rsync --fuzzy-tree: supported")));
  qputenv("PATH", oldPath);
  core::capabilities::clearCache();
}

void UiTest::syncJournalsRemoteFuzzyTreeSupport() {
  QTemporaryDir dir;
  EnvGuard configEnv("XDG_CONFIG_HOME");
  EnvGuard stateEnv("XDG_STATE_HOME");
  EnvGuard cacheEnv("XDG_CACHE_HOME");
  qputenv("XDG_CONFIG_HOME", (dir.path() + QStringLiteral("/config")).toUtf8());
  qputenv("XDG_STATE_HOME", (dir.path() + QStringLiteral("/state")).toUtf8());
  qputenv("XDG_CACHE_HOME", (dir.path() + QStringLiteral("/cache")).toUtf8());
  core::SyncProfile profile;
  profile.name = QStringLiteral("fuzzy-supported-remote-ui");
  // Load with the remote endpoint on the source side, then swap the
  // locations to make the destination remote before comparing.
  profile.source = core::parseEndpoint(
      QStringLiteral("server:/tmp/qt-rsync-fuzzy-src"));
  profile.destination = core::parseEndpoint(gDst + QLatin1Char('/'));
  profile.transfer.fuzzyTree = true;
  const QString profilePath = core::paths::profilesDirectory() +
                              QStringLiteral("/fuzzy-supported-remote-ui.json");
  core::storage::saveProfile(profilePath, profile);
  QTemporaryDir bin;
  QFile script(bin.path() + QStringLiteral("/rsync"));
  QVERIFY(script.open(QIODevice::WriteOnly | QIODevice::Text));
  script.write(
      "#!/bin/sh\n"
      "case \"$*\" in\n"
      "  *--help*) echo '--fuzzy-tree'; exit 0 ;;\n"
      "  *--list-only*) exit 0 ;;\n"
      "  *--dry-run*)\n"
      "    printf '%s\\n' '>f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|a.txt'\n"
      "    exit 0 ;;\n"
      "esac\n"
      "printf '%s\\n' 'sent 1 bytes  received 1 bytes'\n"
      "exit 0\n");
  script.close();
  script.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                        QFileDevice::ExeOwner);
  const QByteArray oldPath = qgetenv("PATH");
  qputenv("PATH", (bin.path() + ':' + QString::fromLocal8Bit(oldPath)).toLocal8Bit());
  core::capabilities::clearCache();

  ui::MainWindow window;
  window.show();
  QTest::qWait(10);
  QMetaObject::invokeMethod(&window, "loadProfileFile",
                            Q_ARG(QString, profilePath));
  QToolButton* swap = nullptr;
  for (QToolButton* tool : window.findChildren<QToolButton*>()) {
    if (tool->accessibleName() ==
        QLatin1String("Swap Source and Destination")) {
      swap = tool;
    }
  }
  QVERIFY(swap != nullptr);
  swap->click();
  QTest::qWait(10);
  QCOMPARE(window.findChild<QLineEdit*>("source-edit")->text(),
           gDst + QLatin1Char('/'));
  QCOMPARE(window.findChild<QLineEdit*>("destination-edit")->text(),
           QStringLiteral("server:/tmp/qt-rsync-fuzzy-src"));
  QAbstractButton* compare = nullptr;
  QAbstractButton* sync = nullptr;
  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->text() == QLatin1String("Compare")) compare = button;
    if (button->text() == QLatin1String("Synchronize")) sync = button;
  }
  QVERIFY(compare && sync);
  auto* status = window.findChild<QLineEdit*>("status-label");
  compare->click();
  QTRY_VERIFY_WITH_TIMEOUT(status->text().startsWith(QStringLiteral("Comparison complete")), 5000);
  QVERIFY2(journalText(window).contains(QStringLiteral("--fuzzy-tree")),
           qPrintable(journalText(window)));
  bool previewHasFuzzy = false;
  QTimer::singleShot(200, [&previewHasFuzzy]() {
    for (QWidget* widget : QApplication::topLevelWidgets()) {
      auto* dialog = dynamic_cast<QDialog*>(widget);
      if (dialog == nullptr ||
          !dialog->windowTitle().contains(QStringLiteral("synchronization"))) {
        continue;
      }
      auto* preview = dialog->findChild<QPlainTextEdit*>(
          QStringLiteral("command-preview"));
      previewHasFuzzy = preview != nullptr &&
                        preview->toPlainText().contains(
                            QStringLiteral("--fuzzy-tree"));
      for (QCheckBox* box : dialog->findChildren<QCheckBox*>()) {
        if (box->text().contains(QStringLiteral("Dry run instead"))) {
          box->setChecked(true);
        }
        if (box->text().contains(QStringLiteral("Compare again"))) {
          box->setChecked(false);
        }
      }
      for (QAbstractButton* button : dialog->findChildren<QAbstractButton*>()) {
        if (button->text().contains(QStringLiteral("Synchronize"))) button->click();
      }
      return;
    }
  });
  sync->click();
  QTRY_VERIFY_WITH_TIMEOUT(
      status->text().contains(QStringLiteral("Dry run complete: no files were written")),
      8000);
  QVERIFY(previewHasFuzzy);
  QVERIFY(!status->text().contains(QStringLiteral("omit it")));
  const QString journal = journalText(window);
  QVERIFY(journal.contains(QStringLiteral("Remote rsync --fuzzy-tree: supported")));
  qputenv("PATH", oldPath);
  core::capabilities::clearCache();
}

void UiTest::verifyAndSyncKeepComparisonStale() {
  QTemporaryDir dir;
  const QString script = dir.path() + QStringLiteral("/rsync");
  QFile file(script);
  QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
  file.write("#!/bin/sh\n"
             "printf '%s\\n' "
             "'>f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|a.txt'\n");
  file.close();
  file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                      QFileDevice::ExeOwner);
  const QByteArray oldPath = qgetenv("PATH");
  qputenv("PATH", (dir.path() + ':' + QString::fromLocal8Bit(oldPath)).toLocal8Bit());

  ui::MainWindow window;
  const auto edits = QList<QLineEdit*>{window.findChild<QLineEdit*>("source-edit"),
                                       window.findChild<QLineEdit*>("destination-edit")};
  edits.at(0)->setText(gSrc);
  edits.at(1)->setText(gDst);
  QAbstractButton* compare = nullptr;
  QAbstractButton* sync = nullptr;
  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->text() == QLatin1String("Compare")) compare = button;
    if (button->text() == QLatin1String("Synchronize")) sync = button;
    // Verify moved into the review dialog.
    QVERIFY(button->text() != QLatin1String("Verify"));
  }
  QVERIFY(compare && sync);
  compare->click();
  auto* status = window.findChild<QLineEdit*>("status-label");
  QTRY_VERIFY_WITH_TIMEOUT(status->text().startsWith(QStringLiteral("Comparison complete")), 5000);
  QVERIFY(sync->isEnabled());

  QMetaObject::invokeMethod(&window, "verifyPlan");
  QTRY_VERIFY_WITH_TIMEOUT(
      status->text() == QStringLiteral("Selected decisions verified."), 5000);

  QTimer::singleShot(100, [&]() {
    for (QWidget* widget : QApplication::topLevelWidgets()) {
      auto* dialog = dynamic_cast<QDialog*>(widget);
      if (dialog == nullptr || !dialog->isVisible() ||
          !dialog->windowTitle().contains(QStringLiteral("synchronization"))) {
        continue;
      }
      for (QCheckBox* box : dialog->findChildren<QCheckBox*>()) {
        if (box->text().contains(QStringLiteral("Compare again"))) box->setChecked(false);
      }
      for (QAbstractButton* button : dialog->findChildren<QAbstractButton*>()) {
        if (button->text().contains(QStringLiteral("Synchronize"))) {
          button->click();
          break;
        }
      }
      return;
    }
  });
  sync->click();
  QTRY_VERIFY_WITH_TIMEOUT(status->text().contains(QStringLiteral("click Compare to refresh")), 5000);
  QVERIFY(!status->text().contains(QStringLiteral("Comparison complete")));
  qputenv("PATH", oldPath);
}

void UiTest::restoresCachedProfileOnStartup() {
  QTemporaryDir dir;
  qputenv("XDG_CONFIG_HOME", dir.path().toUtf8());
  qputenv("XDG_STATE_HOME", dir.path().toUtf8());
  core::SyncProfile profile;
  profile.name = QStringLiteral("example");
  profile.source.path = gSrc;
  profile.destination.path = gDst;
  const QString path = core::paths::profilesDirectory() + QStringLiteral("/example.json");
  core::storage::saveProfile(path, profile);
  core::storage::setCurrentProfilePath(path);

  ui::MainWindow window;
  QVERIFY(!window.startupAborted());
  const auto edits = QList<QLineEdit*>{window.findChild<QLineEdit*>("source-edit"),
                                       window.findChild<QLineEdit*>("destination-edit")};
  QCOMPARE(edits.at(0)->text(), gSrc);
  QCOMPARE(edits.at(1)->text(), gDst);
  QCOMPARE(core::storage::currentProfilePath(), path);
}

void UiTest::legacyProfileSchemaIsJournaledWithoutMigration() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  qputenv("XDG_CONFIG_HOME", dir.path().toUtf8());
  qputenv("XDG_STATE_HOME", dir.path().toUtf8());
  QVERIFY(QDir().mkpath(core::paths::profilesDirectory()));
  const QString path =
      core::paths::profilesDirectory() + QStringLiteral("/legacy.json");
  const QByteArray payload =
      "{\n"
      "  \"name\": \"legacy\",\n"
      "  \"schema_version\": 1,\n"
      "  \"source\": {\"kind\": \"local\", \"path\": \"/tmp/legacy-src\"},\n"
      "  \"destination\": {\"kind\": \"local\", \"path\": \"/tmp/legacy-dst\"},\n"
      "  \"transfer\": {\"sync_mode\": \"new-only\", \"delete\": true},\n"
      "  \"backup\": {\"directory\": \"/tmp/legacy-backup\", \"mode\": \"none\"},\n"
      "  \"filters\": [{\"enabled\": true, \"rule\": \"- *.tmp\"}],\n"
      "  \"filter_lines\": [\"+ keep.txt\"]\n"
      "}\n";
  QFile file(path);
  QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
  file.write(payload);
  file.close();
  core::storage::setCurrentProfilePath(path);

  ui::MainWindow window;
  QVERIFY(!window.startupAborted());
  const QString schemaLine = QStringLiteral(
      "Profile uses schema version 1; unsupported fields were ignored. "
      "Use Save or Save As to write the current format.");
  const QString startupJournal = journalText(window);
  QVERIFY2(startupJournal.contains(schemaLine), qPrintable(startupJournal));
  QCOMPARE(startupJournal.count(schemaLine), 1);

  // Only current fields were applied: no delete/backup.mode/filters conversion.
  const core::SyncProfile loaded = core::storage::loadProfile(path);
  QCOMPARE(loaded.transfer.mode, core::SyncMode::NewOnly);
  QCOMPARE(loaded.backup.directory, QStringLiteral("/tmp/legacy-backup"));
  QCOMPARE(loaded.filterText, QStringLiteral("+ keep.txt"));
  QCOMPARE(readFile(path), QString::fromUtf8(payload));  // no auto-save

  // A malformed profile reports one parse line when loaded explicitly.
  const QString badPath =
      core::paths::profilesDirectory() + QStringLiteral("/broken.json");
  QFile broken(badPath);
  QVERIFY(broken.open(QIODevice::WriteOnly | QIODevice::Text));
  broken.write("{not json");
  broken.close();
  QMetaObject::invokeMethod(&window, "loadProfileFile", Q_ARG(QString, badPath));
  const QString parseLine = QStringLiteral(
      "Could not parse the profile; using current defaults. "
      "Use Save As to write a valid profile.");
  const QString journal = journalText(window);
  QVERIFY2(journal.contains(parseLine), qPrintable(journal));
  QCOMPARE(journal.count(parseLine), 1);
}

void UiTest::lockedProfileCanQuitWithoutChanges() {
  QTemporaryDir dir;
  qputenv("XDG_CONFIG_HOME", dir.path().toUtf8());
  qputenv("XDG_STATE_HOME", dir.path().toUtf8());
  core::SyncProfile profile;
  profile.name = QStringLiteral("locked");
  profile.source.path = gSrc;
  profile.destination.path = gDst;
  const QString path = core::paths::profilesDirectory() + QStringLiteral("/locked.json");
  core::storage::saveProfile(path, profile);
  core::storage::setCurrentProfilePath(path);
  QFile lock(core::storage::FileLock(path).lockPath());
  QVERIFY(lock.open(QIODevice::WriteOnly | QIODevice::Truncate));
  lock.write("1");
  lock.close();

  QTimer::singleShot(100, []() {
    for (QWidget* widget : QApplication::topLevelWidgets()) {
      auto* dialog = dynamic_cast<QDialog*>(widget);
      if (dialog == nullptr || !dialog->isVisible()) continue;
      for (QAbstractButton* button : dialog->findChildren<QAbstractButton*>()) {
        if (button->text() == QLatin1String("Quit without changes")) button->click();
      }
      return;
    }
  });
  ui::MainWindow window;
  QVERIFY(window.startupAborted());
  QCOMPARE(core::storage::currentProfilePath(), path);
}

void UiTest::arrowKeysFoldAndExpandFolders() {
  QTemporaryDir dir;
  const QString script = dir.path() + QStringLiteral("/rsync");
  QFile file(script);
  QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
  file.write("#!/bin/sh\n"
             "printf '%s\\n' "
             "'>f+++++++++|qt-rsync|6|qt-rsync||qt-rsync|docs/a.txt' "
             "'>f+++++++++|qt-rsync|6|qt-rsync||qt-rsync|docs/b.txt'\n");
  file.close();
  file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                      QFileDevice::ExeOwner);
  const QByteArray oldPath = qgetenv("PATH");
  qputenv("PATH", (dir.path() + ':' + QString::fromLocal8Bit(oldPath)).toLocal8Bit());

  ui::MainWindow window;
  const auto edits = QList<QLineEdit*>{window.findChild<QLineEdit*>("source-edit"),
                                       window.findChild<QLineEdit*>("destination-edit")};
  edits.at(0)->setText(gSrc);
  edits.at(1)->setText(gDst);
  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->text() == QLatin1String("Compare")) button->click();
  }
  auto* status = window.findChild<QLineEdit*>("status-label");
  QTRY_VERIFY_WITH_TIMEOUT(status->text().startsWith(QStringLiteral("Comparison complete")), 5000);
  const auto tables = comparisonPanes(window);
  auto* table = tables.at(0);
  const int before = table->model()->rowCount();

  int docsRow = -1;
  for (int row = 0; row < before; ++row) {
    if (table->model()->data(table->model()->index(row, 0), Qt::UserRole).toString() ==
        QLatin1String("docs")) {
      docsRow = row;
      break;
    }
  }
  QVERIFY(docsRow >= 0);
  table->setCurrentIndex(table->model()->index(docsRow, 0));
  QKeyEvent left(QEvent::KeyPress, Qt::Key_Left, Qt::KeyboardModifier::NoModifier);
  QApplication::sendEvent(table, &left);
  QVERIFY(table->model()->rowCount() < before);
  QKeyEvent right(QEvent::KeyPress, Qt::Key_Right, Qt::KeyboardModifier::NoModifier);
  QApplication::sendEvent(table, &right);
  QCOMPARE(table->model()->rowCount(), before);
  qputenv("PATH", oldPath);
}

void UiTest::sshProfileKeepsItsEndpointKind() {
  QTemporaryDir dir;
  qputenv("XDG_CONFIG_HOME", dir.path().toUtf8());
  qputenv("XDG_STATE_HOME", dir.path().toUtf8());
  core::SyncProfile profile;
  profile.name = QStringLiteral("example");
  profile.source.kind = core::EndpointKind::Ssh;
  profile.source.host = QStringLiteral("example.test");
  profile.source.path = QStringLiteral("/home/user/Develop/src");
  profile.destination.path = QStringLiteral("/home/alice/Develop/src-example/");
  const QString path = core::paths::profilesDirectory() + QStringLiteral("/example.json");
  core::storage::saveProfile(path, profile);
  core::storage::setCurrentProfilePath(path);

  ui::MainWindow window;
  app::StartupOptions emptyOptions;
  window.applyStartupOptions(emptyOptions);
  const auto edits = QList<QLineEdit*>{window.findChild<QLineEdit*>("source-edit"),
                                       window.findChild<QLineEdit*>("destination-edit")};
  QCOMPARE(edits.at(0)->text(),
           QStringLiteral("example.test:/home/user/Develop/src"));
  QCOMPARE(edits.at(1)->text(),
           QStringLiteral("/home/alice/Develop/src-example/"));
}

void UiTest::cancelStopsARunningCompare() {
  QTemporaryDir dir;
  const QString script = dir.path() + QStringLiteral("/rsync");
  QFile file(script);
  QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
  file.write("#!/bin/sh\nsleep 10\n"
             "printf '%s\\n' '>f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|a.txt'\n");
  file.close();
  file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                      QFileDevice::ExeOwner);
  const QByteArray oldPath = qgetenv("PATH");
  qputenv("PATH", (dir.path() + ':' + QString::fromLocal8Bit(oldPath)).toLocal8Bit());

  ui::MainWindow window;
  const auto edits = QList<QLineEdit*>{window.findChild<QLineEdit*>("source-edit"),
                                       window.findChild<QLineEdit*>("destination-edit")};
  edits.at(0)->setText(gSrc);
  edits.at(1)->setText(gDst);
  QAbstractButton* compare = nullptr;
  QAbstractButton* cancel = nullptr;
  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->text() == QLatin1String("Compare")) compare = button;
    if (button->text() == QLatin1String("Cancel")) cancel = button;
  }
  QVERIFY(compare && cancel);
  compare->click();
  QVERIFY(cancel->isEnabled());
  cancel->click();
  auto* status = window.findChild<QLineEdit*>("status-label");
  QTRY_VERIFY_WITH_TIMEOUT(status->text().contains(QStringLiteral("cancel")), 5000);
  QVERIFY(compare->isEnabled());
  QVERIFY(!cancel->isEnabled());
  qputenv("PATH", oldPath);
}

void UiTest::deleteDecisionAppearsInSyncRules() {
  QTemporaryDir dir;
  const QString script = dir.path() + QStringLiteral("/rsync");
  QFile file(script);
  QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
  file.write("#!/bin/sh\n"
             "printf '%s\\n' '.f.........|qt-rsync|5|qt-rsync||qt-rsync|.parentlock'\n");
  file.close();
  file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                      QFileDevice::ExeOwner);
  const QByteArray oldPath = qgetenv("PATH");
  qputenv("PATH", (dir.path() + ':' + QString::fromLocal8Bit(oldPath)).toLocal8Bit());

  ui::MainWindow window;
  const auto edits = QList<QLineEdit*>{window.findChild<QLineEdit*>("source-edit"),
                                       window.findChild<QLineEdit*>("destination-edit")};
  edits.at(0)->setText(gSrc);
  edits.at(1)->setText(gDst);
  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->text() == QLatin1String("Compare")) button->click();
  }
  auto* status = window.findChild<QLineEdit*>("status-label");
  QTRY_VERIFY_WITH_TIMEOUT(status->text().startsWith(QStringLiteral("Comparison complete")), 5000);

  auto* comparison = window.findChild<ui::ComparisonView*>();
  comparison->markDelete(QStringLiteral(".parentlock"));
  QCOMPARE(comparison->decisions().explicitDecision(QStringLiteral(".parentlock")),
           core::Decision::Delete);

  QAbstractButton* sync = nullptr;
  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->text() == QLatin1String("Synchronize")) sync = button;
  }
  QVERIFY(sync != nullptr);
  QTimer::singleShot(100, []() {
    for (QWidget* widget : QApplication::topLevelWidgets()) {
      auto* dialog = dynamic_cast<QDialog*>(widget);
      if (dialog == nullptr ||
          !dialog->windowTitle().contains(QStringLiteral("synchronization"))) {
        continue;
      }
      QString rules;
      for (QPlainTextEdit* text : dialog->findChildren<QPlainTextEdit*>()) {
        if (text->toPlainText().contains(QStringLiteral("-s /"))) {
          rules = text->toPlainText();
        }
      }
      QVERIFY(rules.contains(QStringLiteral("-s /.parentlock")));
      for (QAbstractButton* button : dialog->findChildren<QAbstractButton*>()) {
        if (button->text() == QLatin1String("Cancel")) button->click();
      }
      return;
    }
  });
  sync->click();
  QVERIFY(!status->text().contains(QStringLiteral("Synchronizing")));
  qputenv("PATH", oldPath);
}

void UiTest::mirrorModeTreatsDestinationOnlyAsDeletion() {
  QTemporaryDir dir;
  const QString script = dir.path() + QStringLiteral("/rsync");
  QFile file(script);
  QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
  file.write("#!/bin/sh\n"
             "printf '%s\\n' '*deleting|qt-rsync|5|qt-rsync||qt-rsync|old.txt'\n");
  file.close();
  file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                      QFileDevice::ExeOwner);
  const QByteArray oldPath = qgetenv("PATH");
  qputenv("PATH", (dir.path() + ':' + QString::fromLocal8Bit(oldPath)).toLocal8Bit());

  ui::MainWindow window;
  app::StartupOptions options;
  options.mode = QStringLiteral("mirror");
  window.applyStartupOptions(options);
  const auto edits = QList<QLineEdit*>{window.findChild<QLineEdit*>("source-edit"),
                                       window.findChild<QLineEdit*>("destination-edit")};
  edits.at(0)->setText(gSrc);
  edits.at(1)->setText(gDst);
  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->text() == QLatin1String("Compare")) button->click();
  }
  auto* status = window.findChild<QLineEdit*>("status-label");
  QTRY_VERIFY_WITH_TIMEOUT(status->text().startsWith(QStringLiteral("Comparison complete")), 5000);
  auto* comparison = window.findChild<ui::ComparisonView*>();
  auto it = comparison->store().path_to_id.find("old.txt");
  QVERIFY(it != comparison->store().path_to_id.end());
  QCOMPARE(comparison->store().actions.at(it->second), 3);  // model::Delete
  qputenv("PATH", oldPath);
}

void UiTest::realMirrorSyncDeletesDestinationOnlyFiles() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString source = dir.path() + QStringLiteral("/src");
  const QString destination = dir.path() + QStringLiteral("/dst");
  QDir().mkpath(source);
  QDir().mkpath(destination);
  QFile file(source + QStringLiteral("/a.txt"));
  QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
  file.write("new content with a different length\n");
  file.close();
  QFile file2(destination + QStringLiteral("/a.txt"));
  QVERIFY(file2.open(QIODevice::WriteOnly | QIODevice::Text));
  file2.write("old content\n");
  file2.close();
  QFile file3(destination + QStringLiteral("/old.txt"));
  QVERIFY(file3.open(QIODevice::WriteOnly | QIODevice::Text));
  file3.write("stale\n");
  file3.close();

  ui::MainWindow window;
  app::StartupOptions options;
  options.mode = QStringLiteral("mirror");
  window.applyStartupOptions(options);
  const auto edits = QList<QLineEdit*>{window.findChild<QLineEdit*>("source-edit"),
                                       window.findChild<QLineEdit*>("destination-edit")};
  edits.at(0)->setText(source);
  edits.at(1)->setText(destination);
  QAbstractButton* compare = nullptr;
  QAbstractButton* sync = nullptr;
  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->text() == QLatin1String("Compare")) compare = button;
    if (button->text() == QLatin1String("Synchronize")) sync = button;
  }
  QVERIFY(compare && sync);
  compare->click();
  auto* status = window.findChild<QLineEdit*>("status-label");
  QTRY_VERIFY_WITH_TIMEOUT(status->text().startsWith(QStringLiteral("Comparison complete")), 15000);

  QTimer::singleShot(200, []() {
    for (QWidget* widget : QApplication::topLevelWidgets()) {
      auto* dialog = dynamic_cast<QDialog*>(widget);
      if (dialog == nullptr ||
          !dialog->windowTitle().contains(QStringLiteral("synchronization"))) {
        continue;
      }
      for (QCheckBox* box : dialog->findChildren<QCheckBox*>()) {
        if (box->text().contains(QStringLiteral("Compare again"))) box->setChecked(false);
      }
      for (QAbstractButton* button : dialog->findChildren<QAbstractButton*>()) {
        if (button->text().contains(QStringLiteral("Synchronize"))) {
          button->click();
        }
      }
      return;
    }
  });
  sync->click();
  QTRY_VERIFY_WITH_TIMEOUT(
      status->text().contains(QStringLiteral("Synchronization complete")), 15000);

  QFile updated(destination + QStringLiteral("/a.txt"));
  QVERIFY(updated.open(QIODevice::ReadOnly | QIODevice::Text));
  QCOMPARE(updated.readAll().trimmed(),
           QByteArray("new content with a different length"));
  QVERIFY(!QFile::exists(destination + QStringLiteral("/old.txt")));
  QVERIFY(status->text().contains(QStringLiteral("click Compare to refresh")));
}

void UiTest::failedSyncExplainsAndMarksStale() {
  // A sync that fails part way may already have written files: the reason
  // (exit status and stderr) is shown and the comparison becomes stale.
  QTemporaryDir dir;
  QFile file(dir.path() + QStringLiteral("/rsync"));
  QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
  file.write("#!/bin/sh\n"
             "case \"$*\" in\n"
             "  *--list-only*) exit 0 ;;\n"
             "  *--dry-run*) printf '%s\\n' "
             "'>f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|a.txt'; exit 0 ;;\n"
             "esac\n"
             "echo 'rsync: send_files failed to open \"a.txt\": Permission denied (13)' >&2\n"
             "exit 23\n");
  file.close();
  QVERIFY(file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                              QFileDevice::ExeOwner));
  const QByteArray oldPath = qgetenv("PATH");
  qputenv("PATH", (dir.path() + ':' + QString::fromLocal8Bit(oldPath)).toLocal8Bit());
  ui::MainWindow window;
  window.show();
  QTest::qWait(10);
  window.findChild<QLineEdit*>("source-edit")->setText(gSrc);
  window.findChild<QLineEdit*>("destination-edit")->setText(gDst);
  QAbstractButton* compare = nullptr;
  QAbstractButton* sync = nullptr;
  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->text() == QLatin1String("Compare")) compare = button;
    if (button->text() == QLatin1String("Synchronize")) sync = button;
  }
  QVERIFY(compare && sync);
  compare->click();
  auto* status = window.findChild<QLineEdit*>("status-label");
  QTRY_VERIFY_WITH_TIMEOUT(
      status->text().startsWith(QStringLiteral("Comparison complete")), 5000);
  QVERIFY(sync->isEnabled());
  QTimer::singleShot(200, []() {
    for (QWidget* widget : QApplication::topLevelWidgets()) {
      auto* dialog = dynamic_cast<QDialog*>(widget);
      if (dialog == nullptr ||
          !dialog->windowTitle().contains(QStringLiteral("synchronization"))) {
        continue;
      }
      for (QCheckBox* box : dialog->findChildren<QCheckBox*>()) {
        if (box->text().contains(QStringLiteral("Compare again"))) box->setChecked(false);
      }
      for (QAbstractButton* button : dialog->findChildren<QAbstractButton*>()) {
        if (button->text().contains(QStringLiteral("Synchronize"))) button->click();
      }
      return;
    }
  });
  sync->click();
  QTRY_VERIFY_WITH_TIMEOUT(
      status->text().startsWith(QStringLiteral("Synchronization failed")), 5000);
  QVERIFY2(status->text().contains(QStringLiteral("partial transfer")),
           qPrintable(status->text()));
  QVERIFY2(status->text().contains(QStringLiteral("Permission denied")),
           qPrintable(status->text()));
  QVERIFY(!sync->isEnabled());
  // After a failed synchronization the docked live-output viewer must still
  // take focus and answer Esc by returning to the comparison.
  ui::RsyncOutputWindow* viewer = nullptr;
  for (ui::RsyncOutputWindow* candidate :
       window.findChildren<ui::RsyncOutputWindow*>()) {
    if (candidate->isEmbedded()) viewer = candidate;
  }
  QVERIFY(viewer != nullptr && viewer->isVisible());
  auto* view = viewer->findChild<QPlainTextEdit*>(
      QStringLiteral("rsync-output-view"));
  QVERIFY(view != nullptr);
  QCOMPARE(QApplication::focusWidget(), view);
  // Raw logging is off in this fresh config, so closing the only copy asks
  // for confirmation; Esc must bring that prompt up and close on Discard.
  QTimer::singleShot(50, []() {
    for (QWidget* widget : QApplication::topLevelWidgets()) {
      auto* box = qobject_cast<QMessageBox*>(widget);
      if (box == nullptr || !box->isVisible()) continue;
      for (QAbstractButton* button : box->buttons()) {
        if (button->text().remove(QLatin1Char('&')) ==
            QStringLiteral("Discard")) {
          button->click();
          return;
        }
      }
    }
  });
  QTest::keyClick(view, Qt::Key_Escape);
  QTRY_VERIFY_WITH_TIMEOUT(!viewer->isVisible(), 3000);
  qputenv("PATH", oldPath);
}

void UiTest::cancelledListingDoesNotSwallowNextCompare() {
  // Cancelling the unchanged-items listing must not leave a pending cancel
  // that makes the next comparison report "cancelled".
  QTemporaryDir dir;
  QFile file(dir.path() + QStringLiteral("/rsync"));
  QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
  file.write("#!/bin/sh\n"
             "case \"$*\" in\n"
             "  *--dry-run*) printf '%s\\n' "
             "'>f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|a.txt'; exit 0 ;;\n"
             "  *--list-only*/src/*) exec sleep 10 ;;\n"
             "  *--list-only*) exit 0 ;;\n"
             "esac\n");
  file.close();
  QVERIFY(file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                              QFileDevice::ExeOwner));
  const QByteArray oldPath = qgetenv("PATH");
  qputenv("PATH", (dir.path() + ':' + QString::fromLocal8Bit(oldPath)).toLocal8Bit());
  ui::MainWindow window;
  window.findChild<QLineEdit*>("source-edit")->setText(gSrc);
  window.findChild<QLineEdit*>("destination-edit")->setText(gDst);
  QAbstractButton* compare = nullptr;
  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->text() == QLatin1String("Compare")) compare = button;
  }
  QVERIFY(compare != nullptr);
  compare->click();
  auto* status = window.findChild<QLineEdit*>("status-label");
  QTRY_VERIFY_WITH_TIMEOUT(
      status->text().startsWith(QStringLiteral("Comparison complete")), 5000);
  // Ask for unchanged items: this lists the source, which hangs here.
  QMetaObject::invokeMethod(&window, "startInventory");
  QTest::qWait(100);
  QMetaObject::invokeMethod(&window, "cancelOperation");
  QTest::qWait(500);
  compare->click();
  QTRY_VERIFY_WITH_TIMEOUT(
      status->text().startsWith(QStringLiteral("Comparison complete")) ||
          status->text().contains(QStringLiteral("Comparison cancelled")),
      5000);
  QVERIFY2(status->text().startsWith(QStringLiteral("Comparison complete")),
           qPrintable(status->text()));
  qputenv("PATH", oldPath);
}

void UiTest::preserveToggleDecidesWhatACompareKeeps() {
  QTemporaryDir dir;
  // The Preserve button persists its state; keep it out of the real config.
  const QByteArray oldConfig = qgetenv("XDG_CONFIG_HOME");
  qputenv("XDG_CONFIG_HOME", (dir.path() + QStringLiteral("/config")).toUtf8());
  QFile file(dir.path() + QStringLiteral("/rsync"));
  QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
  file.write("#!/bin/sh\n"
             "case \"$*\" in\n"
             "  *--list-only*) exit 0 ;;\n"
             "esac\n"
             "printf '%s\\n' "
             "'>f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|a.txt' "
             "'>f+++++++++|qt-rsync|2|qt-rsync||qt-rsync|b.txt'\n");
  file.close();
  QVERIFY(file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                              QFileDevice::ExeOwner));
  const QByteArray oldPath = qgetenv("PATH");
  qputenv("PATH", (dir.path() + ':' + QString::fromLocal8Bit(oldPath)).toLocal8Bit());
  ui::MainWindow window;
  window.findChild<QLineEdit*>("source-edit")->setText(gSrc);
  window.findChild<QLineEdit*>("destination-edit")->setText(gDst);
  QAbstractButton* compare = nullptr;
  QAbstractButton* preserve = nullptr;
  QAbstractButton* undo = nullptr;
  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->text() == QLatin1String("Compare")) compare = button;
    if (button->text() == QLatin1String("Preserve")) preserve = button;
    if (button->text() == QLatin1String("Undo")) undo = button;
  }
  QVERIFY(compare && preserve && undo);
  if (!preserve->isChecked()) preserve->click();
  // Two marks, never a pressed-in look: the green check while on, the blue
  // badge once decisions were carried into the comparison.
  QVERIFY(hasCheckMark(preserve));
  QVERIFY(!badgeColour(preserve).isValid());
  {
    // setChecked() does not emit clicked(), so the icon stays the same and
    // only the checked state differs between the two renderings.
    const QImage on = preserve->grab().toImage();
    preserve->setChecked(false);
    const QImage off = preserve->grab().toImage();
    preserve->setChecked(true);
    QCOMPARE(on, off);
  }
  auto* status = window.findChild<QLineEdit*>("status-label");
  const auto runCompare = [&]() {
    compare->click();
    QTRY_VERIFY_WITH_TIMEOUT(
        status->text().startsWith(QStringLiteral("Comparison complete")), 5000);
  };
  runCompare();
  QVERIFY(!badgeColour(preserve).isValid());  // nothing to keep yet
  auto* comparison = window.findChild<ui::ComparisonView*>();
  comparison->markDelete(QStringLiteral("a.txt"));
  comparison->applyDecision(QStringLiteral("b.txt"),
                            static_cast<int>(core::Decision::Exclude));
  QVERIFY(undo->isEnabled());
  QCheckBox* excluded = nullptr;
  for (QCheckBox* box : window.findChildren<QCheckBox*>()) {
    if (box->accessibleName() == QLatin1String("Show excluded items")) excluded = box;
  }
  QVERIFY(excluded != nullptr);

  // Preserve on: both decisions survive, the excluded count is not reset,
  // and so do their undo steps.
  runCompare();
  QCOMPARE(comparison->decisions().explicitDecision(QStringLiteral("a.txt")),
           core::Decision::Delete);
  QCOMPARE(comparison->decisions().explicitDecision(QStringLiteral("b.txt")),
           core::Decision::Exclude);
  QCOMPARE(excluded->text(), QStringLiteral("1"));
  QVERIFY(undo->isEnabled());
  QVERIFY(hasCheckMark(preserve));
  QCOMPARE(badgeColour(preserve), QColor(QStringLiteral("#0891B2")));
  // The view shows the preserved decisions: the excluded row is hidden and
  // the delete request is marked, exactly as the plan will treat them.
  {
    const model::DataStore& store = comparison->store();
    const int b = store.path_to_id.at("b.txt");
    const int a = store.path_to_id.at("a.txt");
    QCOMPARE(store.decisions[b], static_cast<int>(model::Exclude));
    QCOMPARE(store.decisions[a], static_cast<int>(model::DeleteRequest));
    QCOMPARE(store.row_of_id[b], -1);
  }

  // Preserve off: the delete request is dropped, the unchanged exclude stays.
  preserve->click();
  QVERIFY(!preserve->isChecked());
  // Off, but the current comparison still holds the preserved decisions.
  QVERIFY(!hasCheckMark(preserve));
  QCOMPARE(badgeColour(preserve), QColor(QStringLiteral("#0891B2")));
  runCompare();
  // The b.txt exclude survives even with Preserve off (unchanged item), so
  // the badge reflects decisions only when Preserve carried them.
  QVERIFY(!hasCheckMark(preserve));
  QVERIFY(!badgeColour(preserve).isValid());
  QCOMPARE(comparison->decisions().explicitDecision(QStringLiteral("a.txt")),
           core::Decision::Inherit);
  QCOMPARE(comparison->decisions().explicitDecision(QStringLiteral("b.txt")),
           core::Decision::Exclude);
  qputenv("PATH", oldPath);
  qputenv("XDG_CONFIG_HOME", oldConfig);
}

void UiTest::syncWithNothingSelectedDoesNotRun() {
  // Excluding everything leaves Sync enabled until the plan is rebuilt;
  // pressing it then must not open the confirmation or run rsync.
  QTemporaryDir dir;
  QFile file(dir.path() + QStringLiteral("/rsync"));
  QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
  file.write("#!/bin/sh\n"
             "case \"$*\" in\n"
             "  *--list-only*) exit 0 ;;\n"
             "  *--dry-run*) printf '%s\\n' "
             "'>f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|a.txt'; exit 0 ;;\n"
             "esac\n"
             "touch '" + dir.path().toUtf8() + "/synced'\n");
  file.close();
  QVERIFY(file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                              QFileDevice::ExeOwner));
  const QByteArray oldPath = qgetenv("PATH");
  qputenv("PATH", (dir.path() + ':' + QString::fromLocal8Bit(oldPath)).toLocal8Bit());
  ui::MainWindow window;
  window.findChild<QLineEdit*>("source-edit")->setText(gSrc);
  window.findChild<QLineEdit*>("destination-edit")->setText(gDst);
  QAbstractButton* compare = nullptr;
  QAbstractButton* sync = nullptr;
  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->text() == QLatin1String("Compare")) compare = button;
    if (button->text() == QLatin1String("Synchronize")) sync = button;
  }
  compare->click();
  auto* status = window.findChild<QLineEdit*>("status-label");
  QTRY_VERIFY_WITH_TIMEOUT(
      status->text().startsWith(QStringLiteral("Comparison complete")), 5000);
  window.findChild<ui::ComparisonView*>()->applyDecision(
      QStringLiteral("a.txt"), static_cast<int>(core::Decision::Exclude));
  bool dialogShown = false;
  QTimer::singleShot(200, [&dialogShown]() {
    for (QWidget* widget : QApplication::topLevelWidgets()) {
      auto* dialog = dynamic_cast<QDialog*>(widget);
      if (dialog != nullptr && dialog->isVisible()) {
        dialogShown = true;
        dialog->reject();
      }
    }
  });
  QVERIFY(sync->isEnabled());
  sync->click();
  QTest::qWait(400);
  QVERIFY(!dialogShown);
  QVERIFY2(status->text().startsWith(QStringLiteral("Nothing to synchronize")),
           qPrintable(status->text()));
  QVERIFY(!QFile::exists(dir.path() + QStringLiteral("/synced")));
  qputenv("PATH", oldPath);
}

void UiTest::journalKeepsCommandsTimingsAndSummaries() {
  // Every rsync run journals its command, start and elapsed time; progress
  // stays in the status bar; itemized records (even one named "error") go
  // only to the rsync log, which is written when raw logging is on.
  QTemporaryDir dir;
  EnvGuard configEnv("XDG_CONFIG_HOME");
  EnvGuard cacheEnv("XDG_CACHE_HOME");
  EnvGuard stateEnv("XDG_STATE_HOME");
  qputenv("XDG_CONFIG_HOME", (dir.path() + QStringLiteral("/config")).toUtf8());
  qputenv("XDG_CACHE_HOME", (dir.path() + QStringLiteral("/cache")).toUtf8());
  qputenv("XDG_STATE_HOME", (dir.path() + QStringLiteral("/state")).toUtf8());
  QDir().mkpath(dir.path() + QStringLiteral("/config/qt-rsync"));
  {
    QFile settings(dir.path() + QStringLiteral("/config/qt-rsync/settingsrc"));
    QVERIFY(settings.open(QIODevice::WriteOnly));
    // The rsync check (a second dry run) is opt-in, as in qpy.
    settings.write("[logging]\nrsync_output=true\nenabled=true\n"
                   "[verification]\nenabled=true\nrsync=true\n");
  }
  QFile file(dir.path() + QStringLiteral("/rsync"));
  QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
  file.write("#!/bin/sh\n"
             "case \"$*\" in\n"
             "  *--list-only*) printf '%s\\n' "
             "'-rw-r--r--          7 2026/11/20 10:00:00 build/old.txt' ;;\n"
             "  *--dry-run*) printf '%s\\n' "
             "'>f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|build/error.log' "
             "'>f+++++++++|qt-rsync|2|qt-rsync||qt-rsync|build/a.txt' ;;\n"
             "esac\n");
  file.close();
  QVERIFY(file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                              QFileDevice::ExeOwner));
  const QByteArray oldPath = qgetenv("PATH");
  qputenv("PATH", (dir.path() + ':' + QString::fromLocal8Bit(oldPath)).toLocal8Bit());
  ui::MainWindow window;
  // The raw log name is derived from the profile, not from a CLI override.
  core::SyncProfile profile;
  profile.name = QStringLiteral("bench");
  const QString profilePath =
      core::paths::profilesDirectory() + QStringLiteral("/bench.json");
  core::storage::saveProfile(profilePath, profile);
  QMetaObject::invokeMethod(&window, "loadProfileFile", Q_ARG(QString, profilePath));
  window.findChild<QLineEdit*>("source-edit")->setText(gSrc);
  window.findChild<QLineEdit*>("destination-edit")->setText(gDst);
  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->text() == QLatin1String("Compare")) button->click();
  }
  auto* status = window.findChild<QLineEdit*>("status-label");
  QTRY_VERIFY_WITH_TIMEOUT(
      status->text().startsWith(QStringLiteral("Comparison complete")), 5000);
  QMetaObject::invokeMethod(&window, "verifyPlan");
  QTRY_VERIFY_WITH_TIMEOUT(
      status->text() == QStringLiteral("Selected decisions verified."), 5000);
  QPlainTextEdit* journal = nullptr;
  for (QPlainTextEdit* edit : window.findChildren<QPlainTextEdit*>()) {
    if (edit->objectName() != QStringLiteral("command-preview-label")) journal = edit;
  }
  QVERIFY(journal != nullptr);
  const QString text = journal->toPlainText();
  for (const char* expected : {"rsync dry run finished in", "rsync destination listing finished in",
                               "rsync verification finished in", "Destination metadata: 1 object(s)",
                               "rsync record(s) written to"}) {
    QVERIFY2(text.contains(QLatin1String(expected)), expected);
  }
  QVERIFY2(!text.contains(QStringLiteral("item(s) found")), qPrintable(text));
  QVERIFY2(!text.contains(QStringLiteral("error.log")), qPrintable(text));
  QVERIFY2(!text.contains(QStringLiteral("Comparison completed")), qPrintable(text));
  const QString rawPath =
      dir.path() + QStringLiteral("/cache/qt-rsync/bench-rsync.log");
  QFile raw(rawPath);
  QVERIFY2(raw.open(QIODevice::ReadOnly), qPrintable(rawPath));
  const QByteArray rawText = raw.readAll();
  QVERIFY(rawText.contains("build/error.log"));
  QVERIFY(rawText.contains("build/old.txt"));
  // One start/finish marker pair per run; the records themselves are
  // unprefixed.
  for (const char* token :
       {"dry-run", "verification", "destination-metadata"}) {
    QVERIFY2(rawText.contains(QByteArrayLiteral("[qt-rsync:") + token +
                              ":start]"),
             token);
    QVERIFY2(rawText.contains(QByteArrayLiteral("[qt-rsync:") + token +
                              ":finish]"),
             token);
  }
  QVERIFY(!rawText.contains(" [dry run] "));
  QVERIFY(QRegularExpression(
              QStringLiteral("\\[qt-rsync:dry-run:start\\] \\d{4}-"))
              .match(QString::fromUtf8(rawText))
              .hasMatch());
  QVERIFY(QRegularExpression(
              QStringLiteral("\\[qt-rsync:dry-run:finish\\] \\d{4}-"
                             "\\d{2}-\\d{2}T\\d{2}:\\d{2}:\\d{2}\\.\\d{3}"
                             "(?:Z|[+-]\\d{2}:?\\d{2})? "
                             "\\[finished in \\d+\\.\\d{2}s\\]"))
              .match(QString::fromUtf8(rawText))
              .hasMatch());
  QVERIFY(rawText.contains("\n\n[qt-rsync:verification:start]"));
  // Raw rsync logging requires the session journal to be enabled too.
  QVERIFY(QFile::exists(dir.path() +
                        QStringLiteral("/cache/qt-rsync/bench-journal.log")));
  qputenv("PATH", oldPath);
}

void UiTest::inventoryToggleGathersUnchangedAfterCompare() {
  QTemporaryDir dir;
  const QByteArray oldConfig = qgetenv("XDG_CONFIG_HOME");
  qputenv("XDG_CONFIG_HOME", (dir.path() + QStringLiteral("/config")).toUtf8());
  QFile file(dir.path() + QStringLiteral("/rsync"));
  QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
  file.write("#!/bin/sh\n"
             "case \"$*\" in\n"
             "  *--list-only*) printf '%s\\n' "
             "'-rw-r--r--          7 2026/11/20 10:00:00 same.txt' ;;\n"
             "  *--dry-run*) printf '%s\\n' "
             "'>f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|new.txt' ;;\n"
             "esac\n");
  file.close();
  QVERIFY(file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                              QFileDevice::ExeOwner));
  const QByteArray oldPath = qgetenv("PATH");
  qputenv("PATH", (dir.path() + ':' + QString::fromLocal8Bit(oldPath)).toLocal8Bit());
  ui::MainWindow window;
  window.findChild<QLineEdit*>("source-edit")->setText(gSrc);
  window.findChild<QLineEdit*>("destination-edit")->setText(gDst);
  QAbstractButton* compare = nullptr;
  QAbstractButton* inventory = nullptr;
  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->text() == QLatin1String("Compare")) compare = button;
    if (button->text() == QLatin1String("Inventory")) inventory = button;
  }
  QVERIFY(compare && inventory);
  if (inventory->isChecked()) inventory->click();
  QVERIFY(!hasCheckMark(inventory) && !badgeColour(inventory).isValid());
  inventory->click();
  QVERIFY(hasCheckMark(inventory) && !badgeColour(inventory).isValid());
  compare->click();
  auto* status = window.findChild<QLineEdit*>("status-label");
  QTRY_VERIFY_WITH_TIMEOUT(
      status->text().startsWith(QStringLiteral("Unchanged items: 1")), 5000);
  QVERIFY(hasCheckMark(inventory));
  QCOMPARE(badgeColour(inventory), QColor(QStringLiteral("#0891B2")));
  // Turning the toggle off keeps the badge: this comparison has its inventory.
  inventory->click();
  QVERIFY(!hasCheckMark(inventory));
  QCOMPARE(badgeColour(inventory), QColor(QStringLiteral("#0891B2")));
  const model::DataStore& store = window.findChild<ui::ComparisonView*>()->store();
  QVERIFY(store.path_to_id.count("same.txt") == 1);
  qputenv("PATH", oldPath);
  qputenv("XDG_CONFIG_HOME", oldConfig);
}

void UiTest::temporaryProfileCopyKeepsEveryOption() {
  // The profile is open in another instance; the user continues with a
  // temporary copy. The copy compares with every option of the original:
  // backup, method, inventory toggle and conflict policy are shown and used.
  QTemporaryDir dir;
  const QByteArray oldConfig = qgetenv("XDG_CONFIG_HOME");
  const QByteArray oldState = qgetenv("XDG_STATE_HOME");
  qputenv("XDG_CONFIG_HOME", (dir.path() + QStringLiteral("/config")).toUtf8());
  qputenv("XDG_STATE_HOME", (dir.path() + QStringLiteral("/state")).toUtf8());
  QDir().mkpath(core::paths::profilesDirectory());
  core::SyncProfile profile;
  profile.source = core::parseEndpoint(gSrc + QLatin1Char('/'));
  profile.destination = core::parseEndpoint(gDst + QLatin1Char('/'));
  profile.transfer.mode = core::SyncMode::Mirror;
  profile.backup.directory = QStringLiteral("/backups/nightly");
  profile.conflict = core::ConflictPolicy::Skip;
  profile.inventoryAfterCompare = true;
  const QString original = core::paths::profilesDirectory() + QStringLiteral("/nightly.json");
  core::storage::saveProfile(original, profile);
  core::storage::setCurrentProfilePath(original);
  // Another running instance holds the lock (a lock with this process's own
  // PID counts as stale and would be taken over).
  QProcess otherInstance;
  otherInstance.start(QStringLiteral("sleep"), {QStringLiteral("30")});
  QVERIFY(otherInstance.waitForStarted());
  {
    QFile lock(original + QStringLiteral(".lock"));
    QVERIFY(lock.open(QIODevice::WriteOnly));
    lock.write(QByteArray::number(otherInstance.processId()));
  }

  QFile file(dir.path() + QStringLiteral("/rsync"));
  QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
  file.write("#!/bin/sh\n"
             "case \"$*\" in\n"
             "  *--list-only*) exit 0 ;;\n"
             "esac\n"
             "printf '%s\\n' '>f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|a.txt'\n");
  file.close();
  QVERIFY(file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                              QFileDevice::ExeOwner));
  const QByteArray oldPath = qgetenv("PATH");
  qputenv("PATH", (dir.path() + ':' + QString::fromLocal8Bit(oldPath)).toLocal8Bit());

  QTimer::singleShot(100, []() {
    for (QWidget* widget : QApplication::topLevelWidgets()) {
      auto* dialog = qobject_cast<QDialog*>(widget);
      if (dialog == nullptr || dialog->windowTitle() != QLatin1String("Profile already open")) {
        continue;
      }
      for (QAbstractButton* button : dialog->findChildren<QAbstractButton*>()) {
        if (button->text() == QLatin1String("Use temporary profile")) button->click();
      }
    }
  });
  ui::MainWindow window;
  window.applyStartupOptions(app::StartupOptions{});
  auto* mode = window.findChild<QComboBox*>();
  QVERIFY(mode != nullptr);
  QCOMPARE(mode->currentText(), QStringLiteral("Mirror"));
  QAbstractButton* compare = nullptr;
  QAbstractButton* inventory = nullptr;
  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->text() == QLatin1String("Compare")) compare = button;
    if (button->text() == QLatin1String("Inventory")) inventory = button;
  }
  QVERIFY(compare && inventory);
  QVERIFY(inventory->isChecked());
  QCOMPARE(window.findChild<QLineEdit*>("source-edit")->text(), gSrc + QLatin1Char('/'));
  compare->click();
  auto* status = window.findChild<QLineEdit*>("status-label");
  QTRY_VERIFY_WITH_TIMEOUT(status->text().startsWith(QStringLiteral("Unchanged items")) ||
                               status->text().startsWith(QStringLiteral("Comparison complete")),
                           5000);
  QPlainTextEdit* journal = nullptr;
  for (QPlainTextEdit* edit : window.findChildren<QPlainTextEdit*>()) {
    if (edit->objectName() != QStringLiteral("command-preview-label")) journal = edit;
  }
  const QString text = journal->toPlainText();
  QVERIFY2(text.contains(QStringLiteral("--backup-dir=")), qPrintable(text));
  QVERIFY2(text.contains(QStringLiteral("--delete-during")), qPrintable(text));
  QVERIFY2(text.contains(QStringLiteral("backup on")), qPrintable(text));
  // The copy on disk is identical to the original.
  const core::SyncProfile copy = core::storage::loadProfile(
      core::paths::profilesDirectory() + QStringLiteral("/nightly~tmp.json"));
  QCOMPARE(copy.fingerprint(), core::storage::loadProfile(original).fingerprint());
  QCOMPARE(copy.backup.directory, profile.backup.directory);
  QCOMPARE(copy.conflict, core::ConflictPolicy::Skip);
  otherInstance.kill();
  otherInstance.waitForFinished();
  qputenv("PATH", oldPath);
  qputenv("XDG_CONFIG_HOME", oldConfig);
  qputenv("XDG_STATE_HOME", oldState);
}

void UiTest::excludedFileIsNotTransferredByRealSync() {
  QTemporaryDir dir;
  const QString source = dir.path() + QStringLiteral("/src");
  const QString destination = dir.path() + QStringLiteral("/dst");
  QDir().mkpath(source);
  QDir().mkpath(destination);
  QFile a(source + QStringLiteral("/a.txt"));
  QVERIFY(a.open(QIODevice::WriteOnly | QIODevice::Text));
  a.write("new a content that is longer\n");
  a.close();
  QFile b(source + QStringLiteral("/b.txt"));
  QVERIFY(b.open(QIODevice::WriteOnly | QIODevice::Text));
  b.write("new b content that is longer\n");
  b.close();
  QFile oldA(destination + QStringLiteral("/a.txt"));
  QVERIFY(oldA.open(QIODevice::WriteOnly | QIODevice::Text));
  oldA.write("old a content\n");
  oldA.close();
  QFile oldB(destination + QStringLiteral("/b.txt"));
  QVERIFY(oldB.open(QIODevice::WriteOnly | QIODevice::Text));
  oldB.write("old b content\n");
  oldB.close();

  ui::MainWindow window;
  const auto edits = QList<QLineEdit*>{window.findChild<QLineEdit*>("source-edit"),
                                       window.findChild<QLineEdit*>("destination-edit")};
  edits.at(0)->setText(source);
  edits.at(1)->setText(destination);
  QAbstractButton* compare = nullptr;
  QAbstractButton* sync = nullptr;
  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->text() == QLatin1String("Compare")) compare = button;
    if (button->text() == QLatin1String("Synchronize")) sync = button;
  }
  QVERIFY(compare && sync);
  compare->click();
  auto* status = window.findChild<QLineEdit*>("status-label");
  QTRY_VERIFY_WITH_TIMEOUT(status->text().startsWith(QStringLiteral("Comparison complete")), 15000);

  auto* comparison = window.findChild<ui::ComparisonView*>();
  comparison->applyDecision(QStringLiteral("b.txt"),
                            static_cast<int>(core::Decision::Exclude));
  QTimer::singleShot(200, []() {
    for (QWidget* widget : QApplication::topLevelWidgets()) {
      auto* dialog = dynamic_cast<QDialog*>(widget);
      if (dialog == nullptr ||
          !dialog->windowTitle().contains(QStringLiteral("synchronization"))) continue;
      for (QCheckBox* box : dialog->findChildren<QCheckBox*>()) {
        if (box->text().contains(QStringLiteral("Compare again"))) box->setChecked(false);
      }
      for (QAbstractButton* button : dialog->findChildren<QAbstractButton*>()) {
        if (button->text().contains(QStringLiteral("Synchronize"))) {
          button->click();
        }
      }
      return;
    }
  });
  sync->click();
  QTRY_VERIFY_WITH_TIMEOUT(
      status->text().contains(QStringLiteral("Synchronization complete")), 15000);

  QFile updatedA(destination + QStringLiteral("/a.txt"));
  QVERIFY(updatedA.open(QIODevice::ReadOnly | QIODevice::Text));
  QCOMPARE(updatedA.readAll().trimmed(), QByteArray("new a content that is longer"));
  QFile unchanged(destination + QStringLiteral("/b.txt"));
  QVERIFY(unchanged.open(QIODevice::ReadOnly | QIODevice::Text));
  QCOMPARE(unchanged.readAll().trimmed(), QByteArray("old b content"));
}

void UiTest::excludedCheckboxShowsExcludedRows() {
  QTemporaryDir dir;
  const QString script = dir.path() + QStringLiteral("/rsync");
  QFile file(script);
  QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
  file.write("#!/bin/sh\n"
             "printf '%s\\n' "
             "'>f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|a.txt' "
             "'>f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|b.txt'\n");
  file.close();
  file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                      QFileDevice::ExeOwner);
  const QByteArray oldPath = qgetenv("PATH");
  qputenv("PATH", (dir.path() + ':' + QString::fromLocal8Bit(oldPath)).toLocal8Bit());

  ui::MainWindow window;
  const auto edits = QList<QLineEdit*>{window.findChild<QLineEdit*>("source-edit"),
                                       window.findChild<QLineEdit*>("destination-edit")};
  edits.at(0)->setText(gSrc);
  edits.at(1)->setText(gDst);
  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->text() == QLatin1String("Compare")) button->click();
  }
  auto* status = window.findChild<QLineEdit*>("status-label");
  QTRY_VERIFY_WITH_TIMEOUT(status->text().startsWith(QStringLiteral("Comparison complete")), 5000);

  const auto tables = comparisonPanes(window);
  const int before = tables.at(0)->model()->rowCount();
  auto* comparison = window.findChild<ui::ComparisonView*>();
  comparison->applyDecision(QStringLiteral("a.txt"),
                            static_cast<int>(core::Decision::Exclude));
  const int hidden = tables.at(0)->model()->rowCount();
  QVERIFY(hidden < before);

  auto* excludedBox = window.findChild<QCheckBox*>(QStringLiteral("excluded-checkbox"));
  QVERIFY(excludedBox != nullptr);
  excludedBox->setChecked(true);
  QVERIFY(tables.at(0)->model()->rowCount() > hidden);
  qputenv("PATH", oldPath);
}

void UiTest::unchangedOnlyShownWhenToggled() {
  ui::ComparisonView view;
  ui::ActionFilterBar bar;
  view.setFilterBar(&bar);
  QVector<core::Change> changes;
  core::Change changed;
  changed.path = QStringLiteral("new.txt");
  changed.action = core::Action::Create;
  changed.kind = core::Kind::File;
  changed.size = 4;
  core::Change unchanged;
  unchanged.path = QStringLiteral("same.txt");
  unchanged.action = core::Action::NoChange;
  unchanged.kind = core::Kind::File;
  unchanged.size = 4;
  changes << changed << unchanged;
  view.setChanges(changes);
  const auto tables = comparisonPanes(view);
  QCOMPARE(tables.size(), 3);
  const int changedRows = tables.at(0)->model()->rowCount();
  bar.toggleUnchanged();
  QVERIFY(tables.at(0)->model()->rowCount() > changedRows);
  bar.toggleUnchanged();
  QCOMPARE(tables.at(0)->model()->rowCount(), changedRows);
}

void UiTest::layoutModesRearrangeWidgets() {
  ui::MainWindow window;
  window.show();
  QTest::qWait(20);
  auto* overview = window.findChild<ui::OverviewPane*>();
  auto* comparison = window.findChild<ui::ComparisonView*>();
  QVERIFY(overview != nullptr);
  QVERIFY(comparison != nullptr);
  QWidget* splitterParent = comparison->parentWidget();
  while (splitterParent != nullptr &&
         qobject_cast<QSplitter*>(splitterParent) == nullptr) {
    splitterParent = splitterParent->parentWidget();
  }
  auto* mainSplitter = qobject_cast<QSplitter*>(splitterParent);
  QVERIFY(mainSplitter != nullptr);
  const auto action = [&window](const QString& text) -> QAction* {
    for (QAction* candidate : window.findChildren<QAction*>()) {
      if (candidate->text() == text ||
          candidate->text().startsWith(text + QLatin1Char('\t'))) {
        return candidate;
      }
    }
    return nullptr;
  };
  QAction* focus = action(QStringLiteral("Compare only"));
  QAction* wide = action(QStringLiteral("Compare with overview"));
  QAction* normal = action(QStringLiteral("Normal"));
  QVERIFY(focus && wide && normal);

  focus->trigger();
  QTest::qWait(10);
  QVERIFY(overview->isHidden());
  QCOMPARE(mainSplitter->orientation(), Qt::Vertical);

  wide->trigger();
  QTest::qWait(10);
  QVERIFY(!overview->isHidden());
  QCOMPARE(overview->parentWidget(), static_cast<QWidget*>(mainSplitter));
  QCOMPARE(mainSplitter->orientation(), Qt::Horizontal);

  normal->trigger();
  QTest::qWait(10);
  QVERIFY(!overview->isHidden());
  QCOMPARE(mainSplitter->orientation(), Qt::Vertical);
}

void UiTest::packagingResourcesArePresent() {
  const QString root = QStringLiteral(QT_RSYNC_SOURCE_DIR);
  QFile desktop(root + QStringLiteral("/resources/qt-rsync.desktop"));
  QVERIFY(desktop.open(QIODevice::ReadOnly | QIODevice::Text));
  const QString contents = QString::fromUtf8(desktop.readAll());
  QVERIFY(contents.contains(QStringLiteral("Name=qt-rsync")));
  QVERIFY(contents.contains(QStringLiteral("Exec=qt-rsync")));
  QVERIFY(contents.contains(QStringLiteral("Icon=qt-rsync")));
  QVERIFY(QFile::exists(root + QStringLiteral("/resources/qt-rsync.svg")));
  QVERIFY(!QIcon(QStringLiteral(":/qt-rsync.svg")).isNull());
}

void UiTest::decisionCheckboxStatesAreDistinct() {
  model::DataStore store;
  store.generate(2);
  store.decisions[0] = model::Inherit;
  store.decisions[1] = model::Exclude;
  model::TableModel model(&store, 1);
  ui::NativeDelegate delegate(&store, 1);
  QStyleOptionViewItem option;
  option.rect = QRect(0, 0, 92, 22);
  option.state = QStyle::State_Enabled;
  const auto sample = [&](int row) {
    QPixmap pixmap(92, 22);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    delegate.paint(&painter, option, model.index(row, 4));
    painter.end();
    return pixmap.toImage().pixelColor(28, 5);
  };
  const QColor checked = sample(0);
  const QColor unchecked = sample(1);
  QVERIFY(checked != unchecked);
  QVERIFY(checked.blue() > checked.red());
}

void UiTest::inventoryParserKeepsSizesAndTimes() {
  const QString listing =
      QStringLiteral(
          "-rw-r--r--  1,234 2026/11/24 10:00:00 a.txt\n"
          "drwxr-xr-x  4,096 2026/11/24 10:01:00 docs\n");
  const QVector<core::Change> changes = core::parseInventory(listing);
  QCOMPARE(changes.size(), 2);
  QCOMPARE(changes.at(0).path, QStringLiteral("a.txt"));
  QCOMPARE(changes.at(0).kind, core::Kind::File);
  QCOMPARE(changes.at(0).size.value_or(-1), 1234LL);
  QCOMPARE(changes.at(0).modifiedTime,
           QStringLiteral("2026/11/24-10:00:00"));
  QCOMPARE(changes.at(1).kind, core::Kind::Directory);
  QCOMPARE(changes.at(1).size.value_or(-1), 4096LL);
}

void UiTest::filterEditorValidatesAndListsRules() {
  ui::FilterEditorWidget editor;
  editor.setText(QStringLiteral(
      "# comment\n"
      "*.tmp\n"
      "+ keep.txt\n"
      "P cache/***\n"));
  QCOMPARE(editor.rules().size(), 3);
  QVERIFY(!editor.firstError().has_value());
  editor.setText(QStringLiteral("plain-name\n"));
  QCOMPARE(editor.rules().size(), 1);
  QCOMPARE(editor.rules().first().rule, QStringLiteral("- plain-name"));
  QVERIFY(!editor.firstError().has_value());
}

void UiTest::actionFiltersHideAndKeepAncestors() {
  ui::ComparisonView view;
  ui::ActionFilterBar bar;
  view.setFilterBar(&bar);
  QVector<core::Change> changes;
  core::Change created;
  created.path = QStringLiteral("docs/new.txt");
  created.action = core::Action::Create;
  core::Change updated;
  updated.path = QStringLiteral("old.txt");
  updated.action = core::Action::UpdateContent;
  changes << created << updated;
  view.setChanges(changes);
  const auto tables = comparisonPanes(view);
  QCOMPARE(tables.size(), 3);
  // Switch the other four action filters off.
  for (const QString& name : {QStringLiteral("update-checkbox"),
                              QStringLiteral("metadata-checkbox"),
                              QStringLiteral("delete-checkbox"),
                              QStringLiteral("keep-checkbox")}) {
    auto* check = bar.findChild<QCheckBox*>(name);
    if (check != nullptr) check->setChecked(false);
  }
  QSet<QString> names;
  for (int row = 0; row < tables.at(0)->model()->rowCount(); ++row) {
    names.insert(tables.at(0)->model()->index(row, 0).data().toString());
  }
  QVERIFY(names.contains(QStringLiteral("docs")));
  QVERIFY(names.contains(QStringLiteral("new.txt")));
  QVERIFY(!names.contains(QStringLiteral("old.txt")));
}

void UiTest::filterCheckboxesOnlyTakeKeyboardFocus() {
  ui::ActionFilterBar bar;
  const auto boxes = bar.findChildren<QCheckBox*>();
  QVERIFY(!boxes.isEmpty());
  for (QCheckBox* box : boxes) {
    QCOMPARE(box->focusPolicy(), Qt::TabFocus);
  }
}

void UiTest::actionFilterBarSeparatesEveryPair() {
  ui::ActionFilterBar bar;
  int separators = 0;
  for (QFrame* frame : bar.findChildren<QFrame*>()) {
    if (frame->frameShape() == QFrame::VLine) ++separators;
  }
  QCOMPARE(separators, 9);
  // The overview mode checkbox has a separator on its left, between it and
  // "Apply decisions to dirs".
  auto* layout = qobject_cast<QHBoxLayout*>(bar.layout());
  QVERIFY(layout != nullptr);
  const int mode = layout->indexOf(bar.findChild<QCheckBox*>(QStringLiteral("overview-sync-checkbox")));
  QVERIFY(mode > 0);
  auto* left = qobject_cast<QFrame*>(layout->itemAt(mode - 1)->widget());
  QVERIFY(left != nullptr && left->frameShape() == QFrame::VLine);
}

void UiTest::sortIndicatorsAndRowsAreLinked() {
  ui::ComparisonView view;
  ui::ActionFilterBar bar;
  view.setFilterBar(&bar);
  QVector<core::Change> changes;
  const auto add = [&changes](const QString& path, qlonglong size) {
    core::Change change;
    change.path = path;
    change.action = core::Action::Create;
    change.kind = core::Kind::File;
    change.size = size;
    changes.append(change);
  };
  add(QStringLiteral("small.txt"), 10);
  add(QStringLiteral("large.txt"), 1000);
  add(QStringLiteral("medium.txt"), 100);
  view.setChanges(changes);
  const auto tables = comparisonPanes(view);
  QCOMPARE(tables.size(), 3);
  QHeaderView* sourceHeader = tables.at(0)->horizontalHeader();
  QHeaderView* actionHeader = tables.at(1)->horizontalHeader();
  QHeaderView* destinationHeader = tables.at(2)->horizontalHeader();

  sourceHeader->setSortIndicator(2, Qt::DescendingOrder);
  QTest::qWait(1);
  QCOMPARE(sourceHeader->sortIndicatorSection(), 2);
  QCOMPARE(destinationHeader->sortIndicatorSection(), 7);
  QCOMPARE(actionHeader->sortIndicatorSection(), -1);
  QCOMPARE(sourceHeader->sortIndicatorOrder(), Qt::DescendingOrder);
  QCOMPARE(destinationHeader->sortIndicatorOrder(), Qt::DescendingOrder);

  int firstFileSize = -1;
  for (int id : view.store().visible) {
    if (id < static_cast<int>(view.store().is_dir.size()) &&
        view.store().is_dir[id]) {
      continue;
    }
    firstFileSize = static_cast<int>(view.store().sizes.at(id));
    break;
  }
  QCOMPARE(firstFileSize, 1000);

  destinationHeader->setSortIndicator(6, Qt::AscendingOrder);
  QTest::qWait(1);
  QCOMPARE(sourceHeader->sortIndicatorSection(), 1);
  QCOMPARE(destinationHeader->sortIndicatorSection(), 6);
  QCOMPARE(sourceHeader->sortIndicatorOrder(), Qt::AscendingOrder);

  // The decisions header shows the indicator too, while its own column
  // is the sorted one (and only then).
  QVERIFY(actionHeader->isSortIndicatorShown());
  actionHeader->setSortIndicator(4, Qt::DescendingOrder);
  QTest::qWait(1);
  QCOMPARE(actionHeader->sortIndicatorSection(), 4);
  QCOMPARE(actionHeader->sortIndicatorOrder(), Qt::DescendingOrder);
  QCOMPARE(sourceHeader->sortIndicatorSection(), -1);
  QCOMPARE(destinationHeader->sortIndicatorSection(), -1);
  QCOMPARE(view.store().sort_column, 4);
}

void UiTest::directoryFiltersApplyOnlyWhenEnabled() {
  ui::ComparisonView view;
  ui::ActionFilterBar bar;
  view.setFilterBar(&bar);
  QVector<core::Change> changes;
  core::Change metadataDir;
  metadataDir.path = QStringLiteral("empty");
  metadataDir.action = core::Action::UpdateMetadata;
  metadataDir.kind = core::Kind::Directory;
  core::Change docs;
  docs.path = QStringLiteral("docs");
  docs.action = core::Action::UpdateMetadata;
  docs.kind = core::Kind::Directory;
  core::Change child;
  child.path = QStringLiteral("docs/a.txt");
  child.action = core::Action::Create;
  child.kind = core::Kind::File;
  child.size = 1;
  changes << metadataDir << docs << child;
  view.setChanges(changes);
  const auto visible = [&view]() {
    QSet<QString> paths;
    for (int id : view.store().visible) {
      paths.insert(QString::fromStdString(view.store().paths[id]));
    }
    return paths;
  };
  // Turn the Metadata action filter off.
  auto* metadataBox = bar.findChild<QCheckBox*>(QStringLiteral("metadata-checkbox"));
  QVERIFY(metadataBox != nullptr);
  metadataBox->setChecked(false);
  QTest::qWait(1);
  // A directory with no visible children disappears even when the
  // directory toggle is off. docs stays as the ancestor of its create item.
  QVERIFY(!visible().contains(QStringLiteral("empty")));
  QVERIFY(visible().contains(QStringLiteral("docs")));
  const auto docsId = view.store().path_to_id.find("docs");
  QVERIFY(docsId != view.store().path_to_id.end());
  QVERIFY(view.store().faded.at(docsId->second) == 0);

  bar.setFilterDirectories(true);
  QTest::qWait(1);
  // The same ancestor remains, now faded and uncounted.
  QVERIFY(!visible().contains(QStringLiteral("empty")));
  QVERIFY(visible().contains(QStringLiteral("docs")));
  const auto found = view.store().path_to_id.find("docs");
  QVERIFY(found != view.store().path_to_id.end());
  QVERIFY(view.store().faded.at(found->second) != 0);
}

void UiTest::overviewCountsReportedDirectoriesOnly() {
  ui::ComparisonView view;
  auto makeChange = [](const QString& path, core::Action action, core::Kind kind,
                       qlonglong size) {
    core::Change change;
    change.path = path;
    change.action = action;
    change.kind = kind;
    change.size = size;
    return change;
  };
  QVector<core::Change> changes;
  changes << makeChange(QStringLiteral("a.txt"), core::Action::Create,
                        core::Kind::File, 100)
          << makeChange(QStringLiteral("b.txt"), core::Action::Create,
                        core::Kind::File, 50)
          << makeChange(QStringLiteral("tools"), core::Action::UpdateMetadata,
                        core::Kind::Directory, 0)
          << makeChange(QStringLiteral("tools/c.py"), core::Action::Create,
                        core::Kind::File, 25)
          << makeChange(QStringLiteral("plain/d.txt"), core::Action::Create,
                        core::Kind::File, 5);
  view.setChanges(changes);
  const auto& store = view.store();
  const auto rootIt = store.path_to_id.find(model::DataStore::root_path());
  QVERIFY(rootIt != store.path_to_id.end());
  const int root = rootIt->second;
  // a.txt, b.txt, the reported tools folder, tools/c.py and plain/d.txt.
  // The synthesized plain folder itself is not an item.
  QCOMPARE(store.dir_items.at(root), 5LL);

  model::OverviewModel overview;
  overview.build(store, model::OverviewModel::Visual);
  const QModelIndex total = overview.index(0, 0);
  QVERIFY(total.isValid());
  QCOMPARE(overview.data(total.siblingAtColumn(2)).toLongLong(),
           store.dir_items.at(root));

  auto findChild = [&overview](const QModelIndex& parent, const QString& name) {
    for (int row = 0; row < overview.rowCount(parent); ++row) {
      const QModelIndex index = overview.index(row, 0, parent);
      if (overview.data(index).toString() == name) return index;
    }
    return QModelIndex();
  };
  const QModelIndex files = findChild(total, QStringLiteral("Files"));
  QVERIFY(files.isValid());
  // Root objects: a.txt, b.txt and the reported tools directory.
  QCOMPARE(overview.data(files.siblingAtColumn(2)).toLongLong(), 3LL);
  const QModelIndex tools = findChild(total, QStringLiteral("tools"));
  QVERIFY(tools.isValid());
  QCOMPARE(overview.data(tools.siblingAtColumn(2)).toLongLong(), 1LL);
  const QModelIndex plain = findChild(total, QStringLiteral("plain"));
  QVERIFY(plain.isValid());
  QCOMPARE(overview.data(plain.siblingAtColumn(2)).toLongLong(), 1LL);
}

void UiTest::createdDirectoriesAreBlankOnDestination() {
  ui::ComparisonView view;
  core::Change folder;
  folder.path = QStringLiteral("newdir");
  folder.action = core::Action::Create;
  folder.kind = core::Kind::Directory;
  core::Change child;
  child.path = QStringLiteral("newdir/a.txt");
  child.action = core::Action::Create;
  child.kind = core::Kind::File;
  child.size = 1;
  view.setChanges({folder, child});
  auto& store = view.store();
  const auto found = store.path_to_id.find("newdir");
  QVERIFY(found != store.path_to_id.end());
  const int id = found->second;
  QVERIFY(store.present_on_pane(id, 0));
  QVERIFY(!store.present_on_pane(id, 2));
  QVERIFY(store.row_of_id.at(id) >= 0);
  const int row = store.row_of_id.at(id);
  model::TableModel destination(&store, 2);
  QCOMPARE(destination.data(destination.index(row, 5), Qt::DisplayRole).toString(),
           QString());
  QVERIFY(!destination.data(destination.index(row, 5), Qt::DecorationRole).isValid());

  // Painting must not draw the collapse chevron or the folder icon on the
  // side where the directory does not exist.
  ui::NativeDelegate delegate(&store, 2);
  QStyleOptionViewItem option;
  option.rect = QRect(0, 0, 240, 22);
  option.state = QStyle::State_Enabled;
  option.palette = QApplication::palette();
  QPixmap pixmap(240, 22);
  pixmap.fill(Qt::transparent);
  QPainter painter(&pixmap);
  delegate.paint(&painter, option, destination.index(row, 5));
  painter.end();
  const QImage image = pixmap.toImage();
  const QColor background = image.pixelColor(200, 11);
  for (int x = 4; x < 80; ++x) {
    QVERIFY2(image.pixelColor(x, 11) == background,
             qPrintable(QStringLiteral("icon pixel at %1").arg(x)));
  }
}

void UiTest::overviewFolderActivationEmitsPath() {
  ui::ComparisonView view;
  core::Change first;
  first.path = QStringLiteral("docs/a.txt");
  first.action = core::Action::Create;
  first.kind = core::Kind::File;
  first.size = 1;
  core::Change second;
  second.path = QStringLiteral("docs/sub/b.txt");
  second.action = core::Action::Create;
  second.kind = core::Kind::File;
  second.size = 1;
  view.setChanges({first, second});

  ui::OverviewPane overview;
  overview.rebuild(view.store());
  auto* tree = overview.findChild<QTreeView*>();
  QVERIFY(tree != nullptr);
  QAbstractItemModel* model = tree->model();
  QVERIFY(model != nullptr);
  const QModelIndex total = model->index(0, 0);
  QVERIFY(total.isValid());
  QModelIndex docs;
  for (int row = 0; row < model->rowCount(total); ++row) {
    const QModelIndex index = model->index(row, 0, total);
    if (model->data(index).toString() == QStringLiteral("docs")) {
      docs = index;
      break;
    }
  }
  QVERIFY(docs.isValid());
  overview.resize(520, 260);
  overview.show();
  QTest::qWait(1);
  QSignalSpy spy(&overview, &ui::OverviewPane::folderActivated);
  const QRect row = tree->visualRect(docs);
  QVERIFY(row.isValid());
  // Only the jump icon in the branch gutter reveals the folder.
  QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier,
                    QPoint(9, row.center().y()));
  QCOMPARE(spy.count(), 1);
  QCOMPARE(spy.takeFirst().at(0).toString(), QStringLiteral("docs"));
  // Clicking the folder name keeps the default select/expand behaviour.
  QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier,
                    QPoint(row.center().x(), row.center().y()));
  QCOMPARE(spy.count(), 0);
  overview.close();
}

void UiTest::activatePathRevealsAndFocusesFolder() {
  ui::ComparisonView view;
  core::Change first;
  first.path = QStringLiteral("docs/a.txt");
  first.action = core::Action::Create;
  first.kind = core::Kind::File;
  first.size = 1;
  core::Change second;
  second.path = QStringLiteral("docs/sub/b.txt");
  second.action = core::Action::Create;
  second.kind = core::Kind::File;
  second.size = 1;
  view.setChanges({first, second});
  auto& store = view.store();
  const auto docs = store.path_to_id.find("docs");
  QVERIFY(docs != store.path_to_id.end());
  store.set_collapsed(docs->second, true);
  store.rebuild_visible();
  view.show();
  QTest::qWait(1);
  view.activatePath(QStringLiteral("docs/sub"));
  const auto panes = comparisonPanes(view);
  QCOMPARE(panes.size(), 3);
  for (QTableView* pane : panes) {
    const QModelIndex current = pane->currentIndex();
    QVERIFY(current.isValid());
    const int row = current.row();
    QVERIFY(row >= 0 && row < static_cast<int>(store.visible.size()));
    QCOMPARE(QString::fromStdString(store.paths[store.visible[row]]),
             QStringLiteral("docs/sub"));
  }
  QVERIFY(!store.is_collapsed(docs->second));
  QTRY_VERIFY(panes.first()->hasFocus());
  view.close();
}

namespace {
QString currentComparisonPath(ui::ComparisonView& view) {
  const auto panes = comparisonPanes(view);
  if (panes.isEmpty()) return {};
  const QModelIndex current = panes.first()->currentIndex();
  if (!current.isValid()) return {};
  const int row = current.row();
  auto& store = view.store();
  if (row < 0 || row >= static_cast<int>(store.visible.size())) return {};
  return QString::fromStdString(store.paths[store.visible[row]]);
}

QVector<core::Change> fileChanges(const QStringList& paths) {
  QVector<core::Change> changes;
  for (const QString& path : paths) {
    core::Change change;
    change.path = path;
    change.action = core::Action::Create;
    change.kind = core::Kind::File;
    change.size = 1;
    changes << change;
  }
  return changes;
}
}  // namespace

void UiTest::excludeKeepsFocusOnNearestRow() {
  ui::ComparisonView view;
  view.setChanges(fileChanges({QStringLiteral("a.txt"), QStringLiteral("b.txt"),
                               QStringLiteral("c.txt")}));
  const QString root = QString::fromStdString(model::DataStore::root_path());

  view.selectPath(QStringLiteral("b.txt"));
  view.applyDecision(QStringLiteral("b.txt"),
                     static_cast<int>(core::Decision::Exclude));
  QCOMPARE(currentComparisonPath(view), QStringLiteral("c.txt"));

  view.selectPath(QStringLiteral("c.txt"));
  view.applyDecision(QStringLiteral("c.txt"),
                     static_cast<int>(core::Decision::Exclude));
  QCOMPARE(currentComparisonPath(view), QStringLiteral("a.txt"));

  view.selectPath(QStringLiteral("a.txt"));
  view.applyDecision(QStringLiteral("a.txt"),
                     static_cast<int>(core::Decision::Exclude));
  QCOMPARE(currentComparisonPath(view), root);
}

void UiTest::excludeBatchFocusesAfterLastExcluded() {
  ui::ComparisonView view;
  view.setChanges(fileChanges({QStringLiteral("a.txt"), QStringLiteral("b.txt"),
                               QStringLiteral("c.txt"), QStringLiteral("d.txt")}));
  const QString root = QString::fromStdString(model::DataStore::root_path());
  // Keep the cursor on an item before the batch: the focus still follows the
  // last excluded item, not the remembered row number.
  view.selectPath(QStringLiteral("a.txt"));
  QVERIFY(QMetaObject::invokeMethod(&view, "startDecisionBatch"));
  view.applyDecision(QStringLiteral("b.txt"),
                     static_cast<int>(core::Decision::Exclude));
  view.applyDecision(QStringLiteral("c.txt"),
                     static_cast<int>(core::Decision::Exclude));
  QVERIFY(QMetaObject::invokeMethod(&view, "endDecisionBatch"));
  QCOMPARE(currentComparisonPath(view), QStringLiteral("d.txt"));

  // Nothing after the batch: use the item before the first excluded row.
  QVERIFY(QMetaObject::invokeMethod(&view, "startDecisionBatch"));
  view.applyDecision(QStringLiteral("c.txt"),
                     static_cast<int>(core::Decision::Exclude));
  view.applyDecision(QStringLiteral("d.txt"),
                     static_cast<int>(core::Decision::Exclude));
  QVERIFY(QMetaObject::invokeMethod(&view, "endDecisionBatch"));
  QCOMPARE(currentComparisonPath(view), QStringLiteral("a.txt"));

  // Everything gone: the root row remains selected.
  QVERIFY(QMetaObject::invokeMethod(&view, "startDecisionBatch"));
  view.applyDecision(QStringLiteral("a.txt"),
                     static_cast<int>(core::Decision::Exclude));
  QVERIFY(QMetaObject::invokeMethod(&view, "endDecisionBatch"));
  QCOMPARE(currentComparisonPath(view), root);
}

void UiTest::rootHasNoExcludeDecision() {
  ui::ComparisonView view;
  view.setChanges(fileChanges({QStringLiteral("a.txt"), QStringLiteral("b.txt")}));
  auto& store = view.store();
  const QString root = QString::fromStdString(model::DataStore::root_path());
  const auto rootId = store.path_to_id.find(root.toStdString());
  QVERIFY(rootId != store.path_to_id.end());
  const int row = store.row_of_id.at(rootId->second);
  QVERIFY(row >= 0);
  model::TableModel decisions(&store, 1);
  const QModelIndex index = decisions.index(row, 4);
  QVERIFY(!decisions.data(index, Qt::CheckStateRole).isValid());
  QVERIFY(!(decisions.flags(index) & Qt::ItemIsUserCheckable));
  QVERIFY(!decisions.setData(index, Qt::Checked, Qt::CheckStateRole));

  view.selectPath(root);
  auto* filter = view.findChild<ui::DecisionKeyFilter*>();
  QVERIFY(filter != nullptr);
  int toggles = 0;
  connect(filter, &ui::DecisionKeyFilter::decisionToggled,
          [&toggles](const QString&, int) { ++toggles; });
  auto* source = comparisonPanes(view).at(0);
  QKeyEvent space(QEvent::KeyPress, Qt::Key_Space, Qt::NoModifier);
  QApplication::sendEvent(source->viewport(), &space);
  QCOMPARE(toggles, 0);
  QVERIFY(store.row_of_id.at(rootId->second) >= 0);
  QVERIFY(view.decisions().explicitItems().isEmpty());

  const QString beforeFocus = root;
  QCOMPARE(currentComparisonPath(view), beforeFocus);
  view.applyDecision(root, static_cast<int>(core::Decision::Exclude));
  QCOMPARE(view.decisions().explicitItems().size(), 0);
  QCOMPARE(store.visible.size(), static_cast<std::size_t>(3));
}

void UiTest::foldersHoldingOnlyExcludedItemsAreHidden() {
  // With Show excluded off, a folder whose only changes are excluded is not
  // listed: it used to stay as an empty "unchanged" row with a checkbox,
  // typically after a sync left only the excluded items different.
  ui::ComparisonView view;
  ui::ActionFilterBar bar;
  view.setFilterBar(&bar);
  auto& store = view.store();
  const auto listed = [&store]() {
    QStringList paths;
    for (int id : store.visible) {
      if (store.paths[id] != model::DataStore::root_path()) {
        paths << QString::fromStdString(store.paths[id]);
      }
    }
    return paths;
  };
  view.setChanges(fileChanges({QStringLiteral("a/x.txt"), QStringLiteral("a/z.txt"),
                               QStringLiteral("b/y.txt")}),
                  true, false);
  view.applyDecision(QStringLiteral("a/x.txt"), static_cast<int>(core::Decision::Exclude));
  QCOMPARE(listed(), (QStringList{QStringLiteral("a"), QStringLiteral("a/z.txt"),
                                  QStringLiteral("b"), QStringLiteral("b/y.txt")}));
  // Excluding the last visible item of a folder hides the folder too.
  view.applyDecision(QStringLiteral("b/y.txt"), static_cast<int>(core::Decision::Exclude));
  QCOMPARE(listed(), (QStringList{QStringLiteral("a"), QStringLiteral("a/z.txt")}));
  view.applyDecision(QStringLiteral("b/y.txt"), static_cast<int>(core::Decision::Inherit));

  // After the sync only the excluded item still differs; Preserve keeps it.
  view.setChanges(fileChanges({QStringLiteral("a/x.txt")}), true, false);
  QCOMPARE(view.decisions().explicitDecision(QStringLiteral("a/x.txt")),
           core::Decision::Exclude);
  QVERIFY(listed().isEmpty());
  // Show excluded brings back the item with its folder.
  bar.findChild<QCheckBox*>(QStringLiteral("excluded-checkbox"))->setChecked(true);
  QCOMPARE(listed(), (QStringList{QStringLiteral("a"), QStringLiteral("a/x.txt")}));
}

void UiTest::unchangedItemsCannotBeExcluded() {
  // Unchanged files have nothing to synchronize: no checkbox and no include
  // or exclude by any route, but Delete on Destination still applies. qpy's
  // Python view has this rule; its hybrid view, which this view was ported
  // from, did not. An unchanged folder stays excludable only while a
  // changed row sits somewhere below it.
  ui::ComparisonView view;
  ui::ActionFilterBar bar;
  view.setFilterBar(&bar);
  QVector<core::Change> changes = fileChanges({QStringLiteral("new.txt")});
  core::Change same;
  same.path = QStringLiteral("same.txt");
  same.action = core::Action::NoChange;
  same.kind = core::Kind::File;
  same.size = 5;
  changes << same;
  same.path = QStringLiteral("quiet/inner.txt");
  changes << same;
  changes << fileChanges({QStringLiteral("keep/deep/changed.txt")});
  for (const QString& folder : {QStringLiteral("keep"), QStringLiteral("keep/deep"),
                                QStringLiteral("quiet"), QStringLiteral("empty")}) {
    core::Change directory;
    directory.path = folder;
    directory.action = core::Action::NoChange;
    directory.kind = core::Kind::Directory;
    changes << directory;
  }
  view.setChanges(changes);
  bar.findChild<QCheckBox*>(QStringLiteral("unchanged-checkbox"))->setChecked(true);
  auto& store = view.store();
  const auto id = [&store](const char* path) { return store.path_to_id.at(path); };
  QVERIFY(store.row_of_id[id("same.txt")] >= 0);
  QVERIFY(store.decidable(id("new.txt")));
  QVERIFY(!store.decidable(id("same.txt")));
  QVERIFY(store.decidable(id("keep")));    // unchanged, a changed row below
  QVERIFY(!store.decidable(id("quiet")));  // unchanged, only unchanged rows
  QVERIFY(!store.decidable(id("empty")));  // unchanged and empty

  // No checkbox, not checkable, model edits refused.
  model::TableModel decisions(&store, 1);
  const QModelIndex same_index = decisions.index(store.row_of_id[id("same.txt")], 4);
  QVERIFY(!decisions.data(same_index, Qt::CheckStateRole).isValid());
  QVERIFY(!(decisions.flags(same_index) & Qt::ItemIsUserCheckable));
  QVERIFY(!decisions.setData(same_index, Qt::Unchecked, Qt::CheckStateRole));
  const QModelIndex new_index = decisions.index(store.row_of_id[id("new.txt")], 4);
  QVERIFY(decisions.data(new_index, Qt::CheckStateRole).isValid());

  // Space and direct decisions do nothing.
  view.selectPath(QStringLiteral("same.txt"));
  auto* source = comparisonPanes(view).at(0);
  QKeyEvent space(QEvent::KeyPress, Qt::Key_Space, Qt::NoModifier);
  QApplication::sendEvent(source->viewport(), &space);
  view.applyDecision(QStringLiteral("same.txt"), static_cast<int>(core::Decision::Exclude));
  view.applyDecision(QStringLiteral("empty"), static_cast<int>(core::Decision::Exclude));
  view.applyDecision(QStringLiteral("quiet"), static_cast<int>(core::Decision::Exclude));
  QVERIFY(view.decisions().explicitItems().isEmpty());
  QCOMPARE(store.decisions[id("same.txt")], static_cast<int>(model::Inherit));

  // The action sign keeps its column with or without a checkbox: the
  // unchanged file and the unchanged "keep" folder (which has a checkbox)
  // paint the same sign at the same place.
  {
    ui::NativeDelegate delegate(&store, 1);
    const auto render = [&](const char* path) {
      QImage image(80, 24, QImage::Format_ARGB32_Premultiplied);
      image.fill(Qt::white);
      QPainter painter(&image);
      QStyleOptionViewItem option;
      option.rect = QRect(0, 0, 80, 24);
      option.palette = QApplication::palette();
      delegate.paint(&painter, option, decisions.index(store.row_of_id[id(path)], 4));
      painter.end();
      return image;
    };
    QVERIFY(store.row_of_id[id("keep")] >= 0);
    const QRect slot(20 + 24, 4, 16, 16);  // (80 - 40) / 2 + 24
    const QImage file = render("same.txt").copy(slot);
    const QImage folder = render("keep").copy(slot);
    QCOMPARE(file, folder);
    bool drawn = false;
    for (int y = 0; y < 16 && !drawn; ++y) {
      for (int x = 0; x < 16; ++x) {
        if (file.pixelColor(x, y) != QColor(Qt::white)) { drawn = true; break; }
      }
    }
    QVERIFY(drawn);
  }

  // A folder with a changed row below can still be excluded as a whole.
  view.applyDecision(QStringLiteral("keep"), static_cast<int>(core::Decision::Exclude));
  QCOMPARE(view.decisions().explicitDecision(QStringLiteral("keep")), core::Decision::Exclude);
  view.applyDecision(QStringLiteral("keep"), static_cast<int>(core::Decision::Inherit));

  // Delete on Destination still works, and can be removed again.
  view.markDelete(QStringLiteral("same.txt"));
  QCOMPARE(view.decisions().explicitDecision(QStringLiteral("same.txt")),
           core::Decision::Delete);
  QCOMPARE(store.decisions[id("same.txt")], static_cast<int>(model::DeleteRequest));
  view.applyDecision(QStringLiteral("same.txt"), static_cast<int>(core::Decision::Inherit));
  QVERIFY(view.decisions().explicitItems().isEmpty());
}

void UiTest::overviewSpaceExcludesTheSelectedFolder() {
  ui::ComparisonView view;
  view.setChanges(fileChanges({QStringLiteral("docs/a.txt"),
                               QStringLiteral("docs/b.txt"),
                               QStringLiteral("other/c.txt")}));
  ui::OverviewPane overview;
  overview.rebuild(view.store());
  overview.resize(520, 260);
  overview.show();
  QTest::qWait(1);
  auto* tree = overview.findChild<QTreeView*>();
  QVERIFY(tree != nullptr);
  QAbstractItemModel* model = tree->model();
  QVERIFY(model != nullptr);
  const QModelIndex total = model->index(0, 0);
  QVERIFY(total.isValid());
  QModelIndex docs;
  for (int row = 0; row < model->rowCount(total); ++row) {
    const QModelIndex index = model->index(row, 0, total);
    if (model->data(index).toString() == QStringLiteral("docs")) {
      docs = index;
      break;
    }
  }
  QVERIFY(docs.isValid());
  QSignalSpy spy(&overview, &ui::OverviewPane::excludeRequested);
  tree->setCurrentIndex(docs);
  QKeyEvent space(QEvent::KeyPress, Qt::Key_Space, Qt::NoModifier);
  QApplication::sendEvent(tree, &space);
  QCOMPARE(spy.count(), 1);
  QCOMPARE(spy.takeFirst().at(0).toString(), QStringLiteral("docs"));

  // Total is the container and is not an action target.
  tree->setCurrentIndex(total);
  QApplication::sendEvent(tree, &space);
  QCOMPARE(spy.count(), 0);
  overview.close();
}

void UiTest::homeEndJumpToTheVisibleEdges() {
  ui::ComparisonView view;
  QVector<core::Change> changes;
  for (int index = 0; index < 5; ++index) {
    core::Change change;
    change.path = QStringLiteral("d/f%1.txt").arg(index);
    change.action = core::Action::Create;
    change.kind = core::Kind::File;
    change.size = 1;
    changes << change;
  }
  view.setChanges(changes);
  view.show();
  QTest::qWait(1);
  auto* source = comparisonPanes(view).at(0);
  view.selectPath(QStringLiteral("d/f2.txt"));
  QTest::keyClick(source, Qt::Key_Home);
  QCOMPARE(currentComparisonPath(view), QStringLiteral("d/f0.txt"));
  QTest::keyClick(source, Qt::Key_End);
  QCOMPARE(currentComparisonPath(view), QStringLiteral("d/f4.txt"));
  view.close();
}

void UiTest::ctrlUpDownWalkTheHierarchy() {
  ui::ComparisonView view;
  QVector<core::Change> changes;
  for (const QString& path : {QStringLiteral("d1/a.txt"),
                              QStringLiteral("d1/sub/b.txt"),
                              QStringLiteral("d2/c.txt")}) {
    core::Change change;
    change.path = path;
    change.action = core::Action::Create;
    change.kind = core::Kind::File;
    change.size = 1;
    changes << change;
  }
  view.setChanges(changes);
  view.show();
  QTest::qWait(1);
  auto* source = comparisonPanes(view).at(0);
  view.selectPath(QStringLiteral("d1/sub/b.txt"));
  QTest::keyClick(source, Qt::Key_Up, Qt::ControlModifier);
  QCOMPARE(currentComparisonPath(view), QStringLiteral("d1/sub"));
  QTest::keyClick(source, Qt::Key_Up, Qt::ControlModifier);
  QCOMPARE(currentComparisonPath(view), QStringLiteral("d1"));
  QTest::keyClick(source, Qt::Key_Down, Qt::ControlModifier);
  QCOMPARE(currentComparisonPath(view), QStringLiteral("d1/a.txt"));
  view.close();
}

void UiTest::leftRightFoldAndNavigateFolders() {
  ui::ComparisonView view;
  core::Change folder;
  folder.path = QStringLiteral("docs");
  folder.action = core::Action::UpdateMetadata;
  folder.kind = core::Kind::Directory;
  core::Change first;
  first.path = QStringLiteral("docs/a.txt");
  first.action = core::Action::Create;
  first.kind = core::Kind::File;
  first.size = 1;
  core::Change second;
  second.path = QStringLiteral("docs/b.txt");
  second.action = core::Action::Create;
  second.kind = core::Kind::File;
  second.size = 1;
  view.setChanges({folder, first, second});
  view.show();
  QTest::qWait(1);
  auto* source = comparisonPanes(view).at(0);
  const auto docsId = view.store().path_to_id.find("docs");
  QVERIFY(docsId != view.store().path_to_id.end());

  view.selectPath(QStringLiteral("docs/a.txt"));
  QTest::keyClick(source, Qt::Key_Left);
  QCOMPARE(currentComparisonPath(view), QStringLiteral("docs"));

  QTest::keyClick(source, Qt::Key_Right);
  QCOMPARE(currentComparisonPath(view), QStringLiteral("docs/a.txt"));

  view.selectPath(QStringLiteral("docs"));
  QTest::keyClick(source, Qt::Key_Left);
  QVERIFY(view.store().is_collapsed(docsId->second));
  QTest::keyClick(source, Qt::Key_Left);
  QCOMPARE(currentComparisonPath(view),
           QString::fromStdString(model::DataStore::root_path()));

  QTest::keyClick(source, Qt::Key_Right);
  QTest::keyClick(source, Qt::Key_Right);
  QVERIFY(view.store().row_of_id.at(docsId->second) >= 0);
  view.close();
}

void UiTest::verticalKeysStillNavigateAfterFolding() {
  ui::ComparisonView view;
  QVector<core::Change> changes;
  for (int index = 0; index < 6; ++index) {
    core::Change change;
    change.path = QStringLiteral("docs/f%1.txt").arg(index);
    change.action = core::Action::Create;
    change.kind = core::Kind::File;
    change.size = 1;
    changes << change;
    change.path = QStringLiteral("pics/g%1.txt").arg(index);
    changes << change;
  }
  view.setChanges(changes);
  view.show();
  QTest::qWait(1);
  const auto panes = comparisonPanes(view);
  QCOMPARE(panes.size(), 3);
  const auto docs = view.store().path_to_id.find("docs");
  QVERIFY(docs != view.store().path_to_id.end());

  for (int pane : {0, 2}) {
    auto* table = panes.at(pane);
    view.selectPath(QStringLiteral("docs"));
    QVERIFY(table->currentIndex().isValid());
    QVERIFY2(!table->horizontalHeader()->isSectionHidden(
                 table->currentIndex().column()),
             "current cell must be on a visible column");
    QTest::keyClick(table, Qt::Key_Left);
    QVERIFY(view.store().is_collapsed(docs->second));
    QVERIFY(table->currentIndex().isValid());
    const int row = table->currentIndex().row();
    QTest::keyClick(table, Qt::Key_Down);
    QVERIFY2(table->currentIndex().row() > row, "Down must move after folding");
    QTest::keyClick(table, Qt::Key_Up);
    QCOMPARE(table->currentIndex().row(), row);
    QTest::keyClick(table, Qt::Key_PageDown);
    QVERIFY(table->currentIndex().row() > row);
    view.selectPath(QStringLiteral("docs"));
    QTest::keyClick(table, Qt::Key_Right);  // restore expansion
    QVERIFY(!view.store().is_collapsed(docs->second));
  }
  view.close();
}

void UiTest::collapseAllKeepsTheRootAndTopLevelFolders() {
  ui::ComparisonView view;
  view.setChanges(fileChanges({QStringLiteral("docs/a.txt"),
                               QStringLiteral("docs/sub/b.txt"),
                               QStringLiteral("pics/c.txt")}));
  view.show();
  QTest::qWait(1);
  auto& store = view.store();
  const int before = static_cast<int>(store.visible.size());
  const auto root = store.path_to_id.find(model::DataStore::root_path());
  const auto docs = store.path_to_id.find("docs");
  const auto sub = store.path_to_id.find("docs/sub");
  const auto pics = store.path_to_id.find("pics");
  QVERIFY(root != store.path_to_id.end() && docs != store.path_to_id.end() &&
          sub != store.path_to_id.end() && pics != store.path_to_id.end());

  view.selectPath(QStringLiteral("docs/a.txt"));
  view.foldAll(true);

  QVERIFY2(!store.is_collapsed(root->second), "root must stay open");
  QVERIFY(store.is_collapsed(docs->second));
  QVERIFY(store.is_collapsed(sub->second));
  QVERIFY(store.is_collapsed(pics->second));
  QVERIFY2(store.visible.size() > 1, "collapse all must not empty the list");
  QStringList visible;
  for (int id : store.visible) visible << QString::fromStdString(store.paths[id]);
  QVERIFY(visible.contains(QStringLiteral("docs")));
  QVERIFY(visible.contains(QStringLiteral("pics")));
  QVERIFY(!visible.contains(QStringLiteral("docs/a.txt")));
  auto* source = comparisonPanes(view).at(0);
  QVERIFY(source->currentIndex().isValid());

  view.foldAll(false);
  QVERIFY(!store.is_collapsed(docs->second));
  QCOMPARE(static_cast<int>(store.visible.size()), before);
  view.close();
}

void UiTest::filterCheckboxesSupportInvertedClicks() {
  ui::ActionFilterBar bar;
  auto* create = bar.findChild<QCheckBox*>(QStringLiteral("create-checkbox"));
  QVERIFY(create != nullptr);
  QCOMPARE(create->contextMenuPolicy(), Qt::CustomContextMenu);
  auto* excluded = bar.findChild<QCheckBox*>(QStringLiteral("excluded-checkbox"));
  QVERIFY(excluded != nullptr);
  QCOMPARE(excluded->contextMenuPolicy(), Qt::CustomContextMenu);
  QVERIFY(bar.actionVisible(0));
  const auto ctrlClick = [](QCheckBox* box) {
    QPointF point(5, 5);
    QMouseEvent press(QEvent::MouseButtonPress, point, point,
                      Qt::LeftButton, Qt::LeftButton, Qt::ControlModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, point, point,
                        Qt::LeftButton, Qt::NoButton, Qt::ControlModifier);
    QApplication::sendEvent(box, &press);
    QApplication::sendEvent(box, &release);
  };
  ctrlClick(create);
  QVERIFY(bar.actionVisible(0));
  for (int action = 1; action < 5; ++action) {
    QVERIFY(!bar.actionVisible(action));
  }
  ctrlClick(create);
  for (int action = 0; action < 5; ++action) {
    QVERIFY(bar.actionVisible(action));
  }
  ctrlClick(excluded);
  QVERIFY(bar.showExcluded());
  for (int action = 0; action < 5; ++action) {
    QVERIFY(!bar.actionVisible(action));
  }
  ctrlClick(excluded);
  QVERIFY(!bar.showExcluded());
  for (int action = 0; action < 5; ++action) {
    QVERIFY(bar.actionVisible(action));
  }

  // A second cycle with an actual exclusion must show only excluded items.
  ui::ComparisonView view;
  view.setChanges(fileChanges({QStringLiteral("a.txt"), QStringLiteral("b.txt"),
                               QStringLiteral("c.txt")}));
  view.setFilterBar(&bar);
  view.applyDecision(QStringLiteral("b.txt"),
                     static_cast<int>(core::Decision::Exclude));
  ctrlClick(excluded);
  QVERIFY(bar.showExcluded());
  QStringList visiblePaths;
  for (int id : view.store().visible) {
    if (id >= 0 && id < static_cast<int>(view.store().paths.size())) {
      visiblePaths.append(QString::fromStdString(view.store().paths[id]));
    }
  }
  QVERIFY(visiblePaths.contains(QStringLiteral("b.txt")));
  QVERIFY(!visiblePaths.contains(QStringLiteral("a.txt")));
  QVERIFY(!visiblePaths.contains(QStringLiteral("c.txt")));
}

void UiTest::resetExclusionsKeepsOtherDecisions() {
  ui::ComparisonView view;
  view.setChanges(fileChanges({QStringLiteral("a.txt"), QStringLiteral("b.txt"),
                               QStringLiteral("c.txt")}));
  view.applyDecision(QStringLiteral("a.txt"),
                     static_cast<int>(core::Decision::Exclude));
  view.applyDecision(QStringLiteral("b.txt"),
                     static_cast<int>(core::Decision::Delete));
  QVERIFY(view.decisions().explicitDecision(QStringLiteral("a.txt")) ==
          core::Decision::Exclude);
  view.resetExclusions();
  QCOMPARE(view.decisions().explicitDecision(QStringLiteral("a.txt")),
           core::Decision::Inherit);
  QCOMPARE(view.decisions().explicitDecision(QStringLiteral("b.txt")),
           core::Decision::Delete);
  QCOMPARE(view.store().row_of_id.at(
               view.store().path_to_id.at("a.txt")),
           1);
}

void UiTest::actionFilterHidesUnrelatedDirectories() {
  ui::ComparisonView view;
  auto makeChange = [](const QString& path, core::Action action,
                       core::Kind kind) {
    core::Change change;
    change.path = path;
    change.action = action;
    change.kind = kind;
    change.size = 1;
    return change;
  };
  view.setChanges({
      makeChange(QStringLiteral("meta"), core::Action::UpdateMetadata,
                 core::Kind::Directory),
      makeChange(QStringLiteral("meta/new.txt"), core::Action::Create,
                 core::Kind::File),
      makeChange(QStringLiteral("unrelated"), core::Action::UpdateContent,
                 core::Kind::Directory),
      makeChange(QStringLiteral("unrelated/old.txt"), core::Action::UpdateContent,
                 core::Kind::File),
      makeChange(QStringLiteral("newdir"), core::Action::Create,
                 core::Kind::Directory),
      makeChange(QStringLiteral("newdir/file.txt"), core::Action::Create,
                 core::Kind::File),
  });
  auto& store = view.store();
  store.action_mask = 1 << static_cast<int>(model::Create);
  store.rebuild_visible();

  QSet<QString> visible;
  for (int id : store.visible) {
    visible.insert(QString::fromStdString(store.paths[id]));
  }
  QVERIFY(visible.contains(QStringLiteral("meta")));
  QVERIFY(visible.contains(QStringLiteral("meta/new.txt")));
  QVERIFY(visible.contains(QStringLiteral("newdir")));
  QVERIFY(visible.contains(QStringLiteral("newdir/file.txt")));
  QVERIFY(!visible.contains(QStringLiteral("unrelated")));
  QVERIFY(!visible.contains(QStringLiteral("unrelated/old.txt")));

  const auto root = store.path_to_id.find(model::DataStore::root_path());
  QVERIFY(root != store.path_to_id.end());
  // meta + meta/new.txt + newdir + newdir/file.txt; the unrelated subtree is
  // not an ancestor of anything visible and must not be counted.
  QCOMPARE(store.dir_items.at(root->second), 4LL);
  QCOMPARE(store.dir_items.at(store.path_to_id.at("meta")), 1LL);
  QCOMPARE(store.dir_items.at(store.path_to_id.at("newdir")), 1LL);
}

void UiTest::staleRootIsMarkedInTheComparison() {
  ui::ComparisonView view;
  view.setChanges(fileChanges({QStringLiteral("a.txt"), QStringLiteral("b.txt")}));
  auto& store = view.store();
  const auto root = store.path_to_id.find(model::DataStore::root_path());
  QVERIFY(root != store.path_to_id.end());
  const int row = store.row_of_id.at(root->second);
  QVERIFY(row >= 0);
  const auto tables = comparisonPanes(view);
  const QModelIndex index = tables.first()->model()->index(row, 0);
  ui::NativeDelegate delegate(&store, 0);
  QStyleOptionViewItem option;
  option.rect = QRect(0, 0, 320, 22);
  option.state = QStyle::State_Enabled;
  option.palette = QApplication::palette();
  const auto paint = [&]() {
    QPixmap pixmap(320, 22);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    delegate.paint(&painter, option, index);
    painter.end();
    return pixmap.toImage();
  };
  const QImage fresh = paint();
  view.setStale(true);
  QVERIFY(store.stale);
  const QImage stale = paint();
  QVERIFY(stale != fresh);
  view.setStale(false);
  QVERIFY(!store.stale);
}

void UiTest::layoutShortcutCyclesModes() {
  ui::MainWindow window;
  window.show();
  QTest::qWait(20);
  QShortcut* next = nullptr;
  QShortcut* previous = nullptr;
  for (QShortcut* shortcut : window.findChildren<QShortcut*>()) {
    if (shortcut->key() == QKeySequence(QStringLiteral("Ctrl+Tab"))) {
      next = shortcut;
    }
    if (shortcut->key() == QKeySequence(QStringLiteral("Ctrl+Shift+Tab"))) {
      previous = shortcut;
    }
  }
  QVERIFY(next != nullptr);
  QVERIFY(previous != nullptr);
  auto* overview = window.findChild<ui::OverviewPane*>();
  QVERIFY(overview != nullptr);
  const bool initial = overview->isVisible();
  next->activated();
  QTest::qWait(10);
  QVERIFY(overview->isVisible() != initial);
  previous->activated();
  QTest::qWait(10);
  QCOMPARE(overview->isVisible(), initial);
}

void UiTest::startupOptionsParseAllOptions() {
  QString error;
  const auto options = app::StartupOptions::parse(
      {QStringLiteral("qt-rsync"), QStringLiteral("--dir-pair"),
       QStringLiteral("/src/"), QStringLiteral("/dst/"),
       QStringLiteral("--backup"), QStringLiteral("/backup/"),
       QStringLiteral("--mode"), QStringLiteral("new-only"),
       QStringLiteral("--compare"), QStringLiteral("--rsync-path"),
       QStringLiteral("/opt/rsync-3"), QStringLiteral("--debug"),
       QStringLiteral("-style"), QStringLiteral("Fusion")}, &error);
  QVERIFY(error.isEmpty());
  QCOMPARE(options.source, QStringLiteral("/src/"));
  QCOMPARE(options.destination, QStringLiteral("/dst/"));
  QCOMPARE(options.backup, QStringLiteral("/backup/"));
  QCOMPARE(options.mode, QStringLiteral("new-only"));
  QVERIFY(options.compare);
  QCOMPARE(options.rsyncPath, QStringLiteral("/opt/rsync-3"));
  QVERIFY(options.debug);
  QVERIFY(!options.noLogFile);
  const QStringList expectedQt{QStringLiteral("-style"), QStringLiteral("Fusion")};
  QCOMPARE(options.qtArguments, expectedQt);

  for (const char* spelling :
       {"--dir-pair", "-d", "-dirpair", "--dirpair", "-dir-pair",
        "-dir-par", "--dir-par", "-dirpar"}) {
    error.clear();
    const auto alias = app::StartupOptions::parse(
        {QStringLiteral("qt-rsync"), QString::fromLatin1(spelling),
         QStringLiteral("/src/"), QStringLiteral("/dst/")},
        &error);
    QVERIFY2(error.isEmpty(), spelling);
    QVERIFY2(alias.source == QStringLiteral("/src/"), spelling);
    QVERIFY2(alias.destination == QStringLiteral("/dst/"), spelling);
  }
  error.clear();
  const auto equalsAlias = app::StartupOptions::parse(
      {QStringLiteral("qt-rsync"), QStringLiteral("-dirpair=/src/"),
       QStringLiteral("/dst/")},
      &error);
  QVERIFY(error.isEmpty());
  QCOMPARE(equalsAlias.source, QStringLiteral("/src/"));
  QCOMPARE(equalsAlias.destination, QStringLiteral("/dst/"));

  for (const char* spelling : {"--profile", "-profile", "-p"}) {
    error.clear();
    const auto profileOptions = app::StartupOptions::parse(
        {QStringLiteral("qt-rsync"), QString::fromLatin1(spelling),
         QStringLiteral("azsan"), QStringLiteral("--dir-pair"),
         QStringLiteral("/src/"), QStringLiteral("/dst/")},
        &error);
    QVERIFY2(error.isEmpty(), spelling);
    QCOMPARE(profileOptions.profile, QStringLiteral("azsan"));
    QCOMPARE(profileOptions.source, QStringLiteral("/src/"));
    QCOMPARE(profileOptions.destination, QStringLiteral("/dst/"));
  }
  for (const char* spelling : {"--help", "-help", "-h"}) {
    error.clear();
    const auto helpOptions = app::StartupOptions::parse(
        {QStringLiteral("qt-rsync"), QString::fromLatin1(spelling)}, &error);
    QVERIFY2(error.isEmpty(), spelling);
    QVERIFY2(helpOptions.help, spelling);
  }
  error.clear();
  const auto equalsProfile = app::StartupOptions::parse(
      {QStringLiteral("qt-rsync"), QStringLiteral("--profile=azsan"),
       QStringLiteral("--compare")},
      &error);
  QVERIFY(error.isEmpty());
  QCOMPARE(equalsProfile.profile, QStringLiteral("azsan"));
  QVERIFY(equalsProfile.compare);

  const auto disabled = app::StartupOptions::parse(
      {QStringLiteral("qt-rsync"), QStringLiteral("--no-log-file")}, &error);
  QVERIFY(error.isEmpty());
  QVERIFY(disabled.noLogFile);

  // --option=value is an application option too, not a swallowed Qt switch.
  const auto equals = app::StartupOptions::parse(
      {QStringLiteral("qt-rsync"),
       QStringLiteral("--rsync-path=/opt/rsync-4")}, &error);
  QVERIFY(error.isEmpty());
  QCOMPARE(equals.rsyncPath, QStringLiteral("/opt/rsync-4"));
}

void UiTest::helpDialogShowsMarkdownHowTo() {
  ui::HelpDialog dialog;
  auto* viewer = dialog.findChild<QTextBrowser*>(QStringLiteral("howto-text"));
  QVERIFY(viewer != nullptr);
  const QString text = viewer->toPlainText();
  const QString html = viewer->toHtml();
  QVERIFY(html.contains(QStringLiteral("<h1")));
  QVERIFY(html.contains(QStringLiteral("<h2")));
  QVERIFY(text.contains(QStringLiteral("Command line")));
  QVERIFY(text.contains(QStringLiteral("--dir-pair")));
  QVERIFY(text.contains(QStringLiteral("-dirpair")));
  QVERIFY(text.contains(QStringLiteral("--profile")));
  QVERIFY(text.contains(QStringLiteral("-profile")));
  QVERIFY(text.contains(QStringLiteral("-p")));
  QVERIFY(text.contains(QStringLiteral("--help")));
  QVERIFY(text.contains(QStringLiteral("Default profile")));
  QVERIFY(text.contains(QStringLiteral("F12")));
  QVERIFY(text.contains(QStringLiteral("Ctrl+Tab")));
  QVERIFY(text.contains(QStringLiteral("Shift (hold 400 ms)")));
}

void UiTest::defaultProfileMenuCreatesAndLoadsDefaultProfile() {
  QTemporaryDir root;
  QVERIFY(root.isValid());
  EnvGuard config("XDG_CONFIG_HOME");
  EnvGuard state("XDG_STATE_HOME");
  EnvGuard cache("XDG_CACHE_HOME");
  qputenv("XDG_CONFIG_HOME", root.path().toUtf8());
  qputenv("XDG_STATE_HOME", root.path().toUtf8());
  qputenv("XDG_CACHE_HOME", root.path().toUtf8());

  ui::MainWindow window;
  QVERIFY(QMetaObject::invokeMethod(&window, "updateProfileMenu"));
  QToolButton* profiles = nullptr;
  for (QToolButton* button : window.findChildren<QToolButton*>()) {
    if (button->accessibleName() == QLatin1String("Manage Profiles")) {
      profiles = button;
    }
  }
  QVERIFY(profiles != nullptr);
  QAction* defaultAction = nullptr;
  for (QAction* action : profiles->menu()->actions()) {
    if (action->text().startsWith(QStringLiteral("Default profile"))) {
      defaultAction = action;
    }
  }
  QVERIFY(defaultAction != nullptr);
  defaultAction->trigger();
  const QString path =
      core::paths::profilesDirectory() + QStringLiteral("/default.json");
  QVERIFY(QFile::exists(path));
  QCOMPARE(core::storage::currentProfilePath(), path);
  QVERIFY(journalText(window).contains(QStringLiteral("Profile loaded:")));
}

void UiTest::startupProfileUsesBaseAndOverrides() {
  QTemporaryDir root;
  QVERIFY(root.isValid());
  EnvGuard config("XDG_CONFIG_HOME");
  EnvGuard state("XDG_STATE_HOME");
  EnvGuard cache("XDG_CACHE_HOME");
  qputenv("XDG_CONFIG_HOME", root.path().toUtf8());
  qputenv("XDG_STATE_HOME", root.path().toUtf8());
  qputenv("XDG_CACHE_HOME", root.path().toUtf8());

  core::SyncProfile base;
  base.name = QStringLiteral("azsan");
  base.source = core::parseEndpoint(QStringLiteral("/base/src/"));
  base.destination = core::parseEndpoint(QStringLiteral("/base/dst/"));
  base.transfer.compress = true;
  base.transfer.mode = core::SyncMode::Mirror;
  base.backup.directory = QStringLiteral("/base/bak");
  const QString basePath =
      core::paths::profilesDirectory() + QStringLiteral("/azsan.json");
  QFileInfo(basePath).absoluteDir().mkpath(QStringLiteral("."));
  core::storage::saveProfile(basePath, base);

  core::SyncProfile recent;
  recent.name = QStringLiteral("recent");
  recent.source = core::parseEndpoint(QStringLiteral("/recent/src/"));
  recent.destination = core::parseEndpoint(QStringLiteral("/recent/dst/"));
  const QString recentPath =
      core::paths::profilesDirectory() + QStringLiteral("/recent.json");
  core::storage::saveProfile(recentPath, recent);
  core::storage::setCurrentProfilePath(recentPath);

  QString error;
  const auto options = app::StartupOptions::parse(
      {QStringLiteral("qt-rsync"), QStringLiteral("--profile"),
       QStringLiteral("azsan"), QStringLiteral("-dirpair"),
       QStringLiteral("/cli/src"), QStringLiteral("/cli/dst"),
       QStringLiteral("--backup"), QStringLiteral("/cli/bak"),
       QStringLiteral("--mode"), QStringLiteral("new-only")},
      &error);
  QVERIFY(error.isEmpty());

  const QString tempPath =
      core::paths::profilesDirectory() + QStringLiteral("/azsan~tmp.json");
  {
    ui::MainWindow window(options);
    window.applyStartupOptions(options);
    QCOMPARE(window.findChild<QLineEdit*>(QStringLiteral("source-edit"))->text(),
             QStringLiteral("/cli/src/"));
    QCOMPARE(window.findChild<QLineEdit*>(QStringLiteral("destination-edit"))->text(),
             QStringLiteral("/cli/dst/"));
    QCOMPARE(window.findChild<QComboBox*>()->currentText(),
             QStringLiteral("New Only"));
    QVERIFY(window.findChild<QPlainTextEdit*>()->toPlainText().contains(
        QStringLiteral("temporary profile")));
    QVERIFY(QFile::exists(tempPath));
    QVERIFY(!QFile::exists(basePath + QStringLiteral(".lock")));
    QCOMPARE(core::storage::currentProfilePath(), recentPath);
    QVERIFY(QMetaObject::invokeMethod(&window, "writeCurrentProfile"));
    const core::SyncProfile saved = core::storage::loadProfile(tempPath);
    QCOMPARE(saved.transfer.mode, core::SyncMode::NewOnly);
    QVERIFY(saved.transfer.compress);
    QVERIFY(saved.backup.enabled());
    QCOMPARE(saved.backup.directory, QStringLiteral("/cli/bak"));
  }
  QVERIFY(!QFile::exists(tempPath));
}

void UiTest::startupOptionsValidateModeAndComparePair() {
  QString error;
  app::StartupOptions::parse(
      {QStringLiteral("qt-rsync"), QStringLiteral("--compare")}, &error);
  QVERIFY(error.contains(QStringLiteral("dir-pair")));
  error.clear();
  const auto invalid = app::StartupOptions::parse(
      {QStringLiteral("qt-rsync"), QStringLiteral("--dir-pair"),
       QStringLiteral("/src/"), QStringLiteral("/dst/"),
       QStringLiteral("--mode"), QStringLiteral("two-way")}, &error);
  QVERIFY(error.contains(QStringLiteral("Invalid mode")));
  QCOMPARE(invalid.mode, QStringLiteral("update"));
}

void UiTest::rsyncProgramSettingAndCliSelectTheLocalRsync() {
  QTemporaryDir settingsDir;
  QVERIFY(settingsDir.isValid());
  EnvGuard configEnv("XDG_CONFIG_HOME");
  EnvGuard stateEnv("XDG_STATE_HOME");
  qputenv("XDG_CONFIG_HOME", settingsDir.path().toUtf8());
  qputenv("XDG_STATE_HOME", settingsDir.path().toUtf8());

  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const auto makeFake = [](const QString& path, const QString& trace) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) return false;
    file.write("#!/bin/sh\n"
               "printf '%s\\n' \"$0\" >> '" + trace.toLocal8Bit() + "'\n"
               "for a in \"$@\"; do [ \"$a\" = --list-only ] && exit 0; done\n"
               "printf '%s\\n' "
               "'>f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|a.txt'\n");
    file.close();
    return file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                               QFileDevice::ExeOwner);
  };

  // Settings -> Advanced selects the local executable.
  const QString fromSetting = dir.path() + QStringLiteral("/fake rsync");
  const QString settingTrace = dir.path() + QStringLiteral("/setting-trace");
  QVERIFY(makeFake(fromSetting, settingTrace));
  {
    core::storage::Settings settings;
    settings.setValue(QStringLiteral("advanced/rsync_program"), fromSetting);
    settings.sync();
  }
  ui::MainWindow window;
  window.applyStartupOptions(app::StartupOptions{});
  window.findChild<QLineEdit*>("source-edit")->setText(gSrc);
  window.findChild<QLineEdit*>("destination-edit")->setText(gDst);
  auto* compare = buttonWithText(window, QStringLiteral("Compare"));
  QVERIFY(compare != nullptr);
  auto* journal = window.findChild<QPlainTextEdit*>();
  QVERIFY(journal != nullptr);
  QHoverEvent enter(QEvent::HoverEnter, QPointF(5, 5), QPointF(5, 5), QPointF());
  QApplication::sendEvent(compare, &enter);
  QVERIFY(journal->toPlainText().contains(fromSetting));
  compare->click();
  auto* status = window.findChild<QLineEdit*>("status-label");
  QVERIFY(status != nullptr);
  QTRY_VERIFY_WITH_TIMEOUT(
      status->text().startsWith(QStringLiteral("Comparison complete")), 5000);
  QVERIFY(readFile(settingTrace).contains(fromSetting));

  // --rsync-path overrides the setting for this launch.
  const QString fromCli = dir.path() + QStringLiteral("/cli-fake-rsync");
  const QString cliTrace = dir.path() + QStringLiteral("/cli-trace");
  QVERIFY(makeFake(fromCli, cliTrace));
  QString error;
  const auto options = app::StartupOptions::parse(
      {QStringLiteral("qt-rsync"), QStringLiteral("--dir-pair"), gSrc, gDst,
       QStringLiteral("--rsync-path"), fromCli}, &error);
  QVERIFY(error.isEmpty());
  QCOMPARE(options.rsyncPath, fromCli);
  ui::MainWindow cliWindow;
  cliWindow.applyStartupOptions(options);
  auto* cliCompare = buttonWithText(cliWindow, QStringLiteral("Compare"));
  QVERIFY(cliCompare != nullptr);
  auto* cliJournal = cliWindow.findChild<QPlainTextEdit*>();
  QVERIFY(cliJournal != nullptr);
  QApplication::sendEvent(cliCompare, &enter);
  QVERIFY(cliJournal->toPlainText().contains(fromCli));
  QVERIFY(!cliJournal->toPlainText().contains(fromSetting));
  cliCompare->click();
  auto* cliStatus = cliWindow.findChild<QLineEdit*>("status-label");
  QVERIFY(cliStatus != nullptr);
  QTRY_VERIFY_WITH_TIMEOUT(
      cliStatus->text().startsWith(QStringLiteral("Comparison complete")), 5000);
  QVERIFY(readFile(cliTrace).contains(fromCli));
  QVERIFY(!readFile(settingTrace).contains(fromCli));
}

void UiTest::debugFlagEnablesDiagnosticsForLaunch() {
  QTemporaryDir settingsDir;
  QVERIFY(settingsDir.isValid());
  EnvGuard configEnv("XDG_CONFIG_HOME");
  EnvGuard stateEnv("XDG_STATE_HOME");
  qputenv("XDG_CONFIG_HOME", settingsDir.path().toUtf8());
  qputenv("XDG_STATE_HOME", settingsDir.path().toUtf8());
  {
    core::storage::Settings settings;
    settings.setValue(QStringLiteral("logging/timing"), false);
    settings.sync();
  }

  ui::MainWindow window;
  window.applyStartupOptions(app::StartupOptions{});
  QVERIFY(!core::perfEnabled());

  QString error;
  const auto options =
      app::StartupOptions::parse({QStringLiteral("qt-rsync"),
                                  QStringLiteral("--debug")}, &error);
  QVERIFY(error.isEmpty());
  QVERIFY(options.debug);
  window.applyStartupOptions(options);
  QVERIFY(core::perfEnabled());
  QPlainTextEdit* journal = nullptr;
  for (QPlainTextEdit* edit : window.findChildren<QPlainTextEdit*>()) {
    if (edit->objectName() != QStringLiteral("command-preview-label")) journal = edit;
  }
  QVERIFY(journal != nullptr);
  journal->clear();
  {
    core::ScopedPerf perf("test.phase");
  }
  QVERIFY2(journal->toPlainText().contains(QStringLiteral("test.phase")),
           qPrintable(journal->toPlainText()));
  // Applying plain options again restores the setting without writing it.
  window.applyStartupOptions(app::StartupOptions{});
  QVERIFY(!core::perfEnabled());
}

void UiTest::menusAndShortcutsAreWired() {
  ui::MainWindow window;
  window.show();
  QTest::qWait(10);
  const auto action = [&window](const QString& text) -> QAction* {
    for (QAction* candidate : window.findChildren<QAction*>()) {
      if (candidate->text() == text ||
          candidate->text().startsWith(text + QLatin1Char('\t'))) {
        return candidate;
      }
    }
    return nullptr;
  };
  QVERIFY(action(QStringLiteral("Compare only")) != nullptr);
  QVERIFY(action(QStringLiteral("Compare with overview")) != nullptr);
  QVERIFY(action(QStringLiteral("Normal")) != nullptr);
  QVERIFY(action(QStringLiteral("Undo Decision")) != nullptr);
  QVERIFY(action(QStringLiteral("Redo Decision")) != nullptr);

  QStringList menuTitles;
  for (QMenu* menu : window.menuBar()->findChildren<QMenu*>()) {
    menuTitles << menu->title();
  }
  QVERIFY(menuTitles.contains(QStringLiteral("File")));
  QVERIFY(menuTitles.contains(QStringLiteral("Edit")));
  QVERIFY(menuTitles.contains(QStringLiteral("View")));
  QVERIFY(menuTitles.contains(QStringLiteral("Decisions")));
  QVERIFY(menuTitles.contains(QStringLiteral("Help")));

  QSet<QString> shortcutKeys;
  for (QShortcut* shortcut : window.findChildren<QShortcut*>()) {
    shortcutKeys.insert(shortcut->key().toString());
  }
  for (Qt::Key key : {Qt::Key_F1, Qt::Key_F2, Qt::Key_F3, Qt::Key_F4,
                      Qt::Key_F5, Qt::Key_F6, Qt::Key_F7, Qt::Key_F8,
                      Qt::Key_F10, Qt::Key_F11, Qt::Key_F12}) {
    QVERIFY2(shortcutKeys.contains(QKeySequence(key).toString()),
             qPrintable(QStringLiteral("missing F-key shortcut %1").arg(
                 static_cast<int>(key))));
  }
  QVERIFY(!shortcutKeys.contains(QKeySequence(Qt::Key_F9).toString()));

  const auto byName = [&window](const QString& name) -> QToolButton* {
    for (QToolButton* tool : window.findChildren<QToolButton*>()) {
      if (tool->accessibleName() == name) return tool;
    }
    return nullptr;
  };
  QToolButton* profiles = byName(QStringLiteral("Manage Profiles"));
  QToolButton* logs = byName(QStringLiteral("Logs"));
  QToolButton* layouts = byName(QStringLiteral("Compare layout"));
  QVERIFY(profiles != nullptr && logs != nullptr && layouts != nullptr);
  const auto menuTexts = [](QMenu* menu) {
    QStringList texts;
    for (QAction* item : menu->actions()) texts << item->text();
    return texts;
  };
  QMetaObject::invokeMethod(profiles->menu(), "aboutToShow");
  const QStringList profileTexts = menuTexts(profiles->menu());
  for (const QString& expected :
       {QStringLiteral("Load...\tL"), QStringLiteral("Save\tS"),
        QStringLiteral("Edit...\tE"), QStringLiteral("Filters...\tF"),
        QStringLiteral("Save As...\tA"),
        QStringLiteral("Open profiles directory\tO"),
        QStringLiteral("New\tN")}) {
    QVERIFY2(profileTexts.contains(expected),
             qPrintable(expected + QStringLiteral(" missing in ") +
                        profileTexts.join(QLatin1Char('|'))));
  }
  QVERIFY(profileTexts.contains(QStringLiteral("Backups...\tB")) ||
          profileTexts.contains(QStringLiteral("Open backup location\tB")));
  const QStringList logTexts = menuTexts(logs->menu());
  for (const QString& expected :
       {QStringLiteral("Open journal log\tO"),
        QStringLiteral("Open rsync log\tR"),
        QStringLiteral("View journal log\tJ"),
        QStringLiteral("View rsync log\tV"),
        QStringLiteral("Clear logs...\tC"),
        QStringLiteral("Logging settings...\tS")}) {
    QVERIFY2(logTexts.contains(expected),
             qPrintable(expected + QStringLiteral(" missing in ") +
                        logTexts.join(QLatin1Char('|'))));
  }
  const QStringList layoutTexts = menuTexts(layouts->menu());
  for (const QString& expected :
       {QStringLiteral("Normal\tN"), QStringLiteral("Compare only\tC"),
        QStringLiteral("Compare with overview\tO"),
        QStringLiteral("Log viewer instead of comparison\tL")}) {
    QVERIFY2(layoutTexts.contains(expected),
             qPrintable(expected + QStringLiteral(" missing in ") +
                        layoutTexts.join(QLatin1Char('|'))));
  }
  // Single-key handling works while a button menu is open.
  layouts->menu()->popup(layouts->mapToGlobal(QPoint(0, layouts->height())));
  QTest::qWait(20);
  QVERIFY(layouts->menu()->isVisible());
  QTest::keyClick(layouts->menu(), Qt::Key_C);
  QTest::qWait(20);
  QVERIFY(!layouts->menu()->isVisible());
  auto* overview = window.findChild<ui::OverviewPane*>();
  QVERIFY(overview != nullptr && overview->isHidden());

  QToolButton* sync = nullptr;
  for (QToolButton* tool : window.findChildren<QToolButton*>()) {
    if (tool->accessibleName() == QStringLiteral("Synchronize")) sync = tool;
  }
  QVERIFY(sync != nullptr);
  QToolButton* preserve = nullptr;
  for (QToolButton* tool : window.findChildren<QToolButton*>()) {
    if (tool->text() == QStringLiteral("Preserve")) preserve = tool;
  }
  QVERIFY(preserve != nullptr);
  QVERIFY(preserve->isEnabled());
}

void UiTest::compareProgressShowsItemsFound() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString script = dir.path() + QStringLiteral("/rsync");
  QFile file(script);
  QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
  file.write("#!/bin/sh\n"
             "case \"$*\" in *--list-only*) exit 0 ;; esac\n"
             "i=0\n"
             "while [ $i -lt 1000 ]; do\n"
             "  printf '%s\\n' '>f+++++++++|qt-rsync|1|qt-rsync|2026-11-23|qt-rsync|docs/file$i.txt'\n"
             "  i=$((i+1))\n"
             "done\n"
             "sleep 2\n");
  file.close();
  QVERIFY(QFile::setPermissions(script, QFile::ReadOwner | QFile::WriteOwner |
                                           QFile::ExeOwner));
  const QByteArray oldPath = qgetenv("PATH");
  qputenv("PATH", (dir.path() + ':' + QString::fromLocal8Bit(oldPath)).toLocal8Bit());

  ui::MainWindow window;
  app::StartupOptions options;
  window.applyStartupOptions(options);
  const auto edits = QList<QLineEdit*>{window.findChild<QLineEdit*>("source-edit"),
                                       window.findChild<QLineEdit*>("destination-edit")};
  edits.at(0)->setText(gSrc);
  edits.at(1)->setText(gDst);
  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->text() == QLatin1String("Compare")) button->click();
  }
  auto* status = window.findChild<QLineEdit*>("status-label");
  QVERIFY(status != nullptr);
  const auto progressText = [status]() { return status->text(); };
  auto* progress = window.findChild<QProgressBar*>();
  QVERIFY(progress != nullptr);
  QTRY_VERIFY_WITH_TIMEOUT(!progressText().isEmpty(), 3000);
  QTRY_VERIFY_WITH_TIMEOUT(progressText().contains(QStringLiteral("1000 item(s) found")), 5000);
  QVERIFY(progress->isVisible() || progress->maximum() == 0);
  QTRY_VERIFY_WITH_TIMEOUT(status->text().startsWith(QStringLiteral("Comparison complete")), 8000);
  qputenv("PATH", oldPath);
}

void UiTest::journalEntriesHaveTimestamps() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString script = dir.path() + QStringLiteral("/rsync");
  QFile file(script);
  QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
  file.write("#!/bin/sh\n"
             "case \"$*\" in *--list-only*) exit 0 ;; esac\n"
             "printf '%s\\n' '>f+++++++++|qt-rsync|1|qt-rsync|2026-11-23|qt-rsync|docs/a.txt'\n");
  file.close();
  QVERIFY(QFile::setPermissions(script, QFile::ReadOwner | QFile::WriteOwner |
                                           QFile::ExeOwner));
  const QByteArray oldPath = qgetenv("PATH");
  qputenv("PATH", (dir.path() + ':' + QString::fromLocal8Bit(oldPath)).toLocal8Bit());

  ui::MainWindow window;
  app::StartupOptions options;
  window.applyStartupOptions(options);
  const auto edits = QList<QLineEdit*>{window.findChild<QLineEdit*>("source-edit"),
                                       window.findChild<QLineEdit*>("destination-edit")};
  edits.at(0)->setText(gSrc);
  edits.at(1)->setText(gDst);
  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->text() == QLatin1String("Compare")) button->click();
  }
  auto* status = window.findChild<QLineEdit*>("status-label");
  QTRY_VERIFY_WITH_TIMEOUT(status->text().startsWith(QStringLiteral("Comparison complete")), 8000);
  QPlainTextEdit* journal = nullptr;
  for (QPlainTextEdit* edit : window.findChildren<QPlainTextEdit*>()) {
    if (edit->objectName() != QStringLiteral("command-preview-label")) {
      journal = edit;
    }
  }
  QVERIFY(journal != nullptr);
  const QRegularExpression stamped(QStringLiteral("^\\d{2}:\\d{2}:\\d{2} "));
  const QStringList lines = journal->toPlainText().split('\n');
  int checked = 0;
  for (const QString& line : lines) {
    if (line.trimmed().isEmpty()) continue;
    // The command preview is a temporary journal entry: no timestamp and no
    // session-journal persistence.
    if (line.contains(QStringLiteral("rsync preview: $ "))) continue;
    QVERIFY2(stamped.match(line).hasMatch(), qPrintable(line));
    ++checked;
  }
  QVERIFY(checked > 4);
  qputenv("PATH", oldPath);
}

void UiTest::metadataListingStartsBeforeViewBuild() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString script = dir.path() + QStringLiteral("/rsync");
  QFile file(script);
  QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
  file.write("#!/bin/sh\n"
             "case \"$*\" in\n"
             "  *--dry-run*)\n"
             "    printf '%s\\n' "
             "'.d..tp.....|qt-rsync|4096|qt-rsync|2026-11-23|qt-rsync|docs/'\n"
             "    ;;\n"
             "  *--list-only*) sleep 1; printf '%s\\n' "
             "'drwxr-xr-x          4,096 2026/11/25 11:23:22 ./' ;;\n"
             "esac\n");
  file.close();
  QVERIFY(QFile::setPermissions(script, QFile::ReadOwner | QFile::WriteOwner |
                                           QFile::ExeOwner));
  const QByteArray oldPath = qgetenv("PATH");
  qputenv("PATH", (dir.path() + ':' + QString::fromLocal8Bit(oldPath)).toLocal8Bit());

  ui::MainWindow window;
  app::StartupOptions options;
  window.applyStartupOptions(options);
  const auto edits = QList<QLineEdit*>{window.findChild<QLineEdit*>("source-edit"),
                                       window.findChild<QLineEdit*>("destination-edit")};
  edits.at(0)->setText(gSrc);
  edits.at(1)->setText(gDst);
  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->text() == QLatin1String("Compare")) button->click();
  }
  auto* status = window.findChild<QLineEdit*>("status-label");
  QTRY_VERIFY_WITH_TIMEOUT(status->text().startsWith(QStringLiteral("Comparison complete")), 8000);

  QPlainTextEdit* journal = nullptr;
  for (QPlainTextEdit* edit : window.findChildren<QPlainTextEdit*>()) {
    if (edit->objectName() != QStringLiteral("command-preview-label")) journal = edit;
  }
  QVERIFY(journal != nullptr);
  const QString text = journal->toPlainText();
  const int listing = text.indexOf(QStringLiteral("$ rsync -r --list-only"));
  const int parse = text.indexOf(QStringLiteral("Compare parse:"));
  QVERIFY2(listing >= 0, qPrintable(text));
  QVERIFY2(parse >= 0, qPrintable(text));
  QVERIFY2(listing < parse, qPrintable(text));
  qputenv("PATH", oldPath);
}

void UiTest::journalCommandLinesAreOperationStarts() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString script = dir.path() + QStringLiteral("/rsync");
  QFile file(script);
  QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
  file.write("#!/bin/sh\n"
             "case \"$*\" in\n"
             "  *--dry-run*) printf '%s\\n' "
             "'.d..tp.....|qt-rsync|4096|qt-rsync|2026-11-23|qt-rsync|docs/' ;;\n"
             "  *--list-only*) printf '%s\\n' "
             "'drwxr-xr-x          4,096 2026/11/25 11:23:22 ./' ;;\n"
             "esac\n");
  file.close();
  QVERIFY(QFile::setPermissions(script, QFile::ReadOwner | QFile::WriteOwner |
                                           QFile::ExeOwner));
  const QByteArray oldPath = qgetenv("PATH");
  qputenv("PATH", (dir.path() + ':' + QString::fromLocal8Bit(oldPath)).toLocal8Bit());

  ui::MainWindow window;
  app::StartupOptions options;
  window.applyStartupOptions(options);
  const auto edits = QList<QLineEdit*>{window.findChild<QLineEdit*>("source-edit"),
                                       window.findChild<QLineEdit*>("destination-edit")};
  edits.at(0)->setText(gSrc);
  edits.at(1)->setText(gDst);
  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->text() == QLatin1String("Compare")) button->click();
  }
  auto* status = window.findChild<QLineEdit*>("status-label");
  QTRY_VERIFY_WITH_TIMEOUT(status->text().startsWith(QStringLiteral("Comparison complete")), 8000);

  QPlainTextEdit* journal = nullptr;
  for (QPlainTextEdit* edit : window.findChildren<QPlainTextEdit*>()) {
    if (edit->objectName() != QStringLiteral("command-preview-label")) journal = edit;
  }
  QVERIFY(journal != nullptr);
  QTextCursor cursor = journal->document()->find(QStringLiteral("$ rsync"));
  QVERIFY(!cursor.isNull());
  QCOMPARE(cursor.charFormat().foreground().color(), QColor(QStringLiteral("#D97706")));
  qputenv("PATH", oldPath);
}

void UiTest::decisionsTooltipIsInformative() {
  QVector<core::Change> changes;
  core::Change change;
  change.path = QStringLiteral("docs/a.txt");
  change.action = core::Action::UpdateMetadata;
  change.kind = core::Kind::File;
  change.size = 1024;
  change.itemizedCode = QStringLiteral(".f...p.....");
  change.modifiedTime = QStringLiteral("2026-11-23-11:23:22");
  changes.append(change);

  core::Change dir;
  dir.path = QStringLiteral("docs");
  dir.action = core::Action::UpdateMetadata;
  dir.kind = core::Kind::Directory;
  dir.itemizedCode = QStringLiteral(".d..t......");
  dir.modifiedTime = QStringLiteral("2026-11-23-11:23:22");
  changes.append(dir);

  core::Change child;
  child.path = QStringLiteral("docs/b.txt");
  child.action = core::Action::Create;
  child.kind = core::Kind::File;
  child.size = 2;
  child.itemizedCode = QStringLiteral(">f+++++++++");
  changes.append(child);

  ui::ComparisonView view;
  view.setChanges(changes);
  auto& store = view.store();
  const auto found = store.path_to_id.find("docs/a.txt");
  QVERIFY(found != store.path_to_id.end());
  const int id = found->second;
  store.dest_times.resize(store.paths.size());
  store.dest_times[id] = "2026-11-24-10:10:10";

  model::TableModel decisions(&store, 1);
  const QModelIndex index = decisions.index(store.row_of_id.at(id), 4);
  const QString tip = decisions.data(index, Qt::ToolTipRole).toString();
  QCOMPARE(tip.count(QStringLiteral("docs/a.txt")), 1);
  QVERIFY(tip.contains(QStringLiteral("Status: metadata")));
  QVERIFY(tip.contains(QStringLiteral("Changed: permissions")));
  QVERIFY(tip.contains(QStringLiteral("Modified:")));
  QVERIFY(tip.contains(QStringLiteral("source 2026-11-23-11:23:22")));
  QVERIFY(tip.contains(QStringLiteral("destination 2026-11-24-10:10:10")));

  const auto dirFound = store.path_to_id.find("docs");
  QVERIFY(dirFound != store.path_to_id.end());
  const int dirId = dirFound->second;
  const QModelIndex dirIndex = decisions.index(store.row_of_id.at(dirId), 4);
  const QString dirTip = decisions.data(dirIndex, Qt::ToolTipRole).toString();
  QVERIFY(dirTip.contains(QStringLiteral("Status: metadata")));
  QVERIFY(dirTip.contains(QStringLiteral("Changed: modification time")));
  QVERIFY(dirTip.contains(QStringLiteral("Modified:")));

  QCOMPARE(decisions.headerData(4, Qt::Horizontal, Qt::DisplayRole)
               .toString()
               .trimmed(),
           QStringLiteral("🠲"));
  QVERIFY(decisions.headerData(4, Qt::Horizontal, Qt::DecorationRole)
              .value<QIcon>()
              .isNull());
  QVERIFY(!decisions.headerData(4, Qt::Horizontal, Qt::FontRole)
               .value<QFont>()
               .bold());
  store.modified_decisions = 1;
  QCOMPARE(decisions.headerData(4, Qt::Horizontal, Qt::DisplayRole)
               .toString()
               .trimmed(),
           QStringLiteral("🠲"));
  QVERIFY(decisions.headerData(4, Qt::Horizontal, Qt::FontRole)
              .value<QFont>()
              .bold());
  QCOMPARE(decisions.headerData(4, Qt::Horizontal, Qt::ForegroundRole)
               .value<QColor>(),
           QColor(QStringLiteral("#EA580C")));
  QVERIFY(decisions.headerData(4, Qt::Horizontal, Qt::ToolTipRole)
              .toString()
              .contains(QStringLiteral("State: changed — 1 decision(s)")));
}

void UiTest::useAsLocationDialogChoices() {
  ui::UseAsLocationDialog dialog(QStringLiteral("docs"),
                                 QStringLiteral("/src/"),
                                 QStringLiteral("/dst/"));
  auto buttons = dialog.findChildren<QPushButton*>();
  QStringList labels;
  for (QPushButton* button : buttons) labels.append(button->text());
  QVERIFY(labels.contains(QStringLiteral("Use as Both")));
  QVERIFY(!labels.contains(QStringLiteral("Use as Source")));
  QVERIFY(!labels.contains(QStringLiteral("Use as Destination")));
  QVERIFY(labels.contains(QStringLiteral("Cancel")));
  QVERIFY(dialog.updateFilters());
}

void UiTest::useAsLocationMakesComparisonStale() {
  ui::MainWindow window;
  app::StartupOptions options;
  window.applyStartupOptions(options);
  const auto edits = QList<QLineEdit*>{window.findChild<QLineEdit*>("source-edit"),
                                       window.findChild<QLineEdit*>("destination-edit")};
  edits.at(0)->setText(gSrc + QLatin1Char('/'));
  edits.at(1)->setText(gDst + QLatin1Char('/'));

  QTimer::singleShot(0, [&window]() {
    auto* dialog = window.findChild<ui::UseAsLocationDialog*>();
    if (dialog == nullptr) return;
    QPushButton* both = nullptr;
    for (QPushButton* button : dialog->findChildren<QPushButton*>()) {
      if (button->text() == QStringLiteral("Use as Both")) both = button;
    }
    if (both == nullptr) return;
    auto* filters = dialog->findChild<QCheckBox*>();
    if (filters != nullptr) filters->setChecked(true);
    both->click();
  });
  const bool invoked = QMetaObject::invokeMethod(
      &window, "useAsLocation", Q_ARG(QString, QStringLiteral("docs")));
  QVERIFY(invoked);
  QCOMPARE(edits.at(0)->text(), gSrc + QStringLiteral("/docs/"));
  QCOMPARE(edits.at(1)->text(), gDst + QStringLiteral("/docs/"));
  // No comparison yet, so nothing is stale; the status says what to do.
  auto* status = window.findChild<QLineEdit*>("status-label");
  QVERIFY2(status->text().startsWith(QStringLiteral("Locations changed to docs.")),
           qPrintable(status->text()));
}

void UiTest::syncIsDisabledOnStartup() {
  ui::MainWindow window;
  window.show();
  QTest::qWait(10);
  QAbstractButton* syncButton = nullptr;
  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->text() == QStringLiteral("Synchronize")) syncButton = button;
  }
  QVERIFY(syncButton != nullptr);
  QVERIFY(!syncButton->isEnabled());
  QAction* syncAction = nullptr;
  for (QAction* action : window.findChildren<QAction*>()) {
    if (action->text() == QStringLiteral("Synchronize...")) syncAction = action;
  }
  QVERIFY(syncAction != nullptr);
  QVERIFY(!syncAction->isEnabled());
}

void UiTest::invertedClicksCoverStateCombinations() {
  ui::ActionFilterBar bar;
  const auto box = [&bar](const QString& name) {
    return bar.findChild<QCheckBox*>(name);
  };
  const auto ctrlClick = [](QCheckBox* target) {
    QPointF point(5, 5);
    QMouseEvent press(QEvent::MouseButtonPress, point, point, Qt::LeftButton,
                      Qt::LeftButton, Qt::ControlModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, point, point, Qt::LeftButton,
                        Qt::NoButton, Qt::ControlModifier);
    QApplication::sendEvent(target, &press);
    QApplication::sendEvent(target, &release);
  };
  const auto allActions = [&bar]() {
    for (int action = 0; action < 5; ++action) {
      if (!bar.actionVisible(action)) return false;
    }
    return true;
  };
  QCheckBox* excluded = box(QStringLiteral("excluded-checkbox"));
  QCheckBox* create = box(QStringLiteral("create-checkbox"));
  QCheckBox* update = box(QStringLiteral("update-checkbox"));
  QVERIFY(excluded != nullptr && create != nullptr && update != nullptr);

  ctrlClick(create);
  QVERIFY(bar.actionVisible(0));
  for (int action = 1; action < 5; ++action) QVERIFY(!bar.actionVisible(action));
  ctrlClick(create);
  QVERIFY(allActions());

  // Ctrl+click on an action that is currently off restores all actions.
  ctrlClick(create);
  QVERIFY(!bar.actionVisible(1));
  ctrlClick(update);
  QVERIFY(allActions());

  // An action solo followed by ctrl+click excluded still selects only
  // excluded, and a second inverted click restores the default bar.
  ctrlClick(create);
  ctrlClick(excluded);
  QVERIFY(bar.showExcluded());
  QVERIFY(!allActions());
  ctrlClick(excluded);
  QVERIFY(!bar.showExcluded());
  QVERIFY(allActions());

  // A plain click still toggles, and reset clears the auxiliary toggles.
  QVERIFY(create->isChecked());
  QTest::mouseClick(create, Qt::LeftButton);
  QVERIFY(!bar.actionVisible(0));
  bar.toggleUnchanged();
  QVERIFY(bar.showUnchanged());
  bar.resetDefaults();
  QVERIFY(allActions());
  QVERIFY(!bar.showUnchanged());
  QVERIFY(!bar.showExcluded());
}

void UiTest::pathFiltersAndGlobsMatchVisibleRows() {
  QVector<core::Change> changes;
  const auto add = [&changes](const QString& path, core::Action action,
                              core::Kind kind) {
    core::Change change;
    change.path = path;
    change.action = action;
    change.kind = kind;
    change.modifiedTime = QStringLiteral("2026-11-23-11:23:22");
    changes.append(change);
  };
  add(QStringLiteral("docs/a.txt"), core::Action::UpdateContent, core::Kind::File);
  add(QStringLiteral("docs/sub/b.txt"), core::Action::UpdateContent, core::Kind::File);
  add(QStringLiteral("docs.txt"), core::Action::UpdateContent, core::Kind::File);
  add(QStringLiteral("pics/c.jpg"), core::Action::UpdateContent, core::Kind::File);

  auto visiblePaths = [](const model::DataStore& store) {
    QStringList paths;
    for (int id : store.visible) {
      if (id >= 0 && id < static_cast<int>(store.paths.size())) {
        paths.append(QString::fromStdString(store.paths[id]));
      }
    }
    return paths;
  };
  const auto build = [&changes](const QString& pattern, bool glob,
                                bool dirsOnly) {
    model::DataStore store;
    qt_rsync::model::loadChanges(store, changes);
    store.pattern = pattern.toLower().toStdString();
    store.pattern_glob = glob;
    store.dirs_only = dirsOnly;
    store.rebuild_visible();
    return store;
  };

  auto store = build(QStringLiteral("docs/"), false, false);
  auto paths = visiblePaths(store);
  QVERIFY(paths.contains(QStringLiteral("docs/a.txt")));
  QVERIFY(paths.contains(QStringLiteral("docs/sub/b.txt")));
  QVERIFY(!paths.contains(QStringLiteral("docs.txt")));
  QVERIFY(!paths.contains(QStringLiteral("pics/c.jpg")));

  store = build(QStringLiteral("docs"), false, false);
  paths = visiblePaths(store);
  QVERIFY(paths.contains(QStringLiteral("docs.txt")));

  store = build(QStringLiteral("*.jpg"), true, false);
  paths = visiblePaths(store);
  QVERIFY(paths.contains(QStringLiteral("pics/c.jpg")));
  QVERIFY(!paths.contains(QStringLiteral("docs/a.txt")));

  store = build(QString(), false, true);
  paths = visiblePaths(store);
  QVERIFY(paths.contains(QStringLiteral("docs")));
  QVERIFY(!paths.contains(QStringLiteral("docs/a.txt")));
}

void UiTest::startupActionStatesMatchPython() {
  ui::MainWindow window;
  window.show();
  QTest::qWait(10);
  const auto findAction = [&window](const QString& text) {
    for (QAction* action : window.findChildren<QAction*>()) {
      if (action->text() == text ||
          action->text().startsWith(text + QLatin1Char('\t'))) {
        return action;
      }
    }
    return static_cast<QAction*>(nullptr);
  };
  QAction* undo = findAction(QStringLiteral("Undo Decision"));
  QAction* redo = findAction(QStringLiteral("Redo Decision"));
  QVERIFY(undo != nullptr && redo != nullptr);
  QVERIFY(!undo->isEnabled());
  QVERIFY(!redo->isEnabled());
  // Verify is in the review dialog; the menu opens it with F8.
  QVERIFY(findAction(QStringLiteral("Verify Decisions")) == nullptr);
  QAction* sync = findAction(QStringLiteral("Synchronize..."));
  QVERIFY(sync != nullptr);
  QVERIFY(!sync->isEnabled());
  QCOMPARE(sync->shortcut(), QKeySequence(Qt::Key_F8));
}

void UiTest::journalSeverityColoursMatchPython() {
  ui::MainWindow window;
  window.show();
  QTest::qWait(10);
  QPlainTextEdit* journal = nullptr;
  for (QPlainTextEdit* edit : window.findChildren<QPlainTextEdit*>()) {
    if (edit->objectName() != QStringLiteral("command-preview-label")) journal = edit;
  }
  QVERIFY(journal != nullptr);
  journal->clear();
  const auto append = [&window](const QString& line) {
    QVERIFY(QMetaObject::invokeMethod(
        &window, "appendJournalLine", Q_ARG(QString, line)));
  };
  append(QStringLiteral("warning message"));
  append(QStringLiteral("error message"));
  append(QStringLiteral("comparison complete"));
  append(QStringLiteral("$ rsync --dry-run -- /src/ /dst/"));
  append(QStringLiteral(">f+++++++++ created.txt"));
  append(QStringLiteral(".f...p..... metadata.txt"));
  append(QStringLiteral("*deleting  old.txt"));
  append(QStringLiteral("backed up a.txt to a.txt~"));
  append(QStringLiteral("found tree basis: old/a.txt => a.txt (copy)"));
  append(QStringLiteral("      500  50%  1.00MB/s    0:00:01 (xfr#1, to-chk=1/2)"));
  append(QStringLiteral("Remote rsync --fuzzy-tree: supported"));
  append(QStringLiteral("Remote rsync --fuzzy-tree: not supported"));
  append(QStringLiteral("Remote rsync --fuzzy-tree-extended: supported"));
  append(QStringLiteral("Remote rsync --fuzzy-tree-link: supported"));
  append(QStringLiteral(
      "Remote rsync lacks --fuzzy-tree-link; repeating without inode sharing."));
  const auto colourOf = [journal](int row) {
    QTextBlock block = journal->document()->findBlockByNumber(row);
    QTextBlock::iterator it = block.begin();
    QString colour;
    while (!it.atEnd()) {
      const QTextFragment fragment = it.fragment();
      if (fragment.isValid() && !fragment.text().trimmed().isEmpty()) {
        colour = fragment.charFormat().foreground().color().name().toLower();
      }
      ++it;
    }
    return colour;
  };
  QVERIFY(!colourOf(0).isEmpty());
  QVERIFY(colourOf(0) != colourOf(1));
  QCOMPARE(colourOf(3), QStringLiteral("#d97706"));
  // Itemized action, delete, backup, tree-basis and progress lines borrow
  // the log viewer's colouring instead of falling back to plain text.
  QCOMPARE(colourOf(4), QStringLiteral("#208020"));
  QCOMPARE(colourOf(5), QStringLiteral("#7c3aed"));
  QCOMPARE(colourOf(6), QStringLiteral("#ef4444"));
  QVERIFY(colourOf(7) != colourOf(8));
  const QColor darkCheck = journal->palette().color(QPalette::Base);
  const bool dark =
      (darkCheck.red() * 299 + darkCheck.green() * 587 +
       darkCheck.blue() * 114) / 255 < 128;
  QCOMPARE(colourOf(7), QString(dark ? "#f472b6" : "#db2777"));
  QCOMPARE(colourOf(8), QString(dark ? "#60a5fa" : "#2563eb"));
  QCOMPARE(colourOf(9), QString(dark ? "#9ca3af" : "#6b7280"));
  QCOMPARE(colourOf(10), QStringLiteral("#15803d"));
  QCOMPARE(colourOf(11), QStringLiteral("#b45309"));
  QCOMPARE(colourOf(12), QStringLiteral("#15803d"));
  QCOMPARE(colourOf(13), QStringLiteral("#15803d"));
  QCOMPARE(colourOf(14), QStringLiteral("#b45309"));
  QTextBlock progressBlock = journal->document()->findBlockByNumber(9);
  QTextBlock::iterator progressIt = progressBlock.begin();
  bool progressItalic = false;
  while (!progressIt.atEnd()) {
    if (progressIt.fragment().isValid() &&
        progressIt.fragment().text().contains(QStringLiteral("to-chk="))) {
      progressItalic = progressIt.fragment().charFormat().fontItalic();
    }
    ++progressIt;
  }
  QVERIFY(progressItalic);
}

void UiTest::journalTimestampsAreFadedAndRounded() {
  ui::MainWindow window;
  window.show();
  QTest::qWait(10);
  QPlainTextEdit* journal = nullptr;
  for (QPlainTextEdit* edit : window.findChildren<QPlainTextEdit*>()) {
    if (edit->objectName() != QStringLiteral("command-preview-label")) journal = edit;
  }
  QVERIFY(journal != nullptr);
  journal->clear();
  QVERIFY(QMetaObject::invokeMethod(
      &window, "appendJournalLine", Q_ARG(QString, QStringLiteral("message"))));
  const QTextBlock block = journal->document()->firstBlock();
  QVERIFY(QRegularExpression(QStringLiteral("^\\d{2}:\\d{2}:\\d{2} message$"))
              .match(block.text())
              .hasMatch());
  QTextBlock::iterator it = block.begin();
  QVERIFY(!it.atEnd());
  const QColor stampColour = it.fragment().charFormat().foreground().color();
  ++it;
  QVERIFY(!it.atEnd());
  const QColor messageColour = it.fragment().charFormat().foreground().color();
  QVERIFY(stampColour != messageColour);
}

void UiTest::journalNextOperationScrollsToTop() {
  ui::MainWindow window;
  window.show();
  QTest::qWait(10);
  QPlainTextEdit* journal = nullptr;
  for (QPlainTextEdit* edit : window.findChildren<QPlainTextEdit*>()) {
    if (edit->objectName() != QStringLiteral("command-preview-label")) journal = edit;
  }
  QVERIFY(journal != nullptr);
  journal->clear();
  const auto append = [&window](const QString& line) {
    QVERIFY(QMetaObject::invokeMethod(
        &window, "appendJournalLine", Q_ARG(QString, line)));
  };
  for (int i = 0; i < 50; ++i) append(QStringLiteral("filler %1").arg(i));
  append(QStringLiteral("$ op one"));
  for (int i = 0; i < 50; ++i) append(QStringLiteral("detail %1").arg(i));
  append(QStringLiteral("$ op two"));
  for (int i = 0; i < 50; ++i) append(QStringLiteral("tail %1").arg(i));
  QTest::qWait(10);

  auto* start = window.findChild<QToolButton*>(QStringLiteral("journal-start"));
  auto* next =
      window.findChild<QToolButton*>(QStringLiteral("journal-next-operation"));
  QVERIFY(start != nullptr && next != nullptr);
  auto* bar = journal->verticalScrollBar();
  QVERIFY(bar != nullptr);
  QVERIFY(bar->maximum() > 0);

  const auto checkTop = [journal, bar](const QString& marker) {
    const QTextBlock block = journal->textCursor().block();
    QVERIFY2(block.text().contains(marker), qPrintable(block.text()));
    QVERIFY2(bar->value() == block.firstLineNumber() ||
                 bar->value() == bar->maximum(),
             qPrintable(QStringLiteral("bar=%1 line=%2")
                            .arg(bar->value())
                            .arg(block.firstLineNumber())));
  };

  start->click();
  next->click();
  checkTop(QStringLiteral("$ op one"));
  next->click();
  checkTop(QStringLiteral("$ op two"));
}

void UiTest::journalHeaderJumpsBetweenOperations() {
  ui::MainWindow window;
  window.show();
  QTest::qWait(10);
  QPlainTextEdit* journal = nullptr;
  for (QPlainTextEdit* edit : window.findChildren<QPlainTextEdit*>()) {
    if (edit->objectName() != QStringLiteral("command-preview-label")) journal = edit;
  }
  QVERIFY(journal != nullptr);
  journal->clear();
  const auto append = [&window](const QString& line) {
    QVERIFY(QMetaObject::invokeMethod(
        &window, "appendJournalLine", Q_ARG(QString, line)));
  };
  append(QStringLiteral("intro"));
  append(QStringLiteral("$ op one"));
  append(QStringLiteral("detail"));
  append(QStringLiteral("$ op two"));
  append(QStringLiteral("STATE comparing"));
  append(QStringLiteral("$ op three"));

  auto* start = window.findChild<QToolButton*>(QStringLiteral("journal-start"));
  auto* end = window.findChild<QToolButton*>(QStringLiteral("journal-end"));
  auto* previous =
      window.findChild<QToolButton*>(QStringLiteral("journal-prev-operation"));
  auto* next =
      window.findChild<QToolButton*>(QStringLiteral("journal-next-operation"));
  QVERIFY(start != nullptr && end != nullptr && previous != nullptr &&
          next != nullptr);
  const auto current = [journal]() {
    return journal->textCursor().block().text();
  };

  start->click();
  QVERIFY(current().contains(QStringLiteral("intro")));
  // New output must not pull the cursor back to the end while the user is
  // reading an earlier operation.
  append(QStringLiteral("new output while reading"));
  QVERIFY(current().contains(QStringLiteral("intro")));
  next->click();
  QVERIFY(current().contains(QStringLiteral("$ op one")));
  next->click();
  QVERIFY(current().contains(QStringLiteral("$ op two")));
  previous->click();
  QVERIFY(current().contains(QStringLiteral("$ op one")));
  next->click();
  QVERIFY(current().contains(QStringLiteral("$ op two")));
  next->click();
  QVERIFY(current().contains(QStringLiteral("$ op three")));
  end->click();
  QVERIFY(current().contains(QStringLiteral("new output while reading")));
  next->click();
  QVERIFY(current().contains(QStringLiteral("new output while reading")));
}

void UiTest::staleRootTooltipAndContextMenuActions() {
  ui::ComparisonView view;
  view.setChanges(fileChanges({QStringLiteral("docs/a.txt"),
                               QStringLiteral("docs/b.txt")}));
  view.setStale(true);
  auto& store = view.store();
  const auto rootIt = store.path_to_id.find(model::DataStore::root_path());
  QVERIFY(rootIt != store.path_to_id.end());
  model::TableModel sourceModel(&store, 0);
  const QModelIndex rootIndex =
      sourceModel.index(store.row_of_id.at(rootIt->second), 0);
  QVERIFY(sourceModel.data(rootIndex, Qt::ToolTipRole)
              .toString()
              .contains(QStringLiteral("stale comparison")));
  view.setStale(false);

  auto* sourceView = comparisonPanes(view).at(0);
  QVERIFY(sourceView != nullptr);
  view.show();
  QTest::qWait(10);
  QStringList labels;
  QTimer::singleShot(0, [&labels]() {
    auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
    if (menu == nullptr) return;
    for (QAction* action : menu->actions()) labels.append(action->text());
    menu->close();
  });
  QVERIFY(QMetaObject::invokeMethod(
      &view, "showContextMenu", Q_ARG(int, 0), Q_ARG(QPoint, QPoint(30, 30))));
  for (const QString& expected : {QStringLiteral("Copy Path\tP"),
                                  QStringLiteral("Copy Filename\tF"),
                                  QStringLiteral("Copy Relative Path\tR"),
                                  QStringLiteral("Open Directory\tD"),
                                  QStringLiteral("Use as Source/Destination..."),
                                  QStringLiteral("Exclude via Filter\tX"),
                                  QStringLiteral("Delete on Destination\tDel"),
                                  QStringLiteral("Collapse All Folders\tC"),
                                  QStringLiteral("Expand All Folders\tE")}) {
    QVERIFY2(labels.contains(expected), qPrintable(expected));
  }
}

void UiTest::dialogRoundTripsCoverPortedFields() {
  ui::SettingsDialog settings;
  auto* settingsTabs = settings.findChild<QTabWidget*>();
  QVERIFY(settingsTabs != nullptr);
  QStringList settingsTitles;
  for (int index = 0; index < settingsTabs->count(); ++index) {
    settingsTitles.append(settingsTabs->tabText(index));
  }
  QCOMPARE(settingsTitles,
           QStringList({QStringLiteral("General"), QStringLiteral("Logging"),
                        QStringLiteral("Tools"), QStringLiteral("Advanced")}));
  auto* settingsButtons = settings.findChild<QDialogButtonBox*>();
  QVERIFY(settingsButtons != nullptr);
  QVERIFY(settingsButtons->standardButtons() & QDialogButtonBox::Ok);
  QVERIFY(settingsButtons->standardButtons() & QDialogButtonBox::Cancel);
  auto* sound = settings.findChild<QCheckBox*>();
  QVERIFY(sound != nullptr);
  const bool initialSound = sound->isChecked();
  sound->setChecked(!initialSound);
  QCOMPARE(sound->isChecked(), !initialSound);

  core::SyncProfile profile;
  profile.name = QStringLiteral("example");
  profile.source = core::parseEndpoint(gSrc + QLatin1Char('/'));
  profile.destination = core::parseEndpoint(gDst + QLatin1Char('/'));
  ui::ProfileEditorDialog editor(profile);
  auto* editorTabs = editor.findChild<QTabWidget*>();
  QVERIFY(editorTabs != nullptr);
  QStringList editorTitles;
  for (int index = 0; index < editorTabs->count(); ++index) {
    editorTitles.append(editorTabs->tabText(index));
  }
  QCOMPARE(editorTitles,
           QStringList({QStringLiteral("Options"), QStringLiteral("Preservation"),
                        QStringLiteral("Backup"), QStringLiteral("Filters")}));
  QCOMPARE(editor.profile().name, QStringLiteral("example"));

  QVector<core::Change> changes = fileChanges({QStringLiteral("a.txt")});
  core::Decisions decisions;
  const auto plan = core::buildExecutionPlan(profile, changes, decisions);
  ui::SyncDialog sync(profile, plan, QStringLiteral("/tmp/rules"));
  QCOMPARE(sync.windowTitle(), QStringLiteral("Review synchronization"));
  auto* synchronizeNow = sync.findChild<QPushButton*>(QStringLiteral("synchronize-button"));
  QVERIFY(synchronizeNow != nullptr);
  QVERIFY(synchronizeNow->isEnabled());
  QCOMPARE(synchronizeNow->text(), QStringLiteral("Synchronize Now"));
  const QString allText = sync.findChildren<QLabel*>().size() > 0
                              ? sync.findChildren<QLabel*>().first()->text()
                              : QString();
  QVERIFY(sync.findChildren<QPlainTextEdit*>().size() >= 2);
  QVERIFY(allText.contains(QStringLiteral("fingerprint")));
  auto* stats = sync.findChild<QTableWidget*>();
  QVERIFY(stats == nullptr ||
          stats->rowCount() >= 0);  // dialog uses a grid, not a table
}

void UiTest::goldenScreenshotsAreValidImages() {
  const QString root = QStringLiteral(QT_RSYNC_SOURCE_DIR);
  for (const QString& name : {QStringLiteral("main-window.png"),
                              QStringLiteral("settings-dialog.png"),
                              QStringLiteral("sync-dialog.png")}) {
    const QString path = root + QStringLiteral("/resources/") + name;
    QVERIFY2(QFile::exists(path), qPrintable(path));
    QPixmap pixmap(path);
    QVERIFY2(!pixmap.isNull(), qPrintable(path));
    QVERIFY(pixmap.width() > 100 && pixmap.height() > 100);
  }
}

void UiTest::exitSavePromptOffersSaveAs() {
  QWidget parent;
  QStringList labels;
  QTimer::singleShot(0, [&labels]() {
    for (QWidget* widget : QApplication::topLevelWidgets()) {
      auto* box = qobject_cast<QMessageBox*>(widget);
      if (box == nullptr || !box->isVisible()) continue;
      for (QAbstractButton* button : box->buttons()) labels.append(button->text());
      for (QAbstractButton* button : box->buttons()) {
        if (button->text() == QStringLiteral("Save As...")) {
          button->click();
          return;
        }
      }
    }
  });
  const auto choice =
      ui::MainWindow::askSaveProfile(&parent, QStringLiteral("Changed: Filters"), true);
  QCOMPARE(choice, ui::MainWindow::SaveChoice::SaveAs);
  QVERIFY(labels.contains(QStringLiteral("Save")));
  QVERIFY(labels.contains(QStringLiteral("Save As...")));
  QVERIFY(labels.contains(QStringLiteral("Don't Save")));
  QVERIFY(labels.contains(QStringLiteral("Cancel")));
}

void UiTest::exitPromptCancelReturnsCancel() {
  QWidget parent;
  QTimer::singleShot(0, []() {
    for (QWidget* widget : QApplication::topLevelWidgets()) {
      auto* box = qobject_cast<QMessageBox*>(widget);
      if (box == nullptr || !box->isVisible()) continue;
      for (QAbstractButton* button : box->buttons()) {
        if (button->text() == QLatin1String("Cancel")) {
          button->click();
          return;
        }
      }
    }
  });
  const auto choice =
      ui::MainWindow::askSaveProfile(&parent, QStringLiteral("Changed: Filters"), true);
  QCOMPARE(choice, ui::MainWindow::SaveChoice::Cancel);
}

void UiTest::headerMenuTogglesExactSections() {
  ui::ComparisonView view;
  view.setChanges(fileChanges({QStringLiteral("a.txt")}));
  auto tables = comparisonPanes(view);
  QCOMPARE(tables.size(), 3);

  const auto toggle = [&view](int pane, const QString& label) -> QPair<QStringList, QStringList> {
    QStringList labels;
    QStringList enabled;
    QTimer::singleShot(15, [&labels, &enabled, label]() {
      auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
      if (menu == nullptr) return;
      for (QAction* action : menu->actions()) {
        labels.append(action->text());
        if (action->isEnabled()) enabled.append(action->text());
        if (action->text() == label && action->isEnabled()) action->trigger();
      }
      menu->close();
    });
    if (!QMetaObject::invokeMethod(
            &view, "showHeaderMenu", Q_ARG(int, pane), Q_ARG(QPoint, QPoint(0, 0)))) {
      return qMakePair(labels, enabled);
    }
    return qMakePair(labels, enabled);
  };

  auto result = toggle(0, QStringLiteral("Items"));
  QVERIFY(result.first.contains(QStringLiteral("Item")));
  QVERIFY(result.second.contains(QStringLiteral("Items")));
  QVERIFY(tables[0]->isColumnHidden(1));
  toggle(0, QStringLiteral("Items"));
  QVERIFY(!tables[0]->isColumnHidden(1));

  // The decisions pane exposes only its Decisions column; the destination
  // pane maps the same menu entries onto its own column indices.
  for (int column : {0, 1, 2, 3, 5, 6, 7, 8, 9, 10}) {
    QVERIFY(tables[1]->isColumnHidden(column));
  }
  QVERIFY(!tables[1]->horizontalHeader()->isSectionHidden(4));
  QVERIFY(!tables[2]->horizontalHeader()->isSectionHidden(5));
  QVERIFY(tables[2]->horizontalHeader()->isSectionHidden(10));
}

void UiTest::contextMenuOpenActionsFollowEndpointKind() {
  ui::ComparisonView view;
  view.setChanges(fileChanges({QStringLiteral("docs/a.txt")}));
  view.setRootNames(QStringLiteral("src-root"), QStringLiteral("dst-root"),
                    true, true);
  auto& store = view.store();
  const auto rootIt = store.path_to_id.find(model::DataStore::root_path());
  QVERIFY(rootIt != store.path_to_id.end());
  model::TableModel sourceModel(&store, 0);
  const QModelIndex rootIndex =
      sourceModel.index(store.row_of_id.at(rootIt->second), 0);
  QCOMPARE(sourceModel.data(rootIndex, Qt::DisplayRole).toString(),
           QStringLiteral("src-root"));
  model::TableModel destModel(&store, 2);
  const QModelIndex destRoot =
      destModel.index(store.row_of_id.at(rootIt->second), 0);
  QCOMPARE(destModel.data(destRoot, Qt::DisplayRole).toString(),
           QStringLiteral("dst-root"));

  const auto menuAt = [&view, &store](const QString& path) {
    QStringList labels;
    QTimer::singleShot(15, [&labels]() {
      auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
      if (menu == nullptr) return;
      for (QAction* action : menu->actions()) labels.append(action->text());
      menu->close();
    });
    const auto it = store.path_to_id.find(path.toStdString());
    const int row = it == store.path_to_id.end() ? 0 : store.row_of_id.at(it->second);
    QMetaObject::invokeMethod(&view, "showContextMenu", Q_ARG(int, 0),
                              Q_ARG(QPoint, QPoint(30, row * 22 + 11)));
    return labels;
  };

  const QStringList fileMenu = menuAt(QStringLiteral("docs/a.txt"));
  QVERIFY(fileMenu.contains(QStringLiteral("Open File\tO")));
  const int openFile = fileMenu.indexOf(QStringLiteral("Open File\tO"));
  QVERIFY(openFile >= 0 && openFile + 1 < fileMenu.size());
  QCOMPARE(fileMenu.at(openFile + 1),
           QStringLiteral("Open File in a Directory\tD"));
  QVERIFY(menuAt(QStringLiteral("docs"))
              .contains(QStringLiteral("Open Directory\tD")));
  view.setRootNames(QStringLiteral("src-root"), QStringLiteral("dst-root"),
                    false, true);
  QVERIFY(!menuAt(QStringLiteral("docs"))
               .contains(QStringLiteral("Open Directory\tD")));
  QVERIFY(!menuAt(QStringLiteral("docs/a.txt"))
               .contains(QStringLiteral("Open File\tO")));
}

void UiTest::cellRolesAndPresenceMatchPython() {
  QVector<core::Change> changes;
  const auto add = [&changes](const QString& path, core::Action action,
                              core::Kind kind, qlonglong size) {
    core::Change change;
    change.path = path;
    change.action = action;
    change.kind = kind;
    change.size = size;
    change.modifiedTime = QStringLiteral("2026-11-23-11:23:22");
    changes.append(change);
  };
  add(QStringLiteral("new.txt"), core::Action::Create, core::Kind::File, 12345);
  add(QStringLiteral("gone.txt"), core::Action::Delete, core::Kind::File, 99);
  add(QStringLiteral("extra.txt"), core::Action::DestinationOnly,
      core::Kind::File, 77);
  add(QStringLiteral("link"), core::Action::UpdateContent,
      core::Kind::Symlink, 0);

  ui::ComparisonView view;
  view.setChanges(changes);
  auto& store = view.store();
  model::TableModel source(&store, 0);
  model::TableModel destination(&store, 2);
  const auto cell = [&store](model::TableModel& model, const QString& path,
                             int column) {
    const auto it = store.path_to_id.find(path.toStdString());
    if (it == store.path_to_id.end()) return QVariant();
    const int row = store.row_of_id.at(it->second);
    return model.data(model.index(row, column), Qt::DisplayRole);
  };
  QVERIFY(cell(source, QStringLiteral("new.txt"), 0).isValid());
  QVERIFY(!cell(destination, QStringLiteral("new.txt"), 0).isValid());
  QVERIFY(!cell(source, QStringLiteral("gone.txt"), 0).isValid());
  QVERIFY(cell(destination, QStringLiteral("gone.txt"), 0).isValid());
  QVERIFY(cell(destination, QStringLiteral("extra.txt"), 0).isValid());
  QCOMPARE(cell(source, QStringLiteral("new.txt"), 9).toLongLong(), 12345LL);
  QVERIFY(cell(source, QStringLiteral("new.txt"), 10).toString().isEmpty());

  const auto it = store.path_to_id.find(QStringLiteral("new.txt").toStdString());
  QVERIFY(it != store.path_to_id.end());
  const QModelIndex index = source.index(store.row_of_id.at(it->second), 0);
  QVERIFY(source.data(index, Qt::DecorationRole).isValid());
  QVERIFY(source.data(source.index(store.row_of_id.at(it->second), 4),
                      Qt::ToolTipRole)
              .toString()
              .contains(QStringLiteral("new")));
}

void UiTest::swapEndpointTexts() {
  ui::MainWindow window;
  app::StartupOptions options;
  window.applyStartupOptions(options);
  const auto edits = QList<QLineEdit*>{window.findChild<QLineEdit*>("source-edit"),
                                       window.findChild<QLineEdit*>("destination-edit")};
  edits[0]->setText(gSrc + QLatin1Char('/'));
  edits[1]->setText(gDst + QLatin1Char('/'));
  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->accessibleName() == QStringLiteral("Swap Source and Destination")) {
      button->click();
      break;
    }
  }
  QCOMPARE(edits[0]->text(), gDst + QLatin1Char('/'));
  QCOMPARE(edits[1]->text(), gSrc + QLatin1Char('/'));
}

void UiTest::decisionsHeaderFollowsEachDecision() {
  // The Decisions header marker is tinted bold orange while decisions
  // differ from rsync's proposal (the count itself lives in the
  // excluded toggle and the overview); the word and explanation live
  // in the tooltip.
  QVector<core::Change> changes =
      fileChanges({QStringLiteral("keep.txt"), QStringLiteral("dir/a.txt")});
  for (const QString& path : {QStringLiteral("remote/x.txt"), QStringLiteral("remote/y.txt"),
                              QStringLiteral("gone.txt")}) {
    core::Change change;
    change.path = path;
    change.action = core::Action::DestinationOnly;
    change.kind = core::Kind::File;
    changes << change;
  }
  ui::ComparisonView view;
  view.setChanges(changes);
  QAbstractItemModel* model = comparisonPanes(view).at(1)->model();
  const auto header = [&]() {
    return model->headerData(4, Qt::Horizontal, Qt::DisplayRole).toString();
  };
  QCOMPARE(header().trimmed(), QStringLiteral("🠲"));
  QVERIFY(model->headerData(4, Qt::Horizontal, Qt::ToolTipRole)
              .toString()
              .contains(QStringLiteral("State: unchanged")));
  view.applyDecision(QStringLiteral("keep.txt"), static_cast<int>(core::Decision::Exclude));
  QCOMPARE(header().trimmed(), QStringLiteral("🠲"));
  view.applyDecision(QStringLiteral("gone.txt"), static_cast<int>(core::Decision::Include));
  // Defaults: a destination-only folder is excluded, a folder with changes
  // included; deciding the same is not a modification.
  view.applyDecision(QStringLiteral("remote"), static_cast<int>(core::Decision::Exclude));
  view.applyDecision(QStringLiteral("dir"), static_cast<int>(core::Decision::Include));
  QCOMPARE(view.store().modified_decisions, 2);
  QCOMPARE(view.store().modified_decisions, view.decisions().modifiedCount(changes));
  QVERIFY(model->headerData(4, Qt::Horizontal, Qt::ToolTipRole)
              .toString()
              .contains(QStringLiteral("State: changed — 2 decision(s)")));
  QVERIFY(model->headerData(4, Qt::Horizontal, Qt::ToolTipRole)
              .toString()
              .contains(QStringLiteral("Decisions")));
  while (view.undoDecision()) {}
  QCOMPARE(header().trimmed(), QStringLiteral("🠲"));
  QVERIFY(model->headerData(4, Qt::Horizontal, Qt::ToolTipRole)
              .toString()
              .contains(QStringLiteral("State: unchanged")));
}

void UiTest::checkStateEditsGoThroughTheDecisionStore() {
  // Setting the decision box through the model (as assistive technology
  // does) records a real decision, not just a view-side flag.
  ui::ComparisonView view;
  view.setChanges(fileChanges({QStringLiteral("a.txt"), QStringLiteral("b.txt")}));
  QAbstractItemModel* model = comparisonPanes(view).at(1)->model();
  int row = -1;
  for (int candidate = 0; candidate < model->rowCount(); ++candidate) {
    if (model->index(candidate, 4).data(Qt::UserRole).toString() == QLatin1String("a.txt")) {
      row = candidate;
    }
  }
  QVERIFY(row >= 0);
  const int rowsBefore = model->rowCount();
  QVERIFY(model->setData(model->index(row, 4), Qt::Unchecked, Qt::CheckStateRole));
  QCOMPARE(view.decisions().explicitDecision(QStringLiteral("a.txt")),
           core::Decision::Exclude);
  QCOMPARE(model->rowCount(), rowsBefore - 1);
  QVERIFY(view.undoDecision());
  QVERIFY(!view.decisions().hasExplicit());
  QCOMPARE(model->rowCount(), rowsBefore);
}

void UiTest::newComparisonSelectsFirstItem() {
  // The compared folder (row 0) offers nothing to act on: a new comparison
  // starts on the first real item in all three panes, and on the root only
  // when there is nothing else.
  ui::ComparisonView view;
  view.setChanges(fileChanges({QStringLiteral("a.txt"), QStringLiteral("b.txt")}));
  const auto tables = comparisonPanes(view);
  for (QTableView* table : tables) {
    QCOMPARE(table->currentIndex().row(), 1);
    QVERIFY(table->selectionModel()->isRowSelected(1, QModelIndex()));
  }
  // A reload keeps the item the cursor is on.
  view.selectPath(QStringLiteral("b.txt"));
  const int row = tables.at(0)->currentIndex().row();
  view.setChanges(fileChanges({QStringLiteral("a.txt"), QStringLiteral("b.txt")}));
  QCOMPARE(tables.at(0)->currentIndex().row(), row);
  view.setChanges({});
  QCOMPARE(tables.at(1)->currentIndex().row(), 0);
}

void UiTest::overviewFollowsActionFilters() {
  QVector<core::Change> changes = fileChanges(
      {QStringLiteral("a.txt"), QStringLiteral("b.txt")});
  changes[1].action = core::Action::UpdateContent;

  ui::ComparisonView view;
  view.setChanges(changes);
  ui::ActionFilterBar bar;
  view.setFilterBar(&bar);
  ui::OverviewPane overview;
  connect(&view, &ui::ComparisonView::viewChanged, &overview,
          [&overview, &view]() { overview.rebuildForDecision(view.store()); });
  overview.rebuild(view.store());
  QVERIFY(overview.findChild<QLabel*>(QStringLiteral("statistics-summary")) ==
          nullptr);
  QTreeView* tree = overview.findChild<QTreeView*>();
  QVERIFY(tree != nullptr);
  QCOMPARE(tree->model()->data(tree->model()->index(0, 0)).toString(),
           QStringLiteral("Total"));
  QCOMPARE(tree->model()->data(tree->model()->index(0, 4)).toString(),
           QStringLiteral("+2 B"));

  auto* update = bar.findChild<QCheckBox*>(QStringLiteral("update-checkbox"));
  QVERIFY(update != nullptr);
  QTest::mouseClick(update, Qt::LeftButton);
  QVERIFY(!bar.actionVisible(1));
  QCOMPARE(tree->model()->data(tree->model()->index(0, 0)).toString(),
           QStringLiteral("Total"));
  QCOMPARE(tree->model()->data(tree->model()->index(0, 4)).toString(),
           QStringLiteral("+1 B"));
}

void UiTest::overviewStatsShowSizesAndChange() {
  const model::SizeFormatSettings savedFormat = model::sizeFormatSettings();
  model::sizeFormatSettings() =
      model::SizeFormatSettings{true, 1, 5, true};
  const auto restoreFormat = [&savedFormat]() {
    model::sizeFormatSettings() = savedFormat;
  };
  // Create shows the new items' total size, Update the signed net
  // differential (new - old), Delete the deleted total (as before), and
  // the Δ label the estimated net target change:
  //   3072 (new) - 4096 (deleted) + (2000 - 1000) (updates) = -24.
  ui::ComparisonView view;
  QVector<core::Change> changes;
  const auto add = [&changes](const QString& path, core::Action action,
                              long long size, long long destSize) {
    core::Change change;
    change.path = path;
    change.action = action;
    change.kind = core::Kind::File;
    change.size = size;
    change.destinationSize = destSize;
    changes.append(change);
  };
  add(QStringLiteral("new1.txt"), core::Action::Create, 2048, 0);
  add(QStringLiteral("new2.txt"), core::Action::Create, 1024, 0);
  add(QStringLiteral("upd1.txt"), core::Action::UpdateContent, 3000, 1000);
  add(QStringLiteral("upd2.txt"), core::Action::UpdateContent, 500, 1500);
  add(QStringLiteral("del1.txt"), core::Action::Delete, 4096, 4096);
  add(QStringLiteral("meta1.txt"), core::Action::UpdateMetadata, 100, 100);
  add(QStringLiteral("keep1.txt"), core::Action::DestinationOnly, 0, 700);
  view.setChanges(changes);
  // Destination sizes arrive via the async destination listing, as in the
  // running app.
  view.applyDestinationMetadata({
      {QStringLiteral("upd1.txt"), {1000, QString()}},
      {QStringLiteral("upd2.txt"), {1500, QString()}},
      {QStringLiteral("del1.txt"), {4096, QString()}},
      {QStringLiteral("meta1.txt"), {100, QString()}},
      {QStringLiteral("keep1.txt"), {700, QString()}},
  });

  ui::OverviewPane overview;
  overview.rebuild(view.store());
  auto* stats = overview.findChild<ui::StatsBar*>();
  QVERIFY(stats != nullptr);
  QStringList texts;
  for (QLabel* label : stats->findChildren<QLabel*>()) {
    if (!label->text().isEmpty()) texts.append(label->text());
  }
  QCOMPARE(texts, QStringList({QStringLiteral("2 +3.0 KiB"),
                               QStringLiteral("⁞"),
                               QStringLiteral("2 +1000 B"),
                               QStringLiteral("⁞"),
                               QStringLiteral("1 100 B"),
                               QStringLiteral("⁞"),
                               QStringLiteral("1 -4.0 KiB"),
                               QStringLiteral("⁞"),
                               QStringLiteral("1 700 B")}));
  auto* tree = overview.findChild<QTreeView*>();
  QVERIFY(tree != nullptr);
  QCOMPARE(tree->model()->data(tree->model()->index(0, 0)).toString(),
           QStringLiteral("Total"));
  QCOMPARE(tree->model()->data(tree->model()->index(0, 4)).toString(),
           QStringLiteral("-24 B"));
  restoreFormat();
}

void UiTest::overviewDeltaColumnSortsAndColumnsCanBeHidden() {
  ui::ComparisonView view;
  QVector<core::Change> changes;
  const auto add = [&changes](const QString& path, core::Action action,
                              long long size, long long destSize) {
    core::Change change;
    change.path = path;
    change.action = action;
    change.kind = core::Kind::File;
    change.size = size;
    change.destinationSize = destSize;
    changes.append(change);
  };
  add(QStringLiteral("b/new.txt"), core::Action::Create, 100, 0);
  add(QStringLiteral("a/grow.txt"), core::Action::UpdateContent, 300, 200);
  add(QStringLiteral("c/gone.txt"), core::Action::Delete, 0, 400);
  view.setChanges(changes);
  view.applyDestinationMetadata({
      {QStringLiteral("a/grow.txt"), {200, QString()}},
      {QStringLiteral("c/gone.txt"), {400, QString()}},
  });
  ui::OverviewPane overview;
  overview.rebuild(view.store());
  overview.resize(520, 320);
  overview.show();
  QTest::qWait(20);
  auto* tree = overview.findChild<QTreeView*>();
  QVERIFY(tree != nullptr);
  QAbstractItemModel* model = tree->model();
  QCOMPARE(model->columnCount(), 5);
  QCOMPARE(model->headerData(4, Qt::Horizontal).toString(),
           QStringLiteral("Delta"));
  const QModelIndex total = model->index(0, 0);
  QCOMPARE(model->data(total).toString(), QStringLiteral("Total"));
  // +100 (new) + 100 (grow) - 400 (delete) = -200.
  QCOMPARE(model->data(total.siblingAtColumn(4)).toString(),
           QStringLiteral("-200 B"));
  const auto visibleWidth = [&tree]() {
    QHeaderView* header = tree->header();
    int sum = 0;
    for (int column = 0; column < header->count(); ++column) {
      if (!header->isSectionHidden(column)) sum += header->sectionSize(column);
    }
    return sum;
  };
  QCOMPARE(visibleWidth(), tree->viewport()->width());
  const int itemWidth = tree->header()->sectionSize(0);
  const int deltaWidth = tree->header()->sectionSize(4);
  // Hiding Delta gives its width to the flexible Item column and keeps the
  // rightmost visible column edge on the viewport edge.
  tree->header()->setSectionHidden(4, true);
  QTest::qWait(10);
  QCOMPARE(visibleWidth(), tree->viewport()->width());
  QCOMPARE(tree->header()->sectionSize(0), itemWidth + deltaWidth);
  tree->header()->setSectionHidden(4, false);
  QTest::qWait(10);
  QCOMPARE(visibleWidth(), tree->viewport()->width());
  QCOMPARE(tree->header()->sectionSize(4), deltaWidth);
  QCOMPARE(tree->header()->sectionSize(0), itemWidth);
  // First click on the Delta header sorts numerically descending (largest
  // positive first), then the same header flips to ascending.
  QHeaderView* header = tree->header();
  const auto clickDelta = [&header]() {
    QTest::mouseClick(
        header->viewport(), Qt::LeftButton, Qt::NoModifier,
        QPoint(header->sectionViewportPosition(4) +
                   header->sectionSize(4) / 2,
               header->height() / 2));
    QTest::qWait(10);
  };
  const auto order = [&]() {
    QStringList names;
    for (int row = 0; row < model->rowCount(total); ++row) {
      const QModelIndex child = model->index(row, 0, total);
      names << model->data(child).toString();
      if (model->data(child).toString() == QStringLiteral("b")) {
        Q_ASSERT(model->data(child.siblingAtColumn(4)).toString() ==
                 QStringLiteral("+100 B"));
      }
    }
    return names;
  };
  clickDelta();
  QCOMPARE(order(), QStringList({QStringLiteral("b"), QStringLiteral("a"),
                                 QStringLiteral("c")}));
  clickDelta();
  QCOMPARE(order(), QStringList({QStringLiteral("c"), QStringLiteral("a"),
                                 QStringLiteral("b")}));
  // Columns are selectable from a checkable header context menu, like the
  // comparison view's header menu.
  QCOMPARE(tree->header()->contextMenuPolicy(), Qt::CustomContextMenu);
}

void UiTest::overviewSortsEachDirectoryLevel() {
  ui::ComparisonView view;
  QVector<core::Change> changes;
  const auto add = [&changes](const QString& path, core::Action action,
                              long long size, long long destSize) {
    core::Change change;
    change.path = path;
    change.action = action;
    change.kind = core::Kind::File;
    change.size = size;
    change.destinationSize = destSize;
    changes.append(change);
  };
  // Two top-level folders; each has nested subfolders with distinct deltas.
  add(QStringLiteral("topA/a1/f.txt"), core::Action::UpdateContent, 1000, 100000);
  add(QStringLiteral("topA/a2/f.txt"), core::Action::Create, 300, 0);
  add(QStringLiteral("topA/a3/f.txt"), core::Action::Create, 500, 0);
  add(QStringLiteral("topB/b1/f.txt"), core::Action::Create, 100, 0);
  add(QStringLiteral("topB/b2/f.txt"), core::Action::Create, 200, 0);
  add(QStringLiteral("topB/b3/f.txt"), core::Action::Create, 300, 0);
  view.setChanges(changes);
  view.applyDestinationMetadata({
      {QStringLiteral("topA/a1/f.txt"), {100000, QString()}},
  });
  ui::OverviewPane overview;
  overview.rebuild(view.store());
  overview.resize(520, 360);
  overview.show();
  QTest::qWait(20);
  auto* tree = overview.findChild<QTreeView*>();
  QVERIFY(tree != nullptr);
  QAbstractItemModel* model = tree->model();
  auto* overviewModel = static_cast<model::OverviewModel*>(model);
  // Expand topA before sorting: sorting must reorder every directory level,
  // not just the top level.
  const QModelIndex topABefore =
      overviewModel->index_for_path("topA");
  QVERIFY(topABefore.isValid());
  tree->expand(topABefore);
  QTest::qWait(20);
  QHeaderView* header = tree->header();
  QTest::mouseClick(
      header->viewport(), Qt::LeftButton, Qt::NoModifier,
      QPoint(header->sectionViewportPosition(4) + header->sectionSize(4) / 2,
             header->height() / 2));
  QTest::qWait(20);
  const QModelIndex total = model->index(0, 0);
  QStringList top;
  for (int row = 0; row < model->rowCount(total); ++row) {
    top << model->data(model->index(row, 0, total)).toString();
  }
  QCOMPARE(top, QStringList({QStringLiteral("topB"), QStringLiteral("topA")}));
  const QModelIndex topA = overviewModel->index_for_path("topA");
  QVERIFY(topA.isValid());
  QStringList inside;
  for (int row = 0; row < model->rowCount(topA); ++row) {
    inside << model->data(model->index(row, 0, topA)).toString();
  }
  // Size order would be a1, a3, a2; Delta descending is a3, a2, a1.
  QCOMPARE(inside, QStringList({QStringLiteral("a3"), QStringLiteral("a2"),
                                QStringLiteral("a1")}));
  int previousTop = -1;
  for (int row = 0; row < model->rowCount(topA); ++row) {
    const int top = tree->visualRect(model->index(row, 0, topA)).top();
    QVERIFY(top > previousTop);
    previousTop = top;
  }
}

void UiTest::overviewContextMenuAndRestoreExclusions() {
  ui::ComparisonView menuView;
  menuView.setChanges(fileChanges({QStringLiteral("docs/a.txt"),
                                   QStringLiteral("docs/b.txt")}));
  menuView.applyDecision(QStringLiteral("docs/a.txt"),
                         static_cast<int>(core::Decision::Exclude));
  ui::OverviewPane overview;
  overview.explicitDecisionLookup = [&menuView](const QString& path) {
    return menuView.decisions().explicitDecision(path);
  };
  overview.decidableLookup = [&menuView](const QString& path) {
    const auto& store = menuView.store();
    const auto found = store.path_to_id.find(path.toStdString());
    return found != store.path_to_id.end() && store.decidable(found->second);
  };
  overview.canUndoLookup = [&menuView]() {
    return !menuView.decisions().explicitItems().isEmpty();
  };
  overview.paneLocalLookup = [](int) { return true; };
  overview.externalToolsLookup = []() {
    QVector<core::ExternalTool> tools;
    core::ExternalTool diff;
    diff.name = QStringLiteral("Diff Tool");
    diff.isDiff = true;
    diff.enabled = true;
    tools.append(diff);
    return tools;
  };
  overview.rebuild(menuView.store());
  overview.resize(420, 320);
  overview.show();
  overview.rebuild(menuView.store());
  auto* tree = overview.findChild<QTreeView*>();
  QVERIFY(tree != nullptr);
  tree->expandAll();
  QModelIndex folder;
  std::function<void(const QModelIndex&)> find = [&](const QModelIndex& parent) {
    for (int row = 0; row < tree->model()->rowCount(parent); ++row) {
      const QModelIndex index = tree->model()->index(row, 0, parent);
      if (index.data(Qt::UserRole).toString() == QLatin1String("docs")) {
        folder = index;
      }
      find(index);
    }
  };
  find({});
  QVERIFY(folder.isValid());
  QStringList labels;
  QTimer::singleShot(50, [&labels]() {
    auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
    if (menu == nullptr) return;
    for (QAction* action : menu->actions()) labels.append(action->text());
    menu->close();
  });
  const QPoint position = tree->visualRect(folder).center();
  QContextMenuEvent event(QContextMenuEvent::Mouse, position,
                          tree->viewport()->mapToGlobal(position));
  QApplication::sendEvent(tree->viewport(), &event);
  QTest::qWait(80);
  const QString joined = labels.join(QLatin1Char('|'));
  for (const QString& expected :
       {QStringLiteral("Copy Path"), QStringLiteral("Copy Filename"),
        QStringLiteral("Copy Relative Path"),
        QStringLiteral("Open Source Directory"),
        QStringLiteral("Open Destination Directory"),
        QStringLiteral("Open with Diff Tool"),
        QStringLiteral("Use as Source/Destination..."),
        QStringLiteral("Exclude via Filter"),
        QStringLiteral("Delete on Destination"),
        QStringLiteral("Undo"),
        QStringLiteral("Exclude Folder"),
        QStringLiteral("Collapse Folder"), QStringLiteral("Expand All Folders")}) {
    QVERIFY2(joined.contains(expected),
             qPrintable(expected + QStringLiteral(" missing in ") + joined));
  }
  // Enter and Alt+Enter open the folder context menu from the keyboard.
  tree->setCurrentIndex(folder);
  tree->setFocus();
  for (Qt::KeyboardModifier modifier :
       {Qt::NoModifier, Qt::AltModifier}) {
    bool opened = false;
    QTimer::singleShot(30, [&opened]() {
      auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
      if (menu == nullptr) return;
      opened = true;
      menu->close();
    });
    QTest::keyClick(tree, Qt::Key_Return, modifier);
    QVERIFY(opened);
    QTest::qWait(30);
  }
}

void UiTest::comparisonPanesFillTheirViewport() {
  ui::ComparisonView view;
  QStringList names;
  for (int i = 0; i < 60; ++i) {
    names.append(QStringLiteral("file%04d.txt").arg(i));
  }
  view.setChanges(fileChanges(names));
  view.resize(1280, 480);
  view.show();
  QTest::qWait(20);
  const auto tables = comparisonPanes(view);
  QVERIFY(tables.size() >= 3);
  const auto visibleWidth = [](QTableView* table) {
    QHeaderView* header = table->horizontalHeader();
    int sum = 0;
    for (int column = 0; column < header->count(); ++column) {
      if (!header->isSectionHidden(column)) sum += header->sectionSize(column);
    }
    return sum;
  };
  for (int paneIndex : {0, 2}) {
    QTableView* table = tables.at(paneIndex);
    QHeaderView* header = table->horizontalHeader();
    const int sizeColumn = paneIndex == 0 ? 2 : 7;
    QCOMPARE(visibleWidth(table), table->viewport()->width());
    QCOMPARE(table->horizontalScrollBar()->maximum(), 0);
    const int nameColumn = paneIndex == 0 ? 0 : 5;
    const int nameWidth = header->sectionSize(nameColumn);
    const int sizeWidth = header->sectionSize(sizeColumn);
    header->setSectionHidden(sizeColumn, true);
    QTest::qWait(10);
    QCOMPARE(visibleWidth(table), table->viewport()->width());
    QCOMPARE(table->horizontalScrollBar()->maximum(), 0);
    QCOMPARE(header->sectionSize(nameColumn), nameWidth + sizeWidth);
    header->setSectionHidden(sizeColumn, false);
    QTest::qWait(10);
    QCOMPARE(visibleWidth(table), table->viewport()->width());
    QCOMPARE(table->horizontalScrollBar()->maximum(), 0);
    QCOMPARE(header->sectionSize(nameColumn), nameWidth);
  }
}

void UiTest::statsBarMatchesOverviewHeaderHeight() {
  // The stats strip under the overview tree is exactly as tall as the
  // tree's header row, so the two line up instead of the strip standing
  // a few pixels proud.
  ui::OverviewPane overview;
  overview.resize(520, 320);
  overview.show();
  QTest::qWait(20);
  auto* stats = overview.findChild<ui::StatsBar*>();
  auto* tree = overview.findChild<QTreeView*>();
  QVERIFY(stats != nullptr && tree != nullptr);
  QCOMPARE(stats->height(), tree->header()->height());
}

void UiTest::toolTipsFollowAppWidthRule() {
  QWidget window;
  window.resize(1000, 600);
  window.show();
  QTest::qWait(10);
  const QString wrapped = model::wrapTooltipText(
      QStringLiteral("Off by default: the source is listed only when you "
                     "ask to show unchanged items. Turn on to list source "
                     "and destination together after each compare, so "
                     "showing unchanged needs no extra rsync work at all."));
  const QStringList lines = wrapped.split(QLatin1Char('\n'));
  QVERIFY(lines.size() >= 1 && lines.size() <= 2);
  const QFontMetrics metrics(QApplication::font());
  for (const QString& line : lines) {
    QVERIFY(metrics.horizontalAdvance(line) <= model::tooltipWidth());
  }
  QVERIFY(wrapped.endsWith(QChar(0x2026)));  // elided, not just cut off

  // The stats strip has the one colored tooltip, without the signed /
  // parenthetical wording (its Unicode minus rendered as tofu boxes),
  // and no per-widget tooltips.
  ui::StatsBar stats;
  stats.setEntries({
      {QStringLiteral("2 +3.0 KiB"), QStringLiteral("#208020")},
      {QStringLiteral("2 +1000 B"), QStringLiteral("#eab308")},
      {QStringLiteral("1 100 B"), QStringLiteral("#7c3aed")},
      {QStringLiteral("1 -4.0 KiB"), QStringLiteral("#ef4444")},
      {QStringLiteral("1 700 B"), QStringLiteral("#a05020")},
  });
  const QList<QLabel*> stripLabels = stats.findChildren<QLabel*>();
  const QString tip = stats.toolTip();
  QVERIFY(tip.contains(QStringLiteral("size differential")));
  QVERIFY(!tip.contains(QStringLiteral("signed")));
  QVERIFY(!tip.contains(QChar(0x2212)));
  // Plain text, one paragraph per category: the global filter wraps
  // each to the app rule (40% width, two lines, elided) at hover time.
  QCOMPARE(tip.split(QLatin1Char('\n')).size(), 5);
  QVERIFY(!tip.contains(QLatin1Char('<')));
  for (const char* label : {"Create", "Update", "Metadata only", "Delete",
                            "Keep in Destination"}) {
    QVERIFY(tip.contains(QString::fromLatin1(label)));
  }
  for (QLabel* label : stripLabels) {
    QVERIFY2(label->toolTip().isEmpty(), qPrintable(label->text()));
    // Hover reaches the strip (and its one tooltip), not the labels.
    QVERIFY(label->testAttribute(Qt::WA_TransparentForMouseEvents));
  }
}

void UiTest::sizeFormatSettingsApply() {
  const model::SizeFormatSettings saved = model::sizeFormatSettings();
  const auto restore = [&saved]() { model::sizeFormatSettings() = saved; };

  // Defaults: decimal units, two decimals, number length 4 (incl. point).
  model::sizeFormatSettings() = model::SizeFormatSettings{};
  QCOMPARE(model::qpy_format_size_ui(240026), QStringLiteral("240 KB"));
  QCOMPARE(model::qpy_format_size_ui(1536), QStringLiteral("1.54 KB"));
  QCOMPARE(model::qpy_format_size_ui(999), QStringLiteral("999 B"));

  // Binary units with the previous one-decimal/length-5 presentation.
  model::sizeFormatSettings().binary = true;
  model::sizeFormatSettings().decimals = 1;
  model::sizeFormatSettings().maxLength = 5;
  QCOMPARE(model::qpy_format_size_ui(240026), QStringLiteral("234.4 KiB"));
  QCOMPARE(model::qpy_format_size_ui(1536), QStringLiteral("1.5 KiB"));

  // Length limit cuts decimals first instead of promoting the unit:
  // with length 3, 234.40 KiB loses its decimals and stays in KiB.
  model::sizeFormatSettings().decimals = 2;
  model::sizeFormatSettings().maxLength = 3;
  QCOMPARE(model::qpy_format_size_ui(240026), QStringLiteral("234 KiB"));
  // Only when the whole part alone is too long does the unit promote:
  // 1023 KiB does not fit length 3 even without decimals.
  model::sizeFormatSettings().decimals = 1;
  QCOMPARE(model::qpy_format_size_ui(1023 * 1024), QStringLiteral("1.0 MiB"));

  // Decimal units, no space, zero decimals.
  model::sizeFormatSettings() = saved;
  model::sizeFormatSettings().binary = false;
  model::sizeFormatSettings().decimals = 0;
  model::sizeFormatSettings().maxLength = 5;
  model::sizeFormatSettings().space = false;
  QCOMPARE(model::qpy_format_size_ui(240026), QStringLiteral("240KB"));
  QCOMPARE(model::qpy_format_size_ui(1536), QStringLiteral("2KB"));

  // The journal/log formatter follows only the binary/decimal choice:
  // one decimal and a space regardless of the UI options.
  QCOMPARE(model::qpy_format_size(240026), QStringLiteral("240.0 KB"));
  model::sizeFormatSettings().binary = true;
  QCOMPARE(model::qpy_format_size(240026), QStringLiteral("234.4 KiB"));

  // Signed UI format for differentials and the Δ total.
  model::sizeFormatSettings() = saved;
  model::sizeFormatSettings().binary = true;
  model::sizeFormatSettings().decimals = 1;
  model::sizeFormatSettings().maxLength = 5;
  model::sizeFormatSettings().space = true;
  QCOMPARE(model::qpy_format_size_signed_ui(1000), QStringLiteral("+1000 B"));
  QCOMPARE(model::qpy_format_size_signed_ui(-24), QStringLiteral("-24 B"));
  QCOMPARE(model::qpy_format_size_signed_ui(0), QStringLiteral("0 B"));

  // Rich variants wrap the unit in italic markup only when enabled.
  model::sizeFormatSettings().italicUnits = true;
  QCOMPARE(model::qpy_format_size_ui_rich(1536),
           QStringLiteral("1.5 <i>KiB</i>"));
  QCOMPARE(model::qpy_format_size_signed_ui_rich(-1536),
           QStringLiteral("-1.5 <i>KiB</i>"));
  model::sizeFormatSettings().italicUnits = false;
  QCOMPARE(model::qpy_format_size_ui_rich(1536), QStringLiteral("1.5 KiB"));

  // Painting the size columns with italic units must not crash.
  model::sizeFormatSettings().italicUnits = true;
  {
    ui::ComparisonView view;
    QVector<core::Change> changes;
    core::Change change;
    change.path = QStringLiteral("f.txt");
    change.action = core::Action::Create;
    change.kind = core::Kind::File;
    change.size = 1536;
    changes.append(change);
    view.setChanges(changes);
    view.show();
    ui::OverviewPane overview;
    overview.rebuild(view.store());
    overview.show();
    QTest::qWait(10);
  }

  restore();
}

void UiTest::logViewerSearchFindsMatches() {
  // The viewer search mirrors the main window's: debounced jump to the
  // first match with a "k/N" status, next/previous stepping, "no match",
  // and new matches picked up as the log grows.
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.path() + QStringLiteral("/search.log");
  {
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
    file.write("alpha marker one\nbeta line\nalpha marker two\n"
               "gamma\nalpha marker three\n");
  }
  ui::RsyncOutputWindow viewer;
  viewer.showLogFile(QStringLiteral("rsync log"), path);
  auto* edit = viewer.findChild<QLineEdit*>(QStringLiteral("log-search-edit"));
  auto* status =
      viewer.findChild<QLabel*>(QStringLiteral("log-search-status"));
  auto* view = viewer.findChild<QPlainTextEdit*>(
      QStringLiteral("rsync-output-view"));
  QVERIFY(edit != nullptr && status != nullptr && view != nullptr);
  QVERIFY(status->isHidden());

  edit->setText(QStringLiteral("alpha"));
  QTRY_VERIFY_WITH_TIMEOUT(status->text() == QStringLiteral("1/3"), 4000);
  QVERIFY(view->textCursor().block().text().contains(
      QStringLiteral("marker one")));

  QToolButton* next = nullptr;
  for (QToolButton* button : viewer.findChildren<QToolButton*>()) {
    if (button->accessibleName() == QLatin1String("Next log search match")) {
      next = button;
    }
  }
  QVERIFY(next != nullptr && next->isVisible());
  next->click();
  QCOMPARE(status->text(), QStringLiteral("2/3"));
  QVERIFY(view->textCursor().block().text().contains(
      QStringLiteral("marker two")));

  edit->setText(QStringLiteral("zzz-none"));
  QTRY_VERIFY_WITH_TIMEOUT(status->text() == QStringLiteral("no match"),
                           4000);
  QVERIFY(next->isHidden());

  edit->clear();
  QTRY_VERIFY_WITH_TIMEOUT(status->isHidden(), 4000);

  // Appended lines (the poller) join the match set.
  edit->setText(QStringLiteral("alpha"));
  QTRY_VERIFY_WITH_TIMEOUT(status->text().endsWith(QStringLiteral("/3")),
                           4000);
  {
    QFile file(path);
    QVERIFY(file.open(QIODevice::Append | QIODevice::Text));
    file.write("alpha marker four\n");
  }
  QTRY_VERIFY_WITH_TIMEOUT(status->text().endsWith(QStringLiteral("/4")),
                           6000);
}

void UiTest::searchPatternsAndRegex() {
  QTemporaryDir dir;
  EnvGuard configEnv("XDG_CONFIG_HOME");
  EnvGuard stateEnv("XDG_STATE_HOME");
  EnvGuard cacheEnv("XDG_CACHE_HOME");
  qputenv("XDG_CONFIG_HOME", (dir.path() + QStringLiteral("/config")).toUtf8());
  qputenv("XDG_STATE_HOME", (dir.path() + QStringLiteral("/state")).toUtf8());
  qputenv("XDG_CACHE_HOME", (dir.path() + QStringLiteral("/cache")).toUtf8());
  const auto setRegex = [](bool on) {
    core::storage::Settings settings;
    settings.setValue(QStringLiteral("search/regex"), on);
    settings.sync();
  };

  // Main window matcher: shell globs always; regex only when enabled.
  ui::ComparisonView view;
  view.setChanges(fileChanges({QStringLiteral("a/image-shiba-2024.zip"),
                               QStringLiteral("a/image-shiba-small.zip"),
                               QStringLiteral("a/image-other.zip"),
                               QStringLiteral("b/photo.jpg"),
                               QStringLiteral("a/basis: .config")}));
  QCOMPARE(view.searchMatches(QStringLiteral("image*shiba*.zip")).size(), 2);
  // Globs match substrings (like plain search), and '*' matches spaces.
  QCOMPARE(view.searchMatches(QStringLiteral("shiba*")).size(), 2);
  QCOMPARE(view.searchMatches(QStringLiteral("basis:*")).size(), 1);
  setRegex(true);
  QCOMPARE(view.searchMatches(QStringLiteral("image.*shiba.*\\.zip")).size(), 2);
  QCOMPARE(view.searchMatches(QStringLiteral("shiba-[0-9]{4}")).size(), 1);
  QVERIFY(view.searchMatches(QStringLiteral("(unclosed")).isEmpty());
  setRegex(false);
  QCOMPARE(view.searchMatches(QStringLiteral("image*shiba*.zip")).size(), 2);

  // Log viewer: glob matches within a line; regex when enabled.
  const QString path = dir.path() + QStringLiteral("/patterns.log");
  {
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
    file.write("found tree basis: /mnt/iso/debian.iso\n"
               "unrelated line\n"
               "verified tree basis: /mnt/iso/ubuntu.iso\n");
  }
  ui::RsyncOutputWindow viewer;
  viewer.showLogFile(QStringLiteral("rsync log"), path);
  auto* edit = viewer.findChild<QLineEdit*>(QStringLiteral("log-search-edit"));
  auto* status =
      viewer.findChild<QLabel*>(QStringLiteral("log-search-status"));
  QVERIFY(edit != nullptr && status != nullptr);

  edit->setText(QStringLiteral("basis:*.iso"));
  QTRY_VERIFY_WITH_TIMEOUT(status->text() == QStringLiteral("1/2"), 4000);

  // A glob '*' also matches the space after the colon.
  edit->setText(QStringLiteral("basis:*debian*"));
  QTRY_VERIFY_WITH_TIMEOUT(status->text() == QStringLiteral("1/1"), 4000);

  setRegex(true);
  edit->setText(QStringLiteral("basis:.*\\.iso"));
  QTRY_VERIFY_WITH_TIMEOUT(status->text() == QStringLiteral("1/2"), 4000);
  edit->setText(QStringLiteral("(unclosed"));
  QTRY_VERIFY_WITH_TIMEOUT(status->text() == QStringLiteral("no match"),
                           4000);
  setRegex(false);
}

void UiTest::logViewerGlobMatchIsShortest() {
  // Glob '*' is non-greedy: "basis:*conf" ends at the first "conf" on
  // the line, and the caret sits at the match start (the selection
  // still covers the whole match).
  QTemporaryDir dir;
  const QString path = dir.path() + QStringLiteral("/basis.log");
  {
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
    file.write("found tree basis: /x/.config/y/.config (link)\nother\n");
  }
  ui::RsyncOutputWindow viewer;
  viewer.showLogFile(QStringLiteral("rsync log"), path);
  auto* edit = viewer.findChild<QLineEdit*>(QStringLiteral("log-search-edit"));
  auto* status =
      viewer.findChild<QLabel*>(QStringLiteral("log-search-status"));
  auto* view = viewer.findChild<QPlainTextEdit*>(
      QStringLiteral("rsync-output-view"));
  QVERIFY(edit != nullptr && status != nullptr && view != nullptr);
  edit->setText(QStringLiteral("basis:*conf"));
  QTRY_VERIFY_WITH_TIMEOUT(status->text() == QStringLiteral("1/1"), 4000);
  QCOMPARE(view->textCursor().selectedText(),
           QStringLiteral("basis: /x/.conf"));
  QCOMPARE(view->textCursor().position(), view->textCursor().selectionStart());
}

void UiTest::overviewKeepsExpandedFoldersAcrossDecisions() {
  ui::ComparisonView view;
  view.setChanges(fileChanges({QStringLiteral("a/x.txt"), QStringLiteral("a/y.txt"),
                               QStringLiteral("b/deep/z.txt"), QStringLiteral("b/w.txt")}));
  ui::OverviewPane overview;
  connect(&view, &ui::ComparisonView::decisionChanged, &overview,
          [&overview, &view]() { overview.rebuildForDecision(view.store()); });
  overview.rebuild(view.store());
  auto* tree = overview.findChild<QTreeView*>();
  QVERIFY(tree != nullptr);
  QAbstractItemModel* model = tree->model();
  std::function<QModelIndex(const QModelIndex&, const QString&)> find =
      [&](const QModelIndex& parent, const QString& path) -> QModelIndex {
    for (int row = 0; row < model->rowCount(parent); ++row) {
      const QModelIndex index = model->index(row, 0, parent);
      if (index.data(Qt::UserRole).toString() == path) return index;
      const QModelIndex inner = find(index, path);
      if (inner.isValid()) return inner;
    }
    return {};
  };
  const auto totalCount = [&]() {
    return model->index(0, 2).data().toLongLong();
  };
  QCOMPARE(totalCount(), 4);
  // Open both folders after the last full rebuild.
  tree->setExpanded(find({}, QStringLiteral("a")), true);
  tree->setExpanded(find({}, QStringLiteral("b")), true);

  // A decision recounts in place: the folders stay open, the totals follow.
  view.applyDecision(QStringLiteral("a/x.txt"), static_cast<int>(core::Decision::Exclude));
  QCOMPARE(totalCount(), 3);
  QVERIFY(tree->isExpanded(find({}, QStringLiteral("a"))));
  QVERIFY(tree->isExpanded(find({}, QStringLiteral("b"))));

  // Excluding b's only direct file removes its "Files" row (a rebuild);
  // the open folders are still remembered.
  view.applyDecision(QStringLiteral("b/w.txt"), static_cast<int>(core::Decision::Exclude));
  QCOMPARE(totalCount(), 2);
  const QModelIndex b = find({}, QStringLiteral("b"));
  QVERIFY(tree->isExpanded(b));
  for (int row = 0; row < model->rowCount(b); ++row) {
    QVERIFY(model->index(row, 0, b).data().toString() != QLatin1String("Files"));
  }

  // Sorting moves the expanded state with its folder.
  tree->header()->setSortIndicator(0, Qt::DescendingOrder);
  tree->header()->setSortIndicator(0, Qt::AscendingOrder);
  QVERIFY(tree->isExpanded(find({}, QStringLiteral("a"))));
  QVERIFY(tree->isExpanded(find({}, QStringLiteral("b"))));
  QVERIFY(!tree->isExpanded(find({}, QStringLiteral("b/deep"))));
}

void UiTest::contextMenuOffersExternalTools() {
  ui::ComparisonView view;
  core::Change file;
  file.path = QStringLiteral("docs/a.txt");
  file.action = core::Action::Create;
  file.kind = core::Kind::File;
  core::Change folder;
  folder.path = QStringLiteral("docs");
  folder.action = core::Action::Create;
  folder.kind = core::Kind::Directory;
  view.setChanges({file, folder});
  core::ExternalTool diff;
  diff.name = QStringLiteral("Diff Tool");
  diff.enabled = true;
  diff.isDiff = true;
  core::ExternalTool kate;
  kate.name = QStringLiteral("Kate");
  kate.command = QStringLiteral("kate %d/%f");
  kate.enabled = true;
  core::ExternalTool terminal;
  terminal.name = QStringLiteral("Terminal");
  terminal.command = QStringLiteral("xterm -e sh -c 'cd %d'");
  terminal.enabled = true;
  terminal.directories = true;
  view.setExternalTools({diff, kate, terminal});

  const auto menuAt = [&view, &store = view.store()](const QString& path) {
    QStringList labels;
    QTimer::singleShot(15, [&labels]() {
      auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
      if (menu == nullptr) return;
      for (QAction* action : menu->actions()) labels.append(action->text());
      menu->close();
    });
    const auto it = store.path_to_id.find(path.toStdString());
    const int row = it == store.path_to_id.end() ? 0 : store.row_of_id.at(it->second);
    QMetaObject::invokeMethod(&view, "showContextMenu", Q_ARG(int, 0),
                              Q_ARG(QPoint, QPoint(30, row * 22 + 11)));
    return labels;
  };

  const QStringList fileMenu = menuAt(QStringLiteral("docs/a.txt"));
  QVERIFY(fileMenu.contains(QStringLiteral("Open with Diff Tool\t1")));
  QVERIFY(fileMenu.contains(QStringLiteral("Open with Kate\t2")));
  QVERIFY(fileMenu.contains(QStringLiteral("Open with Terminal\t3")));
  const QStringList dirMenu = menuAt(QStringLiteral("docs"));
  QVERIFY(!dirMenu.contains(QStringLiteral("Open with Diff Tool\t1")));
  QVERIFY(!dirMenu.contains(QStringLiteral("Open with Kate\t1")));
  QVERIFY(dirMenu.contains(QStringLiteral("Open with Terminal\t1")));

  // Enter opens the same menu for the current row.
  view.selectPath(QStringLiteral("docs/a.txt"));
  QTableView* table = view.findChild<QTableView*>();
  QVERIFY(table != nullptr);
  bool enterOpened = false;
  QTimer::singleShot(15, [&enterOpened]() {
    if (QApplication::activePopupWidget() == nullptr) return;
    enterOpened = true;
    QApplication::activePopupWidget()->close();
  });
  table->setFocus();
  QTest::keyClick(table, Qt::Key_Return);
  QVERIFY(enterOpened);
}

void UiTest::foldingRefreshesViewsAndOverview() {
  ui::ComparisonView view;
  view.setChanges(fileChanges({QStringLiteral("docs/a.txt"),
                               QStringLiteral("docs/b.txt")}));
  const int before = static_cast<int>(view.store().visible.size());
  const auto docs = view.store().path_to_id.find(QStringLiteral("docs").toStdString());
  QVERIFY(docs != view.store().path_to_id.end());
  int changes = 0;
  connect(&view, &ui::ComparisonView::viewChanged, [&changes]() { ++changes; });
  view.selectPath(QStringLiteral("docs"));
  view.foldCurrent(0, true);
  QCOMPARE(changes, 1);
  QVERIFY(view.store().is_collapsed(docs->second));
  QVERIFY(static_cast<int>(view.store().visible.size()) < before);
  view.foldCurrent(0, false);
  QCOMPARE(changes, 2);
  QVERIFY(!view.store().is_collapsed(docs->second));
}

void UiTest::settingsUsePlainTextFormats() {
  const QList<int> values{100, 200, 300, 400};
  QCOMPARE(core::storage::decodeIntList(core::storage::encodeIntList(values)),
           values);
  QCOMPARE(core::storage::actionColourKeys().first(),
           QStringLiteral("create"));

  ui::MainWindow window;
  window.resize(900, 700);
  window.close();
  core::storage::Settings settings;
  const QStringList keys = settings.allKeys();
  QVERIFY(keys.contains(QStringLiteral("main-window/geometry")));
  QVERIFY(!keys.contains(QStringLiteral("main-window/state")));
  const QList<int> geometry = core::storage::decodeIntList(
      settings.value(QStringLiteral("main-window/geometry")).toString());
  QCOMPARE(geometry.size(), 4);
  QVERIFY(!keys.join(' ').contains(QStringLiteral("b64:")));
}

void UiTest::startupControlsAndDialogDefaults() {
  ui::MainWindow window;
  window.show();
  QTest::qWait(10);
  const auto buttonByText = [&window](const QString& text) -> QAbstractButton* {
    for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
      if (button->text() == text) return button;
    }
    return nullptr;
  };
  QAbstractButton* cancel = buttonByText(QStringLiteral("Cancel"));
  QAbstractButton* pause = buttonByText(QStringLiteral("Pause"));
  QVERIFY(cancel != nullptr && pause != nullptr);
  QVERIFY(!cancel->isEnabled());
  QVERIFY(!pause->isEnabled());
  const QVector<QTableView*> tables = comparisonPanes(window);
  QVERIFY(tables.size() == 3);
  // No stylesheet on the Decisions header: it is a plain themed
  // header with no outline of its own (the splitter handles delimit
  // the pane).
  QVERIFY(tables[1]->horizontalHeader()->styleSheet().isEmpty());
  QCOMPARE(tables[1]->horizontalHeader()->sectionResizeMode(4),
           QHeaderView::Interactive);

  int rightClickHints = 0;
  for (QToolButton* button : window.findChildren<QToolButton*>()) {
    if (button->toolTip().contains(QStringLiteral("Right-click"))) {
      ++rightClickHints;
    }
  }
  // Profile and Log are the two remaining button-owned menus.
  QVERIFY(rightClickHints >= 2);

  QMenu* profileMenu = nullptr;
  for (QToolButton* button : window.findChildren<QToolButton*>()) {
    if (button->accessibleName() == QStringLiteral("Manage Profiles")) {
      profileMenu = button->menu();
    }
  }
  QVERIFY(profileMenu != nullptr);
  QMetaObject::invokeMethod(profileMenu, "aboutToShow");
  QStringList labels;
  for (QAction* action : profileMenu->actions()) labels.append(action->text());
  QVERIFY(labels.indexOf(QStringLiteral("Edit...\tE")) <
          labels.indexOf(QStringLiteral("Save As...\tA")));

  core::SyncProfile profile;
  profile.source = core::parseEndpoint(gSrc + QLatin1Char('/'));
  profile.destination = core::parseEndpoint(gDst + QLatin1Char('/'));
  core::Decisions decisions;
  const auto plan = core::buildExecutionPlan(profile, {}, decisions);
  ui::SyncDialog dialog(profile, plan, QStringLiteral("/tmp/rules"));
  QVERIFY(dialog.compareAfterSync());
}

void UiTest::commandPreviewIsTemporaryJournalEntry() {
  ui::MainWindow window;
  window.show();
  QTest::qWait(10);
  auto* progress = window.findChild<QProgressBar*>();
  QVERIFY(progress != nullptr);
  QVERIFY(qobject_cast<QStatusBar*>(progress->parentWidget()) != nullptr);
  QVERIFY(progress->width() >= window.width() * 15 / 100 - 4);
  QVERIFY(window.findChild<QPlainTextEdit*>(QStringLiteral("command-preview-label")) ==
          nullptr);

  auto* journal = window.findChild<QPlainTextEdit*>();
  QVERIFY(journal != nullptr);
  QVERIFY(!journal->toPlainText().contains(QStringLiteral("rsync preview:")));
  QAbstractButton* compare = nullptr;
  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->text() == QStringLiteral("Compare")) compare = button;
  }
  QVERIFY(compare != nullptr);
  // Scene and global position as the deprecated (pos, oldPos) overload set them.
  QHoverEvent enter(QEvent::HoverEnter, QPointF(5, 5), QPointF(5, 5), QPointF());
  QApplication::sendEvent(compare, &enter);
  const QString text = journal->toPlainText();
  const QStringList lines = text.split('\n');
  QVERIFY(!lines.isEmpty());
  const QString last = lines.last().trimmed();
  QVERIFY2(last.startsWith(QStringLiteral("compare rsync preview: $ rsync")),
           qPrintable(last));
  QVERIFY(!last.contains(QRegularExpression(QStringLiteral("^\\d{2}:"))));

  // Repeated hovers replace the same single entry.
  QApplication::sendEvent(compare, &enter);
  QApplication::sendEvent(compare, &enter);
  QCOMPARE(journal->toPlainText().count(QStringLiteral("$ rsync")), 1);
  QVERIFY(!journal->toPlainText().split('\n').contains(QString()));

  // Any real journal entry removes the temporary preview first.
  QVERIFY(QMetaObject::invokeMethod(
      &window, "appendJournalLine", Q_ARG(QString, QStringLiteral("real line"))));
  QVERIFY(!journal->toPlainText().contains(QStringLiteral("$ rsync")));
  QVERIFY(journal->toPlainText().contains(QStringLiteral("real line")));

  QVERIFY(QMetaObject::invokeMethod(&window, "clearCommandPreview"));
  QVERIFY(!journal->toPlainText().contains(QStringLiteral("$ rsync --dry-run")));
}

void UiTest::overviewWidthStableAcrossLayouts() {
  ui::MainWindow window;
  window.resize(1280, 800);
  window.show();
  QTest::qWait(20);
  auto* overview = window.findChild<ui::OverviewPane*>();
  QVERIFY(overview != nullptr);
  const auto action = [&window](const QString& text) -> QAction* {
    for (QAction* candidate : window.findChildren<QAction*>()) {
      if (candidate->text() == text ||
          candidate->text().startsWith(text + QLatin1Char('\t'))) {
        return candidate;
      }
    }
    return nullptr;
  };
  QAction* wide = action(QStringLiteral("Compare with overview"));
  QAction* normal = action(QStringLiteral("Normal"));
  QVERIFY(wide != nullptr && normal != nullptr);
  const int normalWidth = overview->width();
  QVERIFY(normalWidth > 0);

  wide->trigger();
  QTest::qWait(20);
  QCOMPARE(overview->width(), normalWidth);

  normal->trigger();
  QTest::qWait(20);
  QCOMPARE(overview->width(), normalWidth);
}

void UiTest::overviewWidthPersistsAcrossRuns() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  EnvGuard configEnv("XDG_CONFIG_HOME");
  EnvGuard stateEnv("XDG_STATE_HOME");
  EnvGuard cacheEnv("XDG_CACHE_HOME");
  qputenv("XDG_CONFIG_HOME", (dir.path() + QStringLiteral("/config")).toUtf8());
  qputenv("XDG_STATE_HOME", (dir.path() + QStringLiteral("/state")).toUtf8());
  qputenv("XDG_CACHE_HOME", (dir.path() + QStringLiteral("/cache")).toUtf8());

  const auto horizontalSplitter = [](ui::MainWindow& window) {
    for (QSplitter* splitter : window.findChildren<QSplitter*>()) {
      if (splitter->orientation() == Qt::Horizontal) return splitter;
    }
    return static_cast<QSplitter*>(nullptr);
  };
  const auto overviewWidthOf = [](ui::MainWindow& window) {
    auto* overview = window.findChild<ui::OverviewPane*>();
    return overview != nullptr ? overview->width() : -1;
  };

  int expected = 560;
  for (int run = 0; run < 2; ++run) {
    ui::MainWindow window;
    window.resize(1280, 800);
    window.show();
    QTest::qWait(20);
    QSplitter* splitter = horizontalSplitter(window);
    QVERIFY(splitter != nullptr);
    if (run == 0) {
      splitter->setSizes({720, expected});
      QTest::qWait(20);
      QCOMPARE(overviewWidthOf(window), expected);
    } else {
      // Regression: the restore path capped the overview at 480px on
      // every startup, discarding a wider saved size.
      QCOMPARE(overviewWidthOf(window), expected);
      // A narrower choice persists too.
      expected = 380;
      splitter->setSizes({900, expected});
      QTest::qWait(20);
      QCOMPARE(overviewWidthOf(window), expected);
    }
    window.close();  // saves the window state
    QTest::qWait(10);
  }
  {
    ui::MainWindow window;
    window.resize(1280, 800);
    window.show();
    QTest::qWait(20);
    QCOMPARE(overviewWidthOf(window), expected);
  }
}

void UiTest::overviewWidthSurvivesWideLayoutRestart() {
  // Regression: quitting in the wide layout saved the log splitter's
  // one-element sizes (the overview lives in the main splitter there)
  // over the good journal/overview pair, so the next normal-layout run
  // lost the chosen overview width. The pair must only be saved (and
  // restored) in the normal layout, where the overview is in it.
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  EnvGuard configEnv("XDG_CONFIG_HOME");
  EnvGuard stateEnv("XDG_STATE_HOME");
  EnvGuard cacheEnv("XDG_CACHE_HOME");
  qputenv("XDG_CONFIG_HOME", (dir.path() + QStringLiteral("/config")).toUtf8());
  qputenv("XDG_STATE_HOME", (dir.path() + QStringLiteral("/state")).toUtf8());
  qputenv("XDG_CACHE_HOME", (dir.path() + QStringLiteral("/cache")).toUtf8());

  const auto horizontalSplitter = [](ui::MainWindow& window) {
    for (QSplitter* splitter : window.findChildren<QSplitter*>()) {
      if (splitter->orientation() == Qt::Horizontal &&
          splitter->count() >= 2) {
        return splitter;
      }
    }
    return static_cast<QSplitter*>(nullptr);
  };
  const auto overviewWidthOf = [](ui::MainWindow& window) {
    auto* overview = window.findChild<ui::OverviewPane*>();
    return overview != nullptr ? overview->width() : -1;
  };
  const auto layoutAction = [](ui::MainWindow& window, const QString& text) {
    for (QAction* action : window.findChildren<QAction*>()) {
      if (action->text() == text) return action;
    }
    return static_cast<QAction*>(nullptr);
  };

  {  // Run 1 (normal): choose a wide overview and quit normally.
    ui::MainWindow window;
    window.resize(1280, 800);
    window.show();
    QTest::qWait(20);
    QSplitter* splitter = horizontalSplitter(window);
    QVERIFY(splitter != nullptr);
    splitter->setSizes({720, 560});
    QTest::qWait(20);
    QCOMPARE(overviewWidthOf(window), 560);
    window.close();
    QTest::qWait(10);
  }
  {  // Run 2: restores normal at 560, switch to wide, quit there.
    ui::MainWindow window;
    window.resize(1280, 800);
    window.show();
    QTest::qWait(20);
    QCOMPARE(overviewWidthOf(window), 560);
    QAction* wide = layoutAction(window, QStringLiteral("Compare with overview"));
    QVERIFY(wide != nullptr);
    wide->trigger();
    QTest::qWait(20);
    window.close();
    QTest::qWait(10);
  }
  {  // Run 3: back in wide; switching to normal must restore 560.
    ui::MainWindow window;
    window.resize(1280, 800);
    window.show();
    QTest::qWait(20);
    QAction* normal = layoutAction(window, QStringLiteral("Normal"));
    QVERIFY(normal != nullptr);
    normal->trigger();
    QTest::qWait(20);
    QCOMPARE(overviewWidthOf(window), 560);
  }
}

void UiTest::columnWidthsPersistAcrossRuns() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  EnvGuard configEnv("XDG_CONFIG_HOME");
  EnvGuard stateEnv("XDG_STATE_HOME");
  EnvGuard cacheEnv("XDG_CACHE_HOME");
  qputenv("XDG_CONFIG_HOME", (dir.path() + QStringLiteral("/config")).toUtf8());
  qputenv("XDG_STATE_HOME", (dir.path() + QStringLiteral("/state")).toUtf8());
  qputenv("XDG_CACHE_HOME", (dir.path() + QStringLiteral("/cache")).toUtf8());

  const auto checkWidths = [](ui::MainWindow& window, bool apply) {
    auto* overview = window.findChild<ui::OverviewPane*>();
    QVERIFY(overview != nullptr);
    auto* tree = overview->findChild<QTreeView*>();
    QVERIFY(tree != nullptr);
    const auto tables = comparisonPanes(window);
    QVERIFY(tables.size() >= 3);
    if (apply) {
      tree->header()->resizeSection(1, 120);
      tree->header()->resizeSection(2, 80);
      tree->header()->resizeSection(3, 100);
      tables.at(0)->horizontalHeader()->resizeSection(2, 110);
      tables.at(2)->horizontalHeader()->resizeSection(7, 110);
    } else {
      QCOMPARE(tree->header()->sectionSize(1), 120);
      QCOMPARE(tree->header()->sectionSize(2), 80);
      QCOMPARE(tree->header()->sectionSize(3), 100);
      QCOMPARE(tables.at(0)->horizontalHeader()->sectionSize(2), 110);
      QCOMPARE(tables.at(2)->horizontalHeader()->sectionSize(7), 110);
    }
  };

  {
    ui::MainWindow window;
    window.resize(1280, 800);
    window.show();
    QTest::qWait(20);
    checkWidths(window, true);
    window.close();
    QTest::qWait(10);
  }
  {
    ui::MainWindow window;
    window.resize(1280, 800);
    window.show();
    QTest::qWait(20);
    checkWidths(window, false);
  }
}

void UiTest::destinationColumnsRefitOnShrink() {
  // Regression: restored column widths from a wider window (or a manual
  // widening) left the destination pane overflowing with a permanent
  // horizontal scrollbar; shrinking the window must clamp the name
  // column back to fitting, not just absorb the size delta.
  ui::ComparisonView view;
  // Enough rows that the destination pane's vertical scrollbar shows
  // (it is the only pane without ScrollBarAlwaysOff), narrowing its
  // viewport below the header width.
  QStringList names;
  for (int i = 0; i < 200; ++i) {
    names.append(QStringLiteral("file%04d.txt").arg(i));
  }
  view.setChanges(fileChanges(names));
  view.resize(1280, 480);
  view.show();
  QTest::qWait(20);
  const auto tables = comparisonPanes(view);
  QVERIFY(tables.size() >= 3);
  QTableView* dest = tables.at(2);
  view.setDestinationColumnWidths({900, 60, 85, 85});
  QTest::qWait(10);
  const auto visibleTotal = [&dest]() {
    QHeaderView* header = dest->horizontalHeader();
    return header->sectionSize(5) + header->sectionSize(6) +
           header->sectionSize(7);
  };
  // The deferred refit after restoring already clamps the name column
  // to the pane, so no permanent horizontal scrollbar remains.
  QVERIFY(visibleTotal() <= dest->viewport()->width());

  view.resize(800, 600);
  QTest::qWait(20);
  QVERIFY2(visibleTotal() <= dest->viewport()->width(),
           qPrintable(QStringLiteral("total=%1 viewport=%2")
                          .arg(visibleTotal())
                          .arg(dest->viewport()->width())));
}

void UiTest::comparisonPanesHaveSpacing() {
  // The source, decisions and destination panes are separated by real
  // splitter handles (the journal/overview splitter's groove) instead
  // of running together edge to edge.
  ui::ComparisonView view;
  view.resize(1280, 480);
  view.show();
  QTest::qWait(20);
  const auto tables = comparisonPanes(view);
  QVERIFY(tables[0] != nullptr && tables[1] != nullptr && tables[2] != nullptr);
  const auto gapAfter = [&tables](int pane) {
    return tables.at(pane + 1)->x() -
           (tables.at(pane)->x() + tables.at(pane)->width());
  };
  QVERIFY2(gapAfter(0) >= 4 && gapAfter(0) <= 10,
           qPrintable(QStringLiteral("source/decisions gap=%1").arg(gapAfter(0))));
  QVERIFY2(gapAfter(1) >= 4 && gapAfter(1) <= 10,
           qPrintable(QStringLiteral("decisions/destination gap=%1")
                          .arg(gapAfter(1))));

  // Dragging a handle rebalances the outer panes while the fixed
  // decisions pane stays 58px, and the name columns still fit (no
  // horizontal overflow appears in either outer pane).
  auto* splitter = view.findChild<QSplitter*>();
  QVERIFY(splitter != nullptr);
  auto* handle = splitter->handle(1);
  QVERIFY(handle != nullptr);
  const int sourceBefore = tables.at(0)->width();
  const QPoint start = handle->mapToGlobal(handle->rect().center());
  const auto sendMouse = [&handle](QEvent::Type type, const QPoint& global,
                                   Qt::MouseButtons buttons) {
    QMouseEvent event(type, handle->mapFromGlobal(global), global,
                      Qt::LeftButton, buttons, Qt::NoModifier);
    QApplication::sendEvent(handle, &event);
  };
  sendMouse(QEvent::MouseButtonPress, start, Qt::LeftButton);
  for (int step = 1; step <= 4; ++step) {
    sendMouse(QEvent::MouseMove, start + QPoint(-30 * step, 0), Qt::LeftButton);
  }
  sendMouse(QEvent::MouseButtonRelease, start + QPoint(-120, 0),
            Qt::NoButton);
  QTest::qWait(20);
  QCOMPARE(tables.at(1)->width(), 58);
  QVERIFY2(tables.at(0)->width() < sourceBefore,
           qPrintable(QStringLiteral("source width %1 -> %2")
                          .arg(sourceBefore)
                          .arg(tables.at(0)->width())));
  QCOMPARE(tables.at(0)->horizontalScrollBar()->maximum(), 0);
  QCOMPARE(tables.at(2)->horizontalScrollBar()->maximum(), 0);
}

void UiTest::dialogSizesPersistAndReset() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  EnvGuard configEnv("XDG_CONFIG_HOME");
  EnvGuard stateEnv("XDG_STATE_HOME");
  EnvGuard cacheEnv("XDG_CACHE_HOME");
  qputenv("XDG_CONFIG_HOME", (dir.path() + QStringLiteral("/config")).toUtf8());
  qputenv("XDG_STATE_HOME", (dir.path() + QStringLiteral("/state")).toUtf8());
  qputenv("XDG_CACHE_HOME", (dir.path() + QStringLiteral("/cache")).toUtf8());

  {
    QDialog dialog;
    ui::applySavedDialogSize(dialog, QStringLiteral("test-dialog"),
                             {400, 300});
    QCOMPARE(dialog.size(), QSize(400, 300));
    dialog.show();
    dialog.resize(321, 222);
    dialog.hide();  // the saver writes on hide
  }
  {
    QDialog dialog;
    ui::applySavedDialogSize(dialog, QStringLiteral("test-dialog"),
                             {400, 300});
    QCOMPARE(dialog.size(), QSize(321, 222));
  }

  // The reset button forgets saved window geometry and dialog sizes.
  {
    core::storage::Settings settings;
    settings.setValue(QStringLiteral("main-window/geometry"),
                      QStringLiteral("1,2,3,4"));
    settings.setValue(QStringLiteral("dialogs/settings/size"),
                      QStringLiteral("800,600"));
    settings.sync();
  }
  ui::SettingsDialog dialog;
  QPushButton* reset = nullptr;
  for (QPushButton* button : dialog.findChildren<QPushButton*>()) {
    if (button->text() == QLatin1String("Reset window and dialog sizes")) {
      reset = button;
    }
  }
  QVERIFY(reset != nullptr);
  reset->click();
  const core::storage::Settings settings;
  QVERIFY(settings.value(QStringLiteral("main-window/geometry")).isNull());
  QVERIFY(settings.value(QStringLiteral("dialogs/settings/size")).isNull());
  QVERIFY(settings.value(QStringLiteral("dialogs/test-dialog/size")).isNull());
}

void UiTest::undoRestoresSelectionAndFocus() {
  ui::ComparisonView view;
  view.setChanges(fileChanges({QStringLiteral("a.txt"), QStringLiteral("b.txt"),
                               QStringLiteral("c.txt")}));
  view.show();
  QTest::qWait(20);
  const auto tables = comparisonPanes(view);
  QVERIFY(tables.size() >= 3);
  view.selectPath(QStringLiteral("b.txt"));
  tables.at(0)->setFocus();
  QCOMPARE(QApplication::focusWidget(), tables.at(0));

  view.applyDecision(QStringLiteral("b.txt"),
                     static_cast<int>(core::Decision::Exclude));
  QVERIFY(QApplication::focusWidget() == tables.at(0));

  QVERIFY(view.undoDecision());
  QTest::qWait(10);
  // The restored item is current again, in the pane that had focus.
  const QModelIndex current = tables.at(0)->currentIndex();
  QVERIFY(current.isValid());
  QCOMPARE(current.data(Qt::UserRole).toString(), QStringLiteral("b.txt"));
  QCOMPARE(QApplication::focusWidget(), tables.at(0));
}

void UiTest::decisionsPaneFocusesWithPointer() {
  ui::ComparisonView view;
  view.setChanges(fileChanges({QStringLiteral("a.txt"), QStringLiteral("b.txt")}));
  view.show();
  QTest::qWait(20);
  const auto tables = comparisonPanes(view);
  QVERIFY(tables.size() >= 3);
  view.selectPath(QStringLiteral("a.txt"));
  tables.at(0)->setFocus();
  QCOMPARE(QApplication::focusWidget(), tables.at(0));

  // Clicking another row in the decisions pane focuses the pane AND
  // selects that row (the delegate consumes the press, so it must do
  // both itself).
  QTableView* decisions = tables.at(1);
  const QModelIndex bIndex =
      decisions->model()->index(decisions->currentIndex().row() + 1, 4);
  QVERIFY(bIndex.isValid());
  const QPoint pos = decisions->visualRect(bIndex).center();
  QTest::mouseClick(decisions->viewport(), Qt::LeftButton, Qt::NoModifier, pos);
  QCOMPARE(QApplication::focusWidget(), decisions);
  QCOMPARE(decisions->currentIndex().data(Qt::UserRole).toString(),
           QStringLiteral("b.txt"));
}

void UiTest::ctrl9InvertsDirectoriesFilterOnly() {
  ui::ActionFilterBar bar;
  bar.show();
  QTest::qWait(10);
  auto* directories =
      bar.findChild<QCheckBox*>(QStringLiteral("directories-checkbox"));
  auto* create = bar.findChild<QCheckBox*>(QStringLiteral("create-checkbox"));
  QVERIFY(directories != nullptr && create != nullptr);
  QVERIFY(!directories->isChecked());
  QVERIFY(create->isChecked());

  QTest::keyClick(&bar, Qt::Key_9, Qt::ControlModifier);
  QVERIFY(directories->isChecked());
  QVERIFY(create->isChecked());  // Ctrl+9 must not invert the action filters

  QTest::keyClick(&bar, Qt::Key_9, Qt::ControlModifier);
  QVERIFY(!directories->isChecked());
}

void UiTest::toolbarOrderAndLocationStaleness() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString script = dir.path() + QStringLiteral("/rsync");
  QFile file(script);
  QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
  file.write("#!/bin/sh\n"
             "case \"$*\" in *--list-only*) exit 0 ;; esac\n"
             "printf '%s\\n' "
             "'>f+++++++++|qt-rsync|1|qt-rsync|2026-11-23|qt-rsync|a.txt'\n");
  file.close();
  QVERIFY(QFile::setPermissions(script, QFile::ReadOwner | QFile::WriteOwner |
                                           QFile::ExeOwner));
  const QByteArray oldPath = qgetenv("PATH");
  qputenv("PATH", (dir.path() + ':' + QString::fromLocal8Bit(oldPath)).toLocal8Bit());

  ui::MainWindow window;
  app::StartupOptions options;
  window.applyStartupOptions(options);
  const auto edits = QList<QLineEdit*>{window.findChild<QLineEdit*>("source-edit"),
                                       window.findChild<QLineEdit*>("destination-edit")};
  edits.at(0)->setText(gSrc);
  edits.at(1)->setText(gDst);
  window.show();

  const auto byAccessibleName = [&window](const QString& name) -> QToolButton* {
    for (QToolButton* button : window.findChildren<QToolButton*>()) {
      if (button->accessibleName() == name) return button;
    }
    return nullptr;
  };
  QToolButton* settings = byAccessibleName(QStringLiteral("Settings"));
  QToolButton* layout = byAccessibleName(QStringLiteral("Compare layout"));
  QToolButton* swap = byAccessibleName(QStringLiteral("Swap Source and Destination"));
  QVERIFY(settings != nullptr && layout != nullptr && swap != nullptr);
  QVERIFY(settings->x() < layout->x());
  QVERIFY(swap->x() < window.findChild<QComboBox*>()->x() + 200);
  QVERIFY(byAccessibleName(QStringLiteral("Find next")) == nullptr);
  QToolButton* profiles = byAccessibleName(QStringLiteral("Manage Profiles"));
  QToolButton* editProfile = byAccessibleName(QStringLiteral("Edit Profile"));
  QToolButton* filters = byAccessibleName(QStringLiteral("Filters"));
  QToolButton* log = byAccessibleName(QStringLiteral("Logs"));
  QVERIFY(profiles != nullptr && editProfile != nullptr && filters != nullptr &&
          log != nullptr);
  QVERIFY(log->toolTip().startsWith(QStringLiteral("Logs")));
  QVERIFY(log->toolTip().contains(QStringLiteral("Shortcut: F7")));
  QVERIFY(profiles->x() < editProfile->x());
  QVERIFY(editProfile->x() < filters->x());
  QVERIFY(filters->x() < log->x());
  QVERIFY(log->x() < settings->x());
  QVERIFY(byAccessibleName(QStringLiteral("Open the backup directory")) == nullptr);
  auto* journalHeader = window.findChild<QLabel*>(QStringLiteral("journal-header"));
  QVERIFY(journalHeader != nullptr);
  QVERIFY(journalHeader->text().startsWith(QStringLiteral("Journal of profile:")));
  QVERIFY(journalHeader->toolTip().contains(QStringLiteral("Journal file:")));
  QVERIFY(journalHeader->toolTip().contains(QStringLiteral("Profile file:")));
  QVERIFY(editProfile->toolTip().startsWith(QStringLiteral("Edit profile:")));
  QCOMPARE(log->popupMode(), QToolButton::InstantPopup);
  QCOMPARE(log->menu()->actions().first()->text(),
           QStringLiteral("Open journal log\tO"));
  QCOMPARE(log->menu()->actions().at(1)->text(),
           QStringLiteral("Open rsync log\tR"));
  QCOMPARE(log->menu()->actions().at(2)->text(),
           QStringLiteral("View journal log\tJ"));
  QCOMPARE(log->menu()->actions().at(3)->text(),
           QStringLiteral("View rsync log\tV"));
  QVERIFY(log->menu()->actions().at(4)->isSeparator());
  QCOMPARE(log->menu()->actions().at(5)->text(),
           QStringLiteral("Clear logs...\tC"));
  QVERIFY(log->menu()->actions().at(6)->isSeparator());
  QCOMPARE(log->menu()->actions().at(7)->text(),
           QStringLiteral("Logging settings...\tS"));
  QMetaObject::invokeMethod(log->menu(), "aboutToShow");
  QVERIFY(!log->menu()->actions().at(1)->isEnabled());

  const auto menuTexts = [profiles]() {
    QMetaObject::invokeMethod(profiles->menu(), "aboutToShow");
    QStringList texts;
    for (QAction* action : profiles->menu()->actions()) texts << action->text();
    return texts;
  };
  QVERIFY(menuTexts().contains(QStringLiteral("Backups...\tB")));
  app::StartupOptions withBackup;
  withBackup.backup = QStringLiteral("/tmp/qt-rsync-toolbar-backup");
  window.applyStartupOptions(withBackup);
  QVERIFY(menuTexts().contains(QStringLiteral("Open backup location\tB")));
  QVERIFY(swap->parentWidget() != edits.at(0)->parentWidget());

  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->text() == QLatin1String("Compare")) button->click();
  }
  auto* status = window.findChild<QLineEdit*>("status-label");
  QTRY_VERIFY_WITH_TIMEOUT(status->text().startsWith(QStringLiteral("Comparison complete")), 8000);

  swap->click();
  QVERIFY(status->text().contains(QStringLiteral("Stale comparison")));
  QVERIFY(journalHeader->text().contains(QStringLiteral("modified")));
  swap->click();
  QVERIFY(status->text().contains(QStringLiteral("Locations restored")));
  QCOMPARE(edits.at(0)->text(), gSrc + QLatin1Char('/'));
  QCOMPARE(edits.at(1)->text(), gDst + QLatin1Char('/'));
  qputenv("PATH", oldPath);
}

void UiTest::escapeClearsSearchAndSearchSelectionReplaces() {
  ui::MainWindow window;
  window.show();
  QTest::qWait(10);
  auto* search = window.findChild<QLineEdit*>(QStringLiteral("search-edit"));
  QVERIFY(search != nullptr);
  search->setText(QStringLiteral("needle"));
  QCOMPARE(search->text(), QStringLiteral("needle"));
  QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
  QApplication::sendEvent(search, &escape);
  QVERIFY(search->text().isEmpty());
  auto* status = window.findChild<QLabel*>(QStringLiteral("search-status"));
  QVERIFY(status == nullptr || !status->isVisible());

  ui::ComparisonView view;
  view.setChanges(fileChanges({QStringLiteral("a.txt"), QStringLiteral("b.txt"),
                               QStringLiteral("c.txt")}));
  view.selectPath(QStringLiteral("a.txt"));
  view.selectPath(QStringLiteral("b.txt"));
  // Search stepping revisits the same row; the selection must survive it.
  view.selectPath(QStringLiteral("b.txt"));
  auto* source = comparisonPanes(view).at(0);
  QCOMPARE(source->selectionModel()->selectedRows().size(), 1);
  const QModelIndex current = source->currentIndex();
  QVERIFY(current.isValid());
  QCOMPARE(source->model()->data(current, Qt::UserRole).toString(),
           QStringLiteral("b.txt"));
}

void UiTest::paneAndFilterShortcutsWork() {
  ui::MainWindow window;
  window.show();
  window.activateWindow();
  QTest::qWait(20);

  const auto focusedTable = [&window]() -> QTableView* {
    return qobject_cast<QTableView*>(QApplication::focusWidget());
  };
  QTest::keyClick(&window, Qt::Key_S, Qt::ControlModifier);
  QVERIFY(focusedTable() != nullptr);
  QTableView* sourceFocus = focusedTable();
  QTest::keyClick(&window, Qt::Key_D, Qt::ControlModifier);
  QVERIFY(focusedTable() != nullptr);
  QVERIFY(focusedTable() != sourceFocus);

  auto* excluded =
      window.findChild<QCheckBox*>(QStringLiteral("excluded-checkbox"));
  auto* create = window.findChild<QCheckBox*>(QStringLiteral("create-checkbox"));
  QVERIFY(excluded != nullptr && create != nullptr);
  QVERIFY(create->isChecked());
  QTest::keyClick(&window, Qt::Key_1, Qt::ControlModifier);
  QVERIFY(excluded->isChecked());
  QVERIFY(!create->isChecked());
  QTest::keyClick(&window, Qt::Key_1, Qt::ControlModifier);
  QVERIFY(!excluded->isChecked());
  QVERIFY(create->isChecked());

  auto* unchanged =
      window.findChild<QCheckBox*>(QStringLiteral("unchanged-checkbox"));
  auto* directories =
      window.findChild<QCheckBox*>(QStringLiteral("directories-checkbox"));
  QVERIFY(unchanged != nullptr && directories != nullptr);
  QVERIFY(directories->x() > unchanged->x());
  QTest::keyClick(&window, Qt::Key_9, Qt::AltModifier);
  QVERIFY(directories->isChecked());
  QTest::keyClick(&window, Qt::Key_9, Qt::AltModifier);
  QVERIFY(!directories->isChecked());
  auto* sourceField = window.findChild<QLineEdit*>(QStringLiteral("source-edit"));
  auto* destinationField =
      window.findChild<QLineEdit*>(QStringLiteral("destination-edit"));
  QVERIFY(sourceField->toolTip().contains(QStringLiteral("Ctrl+[")));
  QVERIFY(destinationField->toolTip().contains(QStringLiteral("Ctrl+]")));
  QTest::keyClick(&window, Qt::Key_BracketLeft, Qt::ControlModifier);
  QCOMPARE(QApplication::focusWidget(), sourceField);
  QTest::keyClick(sourceField, Qt::Key_Escape);
  QVERIFY(QApplication::focusWidget() != sourceField);
  QTest::keyClick(&window, Qt::Key_BracketRight, Qt::ControlModifier);
  QCOMPARE(QApplication::focusWidget(), destinationField);
  QTest::keyClick(destinationField, Qt::Key_Escape);
  QVERIFY(QApplication::focusWidget() != destinationField);
}

void UiTest::keyboardNavigationAfterPaneShortcut() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString script = dir.path() + QStringLiteral("/rsync");
  QFile file(script);
  QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
  file.write("#!/bin/sh\n"
             "printf '%s\\n' "
             "'>f+++++++++|qt-rsync|1|qt-rsync|2026-11-23|qt-rsync|a.txt' "
             "'>f+++++++++|qt-rsync|1|qt-rsync|2026-11-23|qt-rsync|b.txt'\n");
  file.close();
  QVERIFY(QFile::setPermissions(script, QFile::ReadOwner | QFile::WriteOwner |
                                           QFile::ExeOwner));
  const QByteArray oldPath = qgetenv("PATH");
  qputenv("PATH", (dir.path() + ':' + QString::fromLocal8Bit(oldPath)).toLocal8Bit());

  ui::MainWindow window;
  app::StartupOptions options;
  window.applyStartupOptions(options);
  const auto edits = QList<QLineEdit*>{window.findChild<QLineEdit*>("source-edit"),
                                       window.findChild<QLineEdit*>("destination-edit")};
  edits.at(0)->setText(gSrc);
  edits.at(1)->setText(gDst);
  window.show();
  window.activateWindow();
  QTest::qWait(20);
  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->text() == QLatin1String("Compare")) button->click();
  }
  auto* status = window.findChild<QLineEdit*>("status-label");
  QTRY_VERIFY_WITH_TIMEOUT(status->text().startsWith(QStringLiteral("Comparison complete")), 8000);

  auto* search = window.findChild<QLineEdit*>(QStringLiteral("search-edit"));
  QVERIFY(search != nullptr);
  search->setText(QStringLiteral("a.txt"));
  auto* searchStatus = window.findChild<QLabel*>(QStringLiteral("search-status"));
  QVERIFY(searchStatus != nullptr);
  QTRY_VERIFY_WITH_TIMEOUT(searchStatus->text().startsWith(QStringLiteral("1/")),
                           2000);
  auto* sourceView = comparisonPanes(window).at(0);
  QCOMPARE(sourceView->model()
               ->data(sourceView->currentIndex(), Qt::UserRole)
               .toString(),
           QStringLiteral("a.txt"));

  QTest::keyClick(&window, Qt::Key_N, Qt::ControlModifier);
  auto* focused = qobject_cast<QTableView*>(QApplication::focusWidget());
  QVERIFY(focused != nullptr);
  const int before = focused->currentIndex().row();
  QTest::keyClick(focused, Qt::Key_Down);
  QVERIFY(focused->currentIndex().row() > before);
  qputenv("PATH", oldPath);
}

void UiTest::tabCyclesComparisonPanes() {
  ui::ComparisonView view;
  view.setChanges(fileChanges({QStringLiteral("a.txt")}));
  view.show();
  QTest::qWait(10);
  const auto panes = comparisonPanes(view);
  QCOMPARE(panes.size(), 3);
  panes.at(0)->setFocus();
  QTest::keyClick(panes.at(0), Qt::Key_Tab);
  QCOMPARE(QApplication::focusWidget(), panes.at(1));
  QTest::keyClick(panes.at(1), Qt::Key_Tab);
  QCOMPARE(QApplication::focusWidget(), panes.at(2));
  QTest::keyClick(panes.at(2), Qt::Key_Tab);
  QCOMPARE(QApplication::focusWidget(), panes.at(0));
  QTest::keyClick(panes.at(0), Qt::Key_Tab, Qt::ShiftModifier);
  QCOMPARE(QApplication::focusWidget(), panes.at(2));
}

void UiTest::destinationContextMenuFollowsKeyboardFocus() {
  ui::ComparisonView view;
  core::Change folder;
  folder.path = QStringLiteral("docs");
  folder.kind = core::Kind::Directory;
  folder.action = core::Action::Create;
  core::Change file;
  file.path = QStringLiteral("docs/a.txt");
  file.kind = core::Kind::File;
  file.action = core::Action::Create;
  view.setChanges({folder, file});
  view.setRootNames(QStringLiteral("src"), QStringLiteral("dst"), true, true);
  core::ExternalTool diff;
  diff.name = QStringLiteral("Diff Tool");
  diff.isDiff = true;
  diff.enabled = true;
  view.setExternalTools({diff});
  view.show();
  QTest::qWait(10);

  view.selectPath(QStringLiteral("docs/a.txt"));
  const auto panes = comparisonPanes(view);
  QTableView* destination = panes.at(2);
  destination->setFocus();
  QCOMPARE(destination->currentIndex().data(Qt::UserRole).toString(),
           QStringLiteral("docs/a.txt"));

  QStringList labels;
  const auto openMenuFrom = [&labels](QWidget* target) {
    labels.clear();
    QTimer::singleShot(15, [&labels]() {
      auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
      if (menu == nullptr) return;
      for (QAction* action : menu->actions()) labels.append(action->text());
      menu->close();
    });
    QTest::keyClick(target, Qt::Key_Return);
  };
  openMenuFrom(destination);
  QVERIFY2(labels.contains(QStringLiteral("docs/a.txt")),
           qPrintable(labels.join(QLatin1Char('|'))));
  QVERIFY(labels.contains(QStringLiteral("Open File\tO")));
  QVERIFY(labels.contains(QStringLiteral("Open with Diff Tool\t1")));

  // The scroll area can hold the focus on its viewport instead of the view.
  destination->viewport()->setFocus();
  openMenuFrom(destination->viewport());
  QVERIFY(labels.contains(QStringLiteral("docs/a.txt")));
  QVERIFY(labels.contains(QStringLiteral("Open File\tO")));
}

void UiTest::diffToolIsFirstNonRemovableToolsRow() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  EnvGuard configEnv("XDG_CONFIG_HOME");
  EnvGuard stateEnv("XDG_STATE_HOME");
  qputenv("XDG_CONFIG_HOME", (dir.path() + QStringLiteral("/config")).toUtf8());
  qputenv("XDG_STATE_HOME", (dir.path() + QStringLiteral("/state")).toUtf8());
  {
    core::storage::Settings seed;
    seed.setValue(QStringLiteral("tools/commands"),
                  QStringList{QStringLiteral("oldtool %a")});
    seed.sync();
  }

  ui::SettingsDialog dialog;
  QTableWidget* table = nullptr;
  for (QTableWidget* candidate : dialog.findChildren<QTableWidget*>()) {
    if (candidate->columnCount() == 7 &&
        candidate->horizontalHeaderItem(0) != nullptr &&
        candidate->horizontalHeaderItem(0)->text() == QLatin1String("Name")) {
      table = candidate;
    }
  }
  QVERIFY(table != nullptr);
  QCOMPARE(table->rowCount(), 1);
  QCOMPARE(table->item(0, 0)->text(), QStringLiteral("Diff Tool"));
  table->selectRow(0);
  QAbstractButton* remove = buttonWithText(dialog, QStringLiteral("Remove"));
  QVERIFY(remove != nullptr);
  remove->click();
  QCOMPARE(table->rowCount(), 1);
  QCOMPARE(table->item(0, 0)->text(), QStringLiteral("Diff Tool"));

  // An empty diff command means auto-detect; directories can be enabled.
  table->item(0, 1)->setText(QString());
  table->item(0, 4)->setCheckState(Qt::Checked);
  table->item(0, 5)->setCheckState(Qt::Checked);
  table->item(0, 6)->setCheckState(Qt::Checked);
  auto* buttons = dialog.findChild<QDialogButtonBox*>();
  QVERIFY(buttons != nullptr);
  for (QAbstractButton* button : buttons->buttons()) {
    if (button->text().contains(QStringLiteral("OK"))) button->click();
  }
  const core::ExternalTool diff = core::loadDiffTool();
  QVERIFY(diff.isDiff);
  QVERIFY(diff.command.isEmpty());
  QVERIFY(diff.directories);
  QVERIFY(diff.journal);
  QVERIFY(diff.terminal);
  core::storage::Settings settings;
  QCOMPARE(settings.value(QStringLiteral("tools/diff/name")).toString(),
           QStringLiteral("Diff Tool"));
  QVERIFY(!settings.contains(QStringLiteral("tools/commands")));
  QFile configFile(settings.configPath());
  QVERIFY(configFile.open(QIODevice::ReadOnly | QIODevice::Text));
  const QByteArray configText = configFile.readAll();
  QVERIFY(!configText.contains("@Invalid()"));
  QVERIFY(!configText.contains("commands="));
}

void UiTest::diffToolCanOpenDirectories() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  EnvGuard configEnv("XDG_CONFIG_HOME");
  EnvGuard stateEnv("XDG_STATE_HOME");
  qputenv("XDG_CONFIG_HOME", (dir.path() + QStringLiteral("/config")).toUtf8());
  qputenv("XDG_STATE_HOME", (dir.path() + QStringLiteral("/state")).toUtf8());
  const QString source = dir.path() + QStringLiteral("/src");
  const QString destination = dir.path() + QStringLiteral("/dst");
  QVERIFY(QDir().mkpath(source + QStringLiteral("/docs")));
  QVERIFY(QDir().mkpath(destination + QStringLiteral("/docs")));

  const QString marker = dir.path() + QStringLiteral("/diff-args.txt");
  const QString diffScript = dir.path() + QStringLiteral("/fakediff");
  QFile diffFile(diffScript);
  QVERIFY(diffFile.open(QIODevice::WriteOnly | QIODevice::Text));
  diffFile.write("#!/bin/sh\nprintf '%s\\n' \"$@\" > '" +
                 marker.toUtf8() + QStringLiteral("'\n")
                     .toUtf8() +
                 QStringLiteral("echo diff-output\n").toUtf8());
  diffFile.close();
  QVERIFY(diffFile.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                  QFileDevice::ExeOwner));

  core::storage::Settings settings;
  settings.setValue(QStringLiteral("tools/diff/command"),
                    diffScript + QStringLiteral(" %a %A"));
  settings.setValue(QStringLiteral("tools/diff/directories"), true);
  settings.setValue(QStringLiteral("tools/diff/journal"), true);
  settings.sync();

  core::SyncProfile profile;
  profile.source = core::parseEndpoint(source + QLatin1Char('/'));
  profile.destination = core::parseEndpoint(destination + QLatin1Char('/'));
  const QString profilePath = dir.path() + QStringLiteral("/diff.json");
  core::storage::saveProfile(profilePath, profile);

  ui::MainWindow window;
  window.show();
  QTest::qWait(10);
  QVERIFY(QMetaObject::invokeMethod(&window, "loadProfileFile",
                                    Q_ARG(QString, profilePath)));
  QVERIFY(QMetaObject::invokeMethod(&window, "openDiff",
                                    Q_ARG(QString, QStringLiteral("docs"))));
  QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(marker), 2000);
  QPlainTextEdit* journal = nullptr;
  for (QPlainTextEdit* edit : window.findChildren<QPlainTextEdit*>()) {
    if (edit->objectName() != QStringLiteral("command-preview-label")) journal = edit;
  }
  QVERIFY(journal != nullptr);
  QTRY_VERIFY_WITH_TIMEOUT(
      journal->toPlainText().contains(QStringLiteral("Diff Tool: diff-output")),
      3000);
  const QStringList args = readFile(marker).split(QLatin1Char('\n'),
                                                  Qt::SkipEmptyParts);
  QVERIFY(args.contains(source + QStringLiteral("/docs")));
  QVERIFY(args.contains(destination + QStringLiteral("/docs")));
}

void UiTest::externalToolRunsInTerminal() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  EnvGuard configEnv("XDG_CONFIG_HOME");
  EnvGuard stateEnv("XDG_STATE_HOME");
  EnvGuard pathEnv("PATH");
  qputenv("XDG_CONFIG_HOME", (dir.path() + QStringLiteral("/config")).toUtf8());
  qputenv("XDG_STATE_HOME", (dir.path() + QStringLiteral("/state")).toUtf8());
  const QString source = dir.path() + QStringLiteral("/src");
  const QString destination = dir.path() + QStringLiteral("/dst");
  QVERIFY(QDir().mkpath(source + QStringLiteral("/docs")));
  QVERIFY(QDir().mkpath(destination + QStringLiteral("/docs")));

  const QByteArray oldPath = qgetenv("PATH");
  const QString terminalMarker = dir.path() + QStringLiteral("/terminal-args.txt");
  const QString diffMarker = dir.path() + QStringLiteral("/diff-args.txt");
  const QString diffScript = dir.path() + QStringLiteral("/fakediff");
  QFile diffFile(diffScript);
  QVERIFY(diffFile.open(QIODevice::WriteOnly | QIODevice::Text));
  diffFile.write("#!/bin/sh\nprintf '%s\\n' \"$@\" > '" +
                 diffMarker.toUtf8() + QStringLiteral("'\n").toUtf8());
  diffFile.close();
  QVERIFY(diffFile.setPermissions(QFileDevice::ReadOwner |
                                  QFileDevice::WriteOwner |
                                  QFileDevice::ExeOwner));

  const QString terminalScript = dir.path() + QStringLiteral("/x-terminal-emulator");
  QFile terminalFile(terminalScript);
  QVERIFY(terminalFile.open(QIODevice::WriteOnly | QIODevice::Text));
  terminalFile.write("#!/bin/sh\nprintf '%s\\n' \"$@\" > '" +
                     terminalMarker.toUtf8() + QStringLiteral("'\n").toUtf8() +
                     QStringLiteral("shift\nexec \"$@\"\n").toUtf8());
  terminalFile.close();
  QVERIFY(terminalFile.setPermissions(QFileDevice::ReadOwner |
                                      QFileDevice::WriteOwner |
                                      QFileDevice::ExeOwner));
  qputenv("PATH", (dir.path() + ':' + QString::fromLocal8Bit(oldPath))
                      .toLocal8Bit());

  core::storage::Settings settings;
  settings.setValue(QStringLiteral("tools/diff/command"),
                    diffScript + QStringLiteral(" %a %A"));
  settings.setValue(QStringLiteral("tools/diff/directories"), true);
  settings.setValue(QStringLiteral("tools/diff/terminal"), true);
  settings.sync();

  core::SyncProfile profile;
  profile.source = core::parseEndpoint(source + QLatin1Char('/'));
  profile.destination = core::parseEndpoint(destination + QLatin1Char('/'));
  const QString profilePath = dir.path() + QStringLiteral("/terminal.json");
  core::storage::saveProfile(profilePath, profile);

  ui::MainWindow window;
  window.show();
  QTest::qWait(10);
  QVERIFY(QMetaObject::invokeMethod(&window, "loadProfileFile",
                                    Q_ARG(QString, profilePath)));
  QVERIFY(QMetaObject::invokeMethod(&window, "openDiff",
                                    Q_ARG(QString, QStringLiteral("docs"))));
  QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(diffMarker), 3000);
  const QStringList terminalArgs =
      readFile(terminalMarker).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
  QCOMPARE(terminalArgs.value(0), QStringLiteral("-e"));
  QVERIFY(terminalArgs.contains(diffScript));
  const QStringList diffArgs =
      readFile(diffMarker).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
  QVERIFY(diffArgs.contains(source + QStringLiteral("/docs")));
  QVERIFY(diffArgs.contains(destination + QStringLiteral("/docs")));
}

void UiTest::searchResultTakesFocusAndEscapeRestoresOrigin() {
  FakeRsync fake("#!/bin/sh\n"
                 "printf '%s\\n' "
                 "'>f+++++++++|qt-rsync|1|qt-rsync|2026-11-23|qt-rsync|a.txt' "
                 "'>f+++++++++|qt-rsync|1|qt-rsync|2026-11-23|qt-rsync|b.txt'\n");
  ui::MainWindow window;
  const auto edits = QList<QLineEdit*>{window.findChild<QLineEdit*>("source-edit"),
                                       window.findChild<QLineEdit*>("destination-edit")};
  edits.at(0)->setText(gSrc);
  edits.at(1)->setText(gDst);
  window.show();
  QTest::qWait(10);
  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->text() == QLatin1String("Compare")) button->click();
  }
  auto* status = window.findChild<QLineEdit*>("status-label");
  QTRY_VERIFY_WITH_TIMEOUT(status->text().startsWith(QStringLiteral("Comparison complete")), 8000);

  auto* comparison = window.findChild<ui::ComparisonView*>();
  QVERIFY(comparison != nullptr);
  comparison->selectPath(QStringLiteral("b.txt"));
  QTest::keyClick(&window, Qt::Key_D, Qt::ControlModifier);
  auto* destination = qobject_cast<QTableView*>(QApplication::focusWidget());
  QVERIFY(destination != nullptr);
  auto* search = window.findChild<QLineEdit*>(QStringLiteral("search-edit"));
  QVERIFY(search != nullptr);
  QTest::keyClick(&window, Qt::Key_F, Qt::ControlModifier);
  QCOMPARE(QApplication::focusWidget(), search);
  search->setText(QStringLiteral("a.txt"));
  auto* sourceView = comparisonPanes(*comparison).at(0);
  QTRY_VERIFY_WITH_TIMEOUT(sourceView->currentIndex().data(Qt::UserRole).toString() ==
                               QStringLiteral("a.txt"),
                           2000);
  QCOMPARE(QApplication::focusWidget(), search);

  QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
  QApplication::sendEvent(search, &escape);
  QVERIFY(search->text().isEmpty());
  QCOMPARE(QApplication::focusWidget(), destination);
  QCOMPARE(destination->currentIndex().data(Qt::UserRole).toString(),
           QStringLiteral("b.txt"));

  // An explicit Ctrl+G hands the keyboard to the pane where the search began.
  search->setText(QStringLiteral("a.txt"));
  QTRY_VERIFY_WITH_TIMEOUT(sourceView->currentIndex().data(Qt::UserRole).toString() ==
                               QStringLiteral("a.txt"),
                           2000);
  // The shortcut is pressed while the search field itself has focus.
  QTest::keyClick(search, Qt::Key_G, Qt::ControlModifier);
  auto* jumped = qobject_cast<QTableView*>(QApplication::focusWidget());
  QVERIFY(jumped != nullptr);
  QCOMPARE(jumped, destination);
  QCOMPARE(jumped->currentIndex().data(Qt::UserRole).toString(),
           QStringLiteral("a.txt"));
  // Stepping to an already-current row must re-select it: focus on a pane
  // with no selection looked like a dead, invisible focus.
  QCOMPARE(jumped->selectionModel()->selectedRows().size(), 1);
  for (QTableView* pane : comparisonPanes(*comparison)) {
    QCOMPARE(pane->selectionModel()->selectedRows().size(), 1);
  }
  const int rowBefore = jumped->currentIndex().row();
  QTest::keyClick(jumped, Qt::Key_Down);
  QVERIFY(jumped->currentIndex().row() > rowBefore);
  QTest::keyClick(&window, Qt::Key_D, Qt::ControlModifier);
  QVERIFY(qobject_cast<QTableView*>(QApplication::focusWidget()) != nullptr);
}

void UiTest::heldShiftShowsFocusedItemTooltip() {
  ui::ComparisonView view;
  core::Change file;
  file.path = QStringLiteral("docs/a.txt");
  file.action = core::Action::Create;
  file.kind = core::Kind::File;
  file.itemizedCode = QStringLiteral(".f...p.....");
  core::Change second = file;
  second.path = QStringLiteral("docs/b.txt");
  view.setChanges({file, second});
  view.show();
  QTest::qWait(10);
  view.selectPath(QStringLiteral("docs/a.txt"));
  const auto panes = comparisonPanes(view);
  QToolTip::hideText();

  panes.at(0)->setFocus();
  QTest::keyPress(panes.at(0), Qt::Key_Shift);
  QTest::qWait(120);
  QVERIFY(!QToolTip::isVisible());
  QTRY_VERIFY_WITH_TIMEOUT(QToolTip::isVisible(), 1000);
  QVERIFY(QToolTip::text().contains(QStringLiteral("docs/a.txt")));
  QTest::keyRelease(panes.at(0), Qt::Key_Shift);
  QTRY_VERIFY_WITH_TIMEOUT(!QToolTip::isVisible(), 1500);

  // Shift+Up/Down uses the modifier: the pending wait must be cancelled
  // rather than showing a tooltip after the navigating key was pressed.
  QTest::keyPress(panes.at(0), Qt::Key_Shift);
  QTest::keyClick(panes.at(0), Qt::Key_Down, Qt::ShiftModifier);
  QTest::qWait(500);
  QVERIFY(!QToolTip::isVisible());
  QTest::keyRelease(panes.at(0), Qt::Key_Shift);

  // The decision pane supplies the richer status/report tooltip.
  view.selectPath(QStringLiteral("docs/a.txt"));
  panes.at(1)->setFocus();
  QTest::keyPress(panes.at(1), Qt::Key_Shift);
  QTRY_VERIFY_WITH_TIMEOUT(QToolTip::isVisible(), 1000);
  QVERIFY(QToolTip::text().contains(QStringLiteral("Status:")));
  QVERIFY(QToolTip::text().contains(QStringLiteral("docs/a.txt")));
  QTest::mousePress(panes.at(1)->viewport(), Qt::LeftButton);
  QTest::mouseRelease(panes.at(1)->viewport(), Qt::LeftButton);
  QTRY_VERIFY_WITH_TIMEOUT(!QToolTip::isVisible(), 1500);
  QTest::keyRelease(panes.at(1), Qt::Key_Shift);
  QToolTip::hideText();
}

void UiTest::overviewMenuOffersUseAsLocation() {
  // Every overview row with a path is a folder, so its menu offers it as a
  // new endpoint, like the comparison's folder menu and qpy's overview.
  ui::ComparisonView view;
  view.setChanges(fileChanges({QStringLiteral("docs/a.txt")}));
  ui::OverviewPane overview;
  overview.rebuild(view.store());
  overview.resize(400, 300);
  overview.show();
  auto* tree = overview.findChild<QTreeView*>();
  QVERIFY(tree != nullptr);
  tree->expandAll();
  QModelIndex folder;
  std::function<void(const QModelIndex&)> find = [&](const QModelIndex& parent) {
    for (int row = 0; row < tree->model()->rowCount(parent); ++row) {
      const QModelIndex index = tree->model()->index(row, 0, parent);
      if (index.data(Qt::UserRole).toString() == QLatin1String("docs")) folder = index;
      find(index);
    }
  };
  find({});
  QVERIFY(folder.isValid());
  QStringList requested;
  connect(&overview, &ui::OverviewPane::useAsLocationRequested, &overview,
          [&requested](const QString& path) { requested.append(path); });
  QStringList labels;
  QTimer::singleShot(50, [&labels]() {
    auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
    if (menu == nullptr) return;
    QAction* chosen = nullptr;
    for (QAction* action : menu->actions()) {
      labels.append(action->text());
      if (action->text() == QLatin1String("Use as Source/Destination...")) chosen = action;
    }
    if (chosen == nullptr) {
      menu->close();
      return;
    }
    menu->setActiveAction(chosen);
    QTest::keyClick(menu, Qt::Key_Return);
  });
  const QPoint position = tree->visualRect(folder).center();
  QContextMenuEvent event(QContextMenuEvent::Mouse, position,
                          tree->viewport()->mapToGlobal(position));
  QApplication::sendEvent(tree->viewport(), &event);
  QVERIFY2(labels.contains(QStringLiteral("Use as Source/Destination...")),
           qPrintable(labels.join(QLatin1Char('|'))));
  QCOMPARE(requested, QStringList{QStringLiteral("docs")});
}

void UiTest::malformedRecordFailsTheComparison() {
  // A record that breaks the output contract fails the comparison and names
  // the line, instead of silently leaving that file out of view and plan.
  FakeRsync rsync(
      "case \"$*\" in\n"
      "  *--dry-run*) printf '%s\\n' "
      "'>f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|a.txt' "
      "'>f+++++++++|qt-rsync|oops|qt-rsync||qt-rsync|b.txt'; exit 0 ;;\n"
      "  *--list-only*) exec sleep 5 ;;\n"
      "esac\n");
  ui::MainWindow window;
  window.findChild<QLineEdit*>("source-edit")->setText(gSrc);
  window.findChild<QLineEdit*>("destination-edit")->setText(gDst);
  QAbstractButton* compare = buttonWithText(window, QStringLiteral("Compare"));
  QVERIFY(compare != nullptr);
  compare->click();
  auto* status = window.findChild<QLineEdit*>("status-label");
  QTRY_VERIFY_WITH_TIMEOUT(status->text().startsWith(QStringLiteral("Compare failed")),
                           5000);
  QCOMPARE(status->text(),
           QStringLiteral("Compare failed: could not parse rsync output: line 2: "
                          "Invalid size field: 'oops'"));
  QVERIFY(journalText(window).contains(
      QStringLiteral("Unparsed rsync line: >f+++++++++|qt-rsync|oops|")));
  QVERIFY(compare->isEnabled());
  // The destination listing it started is stopped and changes nothing.
  QTest::qWait(300);
  QVERIFY(status->text().startsWith(QStringLiteral("Compare failed")));
  QVERIFY(!journalText(window).contains(QStringLiteral("Comparison complete")));
  QAbstractButton* sync = buttonWithText(window, QStringLiteral("Synchronize"));
  QVERIFY(sync != nullptr);
  QVERIFY(!sync->isEnabled());
}

void UiTest::metadataWatchdogCompletesTheComparison() {
  // A destination listing that prints nothing (a hung remote or network
  // mount) is stopped, and the comparison completes without sizes and dates.
  FakeRsync rsync(
      "case \"$*\" in\n"
      "  *--dry-run*) printf '%s\\n' "
      "'>f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|a.txt'; exit 0 ;;\n"
      "  *--list-only*) exec sleep 10 ;;\n"
      "esac\n");
  ui::MainWindow window;
  auto* watchdog = window.findChild<QTimer*>(QStringLiteral("metadata-watchdog"));
  QVERIFY(watchdog != nullptr);
  QCOMPARE(watchdog->interval(), 60000);
  watchdog->setInterval(300);
  window.findChild<QLineEdit*>("source-edit")->setText(gSrc);
  window.findChild<QLineEdit*>("destination-edit")->setText(gDst);
  buttonWithText(window, QStringLiteral("Compare"))->click();
  auto* status = window.findChild<QLineEdit*>("status-label");
  QTRY_VERIFY_WITH_TIMEOUT(
      status->text().startsWith(QStringLiteral("Comparison complete")), 5000);
  QCOMPARE(status->text(),
           QStringLiteral("Comparison complete: 1 changed item(s); destination "
                          "metadata timed out"));
  QVERIFY(journalText(window).contains(QStringLiteral(
      "Destination metadata listing timed out after 0 s without output")));
  QVERIFY(buttonWithText(window, QStringLiteral("Compare"))->isEnabled());
}

void UiTest::missingLocalDirectoriesAreRefused() {
  FakeRsync rsync("touch \"$0.ran\"\nexit 0\n");
  const QString missingSource = gSrc + QStringLiteral("-missing");
  const QString missingDestination = gDst + QStringLiteral("-missing");
  // Startup: remembered locations that disappeared are reported.
  {
    ui::MainWindow window;
    window.findChild<QLineEdit*>("source-edit")->setText(missingSource);
    window.findChild<QLineEdit*>("destination-edit")->setText(gDst);
    window.applyStartupOptions(app::StartupOptions());
    QVERIFY2(journalText(window).contains(
                 QStringLiteral("Missing: Source: %1 does not exist.").arg(missingSource)),
             qPrintable(journalText(window)));
  }
  ui::MainWindow window;
  window.findChild<QLineEdit*>("source-edit")->setText(missingSource);
  window.findChild<QLineEdit*>("destination-edit")->setText(missingDestination);
  // Compare refuses with a warning and never starts rsync.
  QString message;
  closeNextModal(&message);
  buttonWithText(window, QStringLiteral("Compare"))->click();
  QTRY_VERIFY_WITH_TIMEOUT(!message.isEmpty(), 3000);
  QVERIFY(message.contains(QStringLiteral("Source: %1 does not exist.").arg(missingSource)));
  QVERIFY(message.contains(
      QStringLiteral("Destination: %1 does not exist.").arg(missingDestination)));
  QVERIFY(message.contains(QStringLiteral("Create the directory or choose another location.")));
  auto* status = window.findChild<QLineEdit*>("status-label");
  QVERIFY(status->text().startsWith(QStringLiteral("Comparison cancelled: Source: ")));
  QVERIFY(buttonWithText(window, QStringLiteral("Compare"))->isEnabled());
  // A file where a folder belongs is refused too.
  QFile plain(gSrc + QStringLiteral("/plain-file"));
  QVERIFY(plain.open(QIODevice::WriteOnly));
  plain.close();
  window.findChild<QLineEdit*>("source-edit")->setText(plain.fileName());
  window.findChild<QLineEdit*>("destination-edit")->setText(gDst);
  message.clear();
  closeNextModal(&message);
  buttonWithText(window, QStringLiteral("Compare"))->click();
  QTRY_VERIFY_WITH_TIMEOUT(!message.isEmpty(), 3000);
  QVERIFY(message.contains(QStringLiteral("is not a directory.")));
  // The open button warns instead of silently opening nothing.
  window.findChild<QLineEdit*>("source-edit")->setText(missingSource);
  message.clear();
  closeNextModal(&message);
  QToolButton* open = nullptr;
  for (QToolButton* button : window.findChildren<QToolButton*>()) {
    if (button->accessibleName() == QLatin1String("Open the Source directory")) open = button;
  }
  QVERIFY(open != nullptr);
  open->click();
  QTRY_VERIFY_WITH_TIMEOUT(!message.isEmpty(), 3000);
  QVERIFY(message.startsWith(QStringLiteral("Source directory does not exist:")));
  QVERIFY(journalText(window).contains(QStringLiteral("Source directory does not exist: ")));
}

void UiTest::toolDialogWarnsAboutUnknownPlaceholders() {
  ui::SettingsDialog dialog;
  QPushButton* add = nullptr;
  for (QPushButton* button : dialog.findChildren<QPushButton*>()) {
    if (button->text() == QLatin1String("Add...")) add = button;
  }
  QVERIFY(add != nullptr);
  QStringList seen;
  QTimer::singleShot(50, [&seen]() {
    QWidget* modal = QApplication::activeModalWidget();
    if (modal == nullptr) return;
    auto* warning = modal->findChild<QLabel*>(QStringLiteral("tool-placeholder-warning"));
    QLineEdit* command = modal->findChildren<QLineEdit*>().value(1);
    if (warning != nullptr && command != nullptr) {
      seen.append(warning->isHidden() ? QStringLiteral("hidden") : warning->text());
      command->setText(QStringLiteral("kate %q %d/%f %z"));
      seen.append(warning->isHidden() ? QStringLiteral("hidden") : warning->text());
      command->setText(QStringLiteral("kate %d/%f %%"));
      seen.append(warning->isHidden() ? QStringLiteral("hidden") : warning->text());
    }
    modal->close();
  });
  add->click();
  QCOMPARE(seen, (QStringList{QStringLiteral("hidden"),
                              QStringLiteral("Unknown placeholder(s): %q, %z"),
                              QStringLiteral("hidden")}));
}

void UiTest::settingsDialogOpensOnASection() {
  ui::SettingsDialog dialog;
  auto* tabs = dialog.findChild<QTabWidget*>();
  QVERIFY(tabs != nullptr);
  dialog.showSection(QStringLiteral("logging"));
  QCOMPARE(tabs->tabText(tabs->currentIndex()), QStringLiteral("Logging"));
  dialog.showSection(QStringLiteral("tools"));
  QCOMPARE(tabs->tabText(tabs->currentIndex()), QStringLiteral("Tools"));
  dialog.showSection(QStringLiteral("advanced"));
  QCOMPARE(tabs->tabText(tabs->currentIndex()), QStringLiteral("Advanced"));
  // An unknown section falls back to the first tab.
  dialog.showSection(QStringLiteral("nonsense"));
  QCOMPARE(tabs->currentIndex(), 0);
}

void UiTest::sessionLogUsesLocalTimeWithOffset() {
  QTemporaryDir dir;
  EnvGuard configEnv("XDG_CONFIG_HOME");
  EnvGuard cacheEnv("XDG_CACHE_HOME");
  EnvGuard stateEnv("XDG_STATE_HOME");
  qputenv("XDG_CONFIG_HOME", (dir.path() + QStringLiteral("/config")).toUtf8());
  qputenv("XDG_CACHE_HOME", (dir.path() + QStringLiteral("/cache")).toUtf8());
  qputenv("XDG_STATE_HOME", (dir.path() + QStringLiteral("/state")).toUtf8());
  ui::MainWindow window;
  core::SyncProfile profile;
  profile.name = QStringLiteral("time-check");
  const QString profilePath =
      core::paths::profilesDirectory() + QStringLiteral("/time-check.json");
  core::storage::saveProfile(profilePath, profile);
  QMetaObject::invokeMethod(&window, "loadProfileFile", Q_ARG(QString, profilePath));
  const QString logPath =
      dir.path() + QStringLiteral("/cache/qt-rsync/time-check-journal.log");
  // Any journaled status reaches the session journal.
  window.findChild<QLineEdit*>("source-edit")->clear();
  buttonWithText(window, QStringLiteral("Compare"))->click();
  QFile file(logPath);
  QVERIFY(file.open(QIODevice::ReadOnly | QIODevice::Text));
  const QStringList lines =
      QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
  QVERIFY(lines.size() >= 2);
  QVERIFY(lines.first().startsWith(QStringLiteral("===== qt-rsync session ")));
  const QString last = lines.last();
  const QString stamp = last.section(QLatin1Char(' '), 0, 0);
  const QDateTime parsed = QDateTime::fromString(stamp, Qt::ISODateWithMs);
  QVERIFY2(parsed.isValid(), qPrintable(last));
  QVERIFY2(stamp.contains(QLatin1Char('T')) &&
               (stamp.endsWith(QLatin1Char('Z')) || stamp.at(stamp.size() - 6) == u'+' ||
                stamp.at(stamp.size() - 6) == u'-'),
           qPrintable(stamp));
  QCOMPARE(parsed.offsetFromUtc(), QDateTime::currentDateTime().offsetFromUtc());
  QCOMPARE(last.section(QLatin1Char(' '), 1), QStringLiteral("Enter Source and Destination first."));
}

void UiTest::unmarkedActionColourStaysUnmarked() {
  // An empty colour means "do not mark this action". Opening and saving
  // Settings used to turn it back into the default colour.
  const QString key = QStringLiteral("colours/actions/") +
                      core::storage::actionColourKeys().at(3);
  {
    core::storage::Settings settings;
    settings.setValue(key, QString());
  }
  {
    ui::SettingsDialog dialog;
    QTableWidget* colours = nullptr;
    for (QTableWidget* table : dialog.findChildren<QTableWidget*>()) {
      if (table->columnCount() == 3 && table->rowCount() == 5) colours = table;
    }
    QVERIFY(colours != nullptr);
    QCOMPARE(colours->item(3, 2)->checkState(), Qt::Unchecked);
    QCOMPARE(colours->item(0, 2)->checkState(), Qt::Checked);
    QMetaObject::invokeMethod(&dialog, "save");
  }
  core::storage::Settings settings;
  QCOMPARE(settings.value(key, QStringLiteral("#default")).toString(), QString());
}

void UiTest::verificationReusesTheReviewedComparison() {
  // By default Verify checks the plan against the reviewed comparison: a
  // second dry run would re-scan the live tree.
  QTemporaryDir log;
  const QString calls = log.path() + QStringLiteral("/calls");
  FakeRsync rsync(QByteArray("echo \"$*\" >> '") + calls.toUtf8() + "'\n"
                  "case \"$*\" in\n"
                  "  *--dry-run*) printf '%s\\n' "
                  "'>f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|a.txt' ;;\n"
                  "esac\n");
  ui::MainWindow window;
  window.findChild<QLineEdit*>("source-edit")->setText(gSrc);
  window.findChild<QLineEdit*>("destination-edit")->setText(gDst);
  buttonWithText(window, QStringLiteral("Compare"))->click();
  auto* status = window.findChild<QLineEdit*>("status-label");
  QTRY_VERIFY_WITH_TIMEOUT(
      status->text().startsWith(QStringLiteral("Comparison complete")), 5000);
  QTest::qWait(200);
  const auto dryRuns = [&calls]() {
    QFile file(calls);
    if (!file.open(QIODevice::ReadOnly)) return -1;
    return static_cast<int>(file.readAll().count("--dry-run"));
  };
  const int before = dryRuns();
  QMetaObject::invokeMethod(&window, "verifyPlan");
  QCOMPARE(status->text(), QStringLiteral("Selected decisions verified."));
  QTest::qWait(200);
  QCOMPARE(dryRuns(), before);
  const QString journal = journalText(window);
  QVERIFY(journal.contains(
      QStringLiteral("Verification used the existing comparison; no second rsync run.")));
  QVERIFY2(journal.contains(QStringLiteral(
               "Decisions verified, selected: new 1, updated 0, metadata 0, "
               "deleted 0; 1 item, 1 B")),
           qPrintable(journal));
  QAbstractButton* sync = buttonWithText(window, QStringLiteral("Synchronize"));
  QVERIFY(sync != nullptr && sync->isEnabled());
}

void UiTest::rsyncVerificationMismatchDoesNotBlockSync() {
  // With the opt-in rsync check, a live tree that changed between the two
  // runs shows a bounded dialog; synchronization stays available.
  QTemporaryDir dir;
  EnvGuard configEnv("XDG_CONFIG_HOME");
  EnvGuard stateEnv("XDG_STATE_HOME");
  QDir().mkpath(dir.path() + QStringLiteral("/config/qt-rsync"));
  {
    QFile settings(dir.path() + QStringLiteral("/config/qt-rsync/settingsrc"));
    QVERIFY(settings.open(QIODevice::WriteOnly));
    settings.write("[verification]\nenabled=true\nrsync=true\n");
  }
  qputenv("XDG_CONFIG_HOME", (dir.path() + QStringLiteral("/config")).toUtf8());
  qputenv("XDG_STATE_HOME", (dir.path() + QStringLiteral("/state")).toUtf8());
  core::SyncProfile profile;
  profile.name = QStringLiteral("mismatch");
  const QString profilePath =
      core::paths::profilesDirectory() + QStringLiteral("/mismatch.json");
  core::storage::saveProfile(profilePath, profile);
  const QString counter = dir.path() + QStringLiteral("/runs");
  FakeRsync rsync(QByteArray("case \"$*\" in\n"
                             "  *--dry-run*)\n"
                             "    if [ -e '") + counter.toUtf8() + "' ]; then\n"
                  "      printf '%s\\n' '>f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|b.txt'\n"
                  "    else\n"
                  "      touch '" + counter.toUtf8() + "'\n"
                  "      printf '%s\\n' '>f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|a.txt'\n"
                  "    fi ;;\n"
                  "esac\n");
  {
    ui::MainWindow window;
    QMetaObject::invokeMethod(&window, "loadProfileFile", Q_ARG(QString, profilePath));
    window.findChild<QLineEdit*>("source-edit")->setText(gSrc);
    window.findChild<QLineEdit*>("destination-edit")->setText(gDst);
    buttonWithText(window, QStringLiteral("Compare"))->click();
    auto* status = window.findChild<QLineEdit*>("status-label");
    QTRY_VERIFY_WITH_TIMEOUT(
        status->text().startsWith(QStringLiteral("Comparison complete")), 5000);
    QTest::qWait(200);
    QString message;
    bool detailsButton = false;
    bool detailBox = true;
    QTimer::singleShot(50, [&]() {
      auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
      if (box == nullptr) return;
      message = box->text();
      detailsButton = box->findChild<QPushButton*>(QStringLiteral("mismatch-details")) != nullptr;
      detailBox = box->findChild<QTextEdit*>() != nullptr;
      box->close();
    });
    QMetaObject::invokeMethod(&window, "verifyPlan");
    QTRY_VERIFY_WITH_TIMEOUT(!message.isEmpty(), 5000);
    QVERIFY(message.contains(QStringLiteral("Synchronization is not blocked")));
    // Details are a file, not a text box in the dialog.
    QVERIFY(detailsButton);
    QVERIFY(!detailBox);
    QCOMPARE(status->text(),
             QStringLiteral("Verification found a mismatch: 1 missing, 1 unexpected."));
    // The journal has the summary and the report files, not the mismatches.
    const QString journal = journalText(window);
    QVERIFY(!journal.contains(QStringLiteral("a.txt (create")));
    QVERIFY(journal.contains(QStringLiteral("rsync verification finished in")));
    const QRegularExpression reportLine(QStringLiteral("Verification mismatch report: (\\S+)"));
    const QString reportPath = reportLine.match(journal).captured(1);
    QVERIFY2(reportPath.startsWith(core::paths::tempRootPath() + QLatin1Char('/')),
             qPrintable(reportPath));
    QVERIFY2(reportPath.contains(QStringLiteral("mismatch-report-")) &&
                 reportPath.endsWith(QStringLiteral(".txt")),
             qPrintable(reportPath));
    const QRegularExpression listsLine(
        QStringLiteral("Full lists for a diff tool: (\\S+) (\\S+)"));
    const auto lists = listsLine.match(journal);
    QVERIFY(lists.captured(1).contains(QStringLiteral("mismatch-plan-")));
    QVERIFY(lists.captured(2).contains(QStringLiteral("mismatch-rsync-")));
    QVERIFY(lists.captured(1).startsWith(core::paths::tempRootPath() + QLatin1Char('/')));
    QVERIFY(lists.captured(2).startsWith(core::paths::tempRootPath() + QLatin1Char('/')));
    const QString report = readFile(reportPath);
    QVERIFY2(report.contains(QStringLiteral("1 missing (plan only), 1 unexpected (rsync only)")),
             qPrintable(report));
    const QStringList rows = report.split(QLatin1Char('\n'));
    const auto row = [&rows](const QString& path) {
      for (const QString& line : rows) {
        if (line.endsWith(QLatin1Char(' ') + path)) return line.simplified();
      }
      return QString();
    };
    QCOMPARE(row(QStringLiteral("a.txt")), QStringLiteral("create, file - a.txt"));
    QCOMPARE(row(QStringLiteral("b.txt")), QStringLiteral("- create, file b.txt"));
    QCOMPARE(readFile(lists.captured(1)).simplified(), QStringLiteral("create, file a.txt"));
    QCOMPARE(readFile(lists.captured(2)).simplified(), QStringLiteral("create, file b.txt"));
    QAbstractButton* sync = buttonWithText(window, QStringLiteral("Synchronize"));
    QVERIFY(sync != nullptr && sync->isEnabled());
  }
}

void UiTest::tempRootHoldsSpoolRulesDiffAndReports() {
  // All transient files share one PID-named directory: the decision rules,
  // one spool per rsync run, diff staging and the mismatch reports.
  QTemporaryDir dir;
  EnvGuard configEnv("XDG_CONFIG_HOME");
  EnvGuard cacheEnv("XDG_CACHE_HOME");
  EnvGuard stateEnv("XDG_STATE_HOME");
  qputenv("XDG_CONFIG_HOME", (dir.path() + QStringLiteral("/config")).toUtf8());
  qputenv("XDG_CACHE_HOME", (dir.path() + QStringLiteral("/cache")).toUtf8());
  qputenv("XDG_STATE_HOME", (dir.path() + QStringLiteral("/state")).toUtf8());
  QDir().mkpath(dir.path() + QStringLiteral("/config/qt-rsync"));
  {
    QFile settings(dir.path() + QStringLiteral("/config/qt-rsync/settingsrc"));
    QVERIFY(settings.open(QIODevice::WriteOnly));
    settings.write("[verification]\nenabled=true\nrsync=true\n");
  }
  const QString marker = dir.path() + QStringLiteral("/rsync-started");
  const QString counter = dir.path() + QStringLiteral("/runs");
  FakeRsync rsync(QByteArray("case \"$*\" in\n"
                             "  *--dry-run*)\n"
                             "    : > '" + marker.toUtf8() + "'\n"
                             "    sleep 1\n"
                             "    if [ -e '" + counter.toUtf8() + "' ]; then\n"
                             "      printf '%s\\n' "
                             "'>f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|b.txt'\n"
                             "    else\n"
                             "      touch '" + counter.toUtf8() + "'\n"
                             "      printf '%s\\n' "
                             "'>f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|a.txt'\n"
                             "    fi ;;\n"
                             "esac\n"));
  core::SyncProfile profile;
  profile.name = QStringLiteral("temp-root");
  const QString profilePath =
      core::paths::profilesDirectory() + QStringLiteral("/temp-root.json");
  core::storage::saveProfile(profilePath, profile);

  ui::MainWindow window;
  QMetaObject::invokeMethod(&window, "loadProfileFile", Q_ARG(QString, profilePath));
  const QString root = core::paths::tempRootPath();
  QVERIFY(QFileInfo::exists(root));
  QVERIFY(QFileInfo::exists(core::paths::diffDirectory()));
  QVERIFY2(QDir(root).entryList({QStringLiteral("qt-rsync-*")}, QDir::Files).isEmpty(),
           "legacy temp names must not be created");

  window.findChild<QLineEdit*>("source-edit")->setText(gSrc);
  window.findChild<QLineEdit*>("destination-edit")->setText(gDst);
  buttonWithText(window, QStringLiteral("Compare"))->click();
  QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(marker), 5000);
  const auto spoolFiles = [&root]() {
    return QDir(root).entryList({QStringLiteral("rsync-*")}, QDir::Files);
  };
  QVERIFY2(!spoolFiles().isEmpty(), "an rsync run must have a numbered spool file");
  for (const QString& name : spoolFiles()) {
    QVERIFY2(QRegularExpression(QStringLiteral("^rsync-\\d+$"))
                 .match(name)
                 .hasMatch(),
             qPrintable(name));
  }
  QFile::remove(marker);
  auto* status = window.findChild<QLineEdit*>("status-label");
  QTRY_VERIFY_WITH_TIMEOUT(
      status->text().startsWith(QStringLiteral("Comparison complete")), 5000);
  QTRY_VERIFY_WITH_TIMEOUT(spoolFiles().isEmpty(), 2000);

  QString message;
  QTimer closer;
  closer.setInterval(50);
  QObject::connect(&closer, &QTimer::timeout, [&]() {
    auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
    if (box == nullptr) return;
    message = box->text();
    box->close();
    closer.stop();
  });
  closer.start();
  QMetaObject::invokeMethod(&window, "verifyPlan");
  QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(marker), 5000);
  QVERIFY(QFile::exists(root + QStringLiteral("/plan.rules")));
  QVERIFY2(!spoolFiles().isEmpty(), "verification must use its own spool file");
  QFile::remove(marker);
  QTRY_VERIFY_WITH_TIMEOUT(!message.isEmpty(), 5000);
  QVERIFY(message.contains(QStringLiteral("Synchronization is not blocked")));
  QTRY_VERIFY_WITH_TIMEOUT(spoolFiles().isEmpty(), 2000);

  const QStringList reports =
      QDir(root).entryList({QStringLiteral("temp-root-*.txt")}, QDir::Files);
  QCOMPARE(reports.size(), 3);
  int reportCount = 0;
  int planCount = 0;
  int rsyncCount = 0;
  for (const QString& name : reports) {
    if (name.contains(QStringLiteral("-report-"))) ++reportCount;
    if (name.contains(QStringLiteral("-plan-"))) ++planCount;
    if (name.contains(QStringLiteral("-rsync-"))) ++rsyncCount;
  }
  QCOMPARE(reportCount, 1);
  QCOMPARE(planCount, 1);
  QCOMPARE(rsyncCount, 1);
  QVERIFY(QDir(root).entryList({QStringLiteral("verify-*")}, QDir::Files).isEmpty());
  QVERIFY(QDir(dir.path() + QStringLiteral("/cache/qt-rsync"))
              .entryList({QStringLiteral("*.txt")}, QDir::Files)
              .isEmpty());
}

void UiTest::syncDialogSaysWhatVerificationRan() {
  core::SyncProfile profile;
  profile.source = core::parseEndpoint(QStringLiteral("/src/"));
  profile.destination = core::parseEndpoint(QStringLiteral("/dst/"));
  const core::ExecutionPlan plan = core::buildExecutionPlan(
      profile, fileChanges({QStringLiteral("a.txt")}), core::Decisions());
  const auto texts = [&](bool verified, bool secondDryRun) {
    ui::SyncDialog dialog(profile, plan, QStringLiteral("/tmp/rules"), nullptr,
                          verified, secondDryRun);
    return QStringList{
        dialog.findChild<QLabel*>(QStringLiteral("confirmation-heading"))->text(),
        dialog.findChild<QLabel*>(QStringLiteral("confirmation-details"))->text()};
  };
  QStringList unverified = texts(false, false);
  QVERIFY(unverified[0].startsWith(QStringLiteral("Review selected synchronization")));
  QVERIFY(unverified[1].startsWith(QStringLiteral("Confirming runs write-capable")));
  QStringList local = texts(true, false);
  QVERIFY(local[0].startsWith(QStringLiteral("Review verified synchronization")));
  QVERIFY(local[1].contains(QStringLiteral("verified against the reviewed comparison")));
  QVERIFY(!local[1].contains(QStringLiteral("second dry run")));
  QStringList dryRun = texts(true, true);
  QVERIFY(dryRun[1].startsWith(
      QStringLiteral("This confirmation is based on a verified second dry run.")));
  // Command and rules share a splitter instead of fixed-height boxes.
  ui::SyncDialog dialog(profile, plan, QStringLiteral("/tmp/rules"));
  auto* splitter = dialog.findChild<QSplitter*>(QStringLiteral("confirmation-preview-splitter"));
  QVERIFY(splitter != nullptr);
  QCOMPARE(splitter->orientation(), Qt::Vertical);
  QCOMPARE(splitter->count(), 2);
}

void UiTest::conflictReviewFollowsTheDetectionSetting() {
  const auto conflictBox = [](QWidget& parent) -> QCheckBox* {
    for (QCheckBox* box : parent.findChildren<QCheckBox*>()) {
      if (box->accessibleName() == QLatin1String("Review changed decisions")) return box;
    }
    return nullptr;
  };
  {
    core::storage::Settings settings;
    settings.setValue(QStringLiteral("decisions/detect-inherited"), false);
  }
  {
    ui::MainWindow window;
    window.show();
    QVERIFY(conflictBox(window) != nullptr);
    QVERIFY(!conflictBox(window)->isVisible());
  }
  {
    core::storage::Settings settings;
    settings.setValue(QStringLiteral("decisions/detect-inherited"), true);
  }
  {
    ui::MainWindow window;
    window.show();
    QVERIFY(conflictBox(window)->isVisible());
  }
  {
    core::storage::Settings settings;
    settings.setValue(QStringLiteral("decisions/detect-inherited"), false);
  }

  // An include on an item that became destination-only needs review.
  ui::ComparisonView view;
  ui::ActionFilterBar bar;
  view.setFilterBar(&bar);
  view.setChanges(fileChanges({QStringLiteral("a.txt"), QStringLiteral("b.txt")}));
  view.applyDecision(QStringLiteral("a.txt"), static_cast<int>(core::Decision::Include));
  QVector<core::Change> again = fileChanges({QStringLiteral("a.txt"), QStringLiteral("b.txt")});
  again[0].action = core::Action::DestinationOnly;
  view.setChanges(again, true, true);
  QCOMPARE(view.decisions().conflicts().keys(), QStringList{QStringLiteral("a.txt")});
  auto& store = view.store();
  const int a = store.path_to_id.at("a.txt");
  QVERIFY(store.conflict.at(a) != 0);
  bar.setConflictsAvailable(true);
  view.setConflictsVisible(true);
  const int allRows = static_cast<int>(store.visible.size());
  conflictBox(bar)->setChecked(true);
  // Only the compared folder and the item that needs review are left.
  QCOMPARE(static_cast<int>(store.visible.size()), 2);
  QCOMPARE(store.paths[store.visible[1]], std::string("a.txt"));
  QCOMPARE(view.acceptDefaultsForConflicts(), 1);
  QVERIFY(view.decisions().conflicts().isEmpty());
  QCOMPARE(store.conflict.at(a), char(0));
  QCOMPARE(static_cast<int>(store.visible.size()), 1);
  // Hiding the review controls switches the filter off.
  bar.setConflictsAvailable(false);
  view.setConflictsVisible(false);
  QVERIFY(!conflictBox(bar)->isChecked());
  QCOMPARE(static_cast<int>(store.visible.size()), allRows);
}

void UiTest::backupStatusIsJournaledOnce() {
  QTemporaryDir dir;
  const QString backup = dir.path() + QStringLiteral("/backup");
  QVERIFY(QDir().mkpath(backup));
  QFile old(backup + QStringLiteral("/old.txt"));
  QVERIFY(old.open(QIODevice::WriteOnly));
  old.close();
  ui::MainWindow window;
  window.findChild<QLineEdit*>("source-edit")->setText(gSrc);
  window.findChild<QLineEdit*>("destination-edit")->setText(gDst);
  app::StartupOptions options;
  options.backup = backup;
  window.applyStartupOptions(options);
  window.applyStartupOptions(options);
  const QString journal = journalText(window);
  QCOMPARE(journal.count(QStringLiteral("Backup directory is not empty; new backups may "
                                        "replace older files")),
           1);
  // A nested backup is reported with its validation message.
  options.backup = gDst + QStringLiteral("/backup");
  window.applyStartupOptions(options);
  QVERIFY2(journalText(window).contains(QStringLiteral(
               "Backup is inside Destination. Backup directory does not exist yet")),
           qPrintable(journalText(window)));
}

namespace {
// Writes settingsrc into a fresh config folder for the lifetime of the
// object and restores XDG_CONFIG_HOME afterwards.
class ScopedSettings {
 public:
  explicit ScopedSettings(const QByteArray& ini) : old_(qgetenv("XDG_CONFIG_HOME")) {
    QDir().mkpath(dir_.path() + QStringLiteral("/qt-rsync"));
    QFile file(dir_.path() + QStringLiteral("/qt-rsync/settingsrc"));
    if (file.open(QIODevice::WriteOnly)) file.write(ini);
    qputenv("XDG_CONFIG_HOME", dir_.path().toUtf8());
  }
  ~ScopedSettings() { qputenv("XDG_CONFIG_HOME", old_); }
  ScopedSettings(const ScopedSettings&) = delete;
  ScopedSettings& operator=(const ScopedSettings&) = delete;

 private:
  QTemporaryDir dir_;
  QByteArray old_;
};

}  // namespace

void UiTest::preloadListsSourceWithDestination() {
  // With inventory_preload the source listing runs while the destination
  // metadata is still being listed, and unchanged items need no later rsync.
  ScopedSettings settings("[advanced]\ninventory_preload=true\n");
  QTemporaryDir log;
  const QByteArray calls = (log.path() + QStringLiteral("/calls")).toUtf8();
  FakeRsync rsync("case \"$*\" in\n"
                  "  *--dry-run*) printf '%s\\n' "
                  "'>f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|new.txt' ;;\n"
                  "  *--list-only*/dst/*) echo dst-begin >> '" + calls + "'; sleep 0.5;\n"
                  "    printf '%s\\n' '-rw-r--r--          7 2026/11/20 10:00:00 same.txt';\n"
                  "    echo dst-end >> '" + calls + "' ;;\n"
                  "  *--list-only*) echo src >> '" + calls + "';\n"
                  "    printf '%s\\n' '-rw-r--r--          7 2026/11/20 10:00:00 same.txt' "
                  "'-rw-r--r--          1 2026/11/20 10:00:00 new.txt' ;;\n"
                  "esac\n");
  ui::MainWindow window;
  window.findChild<QLineEdit*>("source-edit")->setText(gSrc);
  window.findChild<QLineEdit*>("destination-edit")->setText(gDst);
  buttonWithText(window, QStringLiteral("Compare"))->click();
  auto* status = window.findChild<QLineEdit*>("status-label");
  QTRY_VERIFY_WITH_TIMEOUT(status->text().startsWith(QStringLiteral("Unchanged items: 1")),
                           5000);
  QCOMPARE(readFile(QString::fromUtf8(calls)).split(QLatin1Char('\n'), Qt::SkipEmptyParts),
           (QStringList{QStringLiteral("dst-begin"), QStringLiteral("src"),
                        QStringLiteral("dst-end")}));
  const QString journal = journalText(window);
  QVERIFY(journal.contains(QStringLiteral("Comparison complete: 1 changed item(s)")));
  QVERIFY(journal.contains(QStringLiteral("Unchanged items: 1 of 2 listed object(s)")));
  const model::DataStore& store = window.findChild<ui::ComparisonView*>()->store();
  QCOMPARE(store.path_to_id.count("same.txt"), std::size_t(1));
  // Showing unchanged items now lists nothing again.
  QTest::qWait(200);
  QCOMPARE(readFile(QString::fromUtf8(calls)).count(QStringLiteral("src")), 1);
}

void UiTest::twoPassListsWhatTheFiltersHid() {
  QTemporaryDir log;
  const QByteArray calls = (log.path() + QStringLiteral("/calls")).toUtf8();
  const QByteArray script =
      "echo \"$*\" >> '" + calls + "'\n"
      "case \"$*\" in\n"
      "  *--dry-run*) printf '%s\\n' "
      "'.f..t......|qt-rsync|1|qt-rsync|2026/11/20-10:00:00|qt-rsync|hidden.txt' ;;\n"
      "  *--list-only*excluded/*) printf '%s\\n' "
      "'-rw-r--r--          7 2026/11/20 10:00:00 other.txt' ;;\n"
      "  *--list-only*) printf '%s\\n' "
      "'-rw-r--r--          9 2026/11/21 11:00:00 hidden.txt' "
      "'-rw-r--r--          5 2026/11/21 11:00:00 excluded/big.bin' ;;\n"
      "esac\n";
  QTemporaryDir profiles;
  core::SyncProfile profile;
  profile.name = QStringLiteral("filtered");
  profile.source = core::parseEndpoint(gSrc + QLatin1Char('/'));
  profile.destination = core::parseEndpoint(gDst + QLatin1Char('/'));
  profile.filterText = QStringLiteral("- excluded/");
  profile.filters = core::filterTextToRules(profile.filterText);
  const QString path = profiles.path() + QStringLiteral("/filtered.json");
  core::storage::saveProfile(path, profile);
  const auto run = [&](const QByteArray& ini) -> QStringList {
    ScopedSettings settings(ini);
    FakeRsync rsync(script);
    QFile::remove(QString::fromUtf8(calls));
    ui::MainWindow window;
    QMetaObject::invokeMethod(&window, "loadProfileFile", Q_ARG(QString, path));
    buttonWithText(window, QStringLiteral("Compare"))->click();
    auto* status = window.findChild<QLineEdit*>("status-label");
    if (!QTest::qWaitFor(
            [status]() {
              return status->text().startsWith(QStringLiteral("Comparison complete"));
            },
            5000)) {
      return {QStringLiteral("timeout"), status->text(), journalText(window)};
    }
    const model::DataStore& store = window.findChild<ui::ComparisonView*>()->store();
    const int id = store.path_to_id.at("hidden.txt");
    QStringList result{
        QString::number(readFile(QString::fromUtf8(calls)).count(QStringLiteral("--list-only"))),
        QString::number(store.dest_sizes.at(id)), journalText(window)};
    QFile::remove(QString::fromUtf8(calls));
    return result;
  };
  // Default: one filtered listing; the hidden item gets no destination size.
  QStringList off = run("[advanced]\ndest_metadata_two_pass=false\n");
  QCOMPARE(off.at(0), QStringLiteral("1"));
  QCOMPARE(off.at(1), QStringLiteral("0"));
  // Two passes: an unfiltered listing fills in only what the filters hid.
  QStringList on = run("[advanced]\ndest_metadata_two_pass=true\n");
  QCOMPARE(on.at(0), QStringLiteral("2"));
  QCOMPARE(on.at(1), QStringLiteral("9"));
  QVERIFY2(on.at(2).contains(QStringLiteral(
               "Destination metadata, unfiltered pass: 1 of 1 object(s) hidden by the "
               "filters found")),
           qPrintable(on.at(2)));
}

void UiTest::verificationFollowsDecisionsAndStaleness() {
  // qpy's execution gate, observed through the sync confirmation: verified
  // after Verify, revoked by a decision change, granted again by another
  // Verify, and blocked while the comparison is stale.
  FakeRsync rsync("case \"$*\" in\n"
                  "  *--dry-run*) printf '%s\\n' "
                  "'>f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|a.txt' "
                  "'>f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|b.txt' ;;\n"
                  "esac\n");
  ui::MainWindow window;
  window.findChild<QLineEdit*>("source-edit")->setText(gSrc);
  window.findChild<QLineEdit*>("destination-edit")->setText(gDst);
  buttonWithText(window, QStringLiteral("Compare"))->click();
  auto* status = window.findChild<QLineEdit*>("status-label");
  QTRY_VERIFY_WITH_TIMEOUT(
      status->text().startsWith(QStringLiteral("Comparison complete")), 5000);
  QTest::qWait(200);
  QAbstractButton* sync = buttonWithText(window, QStringLiteral("Synchronize"));
  QVERIFY(sync != nullptr);
  // Opens the confirmation, records its heading and cancels it.
  const auto confirmationHeading = [&]() {
    QString heading;
    QTimer::singleShot(50, [&heading]() {
      QWidget* modal = QApplication::activeModalWidget();
      if (modal == nullptr) return;
      if (auto* label = modal->findChild<QLabel*>(QStringLiteral("confirmation-heading"))) {
        heading = label->text();
      }
      modal->close();
    });
    sync->click();
    return heading.section(QLatin1Char(' '), 0, 2);
  };
  QCOMPARE(confirmationHeading(), QStringLiteral("Review selected synchronization"));
  QMetaObject::invokeMethod(&window, "verifyPlan");
  QCOMPARE(status->text(), QStringLiteral("Selected decisions verified."));
  QCOMPARE(confirmationHeading(), QStringLiteral("Review verified synchronization"));
  // A decision change revokes the verification.
  auto* view = window.findChild<ui::ComparisonView*>();
  view->applyDecision(QStringLiteral("b.txt"), static_cast<int>(core::Decision::Exclude));
  QCOMPARE(confirmationHeading(), QStringLiteral("Review selected synchronization"));
  // Verify can run again after a success.
  QMetaObject::invokeMethod(&window, "verifyPlan");
  QCOMPARE(status->text(), QStringLiteral("Selected decisions verified."));
  QCOMPARE(confirmationHeading(), QStringLiteral("Review verified synchronization"));
  // A changed method makes the comparison stale; Verify is then blocked.
  auto* mode = window.findChild<QComboBox*>(QStringLiteral("mode-selector"));
  if (mode == nullptr) {
    for (QComboBox* box : window.findChildren<QComboBox*>()) {
      if (box->count() >= 3) mode = box;
    }
  }
  QVERIFY(mode != nullptr);
  mode->setCurrentIndex((mode->currentIndex() + 1) % mode->count());
  QMetaObject::invokeMethod(&window, "verifyPlan");
  QCOMPARE(status->text(),
           QStringLiteral("Verification blocked: the comparison is stale. Compare again."));
}

void UiTest::undoButtonFollowsDecisionHistory() {
  ui::MainWindow window;
  auto* view = window.findChild<ui::ComparisonView*>();
  view->setChanges(fileChanges({QStringLiteral("a.txt")}));
  auto* undo = window.findChild<QToolButton*>(QStringLiteral("undo-button"));
  QVERIFY(undo != nullptr);
  QVERIFY(!undo->isEnabled());
  view->applyDecision(QStringLiteral("a.txt"), static_cast<int>(core::Decision::Exclude));
  QVERIFY(undo->isEnabled());
  undo->click();
  QVERIFY(!undo->isEnabled());
  QVERIFY(!view->decisions().hasExplicit());
}

void UiTest::unknownDestinationSizeIsBlank() {
  // A size the destination listing did not report is unknown, not 0 B.
  ui::ComparisonView view;
  QVector<core::Change> changes = fileChanges({QStringLiteral("updated.txt"),
                                               QStringLiteral("gone.txt")});
  changes[0].action = core::Action::UpdateContent;
  changes[0].size = 500;
  changes[1].action = core::Action::Delete;
  changes[1].size.reset();
  view.setChanges(changes);
  QHash<QString, QPair<qlonglong, QString>> metadata;
  metadata.insert(QStringLiteral("gone.txt"), {320, QStringLiteral("t")});
  view.applyDestinationMetadata(metadata);
  auto* destination = comparisonPanes(view).at(2);
  QVERIFY(destination != nullptr);
  const auto& store = view.store();
  const auto shown = [&](const char* path) {
    const int row = store.row_of_id.at(store.path_to_id.at(path));
    return destination->model()->index(row, 7).data().toString();
  };
  QCOMPARE(shown("updated.txt"), QString());
  QCOMPARE(shown("gone.txt"), QStringLiteral("320 B"));
}

void UiTest::destinationFolderSizeExcludesListingSize() {
  ui::ComparisonView view;
  QVector<core::Change> changes = fileChanges({QStringLiteral("folder/a.txt")});
  changes[0].action = core::Action::UpdateContent;
  changes[0].size = 500;
  view.setChanges(changes);
  QHash<QString, QPair<qlonglong, QString>> metadata;
  metadata.insert(QStringLiteral("folder"), {4096, QStringLiteral("t")});
  metadata.insert(QStringLiteral("folder/a.txt"), {100, QStringLiteral("t")});
  view.applyDestinationMetadata(metadata);
  auto* destination = comparisonPanes(view).at(2);
  QVERIFY(destination != nullptr);
  const auto& store = view.store();
  const auto folderPath = QStringLiteral("folder").toStdString();
  const int folderId = store.path_to_id.at(folderPath);
  const int row = store.row_of_id.at(folderId);
  QCOMPARE(destination->model()->index(row, 7).data().toString(),
           QStringLiteral("100 B"));
  const int fileId = store.path_to_id.at(QStringLiteral("folder/a.txt").toStdString());
  const int fileRow = store.row_of_id.at(fileId);
  QCOMPARE(destination->model()->index(fileRow, 7).data().toString(),
           QStringLiteral("100 B"));
}

void UiTest::crashedCompareIsReportedAsAFailure() {
  // An rsync that dies from a signal is a failure, not an empty result.
  FakeRsync rsync("printf '%s\\n' '>f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|a.txt'\n"
                  "kill -SEGV $$\n");
  ui::MainWindow window;
  window.findChild<QLineEdit*>("source-edit")->setText(gSrc);
  window.findChild<QLineEdit*>("destination-edit")->setText(gDst);
  buttonWithText(window, QStringLiteral("Compare"))->click();
  auto* status = window.findChild<QLineEdit*>("status-label");
  QTRY_VERIFY_WITH_TIMEOUT(!status->text().startsWith(QStringLiteral("Comparing")) &&
                               !status->text().isEmpty() &&
                               status->text() != QStringLiteral("No profile loaded"),
                           5000);
  QVERIFY2(!status->text().startsWith(QStringLiteral("Comparison complete")),
           qPrintable(status->text()));
  QVERIFY2(status->text().contains(QStringLiteral("fail"), Qt::CaseInsensitive) ||
               status->text().contains(QStringLiteral("crash"), Qt::CaseInsensitive),
           qPrintable(status->text()));
  QVERIFY(buttonWithText(window, QStringLiteral("Compare"))->isEnabled());
}

void UiTest::revertedOptionsMakeTheComparisonCurrent() {
  // Staleness follows what the comparison was made with: changing an option
  // or a location and changing it back makes the comparison current again,
  // with its verification.
  FakeRsync rsync("case \"$*\" in\n"
                  "  *--dry-run*) printf '%s\\n' "
                  "'>f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|a.txt' ;;\n"
                  "esac\n");
  ui::MainWindow window;
  window.findChild<QLineEdit*>("source-edit")->setText(gSrc);
  window.findChild<QLineEdit*>("destination-edit")->setText(gDst);
  buttonWithText(window, QStringLiteral("Compare"))->click();
  auto* status = window.findChild<QLineEdit*>("status-label");
  QTRY_VERIFY_WITH_TIMEOUT(
      status->text().startsWith(QStringLiteral("Comparison complete")), 5000);
  QTest::qWait(200);
  QMetaObject::invokeMethod(&window, "verifyPlan");
  QCOMPARE(status->text(), QStringLiteral("Selected decisions verified."));
  QAbstractButton* sync = buttonWithText(window, QStringLiteral("Synchronize"));
  QComboBox* mode = nullptr;
  for (QComboBox* box : window.findChildren<QComboBox*>()) {
    if (box->count() >= 3) mode = box;
  }
  QVERIFY(mode != nullptr && sync != nullptr);
  const int original = mode->currentIndex();
  mode->setCurrentIndex((original + 1) % mode->count());
  QVERIFY(status->text().startsWith(QStringLiteral("Stale comparison: synchronization mode")));
  QVERIFY(!sync->isEnabled());
  mode->setCurrentIndex(original);
  QCOMPARE(status->text(),
           QStringLiteral("Comparison options restored; the comparison is current again."));
  QVERIFY(sync->isEnabled());
  // The verification made before the change is still valid.
  QString heading;
  QTimer::singleShot(50, [&heading]() {
    QWidget* modal = QApplication::activeModalWidget();
    if (modal == nullptr) return;
    if (auto* label = modal->findChild<QLabel*>(QStringLiteral("confirmation-heading"))) {
      heading = label->text();
    }
    modal->close();
  });
  sync->click();
  QVERIFY2(heading.startsWith(QStringLiteral("Review verified synchronization")),
           qPrintable(heading));
  // Two changes, reverted one at a time: current only after both.
  auto* destination = window.findChild<QLineEdit*>("destination-edit");
  const QString location = destination->text();
  mode->setCurrentIndex((original + 1) % mode->count());
  destination->setText(gSrc + QLatin1Char('/'));
  mode->setCurrentIndex(original);
  QVERIFY(status->text().startsWith(QStringLiteral("Stale comparison")));
  QVERIFY(!sync->isEnabled());
  destination->setText(location);
  QVERIFY(sync->isEnabled());
}

void UiTest::comparisonHasTheFocusAfterCompare() {
  FakeRsync rsync("case \"$*\" in\n"
                  "  *--dry-run*) printf '%s\\n' "
                  "'>f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|a.txt' ;;\n"
                  "esac\n");
  ui::MainWindow window;
  window.show();
  window.findChild<QLineEdit*>("source-edit")->setText(gSrc);
  window.findChild<QLineEdit*>("destination-edit")->setText(gDst);
  QAbstractButton* compare = buttonWithText(window, QStringLiteral("Compare"));
  compare->setFocus();
  compare->click();
  auto* status = window.findChild<QLineEdit*>("status-label");
  QTRY_VERIFY_WITH_TIMEOUT(
      status->text().startsWith(QStringLiteral("Comparison complete")), 5000);
  auto* view = window.findChild<ui::ComparisonView*>();
  QWidget* focused = window.focusWidget();
  QVERIFY(focused != nullptr);
  QVERIFY2(qobject_cast<QTableView*>(focused) != nullptr && view->isAncestorOf(focused),
           focused->metaObject()->className());
}

void UiTest::preservedDecisionsKeepTheirUndoSteps() {
  ui::ComparisonView view;
  view.setChanges(fileChanges({QStringLiteral("a.txt"), QStringLiteral("b.txt"),
                               QStringLiteral("c.txt")}));
  view.applyDecision(QStringLiteral("a.txt"), static_cast<int>(core::Decision::Exclude));
  view.markDelete(QStringLiteral("c.txt"));
  view.applyDecision(QStringLiteral("b.txt"), static_cast<int>(core::Decision::Exclude));
  // Re-compare with Preserve: c.txt is gone, so its delete request is
  // dropped; the excludes and their steps stay.
  view.setChanges(fileChanges({QStringLiteral("a.txt"), QStringLiteral("b.txt")}), true);
  auto& decisions = view.decisions();
  QCOMPARE(decisions.explicitDecision(QStringLiteral("c.txt")), core::Decision::Inherit);
  QVERIFY(view.undoDecision());
  QCOMPARE(decisions.explicitDecision(QStringLiteral("b.txt")), core::Decision::Inherit);
  QCOMPARE(decisions.explicitDecision(QStringLiteral("a.txt")), core::Decision::Exclude);
  // Undo never brings back the dropped delete request.
  QCOMPARE(decisions.explicitDecision(QStringLiteral("c.txt")), core::Decision::Inherit);
  QVERIFY(view.undoDecision());
  QCOMPARE(decisions.explicitDecision(QStringLiteral("a.txt")), core::Decision::Inherit);
  QCOMPARE(decisions.explicitDecision(QStringLiteral("c.txt")), core::Decision::Inherit);
  QVERIFY(!view.undoDecision());
  // Redo replays what is still valid.
  QVERIFY(view.redoDecision());
  QCOMPARE(decisions.explicitDecision(QStringLiteral("a.txt")), core::Decision::Exclude);
  // Without Preserve the comparison starts fresh, history included.
  view.setChanges(fileChanges({QStringLiteral("a.txt"), QStringLiteral("b.txt")}), false);
  QVERIFY(!view.undoDecision());
}

void UiTest::overviewVisualAndSyncModes() {
  // Visual counts what the comparison shows; Sync counts what the plan
  // synchronizes and lists what it leaves out under "Not synced".
  ui::ComparisonView view;
  ui::ActionFilterBar bar;
  view.setFilterBar(&bar);
  QVector<core::Change> changes = fileChanges(
      {QStringLiteral("a/x.txt"), QStringLiteral("a/y.txt"), QStringLiteral("b/z.txt"),
       QStringLiteral("gone.txt")});
  changes[0].size = 100;
  changes[1].action = core::Action::UpdateContent;
  changes[1].size = 20;
  changes[2].size = 3;
  changes[3].action = core::Action::DestinationOnly;  // kept in Update mode
  changes[3].size.reset();
  view.setChanges(changes);
  QHash<QString, QPair<qlonglong, QString>> metadata;
  metadata.insert(QStringLiteral("gone.txt"), {7000, QStringLiteral("t")});
  view.applyDestinationMetadata(metadata);
  auto& store = view.store();
  model::OverviewModel overview;
  const auto row = [&overview](const QString& name) {
    for (int r = 0; r < overview.rowCount(); ++r) {
      const QModelIndex index = overview.index(r, 0);
      if (overview.data(index).toString() == name) {
        return QPair<qlonglong, QString>(overview.data(index.siblingAtColumn(2)).toLongLong(),
                                         overview.data(index.siblingAtColumn(3)).toString());
      }
    }
    return QPair<qlonglong, QString>(-1, QString());
  };
  // Visual, all filters on: every change shown, destination-only included.
  overview.build(store, model::OverviewModel::Visual);
  QCOMPARE(row(QStringLiteral("Total")).first, 4LL);
  QCOMPARE(row(QStringLiteral("Not synced")).first, -1LL);
  // Hiding new items hides them from the overview too.
  QCheckBox* createBox = bar.findChild<QCheckBox*>(QStringLiteral("create-checkbox"));
  QVERIFY(createBox != nullptr);
  createBox->setChecked(false);
  overview.build(store, model::OverviewModel::Visual);
  QCOMPARE(row(QStringLiteral("Total")).first, 2LL);  // a/y.txt and gone.txt
  // Collapsing a folder does not change the counts.
  view.foldAll(true);
  overview.build(store, model::OverviewModel::Visual);
  QCOMPARE(row(QStringLiteral("Total")).first, 2LL);
  view.foldAll(false);
  createBox->setChecked(true);

  // Sync: what Synchronize will do, whatever the filters show, in the same
  // plain tree; the excluded file and the kept destination-only item are
  // not in it.
  view.applyDecision(QStringLiteral("a/x.txt"), static_cast<int>(core::Decision::Exclude));
  createBox->setChecked(false);
  overview.build(store, model::OverviewModel::Sync);
  QCOMPARE(row(QStringLiteral("Total")), (QPair<qlonglong, QString>(2LL, QStringLiteral("23 B"))));
  QCOMPARE(overview.rowCount(), 1);  // only Total at the top
  // Including the excluded item puts it back.
  view.applyDecision(QStringLiteral("a/x.txt"), static_cast<int>(core::Decision::Inherit));
  if (!overview.update_counts(store)) overview.build(store, model::OverviewModel::Sync);
  QCOMPARE(row(QStringLiteral("Total")).first, 3LL);
  // A folder with nothing to synchronize is not listed.
  view.applyDecision(QStringLiteral("b/z.txt"), static_cast<int>(core::Decision::Exclude));
  if (!overview.update_counts(store)) overview.build(store, model::OverviewModel::Sync);
  const QModelIndex total = overview.index(0, 0);
  QStringList folders;
  for (int r = 0; r < overview.rowCount(total); ++r) {
    folders << overview.data(overview.index(r, 0, total)).toString();
  }
  QCOMPARE(folders, QStringList{QStringLiteral("a")});
  // Visual with Show excluded only lists the excluded items: the summary of
  // what is left out.
  createBox->setChecked(true);
  QCheckBox* excluded = bar.findChild<QCheckBox*>(QStringLiteral("excluded-checkbox"));
  QVERIFY(excluded != nullptr);
  excluded->setChecked(true);
  for (QCheckBox* box : bar.findChildren<QCheckBox*>()) {
    if (box->objectName().endsWith(QLatin1String("-checkbox")) &&
        box->objectName() != QLatin1String("excluded-checkbox") &&
        box != bar.findChild<QCheckBox*>(QStringLiteral("overview-sync-checkbox")) &&
        box != bar.findChild<QCheckBox*>(QStringLiteral("unchanged-checkbox")) &&
        box != bar.findChild<QCheckBox*>(QStringLiteral("directories-checkbox"))) {
      box->setChecked(false);
    }
  }
  overview.build(store, model::OverviewModel::Visual);
  QCOMPARE(row(QStringLiteral("Total")).first, 1LL);  // b/z.txt

}

void UiTest::overviewVisualCountsExcludedRows() {
  // Visual mode counts what the list shows, whatever its decision: with
  // "Show only excluded" the overview and the stats summarize the excluded
  // items instead of showing empty folders.
  ui::ComparisonView view;
  ui::ActionFilterBar bar;
  view.setFilterBar(&bar);
  QVector<core::Change> changes = fileChanges(
      {QStringLiteral("a/x.txt"), QStringLiteral("a/sub/y.txt"), QStringLiteral("b/z.txt")});
  changes[0].size = 100;
  changes[1].size = 20;
  changes[2].size = 3;
  for (const QString& folder : {QStringLiteral("a"), QStringLiteral("a/sub")}) {
    core::Change directory;
    directory.path = folder;
    directory.action = core::Action::Create;
    directory.kind = core::Kind::Directory;
    changes << directory;
  }
  view.setChanges(changes);
  view.applyDecision(QStringLiteral("a"), static_cast<int>(core::Decision::Exclude));
  QCheckBox* excluded = bar.findChild<QCheckBox*>(QStringLiteral("excluded-checkbox"));
  QVERIFY(excluded != nullptr);
  excluded->setChecked(true);
  for (QCheckBox* box : bar.findChildren<QCheckBox*>()) {
    const QString name = box->objectName();
    if (name.endsWith(QLatin1String("-checkbox")) && name != QLatin1String("excluded-checkbox") &&
        name != QLatin1String("overview-sync-checkbox") &&
        name != QLatin1String("directories-checkbox")) {
      box->setChecked(false);
    }
  }
  auto& store = view.store();
  QStringList listed;
  for (int id : store.visible) listed << QString::fromStdString(store.paths[id]);
  QCOMPARE(listed.size(), 5);  // root, a, a/x.txt, a/sub, a/sub/y.txt
  ui::OverviewPane pane;
  pane.rebuild(store);
  auto* tree = pane.findChild<QTreeView*>();
  QVERIFY(tree != nullptr);
  QAbstractItemModel* model = tree->model();
  const QModelIndex total = model->index(0, 0);
  QCOMPARE(model->data(total).toString(), QStringLiteral("Total"));
  QCOMPARE(model->data(total.siblingAtColumn(4)).toString(), QStringLiteral("+120 B"));
  QCOMPARE(model->data(total.siblingAtColumn(3)).toString(), QStringLiteral("120 B"));
  QStringList folders;
  for (int r = 0; r < model->rowCount(total); ++r) {
    const QModelIndex child = model->index(r, 0, total);
    folders << model->data(child).toString() + QLatin1Char('=') +
                   model->data(child.siblingAtColumn(3)).toString();
  }
  // "a" holds both files; the reported folder "a" itself is a 0 B object
  // of the compared folder.
  QCOMPARE(folders, (QStringList{QStringLiteral("a=120 B"), QStringLiteral("Files=0 B")}));
  QVERIFY(pane.findChild<QLabel*>(QStringLiteral("statistics-summary")) ==
          nullptr);
}

namespace {
// Runs `body` on the review dialog once it is open (inside its exec()).
void onReviewDialog(std::function<void(ui::SyncDialog*)> body) {
  QTimer::singleShot(100, [body]() {
    auto* dialog = qobject_cast<ui::SyncDialog*>(QApplication::activeModalWidget());
    if (dialog == nullptr) return;
    body(dialog);
  });
}
}  // namespace

void UiTest::reviewDialogRequiresVerificationWhenEnabled() {
  ScopedSettings settings("[verification]\nenabled=true\n");
  FakeRsync rsync("case \"$*\" in\n"
                  "  *--dry-run*) printf '%s\\n' "
                  "'>f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|a.txt' ;;\n"
                  "esac\n");
  ui::MainWindow window;
  window.findChild<QLineEdit*>("source-edit")->setText(gSrc);
  window.findChild<QLineEdit*>("destination-edit")->setText(gDst);
  buttonWithText(window, QStringLiteral("Compare"))->click();
  auto* status = window.findChild<QLineEdit*>("status-label");
  QTRY_VERIFY_WITH_TIMEOUT(
      status->text().startsWith(QStringLiteral("Comparison complete")), 5000);
  QTest::qWait(200);
  QStringList seen;
  onReviewDialog([&seen](ui::SyncDialog* dialog) {
    auto* verify = dialog->findChild<QPushButton*>(QStringLiteral("verify-button"));
    auto* synchronize = dialog->findChild<QPushButton*>(QStringLiteral("synchronize-button"));
    auto* state = dialog->findChild<QLabel*>(QStringLiteral("verification-state"));
    auto* label = dialog->findChild<QLabel*>(QStringLiteral("command-label"));
    auto* command = dialog->findChild<QPlainTextEdit*>(QStringLiteral("command-preview"));
    // Required: Synchronize Now waits; Verify is the default and its
    // command (here: no rsync run) is shown.
    seen << QString::number(synchronize->isEnabled()) << QString::number(verify->isDefault())
         << label->text() << state->text();
    QVERIFY(command->toPlainText().startsWith(QStringLiteral("No rsync run")));
    // Hovering Synchronize Now shows the sync command.
    QEvent enter(QEvent::HoverEnter);
    QApplication::sendEvent(synchronize, &enter);
    seen << QString::number(command->toPlainText().startsWith(QStringLiteral("rsync")));
    QEvent leave(QEvent::HoverLeave);
    QApplication::sendEvent(synchronize, &leave);
    verify->click();
    seen << state->text() << QString::number(synchronize->isEnabled())
         << QString::number(synchronize->isDefault());
    dialog->reject();
  });
  buttonWithText(window, QStringLiteral("Synchronize"))->click();
  QCOMPARE(seen, (QStringList{QStringLiteral("0"), QStringLiteral("1"), QStringLiteral("Verify"),
                              QStringLiteral("Verification is required before synchronizing."),
                              QStringLiteral("1"), QStringLiteral("Selected decisions verified."),
                              QStringLiteral("1"), QStringLiteral("1")}));
}

void UiTest::reviewDialogVerifyIsOptionalAndStoppable() {
  // Optional verification with the rsync check: Synchronize Now is the
  // default and available; a slow Verify can be stopped without closing.
  ScopedSettings settings("[verification]\nenabled=false\nrsync=true\n");
  QTemporaryDir dir;
  const QByteArray marker = (dir.path() + QStringLiteral("/compared")).toUtf8();
  FakeRsync rsync("case \"$*\" in\n"
                  "  *--dry-run*)\n"
                  "    if [ -e '" + marker + "' ]; then exec sleep 10; fi\n"
                  "    touch '" + marker + "'\n"
                  "    printf '%s\\n' '>f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|a.txt' ;;\n"
                  "esac\n");
  ui::MainWindow window;
  window.findChild<QLineEdit*>("source-edit")->setText(gSrc);
  window.findChild<QLineEdit*>("destination-edit")->setText(gDst);
  buttonWithText(window, QStringLiteral("Compare"))->click();
  auto* status = window.findChild<QLineEdit*>("status-label");
  QTRY_VERIFY_WITH_TIMEOUT(
      status->text().startsWith(QStringLiteral("Comparison complete")), 5000);
  QTest::qWait(200);
  QStringList seen;
  bool stillOpen = false;
  onReviewDialog([&](ui::SyncDialog* dialog) {
    auto* verify = dialog->findChild<QPushButton*>(QStringLiteral("verify-button"));
    auto* synchronize = dialog->findChild<QPushButton*>(QStringLiteral("synchronize-button"));
    auto* close = dialog->findChild<QPushButton*>(QStringLiteral("close-button"));
    auto* state = dialog->findChild<QLabel*>(QStringLiteral("verification-state"));
    auto* label = dialog->findChild<QLabel*>(QStringLiteral("command-label"));
    seen << QString::number(synchronize->isEnabled()) << QString::number(synchronize->isDefault())
         << label->text();
    // Hovering Verify shows its rsync dry run.
    QEvent enter(QEvent::HoverEnter);
    QApplication::sendEvent(verify, &enter);
    auto* command = dialog->findChild<QPlainTextEdit*>(QStringLiteral("command-preview"));
    seen << QString::number(command->toPlainText().contains(QStringLiteral("--dry-run")) &&
                            command->toPlainText().contains(QStringLiteral("--filter=merge")));
    verify->click();
    QTest::qWait(200);
    seen << state->text() << close->text() << QString::number(synchronize->isEnabled());
    close->click();  // Stop
    const bool stopped = QTest::qWaitFor(
        [state]() { return state->text() == QLatin1String("Verification stopped."); }, 5000);
    seen << QString::number(stopped);
    seen << state->text() << close->text();
    stillOpen = dialog->isVisible();
    dialog->reject();
  });
  buttonWithText(window, QStringLiteral("Synchronize"))->click();
  QCOMPARE(seen, (QStringList{QStringLiteral("1"), QStringLiteral("1"),
                              QStringLiteral("Synchronize: rsync command"), QStringLiteral("1"),
                              QStringLiteral("Verifying the selected decisions..."),
                              QStringLiteral("Stop"), QStringLiteral("0"), QStringLiteral("1"),
                              QStringLiteral("Verification stopped."), QStringLiteral("Cancel")}));
  QVERIFY(stillOpen);
}

void UiTest::menuActionsShowTheirShortcuts() {
  // Menu actions keep their keys so the menus show them; the window-level
  // shortcuts deliver them.
  ui::MainWindow window;
  const auto shortcutOf = [&window](const QString& text) {
    for (QAction* action : window.findChildren<QAction*>()) {
      if (action->text() == text) return action->shortcut();
    }
    return QKeySequence(QStringLiteral("missing"));
  };
  QCOMPARE(shortcutOf(QStringLiteral("Synchronize...")), QKeySequence(Qt::Key_F8));
  QCOMPARE(shortcutOf(QStringLiteral("Compare")), QKeySequence(Qt::Key_F5));
  QCOMPARE(shortcutOf(QStringLiteral("Undo Decision")), QKeySequence(QKeySequence::Undo));
  // File Load/Save and the Decisions Inventory/Filters actions no longer own
  // F-keys; those keys now open toolbar menus or trigger the Filters button.
  QCOMPARE(shortcutOf(QStringLiteral("Load Profile...")), QKeySequence());
  QCOMPARE(shortcutOf(QStringLiteral("Save Profile")), QKeySequence());
  QCOMPARE(shortcutOf(QStringLiteral("Inventory")), QKeySequence());
  QCOMPARE(shortcutOf(QStringLiteral("Filters")), QKeySequence());
  for (QAction* top : window.menuBar()->actions()) {
    if (top->menu() == nullptr) continue;
    for (QAction* action : top->menu()->actions()) {
      if (!action->shortcut().isEmpty()) {
        QCOMPARE(action->shortcutContext(), Qt::WidgetShortcut);
      }
    }
  }
}

void UiTest::reviewDialogEndpointsDoNotOverlap() {
  const QString sourcePath = QStringLiteral("/home/alice/") +
                             QString(300, QLatin1Char('a')) +
                             QStringLiteral("/src");
  const QString destinationPath = QStringLiteral("/home/bob/") +
                                  QString(300, QLatin1Char('b')) +
                                  QStringLiteral("/dst");
  core::SyncProfile profile;
  profile.source = core::parseEndpoint(sourcePath);
  profile.destination = core::parseEndpoint(destinationPath);
  const core::ExecutionPlan plan = core::buildExecutionPlan(
      profile, fileChanges({QStringLiteral("a.txt")}), core::Decisions());

  ui::SyncDialog dialog(profile, plan, QStringLiteral("/tmp/rules"));
  dialog.show();
  QTest::qWait(10);

  auto* source = dialog.findChild<QLabel*>(QStringLiteral("endpoint-source"));
  auto* destination =
      dialog.findChild<QLabel*>(QStringLiteral("endpoint-destination"));
  auto* backup = dialog.findChild<QLabel*>(QStringLiteral("endpoint-backup"));
  QVERIFY(source != nullptr && destination != nullptr && backup != nullptr);
  QCOMPARE(source->toolTip(), profile.source.rsyncOperand());
  QVERIFY(source->text().contains(QStringLiteral("…")));
  QVERIFY(!source->wordWrap());

  QLabel* included = nullptr;
  for (QLabel* candidate : dialog.findChildren<QLabel*>()) {
    if (candidate->text() == QLatin1String("Included")) included = candidate;
  }
  auto* command = dialog.findChild<QLabel*>(QStringLiteral("command-label"));
  QVERIFY(included != nullptr && command != nullptr);
  // geometry() is parent-relative; map everything into the dialog first.
  const auto topInDialog = [&dialog](QWidget* widget) {
    return widget->mapTo(&dialog, QPoint(0, 0)).y();
  };
  const auto bottomInDialog = [&dialog](QWidget* widget) {
    return widget->mapTo(&dialog, QPoint(0, widget->height())).y();
  };
  QVERIFY(bottomInDialog(source) < topInDialog(included));
  QVERIFY(bottomInDialog(source) < topInDialog(command));
  QVERIFY(qAbs(topInDialog(included) - topInDialog(command)) <= 2);

  for (QLabel* candidate : dialog.findChildren<QLabel*>()) {
    if (candidate->text().startsWith(QLatin1String("No destructive")) ||
        candidate->objectName() == QLatin1String("confirmation-details")) {
      QVERIFY(candidate->minimumHeight() >= candidate->fontMetrics().height());
    }
  }
}

void UiTest::switchingProfilePromptsForFuzzyChange() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  EnvGuard configEnv("XDG_CONFIG_HOME");
  EnvGuard stateEnv("XDG_STATE_HOME");
  qputenv("XDG_CONFIG_HOME", (dir.path() + QStringLiteral("/config")).toUtf8());
  qputenv("XDG_STATE_HOME", (dir.path() + QStringLiteral("/state")).toUtf8());

  const auto makeProfile = [](const QString& name, const QString& source,
                              const QString& destination) {
    core::SyncProfile profile;
    profile.name = name;
    profile.source = core::parseEndpoint(source);
    profile.destination = core::parseEndpoint(destination);
    return profile;
  };
  const QString firstPath =
      core::paths::profilesDirectory() + QStringLiteral("/first.json");
  const QString secondPath =
      core::paths::profilesDirectory() + QStringLiteral("/second.json");
  core::storage::saveProfile(
      firstPath, makeProfile(QStringLiteral("first"),
                             QStringLiteral("/src-first"),
                             QStringLiteral("/dst-first")));
  core::storage::saveProfile(
      secondPath, makeProfile(QStringLiteral("second"),
                              QStringLiteral("/src-second"),
                              QStringLiteral("/dst-second")));

  ui::MainWindow window;
  window.show();
  QTest::qWait(10);
  QVERIFY(QMetaObject::invokeMethod(&window, "loadProfileFile",
                                    Q_ARG(QString, firstPath)));

  bool edited = false;
  QTimer::singleShot(50, [&edited]() {
    auto* dialog =
        qobject_cast<ui::ProfileEditorDialog*>(QApplication::activeModalWidget());
    if (dialog == nullptr) return;
    auto* fuzzy = dialog->findChild<QComboBox*>(QStringLiteral("fuzzy-combo"));
    if (fuzzy == nullptr) return;
    fuzzy->setCurrentIndex(fuzzy->findData(2));  // --fuzzy-tree
    edited = true;
    dialog->accept();
  });
  QVERIFY(QMetaObject::invokeMethod(&window, "editProfile"));
  QVERIFY(edited);
  auto* header = window.findChild<QLabel*>(QStringLiteral("journal-header"));
  QVERIFY(header != nullptr);
  QVERIFY2(header->text().contains(QStringLiteral("modified")),
           qPrintable(header->text()));

  QVERIFY(QMetaObject::invokeMethod(&window, "updateProfileMenu"));
  QToolButton* profiles = nullptr;
  for (QToolButton* button : window.findChildren<QToolButton*>()) {
    if (button->accessibleName() == QLatin1String("Manage Profiles")) {
      profiles = button;
      break;
    }
  }
  QVERIFY(profiles != nullptr && profiles->menu() != nullptr);
  QAction* second = nullptr;
  for (QAction* action : profiles->menu()->actions()) {
    if (action->toolTip() == secondPath) second = action;
  }
  QVERIFY(second != nullptr);

  // Cancel keeps the edited first profile loaded.
  bool promptSeen = false;
  bool cancelled = false;
  QTimer::singleShot(50, [&promptSeen, &cancelled]() {
    auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
    if (box == nullptr) return;
    promptSeen = true;
    for (QAbstractButton* button : box->buttons()) {
      if (button->text() == QLatin1String("Cancel")) {
        cancelled = true;
        button->click();
        return;
      }
    }
  });
  second->trigger();
  QTRY_VERIFY_WITH_TIMEOUT(promptSeen, 3000);
  QVERIFY(cancelled);
  QCOMPARE(window.findChild<QLineEdit*>(QStringLiteral("source-edit"))->text(),
           QStringLiteral("/src-first"));
  auto* status = window.findChild<QLineEdit*>(QStringLiteral("status-label"));
  QVERIFY(status != nullptr);
  QVERIFY(!status->text().contains(QStringLiteral("second.json")));

  // Don't Save discards the fuzzy edit and loads the second profile.
  bool discardSeen = false;
  QTimer::singleShot(50, [&discardSeen]() {
    auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
    if (box == nullptr) return;
    discardSeen = true;
    for (QAbstractButton* button : box->buttons()) {
      if (button->text() == QLatin1String("Don't Save")) {
        button->click();
        return;
      }
    }
  });
  second->trigger();
  QTRY_VERIFY_WITH_TIMEOUT(discardSeen, 3000);
  QTRY_VERIFY_WITH_TIMEOUT(
      status->text() == QStringLiteral("Profile loaded: second.json"), 5000);
  QCOMPARE(window.findChild<QLineEdit*>(QStringLiteral("source-edit"))->text(),
           QStringLiteral("/src-second"));
}

void UiTest::profileSaveAsksForConfirmation() {
  ui::MainWindow window;
  core::SyncProfile profile;
  profile.name = QStringLiteral("save-check");
  profile.source = core::parseEndpoint(QStringLiteral("/src"));
  profile.destination = core::parseEndpoint(QStringLiteral("/dst"));
  const QString path =
      core::paths::profilesDirectory() + QStringLiteral("/save-check.json");
  core::storage::saveProfile(path, profile);
  QVERIFY(QFile::exists(path));
  QMetaObject::invokeMethod(&window, "loadProfileFile", Q_ARG(QString, path));

  QString message;
  bool cancelled = false;
  QTimer::singleShot(50, [&]() {
    auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
    if (box == nullptr) return;
    message = box->text();
    for (QAbstractButton* button : box->buttons()) {
      if (button->text() == QLatin1String("Cancel")) {
        button->click();
        cancelled = true;
        return;
      }
    }
  });
  QMetaObject::invokeMethod(&window, "saveCurrentProfile");
  QTRY_VERIFY_WITH_TIMEOUT(!message.isEmpty(), 5000);
  QVERIFY(cancelled);
  QVERIFY(message.contains(QStringLiteral("Profile: save-check.json")));
  QVERIFY(message.contains(QStringLiteral("State: Unchanged")));
  QVERIFY(!window.findChild<QLineEdit*>("status-label")
               ->text()
               .contains(QStringLiteral("Profile saved")));

  QString savedMessage;
  QTimer::singleShot(50, [&]() {
    auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
    if (box == nullptr) return;
    savedMessage = box->text();
    for (QAbstractButton* button : box->buttons()) {
      if (button->text() == QLatin1String("Save")) {
        button->click();
        return;
      }
    }
  });
  QMetaObject::invokeMethod(&window, "saveCurrentProfile");
  QTRY_VERIFY_WITH_TIMEOUT(!savedMessage.isEmpty(), 5000);
  QCOMPARE(window.findChild<QLineEdit*>("status-label")->text(),
           QStringLiteral("Profile saved"));
}

void UiTest::debugReportsFirstStdoutRead() {
  FakeRsync rsync(
      "printf '%s\\n' "
      "'>f+++++++++|qt-rsync|1|qt-rsync|2026-11-29|qt-rsync|a.txt'\\n");
  app::StartupOptions options;
  options.source = gSrc;
  options.destination = gDst;
  options.debug = true;

  ui::MainWindow window;
  window.applyStartupOptions(options);
  window.show();
  window.activateWindow();
  QTest::qWait(10);
  auto* compare = buttonWithText(window, QStringLiteral("Compare"));
  QVERIFY(compare != nullptr);
  compare->click();
  auto* status = window.findChild<QLineEdit*>(QStringLiteral("status-label"));
  QVERIFY(status != nullptr);
  QTRY_VERIFY_WITH_TIMEOUT(
      status->text().startsWith(QStringLiteral("Comparison complete")), 5000);

  auto* journal = window.findChild<QPlainTextEdit*>();
  QVERIFY(journal != nullptr);
  const QString text = journal->toPlainText();
  QVERIFY(text.contains(QStringLiteral("first stdout read after")));
  QVERIFY(text.contains(QStringLiteral("first itemized record after")));
}

void UiTest::compareShowsFileListPhase() {
  // rsync emits nothing while it builds the file list; the UI should say so
  // instead of showing a zero count that looks like a stalled parser.
  FakeRsync rsync("/bin/sleep 1\n"
                  "printf '%s\\n' "
                  "'>f+++++++++|qt-rsync|1|qt-rsync|2026-11-29|qt-rsync|a.txt'\\n"
                  "/bin/sleep 1\n");
  ui::MainWindow window;
  window.findChild<QLineEdit*>(QStringLiteral("source-edit"))->setText(gSrc);
  window.findChild<QLineEdit*>(QStringLiteral("destination-edit"))->setText(gDst);
  auto* status = window.findChild<QLineEdit*>(QStringLiteral("status-label"));
  QVERIFY(status != nullptr);
  buttonWithText(window, QStringLiteral("Compare"))->click();
  QVERIFY(status->text().startsWith(QStringLiteral("Comparing... building file list")));
  QTRY_VERIFY_WITH_TIMEOUT(
      status->text().startsWith(QStringLiteral("Comparison complete")), 5000);
}

void UiTest::profileLockReleasedWhenWindowDestroyed() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.path() + QStringLiteral("/lock.json");
  core::SyncProfile profile;
  profile.source = core::parseEndpoint(gSrc);
  profile.destination = core::parseEndpoint(gDst);
  core::storage::saveProfile(path, profile);
  const QString previous = core::storage::currentProfilePath();
  core::storage::setCurrentProfilePath(path);
  {
    ui::MainWindow window;
    QVERIFY(QFile::exists(path + QStringLiteral(".lock")));
  }
  core::storage::setCurrentProfilePath(previous);
  QVERIFY(!QFile::exists(path + QStringLiteral(".lock")));
}

void UiTest::journalWarnsWhenLogIsLarge() {
  core::storage::Settings settings;
  settings.setValue(QStringLiteral("logging/size_warning_mb"), 1);
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString profilePath = dir.path() + QStringLiteral("/logwarn.json");
  core::SyncProfile profile;
  profile.source = core::parseEndpoint(gSrc);
  profile.destination = core::parseEndpoint(gDst);
  core::storage::saveProfile(profilePath, profile);

  const QString logPath = core::paths::appLogPath(QStringLiteral("logwarn"));
  QFileInfo(logPath).absoluteDir().mkpath(QStringLiteral("."));
  {
    QFile file(logPath);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    QVERIFY(file.write(QByteArray(1024 * 1024 + 1, 'x')) > 0);
  }
  const QString previous = core::storage::currentProfilePath();
  core::storage::setCurrentProfilePath(profilePath);

  {
    ui::MainWindow window;
    auto* journal = window.findChild<QPlainTextEdit*>();
    QVERIFY(journal != nullptr);
    QVERIFY(journal->toPlainText().contains(
        QStringLiteral("Warning: this profile's logs reached 1 MB in total")));
  }
  QFile::remove(logPath);
  settings.setValue(QStringLiteral("logging/size_warning_mb"), 1024);
  core::storage::setCurrentProfilePath(previous);
}

void UiTest::rsyncLogSizeIsMonitored() {
  QTemporaryDir dir;
  EnvGuard configEnv("XDG_CONFIG_HOME");
  EnvGuard stateEnv("XDG_STATE_HOME");
  EnvGuard cacheEnv("XDG_CACHE_HOME");
  EnvGuard pathEnv("PATH");
  qputenv("XDG_CONFIG_HOME", (dir.path() + QStringLiteral("/config")).toUtf8());
  qputenv("XDG_STATE_HOME", (dir.path() + QStringLiteral("/state")).toUtf8());
  qputenv("XDG_CACHE_HOME", (dir.path() + QStringLiteral("/cache")).toUtf8());
  QDir().mkpath(dir.path() + QStringLiteral("/config/qt-rsync"));
  {
    QFile settings(dir.path() + QStringLiteral("/config/qt-rsync/settingsrc"));
    QVERIFY(settings.open(QIODevice::WriteOnly));
    settings.write("[logging]\nenabled=true\nrsync_output=true\n"
                   "size_warning_mb=1\n");
  }
  const QString rawPath =
      dir.path() + QStringLiteral("/cache/qt-rsync/bigraw-rsync.log");
  QFileInfo(rawPath).absoluteDir().mkpath(QStringLiteral("."));
  {
    QFile raw(rawPath);
    QVERIFY(raw.open(QIODevice::WriteOnly | QIODevice::Truncate));
    QVERIFY(raw.write(QByteArray(1024 * 1024 + 1, 'x')) > 0);
  }

  QTemporaryDir bin;
  QFile script(bin.path() + QStringLiteral("/rsync"));
  QVERIFY(script.open(QIODevice::WriteOnly | QIODevice::Text));
  script.write("#!/bin/sh\n"
               "case \"$*\" in\n"
               "  *--list-only*) exit 0 ;;\n"
               "  *--dry-run*) printf '%s\\n' "
               "'>f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|a.txt'; exit 0 ;;\n"
               "esac\n");
  script.close();
  script.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                        QFileDevice::ExeOwner);
  qputenv("PATH", (bin.path() + ':' +
                   QString::fromLocal8Bit(qgetenv("PATH"))).toLocal8Bit());

  core::SyncProfile profile;
  profile.name = QStringLiteral("bigraw");
  profile.source = core::parseEndpoint(gSrc + QLatin1Char('/'));
  profile.destination = core::parseEndpoint(gDst + QLatin1Char('/'));
  const QString profilePath =
      core::paths::profilesDirectory() + QStringLiteral("/bigraw.json");
  core::storage::saveProfile(profilePath, profile);

  ui::MainWindow window;
  QMetaObject::invokeMethod(&window, "loadProfileFile",
                            Q_ARG(QString, profilePath));
  QAbstractButton* compare = nullptr;
  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->text() == QLatin1String("Compare")) compare = button;
  }
  QVERIFY(compare != nullptr);
  compare->click();
  auto* status = window.findChild<QLineEdit*>("status-label");
  QTRY_VERIFY_WITH_TIMEOUT(status->text().startsWith("Comparison complete"), 5000);
  QVERIFY2(journalText(window).contains(
               QStringLiteral("Warning: this profile's logs reached 1 MB in total")),
           qPrintable(journalText(window)));
}

void UiTest::unchangedInventoryKeepsFocusAndRows() {
  FakeRsync rsync(
      "case \"$*\" in "
      "*--list-only*) printf '%s\\n' "
      "'-rw-r--r-- 1024 2026/11/29 10:00:00 same.txt' ;; "
      "*) printf '%s\\n' "
      "'*deleting|qt-rsync|0|qt-rsync||qt-rsync|old.txt' ;; "
      "esac\n");
  ui::MainWindow window;
  window.findChild<QLineEdit*>(QStringLiteral("source-edit"))->setText(gSrc);
  window.findChild<QLineEdit*>(QStringLiteral("destination-edit"))->setText(gDst);
  window.show();
  window.activateWindow();
  const auto tables = comparisonPanes(window);
  QCOMPARE(tables.size(), 3);
  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->text() == QLatin1String("Compare")) button->click();
  }
  auto* status = window.findChild<QLineEdit*>(QStringLiteral("status-label"));
  QTRY_VERIFY_WITH_TIMEOUT(
      status->text().startsWith(QStringLiteral("Comparison complete")), 5000);
  for (QTableView* table : tables) {
    QVERIFY(table->currentIndex().isValid());
    QCOMPARE(table->currentIndex().row(), 1);
  }

  auto* unchanged =
      window.findChild<QCheckBox*>(QStringLiteral("unchanged-checkbox"));
  QVERIFY(unchanged != nullptr);
  unchanged->setChecked(true);
  auto* journal = window.findChild<QPlainTextEdit*>();
  QTRY_VERIFY_WITH_TIMEOUT(
      journal->toPlainText().contains(QStringLiteral("Unchanged items:")), 5000);
  for (QTableView* table : tables) {
    QVERIFY2(table->currentIndex().isValid(),
             "inventory must not clear the focused row");
  }
  const auto visiblePaths = [&window]() {
    QStringList paths;
    auto* comparison = window.findChild<ui::ComparisonView*>();
    for (int id : comparison->store().visible) {
      paths << QString::fromStdString(comparison->store().paths[id]);
    }
    return paths;
  };
  QVERIFY(visiblePaths().contains(QStringLiteral("same.txt")));

  // NoChange rows must stay visible even when the Delete action is filtered
  // out: they are not one of the five action checkboxes.
  auto* deleteBox =
      window.findChild<QCheckBox*>(QStringLiteral("delete-checkbox"));
  QVERIFY(deleteBox != nullptr);
  deleteBox->setChecked(false);
  QVERIFY(visiblePaths().contains(QStringLiteral("same.txt")));
}

void UiTest::zeroChangeComparisonGathersUnchangedOnToggle() {
  FakeRsync rsync(
      "case \"$*\" in "
      "*--list-only*) printf '%s\\n' "
      "'-rw-r--r-- 1024 2026/11/29 10:00:00 same.txt' ;; "
      "*) exit 0 ;; "
      "esac\n");
  ui::MainWindow window;
  window.findChild<QLineEdit*>(QStringLiteral("source-edit"))->setText(gSrc);
  window.findChild<QLineEdit*>(QStringLiteral("destination-edit"))->setText(gDst);
  window.show();
  window.activateWindow();
  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->text() == QLatin1String("Compare")) button->click();
  }
  auto* status = window.findChild<QLineEdit*>(QStringLiteral("status-label"));
  QTRY_VERIFY_WITH_TIMEOUT(
      status->text().startsWith(QStringLiteral("Comparison complete: 0")), 5000);
  auto* table = comparisonPanes(window).at(0);
  QVERIFY(table != nullptr);
  QCOMPARE(table->model()->rowCount(), 1);  // root only

  auto* unchanged =
      window.findChild<QCheckBox*>(QStringLiteral("unchanged-checkbox"));
  QVERIFY(unchanged != nullptr);
  unchanged->setChecked(true);
  QTRY_VERIFY_WITH_TIMEOUT(table->model()->rowCount() > 1, 5000);
  auto* comparison = window.findChild<ui::ComparisonView*>();
  QStringList paths;
  for (int id : comparison->store().visible) {
    paths << QString::fromStdString(comparison->store().paths[id]);
  }
  QVERIFY(paths.contains(QStringLiteral("same.txt")));
}

void UiTest::startupRecentProfileIsLoggedOnce() {
  QTemporaryDir root;
  QVERIFY(root.isValid());
  EnvGuard config("XDG_CONFIG_HOME");
  EnvGuard state("XDG_STATE_HOME");
  EnvGuard cache("XDG_CACHE_HOME");
  qputenv("XDG_CONFIG_HOME", root.path().toUtf8());
  qputenv("XDG_STATE_HOME", root.path().toUtf8());
  qputenv("XDG_CACHE_HOME", root.path().toUtf8());

  core::SyncProfile recent;
  recent.name = QStringLiteral("azsan");
  recent.source.path = QStringLiteral("/real/src");
  recent.destination.path = QStringLiteral("/real/dst");
  const QString path =
      core::paths::profilesDirectory() + QStringLiteral("/azsan.json");
  QFileInfo(path).absoluteDir().mkpath(QStringLiteral("."));
  core::storage::saveProfile(path, recent);
  core::storage::setCurrentProfilePath(path);

  ui::MainWindow window;
  auto* journal = window.findChild<QPlainTextEdit*>();
  QVERIFY(journal != nullptr);
  const QString text = journal->toPlainText();
  QVERIFY2(text.contains(QStringLiteral("Profile loaded automatically: azsan")),
           qPrintable(text));
  QCOMPARE(text.count(QStringLiteral("Profile loaded")), 1);
}

void UiTest::dirPairStartupUsesTemporaryDefaultProfile() {
  QTemporaryDir root;
  QVERIFY(root.isValid());
  EnvGuard config("XDG_CONFIG_HOME");
  EnvGuard state("XDG_STATE_HOME");
  EnvGuard cache("XDG_CACHE_HOME");
  qputenv("XDG_CONFIG_HOME", root.path().toUtf8());
  qputenv("XDG_STATE_HOME", root.path().toUtf8());
  qputenv("XDG_CACHE_HOME", root.path().toUtf8());

  core::SyncProfile real;
  real.name = QStringLiteral("real");
  real.source.path = QStringLiteral("/real/src");
  real.destination.path = QStringLiteral("/real/dst");
  real.transfer.mode = core::SyncMode::Mirror;
  real.backup.directory = QStringLiteral("/real/bak");
  const QString realPath =
      core::paths::profilesDirectory() + QStringLiteral("/real.json");
  QFileInfo(realPath).absoluteDir().mkpath(QStringLiteral("."));
  core::storage::saveProfile(realPath, real);
  core::storage::setCurrentProfilePath(realPath);

  QString error;
  const auto options = app::StartupOptions::parse(
      {QStringLiteral("qt-rsync"), QStringLiteral("--dir-pair"),
       QStringLiteral("/cli/src"), QStringLiteral("/cli/dst"),
       QStringLiteral("--backup"), QStringLiteral("/cli/bak"),
       QStringLiteral("--mode"), QStringLiteral("new-only")}, &error);
  QVERIFY(error.isEmpty());

  const QString tempPath =
      core::paths::profilesDirectory() + QStringLiteral("/default~tmp.json");
  {
    ui::MainWindow window(options);
    window.applyStartupOptions(options);
    const auto edits = QList<QLineEdit*>{
        window.findChild<QLineEdit*>(QStringLiteral("source-edit")),
        window.findChild<QLineEdit*>(QStringLiteral("destination-edit"))};
    QCOMPARE(edits.at(0)->text(), QStringLiteral("/cli/src/"));
    QCOMPARE(edits.at(1)->text(), QStringLiteral("/cli/dst/"));
    QVERIFY(QFile::exists(tempPath));
    QVERIFY(QFile::exists(tempPath + QStringLiteral(".lock")));
    QVERIFY(!QFile::exists(realPath + QStringLiteral(".lock")));
    QCOMPARE(core::storage::currentProfilePath(), realPath);
    auto* journal = window.findChild<QPlainTextEdit*>();
    QVERIFY(journal->toPlainText().contains(QStringLiteral("temporary profile")));
    QVERIFY(!journal->toPlainText().contains(
        QStringLiteral("Profile loaded automatically")));

    // Switching profiles from the menu must discard the CLI temp profile.
    QToolButton* profilesButton = nullptr;
    for (QToolButton* button : window.findChildren<QToolButton*>()) {
      if (button->accessibleName() == QLatin1String("Manage Profiles")) {
        profilesButton = button;
        break;
      }
    }
    QVERIFY(profilesButton != nullptr);
    QMetaObject::invokeMethod(profilesButton->menu(), "aboutToShow");
    bool switched = false;
    for (QAction* action : profilesButton->menu()->actions()) {
      if (action->text().startsWith(QLatin1String("real.json\t"))) {
        action->trigger();
        switched = true;
        break;
      }
    }
    QVERIFY(switched);
    QVERIFY(!QFile::exists(tempPath));
    QVERIFY(!QFile::exists(tempPath + QStringLiteral(".lock")));
    QCOMPARE(core::storage::currentProfilePath(), realPath);
  }
  QVERIFY(!QFile::exists(tempPath));
  QVERIFY(!QFile::exists(tempPath + QStringLiteral(".lock")));
  const core::SyncProfile after = core::storage::loadProfile(realPath);
  QCOMPARE(after.source.path, QStringLiteral("/real/src"));
  QCOMPARE(after.transfer.mode, core::SyncMode::Mirror);
  QCOMPARE(after.backup.directory, QStringLiteral("/real/bak"));
}

void UiTest::invertedUnchangedShowsOnlyUnchangedRows() {
  FakeRsync rsync(
      "case \"$*\" in "
      "*--list-only*) printf '%s\\n' "
      "'-rw-r--r-- 1024 2026/11/29 10:00:00 same.txt' ;; "
      "*) printf '%s\\n' "
      "'*deleting|qt-rsync|0|qt-rsync||qt-rsync|old.txt' ;; "
      "esac\n");
  ui::MainWindow window;
  window.findChild<QLineEdit*>(QStringLiteral("source-edit"))->setText(gSrc);
  window.findChild<QLineEdit*>(QStringLiteral("destination-edit"))->setText(gDst);
  window.show();
  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->text() == QLatin1String("Compare")) button->click();
  }
  auto* status = window.findChild<QLineEdit*>(QStringLiteral("status-label"));
  QTRY_VERIFY_WITH_TIMEOUT(
      status->text().startsWith(QStringLiteral("Comparison complete")), 5000);
  auto* unchanged =
      window.findChild<QCheckBox*>(QStringLiteral("unchanged-checkbox"));
  QVERIFY(unchanged != nullptr);
  unchanged->setChecked(true);
  auto* journal = window.findChild<QPlainTextEdit*>();
  QTRY_VERIFY_WITH_TIMEOUT(
      journal->toPlainText().contains(QStringLiteral("Unchanged items:")), 5000);

  // Ctrl+8 inverts the bar: only Show Unchanged stays on, so the list must
  // contain just NoChange rows (plus the always-visible root).
  QTest::keyClick(&window, Qt::Key_8, Qt::ControlModifier);
  QVERIFY(unchanged->isChecked());
  auto* comparison = window.findChild<ui::ComparisonView*>();
  QVERIFY(comparison != nullptr);
  const auto& store = comparison->store();
  int noChangeRows = 0;
  for (int id : store.visible) {
    if (id < 0 || id >= static_cast<int>(store.actions.size())) continue;
    if (store.paths[id] == model::DataStore::root_path()) continue;
    QCOMPARE(store.actions[id], model::NoChange);
    if (store.actions[id] == model::NoChange) ++noChangeRows;
  }
  QVERIFY(noChangeRows > 0);
}

QTEST_MAIN(UiTest)
#include "test_ui.moc"
