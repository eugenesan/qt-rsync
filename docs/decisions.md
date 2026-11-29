# Architecture decisions (qt-rsync)

These decisions are in force. Changing one should be recorded here with its
reason. The product specification and the research that motivated the port live
in the **qpy-rsync** repository (`docs/design.md`,
`docs/performance-analysis.md`, `native-hybrid/README.md`); they are not copied
here.

## ADR-001 — Qt Widgets, UI built in C++

**Decision.** Use Qt Widgets (`QMainWindow`, `QTableView`, `QTreeView`) with
widgets constructed in C++. Do **not** use QML, Qt meta-object dynamic UI
forms, or `.ui` files.

**Why.** The qpy-rsync native experiment already delivered the full polished UI
this way: `native-hybrid/hybrid.cpp` contained the delegates, panes, overview,
statistics bar, key filters and context-menu scaffolding, and
`native-hybrid/model.hpp` contained the models that scaled to ~1M rows. Rewriting
the UI in QML would discard a tested asset and add a second UI paradigm.
`CMAKE_AUTOUIC` is off; `AUTOMOC` is on.

## ADR-002 — One C++ source of truth

**Decision.** `core::Decisions`, `core::ExecutionPlan` and `model::DataStore`
are the only owners of decision and comparison state. View models are
projections; they never keep a parallel decision table.

**Why.** The dominant maintenance cost in late qpy-rsync was verifying the
Python/native boundary: two decision stores, two selection states, diff
mirroring, generation guards and parity tests. A pure C++ port removes the
boundary entirely. The native `decision_log` becomes ordinary Qt signals
connected to the one store. `DataStore::decisions` is a **derived mirror**
used for row rendering, refreshed by `ComparisonView::syncDecisionsToStore()`
from `core::Decisions`; it is not an owner and must never be edited directly
as a source of truth. The live write route is `TableModel::decision_callback`
→ `ComparisonView::applyDecision` → `core::Decisions` → mirror back.

## ADR-003 — Build: CMake + Ninja, C++20, Qt 6

**Decision.** `CMakeLists.txt` with `find_package(Qt6 COMPONENTS Core Gui
Widgets Test)`, C++20, Ninja via `build.sh`. No qmake, no Python, no nanobind.

**Why.** Matches the toolchain already used by the native experiment and
available on the target machines (Qt 6.10.2, CMake ≥3.20, Ninja, GCC 15).

## ADR-004 — Tests (resolved)

QtTest is the only test suite; the port is complete: **72 core, 120 UI
(192 test functions, excluding `initTestCase`), plus the `install` CTest
target**. CTest has exactly these three targets; the large-tree benchmark is
opt-in (`-DQT_RSYNC_BUILD_BENCH=ON`) and is not a CTest test. Both suites
sandbox XDG config/state/cache into a `QTemporaryDir` and use a fake rsync on
`PATH` (ADR-013). The qpy-rsync pytest suite remains the behavioural oracle —
see `testing.md`. The old phase plan is gone; new behaviour gets a case beside
it.

## ADR-005 — CLI options stay in the GUI process

**Decision.** No separate CLI program. Parse the qpy-rsync GUI launcher options
with `QCommandLineParser` in `src/app/StartupOptions.cpp`; `--version` prints
and exits. `--debug` turns on the single diagnostics setting for one launch
without writing it. `--rsync-path PATH` is a Qt-local override of the
`advanced/rsync_program` setting (CLI wins); it selects the program on *this*
host and is deliberately not rsync's own remote `--rsync-path` option. Every
new option must be added to the parser's `known` list or Qt swallows it.

**Why.** The headless `qpy_rsync/cli.py` was a second entry point with its own
semantics; qt-rsync deliberately has one entry point. The **options** are
preserved, not the second binary.

## ADR-006 — qt-rsync-native paths, no qpy import (resolved)

Paths now use `~/.config/qt-rsync/profiles` (`paths::profilesDirectory()`,
created on first use), `$XDG_CONFIG_HOME/qt-rsync/settingsrc`
(`paths::configSettingsPath()`), `$XDG_STATE_HOME/qt-rsyncstaterc`
(`paths::stateHome()`/`paths::statePath()`; default `~/.local/state`) and
`$XDG_CACHE_HOME/qt-rsync/...`. `Settings::isConfigKey()` widened the config
prefixes to `logging/ sound/ verification/ decisions/ advanced/ tools/
colours/ comparison/backup comparison/filter-directories profile/current_path`;
everything else (`main-window/*`, `comparison/flat-*`) is window state. There
is deliberately **no** import or migration of qpy settings or profiles, and no
base64-encoded values: settings and widget state are plain INI scalars, while
profiles stay JSON.

## ADR-007 — Native experiment lifted, bindings dropped (resolved)

