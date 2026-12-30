# qt-rsync — new-session bootstrap prompt

## 0. How to use this

Copy this prompt verbatim into a **fresh session** whose working directory is
`/home/user/Develop/src/qt-rsync`. It contains everything needed to continue
development without access to the earlier qpy-rsync sessions. The canonical
copy lives in the repository at `docs/bootstrap.md` so it survives reboots
and /tmp cleanup.

## 1. Project identity and constraints

- **qt-rsync** is a pure **Qt 6 / C++20 Widgets** graphical frontend for
  `rsync`; it is a direct port of **qpy-rsync** (PySide6/Python) at
  `/home/user/Develop/src/qpy-rsync`.
- Single source of truth: one C++ core decision store / comparison dataset;
  the Qt item models only project it. No Python runtime, no QML, no `.ui`
  files, no second internal state, no Python↔C++ bridge.
- Version: `0.4.5`, released `2026-12-30` (`CMakeLists.txt`,
  `debian/changelog`, `CHANGELOG.md`; git tag pending). That release adds
  --fuzzy-tree-extended and opt-in --fuzzy-tree-link with staged remote
  fallback, a three-way whole-file selector, the redesigned profile editor
  with an Enable backups switch, overlapping-operation guards, compare
  cancellation through listing phases, raw-log and live-viewer start/finish
  markers, and docked live-output focus/prompt fixes. It also adds the
  scrollable Markdown How-To (F1 and `-h`/`-help`/`--help`), `--profile`
  base-profile selection and the Default profile menu entry, plus disabled
  empty backups and Save-to-profile-log for live output. qpy-rsync `0.4.5` is
  the behavioural oracle.
- **Never push** unless the user explicitly approves — keep all work local.
- **Do not repack `.deb` files on every iteration** — package rebuilds only at
  release milestones, when the user asks.
- qpy-rsync is the **behavioural oracle** for porting: compare outcomes for
  the same fixture, not test structure. Test names must remain neutral
  (no Python/C++ implementation details in the name).
- Settings/state must be plain human-editable INI values — **no b64 anywhere**.
  No settings/profile import/migration from qpy into Qt. Profiles stay JSON.
- **Pre-1.x releases are unstable: no settings/profile migration or legacy
  compatibility is provided. Legacy keys/formats are ignored; do not add shims
  for them.**
- State at hand-off: `master` is the `0.4.5` release (tag pending);
  nothing has been pushed.
  Exact revisions, branch names and ahead/behind counts are a snapshot
  in the appendix; re-check them with `git` before relying on them. Debian
  packages are built only at release milestones and appear in
  `/home/user/Develop/src/*.deb`.

## 2. Commands

```sh
export QT_RSYNC_BUILD_DIR=/home/user/Develop/src/qt-rsync/build

# Build (no Python involved) and build + full QtTest suite
./build.sh
./test.sh                       # configure, build, then ctest (offscreen)
./build.sh --build-dir /tmp/qt-rsync-check   # argument wins over the env var
./test.sh --build-dir /tmp/qt-rsync-check

# CTest: exactly core (73), ui (134) and install
ctest --test-dir "$QT_RSYNC_BUILD_DIR" --output-on-failure

# Single test / list functions
QT_QPA_PLATFORM=offscreen "$QT_RSYNC_BUILD_DIR/tests/core_tests" <FunctionName>
QT_QPA_PLATFORM=offscreen "$QT_RSYNC_BUILD_DIR/tests/ui_tests" <FunctionName>
QT_QPA_PLATFORM=offscreen "$QT_RSYNC_BUILD_DIR/tests/ui_tests" -functions

# Opt-in large-tree benchmark (NOT in CTest; use a Release build)
cmake -S . -B "$QT_RSYNC_BUILD_DIR" -G Ninja -DCMAKE_BUILD_TYPE=Release -DQT_RSYNC_BUILD_BENCH=ON
cmake --build "$QT_RSYNC_BUILD_DIR"
QT_QPA_PLATFORM=offscreen "$QT_RSYNC_BUILD_DIR/tests/bench_large" [items]
# env: QT_RSYNC_BENCH_PERF=1, QT_RSYNC_BENCH_CORE_ONLY=1, QT_RSYNC_BENCH_GUI_LOAD_MS=N
```

