#include <QtTest>

#include "core/Change.h"
#include "core/Decision.h"
#include "core/Filter.h"
#include "core/Plan.h"
#include "core/Command.h"
#include "core/Storage.h"
#include "core/Parser.h"
#include "core/RsyncCapabilities.h"
#include "core/ExternalTools.h"
#include "core/Paths.h"
#include "model/DataStore.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include "core/Profile.h"

using namespace qt_rsync::core;

namespace {

Change makeChange(const QString& path, Action action,
                  Kind kind = Kind::File, int size = 0) {
  Change change;
  change.path = path;
  change.action = action;
  change.kind = kind;
  change.size = size;
  return change;
}

QString makeExecutable(const QString& path) {
  QFile file(path);
  if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) return {};
  file.write("#!/bin/sh\nexit 0\n");
  file.close();
  file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                      QFileDevice::ExeOwner);
  return path;
}

}  // namespace

class CoreTest : public QObject {
  Q_OBJECT
  std::unique_ptr<QTemporaryDir> sandbox_;

 private slots:
  void initTestCase();
  void rsyncProgressDerivedFromCounters();
  void externalToolPlaceholders();
  void liveRecordCheckMatchesParser();
  void quickPlanSummaryMatchesFullPlan();
  void formatSizeUsesLargeUnits();
  void shortenFilterPrefixes();
  void endpointEdgeCases();
  void profileValidationMessages();
  void fetchSpecAndToolPersistence();
  void recentProfilesUseModificationTime();
  // Decisions (ported from qpy-rsync tests/unit/test_changes.py)
  void changeProperties();
  void inheritedExclusionAndChildOverride();
  void nonSelectableRecordsAreExcluded();
  void reconcileDiscardsChangedIdentity();
  void reconcileDropsDecisionsOnUnchangedFiles();
  void summaryCountsIncludedExcludedAndDestructive();
  void nearestDecisionWinsWithManyDecisions();
  void destinationOnlyDefaultsExcludedButCanBeSelected();
  void reconciliationIsTypeAware();
  void preservationKeepsExcludeButNotIncludeOnDestinationOnly();
  void freshComparisonDropsStaleDecisionsWithoutConflicts();
  void inheritedDestinationOnlyDetectionIsOptIn();
  void deleteDecisionSurvivesPreserveWhileItemExists();

  // Filters (ported from qpy-rsync filter tests)
  void advancedRuleParsing();
  void filterTextConvertsBarePatterns();
  void filterArgumentsPreserveOrderAndTypes();
  void contextMenuPhrases();
  void patternMatching();
  void cleanQtNoiseRemovesOnlyBenignLines();

  // Execution plan (ported from qpy-rsync plan/decision-filter tests)
  void planSummaryAndCounts();
  void destinationOnlyIsNotExecutableByDefault();
  void planFreshnessDetectsChanges();
  void planSignaturesAreStable();
  void liveCountAgreesWithParserOnBytes();
  void listingLinesFollowTheListingFormat();
  void profileFingerprintIgnoresIdentity();
  void profileFileKeepsEveryProperty();
  void legacyWholeFileBooleanMigrates();
  void selectedDestinationOnlyBecomesDelete();
  void includedSizeCountsOnlyTransferredData();
  void deletedSizeUsesMetadataWithoutDoubleCounting();
  void syntheticDeleteEntersPlan();
  void decisionFilterRulesAndOrdering();
  void excludedDirectoryUsesOneWildcardRule();
  void includeInsideExcludedFolderIsReopened();
  void retainedDestinationOnlyIsProtected();
  void planFreshnessAcceptsSyntheticDelete();

  // rsync command construction
  void compareSpecUsesDryRunAndDestinationInventory();
  void shellCommandQuotesFilterArguments();
  void syncSpecIsWriteCapableAndHasNoDryRun();
  void syncDryRunKeepsFlagAfterSetsidWrapper();
  void filterMergePrecedesUserFilters();
  void mirrorAndFuzzyChangeDeleteTiming();
  void nestedBackupAddsProtectionRules();
  void sshEndpointsUseSetsidAndRemoteShell();
  void rsyncProgramOverrideAppliesToLocalAndRemoteSpecs();
  void invalidAbsoluteRsyncProgramIsRefused();
  void fuzzyTreeFlagIsSyncAndCompare();
  void fuzzyTreeCapabilityAndFallbackSignature();

  // rsync output parser
  void parseItemizedRecords();
  void treeBasisAdvisoryLinesParse();

  // Storage (profiles, settings split, locks)
  void profileJsonRoundTrip();
  void settingsAreSplitByPrefix();
  void pidLocksDetectLiveOwnersAndTakeOverStaleOnes();
  void fileLockIsReleasedOnDestruction();
  void sshEndpointTextIsParsed();
  void planMismatchReportsMissingAndUnexpected();

  // Existing smoke checks
  void endpointOperandKeepsSshSyntax();

  // Ported from qpy: diff tool, strict parse, SSH environment, profiles folder
  void diffToolFollowsGitConfigThenInstalledTools();
  void malformedRecordsAreErrors();
  void recordRulesFollowTheOutputContract();
  void askpassEnvironmentPassesThroughConfiguredHelper();
  void sshEnvironmentForwardsSessionWithoutAskpass();
  void profilesDirectoryIsCreated();
  void progressGluedToARecordIsStripped();
  void backupDirectoryIsInspectedBeforeSync();

  // qpy tests with no Qt counterpart until now
  void deletedSizeCountsReportedSizesWithoutMetadata();
  void incrementalProgressAndSummaryLines();
  void rsyncExitCodesAreExplained();
};

void CoreTest::changeProperties() {
  QVERIFY(makeChange("old", Action::Delete).isDeletion());
  const Change destinationOnly = makeChange("extra", Action::DestinationOnly);
  QVERIFY(destinationOnly.isDestinationOnly());
  QVERIFY(!destinationOnly.isDeletion());
}

void CoreTest::inheritedExclusionAndChildOverride() {
  const QVector<Change> changes{makeChange("docs/a.txt", Action::Create)};
  Decisions decisions;
  decisions.reconcile(changes, false);
  decisions.set("docs", Decision::Exclude);
  QCOMPARE(decisions.effective(changes.first()), Decision::Exclude);
  decisions.set("docs/a.txt", Decision::Include);
  QCOMPARE(decisions.effective(changes.first()), Decision::Include);
  decisions.set("docs/a.txt", Decision::Inherit);
  QCOMPARE(decisions.effective(changes.first()), Decision::Exclude);
}

void CoreTest::nonSelectableRecordsAreExcluded() {
  for (Action action : {Action::Message, Action::NoChange}) {
    const Change change = makeChange("x", action);
    QVERIFY(!Decisions::selectable(change));
    Decisions decisions;
    QCOMPARE(decisions.effective(change), Decision::Exclude);
  }
}

void CoreTest::reconcileDiscardsChangedIdentity() {
  QVector<Change> changes{makeChange("a.txt", Action::UpdateContent)};
  Decisions decisions;
  QCOMPARE(decisions.reconcile(changes, false), 0);
  decisions.set("a.txt", Decision::Exclude);
  QCOMPARE(decisions.reconcile(changes, false), 0);
  changes[0].action = Action::Delete;
  QCOMPARE(decisions.reconcile(changes, false), 1);
  QCOMPARE(decisions.explicitDecision("a.txt"), Decision::Inherit);
}

void CoreTest::reconcileDropsDecisionsOnUnchangedFiles() {
  // An include or exclude on an unchanged item no longer applies unless a
  // changed row sits below it; the view has no checkbox to clear it.
  QVector<Change> changes{makeChange("a.txt", Action::UpdateContent),
                          makeChange("dir", Action::NoChange, Kind::Directory),
                          makeChange("dir/b.txt", Action::NoChange),
                          makeChange("busy", Action::NoChange, Kind::Directory),
                          makeChange("busy/c.txt", Action::Create)};
  Decisions decisions;
  decisions.reconcile(changes, true);
  decisions.set("a.txt", Decision::Exclude);
  decisions.set("busy", Decision::Exclude);
  changes[0].action = Action::NoChange;
  QCOMPARE(decisions.reconcile(changes, true), 1);
  QCOMPARE(decisions.explicitDecision("a.txt"), Decision::Inherit);
  QCOMPARE(decisions.explicitDecision("busy"), Decision::Exclude);
  // A folder with only unchanged rows below loses its exclude too.
  decisions.set("dir", Decision::Exclude);
  QCOMPARE(decisions.reconcile(changes, true), 1);
  QCOMPARE(decisions.explicitDecision("dir"), Decision::Inherit);
  // A delete request on an unchanged file is kept.
  decisions.set("dir/b.txt", Decision::Delete);
  QCOMPARE(decisions.reconcile(changes, true), 0);
  QCOMPARE(decisions.explicitDecision("dir/b.txt"), Decision::Delete);
}

void CoreTest::summaryCountsIncludedExcludedAndDestructive() {
  const QVector<Change> changes{
      makeChange("new", Action::Create),
      makeChange("old", Action::Delete),
      makeChange("skip", Action::UpdateContent),
  };
  Decisions decisions;
  decisions.reconcile(changes, false);
  decisions.set("skip", Decision::Exclude);
  const auto summary = decisions.summary(changes);
  QCOMPARE(summary.included, 2);
  QCOMPARE(summary.excluded, 1);
  QCOMPARE(summary.destructive, 1);
  QCOMPARE(summary.modified, 1);
}

void CoreTest::initTestCase() {
  // Settings, profiles and locks go to a private directory, never to the
  // user's configuration.
  sandbox_ = std::make_unique<QTemporaryDir>();
  QVERIFY(sandbox_->isValid());
  qputenv("XDG_CONFIG_HOME", (sandbox_->path() + QStringLiteral("/config")).toUtf8());
  qputenv("XDG_STATE_HOME", (sandbox_->path() + QStringLiteral("/state")).toUtf8());
  qputenv("XDG_CACHE_HOME", (sandbox_->path() + QStringLiteral("/cache")).toUtf8());
}

void CoreTest::nearestDecisionWinsWithManyDecisions() {
  // Dozens of explicit decisions on nested folders: the nearest one decides,
  // and the modified count compares each decision with its own default.
  QVector<Change> changes;
  for (int i = 0; i < 40; ++i) {
    const QString folder = QStringLiteral("f%1").arg(i);
    changes << makeChange(folder, Action::UpdateMetadata, Kind::Directory)
            << makeChange(folder + "/keep/a.txt", Action::Create)
            << makeChange(folder + "/gone.txt", Action::DestinationOnly);
  }
  changes << makeChange("only-remote/x.txt", Action::DestinationOnly);
  Decisions decisions;
  decisions.reconcile(changes, true);
  for (int i = 0; i < 40; ++i) {
    const QString folder = QStringLiteral("f%1").arg(i);
    decisions.set(folder, Decision::Exclude);
    decisions.set(folder + "/keep", Decision::Include);
  }
  decisions.set("only-remote", Decision::Exclude);
  QCOMPARE(decisions.effective(makeChange("f7/keep/a.txt", Action::Create)),
           Decision::Include);
  QCOMPARE(decisions.effective(makeChange("f7/other.txt", Action::Create)),
           Decision::Exclude);
  QCOMPARE(decisions.inherited("f39/keep/"), std::optional<Decision>(Decision::Include));
  QCOMPARE(decisions.inherited("f40/x"), std::optional<Decision>());
  // 40 folder excludes differ from their Include default; the nested
  // includes and the destination-only folder's exclude match theirs.
  QCOMPARE(decisions.modifiedCount(changes), 40);
  QCOMPARE(decisions.reconcile(changes, true, true), 0);
  QCOMPARE(decisions.explicitItems().size(), 81);
}

void CoreTest::destinationOnlyDefaultsExcludedButCanBeSelected() {
  const QVector<Change> changes{makeChange("kept", Action::DestinationOnly)};
  Decisions decisions;
  decisions.reconcile(changes, false);
  QVERIFY(Decisions::selectable(changes.first()));
  QCOMPARE(decisions.effective(changes.first()), Decision::Exclude);
  decisions.set("kept", Decision::Include);
  QCOMPARE(decisions.effective(changes.first()), Decision::Include);
  decisions.reset("kept");
  QCOMPARE(decisions.effective(changes.first()), Decision::Exclude);
}

void CoreTest::reconciliationIsTypeAware() {
  QVector<Change> changes{makeChange("a.txt", Action::Create)};
  Decisions decisions;
  decisions.reconcile(changes, false);
  decisions.set("a.txt", Decision::Exclude);
  changes[0].action = Action::Delete;
  QCOMPARE(decisions.reconcile(changes, false), 1);
  QCOMPARE(decisions.explicitDecision("a.txt"), Decision::Inherit);

  QVector<Change> preservedChanges{makeChange("a.txt", Action::Create)};
  Decisions preserved;
  preserved.reconcile(preservedChanges, false);
  preserved.set("a.txt", Decision::Exclude);
  preservedChanges[0].action = Action::Delete;
  QCOMPARE(preserved.reconcile(preservedChanges, true), 0);
  QCOMPARE(preserved.explicitDecision("a.txt"), Decision::Exclude);
}

void CoreTest::preservationKeepsExcludeButNotIncludeOnDestinationOnly() {
  const QVector<Change> before{makeChange("a.txt", Action::UpdateContent)};
  const QVector<Change> after{makeChange("a.txt", Action::DestinationOnly)};

  Decisions excluded;
  excluded.reconcile(before, false);
  excluded.set("a.txt", Decision::Exclude);
  QCOMPARE(excluded.reconcile(after, true), 0);
  QVERIFY(excluded.conflicts().isEmpty());

  Decisions included;
  included.reconcile(before, false);
  included.set("a.txt", Decision::Include);
  QCOMPARE(included.reconcile(after, true), 1);
  QCOMPARE(included.explicitDecision("a.txt"), Decision::Inherit);
  QVERIFY(included.conflicted("a.txt"));
  QVERIFY(included.conflicts().value("a.txt").contains("destination-only"));
  QCOMPARE(included.acceptDefaultsForConflicts(), 1);
  QVERIFY(included.conflicts().isEmpty());
}

void CoreTest::freshComparisonDropsStaleDecisionsWithoutConflicts() {
  QVector<Change> changes{makeChange("a.txt", Action::Create)};
  Decisions decisions;
  decisions.reconcile(changes, false);
  decisions.set("a.txt", Decision::Exclude);
  changes[0].action = Action::UpdateContent;
  QCOMPARE(decisions.reconcile(changes, false), 1);
  QCOMPARE(decisions.explicitDecision("a.txt"), Decision::Inherit);
  QVERIFY(decisions.conflicts().isEmpty());
}

void CoreTest::inheritedDestinationOnlyDetectionIsOptIn() {
  const QVector<Change> before{
      makeChange("docs", Action::UpdateMetadata, Kind::Directory),
      makeChange("docs/b.txt", Action::Create),
  };
  QVector<Change> after = before;
  after[1].action = Action::DestinationOnly;

  Decisions plain;
  plain.reconcile(before, false);
  plain.set("docs", Decision::Include);
  QCOMPARE(plain.reconcile(after, true), 0);
  QVERIFY(plain.conflicts().isEmpty());

  Decisions detecting;
  detecting.reconcile(before, false);
  detecting.set("docs", Decision::Include);
  QCOMPARE(detecting.reconcile(after, true, true), 1);
  QCOMPARE(detecting.explicitDecision("docs"), Decision::Inherit);
  QVERIFY(detecting.conflicts().value("docs").contains("destination-only"));
}

