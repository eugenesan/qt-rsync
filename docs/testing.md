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
`core` (80 cases), `ui` (158 cases) and `install` (packaging staging check) —
238 test functions in total, excluding each suite's `initTestCase`. The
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
Each window also creates its own `qt-rsync.<PID>` temp directory under the
system temp path and removes it on destruction, so tests leave no spool,
rules, diff-staging or report files behind.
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
`progressGluedToARecordIsStripped`). Log and temp layout is pinned down by
`tempRootHoldsSpoolRulesDiffAndReports` (numbered spool, `plan.rules`, `diff/`
and the new report names in the PID directory), the raw-log assertions in
`journalKeepsCommandsTimingsAndSummaries` (profile-derived `<profile>-rsync.log`
with `[label]` tags even with the journal disabled) and the report-path
assertions in `rsyncVerificationMismatchDoesNotBlockSync`. The local rsync program override is covered
by `rsyncProgramOverrideAppliesToLocalAndRemoteSpecs` (a path with a space stays
one argv item; the `-e` shell string is untouched) and
`invalidAbsoluteRsyncProgramIsRefused` (missing, non-executable and `~/` paths),
plus the UI case `rsyncProgramSettingAndCliSelectTheLocalRsync` (setting, CLI
precedence, hover preview and a real fake-rsync compare). Legacy profiles are
diagnostic-only: `legacyProfileSchemaIsJournaledWithoutMigration` checks that a
non-current `schema_version` and unparseable JSON each journal one line while
current fields load unchanged and the file is not rewritten. Specs and
edge-case research are kept in the qpy-rsync repository, not duplicated here.

## Deliberate differences / N/A

- The qpy headless CLI has no equivalent: qt-rsync is one GUI process with
  startup options only (ADR-005). JSON compare output and rsync exit-code
  propagation are therefore N/A.
- qpy's process-runner contract and askpass discovery are N/A: Qt uses
  `QProcess` directly and never searches for a helper or refuses a remote run
  for a missing display (ADR-014). `askpassEnvironmentPassesThroughConfiguredHelper`
  and `sshEnvironmentForwardsSessionWithoutAskpass` cover pass-through, session
  forwarding and an empty environment without an error; there is no separate
  runner layer to test.
- Narrow saved-header restoration and pixel-exact profile-editor screenshots
  are covered by widget round-trips, not pixel references.
- Byte-size columns 9/10 are hidden by default in the Qt port (unlike qpy).
- Settings and widget state are plain INI values; profiles are JSON. There is
  no qpy settings/profile import or migration, no legacy-key handling, and no
  base64 encoding anywhere. Pre-1.x configurations are not migrated: old log,
  report and temp filenames are ignored, not upgraded.
- qpy has neither the overview Visual/Sync modes nor in-dialog Verify: those
  are Qt-only, so there is no qpy case to port for them.

Add a QtTest case alongside any future behaviour change; update the case
counts in `docs/testing.md`, `docs/code-map.md`, `docs/decisions.md` and
`docs/bootstrap.md` when cases are added.

## Optional `--fuzzy-tree` integration

The hermetic suite uses a fake `rsync` on `PATH`: it covers the capability
probe, the sync-only command flag, advisory-line parsing, the journal
aggregate and the one-retry fallback. Real-backend verification is opt-in and
uses the patched rsync fork next to this checkout:

```sh
R=/home/user/Develop/src/rsync/build/rsync-3.5.2+ds1/rsync
O=/home/user/Develop/src/rsync/work/pristine-build/rsync
export R O
cd /home/user/Develop/src/rsync
ROOT=$(testing/make-fixtures.py --root /tmp/opencode/ft --size-mb 8 --sparse | tail -1 | cut -d= -f2)
R=$R testing/run-scenarios.sh --size-mb 8
R=$R testing/option-matrix.sh
R=$R O=$O testing/interop.sh
```

A step-by-step X11 walkthrough of the same GUI check, including the review
dialog, raw-log inspection and expected output, is in
[`fuzzy-tree-gui-testing.md`](fuzzy-tree-gui-testing.md).

In qt-rsync, select the patched binary with `--rsync-path $R` or Settings →
Advanced → Rsync program, choose `--fuzzy-tree` (or Both) in Edit Profile →
Transfer options, then compare and synchronize a fixture pair. Check that
the journal reports `Tree basis: N match(es) ...` and the blocks-touched
summary, that UTF-8 names display intact, that no unexpected `*deleting`
appears without a delete option, and that the destination matches the source.
A push to the unpatched peer must retry once without the option and still
complete. On non-reflink filesystems a same-size, same-second basis that
would be linked is verified and linked: the raw log has a provisional
`found tree basis: ... (verify)` line followed by `verified tree basis: ...
(link)`, and the journal counts one match once. Repeat the GUI cases under
both a non-reflink root (`/tmp`) and a reflink root (`/tmp2`); `moved-edited`
is expected to send whole files on the former and take delta/clone bases on
the latter.

## Timing diagnostics

Settings → Advanced offers one "Include diagnostics in the session log"
checkbox (`logging/timing`, off by default): phase timings, rsync/SSH
commands, process state, exit codes and stdout/stderr samples go to the
session journal at `$XDG_CACHE_HOME/qt-rsync/<profile>-journal.log` and to
stderr. `--debug` enables the same diagnostics for one launch; the retired
second checkbox and its `logging/debug` key are not used. Raw rsync output is
a separate `logging/rsync_output` setting writing `<profile>-rsync.log`; it
requires `logging/enabled`, and its sub-keys select Compare, destination
metadata, Synchronization and Verification. `--no-log-file` disables both logs
for one launch. Neither `--log-file` nor `logging/file` exists any more.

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

## Testing SSH authentication without agent/askpass

Manual regression for the removed askpass guard (ADR-014): a key-only Compare
must still start and finish. Prerequisites: a passwordless key installed on
the server, a pre-accepted host key, a reachable sshd and a remote rsync.
Encrypted keys, interactive passwords and terminal-interactive mode are
unsupported.

1. Launch without an agent or askpass variables:

   ```sh
   env -u SSH_AUTH_SOCK -u SSH_ASKPASS -u SSH_ASKPASS_REQUIRE ... \
     ./build/bin/qt-rsync --dir-pair /local/path localhost:/remote/path --compare
   ```

2. Simulate **no askpass helper on PATH** by building a directory with only
   symlinks to the programs the app needs (`rsync`, `setsid`, `ssh`, `sh`,
   `env`, etc.) and deliberately no `ksshaskpass`/`ssh-askpass`, then launch
   with that PATH:

   ```sh
   mkdir -p /tmp/noaskpass-bin
   for tool in rsync setsid ssh sh env; do
     ln -sf "$(command -v "$tool")" "/tmp/noaskpass-bin/$tool"
   done
   env -u SSH_AUTH_SOCK -u SSH_ASKPASS -u SSH_ASKPASS_REQUIRE \
     PATH=/tmp/noaskpass-bin ./build/bin/qt-rsync \
     --dir-pair /local/path localhost:/remote/path --compare
   ```

   The Compare should complete; it must not refuse to start for a missing
   helper or display.

3. Verify the same conditions from the CLI first:

   ```sh
   env -u SSH_AUTH_SOCK -u SSH_ASKPASS PATH=<noaskpass-bin> \
     rsync --dry-run --itemize-changes -e ssh /local/ localhost:/remote/
   ```