Both scripts default to `/tmp/opencode/qt-rsync-build` when
`QT_RSYNC_BUILD_DIR` is unset, so always set it explicitly here. `--build-dir
PATH` (also `--build-dir=PATH` or a bare first path) overrides that variable;
all other arguments go to CMake. For the manual SSH-auth regression (no agent,
no askpass helper on PATH) see `docs/testing.md` → "Testing SSH authentication
without agent/askpass".

- Toolchain: Qt 6.4+ (system here is 6.10.2), GCC 15.2, CMake ≥3.20, Ninja. C++20, AUTOMOC,
  AUTORCC, AUTOUIC **off**. GUI tests use `QT_QPA_PLATFORM=offscreen`.
- X11 / KDE notes: no style is forced — `app::run` deliberately leaves the
  platform style alone, so under KDE the app inherits Breeze and its palette
  (only the tooltip proxy style is installed). Automated tests run offscreen
  and need no X server. Interacting with the real GUI needs `DISPLAY=:50` or
  `DISPLAY=:0` (with `xdotool`). Remote runs work headlessly with a passwordless
  key or ssh-agent; no askpass helper or display is required, and interactive
  password prompting is not implemented (ADR-014).
  Menu QActions keep their shortcuts so KDE's global menu can display them;
  window-level `QShortcut`s duplicate the keys for actual delivery.
- User runs the app from an NFS mount `~/Develop/src-nuc7.remote` mapped to
  local `~/Develop/src`. Stale binaries were once caused by NFS caching; if a
  newly built binary appears old, remount with
  `mount -o remount,nofacache,noac`.
- qpy reference suite (never run inside Qt work unless asked):
  `cd /home/user/Develop/src/qpy-rsync && QT_QPA_PLATFORM=offscreen PYTHONPATH=src /usr/bin/python3 -m pytest tests/unit -q -p no:cacheprovider`

## 3. Architecture and code map

### Read this first

`docs/code-map.md` is the authoritative file/class/function index. Highlights:

- `src/main.cpp` → `app::run` (`src/app/Application.cpp`) owns QApplication setup,
  CLI parsing, tooltip proxy style, window icon, then `MainWindow`.
- `src/core/` is pure domain logic: `Parser` (rsync lines), `Command` (argv,
  SSH/setsid), `Filter` (rules), `Profile` (endpoints/validation/fingerprint),
  `Decision` (single decision store), `Plan` (sync rules/summaries),
  `Storage` (settings + JSON profiles + locks), `ExternalTools`, `Perf`.
- `src/model/DataStore.h` is a 1600-line **header-only** store lifted from
  qpy's native experiment (`DataStore.cpp` is a stub). It deliberately keeps
  `snake_case`; do not "fix" its style. `TableModel` (one per pane) and
  `OverviewModel` project the one store. `loadChanges()` is the core→view bridge.
- `src/ui/MainWindow.cpp` is the application controller (pimpl `Private`). Its
  constructor is ~1100 lines; use `docs/code-map.md` to navigate by section.
  Compare/verify/sync flows, journal, preview, progress, profiles, settings
  debounce and all QShortcuts live here.
- `src/ui/ComparisonView.cpp` owns three linked `QTableView`s and decision
  handling; `ActionFilterBar.cpp` owns view-only filter checkboxes and
  Alt/Ctrl+1..9; `OverviewPane.cpp` + `StatsBar.cpp` own the folder overview;
  `NativeDelegate/DecisionDelegate/TreeDelegate` paint trees and checkboxes;
  dialogs: Settings, ProfileEditor, Sync, UseAsLocation, LockedProfile,
  FilterEditorWidget; `Icons.cpp` builds procedural and themed icons.
- Tests: `tests/test_core.cpp` (80 cases) and `tests/test_ui.cpp` (162 cases)
  — 259 test functions excluding `initTestCase` — plus the `install` CTest
  target. Both suites sandbox XDG config/state/cache into a `QTemporaryDir`
  and use a fake rsync on `PATH`. `tests/bench_large.cpp` is an opt-in
  large-tree benchmark (`-DQT_RSYNC_BUILD_BENCH=ON`), not in CTest
  (see `testing.md`).