void CoreTest::deleteDecisionSurvivesPreserveWhileItemExists() {
  const QVector<Change> changes{makeChange(".parentlock", Action::NoChange)};
  Decisions decisions;
  decisions.reconcile(changes, false);
  decisions.set(".parentlock", Decision::Delete);
  QCOMPARE(decisions.reconcile(changes, true), 0);
  QCOMPARE(decisions.effective(changes.first()), Decision::Delete);
  QVERIFY(decisions.isSelectable(changes.first()));
  QCOMPARE(decisions.reconcile(changes, false), 1);
  QCOMPARE(decisions.effective(changes.first()), Decision::Exclude);
}

void CoreTest::advancedRuleParsing() {
  QVERIFY(isAdvancedRule(QStringLiteral("-s *.kate-swp")));
  QVERIFY(isAdvancedRule(QStringLiteral("exclude *.tmp")));
  QVERIFY(isAdvancedRule(QStringLiteral("clear")));
  QVERIFY(!isAdvancedRule(QStringLiteral("-z foo")));
  QVERIFY(!isAdvancedRule(QStringLiteral("-s")));
  QVERIFY(!isAdvancedRule(QStringLiteral("! keep.txt")));
  const auto parsed = parseAdvancedRule(QStringLiteral("-s *.kate-swp"));
  QVERIFY(parsed.has_value());
  QCOMPARE(parsed->token, QStringLiteral("-s"));
  QCOMPARE(parsed->pattern, QStringLiteral("*.kate-swp"));
}

void CoreTest::filterTextConvertsBarePatterns() {
  const auto rules = filterTextToRules(QStringLiteral(
      "# comment\n*.tmp\n-s .parentlock\n\ninclude /.git/"));
  QCOMPARE(rules.size(), 3);
  QCOMPARE(rules.at(0).rule, QStringLiteral("- *.tmp"));
  QCOMPARE(rules.at(1).rule, QStringLiteral("-s .parentlock"));
  QCOMPARE(rules.at(2).rule, QStringLiteral("include /.git/"));
  for (const auto& rule : rules) QCOMPARE(rule.type, RuleType::Advanced);
}

void CoreTest::filterArgumentsPreserveOrderAndTypes() {
  QVector<FilterRule> rules{
      FilterRule{QStringLiteral("*.txt"), RuleType::Include},
      FilterRule{QStringLiteral("- *.tmp"), RuleType::Advanced},
      FilterRule{QStringLiteral("skip"), RuleType::Exclude},
  };
  rules.append(FilterRule{QStringLiteral("off"), RuleType::Exclude, false});
  QCOMPARE(filterArguments(rules), QStringList({
      QStringLiteral("--include=*.txt"),
      QStringLiteral("--filter"),
      QStringLiteral("- *.tmp"),
      QStringLiteral("--exclude=skip"),
  }));
}

void CoreTest::contextMenuPhrases() {
  const auto filePhrases = phrasesFor(QStringLiteral("docs/pictures/photo.jpg"), false);
  QStringList patterns;
  for (const auto& phrase : filePhrases) patterns << phrase.pattern;
  QCOMPARE(patterns, QStringList({QStringLiteral("*.jpg"),
                                  QStringLiteral("photo.jpg"),
                                  QStringLiteral("/docs/pictures/photo.jpg")}));
  const auto dirPhrases = phrasesFor(QStringLiteral("docs/pictures"), true);
  QStringList dirPatterns;
  for (const auto& phrase : dirPhrases) dirPatterns << phrase.pattern;
  QCOMPARE(dirPatterns, QStringList({QStringLiteral("pictures/"),
                                     QStringLiteral("/docs/pictures/")}));
  const auto deletePhrases = deletePhrasesFor(QStringLiteral(".parentlock"), false);
  QStringList deletePatterns;
  for (const auto& phrase : deletePhrases) deletePatterns << phrase.pattern;
  QCOMPARE(deletePatterns, QStringList({QStringLiteral("-s *.parentlock"),
                                        QStringLiteral("-s .parentlock"),
                                        QStringLiteral("-s /.parentlock")}));
}

void CoreTest::patternMatching() {
  QVERIFY(patternMatches(QStringLiteral("*.jpg"), QStringLiteral("docs/photo.jpg")));
  QVERIFY(patternMatches(QStringLiteral("photo.jpg"), QStringLiteral("photo.jpg")));
  QVERIFY(!patternMatches(QStringLiteral("/docs/pictures/photo.jpg"),
                          QStringLiteral("other/photo.jpg")));
  QVERIFY(patternMatches(QStringLiteral("docs/"), QStringLiteral("docs/a/b.txt")));
  QVERIFY(patternMatches(QStringLiteral("a/**/x.txt"), QStringLiteral("a/b/c/x.txt")));
  QVERIFY(!patternMatches(QString(), QStringLiteral("a.txt")));
  // qpy's rsync pattern oracle: a basename matches at any depth, a leading
  // slash anchors to the compared folder, and a trailing slash covers a tree.
  QVERIFY(patternMatches(QStringLiteral("*.jpg"), QStringLiteral("pictures/photo.jpg")));
  QVERIFY(patternMatches(QStringLiteral("photo.jpg"), QStringLiteral("a/b/photo.jpg")));
  QVERIFY(!patternMatches(QStringLiteral("*.jpg"), QStringLiteral("pictures/photo.png")));
  QVERIFY(patternMatches(QStringLiteral("pictures/"), QStringLiteral("a/b/pictures/photo.jpg")));
  QVERIFY(patternMatches(QStringLiteral("/docs/"), QStringLiteral("docs/pictures/photo.jpg")));
  QVERIFY(patternMatches(QStringLiteral("/docs/pictures/"), QStringLiteral("docs/pictures/photo.jpg")));
  QVERIFY(!patternMatches(QStringLiteral("/docs/pictures/photo.jpg"),
                          QStringLiteral("other/docs/pictures/photo.jpg")));
  QVERIFY(patternMatches(QStringLiteral("[0-9]*.txt"), QStringLiteral("2024.txt")));
  QVERIFY(!patternMatches(QStringLiteral("[0-9]*.txt"), QStringLiteral("docs/report.txt")));
}

void CoreTest::cleanQtNoiseRemovesOnlyBenignLines() {
  const QString raw = QStringLiteral(
      "QXcbIntegration: Cannot create platform OpenGL context\n"
      "Warning: fallback to QtQuick software backend.\n"
      "Permission denied, please try again.");
  QCOMPARE(cleanQtNoise(raw), QStringLiteral("Permission denied, please try again."));
}

namespace {

SyncProfile testProfile() {
  SyncProfile profile;
  profile.name = QStringLiteral("plan");
  profile.source.path = QStringLiteral("/src/");
  profile.destination.path = QStringLiteral("/dst/");
  return profile;
}

}  // namespace

void CoreTest::planSummaryAndCounts() {
  const QVector<Change> changes{
      makeChange("new", Action::Create, Kind::File, 10),
      makeChange("old", Action::Delete),
      makeChange("skip", Action::UpdateContent),
  };
  Decisions decisions;
  decisions.reconcile(changes, false);
  decisions.set("skip", Decision::Exclude);
  const auto plan = buildExecutionPlan(testProfile(), changes, decisions);
  QCOMPARE(plan.summary.included, 2);
  QCOMPARE(plan.summary.excluded, 1);
  QCOMPARE(plan.summary.destructive, 1);
  QCOMPARE(plan.summary.creates, 1);
  QCOMPARE(plan.summary.deletions, 1);
}

void CoreTest::destinationOnlyIsNotExecutableByDefault() {
  const QVector<Change> changes{makeChange("kept", Action::DestinationOnly)};
  Decisions decisions;
  decisions.reconcile(changes, false);
  const auto plan = buildExecutionPlan(testProfile(), changes, decisions);
  QCOMPARE(plan.summary.included, 0);
  QCOMPARE(plan.summary.excluded, 0);
  QCOMPARE(plan.summary.retainedDestinationOnly, 1);
}

void CoreTest::planFreshnessDetectsChanges() {
  const QVector<Change> changes{makeChange("a", Action::Create)};
  Decisions decisions;
  decisions.reconcile(changes, false);
  SyncProfile profile = testProfile();
  const auto plan = buildExecutionPlan(profile, changes, decisions);
  QVERIFY(checkPlanFreshness(plan, profile, changes).fresh);

  // Backup and transfer-strategy options keep the comparison/plan fresh.
  profile.backup.directory = QStringLiteral("/recovery");
  profile.backup.enabledFlag = false;
  profile.transfer.fuzzy = true;
  profile.transfer.wholeFileMode = WholeFileMode::Whole;
  QVERIFY(checkPlanFreshness(plan, profile, changes).fresh);

  profile.transfer.copyLinks = true;
  const auto staleProfile = checkPlanFreshness(plan, profile, changes);
  QVERIFY(!staleProfile.fresh);
  QVERIFY(staleProfile.reasons.contains("profile options changed"));

  QVector<Change> changed{makeChange("a", Action::UpdateContent)};
  const auto staleChanges = checkPlanFreshness(plan, testProfile(), changed);
  QVERIFY(!staleChanges.fresh);
  QVERIFY(staleChanges.reasons.contains("comparison decisions changed"));
}

void CoreTest::planSignaturesAreStable() {
  // Reference values from zlib.crc32 and hashlib.sha256 over the documented
  // byte layouts; the signatures must not change between releases.
  const QVector<Change> changes{
      makeChange("a.txt", Action::Create),
      makeChange("dir/b/", Action::Delete, Kind::Directory),
      makeChange("same.txt", Action::NoChange),
  };
  QCOMPARE(comparisonSignature(changes, {}), QStringLiteral("2:b1908a00"));
  PlanItem first;
  first.path = QStringLiteral("a.txt");
  first.action = Action::Create;
  first.kind = Kind::File;
  first.included = true;
  PlanItem second;
  second.path = QStringLiteral("dir/b");
  second.action = Action::Delete;
  second.kind = Kind::Directory;
  second.included = true;
  second.syntheticDelete = true;
  QCOMPARE(planItemsFingerprint({first, second}),
           QStringLiteral("0bd2e87af30cd5e8e515fa2fe5d205c47b4493cf59847ade0dc64e544ff50f4e"));
}

void CoreTest::liveCountAgreesWithParserOnBytes() {
  // The compare counter checks raw bytes before decoding; it must accept
  // exactly the lines the parser turns into changes.
  const QStringList lines{
      QStringLiteral(">f+++++++++|qt-rsync|5|qt-rsync|t|qt-rsync|a.txt"),
      QStringLiteral("  *deleting  |qt-rsync|0|qt-rsync||qt-rsync|old/  "),
      QStringLiteral(".d..t......|qt-rsync|0|qt-rsync||qt-rsync|./"),
      QStringLiteral(">f+++++++++|qt-rsync|5|qt-rsync|a.txt"),
      QStringLiteral(">f++|qt-rsync|5|qt-rsync|t|qt-rsync|a.txt"),
      QStringLiteral(">f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|a|qt-rsync|b"),
      QStringLiteral("sent 1 bytes  received 2 bytes"),
      QStringLiteral(""),
  };
  for (const QString& line : lines) {
    const QByteArray bytes = line.toUtf8();
    QCOMPARE(looksLikeItemizedRecord(QByteArrayView(bytes)),
             parseRecord(line).has_value());
    QCOMPARE(looksLikeItemizedRecord(line), parseRecord(line).has_value());
  }
}

void CoreTest::listingLinesFollowTheListingFormat() {
  const auto entry = parseListingLine(
      QStringLiteral("  -rw-r--r--      1,234 2026/11/20 10:00:00  name with  spaces "));
  QVERIFY(entry.has_value());
  QCOMPARE(entry->mode.toString(), QStringLiteral("-rw-r--r--"));
  QCOMPARE(entry->size.toString(), QStringLiteral("1,234"));
  QCOMPARE(entry->date.toString(), QStringLiteral("2026/11/20"));
  QCOMPARE(entry->time.toString(), QStringLiteral("10:00:00"));
  QCOMPARE(entry->name.toString(), QStringLiteral("name with  spaces"));
  // Malformed sizes, dates and times are rejected; only ASCII digits count.
  QVERIFY(!parseListingLine(QStringLiteral("-rw 1.2 2026/11/20 10:00:00 a")));
  QVERIFY(!parseListingLine(QStringLiteral("-rw 12 2026-11-20 10:00:00 a")));
  QVERIFY(!parseListingLine(QStringLiteral("-rw 12 2026/11/20 10:00 a")));
  QVERIFY(!parseListingLine(QStringLiteral("-rw 12 2026/11/20 10:00:00")));
  QVERIFY(!parseListingLine(QStringLiteral("-rw ٣ 2026/11/20 10:00:00 a")));
  const auto inventory = parseInventory(QStringLiteral(
      "drwxr-xr-x 4,096 2026/11/20 10:00:00 dir/\n"
      "-rw-r--r-- 7 2026/11/20 10:00:01 dir/a.txt\n"
      "crw------- 0 2026/11/20 10:00:02 dev\n"
      "lrwxrwxrwx 7 2026/11/20 10:00:03 link -> ../outside\n"
      "drwxr-xr-x 4,096 2026/11/20 10:00:00 .\n"));
  QCOMPARE(inventory.size(), 4);
  QCOMPARE(inventory.at(0).path, QStringLiteral("dir"));
  QCOMPARE(inventory.at(0).kind, Kind::Directory);
  QCOMPARE(inventory.at(0).size.value_or(0), 4096);
  QCOMPARE(inventory.at(1).modifiedTime, QStringLiteral("2026/11/20-10:00:01"));
  QCOMPARE(inventory.at(2).path, QStringLiteral("dev"));
  QCOMPARE(inventory.at(3).path, QStringLiteral("link"));
  QCOMPARE(inventory.at(3).kind, Kind::Symlink);
  QCOMPARE(inventory.at(3).linkTarget, QStringLiteral("../outside"));
}

