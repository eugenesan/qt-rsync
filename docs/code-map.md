# Code map (qt-rsync)

This is a lookup guide, not a specification. For the product spec and the
research behind the port, see the qpy-rsync repository; for build/test commands
see `testing.md`; for why the code is structured this way see `decisions.md`.

## Quick index — "where do I change X?"

| Task | Start here |
|---|---|
| Add/parse an rsync startup option | `src/app/StartupOptions.cpp` (`StartupOptions`, `setupParser`; known list includes every option, including `--rsync-path` and `--debug`) |
| Change tooltip behaviour or app identity | `src/app/Application.cpp` (`installTooltipStyle`, `run`) |
| Change what one itemized rsync line means | `src/core/Parser.cpp` (`parseRecord`, `parseOutput`, `parseInventory`) |
| Change compare/verify/sync/fetch command line | `src/core/Command.cpp` (`buildCompareSpec`, `buildVerifySpec`, `buildSyncSpec`, `buildFetchSpec`; trailing `rsyncProgram` argument) |
| Change SSH environment or `setsid` handling | `src/core/Command.h/.cpp` (`askpassEnvironment` passes through a valid `SSH_ASKPASS` and session variables; `processEnvironment`, `processSpec`, `remoteShellArgument`) |
| Change filter rule parsing or generated rules | `src/core/Filter.cpp` (`parseAdvancedRule`, `filterArguments`, `phrasesFor`, `patternMatches`) |
| Change endpoint syntax, sync mode or validation messages | `src/core/Profile.h/.cpp` (`parseEndpoint`, `validateProfile`, `SyncProfile::fingerprint`, `BackupDirectoryStatus`, `inspectBackupDirectory`) |
| Change decision semantics / reconcile | `src/core/Decision.h/.cpp` (`Decisions::reconcile`, `effective`, `set`, `resetSubtree`, `selectable`, `isSelectable`, conflict API) |
| Change execution plan or sync rules | `src/core/Plan.h/.cpp` (`buildExecutionPlan`, `buildPlanSummary`, `planVerificationLists`, `comparePlanToChanges`, `checkPlanFreshness`, `decisionFilterText`, `planItemsFingerprint`) |
| Change settings keys, profile JSON, locks or XDG paths | `src/core/Storage.cpp` (`isConfigKey` prefixes), `src/core/Paths.h/.cpp` (`stateHome`, `configSettingsPath`, log/temp helpers) |
| Add an external-tool placeholder or change diff-tool lookup | `src/core/ExternalTools.h/.cpp` (`expandPlaceholders`, `placeholderValues`, `unknownPlaceholders`, `resolveDiffTool`) |
| Change a row's visible columns, roles or sort | `src/model/DataStore.h` (`TableModel::data`, `sort_visible`) → `src/ui/ComparisonView.cpp` (`sortSectionFor`) |
| Change filtering/folding/aggregates | `src/model/DataStore.h` (`rebuild_visible`, `compute_aggregates`, `folded_out`) |
| Change overview Visual/Sync semantics or folder nodes | `src/model/DataStore.h` (`DataStore::sync_class`, `OverviewModel::Mode`, `OverviewModel::build` classifying via `DataStore::shown`/`sync_class()`), `src/ui/ActionFilterBar.cpp` (`overview-sync-checkbox`), `src/ui/MainWindow.cpp:1569-1576` (persist `overview/sync-mode`) → `src/ui/OverviewPane.cpp` (`rebuild`, `setSyncMode`) |
| Change which rows may carry a decision | `src/core/Decision.h` (`Decisions::selectable`, `isSelectable`), `src/model/DataStore.h` (`decidable`, `changed_below`), `src/ui/ComparisonView.cpp` (`applyDecision`) |
| Change a compare/verify/sync workflow step | `src/ui/MainWindow.cpp` (`startCompare`, `onCompareFinished`, `verifyPlan`, `finishVerification`, `writeMismatchReports`, `synchronize`, `onOperationFinished`) |
| Change verification inside the review dialog | `src/ui/SyncDialog.h/.cpp` (`Outcome`, `setVerification`, `verificationStarted`, `verificationFinished`, `verifyRequested`, `stopRequested`) → `src/ui/MainWindow.cpp` (`verifyPlan`, `finishVerification`) |
| Change completion sounds | `src/ui/MainWindow.cpp` (`playCompletionSound`, `playCompletionSoundNow`), `src/ui/SettingsDialog.cpp` (`sound/enabled`, default off) |
| Change journal text, command preview, progress, stale state | `src/ui/MainWindow.cpp` (`appendJournalLine`, `setCommandPreview`, `setProgressStatus`, `reportListingProgress`, `takeListingText`, `refreshStaleness`, `updateStateIcons`) |
| Change keyboard shortcuts | `src/ui/MainWindow.cpp` (menu QActions **carry** their shortcuts and `QShortcut`s duplicate them because KDE exports menu actions globally; see `menusAndShortcutsAreWired` / `menuActionsShowTheirShortcuts`) and `src/ui/ActionFilterBar.cpp` (Alt/Ctrl+1..9) |
| Change search stepping | `src/ui/MainWindow.cpp` (`refreshSearchMatches`, `stepSearch`, `findNext`, `findPrevious`) |
| Change a pane delegate/paint/decision checkbox | `src/ui/NativeDelegate.cpp`, `src/ui/DecisionDelegate.cpp`, `src/ui/TreeDelegate.cpp` |
| Change a dialog | `src/ui/{SettingsDialog,ProfileEditorDialog,SyncDialog,UseAsLocationDialog,LockedProfileDialog}.cpp` |
| Change the optional patched-rsync `--fuzzy-tree` support | `src/core/RsyncCapabilities.cpp` (tree/extended/link probes and staged fallback), `src/core/Command.cpp` (sync and compare capability flags), `src/core/Parser.cpp` (advisory line), `src/ui/ProfileEditorDialog.cpp` (fuzzy basis choice and opt-in link), `src/ui/MainWindow.cpp` (journal aggregate) |
| Change an icon | `src/ui/Icons.h/.cpp` (`ui::icons::toolbarIcon`, `actionIcon`, `checkedIcon`, `badgedIcon`) |