### Key architecture patterns

- ADR-002 single source of truth: `core::Decisions` owns decisions;
  `model::DataStore` and the Qt item models are projections.
  `ComparisonView::syncDecisionsToStore()` mirrors the owner into
  `DataStore::decisions` — that array is derived, never a second owner. Write
  route: `TableModel::decision_callback` → `ComparisonView::applyDecision` →
  `core::Decisions` → mirror back. There is no `g_decision_hook`.
- Qt custom roles: `UserRole` = path, `+20` share, `+21` depth, `+22` collapsed,
  `+23` isDir, `+24` decision.
- Menu QActions **carry** their shortcuts (so KDE's global menu shows them);
  window-level `QShortcut`s duplicate the keys because that global menu does
  not deliver them reliably. `menusAndShortcutsAreWired` and
  `menuActionsShowTheirShortcuts` pin this down.
- Settings are two INI backends split by `Settings::isConfigKey()` prefix
  (`logging/ sound/ search/ sizes/ verification/ decisions/ advanced/ tools/
  colours/ comparison/backup comparison/filter-directories overview/
  profile/current_path` are config; `main-window/*` and `dialogs/*` are state
  at `$XDG_STATE_HOME/qt-rsyncstaterc`); writes are debounced 1 s via
  `queueSetting()`/`flushSettings()`. Session/rsync logs are
  `<profile>-journal.log` / `<profile>-rsync.log` in the XDG cache; the raw
  log needs `logging/enabled` and its own `logging/rsync_output` checkbox,
  frames each run with `[qt-rsync:<run>:start] <timestamp>` and
  `[qt-rsync:<run>:finish] <timestamp> [finished in X.XXs]` lines; temporary
  rules, spools, diff staging and reports live in one `qt-rsync.<PID>`
  directory under the system temp path and are removed at window destruction
  (ADR-015). No old filenames or keys are read.
- Layout modes `normal | focus | wide` reparent the overview between splitters
  and persist per-mode state.
- The overview has two independent-of-filter modes (Visual/Sync,
  `overview/sync-mode`): `Visual` classifies via `DataStore::shown`, `Sync`
  via `DataStore::sync_class()`; there is no "Not synced" tree.
- Verify is owned by the review dialog (`SyncDialog`, Synchronize/F8); its
  `verifyRequested`/`stopRequested` drive `MainWindow::verifyPlan`. Unchanged
  rows are not decidable (`Decisions::selectable`, `DataStore::decidable`),
  and completion sounds are gated by `sound/enabled` (default off).

## 4. Remaining parity / tasks needing qpy context

### Intentional differences / explicit N/A — do not "port" these

- No headless CLI: qpy `cli.py` JSON compare output and rsync exit propagation
  are N/A (ADR-005).
- No process-runner abstraction or askpass helper search: Qt uses `QProcess`
  directly (ADR-008/014). `core::askpassEnvironment()` passes through a valid
  user-supplied `SSH_ASKPASS` and session variables but never refuses a remote
  run. `MainWindow::refuseToStart()` remains only for an invalid rsync program.
- No qpy settings/profile import, no base64, no `DataStore::load_binary()` QPYN
  dump; no dual Python/native view or `QPY_PYTHON_VIEW` switch.
- Byte-size columns 9/10 hidden by default in Qt.
- Narrow saved-header restoration and pixel-exact profile-editor screenshots
  replaced by widget round-trips.
- `QPY_RSYNC_PERF_LOG` is qpy-only; Qt writes timings to session log/stderr.
- Recent profiles ordered by mtime in Qt, by access time in qpy.

### Formerly unported behaviour (all 17 resolved)

Ported with QtTest cases during the earlier porting work, the
inventory-settings work and the Nov 2026 UI/optimization cycle.
Where Qt deliberately differs from qpy:

1. **Backup directory inspection** — `core::inspectBackupDirectory`
   (Profile.cpp); journaled once per distinct message by
   `MainWindow::updateBackupStatus` (load, startup options, profile edits,
   before Sync), with the backup validation messages in front.
2. **Diff tool resolution** — `core::resolveDiffTool` (ExternalTools.cpp)
   when the first Tools row's command (`tools/diff/command`, formerly
   `tools/diff-command`) is empty. That row is fixed, allows directories,
   and shares the Name/Command/Options/Enabled/Directories columns with the
   external tools.