void CoreTest::profileFileKeepsEveryProperty() {
  // Every property differs from its default, so a field that is not written
  // or not read back shows up by name.
  SyncProfile profile;
  profile.id = QStringLiteral("id-1");
  profile.name = QStringLiteral("nightly");
  profile.description = QStringLiteral("all fields");
  profile.source = parseEndpoint(QStringLiteral("alice@server:/srv/data/"));
  profile.destination = parseEndpoint(QStringLiteral("/backup/data/"));
  profile.preservation.archive = false;
  profile.preservation.hardLinks = true;
  profile.preservation.acls = true;
  profile.preservation.xattrs = true;
  profile.preservation.numericIds = true;
  profile.transfer.mode = SyncMode::Mirror;
  profile.transfer.deleteTiming = DeleteTiming::Delay;
  profile.transfer.fuzzy = true;
  profile.transfer.fuzzyTree = true;
  profile.transfer.fuzzyTreeLink = true;
  profile.transfer.copyLinks = true;
  profile.transfer.wholeFileMode = WholeFileMode::Delta;
  profile.transfer.relative = true;
  profile.transfer.compress = true;
  profile.transfer.checksum = true;
  profile.transfer.partialDir = QStringLiteral(".partial");
  profile.transfer.inplace = true;
  profile.transfer.oneFileSystem = true;
  profile.transfer.sparse = true;
  profile.transfer.ignoreTimes = true;
  profile.backup.directory = QStringLiteral("/backup/old");
  profile.backup.protectNested = false;
  profile.backup.enabledFlag = false;
  profile.conflict = ConflictPolicy::Unselect;
  profile.filterText = QStringLiteral("- *.tmp\n+ keep/\n");
  profile.filters = filterTextToRules(profile.filterText);
  profile.inventoryAfterCompare = true;

  QTemporaryDir dir;
  const QString path = dir.path() + QStringLiteral("/p.json");
  storage::saveProfile(path, profile);
  const SyncProfile loaded = storage::loadProfile(path);
  const auto same = [](const char* name, const auto& a, const auto& b) {
    if (!(a == b)) QWARN(qPrintable(QStringLiteral("profile field lost: %1").arg(name)));
    return a == b;
  };
  bool ok = true;
  ok &= same("id", loaded.id, profile.id);
  ok &= same("name", loaded.name, profile.name);
  ok &= same("description", loaded.description, profile.description);
  ok &= same("source.kind", loaded.source.kind, profile.source.kind);
  ok &= same("source.path", loaded.source.path, profile.source.path);
  ok &= same("source.host", loaded.source.host, profile.source.host);
  ok &= same("source.user", loaded.source.user, profile.source.user);
  ok &= same("destination.path", loaded.destination.path, profile.destination.path);
  ok &= same("preservation.archive", loaded.preservation.archive, profile.preservation.archive);
  ok &= same("preservation.hardLinks", loaded.preservation.hardLinks, profile.preservation.hardLinks);
  ok &= same("preservation.acls", loaded.preservation.acls, profile.preservation.acls);
  ok &= same("preservation.xattrs", loaded.preservation.xattrs, profile.preservation.xattrs);
  ok &= same("preservation.numericIds", loaded.preservation.numericIds, profile.preservation.numericIds);
  ok &= same("transfer.mode", loaded.transfer.mode, profile.transfer.mode);
  ok &= same("transfer.deleteTiming", loaded.transfer.deleteTiming, profile.transfer.deleteTiming);
  ok &= same("transfer.fuzzy", loaded.transfer.fuzzy, profile.transfer.fuzzy);
  ok &= same("transfer.fuzzyTree", loaded.transfer.fuzzyTree,
             profile.transfer.fuzzyTree);
  ok &= same("transfer.fuzzyTreeLink", loaded.transfer.fuzzyTreeLink,
             profile.transfer.fuzzyTreeLink);
  ok &= same("transfer.copyLinks", loaded.transfer.copyLinks, profile.transfer.copyLinks);
  ok &= same("transfer.wholeFileMode", loaded.transfer.wholeFileMode,
             profile.transfer.wholeFileMode);
  ok &= same("transfer.relative", loaded.transfer.relative, profile.transfer.relative);
  ok &= same("transfer.compress", loaded.transfer.compress, profile.transfer.compress);
  ok &= same("transfer.checksum", loaded.transfer.checksum, profile.transfer.checksum);
  ok &= same("transfer.partialDir", loaded.transfer.partialDir, profile.transfer.partialDir);
  ok &= same("transfer.inplace", loaded.transfer.inplace, profile.transfer.inplace);
  ok &= same("transfer.oneFileSystem", loaded.transfer.oneFileSystem, profile.transfer.oneFileSystem);
  ok &= same("transfer.sparse", loaded.transfer.sparse, profile.transfer.sparse);
  ok &= same("transfer.ignoreTimes", loaded.transfer.ignoreTimes, profile.transfer.ignoreTimes);
  ok &= same("backup.directory", loaded.backup.directory, profile.backup.directory);
  ok &= same("backup.protectNested", loaded.backup.protectNested, profile.backup.protectNested);
  ok &= same("backup.enabledFlag", loaded.backup.enabledFlag,
             profile.backup.enabledFlag);
  ok &= same("conflict", loaded.conflict, profile.conflict);
  ok &= same("filterText", loaded.filterText, profile.filterText);
  ok &= same("filters", loaded.filters.size(), profile.filters.size());
  ok &= same("inventoryAfterCompare", loaded.inventoryAfterCompare, profile.inventoryAfterCompare);
  QVERIFY(ok);
  QCOMPARE(loaded.fingerprint(), profile.fingerprint());

  SyncProfile emptyBackup;
  emptyBackup.backup.directory.clear();
  emptyBackup.backup.enabledFlag = true;
  const QString emptyPath = dir.path() + QStringLiteral("/empty-backup.json");
  storage::saveProfile(emptyPath, emptyBackup);
  {
    QFile file(emptyPath);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QVERIFY(file.readAll().contains("\"enabled\": false"));
  }
  const SyncProfile emptyLoaded = storage::loadProfile(emptyPath);
  QVERIFY(!emptyLoaded.backup.enabledFlag);
  QVERIFY(!emptyLoaded.backup.enabled());
}

void CoreTest::legacyWholeFileBooleanMigrates() {
  QTemporaryDir dir;
  const QString truePath = dir.path() + QStringLiteral("/whole.json");
  {
    QFile file(truePath);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
    file.write(
        "{\"source\":{\"kind\":\"local\",\"path\":\"/a\"},"
        "\"destination\":{\"kind\":\"local\",\"path\":\"/b\"},"
        "\"transfer\":{\"whole_file\":true}}");
  }
  QCOMPARE(storage::loadProfile(truePath).transfer.wholeFileMode,
           WholeFileMode::Whole);
  const QString falsePath = dir.path() + QStringLiteral("/auto.json");
  {
    QFile file(falsePath);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
    file.write(
        "{\"source\":{\"kind\":\"local\",\"path\":\"/a\"},"
        "\"destination\":{\"kind\":\"local\",\"path\":\"/b\"},"
        "\"transfer\":{\"whole_file\":false}}");
  }
  QCOMPARE(storage::loadProfile(falsePath).transfer.wholeFileMode,
           WholeFileMode::Auto);
}

void CoreTest::profileFingerprintIgnoresIdentity() {
  SyncProfile first = testProfile();
  first.id = QStringLiteral("first");
  SyncProfile second = testProfile();
  second.id = QStringLiteral("second");
  QCOMPARE(first.fingerprint(), second.fingerprint());
  second.transfer.copyLinks = true;
  QVERIFY(first.fingerprint() != second.fingerprint());
  second.transfer.copyLinks = false;
  second.backup.directory = QStringLiteral("/recovery");
  second.backup.enabledFlag = false;
  second.transfer.fuzzy = true;
  second.transfer.wholeFileMode = WholeFileMode::Whole;
  QCOMPARE(first.fingerprint(), second.fingerprint());
}

void CoreTest::selectedDestinationOnlyBecomesDelete() {
  const QVector<Change> changes{makeChange("old", Action::DestinationOnly)};
  Decisions decisions;
  decisions.reconcile(changes, false);
  decisions.set("old", Decision::Include);
  const auto plan = buildExecutionPlan(testProfile(), changes, decisions);
  QCOMPARE(plan.summary.included, 1);
  QCOMPARE(plan.summary.retainedDestinationOnly, 0);
  QCOMPARE(plan.summary.deletions, 1);
  QCOMPARE(plan.items.first().action, Action::Delete);
  QCOMPARE(plan.items.first().comparisonAction, Action::DestinationOnly);
  QVERIFY(plan.items.first().destructive);
}

void CoreTest::includedSizeCountsOnlyTransferredData() {
  const QVector<Change> changes{
      makeChange("a.bin", Action::Create, Kind::File, 1000),
      makeChange("b.bin", Action::Delete, Kind::File, 2000),
  };
  Decisions decisions;
  decisions.reconcile(changes, false);
  decisions.set("b.bin", Decision::Exclude);
  const auto plan = buildExecutionPlan(testProfile(), changes, decisions);
  QCOMPARE(plan.summary.included, 1);
  QCOMPARE(plan.summary.totalSize, 1000);
}

void CoreTest::deletedSizeUsesMetadataWithoutDoubleCounting() {
  const QVector<Change> changes{
      makeChange("old", Action::Delete, Kind::Directory),
      makeChange("old/a", Action::Delete, Kind::File),
      makeChange("old/b", Action::Delete, Kind::File),
      makeChange("lone.txt", Action::Delete, Kind::File),
  };
  Decisions decisions;
  decisions.reconcile(changes, false);
  DestinationMetadata metadata;
  metadata.insert(QStringLiteral("old"), {4096, QString()});
  metadata.insert(QStringLiteral("old/a"), {1000, QString()});
  metadata.insert(QStringLiteral("old/b"), {2000, QString()});
  metadata.insert(QStringLiteral("lone.txt"), {500, QString()});
  const auto plan = buildExecutionPlan(testProfile(), changes, decisions, metadata);
  QCOMPARE(plan.summary.deletedSize, 3500);
}

void CoreTest::syntheticDeleteEntersPlan() {
  const QVector<Change> changes{makeChange(".parentlock", Action::NoChange)};
  Decisions decisions;
  decisions.reconcile(changes, false);
  decisions.set(".parentlock", Decision::Delete);
  const auto plan = buildExecutionPlan(testProfile(), changes, decisions);
  QCOMPARE(plan.items.size(), 1);
  QVERIFY(plan.items.first().included);
  QVERIFY(plan.items.first().syntheticDelete);
  QCOMPARE(plan.items.first().comparisonAction, Action::NoChange);
  QCOMPARE(plan.summary.deletions, 1);
  QCOMPARE(decisionFilterLines(plan),
           QStringList({QStringLiteral("-s /.parentlock")}));
  QVERIFY(!checkPlanFreshness(plan, testProfile(), changes,
                              decisionSignature(decisions)).reasons.contains(
      "comparison decisions changed"));
}

void CoreTest::decisionFilterRulesAndOrdering() {
  const QVector<Change> changes{
      makeChange("docs", Action::UpdateMetadata, Kind::Directory),
      makeChange("old.txt", Action::Delete),
  };
  Decisions decisions;
  decisions.reconcile(changes, false);
  decisions.set("docs", Decision::Exclude);
  decisions.set("old.txt", Decision::Exclude);
  const auto plan = buildExecutionPlan(testProfile(), changes, decisions);
  QCOMPARE(decisionFilterLines(plan), QStringList({
      QStringLiteral("- /docs/***"),
      QStringLiteral("P /old.txt"),
      QStringLiteral("- /old.txt"),
  }));
}

void CoreTest::excludedDirectoryUsesOneWildcardRule() {
  // A folder with many descendants must not produce one exclude rule per
  // file; rsync would match every transfer against the whole list.
  QVector<Change> changes;
  changes << makeChange("big", Action::DestinationOnly, Kind::Directory);
  for (int i = 0; i < 200; ++i) {
    changes << makeChange(QStringLiteral("big/f%1.bin").arg(i),
                          Action::DestinationOnly);
  }
  changes << makeChange("big/sub", Action::DestinationOnly, Kind::Directory);
  changes << makeChange("big/sub/deep.bin", Action::DestinationOnly);
  Decisions decisions;
  decisions.reconcile(changes, true);
  decisions.set("big", Decision::Exclude);

  SyncProfile mirror = testProfile();
  mirror.transfer.mode = SyncMode::Mirror;
  const auto mirrorPlan = buildExecutionPlan(mirror, changes, decisions);
  QCOMPARE(decisionFilterLines(mirrorPlan), QStringList({
      QStringLiteral("P /big/***"),
      QStringLiteral("- /big/***"),
  }));

  // In Update there is nothing to protect, but a source-side excluded tree
  // still needs one wildcard rule.
  QVector<Change> sourceChanges;
  sourceChanges << makeChange("big", Action::Create, Kind::Directory);
  for (int i = 0; i < 200; ++i) {
    sourceChanges << makeChange(QStringLiteral("big/f%1.bin").arg(i),
                                Action::Create);
  }
  Decisions sourceDecisions;
  sourceDecisions.reconcile(sourceChanges, true);
  sourceDecisions.set("big", Decision::Exclude);
  const auto updatePlan =
      buildExecutionPlan(testProfile(), sourceChanges, sourceDecisions);
  QCOMPARE(decisionFilterLines(updatePlan),
           QStringList{QStringLiteral("- /big/***")});
}

void CoreTest::includeInsideExcludedFolderIsReopened() {
  // An excluded folder with an included item inside: the rules reopen the
  // folders on the way down with "+" traversal rules, and rsync accepts the
  // file (a bare "/dir/" line is an unknown rule and aborts rsync).
  const QVector<Change> changes{
      makeChange("dir", Action::Create, Kind::Directory),
      makeChange("dir/a.txt", Action::Create),
      makeChange("dir/sub", Action::Create, Kind::Directory),
      makeChange("dir/sub/keep.txt", Action::Create),
  };
  Decisions decisions;
  decisions.reconcile(changes, true);
  decisions.set("dir", Decision::Exclude);
  decisions.set("dir/sub/keep.txt", Decision::Include);
  const auto plan = buildExecutionPlan(testProfile(), changes, decisions);
  const QStringList lines = decisionFilterLines(plan);
  QCOMPARE(lines, QStringList({
      QStringLiteral("+ /dir/"),
      QStringLiteral("+ /dir/sub/"),
      QStringLiteral("+ /dir/sub/keep.txt"),
      QStringLiteral("- /dir/***"),
  }));

  const QString rsync = QStandardPaths::findExecutable(QStringLiteral("rsync"));
  if (rsync.isEmpty()) QSKIP("rsync is not installed");
  QTemporaryDir dir;
  QVERIFY(QDir().mkpath(dir.path() + "/src/dir/sub"));
  QVERIFY(QDir().mkpath(dir.path() + "/dst"));
  for (const QString& name : {QStringLiteral("dir/a.txt"), QStringLiteral("dir/sub/keep.txt")}) {
    QFile file(dir.path() + "/src/" + name);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("x");
  }
  QFile rules(dir.path() + "/plan.rules");
  QVERIFY(rules.open(QIODevice::WriteOnly));
  rules.write(decisionFilterText(plan).toUtf8());
  rules.close();
  QProcess process;
  process.start(rsync, {QStringLiteral("-a"), QStringLiteral("--filter=merge ") + rules.fileName(),
                        dir.path() + "/src/", dir.path() + "/dst/"});
  QVERIFY(process.waitForFinished(10000));
  QVERIFY2(process.exitCode() == 0, process.readAllStandardError().constData());
  QVERIFY(QFile::exists(dir.path() + "/dst/dir/sub/keep.txt"));
  QVERIFY(!QFile::exists(dir.path() + "/dst/dir/a.txt"));
}

void CoreTest::retainedDestinationOnlyIsProtected() {
  const QVector<Change> changes{makeChange("extra.txt", Action::DestinationOnly)};
  Decisions decisions;
  decisions.reconcile(changes, false);
  // Mirror deletes, so a retained destination-only item is protected.
  SyncProfile mirror = testProfile();
  mirror.transfer.mode = SyncMode::Mirror;
  const auto retained = buildExecutionPlan(mirror, changes, decisions);
  QCOMPARE(decisionFilterLines(retained), QStringList({
      QStringLiteral("P /extra.txt"),
      QStringLiteral("- /extra.txt"),
  }));
  // Without deletion nothing touches it: no rules (they cost rsync a
  // pattern match per file and rule).
  SyncProfile update = testProfile();
  update.transfer.mode = SyncMode::Update;
  QVERIFY(!update.transfer.mirrorEnabled());
  QVERIFY(decisionFilterLines(buildExecutionPlan(update, changes, decisions)).isEmpty());
  decisions.set("extra.txt", Decision::Include);
  const auto selected = buildExecutionPlan(mirror, changes, decisions);
  QVERIFY(decisionFilterLines(selected).isEmpty());
}

void CoreTest::planFreshnessAcceptsSyntheticDelete() {
  const QVector<Change> changes{makeChange(".parentlock", Action::NoChange)};
  Decisions decisions;
  decisions.reconcile(changes, false);
  decisions.set(".parentlock", Decision::Delete);
  const auto plan = buildExecutionPlan(testProfile(), changes, decisions);
  QVERIFY(checkPlanFreshness(plan, testProfile(), changes,
                             decisionSignature(decisions)).fresh);
}