## Build targets and dependencies

- `qt_rsync_core` — all `src/core/*.cpp`; depends on QtCore only (plus STL).
- `qt_rsync_model` — `src/model/DataStore.cpp`; depends on core + Qt Widgets.
  Note: `DataStore.cpp` is a 6-line namespace stub — **all model logic is inline
  in `src/model/DataStore.h`** (lifted from qpy's native experiment).
- `qt_rsync_ui` — all `src/ui/*.cpp`; depends on model + core + Qt6::DBus (the
  compare-pane “Open File in a Directory” action).
- `qt-rsync` — `src/main.cpp`, `src/app/*.cpp`, `resources/resources.qrc`.
- Tests: `tests/test_core.cpp` (core + model), `tests/test_ui.cpp` (ui + model +
  core + app), CTest targets `core`, `ui`, `install`. `tests/bench_large.cpp`
  (`-DQT_RSYNC_BUILD_BENCH=ON`) is the large-tree benchmark, not in CTest.

## Subsystem map

### 1. App bootstrap (`src/main.cpp`, `src/app/`)

- `main()` is a five-line trampoline into `app::run`.
- `app::run(argc, argv)` — creates `QApplication`, sets org/app name and version
  (`QT_RSYNC_VERSION` + embedded source revision), installs the window icon, parses
  startup options, shows `MainWindow`, and enters `exec()`. It deliberately does
  not force the Fusion style (comment in `Application.cpp`).
- `app::installTooltipStyle()` — `QProxyStyle` forcing a 250 ms tooltip wake-up
  and 0 ms fall-asleep grace.
- `struct StartupOptions` / `StartupOptions::parse()` — splits Qt platform/style
  switches from app switches, validates `--mode` and the `--compare` pair,
  exposes `qtArguments` for pass-through. `rsyncPath` (`--rsync-path PATH`)
  selects the local rsync executable and overrides `advanced/rsync_program` in
  `MainWindow::applyStartupOptions()`; both options must appear in the
  parser's `known` list or Qt swallows them. `--debug` enables the single
  diagnostics setting for one launch without writing settings.

### 2. Core (`src/core/`)

| File | Key symbols |
|---|---|
| `Change.h/.cpp` | `enum class Action/Kind`, `struct Change` (path, action, kind, itemized code, sizes, times, link target, reason), `isDeletion()`, `isDestinationOnly()`. Data-only; `.cpp` is intentionally empty. |
| `Decision.h/.cpp` | `enum class Decision {Inherit, Include, Exclude, Delete}`, `DecisionSummary`, `class Decisions` — the single source of truth (ADR-002). `reconcile`, `effective`, `effectivePath`, `excludedPaths`, `summary`, `explicitDecision`, `inherited`, `defaultFor`, `selectable`/`isSelectable`, `conflicted`/`resolveConflict`, `KeyIndex` lookup, snapshots. Perf-motivated algorithms (`KeyIndex`, ancestor index in `reconcile`) have comments; do not remove them. |
| `Parser.h/.cpp` | `parseRecord` (`|qt-rsync|` itemized line, with optional `error` out-param), `parseInventory`, `parseOutput` (view-based, interns codes/times), `ParseResult::error`/`errorLine` (strict contract: "line N: reason"), `parseListingLine` (`--list-only` line tokenizer), `parseSyncProgress`, `looksLikeItemizedRecord` (cheap live-count check, including a `QByteArrayView` overload for raw bytes), `isRsyncSummaryLine`. |
| `Command.h/.cpp` | `ProcessSpec::argv()`, `buildCompareSpec`, `buildVerifySpec`, `buildSyncSpec`, `buildInventorySpec`, `buildFetchSpec`, `buildSyncArgv`, `explainRsyncExit`; helpers `outFormat`, `commonArguments`, `processEnvironment` (remote-only session environment), public `askpassEnvironment` (passes through a valid user-supplied `SSH_ASKPASS` and non-empty session variables; no helper search, no `SSH_ASKPASS_REQUIRE`, no forwarding of `QT_QPA_PLATFORM`, never sets an error), `remoteShellArgument`, `syncArguments`, `resolveRsyncProgram` (expands `~/`, validates explicit paths, sets `ProcessSpec::error`). Every builder takes a trailing `rsyncProgram` (default `rsync`); core never reads `QSettings`. Remote rsync runs under `setsid --wait` with the program as the single argv token after it (ADR-008/014). `buildCompareSpec` takes an optional fuzzy-tree capability flag; `buildSyncSpec`/`buildSyncArgv` take a trailing local-capability flag. `--fuzzy` is sync-only; `--fuzzy-tree` and `--info=copy1` come from the profile transfer options and are added to sync and to compare when the capability flag is set, with `--no-whole-file` whenever fuzzy-tree is active unless the profile explicitly selects `--whole-file`, in which case `--whole-file` wins (a local rsync run implies whole-file, which would otherwise cancel most fuzzy-tree gains) (ADR-016). |
| `Filter.h/.cpp` | `FilterRule`, `FilterPhrase`, `parseAdvancedRule`, `validateRule`, `filterTextToRules`, `filterArguments`, `filterFileLines`, `phrasesFor`/`deletePhrasesFor`, `patternMatches` (`segment-wise glob incl. `**`), `cleanQtNoise`. |
| `Profile.h/.cpp` | `Endpoint`, `SyncProfile` (`fingerprint` excludes identity fields), `normalizePosixPath`, `destinationBackupDirectory`, `backupProtectionArguments`, `parseEndpoint`, `validateProfile` (returns coded messages the UI matches on, e.g. `endpoints.two_remote`). |
| `Plan.h/.cpp` | `buildExecutionPlan`, `PlanItem`, `buildPlanSummary` (compare builds only the summary), `planVerificationLists`, `comparePlanToChanges`, `checkPlanFreshness`, `decisionFilterLines`/`decisionFilterText`, `planItemsFingerprint` (table-driven CRC-32, incremental hashing). |
| `Storage.h/.cpp` | `FileLock` (PID file, stale takeover), `Settings` (two INI backends via `isConfigKey()` prefixes — config: `logging/ sound/ search/ sizes/ verification/ decisions/ advanced/ tools/ colours/ comparison/backup comparison/filter-directories overview/ profile/current_path`, state: `main-window/*`, `dialogs/*` etc.; `statePath()`), `profileToJson/profileFromJson` (current JSON profile format only; optional out-param reports a non-current `schema_version` or a parse failure without converting anything), `saveProfile/loadProfile/listProfiles` (newest mtime first, max 10), `encodeIntList/decodeIntList` (geometry/splitters). **No b64, no qpy import, no legacy/migration shims.** |
| `ExternalTools.h/.cpp` | `loadDiffTool/saveDiffTool` (`tools/diff/*`; fixed first Tools row, `isDiff`, empty command auto-detects), `loadExternalTools/saveExternalTools` (`tools/external/count`, `tools/external/N/...`; `enabled`, `directories`, `journal` and `terminal` flags), `placeholderValues`, `expandPlaceholders`, `unknownPlaceholders`, `buildToolCommand` (quote-aware), `resolveDiffTool` (Git config then installed tools), `itemContext`. |
| `Paths.h/.cpp` | XDG helpers: `stateHome` (`$XDG_STATE_HOME`, default `~/.local/state`), `configSettingsPath` (`$XDG_CONFIG_HOME/qt-rsync/settingsrc`), `settingsPath` (`$XDG_STATE_HOME/qt-rsyncstaterc`), `profilesDirectory`, `cacheHome`/`logDirectory`, `sanitizeProfileName`, `appLogPath` (`<profile>-journal.log`), `rsyncLogPath` (`<profile>-rsync.log`), `tempRootPath` (`<temp>/qt-rsync.<PID>`), `planRulesPath`, `rsyncSpoolPath`, `diffDirectory`, `mismatchReportPath`. No dead `statePath()` alias (ADR-015). |
| `RsyncCapabilities.h/.cpp` | Optional patched-rsync support: `resolvedProgram()`, cached `--help` probes for `--fuzzy-tree`, `--fuzzy-tree-extended` and `--fuzzy-tree-link` (resolved path + size + mtime, exact-token help fallback), remote `unknown option` classifier for the rejected stage, and the one-step-per-stage fallback signature. No QSettings. |
| `Parser.h/.cpp` | Also `parseTreeBasisLine()` for rsync's advisory `found tree basis: OLD => NEW (link|copy|delta|verify)` and `verified tree basis: OLD => NEW (link|copy)` lines; itemized records remain authoritative. |
| `Perf.h` | `ScopedPerf` RAII probe, `perfFlag`, opt-in via Settings → Advanced → "Include diagnostics in the session log" (`logging/timing`) or `--debug` for one launch. Phases named `ui.setChanges.*`, `ui.decision.*`, `addDirs.*`, `overview.build.*`, `compare.*`. |

### 3. Model (`src/model/DataStore.h`)

The lifted native store deliberately keeps `snake_case` and plain enums — this
is a ported boundary, not a style inconsistency to "fix" casually.

- `struct DataStore` — columnar arrays (`paths`, `actions`, `kinds`, `sizes`,
  `times`, `codes`, `decisions`) plus derived view state (`parents`, `depth`, `synthetic`,
  `collapsed`, `folded_*`, `visible`, `row_of_id`, `dir_items/dir_size`,
  `dest_metadata`, icon caches).
  - Load/structure: `generate` (test fixture), `load_direct`, `append_direct`,
    `derive_structure`, `derive_text`, `add_directories` (synthesized parents +
    virtual root), `truncate`.
  - Visibility pipeline: `rebuild_visible` (ancestor retention → filters →
    only-excluded fast path → tree order → sort + faded directories →
    aggregates), `matches`, `action_allowed`, `search`, `sort_visible`,
    `update_single_visibility` (fast path for one decision edit), `folded_out`.
  - Aggregates: `compute_aggregates`, `compute_destination_counts`,
    `apply_destination_metadata`, `compute_stripes`.
  - Decisions: `set_decision_id`, `toggle_decision`, `decision_log`. The live
    bridge is `TableModel::decision_callback` (set by `ComparisonView`) →
    `ComparisonView::applyDecision` → `core::Decisions` →
    `ComparisonView::syncDecisionsToStore()`, which mirrors the one owner into
    `DataStore::decisions` for rendering. There is no `g_decision_hook` any
    more. `decidable`/`changed_below` decide which rows may carry a decision
    (ADR-011).
  - `loadChanges(DataStore&, const QVector<core::Change>&)` — core→view bridge.
- `class TableModel : QAbstractTableModel` — one instance per pane
  (0 Source, 1 Decisions, 2 Destination). Roles: `UserRole` = path, `+21` depth,
  `+22` collapsed, `+23` isDir, `+24` decision; `CheckStateRole` for the decision
  box; `DecorationRole`, `ToolTipRole`, `ForegroundRole`. Columns 0/5 name,
  1/6 items, 2/7 size, 3/8 time, 4 decisions, 9/10 byte sizes (hidden by
  default).
- `class OverviewModel : QAbstractItemModel` + `OverviewNode` — folder tree with
  synthesized "Files" and "Total" rows; `enum Mode { Visual = 0, Sync = 1 }`
  and `build(const DataStore& store, int mode = Visual)`. `Visual` classifies
  from `DataStore::shown` (what the list shows, excluded rows included);
  `Sync` classifies from `DataStore::sync_class()` (what Synchronize will do,
  even when filters hide it). `counts_as_item()` is for aggregate item counts,
  **not** for overview classification. There is no "Not synced" tree any more.
  `setSyncMode(store, bool)` rebuilds from the `overview/sync-mode` checkbox;
  `update_counts` recounts in place after decisions/filters/folding and
  declines when `DataStore::structure_generation` changed or a Files row
  appears/vanishes; `sort` moves persistent indexes; `index_for_path` resolves
  a folder.

### 4. UI (`src/ui/`)

- **`MainWindow.h/.cpp`** — application controller with pimpl `Private* d_`.
  Every rsync run starts through `startRsyncProcess` (stdout spooled to a
  numbered `rsync-<n>` file in the PID temp root by `OutputSpool`, polled every
  100 ms, so rsync never waits for the GUI thread) and is journaled by
  `beginRsyncRun`/`endRsyncRun`; raw output goes to `<profile>-rsync.log` via
  `recordRsyncOutput`, tagged with the run label, when `logging/rsync_output`
  and the matching per-run key are on (all require `logging/enabled`).
  Run helpers: `beginRsyncRun`/`endRsyncRun`, `recordRsyncOutput`, and
  `reportListingProgress`/`takeListingText` for streamed listing text;
  `setProgressStatus` owns the status bar; `sessionLogTimestamp` formats log
  times; `reportRsyncProgram` journals the resolved rsync path and its
  `--fuzzy-tree` capability at startup and after Settings changes;
  `startSynchronization` runs the write after the optional dialog dry run, and
  `openRsyncLog` opens the raw log (also from the Log button menu).
  `startInventory`/`completeUnchangedItems` handle unchanged items;
  `refreshStaleness` and `updateStateIcons` keep the verified/stale state and
  toolbar marks (Preserve/Inventory green check + blue badge) in sync.
  `applyLoadedProfile` journals at most one load diagnostic for an unsupported
  schema version or unparseable JSON; loaded values are never converted or
  re-saved.
  A spec with `ProcessSpec::error` (an invalid rsync program) is refused by
  `refuseToStart`; remote runs need no helper (ADR-014). Compare and Inventory
  first check `missingLocalDirectories`. Verify is owned
  by the review dialog: `verifyPlan` builds the spec, `finishVerification`
  consumes `planVerificationLists`/`comparePlanToChanges`, and
  `writeMismatchReports` writes the side-by-side report and sorted lists to
  the PID temp root as `<profile>-<report|plan|comparison|rsync>-<timestamp>.txt`.
  The constructor creates the temp root and `diff/`, the destructor removes
  it recursively; diff staging gets a numbered subdirectory under `diff/`.
  `playCompletionSound`/`playCompletionSoundNow` play success/warning/error at
  the end of Verify and Inventory (gated by `sound/enabled`, default off).
  The post-compare destination listing has a 60 s no-output watchdog, an
  optional unfiltered second pass and an optional concurrent source preload.
  Constructor builds toolbar, menus, locations/filter bar, splitters, status
  bar, four `QProcess`es and their stdout handlers, menu QActions **with**
  shortcuts plus window-level `QShortcut`s that duplicate them (KDE exports
  menu actions globally), settings restore, and ~15 view-signal connections.
  Key groups: compare/inventory, plan/verify/sync, profile Save/Save As/recent,
  filters/tools/diff, journal, preview, progress, stale state, layouts,
  overview mode (`overview/sync-mode`), settings persistence (1 s debounce).
- **`ComparisonView.h/.cpp`** — three `QTableView`s over one store and one
  `core::Decisions`, with linked selection/scroll (ADR-002). Every decision
  route (checkbox via `TableModel::decision_callback`, Space, context menu,
  overview, model edits) funnels through `applyDecision`, which refuses
  include/exclude on rows whose `DataStore::decidable` is false (ADR-011);
  `syncDecisionsToStore()` then mirrors the surviving decisions back into the
  store. Entry points:
  `setChanges`, `applyDecision`, `syncDecisionsToStore`, `undoDecision`,
  `applyFilters`, `setShowUnchanged`, `setStale`, `selectPath`, `focusPane`,
  `jumpToEdge`, `moveHierarchy`, `handleCollapseKey`, `foldCurrent/foldAll`,
  `searchMatches`, `showContextMenu`, `showHeaderMenu`. Signals include
  `decisionChanged`, `undoAvailable`, `filterRequested`, `toolRequested`.
- **`ActionFilterBar.h/.cpp`** — view-only checkboxes (never change the plan):
  excluded, five action filters, unchanged, directories, conflicts, Undo button,
  and the overview Sync-view checkbox (`overview-sync-checkbox`,
  `setOverviewSync`/`overviewSyncToggled`) which switches the overview between
  Visual and Sync views — it is **not** a filter and does not change the plan.
  Ctrl+click inversion (`applyInverse`) and Alt/Ctrl+1..9 shortcuts; context
  menus for boxes and excluded.
- **`OverviewPane.h/.cpp`**, **`StatsBar.h/.cpp`** — folder tree, share bar,
  stats footer; signals for folder activation, exclude/restore/filter requests.
- **Delegates** — `NativeDelegate` (folder chevrons, icons, stripes, action
  colours, decision box), `DecisionDelegate` (decision glyph + Space-key batch
  filter), `TreeDelegate` (chevron/indent for name columns).
- **Dialogs/editors** — `SettingsDialog` (four tabs, plain INI settings),
  `ProfileEditorDialog` (Options/Preservation/Backup/Filters), `SyncDialog`
  (the review dialog Synchronize/F8 opens: summary, rules, command; `Outcome`
  is `{Verified, Mismatch, Failed, Cancelled}`; `setVerification(required,
  verifyCommand)` gates Synchronize Now; Verify asks MainWindow through
  `verifyRequested`, reports via `verificationStarted`/
  `verificationFinished(outcome, message, secondDryRun)`, and a running check
  emits `stopRequested` while Cancel becomes Stop; hovering a button shows its
  command), `UseAsLocationDialog`
  (both-sides/cancel + optional filter adaptation), `LockedProfileDialog`
  (retry/temporary copy/quit), `FilterEditorWidget` (rules, highlighter,
  line numbers, validation).
- **`Icons.h/.cpp`** — `ui::icons` namespace; procedural grid icons plus
  themed-icon lookup with `QStyle::standardIcon` fallback. `checkedIcon` adds
  the green "on" mark and `badgedIcon` the blue "this comparison carries the
  effect" badge used by Preserve/Inventory.

## Conventions

- Namespaces: `qt_rsync::{app,core,model,ui}` and `core::storage`, `core::paths`,
  `ui::icons`.
- Hand-written code: `PascalCase` types, `lowerCamelCase` functions,
  trailing-underscore members; anonymous-namespace constants use `kPrefix`.
  `DataStore.h` keeps the lifted `snake_case` style.
- `enum class` in core; plain enums in `DataStore.h` (integer values are stored).
- Qt custom data roles: `UserRole + 20` share, `+21` depth, `+22` collapsed,
  `+23` isDir, `+24` decision.
- Event filters: `NavigationKeyFilter`, `DecisionKeyFilter`,
  `ActionFilterBar::eventFilter`, `MainWindow::eventFilter` (Esc ends editing,
  hover shows command preview). Other widgets subclass and override instead.
- Layout modes `normal | focus | wide` reparent the overview between splitters
  and persist `main-window/layout-state-<mode>`.
- Tests use a fake `rsync` executable on `PATH` and sandbox `XDG_CONFIG_HOME`,
  `XDG_STATE_HOME` and `XDG_CACHE_HOME` into a `QTemporaryDir` in both suites;
  no real user settings, profiles or logs are touched (ADR-013). There are
  80 core and 179 UI cases (259) plus the `install` CTest target.
  `tests/bench_large.cpp` is an opt-in large-tree benchmark
  (`-DQT_RSYNC_BUILD_BENCH=ON`), not a CTest test (ADR-008).
  Case names describe behaviour, never implementation language.