3. **Inventory advanced flags** — `inventory_preload` starts the source
   listing with the destination metadata listing. `dest_metadata_two_pass`
   adds an unfiltered listing only for changed paths the filtered one
   missed. **Difference:** qpy's default is one *unfiltered* listing; Qt
   keeps one *filtered* listing (faster with large excludes, and the cache
   also feeds the unchanged items, where excluded objects must not appear).
4. **Strict parse contract** — `ParseResult::error`/`errorLine`; Compare and
   Verify fail with "line N: reason". Lines also end at `\r`.
   **Difference:** a progress update glued in front of a record (rsync
   prints deletions that way with a remote source) is stripped and the
   record kept; qpy rejects that line.
5. **Verification gating** — `MainWindow::verifyPlan`/`finishVerification`.
   **Difference:** after a mismatch the Sync button stays enabled, as the
   dialog says (qpy disabled it).
6. **Overview "Use as Source/Destination"** — `OverviewPane::useAsLocationRequested`.
7. **Sync confirmation details** — `SyncDialog(…, verified, secondDryRun)`;
   the note distinguishes a second dry run from a check against the
   reviewed comparison (qpy always said "second dry run").
8. **SSH environment, no headless guard** — `core::askpassEnvironment`,
   `MainWindow::refuseToStart`. Passwordless keys/ssh-agent work headlessly;
   no askpass helper is searched for and no display is required (ADR-014).
   Only an invalid rsync program sets `ProcessSpec::error`.
9. **Metadata watchdog** — `metadata-watchdog` QTimer, 60 s *without output*
   (qpy: 60 s total).
10. **Missing local directory checks** — `missingLocalDirectories`,
    `warnMissingLocalDirectories`, `openLocationDirectory`. As in qpy, a
    Destination folder must exist before Compare.
11. **Tool placeholder warning** — `tool-placeholder-warning` label.
12. **Execution gate state machine** — not ported (the `stale`, `verified`,
    `planDirty` flags stay); the transitions are covered by
    `verificationFollowsDecisionsAndStaleness`.
13. **Session log timestamp** — `MainWindow::sessionLogTimestamp`.
14. **Settings section API** — `SettingsDialog::showSection`.
15. **Profiles directory creation** — `paths::profilesDirectory()` creates it.
16. **Empty action colour** — stays unchecked in SettingsDialog.

Found later (qpy's Python view has it, its hybrid view, the one Qt was
ported from, does not):

17. **Unchanged items are not decidable** — `DataStore::decidable`: no
    checkbox, and `ComparisonView::applyDecision` ignores include/exclude
    from every route (checkbox, Space, context menu, overview, model edits);
    Delete on Destination still applies. An unchanged folder is decidable
    only while a changed row sits below it (`DataStore::changed_below`).
    `Decisions::reconcile` drops an include/exclude left on an unchanged
    item with no changed row below. **Difference:** qpy's Python view
    blocks every unchanged folder; Qt keeps one with changes below
    excludable.

Also ported: the conflict review filter (`DataStore::conflict`,
`conflicts_only`; `ComparisonView::setConflictsVisible`,
`acceptDefaultsForConflicts`), shown only with `decisions/detect-inherited`.

Nov 28 2026 cycle, also resolved (these are Qt-only where qpy has no
equivalent, so there is no qpy case to port for them):