void CoreTest::shellCommandQuotesFilterArguments() {
  ProcessSpec spec;
  spec.program = QStringLiteral("rsync");
  spec.arguments << QStringLiteral("--filter=merge /tmp/qt-rsync-plan.rules")
                 << QStringLiteral("--filter") << QStringLiteral("- *.tmp")
                 << QStringLiteral("--out-format=%i|qt-rsync|%n");
  QCOMPARE(spec.shellCommand(),
           QStringLiteral(
               "rsync '--filter=merge /tmp/qt-rsync-plan.rules' --filter "
               "'- *.tmp' '--out-format=%i|qt-rsync|%n'"));
  // A path with a single quote is escaped without changing the argv form.
  ProcessSpec quoted;
  quoted.program = QStringLiteral("rsync");
  quoted.arguments << QStringLiteral("/tmp/alice's data");
  QCOMPARE(quoted.shellCommand(),
           QStringLiteral("rsync '/tmp/alice'\\''s data'"));
  QCOMPARE(quoted.argv().at(1), QStringLiteral("/tmp/alice's data"));
}

void CoreTest::compareSpecUsesDryRunAndDestinationInventory() {
  const auto spec = buildCompareSpec(testProfile());
  QCOMPARE(spec.program, QStringLiteral("rsync"));
  const QStringList args = spec.arguments;
  QVERIFY(args.contains(QStringLiteral("--dry-run")));
  QVERIFY(args.contains(QStringLiteral("--itemize-changes")));
  QVERIFY(args.contains(QStringLiteral("--archive")));
  QVERIFY(args.contains(QStringLiteral("--no-compress")));
  QVERIFY(args.contains(QStringLiteral("--delete-during")));
  QCOMPARE(args.last(), QStringLiteral("/dst/"));
  QCOMPARE(args.at(args.size() - 2), QStringLiteral("/src/"));
}

void CoreTest::syncSpecIsWriteCapableAndHasNoDryRun() {
  const auto spec = buildSyncSpec(testProfile());
  QVERIFY(!spec.arguments.contains(QStringLiteral("--info=backup1")));
  QVERIFY(!spec.arguments.contains(QStringLiteral("--dry-run")));
  QVERIFY(spec.arguments.contains(QStringLiteral("--stats")));
  QVERIFY(!spec.arguments.contains(QStringLiteral("--delete-during")));
  QVERIFY(spec.arguments.contains(QStringLiteral("--no-compress")));
}

void CoreTest::syncDryRunKeepsFlagAfterSetsidWrapper() {
  const auto local =
      buildSyncSpec(testProfile(), {}, QStringLiteral("rsync"), false, true);
  QCOMPARE(local.program, QStringLiteral("rsync"));
  QCOMPARE(local.arguments.first(), QStringLiteral("--dry-run"));

  SyncProfile remote = testProfile();
  remote.destination.kind = EndpointKind::Ssh;
  remote.destination.host = QStringLiteral("example");
  remote.destination.path = QStringLiteral("/home/user/dst");
  const auto remoteDry =
      buildSyncSpec(remote, {}, QStringLiteral("rsync"), false, true);
  QCOMPARE(remoteDry.program, QStringLiteral("setsid"));
  QCOMPARE(remoteDry.arguments.at(0), QStringLiteral("--wait"));
  QCOMPARE(remoteDry.arguments.at(1), QStringLiteral("rsync"));
  // setsid only accepts options before --wait; --dry-run belongs to rsync.
  QCOMPARE(remoteDry.arguments.at(2), QStringLiteral("--dry-run"));
  QVERIFY(!remoteDry.arguments.mid(0, 2).contains(QStringLiteral("--dry-run")));

  const QStringList argv =
      buildSyncArgv(remote, {}, QStringLiteral("rsync"), false, true);
  QCOMPARE(argv.at(0), QStringLiteral("setsid"));
  QCOMPARE(argv.at(1), QStringLiteral("--wait"));
  QCOMPARE(argv.at(2), QStringLiteral("rsync"));
  QCOMPARE(argv.at(3), QStringLiteral("--dry-run"));
}

void CoreTest::filterMergePrecedesUserFilters() {
  SyncProfile profile = testProfile();
  profile.filters = filterTextToRules(QStringLiteral("*.tmp"));
  const auto spec = buildSyncSpec(profile, QStringLiteral("/tmp/rules"));
  const QStringList args = spec.arguments;
  const int merge = args.indexOf(QStringLiteral("--filter=merge /tmp/rules"));
  const int user = args.indexOf(QStringLiteral("- *.tmp"));
  QVERIFY(merge >= 0);
  QVERIFY(user > merge);
}

void CoreTest::mirrorAndFuzzyChangeDeleteTiming() {
  SyncProfile profile = testProfile();
  profile.transfer.mode = SyncMode::Mirror;
  QVERIFY(buildCompareSpec(profile).arguments.contains(
      QStringLiteral("--delete-during")));
  profile.transfer.fuzzy = true;
  QVERIFY(buildCompareSpec(profile).arguments.contains(
      QStringLiteral("--delete-after")));
  // Fuzzy options are sync-only: the comparison output contract is stable.
  QVERIFY(!buildCompareSpec(profile).arguments.contains(
      QStringLiteral("--fuzzy")));
  QVERIFY(buildSyncSpec(profile).arguments.contains(QStringLiteral("--fuzzy")));
}

void CoreTest::nestedBackupAddsProtectionRules() {
  SyncProfile profile = testProfile();
  profile.backup.directory = QStringLiteral("/src/.backup");
  const QStringList args = buildSyncSpec(profile).arguments;
  QVERIFY(args.contains(QStringLiteral("--backup")));
  QVERIFY(args.contains(QStringLiteral("--info=backup1")));
  QVERIFY(args.contains(QStringLiteral("--backup-dir=/src/.backup")));
  QVERIFY(args.contains(QStringLiteral("P /.backup/***")));
  QVERIFY(args.contains(QStringLiteral("- /.backup/***")));
  profile.backup.enabledFlag = false;
  const QStringList disabled = buildSyncSpec(profile).arguments;
  QVERIFY(!disabled.contains(QStringLiteral("--backup")));
  QVERIFY(!disabled.contains(QStringLiteral("--info=backup1")));
  QVERIFY(!disabled.contains(QStringLiteral("--backup-dir=/src/.backup")));
  QVERIFY(!disabled.contains(QStringLiteral("P /.backup/***")));
  QVERIFY(!disabled.contains(QStringLiteral("- /.backup/***")));
  QCOMPARE(profile.backup.directory, QStringLiteral("/src/.backup"));
}

void CoreTest::sshEndpointsUseSetsidAndRemoteShell() {
  qputenv("DISPLAY", ":50");
  SyncProfile profile = testProfile();
  profile.destination.kind = EndpointKind::Ssh;
  profile.destination.host = QStringLiteral("example");
  profile.destination.path = QStringLiteral("/home/user/dst");
  const auto spec = buildSyncSpec(profile);
  QCOMPARE(spec.program, QStringLiteral("setsid"));
  QCOMPARE(spec.arguments.first(), QStringLiteral("--wait"));
  QCOMPARE(spec.arguments.at(1), QStringLiteral("rsync"));
  const QStringList args = spec.arguments;
  const int shell = args.indexOf(QStringLiteral("-e"));
  QVERIFY(shell >= 0);
  QCOMPARE(args.at(shell + 1), QStringLiteral("env DISPLAY=:50 ssh"));
  QCOMPARE(args.last(), QStringLiteral("example:/home/user/dst"));
}

void CoreTest::rsyncProgramOverrideAppliesToLocalAndRemoteSpecs() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  // A path with a space must be one argv item, never a shell command.
  const QString program =
      makeExecutable(dir.path() + QStringLiteral("/my rsync"));
  QVERIFY(!program.isEmpty());
  QVERIFY(QFileInfo(program).isExecutable());

  const auto local = buildCompareSpec(testProfile(), {}, program);
  QCOMPARE(local.program, program);
  QCOMPARE(local.arguments.first(), QStringLiteral("--dry-run"));
  QVERIFY(local.error.isEmpty());
  // A bare name still resolves on PATH, as the fake-rsync tests require.
  QCOMPARE(buildSyncSpec(testProfile()).program, QStringLiteral("rsync"));

  SyncProfile remote = testProfile();
  remote.destination.kind = EndpointKind::Ssh;
  remote.destination.host = QStringLiteral("example");
  remote.destination.path = QStringLiteral("/home/user/dst");
  const auto sync = buildSyncSpec(remote, {}, program);
  QCOMPARE(sync.program, QStringLiteral("setsid"));
  QCOMPARE(sync.arguments.at(0), QStringLiteral("--wait"));
  QCOMPARE(sync.arguments.at(1), program);
  const int shell = sync.arguments.indexOf(QStringLiteral("-e"));
  QVERIFY(shell >= 0);
  // Only the token after --wait changes; the -e shell string is untouched.
  QVERIFY(!sync.arguments.at(shell + 1).contains(program));
  const auto fetch =
      buildFetchSpec(remote, remote.destination, QStringLiteral("a.txt"),
                     QStringLiteral("/tmp/stage/a.txt"), program);
  QCOMPARE(fetch.arguments.at(1), program);
  const QStringList argv = buildSyncArgv(remote, {}, program);
  QCOMPARE(argv.at(0), QStringLiteral("setsid"));
  QCOMPARE(argv.at(2), program);
}

void CoreTest::invalidAbsoluteRsyncProgramIsRefused() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString missing = dir.path() + QStringLiteral("/absent-rsync");
  const auto local = buildCompareSpec(testProfile(), {}, missing);
  // An invalid explicit path is never replaced by the default "rsync".
  QCOMPARE(local.program, missing);
  QVERIFY(!local.error.isEmpty());
  QVERIFY(local.error.contains(missing));

  SyncProfile remote = testProfile();
  remote.destination.kind = EndpointKind::Ssh;
  remote.destination.host = QStringLiteral("example");
  remote.destination.path = QStringLiteral("/home/user/dst");
  const auto remoteSpec = buildSyncSpec(remote, {}, missing);
  QCOMPARE(remoteSpec.program, QStringLiteral("setsid"));
  QCOMPARE(remoteSpec.arguments.at(1), missing);
  QVERIFY(!remoteSpec.error.isEmpty());

  const QString notExecutable = dir.path() + QStringLiteral("/not-executable");
  QFile file(notExecutable);
  QVERIFY(file.open(QIODevice::WriteOnly));
  file.write("not an executable\n");
  file.close();
  const auto inventory = buildInventorySpec(
      testProfile(), testProfile().destination, notExecutable);
  QVERIFY(!inventory.error.isEmpty());
  QVERIFY(inventory.error.contains(notExecutable));

  // "~/" expands to the home directory and is validated like any path.
  const QString relative = QStringLiteral("~/qt-rsync-missing-rsync-program");
  const auto expanded = buildSyncSpec(testProfile(), {}, relative);
  QCOMPARE(expanded.program,
           QDir::homePath() + QStringLiteral("/qt-rsync-missing-rsync-program"));
  QVERIFY(!expanded.error.isEmpty());
}

void CoreTest::fuzzyTreeFlagIsSyncAndCompare() {
  SyncProfile profile = testProfile();
  const auto plain = buildSyncSpec(profile);
  QVERIFY(!plain.arguments.contains(QStringLiteral("--fuzzy-tree")));
  QVERIFY(!plain.arguments.contains(QStringLiteral("--info=copy1")));
  QVERIFY(!plain.arguments.contains(QStringLiteral("--no-whole-file")));

  // The plain --fuzzy option is also a profile choice, sync-only.
  profile.transfer.fuzzy = true;
  QVERIFY(buildSyncSpec(profile).arguments.contains(QStringLiteral("--fuzzy")));
  QVERIFY(!buildCompareSpec(profile).arguments.contains(QStringLiteral("--fuzzy")));
  profile.transfer.fuzzy = false;

  profile.transfer.fuzzyTree = true;
  const auto sync = buildSyncSpec(profile, {}, QStringLiteral("rsync"), true);
  QVERIFY(sync.arguments.contains(QStringLiteral("--fuzzy-tree")));
  QVERIFY(sync.arguments.contains(QStringLiteral("--info=copy1")));
  // Auto adds neither whole-file flag, even with fuzzy-tree active.
  QVERIFY(!sync.arguments.contains(QStringLiteral("--no-whole-file")));
  QVERIFY(!sync.arguments.contains(QStringLiteral("--whole-file")));
  QVERIFY(!buildSyncSpec(profile, {}, QStringLiteral("rsync"), false)
               .arguments.contains(QStringLiteral("--fuzzy-tree")));
  QVERIFY(buildSyncArgv(profile, {}, QStringLiteral("rsync"), true)
              .contains(QStringLiteral("--fuzzy-tree")));

  // Whole file mode passes --whole-file with or without fuzzy-tree; Force
  // delta passes --no-whole-file; Auto passes neither.
  profile.transfer.wholeFileMode = WholeFileMode::Whole;
  const auto whole = buildSyncSpec(profile, {}, QStringLiteral("rsync"), true);
  QVERIFY(whole.arguments.contains(QStringLiteral("--fuzzy-tree")));
  QVERIFY(whole.arguments.contains(QStringLiteral("--whole-file")));
  QVERIFY(!whole.arguments.contains(QStringLiteral("--no-whole-file")));
  const auto plainWhole =
      buildSyncSpec(profile, {}, QStringLiteral("rsync"), false);
  QVERIFY(plainWhole.arguments.contains(QStringLiteral("--whole-file")));
  QVERIFY(!plainWhole.arguments.contains(QStringLiteral("--no-whole-file")));
  profile.transfer.wholeFileMode = WholeFileMode::Delta;
  const auto delta = buildSyncSpec(profile, {}, QStringLiteral("rsync"), true);
  QVERIFY(delta.arguments.contains(QStringLiteral("--fuzzy-tree")));
  QVERIFY(delta.arguments.contains(QStringLiteral("--no-whole-file")));
  QVERIFY(!delta.arguments.contains(QStringLiteral("--whole-file")));
  profile.transfer.wholeFileMode = WholeFileMode::Auto;
  const auto autoMode = buildSyncSpec(profile, {}, QStringLiteral("rsync"), true);
  QVERIFY(!autoMode.arguments.contains(QStringLiteral("--whole-file")));
  QVERIFY(!autoMode.arguments.contains(QStringLiteral("--no-whole-file")));

  // Fuzzy-tree precedence: link > extended > plain.
  profile.transfer.fuzzyTreeLink = true;
  const auto linked = buildSyncSpec(profile, {}, QStringLiteral("rsync"), true,
                                    false, true, true);
  QVERIFY(linked.arguments.contains(QStringLiteral("--fuzzy-tree-link")));
  QVERIFY(!linked.arguments.contains(QStringLiteral("--fuzzy-tree-extended")));
  QVERIFY(!linked.arguments.contains(QStringLiteral("--fuzzy-tree")));
  QVERIFY(linked.arguments.contains(QStringLiteral("--info=copy1")));
  QVERIFY(!linked.arguments.contains(QStringLiteral("--no-whole-file")));
  QVERIFY(!linked.arguments.contains(QStringLiteral("--whole-file")));
  const auto extended = buildSyncSpec(profile, {}, QStringLiteral("rsync"),
                                      true, false, true, false);
  QVERIFY(extended.arguments.contains(QStringLiteral("--fuzzy-tree-extended")));
  QVERIFY(!extended.arguments.contains(QStringLiteral("--fuzzy-tree-link")));
  QVERIFY(!extended.arguments.contains(QStringLiteral("--fuzzy-tree")));
  const auto plainTree = buildSyncSpec(profile, {}, QStringLiteral("rsync"),
                                       true, false, false, false);
  QVERIFY(plainTree.arguments.contains(QStringLiteral("--fuzzy-tree")));
  QVERIFY(!plainTree.arguments.contains(QStringLiteral("--fuzzy-tree-link")));
  QVERIFY(!plainTree.arguments.contains(QStringLiteral("--fuzzy-tree-extended")));

  // Compare accepts the fuzzy-tree capability flag; verify, listing and
  // diff fetch keep their output contract.
  const auto compareFuzzy =
      buildCompareSpec(profile, {}, QStringLiteral("rsync"), true);
  QVERIFY(compareFuzzy.arguments.contains(QStringLiteral("--fuzzy-tree")));
  QVERIFY(compareFuzzy.arguments.contains(QStringLiteral("--info=copy1")));
  QVERIFY(!compareFuzzy.arguments.contains(QStringLiteral("--no-whole-file")));
  QVERIFY(!compareFuzzy.arguments.contains(QStringLiteral("--whole-file")));
  const auto compareExtended =
      buildCompareSpec(profile, {}, QStringLiteral("rsync"), true, true, false);
  QVERIFY(compareExtended.arguments.contains(
      QStringLiteral("--fuzzy-tree-extended")));
  const auto compareLinked =
      buildCompareSpec(profile, {}, QStringLiteral("rsync"), true, true, true);
  QVERIFY(compareLinked.arguments.contains(QStringLiteral("--fuzzy-tree-link")));
  QVERIFY(!compareLinked.arguments.contains(QStringLiteral("--fuzzy-tree")));
  QVERIFY(!buildCompareSpec(profile).arguments.contains(
      QStringLiteral("--fuzzy-tree")));
  // Either remote endpoint gets the same compare capability flag.
  SyncProfile remoteSource = profile;
  remoteSource.transfer.wholeFileMode = WholeFileMode::Auto;
  remoteSource.source.kind = EndpointKind::Ssh;
  remoteSource.source.host = QStringLiteral("example");
  remoteSource.source.path = QStringLiteral("/home/user/src");
  QVERIFY(buildCompareSpec(remoteSource, {}, QStringLiteral("rsync"), true)
              .arguments.contains(QStringLiteral("--fuzzy-tree")));
  SyncProfile remoteDestination = profile;
  remoteDestination.transfer.wholeFileMode = WholeFileMode::Auto;
  remoteDestination.destination.kind = EndpointKind::Ssh;
  remoteDestination.destination.host = QStringLiteral("example");
  remoteDestination.destination.path = QStringLiteral("/home/user/dst");
  QVERIFY(buildCompareSpec(remoteDestination, {}, QStringLiteral("rsync"), true)
              .arguments.contains(QStringLiteral("--fuzzy-tree")));
  for (const QStringList& args :
       {buildVerifySpec(profile).arguments,
        buildInventorySpec(profile, profile.source).arguments,
        buildFetchSpec(profile, profile.source, QStringLiteral("f"),
                       QStringLiteral("/tmp/f")).arguments}) {
    QVERIFY(!args.contains(QStringLiteral("--fuzzy-tree")));
    QVERIFY(!args.contains(QStringLiteral("--info=copy1")));
  }
}

