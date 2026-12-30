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

QtTest is the only test suite; the port is complete: **80 core, 179 UI
(259 test functions, excluding `initTestCase`), plus the `install` CTest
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
(`paths::stateHome()`/`paths::settingsPath()`; default `~/.local/state`) and
`$XDG_CACHE_HOME/qt-rsync/...`. `Settings::isConfigKey()` widened the config
prefixes to `logging/ sound/ search/ sizes/ verification/ decisions/ advanced/
tools/ colours/ comparison/backup comparison/filter-directories overview/
profile/current_path`; everything else (`main-window/*`, `dialogs/*`) is
window/session state. There
is deliberately **no** import or migration of qpy settings or profiles, no
legacy-key or old-format shims, and no base64-encoded values: settings and
widget state are plain INI scalars, while profiles stay JSON. Pre-1.x releases
are unstable, so their settings/profiles are ignored rather than upgraded.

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
rsync rather than a mock backend. `MainWindow::refuseToStart()` still refuses a
spec with an error, but only an invalid rsync program sets one (see ADR-014);
remote runs need no guard, askpass search or runner layer.

## ADR-009 — Verify lives in the review dialog

**Decision.** Synchronize (F8) opens a wide `SyncDialog` that owns Verify,
Synchronize Now and Cancel; its `Outcome` is `Verified | Mismatch | Failed |
Cancelled`. `verifyRequested`/`stopRequested` call into `MainWindow::verifyPlan`,
which reports through `verificationStarted`/`verificationFinished`. The toolbar
Verify button is gone (F3 opens the profiles menu). `verification/enabled`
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
CTest. Offscreen tests need no X server; remote runs are tested with fake rsync
and need neither a helper nor a display (ADR-014).

**Why.** Earlier UI cases read and wrote the user's live profile, lock and
log, so results depended on local settings and could corrupt them. Sandboxing
makes the suite deterministic and safe. The benchmark allocates hundreds of
thousands of rows, so it must never run as part of a normal `ctest`.

## ADR-014 — SSH authentication model (current and future)

**Current model.** Remote endpoints are plain `rsync -e ssh` runs. The user
must have a **passwordless key or a running ssh-agent**, must have pre-accepted
the host key, and the host must run sshd with a usable remote rsync. Encrypted
keys and interactive password prompts are **not supported**; a terminal-
interactive mode is **not implemented**. Direct evidence: with a passwordless
key, `SSH_AUTH_SOCK` unset and no askpass helper on `PATH`, plain
`rsync --dry-run -e 'env DISPLAY=:50 ssh' local/ localhost:/dst/` succeeds.
`core::askpassEnvironment()` therefore only passes through a valid
user-supplied `SSH_ASKPASS` and forwards non-empty session variables; it never
searches for a helper, never sets `SSH_ASKPASS_REQUIRE=force` (that would force
prompts for unrelated keys), never forwards `QT_QPA_PLATFORM`, and never sets
an error. `ProcessSpec::error` is reserved for rsync-program validation.

**Future options (not implemented).**

1. **In-app askpass mode.** Re-exec the same binary with a hidden flag or an
   internal environment marker so it acts as the askpass helper, rather than
   depending on an external graphical helper. The marker must not leak into
   unrelated ssh invocations.
2. **Terminal-interactive mode.** Launch a local PTY through a terminal
   emulator (`xterm -e helper`) whose helper `dup2`s stdout/stderr into the
   rsync spool files and writes the process exit code to a small status file
   that Qt polls, so progress and completion remain observable. `setsid` must
   be omitted for this mode or the terminal loses control of the PTY; `ssh -tt`
   is wrong because it allocates a *remote* TTY and corrupts rsync's protocol.
   **Never** use `sshpass`: it exposes passwords in argv and is not supported.

Neither future mode changes the current passwordless-key-only behaviour.

## ADR-015 — Log and temporary file layout

**Decision.** Persistent logs live in `$XDG_CACHE_HOME/qt-rsync` under a
sanitized profile basename: `<profile>-journal.log` for the session journal
and `<profile>-rsync.log` for raw rsync output. The journal path is no longer
configurable (`logging/file` and `--log-file` are removed). `logging/enabled`
gates both logs: `logging/rsync_output` is a separate Logging-tab checkbox but
only takes effect while session logging is on. Its sub-options select Compare,
destination metadata, Synchronization and Verification. The review dialog can
enable raw rsync logging temporarily for one run without changing settings;
that temporary mode logs its dry run regardless of the run selection. Raw
each run is framed by a `[qt-rsync:<run>:start] <timestamp>` line and a
`[qt-rsync:<run>:finish] <timestamp> [finished in X.XXs]` line, with a
blank-line separation; the rsync lines themselves are unprefixed. The live
tail window prints the same start/finish markers instead of a `--- Complete ---`
line. The size warning triggers on the combined size while naming each file's
size.