18. **Verification owned by the review dialog** — `SyncDialog::{Outcome,
    setVerification, verificationStarted, verificationFinished,
    verifyRequested, stopRequested}` with `MainWindow::verifyPlan`,
    `finishVerification` and `writeMismatchReports`. `verification/enabled`
    gates Synchronize Now; `verification/rsync` adds a second rsync dry run;
    a running check can be stopped; a mismatch warns but does not block Sync.
    Keys in use across the ported settings work: `sound/enabled` (new this
    cycle, default on), `overview/sync-mode` (new this cycle),
    `verification/enabled`/`verification/rsync`,
    `advanced/inventory_preload`, `advanced/dest_metadata_two_pass`,
    `logging/rsync_output` plus its `logging/rsync_compare`,
    `logging/rsync_metadata`, `logging/rsync_synchronization` and
    `logging/rsync_verification` run selections (all require
    `logging/enabled`; ADR-009/012/015).
19. **Overview Visual/Sync modes** — `OverviewModel::Mode`, one plain tree;
    `Visual` counts `DataStore::shown` (including excluded rows), `Sync`
    counts `DataStore::sync_class()` (including what filters hide), with no
    "Not synced" tree. The `overview-sync-checkbox` is a view mode, not a
    filter (ADR-010).
20. **Completion sounds** — `MainWindow::playCompletionSound`/
    `playCompletionSoundNow` for Verify and Inventory, once per operation.
21. **Preserve/Inventory indicators** — `Icons::checkedIcon`/`badgedIcon`;
    a green check shows the switch is on, a blue badge shows the current
    comparison carries preserved decisions or an inventory. Preserve keeps
    undo/redo steps across a re-compare (ADR-012).
22. **Unchanged rows not decidable / hidden empty folders** — see item 17;
    `DataStore::changed_below` and excluding folders whose only changes are
    hidden completed this cycle (ADR-011).
23. **Menus show shortcuts again** — QActions carry keys; window
    `QShortcut`s duplicate them for KDE's global menu. F8 is Synchronize,
    F3 opens the profiles menu (ADR-009).
24. **Strict parser and other optimizations** — records glued to a progress
    update are kept, compare builds only the plan summary, decisions resolve
    through `Decisions::KeyIndex` in one pass, the view takes column storage
    by move, the overview recounts in place, and rsync stdout is spooled to a
    file; see `CHANGELOG.md`, `0.3.0 — 2026-11-28`, for the measurements.

### Genuine remaining coverage gaps (qpy test is the oracle)

- `test_execution_plan.py`: **incremental fingerprint equals full rebuild** —
  Qt pins the signature values (`planSignaturesAreStable`,
  `quickPlanSummaryMatchesFullPlan`) instead of asserting the equivalence.
- `test_icons.py` (3): **themed-icon preference** has no pixel test; icon
  behaviour is checked through roles, badges and valid-image checks only.
- `test_filter_editor_delegate.py`: **line-number gutter repaint on long lines**
  has no dedicated Qt case (rule preview and validation do).
- `test_profile_editor.py`: **pixel-exact profile screenshots** are deliberately
  replaced by widget round-trips (`dialogRoundTripsCoverPortedFields`), so no
  pixel reference exists.

Former gaps now covered: transfer progress kept out of the journal and parse
timing (including a crashed run) are covered by journal/staleness/crash UI
cases; rule preview defaults and validation by `filterEditorValidatesAndListsRules`;
backup browse/open warnings by `missingLocalDirectoriesAreRefused`; command
preview growth by `commandPreviewIsTemporaryJournalEntry`; cached/following
search rows indirectly by `escapeClearsSearchAndSearchSelectionReplaces` and
`pathFiltersAndGlobsMatchVisibleRows`. Service-level modules
(`test_compare_service.py`, `test_inventory_service.py`, `test_sync_service.py`,
`test_action_colours.py`, `test_plain_settings.py`, `test_profile_store.py`,
`test_convert_profiles.py`, `test_filter_settings.py`, `test_backup_settings.py`,
`test_models.py`, `test_workflow_state.py`) now have core/UI cases or dedicated
round-trips; see `docs/testing.md`.

### qpy test modules with no Qt test at all (N/A by design)

`test_cli.py`, `test_process_runner_contract.py`, `test_process_environment.py`,
`test_perf_log.py`, `test_hybrid_parity.py`, `test_native_hybrid.py`,
`test_sync_smoke_runner.py`, `test_sync_test_scripts.py`.

### qpy technical details available only in the qpy checkout