void CoreTest::fuzzyTreeCapabilityAndFallbackSignature() {
  using namespace qt_rsync::core::capabilities;
  clearCache();
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString program = dir.path() + QStringLiteral("/fake-rsync");
  QFile file(program);
  QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
  file.write("#!/bin/sh\n"
             "if [ \"$1\" = '--version' ]; then\n"
             "  printf '%s\\n' 'rsync  version 3.5.2  protocol version 33'\n"
             "elif [ \"$1\" = '--help' ]; then\n"
             "  printf '%s\\n' '--fuzzy-tree  find a basis'\n"
             "fi\n");
  file.close();
  file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                      QFileDevice::ExeOwner);
  QVERIFY(supportsFuzzyTree(program));
  // Cached: the second call must give the same answer without another probe.
  QVERIFY(supportsFuzzyTree(program));
  QCOMPARE(versionLine(program),
           QStringLiteral("rsync  version 3.5.2  protocol version 33"));
  QCOMPARE(resolvedProgram(program), program);
  QCOMPARE(resolvedProgram(QStringLiteral("qt-rsync-no-such-rsync")),
           QStringLiteral("qt-rsync-no-such-rsync"));
  QCOMPARE(resolvedProgram(QStringLiteral("~/qt-rsync-no-such-rsync")),
           QDir::homePath() + QStringLiteral("/qt-rsync-no-such-rsync"));

  // A "~/" program path must be expanded for both probes, like the command
  // builder does. Previously only the cache key was resolved, so QProcess
  // tried to execute a literal "~/..." path and reported no capability.
  const QByteArray oldHome = qgetenv("HOME");
  qputenv("HOME", dir.path().toUtf8());
  clearCache();
  const QString tildeProgram = QStringLiteral("~/fake-rsync");
  QCOMPARE(resolvedProgram(tildeProgram), program);
  QVERIFY(supportsFuzzyTree(tildeProgram));
  QCOMPARE(versionLine(tildeProgram),
           QStringLiteral("rsync  version 3.5.2  protocol version 33"));
  qputenv("HOME", oldHome);
  clearCache();

  QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate));
  file.write("#!/bin/sh\nprintf '%s\\n' 'rsync 3.5.2'\n");
  file.close();
  clearCache();
  QVERIFY(!supportsFuzzyTree(program));
  QVERIFY(!supportsFuzzyTree(dir.path() + QStringLiteral("/absent")));

  // Some patched builds accept --fuzzy-tree although the generated help
  // text omits it. The direct option validation must still recognize it.
  const QString hiddenHelp =
      dir.path() + QStringLiteral("/hidden-help-rsync");
  QFile hidden(hiddenHelp);
  QVERIFY(hidden.open(QIODevice::WriteOnly | QIODevice::Text));
  hidden.write("#!/bin/sh\n"
               "case \"$1\" in\n"
               "  --fuzzy-tree) echo 'Usage: rsync [OPTION]... SRC DEST'; exit 0 ;;\n"
               "  --help) echo 'Usage: rsync [OPTION]... SRC DEST'; exit 0 ;;\n"
               "  --version) echo 'rsync  version 3.5.2  protocol version 33'; exit 0 ;;\n"
               "esac\n"
               "exit 1\n");
  hidden.close();
  hidden.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                        QFileDevice::ExeOwner);
  clearCache();
  QVERIFY(supportsFuzzyTree(hiddenHelp));
  const auto hiddenCaps = fuzzyTreeCapabilities(hiddenHelp);
  QVERIFY(hiddenCaps.tree);
  QVERIFY(!hiddenCaps.extended);
  QVERIFY(!hiddenCaps.link);

  // An unpatched binary rejects --fuzzy-tree before showing help.
  QFile unpatched(hiddenHelp);
  QVERIFY(unpatched.open(QIODevice::WriteOnly | QIODevice::Text |
                         QIODevice::Truncate));
  unpatched.write("#!/bin/sh\n"
                  "if [ \"$1\" = '--fuzzy-tree' ]; then\n"
                  "  echo 'rsync: --fuzzy-tree: unknown option' >&2; exit 1; fi\n"
                  "echo 'Usage: rsync [OPTION]... SRC DEST'\n"
                  "exit 0\n");
  unpatched.close();
  unpatched.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                           QFileDevice::ExeOwner);
  clearCache();
  QVERIFY(!supportsFuzzyTree(hiddenHelp));

  const QString unknown = QStringLiteral(
      "rsync: on remote machine: --fuzzy-tree: unknown option");
  QVERIFY(isFuzzyTreeUnknownOption(12, unknown));
  QVERIFY(isFuzzyTreeUnknownOption(4, unknown));
  QVERIFY(!isFuzzyTreeUnknownOption(1, unknown));
  QVERIFY(!isFuzzyTreeUnknownOption(12, QStringLiteral("connection refused")));
  QVERIFY(!isFuzzyTreeUnknownOption(4, QStringLiteral("rsync: --append cannot be used with --fuzzy-tree")));
  QCOMPARE(rejectedFuzzyTreeOption(
               12, QStringLiteral("rsync: --fuzzy-tree-link: unknown option")),
           QStringLiteral("fuzzy-tree-link"));
  QCOMPARE(rejectedFuzzyTreeOption(
               12, QStringLiteral("rsync: --fuzzy-tree-extended: unknown option")),
           QStringLiteral("fuzzy-tree-extended"));
  QVERIFY(!isFuzzyTreeUnknownOption(
      12, QStringLiteral("rsync: --fuzzy-tree-link: unknown option")));

  // A fork advertising all three flags is detected separately.
  const QString forkProgram = dir.path() + QStringLiteral("/fork-rsync");
  QFile fork(forkProgram);
  QVERIFY(fork.open(QIODevice::WriteOnly | QIODevice::Text));
  fork.write("#!/bin/sh\n"
             "case \"$1\" in\n"
             "  --fuzzy-tree|--fuzzy-tree-extended|--fuzzy-tree-link)\n"
             "    echo 'Usage: rsync [OPTION]... SRC DEST'; exit 0 ;;\n"
             "esac\n");
  fork.close();
  fork.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                      QFileDevice::ExeOwner);
  clearCache();
  const auto forkCaps = fuzzyTreeCapabilities(forkProgram);
  QVERIFY(forkCaps.tree);
  QVERIFY(forkCaps.extended);
  QVERIFY(forkCaps.link);

  // Long help tokens must not satisfy the exact plain token check.
  const QString exactProgram = dir.path() + QStringLiteral("/exact-rsync");
  QFile exact(exactProgram);
  QVERIFY(exact.open(QIODevice::WriteOnly | QIODevice::Text));
  exact.write("#!/bin/sh\n"
              "case \"$1\" in\n"
              "  --fuzzy-tree|--fuzzy-tree-extended|--fuzzy-tree-link) exit 1 ;;\n"
              "  --help) echo 'Usage: rsync'; echo '  --fuzzy-tree-link  share inodes' ;;\n"
              "esac\n");
  exact.close();
  exact.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                       QFileDevice::ExeOwner);
  clearCache();
  const auto exactCaps = fuzzyTreeCapabilities(exactProgram);
  QVERIFY(!exactCaps.tree);
  QVERIFY(!exactCaps.extended);
  QVERIFY(exactCaps.link);
  clearCache();
}

void CoreTest::parseItemizedRecords() {
  const QString output = QStringLiteral(
      ">f+++++++++|qt-rsync|123|qt-rsync|2026-11-23|qt-rsync|docs/a.txt\n"
      "*deleting|qt-rsync|0|qt-rsync||qt-rsync|old.txt\n"
      ".d..t......|qt-rsync|0|qt-rsync||qt-rsync|docs/\n"
      "random progress output\n");
  const ParseResult result = parseOutput(output);
  QCOMPARE(result.changes.size(), 3);
  QCOMPARE(result.changes.at(0).path, QStringLiteral("docs/a.txt"));
  QCOMPARE(result.changes.at(0).action, Action::Create);
  QCOMPARE(result.changes.at(0).size.value(), 123);
  QCOMPARE(result.changes.at(1).action, Action::Delete);
  QCOMPARE(result.changes.at(2).action, Action::UpdateMetadata);
  QCOMPARE(result.diagnostics.size(), 1);
  QVERIFY(result.diagnostics.first().contains(QStringLiteral("progress")));

  const ParseResult retained = parseOutput(output, false);
  QCOMPARE(retained.changes.at(1).action, Action::DestinationOnly);

  // Hard-link records (how --fuzzy-tree reports link matches) carry
  // "path => first-link"; only the created path is the compared item.
  const auto hardlink = parseRecord(QStringLiteral(
      "hf+++++++++|qt-rsync|211971|qt-rsync|2026-12-16-14:21:59|qt-rsync|"
      "android-nexus/configs/msm8974-kern-6.16.config => "
      "android-nexus/msm8974-kern-6.16.config"));
  QVERIFY(hardlink.has_value());
  QCOMPARE(hardlink->path,
           QStringLiteral("android-nexus/configs/msm8974-kern-6.16.config"));
  QCOMPARE(hardlink->action, Action::Create);
}

void CoreTest::treeBasisAdvisoryLinesParse() {
  const auto link = parseTreeBasisLine(QStringLiteral(
      "found tree basis: old/a.dat => new/a.dat (link)"));
  QVERIFY(link.has_value());
  QCOMPARE(link->oldPath, QStringLiteral("old/a.dat"));
  QCOMPARE(link->newPath, QStringLiteral("new/a.dat"));
  QCOMPARE(link->kind, TreeBasis::Kind::Link);

  const auto delta = parseTreeBasisLine(QStringLiteral(
      "found tree basis: oldroot/βήτα.dat => newroot/βήτα.dat (delta)"));
  QVERIFY(delta.has_value());
  QCOMPARE(delta->oldPath, QStringLiteral("oldroot/βήτα.dat"));
  QCOMPARE(delta->kind, TreeBasis::Kind::Delta);

  const auto copy = parseTreeBasisLine(QStringLiteral(
      "found tree basis: a => b (copy)"));
  QVERIFY(copy.has_value());
  QCOMPARE(copy->kind, TreeBasis::Kind::Copy);

  const auto verify = parseTreeBasisLine(QStringLiteral(
      "found tree basis: old/a.dat => new/a.dat (verify)"));
  QVERIFY(verify.has_value());
  QCOMPARE(verify->kind, TreeBasis::Kind::Verify);

  const auto verified = parseTreeBasisLine(QStringLiteral(
      "verified tree basis: old/a.dat => new/a.dat (link)"));
  QVERIFY(verified.has_value());
  QCOMPARE(verified->kind, TreeBasis::Kind::Link);
  QCOMPARE(verified->newPath, QStringLiteral("new/a.dat"));

  QVERIFY(!parseTreeBasisLine(
               QStringLiteral("verified tree basis: a => b (verify)"))
               .has_value());
  QVERIFY(parseTreeBasisLine(
              QStringLiteral("  found tree basis: a => b (copy)  "))
              .has_value());
  QVERIFY(!parseTreeBasisLine(QStringLiteral("found tree basis: a => b (unknown)")).has_value());
  QVERIFY(!parseTreeBasisLine(QStringLiteral("found tree basis: a => b")).has_value());
  QVERIFY(!parseTreeBasisLine(QStringLiteral("*deleting  |qt-rsync|0|x|a")).has_value());

  QVERIFY(isRsyncSummaryLine(
      QStringLiteral("Number of 4 KiB logical blocks touched: 1,536")));
  QVERIFY(!isRsyncSummaryLine(QStringLiteral("found tree basis: a => b (copy)")));
  // Backup notices are live/raw-log lines, even when the path or filename
  // contains a severity word that would otherwise match the journal filter.
  QVERIFY(isRsyncBackupLine(QStringLiteral("backed up a.txt to /tmp/bak/a.txt")));
  QVERIFY(isRsyncBackupLine(QStringLiteral("(new) backup_dir is /tmp/bak")));
  QVERIFY(!isRsyncSummaryLine(QStringLiteral("backed up a.txt to /tmp/bak/a.txt")));
  QVERIFY(!isRsyncSummaryLine(QStringLiteral("(new) backup_dir is /tmp/bak")));
  QVERIFY(!isRsyncSummaryLine(QStringLiteral("backed up error.log to /tmp/warning/error.log~")));
  QVERIFY(!isRsyncSummaryLine(QStringLiteral("(new) backup_dir is /tmp/error-bak")));
}