Every other transient file lives in one flat directory,
`<QDir::tempPath()>/qt-rsync.<PID>/`, created in the `MainWindow` constructor
and removed recursively in its destructor. It holds `plan.rules`, one
`rsync-<n>` stdout spool per rsync run, `diff/<filename>` staging directories
and verification reports named `<profile>-<purpose>-<timestamp>.txt` with
purpose `report`, `plan`, `comparison` or `rsync`. Reports are temporary:
"Show Details..." opens them while the app runs, then they disappear at exit.
The PID makes the directory unique, so no random `XXXXXX` suffix is used.

**Why.** Scattered `QTemporaryFile`/`QTemporaryDir` instances and an override
log path made files hard to find and left stray reports in the XDG cache. One
per-process directory makes lifecycle and ownership explicit, and deriving all
names from one sanitized profile basename makes the logs and reports easy to
correlate. Raw rsync output can be much larger than the journal, so it is a
separate opt-in, but it shares the journal's lifetime and profile name; the
review-dialog override is the only exception and is scoped to one run.
Pre-1.x names and keys are unstable: they are ignored, not migrated (ADR-006).

## ADR-016 — Optional patched-rsync `--fuzzy-tree`

**Decision.** Fuzzy bases are per-profile choices in Edit Profile → Transfer
options: Off, `--fuzzy`, `--fuzzy-tree` (the patched rsync fork) or Both. The
profile stores `fuzzy` and `fuzzy_tree` booleans plus an opt-in
`fuzzy_tree_link` boolean (`--fuzzy-tree-link`, disabled without tree
matching). The local rsync is probed with `--OPTION --help`/`--version`
(cached by resolved path + file identity) for plain, extended and link
support, and the startup journal reports each capability separately. A
profile requesting `--fuzzy-tree` is honoured when the local binary supports
it; commands prefer link over extended over plain and always add
`--info=copy1`. Whole-file is an independent per-profile three-way choice:
Auto (default) adds neither flag, Whole file adds `--whole-file`, and Force
delta adds `--no-whole-file`; legacy `whole_file` booleans migrate (`true`
to Whole file, `false` to Auto). Fuzzy-tree does not override the choice,
so both options may be passed together. A remote rejection steps down link
→ extended and then drops tree matching instead of using upstream 3.5.3's
limited baseline (including its receiver-filter refusal), once per stage.

The flag is added to `buildSyncSpec()` and, when the capability flag is set,
to `buildCompareSpec()` so the compare dry run checks a remote source or
destination receiver before synchronization. Both compare and synchronization
retry once without the flag when the remote rejects it, and remember the peer
for the current locations. Verify keeps its plain `--out-format` contract.
Advisory `found tree basis: OLD => NEW (link|copy|delta)` lines are parsed
separately, counted and journaled as one
aggregate after synchronization; itemized changes remain authoritative. The
`--stats` line `Number of 4 KiB logical blocks touched:` joins the journal
summary set. No pre-sync data-savings estimate is offered by the comparison:
it would change the contract. The review dialog can instead run an optional
dry run *instead of* the write-capable sync and journal its advisory basis
lines; it remains advisory, writes nothing and never enters the plan.

Whole-file is an independent three-way selector: **Auto** adds neither
`--whole-file` nor `--no-whole-file`, **Whole file** adds `--whole-file`
(for example for slow spinning disks), and **Force delta** adds
`--no-whole-file` (including on local copies, where rsync would otherwise
imply whole-file and cancel most of the delta/basis gain). Concurrent
Compare, Verify and Synchronize starts are refused while an operation is
running or paused. The
patched rsync probes reflink support in the destination and uses delta
updates on local copies where a basis can be cloned; a same-size,
same-second basis that would be linked is verified block by block and linked.
The advisory `found tree basis: … (verify)` line is provisional: the receiver
emits `verified tree basis: … (link|copy)` for the final outcome.
`MainWindow` counts one match once, superseding the provisional line with the
final one. Smoke tests on tmpfs and Btrfs confirmed the expected difference.

**Why.** `--version` cannot distinguish a patched rsync, and a push to an
unpatched receiver fails before transferring anything. Keeping the option out
of Compare/Verify preserves qpy parity and the single source of truth, while
a post-sync aggregate gives the user truthful, rsync-reported information
without pretending to predict renames before a write.