- `docs/design.md` — full product spec: endpoint/SSH + askpass discovery (§5),
  filters and "Delete on Destination" (§6), backups (§7), rsync options (§8),
  **profile JSON and all settings keys/formats (§9)**, journal model (§10),
  external-tool placeholders and diff-tool resolution (§11), security (§13).
- `docs/debugging.md` — `QPY_RSYNC_DEBUG`, probes, `QPY_RSYNC_PERF_LOG`, the
  `|qpy-rsync|` field-separator ambiguity rule.
- `native-hybrid/` and `native-qt-model/` — source of the lifted C++
  `DataStore.h`, measurements and why nanobind bindings were dropped.
- Removed-from-Qt-but-still-in-qpy research: `docs/performance-analysis.md`,
  `plan-profiling.md`, `python-tuning-plan.md`, `cpp-extension-analysis.md`,
  `cpp-qt-conversion-analysis.md`, `roadmap.md`, `installation.md`.
- `tools/SYNC-SMOKE-TESTS.md` and `tools/run-sync-smoke-test.sh` — real-tree
  remote sync safety procedure referenced by Qt's `docs/testing.md`.
- `src/qpy_rsync/services/` and `backend/process_runner.py` — semantics with no
  Qt equivalent layer; needed for service-level parity and process contracts.

## 5. Documentation set and cleanup rationale

### Retained (minimal set)

- `docs/code-map.md` — file/class/function lookup guide (new).
- `docs/decisions.md` — ADR-001/002/003/005/008 in force; ADR-004/006/007 are
  "resolved" notes; ADR-006 records XDG paths (including
  `$XDG_STATE_HOME/qt-rsyncstaterc`) with no qpy import, no legacy shims and no
  base64; ADR-008 records direct QProcess + fake-rsync tests and the opt-in
  benchmark. ADR-009..013 cover in-dialog verification, overview Visual/Sync,
  undecidable unchanged rows, completion sounds and sandboxing. ADR-014 records
  the passwordless-key-only SSH model and future askpass/terminal options.
  ADR-015 records the log/temp layout: profile-derived `-journal.log` and
  `-rsync.log` in the XDG cache, and one PID temp root for rules, spools,
  diff staging and mismatch reports. ADR-016 records the optional patched-rsync
  `--fuzzy-tree` support: sync-only per-profile option, one-retry fallback
  and a post-sync advisory aggregate.
- `docs/testing.md` — commands, oracle strategy, current 259-case status
  (80 core, 179 UI) plus `install`, sandboxing, deliberate N/A differences,
  diagnostics, benchmark, optional patched-rsync integration and remote smoke
  safety.
- `README.md` — user guide with CLI example, Files and locations, Remote
  hosts, Development and debugging, Troubleshooting, a "Differences from
  qpy-rsync" section, and a documentation table pointing to qpy-rsync's
  `design.md`, `installation.md`, `debugging.md`, `performance-analysis.md`,
  `native-hybrid/README.md` and `native-qt-model/CONCLUSION.md`.
- `docs/fuzzy-tree-gui-testing.md` — step-by-step X11 smoke test for the
  optional patched-rsync `--fuzzy-tree`; mirrors §8 of the rsync fork's
  extensive-testing plan.
- `docs/bootstrap.md` — this prompt; the hand-off for a new session.
- `CHANGELOG.md` — full change history.

### Deleted as historical/obsolete (15 files)

Byte-for-byte or near copies of qpy-rsync research that no longer applies to a
shipped pure-C++ port: `cpp-extension-analysis.md`,
`cpp-qt-conversion-analysis.md`, `native-Qt-model-experiment-plan.md`,
`native-qt-model-conclusion.md`, `hybrid-view-notes.md`, `hybrid-view-plan.md`,
`performance-analysis.md`, `plan-profiling.md`, `python-tuning-plan.md`,
`roadmap.md`. Completed/stale qt plans: `port-plan.md` (wrong case counts and
"remaining work"), `test-port-plan.md` (batch history; its N/A list and rules
were merged into testing.md). Stale one-off artefacts: `FIRST-REMOTE-RUN.md`
(claimed qpy settings were imported — explicitly false), `cli.md` (merged into
README), `design.md` (old Python spec; newer qpy version is authoritative).