void CoreTest::profileJsonRoundTrip() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  SyncProfile profile = testProfile();
  profile.id = QStringLiteral("abc");
  profile.name = QStringLiteral("example");
  profile.transfer.mode = SyncMode::Mirror;
  profile.transfer.deleteTiming = DeleteTiming::After;
  profile.backup.directory = QStringLiteral("/dst/.backup");
  profile.filterText = QStringLiteral("*.tmp\n-s .parentlock");

  const QString path = dir.path() + QStringLiteral("/profile.json");
  storage::saveProfile(path, profile);
  const SyncProfile loaded = storage::loadProfile(path);
  QCOMPARE(loaded.name, profile.name);
  QCOMPARE(loaded.id, profile.id);
  QCOMPARE(loaded.transfer.mode, SyncMode::Mirror);
  QCOMPARE(loaded.transfer.deleteTiming, DeleteTiming::After);
  QCOMPARE(loaded.backup.directory, QStringLiteral("/dst/.backup"));
  QCOMPARE(loaded.filterText, profile.filterText);
  QCOMPARE(loaded.filters.size(), 2);
  QCOMPARE(loaded.fingerprint(), profile.fingerprint());
}

void CoreTest::settingsAreSplitByPrefix() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  qputenv("XDG_CONFIG_HOME", dir.path().toUtf8());
  qputenv("XDG_STATE_HOME", dir.path().toUtf8());
  storage::Settings settings;
  const QStringList configKeys{
      QStringLiteral("logging/timing"),
      QStringLiteral("sound/enabled"),
      QStringLiteral("search/regex"),
      QStringLiteral("sizes/binary"),
      QStringLiteral("verification/enabled"),
      QStringLiteral("decisions/preserve"),
      QStringLiteral("advanced/rsync_program"),
      QStringLiteral("tools/diff/command"),
      QStringLiteral("colours/actions/create"),
      QStringLiteral("comparison/backup"),
      QStringLiteral("comparison/filter-directories"),
      QStringLiteral("overview/sync-mode"),
      QStringLiteral("profile/current_path"),
  };
  const QStringList stateKeys{
      QStringLiteral("main-window/geometry"),
      QStringLiteral("main-window/layout-state-normal"),
      QStringLiteral("dialogs/settings/size"),
      QStringLiteral("operation/clock"),
  };
  for (const QString& key : configKeys) settings.setValue(key, QStringLiteral("value"));
  for (const QString& key : stateKeys) settings.setValue(key, QStringLiteral("value"));
  settings.sync();
  QVERIFY(settings.value(QStringLiteral("logging/timing")).toString() ==
          QStringLiteral("value"));
  QVERIFY(QFile::exists(settings.statePath()));
  QVERIFY(QFile::exists(settings.configPath()));
  QVERIFY(settings.configPath() != settings.statePath());

  const QSettings config(settings.configPath(), QSettings::IniFormat);
  const QSettings state(settings.statePath(), QSettings::IniFormat);
  for (const QString& key : configKeys) {
    QVERIFY2(config.contains(key), qPrintable(key));
    QVERIFY2(!state.contains(key), qPrintable(key));
  }
  for (const QString& key : stateKeys) {
    QVERIFY2(state.contains(key), qPrintable(key));
    QVERIFY2(!config.contains(key), qPrintable(key));
  }

  storage::setCurrentProfilePath(QStringLiteral("/tmp/profile.json"));
  QCOMPARE(storage::currentProfilePath(), QStringLiteral("/tmp/profile.json"));
}

void CoreTest::pidLocksDetectLiveOwnersAndTakeOverStaleOnes() {
  QTemporaryDir dir;
  const QString path = dir.path() + QStringLiteral("/test.json");

  storage::FileLock first(path);
  QVERIFY(first.acquire());
  QCOMPARE(storage::readLockPid(path), static_cast<qint64>(::getpid()));
  first.release();
  QVERIFY(!QFile::exists(first.lockPath()));

  // PID 1 is always alive: a live foreign lock must block.
  QFile live(first.lockPath());
  QVERIFY(live.open(QIODevice::WriteOnly | QIODevice::Truncate));
  live.write("1");
  live.close();
  storage::FileLock blocked(path, 0);
  QVERIFY(!blocked.acquire());

  // A dead PID is replaced silently.
  QFile stale(first.lockPath());
  QVERIFY(stale.open(QIODevice::WriteOnly | QIODevice::Truncate));
  stale.write("999999");
  stale.close();
  storage::FileLock takeover(path, 0);
  QVERIFY(takeover.acquire());
  takeover.release();
  QVERIFY(!QFile::exists(first.lockPath()));
}

void CoreTest::fileLockIsReleasedOnDestruction() {
  QTemporaryDir dir;
  const QString path = dir.path() + QStringLiteral("/test.json");
  {
    storage::FileLock lock(path);
    QVERIFY(lock.acquire());
    QVERIFY(QFile::exists(lock.lockPath()));
  }
  // RAII: the lock file must be gone when the owner goes out of scope, even
  // when release() was never called explicitly (MainWindow holds a unique_ptr).
  QVERIFY(!QFile::exists(path + QStringLiteral(".lock")));
}

void CoreTest::endpointOperandKeepsSshSyntax() {
  Endpoint endpoint;
  endpoint.kind = EndpointKind::Ssh;
  endpoint.host = QStringLiteral("example");
  endpoint.path = QStringLiteral("/home/user/src");
  QCOMPARE(endpoint.rsyncOperand(), QStringLiteral("example:/home/user/src"));
  endpoint.user = QStringLiteral("user");
  QCOMPARE(endpoint.rsyncOperand(), QStringLiteral("user@example:/home/user/src"));
}

void CoreTest::sshEndpointTextIsParsed() {
  const Endpoint remote = parseEndpoint(QStringLiteral("alice@example.test:/home/user/src"));
  QCOMPARE(remote.kind, EndpointKind::Ssh);
  QCOMPARE(remote.user, QStringLiteral("alice"));
  QCOMPARE(remote.host, QStringLiteral("example.test"));
  QCOMPARE(remote.path, QStringLiteral("/home/user/src"));
  QCOMPARE(remote.rsyncOperand(), QStringLiteral("alice@example.test:/home/user/src"));
  const Endpoint local = parseEndpoint(QStringLiteral("/tmp/source"));
  QCOMPARE(local.kind, EndpointKind::Local);
  QCOMPARE(local.path, QStringLiteral("/tmp/source"));
}

void CoreTest::planMismatchReportsMissingAndUnexpected() {
  const QVector<Change> changes{
      makeChange("a.txt", Action::Create, Kind::File, 10),
      makeChange("b.txt", Action::UpdateContent),
  };
  Decisions decisions;
  decisions.reconcile(changes, false);
  const auto plan = buildExecutionPlan(testProfile(), changes, decisions);

  QVector<Change> verified = changes;
  const auto match = comparePlanToChanges(plan, verified, &decisions);
  QVERIFY(match.valid());

  verified.removeLast();
  verified.append(makeChange("extra.txt", Action::Create));
  const auto mismatch = comparePlanToChanges(plan, verified, &decisions);
  QVERIFY(!mismatch.valid());
  QVERIFY(mismatch.missing.contains([&] {
    return QStringLiteral("b.txt") + QChar('\x1f') +
           actionName(Action::UpdateContent) + QChar('\x1f') + kindName(Kind::File);
  }()));
  QCOMPARE(mismatch.unexpected.size(), 1);
}

void CoreTest::rsyncProgressDerivedFromCounters() {
  const auto progress = parseSyncProgress(
      QStringLiteral("  8 100%    0.00kB/s    0:00:00 (xfr#2, to-chk=3/10)"));
  QVERIFY(progress.has_value());
  QCOMPARE(progress->filesCompleted, 2);
  QCOMPARE(progress->filesRemaining, 3);
  QCOMPARE(progress->filesTotal, 10);
  QCOMPARE(progress->percent, 70);
  QVERIFY(!parseSyncProgress(QStringLiteral(">f+++++++++ file.txt")).has_value());
  QVERIFY(isRsyncSummaryLine(QStringLiteral("Number of files: 10")));
  QVERIFY(!isRsyncSummaryLine(
      QStringLiteral(">f+++++++++ file.txt")));
}

namespace {
QStringList toolArgs(const QString& a, const QString& b = QString(),
                     const QString& c = QString(), const QString& d = QString()) {
  QStringList result;
  result << a;
  if (!b.isEmpty()) result << b;
  if (!c.isEmpty()) result << c;
  if (!d.isEmpty()) result << d;
  return result;
}
}  // namespace

void CoreTest::externalToolPlaceholders() {
  Endpoint localSource{EndpointKind::Local, QStringLiteral("/src")};
  Endpoint localDestination{EndpointKind::Local, QStringLiteral("/dst")};
  Endpoint remoteDestination{EndpointKind::Ssh, QStringLiteral("/dst")};
  remoteDestination.host = QStringLiteral("127.0.0.1");
  remoteDestination.user = QStringLiteral("me");

  const auto context = [&](const Endpoint& other,
                           const QString& path = QStringLiteral("docs/photo.png"),
                           bool isDirectory = false) {
    return itemContext(path, isDirectory, QStringLiteral("/src"),
                       QStringLiteral("/dst"), localSource, other,
                       QStringLiteral("Kate"));
  };
  const auto run = [&](const QString& command, const ToolContext& toolContext,
                       const QString& options = QString()) -> QStringList {
    auto values = placeholderValues(toolContext);
    values.insert(QStringLiteral("O"), options);
    return buildToolCommand(command, values);
  };

  const auto local = context(localDestination);
  QCOMPARE(run(QStringLiteral("kate %d/%f"), local),
           toolArgs(QStringLiteral("kate"), QStringLiteral("/src/docs/photo.png")));
  QCOMPARE(run(QStringLiteral("kate %a"), local),
           toolArgs(QStringLiteral("kate"), QStringLiteral("/src/docs/photo.png")));
  QCOMPARE(run(QStringLiteral("kate %f"), local),
           toolArgs(QStringLiteral("kate"), QStringLiteral("photo.png")));
  QCOMPARE(run(QStringLiteral("kate %x"), local),
           toolArgs(QStringLiteral("kate"), QStringLiteral("png")));
  QCOMPARE(run(QStringLiteral("kate %b"), local),
           toolArgs(QStringLiteral("kate"), QStringLiteral("photo")));
  QCOMPARE(run(QStringLiteral("kate %d"), local),
           toolArgs(QStringLiteral("kate"), QStringLiteral("/src/docs")));
  QCOMPARE(run(QStringLiteral("meld %A"), local),
           toolArgs(QStringLiteral("meld"), QStringLiteral("/dst/docs/photo.png")));
  QCOMPARE(run(QStringLiteral("meld %D"), local),
           toolArgs(QStringLiteral("meld"), QStringLiteral("/dst/docs")));
  QCOMPARE(run(QStringLiteral("meld %T"), local),
           toolArgs(QStringLiteral("meld"), QStringLiteral("Kate")));
  QCOMPARE(run(QStringLiteral("kate %O %f"), local, QStringLiteral("-R --wait")),
           toolArgs(QStringLiteral("kate"), QStringLiteral("-R"),
                    QStringLiteral("--wait"), QStringLiteral("photo.png")));

  const auto remote = context(remoteDestination);
  QCOMPARE(run(QStringLiteral("scp %d/%f %U%V%R%W%D/%F"), remote),
           toolArgs(QStringLiteral("scp"), QStringLiteral("/src/docs/photo.png"),
                    QStringLiteral("me@127.0.0.1:/dst/docs/photo.png")));
  QCOMPARE(run(QStringLiteral("kate %P"), remote),
           toolArgs(QStringLiteral("kate"), QStringLiteral("://")));
  QCOMPARE(run(QStringLiteral("kate %R"), local), toolArgs(QStringLiteral("kate")));
  QCOMPARE(run(QStringLiteral("echo %%"), local),
           toolArgs(QStringLiteral("echo"), QStringLiteral("%")));
  QCOMPARE(run(QStringLiteral("kate %a"),
               context(localDestination, QStringLiteral("my docs/photo.png"))),
           toolArgs(QStringLiteral("kate"), QStringLiteral("/src/my docs/photo.png")));
  QCOMPARE(run(QStringLiteral("meld %D %d"),
               context(localDestination, QStringLiteral("docs"), true)),
           toolArgs(QStringLiteral("meld"), QStringLiteral("/dst/docs"),
                    QStringLiteral("/src/docs")));

  QCOMPARE(unknownPlaceholders(QStringLiteral("kate %z %f")),
           toolArgs(QStringLiteral("%z")));
  QVERIFY(unknownPlaceholders(QStringLiteral("kate %f %d")).isEmpty());
  QString emptyError;
  QVERIFY(buildToolCommand(QString(), placeholderValues(local), &emptyError).isEmpty());
  QVERIFY(!emptyError.isEmpty());
}

void CoreTest::liveRecordCheckMatchesParser() {
  const QString record = QStringLiteral(
      ">f+++++++++|qt-rsync|1|qt-rsync|2026-11-23|qt-rsync|docs/file.txt");
  QVERIFY(looksLikeItemizedRecord(record));
  QVERIFY(parseRecord(record).has_value());
  QVERIFY(!looksLikeItemizedRecord(QStringLiteral("a|qt-rsync|b")));
  QVERIFY(!looksLikeItemizedRecord(QStringLiteral("checking to-chk=1/2")));
  QVERIFY(!looksLikeItemizedRecord(
      QStringLiteral(">f+++++++++|qt-rsync|1|qt-rsync|t|qt-rsync|.")));
  const QString deletion = QStringLiteral(
      "*deleting   |qt-rsync|0|qt-rsync|2026-11-23|qt-rsync|docs/old/");
  QVERIFY(looksLikeItemizedRecord(deletion));
  QVERIFY(parseRecord(deletion).has_value());
}

void CoreTest::quickPlanSummaryMatchesFullPlan() {
  const QVector<Change> changes{
      makeChange("new.txt", Action::Create, Kind::File, 100),
      makeChange("old.txt", Action::UpdateMetadata, Kind::File, 0),
      makeChange("gone.txt", Action::Delete, Kind::File, 20),
      makeChange("dest.txt", Action::DestinationOnly, Kind::File, 30),
      makeChange("skip.txt", Action::Create, Kind::File, 40),
  };
  Decisions decisions;
  decisions.set(QStringLiteral("skip.txt"), Decision::Exclude);
  decisions.set(QStringLiteral("gone.txt"), Decision::Include);

  const auto full = buildExecutionPlan(testProfile(), changes, decisions);
  const auto quick = buildPlanSummary(testProfile(), changes, decisions);
  QCOMPARE(quick.included, full.summary.included);
  QCOMPARE(quick.excluded, full.summary.excluded);
  QCOMPARE(quick.creates, full.summary.creates);
  QCOMPARE(quick.updates, full.summary.updates);
  QCOMPARE(quick.metadata, full.summary.metadata);
  QCOMPARE(quick.deletions, full.summary.deletions);
  QCOMPARE(quick.destructive, full.summary.destructive);
  QCOMPARE(quick.includedSize, full.summary.includedSize);
  QCOMPARE(quick.totalSize, full.summary.totalSize);
  QCOMPARE(quick.modified, full.summary.modified);
  QCOMPARE(quick.retainedDestinationOnly, full.summary.retainedDestinationOnly);
  QCOMPARE(quick.backupEnabled, full.summary.backupEnabled);
}

