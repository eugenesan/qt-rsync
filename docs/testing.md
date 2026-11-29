# Testing

## Run

```sh
export QT_RSYNC_BUILD_DIR=/home/user/Develop/src/qt-rsync/build
./test.sh                       # configure, build, ctest (offscreen, no X server)
./test.sh --build-dir /tmp/qt-rsync-check   # the argument wins over the env var
./test.sh -DQT_RSYNC_BUILD_TESTS=OFF
ctest --test-dir "$QT_RSYNC_BUILD_DIR" --output-on-failure
```

`build.sh` only builds; `test.sh` builds and runs `ctest`. Both accept
`--build-dir PATH` (also `--build-dir=PATH` or a bare first path); the argument
wins over `QT_RSYNC_BUILD_DIR` (default `/tmp/opencode/qt-rsync-build`), and
every remaining argument is forwarded to CMake. Qt tests use `Qt6::Test`;
`test.sh` exports `QT_QPA_PLATFORM=offscreen`. CTest has exactly three targets:
`core` (72 cases), `ui` (120 cases) and `install` (packaging staging check) —
192 test functions in total, excluding each suite's `initTestCase`. The
large-tree benchmark is opt-in and **not** registered with CTest.

Single tests / listing functions use the binaries under the build directory:

```sh
QT_QPA_PLATFORM=offscreen "$QT_RSYNC_BUILD_DIR/tests/core_tests" <FunctionName>
QT_QPA_PLATFORM=offscreen "$QT_RSYNC_BUILD_DIR/tests/ui_tests" <FunctionName>
QT_QPA_PLATFORM=offscreen "$QT_RSYNC_BUILD_DIR/tests/ui_tests" -functions
```

## Sandboxing

Both suites set `XDG_CONFIG_HOME`, `XDG_STATE_HOME` and `XDG_CACHE_HOME` to
subdirectories of a `QTemporaryDir` in `initTestCase` and keep them for the
life of the test process. Rsync is a fake executable written to a temporary
directory and put first on `PATH` for the duration of a test. No real user
settings, profiles, locks or logs are touched, and no real rsync is run.
This matters:
the UI suite used to restore, lock and log into the user's current profile,
and a Mirror profile made `compareRendersFakeRsyncOutput` fail.

## Oracle strategy

The qpy-rsync Python suite at `/home/user/Develop/src/qpy-rsync/tests/unit` is
the behavioural oracle. Port **one representative case per C++ rule** rather
than translating cases mechanically: assert identical outcomes for the same
fixture, not identical test structure. Fixtures use neutral names (`alice`,
`server`, `nas`, `example.test`). A ported case is complete only when it fails
on the old behaviour and passes on the fixed one.

Coverage: all core rules (change reconcile, decisions, filters, plan, argv,
profiles, storage, endpoints, external tools, strict parser) and the UI (three
linked panes, overview Visual/Sync modes, search, filters, dialogs, menus,
shortcuts, journal, progress, staleness, tools, completion sounds) have QtTest
cases. Recent additions cover the review dialog's verification gating and
stop (`reviewDialogRequiresVerificationWhenEnabled`,
`reviewDialogVerifyIsOptionalAndStoppable`, `verificationFollowsDecisionsAndStaleness`),
overview modes (`overviewVisualAndSyncModes`, `overviewVisualCountsExcludedRows`),
undecidable unchanged rows (`unchangedItemsCannotBeExcluded`,
`foldersHoldingOnlyExcludedItemsAreHidden`), Preserve/Inventory badges
(`preserveToggleDecidesWhatACompareKeeps`, `preservedDecisionsKeepTheirUndoSteps`),
menu shortcut hints (`menuActionsShowTheirShortcuts`) and the strict parse
contract (`malformedRecordFailsTheComparison`, `recordRulesFollowTheOutputContract`,
`progressGluedToARecordIsStripped`). The local rsync program override is covered
by `rsyncProgramOverrideAppliesToLocalAndRemoteSpecs` (a path with a space stays
one argv item; the `-e` shell string is untouched) and
`invalidAbsoluteRsyncProgramIsRefused` (missing, non-executable and `~/` paths),
plus the UI case `rsyncProgramSettingAndCliSelectTheLocalRsync` (setting, CLI
precedence, hover preview and a real fake-rsync compare). Specs and edge-case
research are kept in the qpy-rsync repository, not duplicated here.

## Deliberate differences / N/A

- The qpy headless CLI has no equivalent: qt-rsync is one GUI process with
  startup options only (ADR-005). JSON compare output and rsync exit-code
  propagation are therefore N/A.
- qpy's process-runner contract, SSH askpass plumbing and Qt environment cases
  are N/A: Qt uses `QProcess` directly. The askpass/headless *guard* is covered
  by `askpassEnvironmentRefusesWithoutHelperOrSession`; there is no separate
  runner layer to test.
- Narrow saved-header restoration and pixel-exact profile-editor screenshots
  are covered by widget round-trips, not pixel references.
- Byte-size columns 9/10 are hidden by default in the Qt port (unlike qpy).
- Settings and widget state are plain INI values; profiles are JSON. There is
  no qpy settings/profile import and no base64 encoding anywhere.
- qpy has neither the overview Visual/Sync modes nor in-dialog Verify: those
  are Qt-only, so there is no qpy case to port for them.

Add a QtTest case alongside any future behaviour change; update the case
counts in `docs/testing.md`, `docs/decisions.md` and `docs/bootstrap.md` when
cases are added (`docs/code-map.md` has no case counts).

## Timing diagnostics

Settings → Advanced offers one "Include diagnostics in the session log"
checkbox (`logging/timing`, off by default): phase timings, rsync/SSH
commands, process state, exit codes and stdout/stderr samples go to the
session log at `$XDG_CACHE_HOME/qt-rsync/app-<profile>.log` and to stderr.
`--debug` enables the same diagnostics for one launch; the retired second
checkbox and its `logging/debug` key are not used.

## Large-tree benchmark

`tests/bench_large.cpp` replays a synthetic ~530k-item comparison (37k
folders, a mix of new, updated, metadata-only and deleted items, some
non-ASCII names, plus the destination listing) through a fake rsync into
the real `MainWindow`, then times the compare and the interactive
operations: single and batched decisions, undo/redo, filter toggles,
sorting, folding, search and the full plan. It is built only with
`-DQT_RSYNC_BUILD_BENCH=ON` and is not part of CTest:

```sh
cmake -S . -B "$QT_RSYNC_BUILD_DIR" -G Ninja -DCMAKE_BUILD_TYPE=Release -DQT_RSYNC_BUILD_BENCH=ON
cmake --build "$QT_RSYNC_BUILD_DIR"
QT_QPA_PLATFORM=offscreen "$QT_RSYNC_BUILD_DIR/tests/bench_large" [items]   # default 500000
QT_RSYNC_BENCH_PERF=1 ...        # also print the ScopedPerf phase timings
QT_RSYNC_BENCH_CORE_ONLY=1 ...   # parse/reconcile/plan only, no window
QT_RSYNC_BENCH_GUI_LOAD_MS=30 ...  # keep the GUI thread busy 30 ms of every 60 ms
```

The GUI-load switch shows whether rsync waits on the window: the journal
lines "rsync dry run finished in" and "rsync destination listing finished
in" are printed after the compare.

Use a Release build; compare numbers on the same machine only.

## Remote smoke safety

A remote compare is a dry run and safe on real trees. **Synchronize is
write-capable**: only use it on disposable trees. For real-tree smoke scenarios
see `qpy-rsync/tools/SYNC-SMOKE-TESTS.md`.