All of those can be read in the qpy-rsync source tree if ever needed. The reasons
for each removal are summarised above.

## 6. Conventions a maintainer must preserve

- qpy is the behavioural oracle; port one representative case per C++ rule,
  assert identical outcomes for the same fixture, use neutral names.
- Profiles are JSON; settings/state are plain INI scalars — no b64, no qpy
  import/migration and no legacy shims. An unsupported `schema_version` or
  unparseable JSON only journals a line in `MainWindow::applyLoadedProfile`;
  no field is converted, auto-saved or otherwise changed. `--dir-pair`,
  `--profile`, `--backup`, `--mode`, `--compare`, `--no-log-file`,
  `--rsync-path`, `--debug`, `--version`, `--help` are the CLI (`--help`,
  `-help` and `-h` show the scrollable Markdown How-To dialog);
  `--profile`/`-profile`/`-p` selects the base profile and launch overrides
  apply to an isolated temporary copy. Profiles → Default profile loads or
  creates `default.json`. `--log-file` and
  `logging/file` are gone; `--no-log-file` disables both persistent logs for
  one launch. `--debug`
  enables the one diagnostics setting for one launch without writing settings; the retired second checkbox and its
  `logging/debug` key are not used. `--rsync-path` and
  `advanced/rsync_program` select the **local** executable (CLI wins); core
  command builders take it as a trailing argument
  and never read `QSettings`, and remote runs replace only the argv token after
  `setsid --wait`.
- Fuzzy bases are per-profile options in Edit Profile → Transfer options:
  Off (default), `--fuzzy`, `--fuzzy-tree` or Both, plus the opt-in
  `--fuzzy-tree-link` checkbox (inode sharing, disabled without tree
  matching). Tree matching prefers `--fuzzy-tree-link` over
  `--fuzzy-tree-extended` over plain `--fuzzy-tree`, always adds
  `--info=copy1`. Whole-file is a separate three-way choice: Auto adds
  neither flag, Whole file adds `--whole-file`, and Force delta adds
  `--no-whole-file`; legacy `whole_file` booleans migrate (true → Whole
  file, false → Auto). Starting Compare, Verify or Synchronize is refused
  while another operation is running or paused. The startup journal reports all three
  local capabilities, and remote rejection steps down link → extended and
  then drops tree matching instead of using upstream 3.5.3's limited
  baseline (including its receiver-filter refusal), once per stage
  (ADR-016). Compare and Verify check the remote receiver before sync; no
  pre-sync saving is estimated.
- Profile editor Options layout: the first group is Sync; transfer
  checkboxes are arranged in a two-column grid at the top; Copy symlinks is
  on the Preservation tab; the fuzzy hint is a short summary with detailed
  dropdown and per-option tooltips. Backups can be disabled while keeping
  the backup directory path via the enabled flag; an empty backup path loads
  and saves with the flag off, including new and reset profiles.
- Remote runs require passwordless keys or an ssh-agent with pre-accepted host
  keys; no askpass helper is searched for, interactive passwords and encrypted
  keys are unsupported, and terminal mode is not implemented — never use
  `sshpass` (ADR-014).
- Filter checkboxes are view-only; they never change the plan or rsync command.
  The overview Sync-view toggle is a **view mode**, not a filter.
- Unchanged files are not decidable: no checkbox, and every write route is
  refused by `applyDecision`; only Delete on Destination still applies. An
  unchanged folder with a changed row below is decidable.
- Verify belongs to the F8 review dialog, not a toolbar button; F3 opens the
  profiles menu. `verification/enabled` gates Synchronize Now,
  `verification/rsync` adds a second dry run.
- `sound/enabled` defaults to off; Preserve/Inventory show their on state with
  a green check and their effect with a blue badge, never a pressed look.
- The large-tree benchmark is opt-in (`-DQT_RSYNC_BUILD_BENCH=ON`) and stays
  out of CTest; use a Release build. Menus show their shortcuts again.