void CoreTest::formatSizeUsesLargeUnits() {
  const auto saved = qt_rsync::model::sizeFormatSettings();
  QCOMPARE(qt_rsync::model::qpy_format_size(512), QStringLiteral("512 B"));
  qt_rsync::model::sizeFormatSettings().binary = true;
  QVERIFY(qt_rsync::model::qpy_format_size(1536).contains(QStringLiteral("KiB")));
  QVERIFY(qt_rsync::model::qpy_format_size(2LL * 1024 * 1024).contains(QStringLiteral("MiB")));
  QVERIFY(qt_rsync::model::qpy_format_size(3LL * 1024 * 1024 * 1024).contains(QStringLiteral("GiB")));
  // The journal/log formatter follows the binary/decimal choice.
  qt_rsync::model::sizeFormatSettings().binary = false;
  QVERIFY(qt_rsync::model::qpy_format_size(1536).contains(QStringLiteral("KB")));
  QVERIFY(!qt_rsync::model::qpy_format_size(1536).contains(QStringLiteral("KiB")));
  qt_rsync::model::sizeFormatSettings() = saved;
}

void CoreTest::shortenFilterPrefixes() {
  QCOMPARE(shortenFilterRule(QStringLiteral("- /docs/private/"),
                                   QStringLiteral("docs")),
           QStringLiteral("- /private/"));
  QCOMPARE(shortenFilterRule(QStringLiteral("+ /docs/**"),
                                   QStringLiteral("/docs")),
           QStringLiteral("+ /**"));
  QCOMPARE(shortenFilterRule(QStringLiteral("-s /docs/old/"),
                                   QStringLiteral("docs")),
           QStringLiteral("-s /old/"));
  QCOMPARE(shortenFilterRule(QStringLiteral("- /other/"),
                                   QStringLiteral("docs")),
           QStringLiteral("- /other/"));
  QCOMPARE(shortenFilterRule(QStringLiteral("# comment"),
                                   QStringLiteral("docs")),
           QStringLiteral("# comment"));
  const QString text = QStringLiteral("# note\n- /docs/a/\n+ /docs/b/\n- /keep/");
  QCOMPARE(shortenFilterText(text, QStringLiteral("docs")),
           QStringLiteral("# note\n- /a/\n+ /b/\n- /keep/"));
}

void CoreTest::endpointEdgeCases() {
  const auto alias = parseEndpoint(QStringLiteral("nas:/backup"));
  QCOMPARE(alias.kind, EndpointKind::Ssh);
  QCOMPARE(alias.host, QStringLiteral("nas"));
  QVERIFY(alias.user.isEmpty());
  QCOMPARE(alias.rsyncOperand(), QStringLiteral("nas:/backup"));

  QCOMPARE(endpointParseError(QStringLiteral("server::module")),
           QStringLiteral("rsync daemon syntax (host::module) is not supported"));
  QCOMPARE(endpointParseError(QStringLiteral("server:relative")),
           QStringLiteral("a remote path must be absolute"));
  QVERIFY(endpointParseError(QStringLiteral("alice@server:/srv/data")).isEmpty());
  QVERIFY(endpointParseError(QStringLiteral("/local/path")).isEmpty());

  const QByteArray oldHome = qgetenv("HOME");
  qputenv("HOME", "/home/tester");
  const auto home = parseEndpoint(QStringLiteral("~/data"));
  QCOMPARE(home.kind, EndpointKind::Local);
  QCOMPARE(home.rsyncOperand(), QStringLiteral("/home/tester/data"));
  qputenv("HOME", oldHome);
}

void CoreTest::profileValidationMessages() {
  SyncProfile profile;
  profile.source = parseEndpoint(QStringLiteral("/src/"));
  profile.destination = parseEndpoint(QStringLiteral("/dst/"));
  QVERIFY(validateProfile(profile).isEmpty());

  profile.source = parseEndpoint(QStringLiteral("one:/a"));
  profile.destination = parseEndpoint(QStringLiteral("two:/b"));
  QVERIFY(validateProfile(profile).join('\n').contains(
      QStringLiteral("endpoints.two_remote")));

  profile.source = parseEndpoint(QStringLiteral("/src/"));
  profile.destination = parseEndpoint(QStringLiteral("/dst/"));
  profile.backup.directory = QStringLiteral("/");
  QVERIFY(validateProfile(profile).join('\n').contains(
      QStringLiteral("backup.directory.root")));
  profile.backup.enabledFlag = false;
  QVERIFY(validateProfile(profile).isEmpty());
  profile.backup.enabledFlag = true;

  profile.backup.directory = QStringLiteral("nas:/backup");
  QVERIFY(validateProfile(profile).join('\n').contains(
      QStringLiteral("backup.directory.remote_operand")));

  profile.backup.directory = QStringLiteral("/dst/.backup");
  profile.backup.protectNested = false;
  const QString nested = validateProfile(profile).join('\n');
  QVERIFY(nested.contains(QStringLiteral("backup.directory.inside_destination")));
  QVERIFY(nested.contains(QStringLiteral("backup.directory.unprotected")));
  profile.backup.protectNested = true;
  QVERIFY(!validateProfile(profile).join('\n').contains(
      QStringLiteral("backup.directory.unprotected")));
}

void CoreTest::fetchSpecAndToolPersistence() {
  SyncProfile profile;
  profile.source = parseEndpoint(QStringLiteral("/src/"));
  profile.destination = parseEndpoint(QStringLiteral("server:/dst/"));
  const auto spec = buildFetchSpec(profile, profile.destination,
                                   QStringLiteral("docs/a.txt"),
                                   QStringLiteral("/tmp/stage/a.txt"));
  QCOMPARE(spec.program, QStringLiteral("setsid"));
  QVERIFY(spec.arguments.contains(QStringLiteral("server:/dst/docs/a.txt")));
  QVERIFY(spec.arguments.contains(QStringLiteral("/tmp/stage/a.txt")));
  QVERIFY(spec.arguments.contains(QStringLiteral("--archive")));

  QVector<ExternalTool> tools;
  ExternalTool tool;
  tool.name = QStringLiteral("Kate");
  tool.command = QStringLiteral("kate %d/%f");
  tool.options = QStringLiteral("--wait");
  tool.directories = true;
  tool.journal = true;
  tools.append(tool);
  saveExternalTools(tools);
  const auto loaded = loadExternalTools();
  QCOMPARE(loaded.size(), 1);
  QCOMPARE(loaded.first().name, QStringLiteral("Kate"));
  QCOMPARE(loaded.first().command, QStringLiteral("kate %d/%f"));
  QCOMPARE(loaded.first().options, QStringLiteral("--wait"));
  QVERIFY(loaded.first().directories);
  QVERIFY(loaded.first().journal);
  QVERIFY(!loaded.first().terminal);

  // Tool settings are plain INI scalars, editable and sync-friendly.
  storage::Settings settings;
  QCOMPARE(settings.value(QStringLiteral("tools/external/count")).toInt(), 1);
  QCOMPARE(settings.value(QStringLiteral("tools/external/1/name")).toString(),
           QStringLiteral("Kate"));
  QCOMPARE(settings.value(QStringLiteral("tools/external/1/command")).toString(),
           QStringLiteral("kate %d/%f"));
  QVERIFY(!settings.allKeys().join(' ').contains(QStringLiteral("b64:")));

  // The diff tool is the fixed first Tools row, stored in its own keys. An
  // empty command means automatic detection.
  ExternalTool diff;
  diff.isDiff = true;
  diff.name = QStringLiteral("Diff Tool");
  diff.command.clear();
  diff.directories = true;
  diff.options = QStringLiteral("--wait");
  diff.terminal = true;
  saveDiffTool(diff);
  const ExternalTool loadedDiff = loadDiffTool();
  QVERIFY(loadedDiff.isDiff);
  QCOMPARE(loadedDiff.name, QStringLiteral("Diff Tool"));
  QVERIFY(loadedDiff.command.isEmpty());
  QVERIFY(loadedDiff.directories);
  QCOMPARE(loadedDiff.options, QStringLiteral("--wait"));
  QVERIFY(loadedDiff.terminal);
  QVERIFY(!loadedDiff.journal);
  QVERIFY(settings.allKeys().contains(QStringLiteral("tools/diff/directories")));
  QVERIFY(settings.allKeys().contains(QStringLiteral("tools/diff/terminal")));
  QVERIFY(settings.allKeys().contains(QStringLiteral("tools/external/1/journal")));
  // External tools keep their own numbering.
  QCOMPARE(loadExternalTools().size(), 1);
}

void CoreTest::recentProfilesUseModificationTime() {
  const QByteArray oldConfig = qgetenv("XDG_CONFIG_HOME");
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  qputenv("XDG_CONFIG_HOME", dir.path().toUtf8());
  const QString profileDir = qt_rsync::core::paths::profilesDirectory();
  QDir().mkpath(profileDir);
  const QStringList names{"alpha.json", "bravo.json", "charlie.json"};
  for (const QString& name : names) {
    QFile file(profileDir + QLatin1Char('/') + name);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("{}");
    file.close();
  }
  QFileInfoList infos;
  for (const QString& name : names) {
    infos.append(QFileInfo(profileDir + QLatin1Char('/') + name));
  }
  std::sort(infos.begin(), infos.end(), [](const QFileInfo& left,
                                           const QFileInfo& right) {
    if (left.lastModified() != right.lastModified()) {
      return left.lastModified() > right.lastModified();
    }
    return left.fileName() < right.fileName();
  });
  QStringList expected;
  for (const QFileInfo& info : infos) expected.append(info.fileName());
  QCOMPARE(storage::listProfiles(), expected);
  qputenv("XDG_CONFIG_HOME", oldConfig);
}

void CoreTest::diffToolFollowsGitConfigThenInstalledTools() {
  const auto config = [](QHash<QString, QString> values) {
    return [values](const QString& key) { return values.value(key); };
  };
  const auto nothingInstalled = [](const QString&) { return QString(); };
  QString error;
  // Git's diff.guitool wins, and difftool.<name>.path names its program.
  DiffTool tool = resolveDiffTool(
      &error,
      config({{QStringLiteral("diff.guitool"), QStringLiteral("meld")},
              {QStringLiteral("difftool.meld.path"), QStringLiteral("/opt/meld")}}),
      nothingInstalled);
  QCOMPARE(tool.name, QStringLiteral("meld"));
  QCOMPARE(tool.executable, QStringLiteral("/opt/meld"));
  QVERIFY(error.isEmpty());
  // diff.tool is the fallback key; an installed program is found on PATH.
  tool = resolveDiffTool(&error, config({{QStringLiteral("diff.tool"),
                                          QStringLiteral("kompare")}}),
                         [](const QString& name) {
                           return name == QLatin1String("kompare")
                                      ? QStringLiteral("/usr/bin/kompare")
                                      : QString();
                         });
  QCOMPARE(tool.executable, QStringLiteral("/usr/bin/kompare"));
  // Without configuration the first installed supported tool is used.
  tool = resolveDiffTool(&error, config({}), [](const QString& name) {
    return name == QLatin1String("kdiff3") ? QStringLiteral("/usr/bin/kdiff3")
                                           : QString();
  });
  QCOMPARE(tool.name, QStringLiteral("kdiff3"));
  QCOMPARE(tool.executable, QStringLiteral("/usr/bin/kdiff3"));
  // A configured tool that is missing is named; no fallback hides it.
  tool = resolveDiffTool(&error, config({{QStringLiteral("diff.guitool"),
                                          QStringLiteral("bcompare")}}),
                         [](const QString& name) {
                           return name == QLatin1String("meld")
                                      ? QStringLiteral("/usr/bin/meld")
                                      : QString();
                         });
  QVERIFY(tool.executable.isEmpty());
  QCOMPARE(error, QStringLiteral("Configured diff tool is not available: bcompare"));
  // Nothing configured and nothing installed: say what to install.
  tool = resolveDiffTool(&error, config({}), nothingInstalled);
  QVERIFY(tool.executable.isEmpty());
  QVERIFY(error.contains(QStringLiteral("meld, kdiff3, kompare, or vimdiff")));
}

void CoreTest::malformedRecordsAreErrors() {
  // qpy's parse contract: a line with the field separator must be a whole
  // record. These used to be dropped without a word, so the file was
  // missing from the view and from the plan.
  const QVector<QPair<QString, QString>> cases{
      {QStringLiteral(">f+++++++++|qt-rsync|not-a-size|qt-rsync|t|qt-rsync|file"),
       QStringLiteral("Invalid size field: 'not-a-size'")},
      {QStringLiteral(">f+++++++++|qt-rsync|1|qt-rsync|t|qt-rsync|bad|qt-rsync|name"),
       QStringLiteral("Field separator appears in filename; record is ambiguous")},
      {QStringLiteral("some noise*deleting  "
                      "|qt-rsync|0|qt-rsync|1970/01/01 00:00:00|qt-rsync|file.txt"),
       QStringLiteral("Invalid itemized code: 'some noise*deleting  '")},
      {QStringLiteral(">f+++++++++|qt-rsync|5|qt-rsync|a.txt"),
       QStringLiteral("Expected four output fields, got 3")},
      {QStringLiteral(">f++|qt-rsync|5|qt-rsync|t|qt-rsync|a.txt"),
       QStringLiteral("Invalid itemized code: '>f++'")},
  };
  for (const auto& [line, message] : cases) {
    QString error;
    QVERIFY2(!parseRecord(line, true, &error).has_value(), qPrintable(line));
    QCOMPARE(error, message);
    // The live count agrees: a broken record is not counted.
    QVERIFY(!looksLikeItemizedRecord(line));
    const QByteArray bytes = line.toUtf8();
    QVERIFY(!looksLikeItemizedRecord(QByteArrayView(bytes)));
  }
  // Rsync's own messages are not records and not errors.
  QString error;
  QVERIFY(!parseRecord(QStringLiteral("sending incremental file list"), true, &error));
  QVERIFY(error.isEmpty());

  // A broken record stops the parse and names its line; lines end at
  // newlines and at the carriage returns of progress output.
  const ParseResult parsed = parseOutput(QStringLiteral(
      "sending incremental file list\n"
      ">f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|a.txt\r"
      "  3,000 100%  1.00MB/s 0:00:00 (xfr#1, to-chk=1/3)\n"
      ">f+++++++++|qt-rsync|x|qt-rsync||qt-rsync|b.txt\n"
      ">f+++++++++|qt-rsync|2|qt-rsync||qt-rsync|c.txt\n"));
  QCOMPARE(parsed.error, QStringLiteral("line 4: Invalid size field: 'x'"));
  QCOMPARE(parsed.errorLine,
           QStringLiteral(">f+++++++++|qt-rsync|x|qt-rsync||qt-rsync|b.txt"));
  QCOMPARE(parsed.changes.size(), 1);
  QCOMPARE(parsed.changes.first().path, QStringLiteral("a.txt"));
  // Clean output has no error.
  QVERIFY(parseOutput(QStringLiteral(
                          ">f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|a.txt\n"))
              .error.isEmpty());
}