The pure-C++ model/view layer came from qpy-rsync's native experiment; all
nanobind glue, `uintptr_t` QWidget handoffs and binding-specific icon ingestion
were dropped. The measurements and rationale remain in the qpy-rsync repository
(`native-hybrid/README.md`, `native-qt-model/CONCLUSION.md`).

## ADR-008 — No backend abstraction layer

**Decision.** Call `rsync` directly with `QProcess`. No interfaces for swapping
backends, no plugin registry, no dependency injection framework.

**Why.** The abstraction in qpy-rsync existed to support tests and a
hypothetical alternative engine; it added indirection without changing
behaviour. Tests use a fake rsync **executable** on `PATH` instead, and the
opt-in large-tree benchmark (`tests/bench_large.cpp`,
`-DQT_RSYNC_BUILD_BENCH=ON`) drives the real `MainWindow` against that fake
rsync rather than a mock backend. Remote runs are guarded without a runner
layer: the public `core::askpassEnvironment()` sets `ProcessSpec::error` when
no askpass helper or graphical session is present, and
`MainWindow::refuseToStart()` refuses to launch — Compare, Inventory, Verify
and Sync all honour it.

## ADR-009 — Verify lives in the review dialog

**Decision.** Synchronize (F8) opens a wide `SyncDialog` that owns Verify,
Synchronize Now and Cancel; its `Outcome` is `Verified | Mismatch | Failed |
Cancelled`. `verifyRequested`/`stopRequested` call into `MainWindow::verifyPlan`,
which reports through `verificationStarted`/`verificationFinished`. The toolbar
Verify button is gone (F9 opens the profiles menu). `verification/enabled`
(now "Require verification before synchronizing") gates Synchronize Now;
`verification/rsync` additionally runs a second rsync dry run. A mismatch
warns and writes reports but does not block an explicit Sync.

**Why.** Verification belongs to the decision the user is about to execute,
not to a separate toolbar mode. It keeps the reviewed comparison, the command
and the rules visible together; a stoppable check avoids a modal dead end.
qpy has no in-dialog Verify, so this is a Qt-only behaviour.

## ADR-010 — Overview has Visual and Sync modes, not a synced/not-synced split

**Decision.** The checkbox beside Apply filters to directories
(`ActionFilterBar`'s `overview-sync-checkbox`, persisted as
`overview/sync-mode`) switches one plain folder tree between `Visual` (what
the comparison shows, from `DataStore::shown`) and `Sync` (what Synchronize
will do, from `DataStore::sync_class()`). There is no separate "Not synced"
tree. The toggle is **not** a filter and never changes the plan.

**Why.** Keeping one tree preserves expansion/selection and lets
`OverviewModel::update_counts()` recount in place; a second tree required a
full rebuild and duplicate selection state. qpy has no such mode switch.

## ADR-011 — Unchanged rows are not decidable

**Decision.** `core::Decisions::selectable`/`isSelectable` and
`DataStore::decidable`/`changed_below` make unchanged rows carry no decision
checkbox. Every write route — checkbox (`TableModel::decision_callback`),
Space, context menu, overview and model edits — funnels through
`ComparisonView::applyDecision`, which refuses include/exclude on those rows;
Delete on Destination and Exclude via Filter still apply. An unchanged folder
is decidable only while a changed row sits below it.

**Why.** Excluding an unchanged item produced a plan and counts that did not
match what the list showed. qpy's Python view already blocked all unchanged
folders; Qt keeps a folder with changes below excludable, which matches user
intent without hiding real changes.

## ADR-012 — Completion sounds are a user preference

**Decision.** `MainWindow::playCompletionSound`/`playCompletionSoundNow` play
success, warning (verification mismatch) or error at the end of Verify and
Inventory; an inventory that finishes together with its comparison plays only
once. `sound/enabled` defaults to **on** in Settings and in the code.

**Why.** The two long-running runs need an end signal even when the window is
not focused; default-on keeps parity with qpy's feed-back while still being
switchable.

## ADR-013 — XDG-sandboxed tests, opt-in benchmark

**Decision.** Both QtTest suites redirect `XDG_CONFIG_HOME`, `XDG_STATE_HOME`
and `XDG_CACHE_HOME` into a `QTemporaryDir` and prepend a fake rsync to `PATH`;
the large-tree benchmark requires `-DQT_RSYNC_BUILD_BENCH=ON` and stays out of
CTest. Offscreen tests need no X server; real Askpass prompts need `DISPLAY`
(or `WAYLAND_DISPLAY`).

**Why.** Earlier UI cases read and wrote the user's live profile, lock and
log, so results depended on local settings and could corrupt them. Sandboxing
makes the suite deterministic and safe. The benchmark allocates hundreds of
thousands of rows, so it must never run as part of a normal `ctest`.