- Ctrl+1 inverts "only excluded"; Ctrl+S/D/N/W focus panes; Ctrl+[/] focus the
  location edits; Alt/Ctrl+1..9 are application-wide filter shortcuts;
  Ctrl+G/Ctrl+Shift+G step search results.
- Build/test with the commands in §2; commit locally after every change; update
  `CHANGELOG.md`, `debian/changelog` and the case counts in `docs/testing.md`,
  `docs/decisions.md` and this file when cases change.
- Never push; never repack .deb files except at release milestones.
- Code-map and testing.md are the only docs that maintainers need day to day;
  this file is the self-contained hand-off.

## 7. Where to look in qpy-rsync when porting behaviour

qpy source tree: `/home/user/Develop/src/qpy-rsync` (release `0.4.1`; exact
revision in the appendix).

- `src/qpy_rsync/gui/main_window.py` — application controller; compare/verify/
  sync flows, journal, progress, profile prompts, shortcuts, stale state.
- `src/qpy_rsync/gui/flat_comparison_view.py` — three linked panes, search,
  folding, context menus, per-pane models and delegates.
- `src/qpy_rsync/gui/flat_change_model.py` — Python view model (the C++
  `DataStore.h` corresponds to the native-hybrid model, not this one).
- `src/qpy_rsync/gui/action_filters.py` — filter checkboxes and inversion.
- `src/qpy_rsync/gui/overview.py`, `stats bar` — overview semantics. qpy has
  no Visual/Sync mode switch; those two modes are Qt-only.
- `src/qpy_rsync/services/sounds.py` — completion-sound semantics behind
  `MainWindow::playCompletionSound` and `sound/enabled`.
- `src/qpy_rsync/gui/sync_confirmation.py` — review-dialog note text
  (`verified` vs `selected`); qpy has no in-dialog Verify, so the gating and
  stoppable Verify in `SyncDialog` are Qt-only.
- `src/qpy_rsync/backend/{rsync_command.py,rsync_parser.py,rsync_filters.py,
  decision_filters.py,execution_plan.py}` — core rule equivalents of
  `src/core/{Command,Parser,Filter,Plan}.cpp`.
- `src/qpy_rsync/storage/{settings.py,profile_store.py,plain_state.py}` —
  settings/profile formats; `native-hybrid/` is the source of the lifted C++
  model/view code and holds the historical measurements.
- `tests/unit/` — the behavioural oracle; `test_hybrid_parity.py` documents
  pure-Python vs native-view equivalence and is the best guide for the C++
  store. Never copy Python test structure literally.

## 8. Session hand-off checklist

- Before editing, check live git state with `git status -sb`,
  `git log --oneline -5` and `git describe --tags --always`.
- After any source change: build, run `./test.sh`, commit locally with a clear
  message, update `CHANGELOG.md` / `debian/changelog` and the case counts in
  `docs/testing.md`, `docs/decisions.md` and this file when behaviour or test
  counts change.
- Do not push; do not repack Debian packages unless the user asks.
- When a behaviour is missing, inspect qpy first (`/home/user/Develop/src/qpy-rsync/src/qpy_rsync/...`),
  then implement the Qt equivalent and add a QtTest case named for the
  behaviour, not the implementation.

## 9. Appendix — machine-readable session state (snapshot)

Snapshot only; re-check with `git status -sb`, `git log --oneline -5` and
`git describe --tags --always` before relying on any value below.

```text
qt-rsync:
  path:      /home/user/Develop/src/qt-rsync
  branch:    master
  HEAD:      (snapshot; re-check with git log --oneline -1; release tag: 0.4.5 pending)
  describe:  (snapshot; re-check with git describe --tags --always)
  upstream:  origin/master [ahead, nothing pushed]
  branches:  master-b4-cc, master-b4-split, master-cc, master-cc-orig
  tags:      0.2.0, 0.2.1, 0.2.2-b4-cc, 0.2.9-cc-s1, 0.3.2, 0.4.0, 0.4.1, 0.4.2

qpy-rsync (behavioural oracle):
  path:    /home/user/Develop/src/qpy-rsync
  branch:  main
  HEAD:    85a1ac3
  version: 0.4.5
  docs:    docs/qt-backport-queue.md added in two doc-only commits after a77134f
```