void CoreTest::recordRulesFollowTheOutputContract() {
  // Deletion records carry placeholder size and time: they are not
  // destination metadata. The kind follows the trailing slash.
  const ParseResult deletions = parseOutput(
      QStringLiteral("*deleting  |qt-rsync|0|qt-rsync|1969/12/31-17:00:00|qt-rsync|old.txt\n"
                     "*deleting  |qt-rsync|0|qt-rsync|1969/12/31-17:00:00|qt-rsync|old-dir/\n"),
      false);
  QVERIFY(deletions.error.isEmpty());
  QCOMPARE(deletions.changes.size(), 2);
  QVERIFY(deletions.changes.at(0).modifiedTime.isEmpty());
  QCOMPARE(deletions.changes.at(0).size, Change().size);
  QCOMPARE(deletions.changes.at(0).kind, Kind::File);
  QCOMPARE(deletions.changes.at(0).action, Action::DestinationOnly);
  QCOMPARE(deletions.changes.at(1).kind, Kind::Directory);
  // A transfer marker means the content is written, even when only the
  // time differs; attribute-only differences are metadata.
  const auto action = [](const QString& code) {
    const auto change = parseRecord(
        code + QStringLiteral("|qt-rsync|1|qt-rsync|2026/11/14-21:22:50|qt-rsync|file"));
    return change.has_value() ? change->action : Action::NoChange;
  };
  QCOMPARE(action(QStringLiteral(">f..t......")), Action::UpdateContent);
  QCOMPARE(action(QStringLiteral(">f.st......")), Action::UpdateContent);
  QCOMPARE(action(QStringLiteral(">fc..t.....")), Action::UpdateContent);
  QCOMPARE(action(QStringLiteral(".f..t......")), Action::UpdateMetadata);
  QCOMPARE(action(QStringLiteral(".f..p......")), Action::UpdateMetadata);
  // The compared folder itself is the root, not an item, and not an error.
  QString error;
  QVERIFY(!parseRecord(QStringLiteral(
                           ".d..t......|qt-rsync|4096|qt-rsync|2026/11/12-00:24:14|qt-rsync|."),
                       true, &error));
  QVERIFY(error.isEmpty());
}

void CoreTest::askpassEnvironmentPassesThroughConfiguredHelper() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const auto helper = [&dir](const QString& name) {
    const QString path = dir.path() + QLatin1Char('/') + name;
    QFile file(path);
    if (file.open(QIODevice::WriteOnly)) {
      file.write("#!/bin/sh\nexit 0\n");
      file.close();
      file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                          QFileDevice::ExeOwner);
    }
    return path;
  };
  const auto environment = [](const QHash<QString, QString>& values) {
    QProcessEnvironment result;
    for (auto it = values.cbegin(); it != values.cend(); ++it) {
      result.insert(it.key(), it.value());
    }
    return result;
  };
  const QString explicitHelper = helper(QStringLiteral("my-askpass"));
  QString error = QStringLiteral("stale error");
  // A valid SSH_ASKPASS is passed through verbatim; session variables are
  // forwarded, but QT_QPA_PLATFORM and SSH_ASKPASS_REQUIRE are not.
  const auto result = askpassEnvironment(
      environment({{QStringLiteral("SSH_ASKPASS"), explicitHelper},
                   {QStringLiteral("DISPLAY"), QStringLiteral(":0")},
                   {QStringLiteral("XAUTHORITY"), QStringLiteral("/run/user/1000/xauth")},
                   {QStringLiteral("WAYLAND_DISPLAY"), QStringLiteral("wayland-0")},
                   {QStringLiteral("XDG_RUNTIME_DIR"), QStringLiteral("/run/user/1000")},
                   {QStringLiteral("DBUS_SESSION_BUS_ADDRESS"),
                    QStringLiteral("unix:path=/run/user/1000/bus")},
                   {QStringLiteral("DESKTOP_STARTUP_ID"), QStringLiteral("qt-rsync;1")},
                   {QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("xcb")}}),
      &error);
  QVERIFY(error.isEmpty());
  QCOMPARE(result.value(QStringLiteral("SSH_ASKPASS")), explicitHelper);
  QCOMPARE(result.value(QStringLiteral("DISPLAY")), QStringLiteral(":0"));
  QCOMPARE(result.value(QStringLiteral("XAUTHORITY")),
           QStringLiteral("/run/user/1000/xauth"));
  QCOMPARE(result.value(QStringLiteral("WAYLAND_DISPLAY")),
           QStringLiteral("wayland-0"));
  QCOMPARE(result.value(QStringLiteral("XDG_RUNTIME_DIR")),
           QStringLiteral("/run/user/1000"));
  QCOMPARE(result.value(QStringLiteral("DBUS_SESSION_BUS_ADDRESS")),
           QStringLiteral("unix:path=/run/user/1000/bus"));
  QCOMPARE(result.value(QStringLiteral("DESKTOP_STARTUP_ID")),
           QStringLiteral("qt-rsync;1"));
  QVERIFY(!result.contains(QStringLiteral("SSH_ASKPASS_REQUIRE")));
  QVERIFY(!result.contains(QStringLiteral("QT_QPA_PLATFORM")));

  // An invalid SSH_ASKPASS is ignored without an error and without searching
  // PATH for a well-known helper (one is present here on purpose).
  helper(QStringLiteral("ksshaskpass"));
  error = QStringLiteral("stale error");
  const auto noHelper = askpassEnvironment(
      environment({{QStringLiteral("SSH_ASKPASS"),
                    dir.path() + QStringLiteral("/missing")},
                   {QStringLiteral("PATH"), dir.path()}}),
      &error);
  QVERIFY(error.isEmpty());
  QVERIFY(!noHelper.contains(QStringLiteral("SSH_ASKPASS")));
}

void CoreTest::sshEnvironmentForwardsSessionWithoutAskpass() {
  const auto environment = [](const QHash<QString, QString>& values) {
    QProcessEnvironment result;
    for (auto it = values.cbegin(); it != values.cend(); ++it) {
      result.insert(it.key(), it.value());
    }
    return result;
  };
  // No helper, no PATH and no display: still no error, just an empty env.
  QString error = QStringLiteral("stale error");
  auto result = askpassEnvironment(environment({}), &error);
  QVERIFY(result.isEmpty());
  QVERIFY(error.isEmpty());

  // A headless session is forwarded even when no helper exists.
  error = QStringLiteral("stale error");
  result = askpassEnvironment(
      environment({{QStringLiteral("DISPLAY"), QStringLiteral(":50")},
                   {QStringLiteral("XDG_RUNTIME_DIR"), QStringLiteral("/run/user/1000")}}),
      &error);
  QVERIFY(error.isEmpty());
  QCOMPARE(result.size(), 2);
  QCOMPARE(result.value(QStringLiteral("DISPLAY")), QStringLiteral(":50"));
  QCOMPARE(result.value(QStringLiteral("XDG_RUNTIME_DIR")),
           QStringLiteral("/run/user/1000"));

  // Neither local nor remote specs refuse to start an rsync run.
  SyncProfile local;
  local.source = parseEndpoint(QStringLiteral("/a/"));
  local.destination = parseEndpoint(QStringLiteral("/b/"));
  QVERIFY(buildCompareSpec(local).error.isEmpty());
  SyncProfile remote = local;
  remote.destination.kind = EndpointKind::Ssh;
  remote.destination.host = QStringLiteral("example.test");
  remote.destination.path = QStringLiteral("/dst");
  QVERIFY(buildCompareSpec(remote).error.isEmpty());
  QVERIFY(buildSyncSpec(remote).error.isEmpty());
}

void CoreTest::profilesDirectoryIsCreated() {
  const QString directory = paths::profilesDirectory();
  QCOMPARE(directory, paths::configHome() + QStringLiteral("/qt-rsync/profiles"));
  QVERIFY(directory.startsWith(QDir::tempPath()));
  QVERIFY(QFileInfo(directory).isDir());
  // Asking again keeps the same place and does not fail when it exists.
  QCOMPARE(paths::profilesDirectory(), directory);
}

void CoreTest::backupDirectoryIsInspectedBeforeSync() {
  QTemporaryDir dir;
  const auto profileWith = [](const QString& backup, bool remote = false) {
    SyncProfile profile;
    profile.source = parseEndpoint(QStringLiteral("/src/"));
    profile.destination =
        parseEndpoint(remote ? QStringLiteral("nas:/dst/") : QStringLiteral("/dst/"));
    profile.backup.directory = backup;
    return profile;
  };
  QCOMPARE(inspectBackupDirectory(profileWith(QString())).state,
           BackupDirectoryState::Disabled);
  // Missing is fine: rsync creates it.
  BackupDirectoryStatus status =
      inspectBackupDirectory(profileWith(dir.path() + QStringLiteral("/missing")));
  QCOMPARE(status.state, BackupDirectoryState::Missing);
  QVERIFY(status.message.contains(QStringLiteral("may be created by rsync")));
  const QString empty = dir.path() + QStringLiteral("/empty");
  QVERIFY(QDir().mkpath(empty));
  QCOMPARE(inspectBackupDirectory(profileWith(empty)).state, BackupDirectoryState::Empty);
  QFile old(empty + QStringLiteral("/.old.txt"));  // hidden files count too
  QVERIFY(old.open(QIODevice::WriteOnly));
  old.close();
  status = inspectBackupDirectory(profileWith(empty));
  QCOMPARE(status.state, BackupDirectoryState::NonEmpty);
  QVERIFY(status.message.contains(QStringLiteral("may replace older files")));
  // A file where the folder belongs is reported, not treated as a folder.
  status = inspectBackupDirectory(profileWith(old.fileName()));
  QCOMPARE(status.state, BackupDirectoryState::Unknown);
  QCOMPARE(status.message, QStringLiteral("Backup path exists but is not a directory."));
  // A remote Destination's backup folder is not probed.
  QCOMPARE(inspectBackupDirectory(profileWith(QStringLiteral("/recovery"), true)).state,
           BackupDirectoryState::UncheckedRemote);
}

void CoreTest::deletedSizeCountsReportedSizesWithoutMetadata() {
  // qpy test_deleted_size_*: without a destination listing, a deleted
  // child's reported size and an explicit destination size still count,
  // and the folder itself is not added on top.
  SyncProfile profile;
  profile.source = parseEndpoint(QStringLiteral("/src/"));
  profile.destination = parseEndpoint(QStringLiteral("/dst/"));
  profile.transfer.mode = SyncMode::Mirror;
  const auto change = [](const QString& path, Kind kind) {
    Change result;
    result.path = path;
    result.action = Action::Delete;
    result.kind = kind;
    result.itemizedCode = QStringLiteral("*deleting");
    return result;
  };
  QVector<Change> changes{change(QStringLiteral("old/"), Kind::Directory),
                          change(QStringLiteral("old/a"), Kind::File),
                          change(QStringLiteral("lone.txt"), Kind::File)};
  changes[1].size = 1000;
  changes[2].destinationSize = 500;
  QCOMPARE(buildExecutionPlan(profile, changes, Decisions()).summary.deletedSize,
           std::int64_t(1500));
  // A deleted folder inside a deleted folder still contributes its files
  // (qpy skipped them).
  changes << change(QStringLiteral("old/sub/"), Kind::Directory)
          << change(QStringLiteral("old/sub/x"), Kind::File);
  changes.last().size = 10;
  QCOMPARE(buildExecutionPlan(profile, changes, Decisions()).summary.deletedSize,
           std::int64_t(1510));
  // With destination metadata: files counted once, folders not at all.
  QVector<Change> listed{change(QStringLiteral("old/"), Kind::Directory),
                         change(QStringLiteral("old/a"), Kind::File),
                         change(QStringLiteral("old/b"), Kind::File),
                         change(QStringLiteral("lone.txt"), Kind::File)};
  DestinationMetadata metadata;
  metadata.insert(QStringLiteral("old"), {4096, QStringLiteral("t")});
  metadata.insert(QStringLiteral("old/a"), {1000, QStringLiteral("t")});
  metadata.insert(QStringLiteral("old/b"), {2000, QStringLiteral("t")});
  metadata.insert(QStringLiteral("lone.txt"), {500, QStringLiteral("t")});
  QCOMPARE(buildExecutionPlan(profile, listed, Decisions(), metadata).summary.deletedSize,
           std::int64_t(3500));
}

void CoreTest::incrementalProgressAndSummaryLines() {
  // A dry run walks the trees incrementally: ir-chk, not to-chk.
  const auto progress = parseSyncProgress(QStringLiteral(
      "              0   0%    0.00kB/s    0:00:00 (xfr#0, ir-chk=1017/1581)"));
  QVERIFY(progress.has_value());
  QCOMPARE(progress->filesCompleted, 0);
  QCOMPARE(progress->filesRemaining, 1017);
  QCOMPARE(progress->filesTotal, 1581);
  QCOMPARE(progress->percent, 36);
  // Only summaries and errors reach the journal from operation output.
  QVERIFY(isRsyncSummaryLine(QStringLiteral("Number of files: 10")));
  QVERIFY(isRsyncSummaryLine(QStringLiteral("sent 1,234 bytes  received 56 bytes")));
  QVERIFY(isRsyncSummaryLine(QStringLiteral(
      "total size is 37,058,714,014  speedup is 100,432.02")));
  QVERIFY(isRsyncSummaryLine(QStringLiteral("rsync: failed: permission denied")));
  QVERIFY(!isRsyncSummaryLine(QStringLiteral(
      ">f+++++++++|qt-rsync|8|qt-rsync|2024/01/01|qt-rsync|file.txt")));
  QVERIFY(!isRsyncSummaryLine(
      QStringLiteral("  8 100%    0.00kB/s    0:00:00 (xfr#1, to-chk=0/1)")));
}

void CoreTest::rsyncExitCodesAreExplained() {
  QVERIFY(explainRsyncExit(23).contains(QStringLiteral("partial transfer")));
  QVERIFY(explainRsyncExit(24).contains(QStringLiteral("vanished")));
  QVERIFY(explainRsyncExit(1).contains(QStringLiteral("syntax or usage")));
  QVERIFY(explainRsyncExit(30).contains(QStringLiteral("timed out")));
  QCOMPARE(explainRsyncExit(99), QStringLiteral("rsync exited with status 99."));
}

void CoreTest::progressGluedToARecordIsStripped() {
  // With a remote source rsync prints deletions right after a progress
  // update, without a newline. The record behind it is complete; it used to
  // be dropped (a deletion missing from the comparison) and then failed the
  // strict parse. qpy rejects it too.
  const QString glued = QStringLiteral(
      "23,633,524   0%   22.01GB/s    0:00:00 (xfr#1044, to-chk=0/141820)*deleting  "
      "|qt-rsync|0|qt-rsync|1969/12/31-17:00:00|qt-rsync|"
      "qt-rsync/.git/objects/info/commit-graph");
  QString error;
  const auto change = parseRecord(glued, true, &error);
  QVERIFY2(change.has_value(), qPrintable(error));
  QCOMPARE(change->path, QStringLiteral("qt-rsync/.git/objects/info/commit-graph"));
  QCOMPARE(change->action, Action::Delete);
  QCOMPARE(change->itemizedCode.trimmed(), QStringLiteral("*deleting"));
  QVERIFY(looksLikeItemizedRecord(glued));
  const QByteArray bytes = glued.toUtf8();
  QVERIFY(looksLikeItemizedRecord(QByteArrayView(bytes)));
  // The same with a transfer record and an incremental (ir-chk) counter.
  const auto update = parseRecord(QStringLiteral(
      "  1,024 100%  1.00MB/s 0:00:01 (xfr#3, ir-chk=10/20)>f.st......"
      "|qt-rsync|1024|qt-rsync|2026/11/28-11:00:00|qt-rsync|a.txt"));
  QVERIFY(update.has_value());
  QCOMPARE(update->action, Action::UpdateContent);
  // In a whole output: nothing is lost and there is no error.
  const ParseResult parsed = parseOutput(
      QStringLiteral(">f+++++++++|qt-rsync|1|qt-rsync||qt-rsync|new.txt\n") + glued +
          QStringLiteral("\n*deleting  |qt-rsync|0|qt-rsync||qt-rsync|old.txt\n"),
      true);
  QVERIFY2(parsed.error.isEmpty(), qPrintable(parsed.error));
  QCOMPARE(parsed.changes.size(), 3);
}

QTEST_MAIN(CoreTest)
#include "test_core.moc"
