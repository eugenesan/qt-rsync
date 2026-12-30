# Changelog

All notable changes to qt-rsync. Versions group a few related milestones
rather than every commit; the port started at 0.0.1 and reached 0.2.0 on
2026-11-24, with the 0.2.1 maintenance release on 2026-11-27, 0.3.0 on
2026-11-28, 0.3.1 and 0.3.2 on 2026-11-29, 0.4.0 on 2026-12-03, 0.4.1
on 2026-12-04, 0.4.2 on 2026-12-06, 0.4.3 on 2026-12-16, 0.4.4 on
2026-12-21, and 0.4.5 on 2026-12-30.

## 0.4.5 — 2026-12-30

- Live rsync output gains a **Save** button with a tooltip naming the target;
  it appends the output to the profile's raw rsync log file. Closing the live
  window or the main app while it holds the only copy offers **Save**,
  **Discard** and **Cancel**.
- Closing the main application while live rsync output is shown now warns
  that the viewer holds the only copy of the run when raw rsync logging is
  disabled, and cancelling the prompt keeps the app open.
- Help -> How-To (F1) and `-h` / `-help` / `--help` now show a scrollable
  Markdown How-To dialog with basic headers, command-line usage at the top,
  updated workflow/button coverage and the full shortcut reference.
  `--profile` / `-profile` / `-p` selects a base profile for launch whose
  values can be overridden by `--dir-pair`, `--backup`, `--mode` and other
  options in an isolated temporary copy; Profiles -> Default profile loads or
  creates `default.json`. Empty backup paths now load and save with backups
  disabled, and new/reset profiles keep backups disabled until enabled.
- Startup command lines accept `--dir-pair` and common spellings such as
  `-d`, `-dirpair`, `-dirpar` and `--dir-pair=SOURCE DESTINATION`, instead of
  forwarding them to Qt and silently restoring the recent profile. The
  automatic recent-profile restore is journaled once instead of reporting
  both "Profile loaded" and "Profile loaded automatically".
- Raw rsync logs now frame each run with `[qt-rsync:<run>:start] <timestamp>`
  and `[qt-rsync:<run>:finish] <timestamp> [finished in X.XXs]` markers. The
  live log viewer shows the same start and finish lines in place of the old
  `--- Complete ---` line, and log viewers keep entry navigation on run starts.
- Fuzzy-tree supports the fork's `--fuzzy-tree-extended` and opt-in
  `--fuzzy-tree-link` modes alongside plain `--fuzzy-tree`. Local
  capabilities are probed and reported separately; commands prefer link
  over extended over plain (always with `--info=copy1`). Whole-file is now
  a three-way selector (Auto adds neither flag, Whole file passes
  `--whole-file`, Force delta passes `--no-whole-file`); legacy
  `whole_file` booleans migrate (`true` → Whole file, `false` → Auto).
  Remote rejection steps down link -> extended and then drops tree
  matching instead of using upstream 3.5.3's limited baseline (including
  its receiver-filter refusal). The profile editor gains the opt-in inode
  sharing checkbox, disabled without tree matching, and the whole-file
  selector; its wrapped fuzzy hint is fully sized and the dropdown popup
  highlights the current selection. Cancelling a running sync or compare
  no longer journals a spurious process-crash error, and a new
  Compare/Verify/Synchronize is refused while another operation is running
  or paused.
- Profile editor Options tab: the first group is named Sync with Sync mode
  and Delete timing side by side; transfer checkboxes are grouped at the top
  in two columns, Copy symlinks moved to Preservation, and the fuzzy hint is
  a short summary with detailed dropdown/per-option tooltips. The Backup tab
  adds an Enable backups checkbox (unchecked to disable while keeping the
  directory path; path and protection controls gray out). Compare staleness
  and plan freshness now follow only compare-affecting options; backup,
  whole-file, fuzzy and other transfer-strategy changes keep the comparison
  and plan current.
- The log viewer / live output window keeps keyboard focus after a failed
  as well as a successful run, so Esc closes it consistently in both docked
  and standalone modes. Compare cancellation clears its progress/state
  cleanly.
- When a synchronization finishes in the docked live-output pane, the pane
  takes keyboard focus so Esc closes it back to the comparison.
- A compare or inventory finishing behind the docked log viewer journals a
  bold yellow note to close the viewer and inspect the comparison view.
- The Sync/Verify review dialog notes under its checkboxes when the
  comparison is hidden behind the log viewer, advising the user to exit
  the dialog, close the viewer and inspect the comparison first.
- Test counts: 81 core and 204 UI QtTest cases (285).

## 0.4.4 — 2026-12-21

- Search-regex, size-format and overview display-mode preferences now live
  in `settingsrc` with the other configuration instead of `staterc`.
- Saving the Settings dialog no longer writes the obsolete `tools/commands`
  key as `@Invalid()`; the Tools tab uses only `tools/diff/*` and
  `tools/external/*`, and ignores/removes the old key.
- The profile toolbar button shows a changed-profile badge and updates it
  after filter edits in the Filters dialog, Add filter actions, location
  changes and profile saves; destination folder totals no longer include the
  folder's own listing size; the Sync review summary uses plain grid labels
  that no longer clip the total size or "Retained in Destination", uses the
  shared app size format, and gives Synchronize Now / Cancel their dialog
  icons like qpy.
- Hard-link itemized records — the form `--fuzzy-tree` uses for tree-basis
  link matches — are now parsed by the created path before ` => ` only, so
  link matches no longer invent bogus `old => new` folders in the comparison.
- Journal summary filtering ignores rsync backup notices (`backed up …` and
  `(new) backup_dir is …`) even when their paths contain severity words, and
  tree-basis summaries show only aggregate counts; opening a log viewer is
  blocked while docked live output is active, with explanatory tooltips on
  the disabled menu entries.
- Live output now retains the full run when raw rsync logging is disabled,
  asks for confirmation before closing a window that holds the only copy,
  and no longer offers the "Review the rsync log afterwards" checkbox or its
  temporary raw-logging flow.
- Large retained live-output runs insert plain text in bulk and colour only
  the visible blocks lazily in one edit block, keeping 200k-line syncs
  responsive (insertion ~10.8 s → ~1.8 s, 1,000-line chunk 211 ms → 14 ms).
- Test counts: 80 core and 194 UI QtTest cases (274).

## 0.4.3 — 2026-12-16

- The review dialog gained **Show live rsync output**: a modeless tail window
  for both a dry run and a real synchronization. It shows readable itemized
  lines, collapsing progress updates onto one line, and stays open with a
  finished marker when the run ends. It does not require raw rsync logging.
- When backups are enabled, the sync command now also asks rsync for
  `--info=backup1`, so each `backed up X to Y` operation reaches the raw log
  and the live-output window. Live lines are coloured by operation: create,
  update, metadata and delete use the decision colours, commands are yellow,
  backups pink and tree-basis matches blue.
- Moved **Warn when the logs together grow above** from Settings → Advanced
  to Settings → Logging; the label now says the combined size is for this
  profile's journal and rsync log.
- Dropped the overview stats strip's "N item(s), size" summary text: the
  overview tree's Total row already shows both in its Items and Size columns.
  The default journal/overview split also gives the journal more room.
- Comparison and overview columns are user-resizable again (Interactive
  instead of Fixed/Stretch); the name column absorbs pane resizes so chosen
  Items/Size widths survive.
- Comparison panes clamp their name column to the pane width on resize
  (and first layout, and again deferred after column-width restores),
  so restored or manually widened columns no longer leave a permanent
  horizontal scrollbar with clipped Size values. The source, decisions
  and destination panes now live in a splitter (like qpy's compare
  view), so thin groove handles delimit the column groups — the same
  delimiters as the journal/overview splitter — instead of running
  together edge to edge; the handles can be dragged to rebalance
  source and destination while the decisions pane stays fixed.
- Decisions column header is now a centered "🠲" arrow marker tinted bold
  orange while decisions are modified (word and explanation in its
  tooltip, which now also states changed/unchanged and how many
  decisions differ from the default; no count in the header) and has
  no outline of its own — the splitter handles delimit the pane.
  Undo/redo/reset keep the selection
  on the affected item, clicking the Decisions pane focuses it, and
  Ctrl+9 correctly inverts only the directories filter toggle.
- Dialog sizes persist across runs (saved when a dialog closes, restored
  on next open; positions stay centered as before), and Settings →
  General gained a “Reset window and dialog sizes” button that forgets
  all saved window geometry, splitter/column sizes and dialog sizes.
- Column widths in the overview tree and both comparison panes now
  persist across runs, and the journal/overview split is no longer
  overwritten when quitting in the wide/focus layout (where the overview
  is not in that splitter).
- The overview pane width now persists across runs at any chosen size:
  the restore path no longer caps a wider saved split at 480px on every
  startup, and the remembered width is seeded into the layout modes.
- The overview stats tooltip is plain text (one paragraph per category)
  wrapped by the global filter to the app rule (40% of the window width,
  at most two lines per paragraph, then elided) instead of Qt's narrow
  default rich-text wrapping; strip labels are mouse-transparent so
  hovering anywhere on the strip shows it.
- Glob search matches are now shortest-match (`*` is non-greedy, so
  `basis:*conf` ends at the first "conf") and jumping to a match puts
  the caret at its start instead of its end.
- Search patterns: the log viewer search now understands shell globs
  (`* ? [ ]`, e.g. `basis:*.iso`) like the main window's (e.g.
  `image*shiba*.zip`), and Settings → General gained an opt-in
  “Use regular expressions in search” for both searches (off by default;
  invalid expressions match nothing).
- The log viewer/live-output window gained a search field mirroring the
  main window's: debounced matching with match highlighting, prev/next
  buttons and a `k/N` status, Enter/Shift+Enter and Ctrl+F/G/Shift+G,
  matching appended log lines as they arrive.
- Settings → General gained an “Italic units” size-format option:
  displayed size units are drawn italic in the comparison panes, the
  overview tree (including the Total Δ) and the stats strip.
- Every plain-text tooltip now follows the app rule (≤40% of the window
  width, per paragraph at most two lines, then elided) via a global
  filter; the stats tooltip lost its "signed (new − old)" wording that
  rendered as tofu boxes. Size format defaults are now decimal units,
  2 decimal places, number length 4.
- Overview stats entries now read "62 +698.5 KiB" style (sign on the
  size, plain space instead of "•"), Metadata and Keep show sizes too,
  the strip has one tooltip for all categories, and the digit
  limit is now a number-length limit that cuts decimal places before
  promoting to the next unit.
- The estimated net destination size change (Δ) is shown in the overview
  tree's Total root row ("Total - Δ ..."), the stats strip entries
  are separated by "⁞", and the strip itself is now exactly as tall as
  the overview tree's header row.
- Settings → General gained a Size format group: binary (KiB) or decimal
  (KB) units, decimal places, a digit limit that promotes to the next
  unit (e.g. 3 digits turns 234.4 KB into 0.23 MB), and an optional space
  between number and unit. The unit base applies everywhere including
  journal/log text; the other options apply to displayed sizes only.
- The log viewer no longer opens at the main window's width; it keeps its
  default size (or the size last chosen for it).
- All dialogs (log viewer, live output, sync review, settings, editors,
  prompts) are now strictly dependent windows with close-only decoration:
  minimize/maximize hints are stripped and any maximize/minimize state
  change (window-manager buttons are drawn by KWin regardless of hints,
  and shortcuts bypass them) is instantly reverted, so a dialog can no
  longer override the main window or restore at a wrong geometry. They
  remain resizable by their borders.
- Fixed the log viewer/live-output window coming back unusable after being
  maximized and reopened: the reused window's stale maximized/minimized
  state is now cleared without showing it (showNormal() on a hidden window
  maps it at the maximized geometry and overwrites its normal geometry),
  so it reopens at its normal size and unmaximizing and border-resizing
  work again.
- Fixed the log viewer freezing the app (notably mid-compare): a big log
  no longer feeds its whole 16 MB tail into the 10,000-block document
  (per-insert front-drops were quadratic); the viewer keeps the newest
  8,000 lines, excess blocks are trimmed in bulk before batch inserts,
  polled appends are batched and capped instead of per-line, and the
  per-line display conversion is a cheap field split instead of a regex
  plus full record parse.
- Fixed the live-output window freezing the app on big syncs: lines are now
  batched per spool tick (painting off during the insert, one coalesced
  follow-scroll, no wrap layout, cheap field-split itemized formatting, and
  oversized bursts keep only the newest 2,000 lines with a skipped marker),
  so progress and Cancel stay responsive.
- The Log menu gained **View journal log** and **View rsync log**, opening
  the same coloured shower as a viewer with beginning, previous/next entry
  and end buttons; the journal and rsync logs are shown readably, with
  journal timestamps dropped and itemized records formatted like live
  output. Very large logs show the last 16 MB. The viewer polls the file
  for new lines, offers a Follow-tail toggle and a Reload button, and
  reloads itself when the log is cleared or truncated.
- The overview tree gained a signed **Delta** column (net destination size
  contribution, accumulated per folder and shown in the Total row) with
  numeric descending-first sorting. Sorting is now lazy per expanded
  directory level so a large collapsed tree is not recursively sorted on
  every header click. The header context menu can hide columns, all visible
  columns refit the viewport, and the folder context menu now offers copy
  path/filename/relative path, open source/destination directory, diff and
  external tools, use as location, exclude/delete filters, Undo, and
  collapse/expand actions with keyboard shortcuts.
- The log viewer now docks in the comparison area by default, for both
  live output and the journal/rsync log viewers, sharing the main-window
  search field; Close or Esc restores the comparison pane. Its compact
  toolbar moved to the top, shows a `Log: <filename>` label, orders Follow
  before Reload, marks a disabled rsync log in orange, and keeps status
  text unclipped; standalone search sits centered in the toolbar. **Show
  live rsync output** is on by default in the synchronization dialog.
  The journal pane now shares the log viewer's operation, backup,
  tree-basis, progress and severity colouring, including coloured
  fuzzy-tree check results.
- Remapped keyboard shortcuts: F2 opens Filters, F3 opens Profiles, F6
  opens Layouts and F7 opens Logs; the old File Save/Load F2/F3, Inventory
  F6, Filters F7 and F9 bindings were removed. The Profiles, Logs and
  Layouts button menus gained single-key accelerators (Load/Save/Edit/
  Filters/1-9 profiles/Save As/Open directory/Backups/New; Open/View
  journal/rsync, Clear, Settings; Normal/Compare/Compare+Overview/Embed),
  with the Logs button renamed and its tooltip updated.
- `--fuzzy-tree` support is now checked directly on the local binary and
  validated against the remote endpoint during Compare as well as sync,
  for either a remote source or destination. Compare and sync send the
  flag when supported, retry once without it when a remote rejects it,
  journal coloured local/remote check results, and reset the cached remote
  result when locations, profile or rsync program change.
- Live output now shows the same header navigation controls as the log
  viewer and keeps the newest line fully visible while Follow is active,
  including when the horizontal scrollbar appears.
- Journal summary filtering ignores rsync backup notices (`backed up …` and
  `(new) backup_dir is …`) even when their paths contain severity words,
  and tree-basis journal summaries show only aggregate counts without sample
  filenames. Opening a log viewer is blocked while docked live output is
  active (with disabled Log menu entry tooltips) so live sync lines cannot be
  appended into an opened log.
- Test counts: 80 core and 191 UI cases (271).

## 0.4.2 — 2026-12-06

- Directory tooltips in the Decisions pane now show the same status, changed
  metadata and source/destination times as file tooltips, in addition to the
  changed-item count. This fixes metadata-only directory changes showing only
  the path.
- Test counts: 80 core and 158 UI cases (238).

## 0.4.1 — 2026-12-04

- The Journal header now has buttons for the beginning, the previous
  operation, the next operation and the end. An operation starts at a `$ `
  command line; the buttons move the cursor and scroll the journal there.
- Command lines are now highlighted in yellow, so each operation start is
  distinguishable from ordinary journal text while status/error colours stay
  as before.
- Journal timestamps are rounded to whole seconds and drawn slightly faded.
  This applies to every journal line, with or without `--debug`; the session
  log keeps its full date and millisecond timestamps.
- Completion and warning sounds are now off by default; enable **Play a
  sound** in Settings → General to turn them on.
- The Tools editor gained **Send the tool's output to the Journal** and
  **Run the tool in a terminal window**; both are shown as columns in the
  Tools table and stored per tool. Journal mode runs the command in the
  background and appends its stdout/stderr (with the exit status) to the
  journal and session log. Terminal mode uses the system terminal emulator;
  the command line is journaled and Journal mode is disabled while Terminal
  is selected.
- Diagnostics from **Include diagnostics in the session log** / `--debug` are
  now appended to the journal as well as the session log, instead of only the
  log (or stderr when logging is off).
- The Fuzzy basis and Delete timing tooltips now explain that Both is only
  useful for a same-directory basis differing by more than 4× in size (for
  example a growing rotating log) or for unsupported alternate basis trees,
  and that selecting `--fuzzy`/Both forces `--delete-after`: the destination
  can temporarily hold about twice its data until the final delete. A visible
  hint under the selector repeats the forced-mode and space trade-off. The
  README has a matching “Fuzzy basis and delete timing” section.
- Excluding a large folder now writes one wildcard rule per top-level excluded
  directory (`P /dir/***`, `- /dir/***`) instead of one protect/exclude pair
  per descendant. Included items nested below the folder still get their
  traversal and include rules first, so rsync's first-match behaviour is
  unchanged. This avoids the huge rule list that made rsync runs hang.
- Loading another profile, choosing a recent profile or resetting the profile
  now offers to save unsaved changes (Save / Save As / Don't Save / Cancel)
  instead of silently discarding them. This covers profile edits such as a
  changed Fuzzy basis.
- Test counts: 80 core and 158 UI cases (238).

## 0.4.0 — 2026-12-03

- Fuzzy bases are now per-profile choices in Edit Profile → Transfer options:
  Off (default), `--fuzzy`, `--fuzzy-tree` or Both. The former global Advanced
  setting is gone; profiles store `fuzzy` and `fuzzy_tree` booleans. Both flags
  are sync-only and a remote push to an unpatched receiver is retried once
  without `--fuzzy-tree`. Compare and Verify are deliberately unchanged.
- Startup journaling now includes the first line of `rsync --version`
  (`rsync version: …`) alongside the resolved program path and capability.
- The sync command now adds `--info=copy1` with the flag. Advisory
  `found tree basis: OLD => NEW (link|copy|delta)` lines are counted and
  journaled as one aggregate with a few example paths; every line still goes
  to the raw rsync log. The `Number of 4 KiB logical blocks touched:` stats
  line now reaches the journal too. No pre-sync data-savings estimate is
  offered.
- Added `src/core/RsyncCapabilities.cpp` with a cached `--help` capability
  probe (keyed by resolved path, size and mtime) and the narrow remote
  fallback signature. Settings acceptance now also reloads the rsync program.
- The interim `--no-whole-file` has been removed after smoke tests on both
  tmpfs and Btrfs. The patched rsync now chooses delta updates per file on
  local copies where reflinks work, and qt-rsync passes no conflicting
  whole-file flag.
- The advisory parser now also handles the patched rsync's provisional
  `found tree basis: ... (verify)` and final `verified tree basis: ...
  (link|copy)` lines. One match is counted once: the final outcome supersedes
  the provisional line in the journal aggregate. Smoke tests on tmpfs and
  Btrfs confirmed verify-then-link on the former and delta clones on the
  latter.
- Added `docs/fuzzy-tree-gui-testing.md`, a step-by-step X11 walkthrough for
  repeating §8 of the rsync fork's extensive-testing plan against the real
  patched binary.
- Startup now journals the resolved rsync binary path and whether it
  advertises `--fuzzy-tree` (`Rsync program: …`, `rsync --fuzzy-tree:
  supported|not supported`). The same lines are written when Settings
  changes the program or preference.
- The review dialog offers an optional **Dry run instead of
  synchronizing** (useful mainly with `--fuzzy-tree`): it runs the sync
  command with `--dry-run` and stops without writing. Its checkboxes sit under
  the decisions summary; the "Confirming runs write-capable rsync…" note moved
  to the bottom row. **Review the rsync log afterwards** is always available
  and enables raw rsync logging temporarily for that run without changing
  settings. The Log menu groups open and clear entries consistently; the clear
  dialog shows both sizes and clears only the selected files.
- "Log raw rsync output" moved to Settings → Logging next to "Enable logging"
  and now requires it; `--no-log-file` still disables both logs for one
  launch. Its sub-options choose Compare, destination metadata,
  Synchronization and Verification. The temporary review option always logs
  its dry run. The size warning triggers on the combined size and names each
  file's size separately.
- Edit Profile tooltips explain the delete-timing override needed by plain
  `--fuzzy`, and how `--checksum`, `--inplace` and `--sparse` affect
  `--fuzzy-tree`.
- Settings → Defaults now resets only the current tab, matching the new
  Profile → Defaults button. Other tabs keep their edits until OK or Cancel.
- The Decisions tooltip now shows the item name once, prefixed status
  ("Status: …"), and names every metadata change rsync reports (permissions,
  owner, group, ACL, xattrs, size, time, checksum). Long names use up to 40%
  of the window width and two lines before eliding, like the other compare
  tooltips.
- The Log menu now has Open journal log / Open rsync log and one
  **Clear logs...** entry; the dialog selects journal, rsync log or both.
  Clearing remains available after raw logging is switched off, and clearing
  the journal writes a fresh header with the current profile, qt-rsync path
  and version, plus the rsync program/version/capability.
- Raw rsync logs now use one `[qt-rsync:<run>] <timestamp>` block header per
  run with blank lines around the block, instead of a timestamp/label prefix
  on every line. This makes the file smaller and easier to search.
- The rsync out-format field separator changed from `|qpy-rsync|` to
  `|qt-rsync|`, completing the standalone transition.
- Added **Open File in a Directory** after **Open File** in the compare-pane
  context menu. It uses the freedesktop FileManager1 D-Bus interface (QtDBus,
  now a build dependency) to reveal the file, and opens the parent directory
  when the service is unavailable.
- Context menu clean-up: external tools have an **Allowed on directories**
  option and are hidden for folders unless enabled; the diff tool is hidden
  for folders. Up to nine tools are listed directly as **Open with TOOL**
  with keys 1–9, the rest in an **Open with ...** submenu. The menu opens with
  Enter or Alt+Enter on a comparison view and supports P/F/R/O/D/Del/X/C/E/Esc
  internally (P copy path, R relative path, X exclude filter, C collapse all).
  A keyboard-opened menu now uses the focused pane's current row, which fixes
  destination-side menus showing a stale folder and losing the file actions.
- The diff tool is the fixed first row of the Tools table: rename, options,
  enable/disable and **Allowed on directories** work like any other tool, and
  an empty command auto-detects it. It can now diff folders.
- Tab / Shift+Tab cycle focus between Source, Decisions and Destination.
  Ctrl+G / Ctrl+Shift+G hand focus to the result; Esc in the search field
  restores the pane and row where the search began. Search stepping to a row
  that is already current now re-selects it: Qt's `setCurrentIndex()` cleared
  the selection on a repeated row, leaving a focused pane with no highlight
  and no working keyboard navigation.
- Holding Shift for 400 ms over a focused comparison row shows that item's
  tooltip (path, or the decision pane's status/reasons). Any other event
  during the wait cancels it, so Shift+Up/Down selection does not pop a
  tooltip afterwards. Once shown, it closes on key release, any other
  keyboard or pointer event, focus loss, or after 10 s.
- Fixed the review dialog's dry-run option on remote endpoints: `--dry-run`
  now belongs to the rsync arguments after `setsid --wait`, instead of being
  passed to `setsid`, which rejected it as an unknown option.
- Test counts: 79 core and 153 UI cases (232).

## 0.3.2 — 2026-11-29

- Added a regression test for Ctrl+8 / Ctrl+click inversion of Show Unchanged:
  the comparison then contains only NoChange rows (plus the root), confirming
  the action-mask fix for NoChange rows.

- Unchanged matching now uses qpy-style path normalization for symlinks:
  `link -> target` listing entries are keyed by `link` and lowercase `l`
  symlink lines are no longer skipped. Timestamp-only directory changes no
  longer suppress NoChange rows for their untouched parents.
- Switching away from a temporary/CLI profile now discards it (file, lock and
  logs) instead of leaving it in the profiles directory.
- `--debug` now journals two one-line diagnostics for unchanged matching:
  how many candidates were pruned and why, and how many NoChange rows loaded
  versus became visible, with example paths.

- Fixed keyboard navigation after folding a folder: the destination pane's
  current cell now uses a visible column, model resets restore the current
  index, and chevron folds route through the same helper as keyboard folds.
  "Collapse All Folders" no longer collapses the virtual root (which emptied
  the list) and skips empty folders.
- Fixed unchanged-item handling: Show Unchanged now gathers items even when a
  comparison had zero changes; NoChange rows stay visible when action filters
  are tightened; folded ancestors are expanded when unchanged rows are shown;
  metadata resets preserve the focused row; inventory paths are normalised
  before matching. Added regression tests for all of these.
- `--dir-pair` now starts an isolated temporary profile based on `default.json`
  (or built-in defaults) instead of modifying a restored recent profile. The
  real profile is neither locked nor changed, `profile/current_path` is
  untouched, and the temp profile is discarded on exit or promoted on Save As.
- Test counts: 73 core and 134 UI cases (207).

- The journal pane now has a header styled like the overview header:
  "Journal of profile: <name> modified" when the profile or comparison is
  changed, with a tooltip showing the journal and profile filenames. The Edit
  Profile button's tooltip names the current profile.

- Toolbar tweaks: Profiles now sits left of Filters, with a new **Edit Profile**
  button (`bookmark-edit-symbolic`) immediately to its right; the Log menu moved
  to just left of Settings. The Backup button was removed — its "Open backup
  location" / "Configure backup dir" action now lives in the Profiles menu
  below "Open profiles directory".

- Completed rsync stats reporting: the final `total size is … speedup is …`
  line is now recognised as a summary line and reaches the journal, so the
  sync stats block matches rsync's own output.

- Fixed the profile lock not being cleared on exit: `FileLock` now releases in
  its destructor, so the `unique_ptr` in `MainWindow` removes `<profile>.lock`
  when the window is destroyed. Added core and UI regression tests.
- Ported the log-size warning from qpy: Settings → Advanced now has a
  "Warn when the journal grows above" spinner (default **1024 MB**). Once per
  opened log, the journal records an orange warning pointing at Clear Log;
  the flag resets when the log is opened or cleared.

- Compare now shows "Comparing... building file list" until rsync emits its
  first itemized record, instead of a zero count that looked like a stalled
  parser. The final tail is counted through the same live path.
- Journal command lines and the review dialog's command preview are now
  shell-quoted, so copying a command with filter rules or paths containing
  spaces reproduces the exact argv.

- `--debug` now journals and profiles one-time timestamps for the first
  successful stdout read from each rsync spool and the first itemized record
  seen by the compare parser. This distinguishes rsync's file-list phase from
  a stalled spool reader when diagnosing slow compares.

- Minimum Qt version lowered to 6.4. No code uses APIs newer than Qt 6.3;
  the two version-sensitive behaviours (journal tenths formatting and the
  QHoverEvent test constructor) are already release-independent.

- Log and temporary files are reorganized. The session journal is now
  `<profile>-journal.log` and raw rsync output `<profile>-rsync.log` in
  `$XDG_CACHE_HOME/qt-rsync`, both derived from one sanitized profile name;
  raw lines carry the rsync run label (for example `[dry run]`,
  `[destination listing]`, `[verification]`). `logging/file` and `--log-file`
  are removed, `--no-log-file` disables both logs for one launch, and
  `logging/rsync_output` works even with `logging/enabled` off. Clear Log
  truncates both files, and temporary-profile promote/discard rename/remove
  the new names.
- All transient files now share one `<temp>/qt-rsync.<PID>/` directory created
  with the window and removed recursively at exit: `plan.rules`, one
  `rsync-<n>` spool per rsync run, `diff/<filename>` staging and verification
  reports named `<profile>-<report|plan|comparison|rsync>-<timestamp>.txt`.
  No random-suffix `QTemporaryFile`/`QTemporaryDir` is used for these purposes,
  and reports no longer accumulate in the XDG cache. Pre-1.x filenames are
  ignored, not migrated. See ADR-015. Test counts were 72 core and 126 UI
  cases (198) at release; `tempRootHoldsSpoolRulesDiffAndReports` covers the
  new layout.
- The exit "Save profile" prompt now has a Cancel button, so its window close
  button dismisses it and keeps the application open instead of leaving a
  stranded modal dialog. Saving (including Save As) also refreshes the profile
  baseline, so a second save prompt on exit no longer appears, and choosing
  Save in the exit prompt no longer triggers a second confirmation.
- Restored the profile save confirmation lost in the port: File → Save Profile
  now asks "Save the current profile settings?" and shows the profile name and
  Changed/Unchanged state, matching qpy. Cancel leaves the file untouched; a
  successful save refreshes the baseline so the exit prompt does not fire
  again. With no profile open, Save asks before switching to Save As.
- All settings/profile legacy and migration support is removed. Startup no
  longer deletes live `tools/external` or `colours/actions` sub-keys; profile
  parsing no longer maps `delete`, `backup.mode` or `new_only`, and
  `examples/profile.json` now uses the current v3 schema. Pre-1.x releases are
  unstable: legacy keys and formats are ignored, and no compatibility shims
  are provided. Old log, report and temporary filenames are likewise ignored,
  not upgraded.
- Loading a profile with a non-current `schema_version`, or with unparseable
  JSON, now journals one line when the profile is applied: "Profile uses schema
  version N; unsupported fields were ignored. Use Save or Save As to write the
  current format." or "Could not parse the profile; using current defaults. Use
  Save As to write a valid profile." Nothing is converted, auto-saved or
  changed in the loaded values.
- Remote runs are no longer refused when no askpass helper or graphical
  session is present: a passwordless key (or ssh-agent) works headlessly. A
  valid user-provided `SSH_ASKPASS` is passed through, non-empty session
  variables are forwarded, but no helper is searched for and
  `SSH_ASKPASS_REQUIRE=force` is never set. `ProcessSpec::error` is now used
  only for an invalid rsync program; `MainWindow::refuseToStart()` stays for
  that case. See ADR-014. Interactive passwords and encrypted keys remain
  unsupported; terminal-interactive mode is not implemented.
- Diagnostics now have one knob: Settings → Advanced → "Include diagnostics
  in the session log" (`logging/timing`, off by default) records phase
  timings, rsync/SSH commands, process state, exit codes and stdout/stderr
  samples in the regular session log. The separate "Include rsync debug
  diagnostics" checkbox is gone and `logging/debug` is no longer read or
  written; an old value in a settings file is ignored. The new `--debug`
  startup option enables the same diagnostics for one launch without
  changing the setting. Test counts at release were 72 core and 126 UI cases (198);
  `debugFlagEnablesDiagnosticsForLaunch` covers the CLI override.
- `build.sh` and `test.sh` accept `--build-dir PATH` (`--build-dir=PATH` or a
  bare first path also works). The argument overrides `QT_RSYNC_BUILD_DIR`;
  every remaining argument is still forwarded to CMake.
- New `--rsync-path PATH` startup option and **Settings → Advanced → Rsync
  program** (`advanced/rsync_program`, default `rsync`) select the **local**
  rsync executable. The CLI wins over the setting for one launch. A leading
  `~/` is expanded and an explicit path must name an executable file, otherwise
  the operation is refused with the reason in the status bar; bare names keep
  the usual `PATH` lookup. This is not rsync's own remote `--rsync-path`:
  remote operations still run under `setsid --wait`, with the selected program
  as one argv token after `--wait` and never inside the `-e` shell string. The
  hover preview, review dialog (including Verify) and diff fetch all use and
  display the selected program.
- Added the missing `refuseToStart()` guards to the post-compare destination
  inventory and the second-pass destination listing.
- Test counts: 72 core and 119 UI cases (191), up from 70/118. New cases cover
  local/remote program overrides and paths with spaces, invalid and `~/` paths,
  CLI parsing (including `--rsync-path=PATH`) and a fake-rsync UI compare
  selected by both the setting and the CLI.

## 0.3.0 — 2026-11-28

A large parity, performance and UI cycle: the review dialog owns verification,
the overview gained Visual and Sync modes, the remaining qpy behaviours were
ported, and the compare/decision/overview hot paths were rebuilt around string
views, single-pass indexes and batched updates.

- The review dialog now puts Source, Destination and Backup in a full-width
  header above both columns, so the counts grid and the "Verify / Synchronize"
  command label start at the same height. Long paths are elided in the middle
  with the full value in the tooltip; word-wrapped warning text reserves its
  own height, so rows no longer overlap. Added a layout regression test.
- Added an opt-in large-tree benchmark: configure with
  `-DQT_RSYNC_BUILD_BENCH=ON` to build `tests/bench_large.cpp`, which drives
  the real `MainWindow` against a fake rsync over ~530k synthetic items and
  times compare, single/batched decisions, undo, filters, sorting, folding,
  search and the full plan. It is deliberately **not** a CTest target — CTest
  has exactly `core`, `ui` and `install`. `QT_RSYNC_BENCH_PERF=1`,
  `QT_RSYNC_BENCH_CORE_ONLY=1` and `QT_RSYNC_BENCH_GUI_LOAD_MS=N` select extra
  phases; use a Release build.
- Settings keys now in use: `sound/enabled` (new, **default on** — completion
  sounds for Verify and Inventory), `overview/sync-mode` (persisted Visual or
  Sync overview view), `verification/enabled` ("Require verification before
  synchronizing", gates Synchronize Now) and `verification/rsync` (a second
  rsync dry run selects a second dry run by itself; verification/enabled only
  gates Synchronize Now), `advanced/inventory_preload`,
  `advanced/dest_metadata_two_pass` and `logging/rsync_output`. Config keys go
  to `$XDG_CONFIG_HOME/qt-rsync/settingsrc` and state keys to
  `$XDG_STATE_HOME/qt-rsyncstaterc`; the config prefix list also covers
  `comparison/backup`, `comparison/filter-directories` and
  `profile/current_path`.
- New QtTest cases cover the review dialog's verification requirement and
  stoppable Verify, overview Visual/Sync modes and excluded-row totals,
  undecidable unchanged rows and folders hidden by Show excluded,
  Preserve/Inventory green-check and blue-badge indicators, menu shortcut
  hints, and the strict parser contract (malformed records, output rules,
  records glued to a progress update). Both suites now sandbox
  `XDG_CONFIG_HOME`/`XDG_STATE_HOME`/`XDG_CACHE_HOME` into a `QTemporaryDir`
  and put a fake rsync on `PATH`; no real user settings are touched. Current
  totals: 70 core and 118 UI test functions (188), excluding `initTestCase`.
- README gained Files and locations, Remote hosts, Development and debugging,
  Troubleshooting and a worked CLI example; the Keyboard table now lists the
  current shortcuts. The new-session bootstrap prompt is kept in the tree as
  `docs/bootstrap.md`.
- Excluding a multi-row selection with Space refreshes the views, the overview
  and the plan state once for the whole selection instead of once per row (200
  rows on a 530k-item comparison: 24.8 s to 0.13 s). Each selected row now
  toggles from the state it showed when Space was pressed, in row order, so
  the result no longer depends on hash order when a folder and its children
  are selected together.
- Decision lookups no longer allocate per change or scan every decision: the
  modified-decision count, plan summaries and reconcile resolve all explicit
  decisions in one pass over the comparison (530k items with 64 decisions:
  plan summary 2.6 s to 0.36 s, reconcile with inherited-conflict detection
  4.4 s to 0.64 s, a fresh reconcile 0.80 s to 0.26 s).
- Compare builds only the plan summary; the item list and signatures are built
  when Verify or Sync needs them, as they already were after a decision. The
  plan signatures use a table-driven CRC-32 and incremental hashing with the
  same values.
- Fixed: file names with multi-byte UTF-8 characters could be corrupted when
  the character straddled two reads of rsync's output, which also produced
  phantom parent folders (35 of them in the 530k-item benchmark). The compare
  output is now kept as raw bytes and decoded once.
- The compare output is counted on raw bytes while rsync runs and parsed
  through string views without a per-line string list; itemized codes and
  times are shared between rows (parse 0.68 s to 0.50 s, compare end to end
  7.2 s to 5.5 s on 530k items).
- Loading a comparison into the view model moves the columns instead of
  copying them, looks parents up without temporary strings and collects
  missing parent folders without inserting every ancestor of every row into an
  ordered set.
- Fixed: the overview collapsed every folder opened since its last full
  rebuild whenever a decision was made, and sorting the overview left expanded
  and selected state on the wrong rows. Decisions, filters and folding now
  recount the overview in place (a layout change, not a reset), falling back
  to a rebuild only when a folder gains or loses its Files row. Applying
  destination metadata no longer counts as a decision change, so it no longer
  clears the verified state.
- Rebuilding the visible rows computes folder totals, destination counts and
  folded rows in single passes over the tree order instead of walking every
  row's ancestor chain.
- The destination and inventory listings are tokenized instead of matched with
  a regular expression per line, and the destination metadata is moved into
  the view model instead of copied (post-compare metadata phase 1.1 s to 0.7 s
  on 530k items).
- Fixed: a failed synchronization reported no reason (stderr had already been
  consumed) and left the comparison fresh with Sync enabled; it now shows
  rsync's explained exit status and stderr, as qpy does, and marks the
  comparison stale because a partial run may have written files.
- Fixed: verification parsed stdout and stderr from one buffer, so a warning
  arriving mid-record could split an itemized line and report a false
  mismatch; non-ASCII names could also be corrupted across reads. Stdout is
  now kept as raw bytes and decoded once.
- Fixed: cancelling the unchanged-items listing left the cancel pending, so
  the next comparison or sync was discarded as cancelled. Compare also stays
  disabled while destination metadata is gathered (a second compare used to
  run alongside that listing and receive its results), Cancel works during
  that phase, and a listing that fails to start no longer leaves the
  comparison waiting. Each Verify or Sync replaces the previous temporary
  rules file instead of keeping it until exit.
- Fixed: the Preserve button had no effect (every comparison reconciled as if
  it were on, while the journal could say decisions were reset), the opt-in
  inherited-conflict setting was saved but never used, the excluded count read
  0 after a re-compare that kept exclusions, and Undo could replay decisions
  from the previous comparison. A comparison now honours both settings,
  journals dropped decisions and conflicts, keeps the real excluded count and
  starts a fresh undo history, as in qpy.
- Fixed: after a re-compare that kept earlier decisions, the lists showed
  excluded rows as included and gave no sign of preserved delete requests,
  while the plan and the sync still applied them. Loading a comparison now
  mirrors the surviving decisions into the view. The Decisions* header follows
  every decision, as in qpy, instead of updating only when a plan was built.
- Fixed: setting a decision box through the item model (for example by
  assistive technology) changed only the view, not the decision store the plan
  uses; it now records a normal decision. Verify and Sync no longer start when
  the rebuilt plan selects nothing. Selecting a search result looks its row up
  directly instead of scanning every row.
- Fixed: journal timestamps used the "zz" time format, which Qt releases
  interpret differently (Qt 6.4 printed the milliseconds twice); the tenth of
  a second is now formatted explicitly.
- Fixed: Verify and Sync failed with an rsync syntax error whenever an
  excluded folder contained an included item: the rules that reopen the
  folders on the way down were written without their "+" prefix.
- docs (historical — the counts were correct at that point): testing.md
  documented the large-tree benchmark and the then-current case counts
  (core 58, ui 83); the current counts are core 70, ui 118. code-map and
  bootstrap followed the parser, overview and test changes.
- Fixed: a new comparison left nothing selected, so the first key press or
  focus landed on the compared folder, which offers no decision or tool (and
  could show the row selected in some panes only). It now selects the first
  real item in all three panes, the folder only when the list is empty, and a
  reload keeps the item the cursor was on.
- Fixed: every rsync run now journals its command, a start line and its
  elapsed time; status-bar progress (for example "Comparing... N item(s)
  found") is no longer copied into the journal, and duplicated result lines
  are gone. The destination metadata and unchanged-items listings show a live
  object count and journal their parse timing. Itemized records no longer
  reach the journal (records whose names contained "error", "failed" or
  "warning" were journaled in red during Verify and Sync); with Log raw rsync
  output on, all raw output of all runs is written to rsync-<profile>.log as
  that setting always described. The Inventory toolbar toggle and a checked
  Unchanged box now gather the unchanged items after a comparison, as in qpy,
  and the Unchanged toggle no longer lists again when the comparison already
  has them.
- rsync's standard output is spooled to a temporary file and read on a 100 ms
  timer instead of through a pipe, so rsync never waits for a busy GUI thread.
  With the GUI thread busy half of the time, the benchmark's dry run took 29 s
  to drain through the pipe and 0.2 s through the spool (compare end to end 41
  s to 3.4 s).
- Fixed: every launch without --backup cleared the restored profile's backup
  directory (and a later Save wrote the empty value back); --backup and --mode
  now override the profile only when given. Loading a profile now updates the
  method selector and the Inventory toggle (a Mirror profile ran as Mirror
  while the selector showed Update), the Inventory toggle is saved with the
  profile, and the profile editor keeps conflict-policy changes (and, when
  opened from the Backup menu, filter and inventory changes). The temporary
  copy offered for a profile open in another instance now behaves like a
  normal load from both the startup prompt and Load...; the Load... copy used
  to keep the previous profile's locations, toolbar and log. Loading a profile
  with other locations marks a shown comparison stale.
- Tests run against a private configuration, state and cache directory: the UI
  suite used to restore, lock and log into the user's current profile, and
  compareRendersFakeRsyncOutput failed when that profile used Mirror. The
  offscreen plugin's window-system notices and a leftover debug print no
  longer clutter the test output.
- Ported from qpy: diff tool resolution (Git diff.guitool/diff.tool, then
  meld, kdiff3, kompare, vimdiff); a malformed rsync record fails
  Compare/Verify and names the line instead of being dropped (output lines now
  also end at carriage returns); Use as Source/Destination in the overview
  menu; remote runs refuse to start without an SSH askpass helper or a
  graphical session; a destination listing silent for 60 s is stopped and the
  comparison completes without metadata; Compare and Inventory refuse missing
  local folders (startup and the open buttons warn); live unknown-placeholder
  warning in the tool dialog; ISO timestamps with UTC offset in the session
  log; SettingsDialog::showSection; the profiles folder is created on first
  use; an unmarked action colour stays unmarked after reopening Settings.
- Verify follows qpy: it checks the selected decisions against the reviewed
  comparison, and runs a second rsync dry run only when both
  verification/enabled and verification/rsync are on. A mismatch opens a
  bounded dialog (details scroll, at most 50 journal lines) that says
  synchronization is not blocked. The sync confirmation says whether and how
  the plan was verified, and its command and rules share a splitter. With
  decisions/detect-inherited on, the Review changed decisions filter works:
  decisions that need review after a re-compare are tinted amber, the filter
  shows only them, and the comparison menu can accept rsync's default for all
  of them. The backup folder's state (missing, empty, not empty, not a folder,
  remote) and backup validation problems are journaled once when the profile
  or backup changes and before Sync.
- Advanced settings now act: Preload the source listing lists the source
  together with the destination metadata after each compare, so unchanged
  items need no later rsync (about half the wall time when the endpoints do
  not compete for one disk); Use two rsync runs adds an unfiltered destination
  listing only when changed items are missing from the filtered one. The
  default stays one filtered listing, which skips excluded subtrees (3.5x
  faster in a test with 80% excluded) and keeps excluded objects out of the
  unchanged items. Without a destination listing, the plan's deleted size
  counts the sizes reported on the deletions instead of 0 B. New tests for the
  verification lifecycle, the Undo button, blank unknown destination sizes, a
  crashed rsync, incremental progress and rsync exit codes.
- In Update and New Only, retained destination-only items no longer get two
  decision rules each. Nothing deletes them in those modes, and rsync matched
  every file against every rule: with 20k such items a dry run took 21 s
  instead of 0.45 s, which made Verify (and Sync) CPU-bound. A verification
  mismatch writes a side-by-side report and two full sorted lists (for a diff
  tool) beside the logs; the dialog's Show Details opens the report, and the
  journal has only the summary and file names. The comparison has the keyboard
  focus after Compare. Staleness follows what the comparison was made with
  (Compare options, method and locations): reverting every change makes it
  current again, with its verification.
- Verify and Inventory runs play the completion sound (success; warning on a
  mismatch; error on a failure); an inventory that completes together with its
  comparison does not play a second sound. Preserve keeps the undo and redo
  steps across a re-compare; decisions the re-compare dropped are removed from
  every step, so undo cannot bring them back. Without Preserve the history
  starts fresh.
- The overview has two modes, switched by the Sync view checkbox right of
  Apply filters to directories and remembered, each a plain full tree:
  Visual (default) lists what the comparison shows (collapsed folders do not
  change the totals; folders with nothing shown are not listed); Sync lists
  what Synchronize will do, including items the filters hide, and leaves out
  excluded and kept destination-only items.
- Verify moved into the review dialog that Synchronize (F8) opens. The dialog
  is wide (summary beside the command and the decision rules) with Verify,
  Synchronize Now and Cancel; hovering a button shows the command it runs.
  Settings > Advanced > Require verification before synchronizing (the former
  Show the Verify Decisions check) keeps Synchronize Now disabled until Verify
  succeeds; otherwise Verify is optional and a mismatch only warns. A running
  rsync verification shows progress in the dialog and Cancel becomes Stop. The
  toolbar Verify button is gone; F9 opens the profiles menu. Menus show their
  shortcuts again, and the method selector, search field, Settings and layout
  buttons name theirs.
- A record that arrives glued to a progress update (rsync prints deletions
  that way when the source is remote) is read correctly; it used to be dropped
  silently and then failed Compare with Invalid itemized code.
- Fixed: in Visual mode the overview statistics skipped excluded rows, so
  "Show only excluded" showed 0 items and 0 B under a tree that listed them.
  Visual now counts whatever the list shows, excluded or not, and the
  statistics add up the same per-item sizes as the tree (destination size for
  deletions and destination-only items).
- Icons: Overview mode uses black_sum-symbolic, Apply decisions to dirs
  folder-edit-sign-decrypted-symbolic, Inventory and Show unchanged auto-
  transition-symbolic, Show excluded show-menu-symbolic, Profiles bookmark-
  toolbar-symbolic and Backup document-save-as-template-symbolic, each falling
  back to the previous icon when the theme lacks it. A separator now sits left
  of the Overview mode checkbox. Preserve and Inventory no longer look pressed
  in while on. They show two marks instead: a green check in the top-left
  corner while on, and the blue badge the other toolbar buttons use when the
  current comparison has preserved decisions or its inventory.
- Fixed: unchanged items (most added by an inventory) could be excluded like
  changed ones, which confused the plan and the counts. They now carry no
  checkbox, and Space, the context menu, the overview and model edits leave
  them alone; Delete on Destination still applies, and Exclude via Filter
  still keeps them out of future comparisons. An unchanged folder can still be
  excluded as a whole while it holds a changed item somewhere below. A compare
  drops an include or exclude left on an unchanged item with no changes below.
  The action signs in the Decisions column now line up on every row, with or
  without a checkbox. qpy's Python view already had this rule; its hybrid
  view, which this view was ported from, did not.
- Fixed: with Show excluded off, a folder whose only changes are excluded
  stayed listed as an empty "unchanged" row with a checkbox. It showed up
  mostly after a sync, when the excluded items are all that still differs, and
  also whenever the last visible item of a folder was excluded. Such folders
  are now hidden with their items and come back with Show excluded.

## 0.2.1 — 2026-11-27

Maintenance release carrying the post-0.2.0 parity and stability work.

### Changed

- UI parity corrections: Clear Log and profile-save confirmations, Cancel and
  Pause disabled until an operation runs, button-owned left-click menus,
  Profile Edit... under Save, an optional re-compare after synchronization,
  a reordered toolbar and a removed standalone Find button.
- Change Source or Destination marks the comparison stale and swapping back
  restores the previous state. Progress moved into the status bar (15% width)
  and the rsync command became a temporary, selectable journal entry.
- Search focuses the first match after the debounce; Escape clears the field;
  results replace the selection. Tooltips use a uniform 250 ms wake-up and the
  Decisions header has section borders.
- Pane shortcuts Ctrl+S/D/N/W, location shortcuts Ctrl+[ / Ctrl+], two-way
  Ctrl+1 inversion, Alt/Ctrl+9 for the directory filter, and application-wide
  filter shortcuts. Keyboard navigation after pane focus works in the
  Decisions pane.
- All settings and widget state are plain INI scalars (no base64, no qpy
  import or migration); profiles remain JSON. External tools use flat keys,
  placeholders, a per-tool "Open with" submenu and remote diff staging.
- Incremental decisions and overview updates, parallel destination metadata,
  batched progress and opt-in phase timing improve large-tree responsiveness.

### Tests

- 129 QtTest cases (53 core, 76 UI) plus the `install` target; all pass
  offscreen with no Python runtime involved.

## 0.2.0 — 2026-11-24

Parity follow-up: decision terminology, directory filters, overview totals,
and refreshed documentation and packaging.

### Changed

- Documentation trimmed to the minimum needed for maintenance: new
  `docs/code-map.md` indexes every subsystem, `docs/decisions.md` keeps only the
  decisions still in force, `docs/testing.md` carries the current test status
  and the explicit N/A differences, and the CLI options moved into README.
  Fifteen historical qpy research copies, completed plans and stale runbooks
  were removed; that background remains available in qpy-rsync.
- Searching focuses the first match after the debounce, like qpy; explicit
  next/previous cancels a pending debounce so it cannot step twice.
- Alt+S/D shortcut idea dropped: Ctrl+[ / Ctrl+] now focus the Source and
  Destination location fields in both apps. The fields advertise the shortcut
  in their tooltip, and Esc ends editing, as in qpy.
- Keyboard navigation after Ctrl+N (and any pane focus change) works: the
  Decisions pane now keeps its current index in the visible column instead of
  a hidden one, so arrow keys move the selection again.
- "Apply decisions filter to directories too" sits to the right of "Show
  unchanged" and has Alt+9 / Ctrl+9 shortcuts.
- Pane shortcuts Ctrl+S / Ctrl+D / Ctrl+N / Ctrl+W focus Source, Destination,
  Decisions and Overview. Alt/Ctrl+1..8 filter shortcuts are application-wide,
  and repeated Ctrl+1 correctly toggles "only excluded" back to defaults.
- Escape in the search field clears the search like clicking the field's clear
  button. Stepping between search results replaces the selection instead of
  leaving previous results selected.
- Tooltips use a uniform 250 ms wake-up delay with no fall-asleep grace, so
  moving between widgets no longer shows the next tooltip instantly.
- The Decisions header now draws section borders.
- Toolbar order: swap button before the sync mode selector, Settings before
  the layout button, and the standalone Find button removed (keyboard search
  shortcuts unchanged).
- Backup and Log buttons open their menus on left-click, with their own action
  as the first entry. The menus are now owned by the buttons (InstantPopup), so
  clicking between them switches menus instead of triggering Clear Log.
- Changing Source/Destination marks the comparison stale; swapping twice
  restores the previous state.
- Compare uses `refreshstructure-symbolic` and the app menu uses
  `open-menu-symbolic` when the icon theme provides them.
- The progress pane is gone. A fixed-width progress bar (15% of the window)
  sits at the right end of the status bar, and progress messages share the
  status field instead of a separate label. Streaming updates do not spam the
  journal.
- The rsync command preview is now a temporary, selectable last entry in the
  journal: no timestamp, not written to the log file. It shows Compare by
  default, switches to Verify on hover (when enabled), clears when a command
  starts and returns when the app is idle. Repeated hover events replace the
  single entry with no blank line, any real journal line removes the preview
  first, and it is shown in a faded italic colour with a "compare rsync
  preview:" or "verify rsync preview:" marker. The preview appears only after
  the first hover of Compare or Verify.
- Menu-button chevrons point down and sit at the bottom-left of the button.
- The overview pane keeps the same width in Normal and "Compare with overview"
  layouts.

### Fixed

- Clear Log now asks for Approve/Cancel before truncating the session log.
- Cancel and Pause start disabled and are only enabled while an rsync operation
  runs; Pause no longer stays active after Compare.
- Buttons with right-click menus show a small chevron and a tooltip hint.
- The log button opens Settings when no log is configured; the backup button
  opens the backup editor when no backup directory is set. Tooltips reflect
  that state.
- The profile menu lists Edit... directly under Save.
- Journal default text follows the palette text colour used by the overview.

### Added

- The sync confirmation dialog has an enabled-by-default "Compare again after
  synchronization" option.
- The Filters button and dialog state that rules are stored in the profile.

### Fixed

- The last qpy model-import experiment was removed: `DataStore::load_binary()`
  (the `QPYN` native dump reader) was dead code. Nothing imports qpy settings,
  profiles or model dumps now.
- The profile menu lists the ten most recently modified profiles (name as tie
  break) instead of a name-sorted list; the old recent-profile keys are gone.
- All settings are now plain text. Base64 is gone: tools use indexed INI keys,
  colours use one key per action, and window/splitter state uses comma-separated
  integers. There is no settings or profile import from qpy-rsync.
- Collapsing a folder forces a full repaint of all three comparison panes and
  refreshes the overview, removing stale cells painted over the panes below.

### Added

- Per-tool "Open with" context menu, remote diff staging and overview filter
  tracking close the last test-port gaps; the tracker is now fully consistent.
- The README was rewritten in the qpy-rsync style and uses new KDE-theme
  screenshots. The screenshots, the application icon and the desktop entry
  live in `resources/`.
- Overview has a Files row under Total for root-level objects, size-based
  Share percentages that add up, and Share as the default sorted/indicated
  column. Only Total starts expanded; folder rows start collapsed.
- Compare Items and the overview count every displayed item, including a
  reported directory as one item of its parent. Synthesized navigation
  folders and faded filtered-out parents are not counted, so the overview
  Total equals the root row's Items.
- Every overview folder has a go-jump icon left of the tree line. Clicking it
  reveals and centers the folder in the comparison panes; single and double
  clicks keep the default select/expand behaviour.
- A folder that does not exist on one side is blank in that pane, without a
  fold chevron, folder icon or name.
- Excluding items keeps the cursor in the list: it moves to the next visible
  row after the last excluded item, the previous visible row when nothing
  follows, or the root row when no items remain. The cursor follows item
  positions, not stale row numbers, so a shrinking list cannot leave it out of
  range. The compared folder no longer has an exclude checkbox and ignores
  Space.
- Overview folders can be excluded with Space or the context menu, restored
  from their subtree, and excluded by an rsync filter from the same menu.
  Adding a filter from the overview marks the comparison stale.
- The completion-sound setting now plays a sound: a comparison plays the
  desktop success sound after its destination metadata finishes, and a
  synchronization plays success or error. It uses canberra, then pw-play or
  paplay with the freedesktop/Oxygen files, and the terminal bell as fallback.
- Restored the qpy keyboard navigation: Home/End jump to the first/last
  visible item, Ctrl+Up/Down walk the folder hierarchy, and Left/Right
  fold/unfold a folder and then move to its parent or first child.
- The decision-filter checkboxes now support Ctrl+click inversion and the
  right-click menu (Show only this, Show everything but this, Show all, Reset
  to default). The Excluded toggle offers Reset All Exclusions.
- “Show only this” and the action filters hide directories whose own action is
  filtered and that contain no visible rows. Only real ancestors of visible
  items remain, and only visible reported folders are counted in Items and the
  overview.
- Synchronization progress is derived from rsync's to-chk/ir-chk counters and
  shown on the progress bar instead of relying on rsync's byte percentage.
- Synchronization output is filtered like Compare: progress and itemized
  records no longer flood the journal, which keeps only the summary and
  problems. After a sync the comparison is stale, the root row shows a stale
  suffix like qpy, the state turns orange, the single status message is no
  longer duplicated, progress resets to a completed label and Sync/Verify stay
  disabled until a new comparison.
- Ctrl+Tab / Ctrl+Shift+Tab cycle the compare layouts again; the navigation
  filter no longer swallows the shortcut.
- Startup options are validated (mode and compare pair) and Qt-only switches
  such as `-style Fusion` are forwarded to QApplication again.
- Compare progress is visible again: the dry run streams its itemized records
  into a live "N item(s) found" label with an indeterminate bar. The label is
  updated every 1000 records, like qpy, instead of once per rsync line.
  Synchronization progress updates only when the percentage changes, with a
  250 ms pacing fallback so partial batches still update during long runs.
- Every journal line now carries a timestamp, including rsync summaries and
  state markers, and is written to the session log. `--log-file` and
  `--no-log-file` are honoured at startup again.
- Decision mirroring walks decided subtrees through a child index instead of
  scanning every path for every decision, and the folder tree order is cached
  between filter rebuilds, removing the UI stall on large comparisons.
- The destination metadata listing now starts as soon as the dry run ends and
  runs in parallel with parsing and view construction, like qpy, instead of
  after them. The unused per-record description and the duplicate plan rebuild
  after metadata are gone, and deleted-size lookups use an ancestor index
  instead of scanning the whole metadata table per directory.
- Comparison journal timings now report real wall-clock values (including the
  total "Comparison ready in" time) instead of hard-coded zeroes.
- The overview no longer scans every folder's children for "Files" for every
  item, the decision child index is cached, and `buildDefaults` skips a whole
  pass. A fresh 640k-item comparison now spends about 1.2 s building the view
  instead of roughly 10 s.
- Decision edits use a summary-only plan update and defer the expensive
  fingerprints until Sync/Verify, and focus restoration no longer builds a
  half-million-entry hash. Excluding one item dropped from about 700 ms to
  roughly 150 ms on the same comparison.
- The destination listing starts when the dry run ends, not alongside it, so
  two rsync passes never run on the same endpoints at once and the compare
  progress label is not interrupted. Journal command lines use the neutral
  colour even when a path contains a word like "error", and preference
  changes no longer force a synchronous settings write inside UI slots.
- Overview statistics scale sizes to MiB/GiB instead of always showing KiB.
- The Decisions column tooltip now follows qpy: wrapped source and destination
  paths, the action, both modification times, changed-item counts on folders,
  stale-comparison help, and a `Decisions* (N modified)` header tooltip.
- A single decision no longer rebuilds the full overview tree; only the totals
  are refreshed, matching the hybrid view's incremental behaviour. Preference
  writes from toolbar/filter clicks are coalesced on a timer instead of
  hitting the settings files on every click.
- Opt-in phase timing: enable Settings > Advanced > "Include timing
  diagnostics in the session log" (or "Include rsync debug diagnostics") to
  write per-phase millisecond timings for decisions, filters, overview, plan
  and compare into the session log. With the option off there is no overhead.
- The single-decision plan rebuild is deferred until Sync/Verify, decision
  inheritance is checked by prefix instead of allocating every ancestor, and
  the overview tree is built from stable path ids instead of parsing and
  hashing every path. On a 640k deep-path comparison, exclude dropped from
  ~500 ms to ~16 ms and a filter toggle from ~650 ms to ~30 ms.
- Ctrl+click on Show excluded now reliably selects "only excluded" from any
  other filter state, and the session log path no longer duplicates the
  application name under XDG_CACHE_HOME. A legacy "default" log path stored
  in settings is ignored so the log follows the loaded profile again.
- The overview updates on every decision again (not just its totals). Its
  folder nodes are built from stable path ids and the expanded-path scan is
  skipped for decisions, so a full overview update is ~15-35 ms at 640k rows.
- Ctrl+click on Show excluded now really shows only excluded items. The
  filter bar used 0 both for "all actions" and "no actions", so turning every
  action off left all rows visible; an explicit no-actions sentinel fixes it.
  The inverse is applied at most once per physical click, and the context
  menu offers "Show only excluded items" / "Show all decisions". Legacy
  app-default.log settings are ignored by file name so old nested paths
  cannot pin the log name.
- Fixed the drawing artefact where the Decisions column kept a framed,
  striped area below the last row after the journal was repainted: the table
  views now use NoFrame and the custom full-height border painting is gone.
- Sync and Verify start disabled until a comparison makes them actionable;
  both the toolbar buttons and the menu actions follow the plan state.
- On exit, a profile that differs from the one loaded (for example after
  "Use as Source/Destination...") prompts to save, naming the changed fields.
  The prompt offers Save, Save As... and Don't Save, so a modified profile can
  be stored under a new name.
- New "Use as Source/Destination..." context action on directory rows. It
  dives into the folder on both sides (Use as Both / Cancel), optionally
  shortens the permanent filter rules by the eliminated directory prefix, and
  marks the comparison stale with a reminder to Compare again and Save/Save As
  the profile.
- Folded full paths are computed lazily, saving a full lowercase pass over
  every path during compare. More sub-phase timings are available when timing
  diagnostics are enabled, for further performance analysis.
- External tools support qpy's placeholder expansion; the diff command uses
  the configured command with `%a`/`%A` and quoted paths stay one argument.

### Changed

- Changing the sync mode marks an existing comparison stale, disables
  Sync/Verify and orange-badges the Compare icon until a fresh comparison.
- “Apply the decision filters to directories” now follows qpy semantics: off
  by default so directory rows ignore decision filters, on makes a directory
  a faded, uncounted parent when its own change is filtered out.
- Obsolete “Actions”/“Action” labels were renamed to “Decisions”, including
  the menu, decision colours, filter tooltips and the comparison column.
- The overview rebuild keeps the chosen sort and the folded totals.

### Packaging

- The Debian package is `0.2.0-0` and installs the refreshed desktop entry,
  icon and launcher.
- The shared example profile is packaged as
  `/usr/share/doc/qt-rsync/examples/profile.json` and is also available as
  `examples/profile.json` in the checkout.

## 0.1.0 — 2026-11-24

KDE dark-theme and final UI parity pass.

### Added

- File/Edit/View/Decisions/Help menus, a mirrored application-menu button and
  window-level shortcuts for F1–F12, Ctrl+Z, Ctrl+Shift+Z and find actions.
- Full synchronization confirmation dialog: fingerprint, endpoints, backup
  state, counts grid, destructive warning, command preview and decision rules.
- qpy-style profile editor with Transfer, Transfer options, Conflict policy,
  Comparison, Preservation, Backup and Filters tabs plus a numbered filter
  editor with rsync syntax highlighting, line preview, import/export/help and
  backup browse/open buttons.
- Settings Tools tab with the external-tool table (name, command, options,
  enabled), add/edit/remove dialogs and a diff-tool command field.
- Settings Logging tab with an editable log file and browse button.
- Help/How-To and About dialogs.
- State badges on Compare, Preserve, Verify, Profile and Filters.
- Desktop integration: `qt-rsync.desktop`, scalable `qt-rsync.svg`, Qt
  resource embedding, window icon and CMake install rules.
- Debian packaging (`debian/`) derived from qpy-rsync with a 0.1.0 changelog,
  architecture-any binary package, desktop/icon install and build-only CMake
  configuration.
- Search field with next/previous match, status and keyboard shortcuts.
- Open-button context menus and local diff launching through the configured
  tool (meld by default).
- Profile editor and open-button access to the backup configuration.

### Changed

- The app inherits the platform style and palette. Under KDE it uses Breeze
  rather than a forced Fusion style, fixing wrong colours, separators and
  button frames.
- Replaced the QToolBar with qpy's plain 40×40 button row so Breeze draws
  visible button frames.
- Matched qpy tooltips for the mode selector, endpoints, toolbar, search,
  location buttons and filter checkboxes.
- Excluded count moved onto the Excluded checkbox; Undo moved to the start of
  the decisions bar with `edit-undo-symbolic`.
- The toolbar separator now sits between Inventory and Synchronize instead of
  before the mode selector, matching qpy-rsync.
- The overview now summarises only the rows currently displayed after action
  filters, unchanged gating and exclusions.
- The journal records the compare command, parse/run timing, preserved
  decisions, selected summary, inventory command, metadata count, completion
  state and total ready time, and scrolls to the newest line.
- Main-window geometry, state, layout mode and splitter positions are stored
  and restored. qpy-rsync's base64 window state is decoded directly.
- XDG migration now merges qpy-rsync settings when qt-rsync files already
  exist, including window geometry, splitter state and cached logs.
- Compare declares completion only after the destination metadata listing
  finishes; Compare/Sync/Verify stay unavailable until then.
- Sorting any comparison column sorts the shared data and updates the
  indicators on all three panes.
- Overview directories start collapsed; only the synthetic Total row is open.
- `--version` includes the checkout commit hash.
- Layout modes now work: Normal, Compare only and Compare with overview.
- Overview statistics use labels instead of painter text, so entries cannot
  be clipped and each action keeps its tooltip.
- Overview and comparison columns stretch the item column and end at the
  viewport edge.
- Verification defaults to off; its toolbar button and menu entry are hidden
  until Advanced settings enables them.
- Action rows use qpy's default colours; settings changes apply immediately.
- The synchronization filter file uses the qpy-style `qt-rsync-plan-*.rules`
  name.

### Fixed

- Unchanged files no longer appear after Compare. They are inventory-only and
  appear only while the Unchanged toggle is on. The destination listing is
  cached during Compare, so an inventory request lists only Source, intersects
  it with the cached destination, preserves source sizes/times and merges each
  unchanged path once.
- Unchecked decision boxes are now empty outlines instead of filled blue
  boxes indistinguishable from checked ones.
- The decision-column borders continue to the bottom of the view.
- File rows leave the Items column blank instead of showing `0`.
- Root, directory and unchanged-item text uses a lighter slate colour suitable
  for dark themes.
- Filter checkboxes no longer keep Breeze's focus underline after a pointer
  click.
- The progress bar is hidden when Compare, inventory, Verify or Sync
  completes, instead of remaining at 100 %.
- Removed the leftover `DELEGATE CLICK` terminal diagnostic.
- Excluded count resets on a new comparison; profile filter changes mark the
  comparison stale.
- Local diff actions report clearly when a remote endpoint or a one-sided
  file prevents opening the tool.

## 0.0.9 — 2026-11-23

Native-view parity and UI feedback.

### Added

- Ported qpy's drawn action/file icons, exact control sizes and native
  delegate/overview widgets.
- Inventory of unchanged items from both endpoints.
- Theme icon names with drawn fallbacks and the qpy verify default.

### Fixed

- Delegate decision clicks use a pane-independent decision role.
- Folder aggregates, unchecked checkbox rendering, excluded filter toggles and
  real-rsync exclusions.
- X11 keyboard decisions when Space reaches the table viewport.

## 0.0.8 — 2026-11-23

qpy layout parity.

### Added

- Real qpy layout: icon toolbar, Source/ActionFilterBar/Destination row,
  comparison above command preview, journal and overview, and a State bar.
- Full row context menu and decision reset actions.
- Header sorting in comparison lists and the overview.
- X11 keyboard folding, context-menu shortcuts and F5/F8/F9/F10 shortcuts.
- Alternating rows, tree chevrons, overview share bars and a journal filter.

## 0.0.7 — 2026-11-23

Correctness and real-sync validation.

### Added

- Real verification comparison, settings handling and process cancellation.
- Destructive-delete and mirror-mode end-to-end tests.
- Validation of real mirror sync against a disposable tree.

## 0.0.6 — 2026-11-23

Real-tree and SSH parity.

### Fixed

- Root names, totals, destination sizes and action-coloured rows.
- SSH profile endpoint preservation and auto-loaded profile endpoints.
- Column widths and icons on rows absent from one side.
- Undo visibility and folder aggregates.

### Added

- C++ action/file icons, X11 parity verification, keyboard folding and
  collapse context menu.

## 0.0.5 — 2026-11-23

Profiles and lifecycle.

### Added

- Profile menu, cached-profile startup and locked-profile dialog with retry,
  temporary copy and no-changes quit.
- Temporary-profile cleanup, log promotion and XDG path migration from
  qpy-rsync.

## 0.0.4 — 2026-11-23

Plan, verification and synchronization.

### Added

- Verify dry run, synchronization confirmation, command preview and
  decision-rule preview.
- Stale-after-sync behaviour and a journal with progress reporting and
  cancellation.

## 0.0.3 — 2026-11-23

First vertical slice.

### Added

- Lifted native `DataStore`, table/overview models, three synchronized panes
  and the first real Compare through `QProcess`.
- Decision delegate, Space handling, linked sorting/selection, statistics
  strip, context menus, header editor and initial settings pages.

## 0.0.2 — 2026-11-23

Core semantics in C++.

### Added

- Decisions, filters, execution plans, fingerprints, rsync command specs,
  profiles, XDG storage and PID locks.
- 41 QtTest core cases, with argv construction checked against qpy-rsync.

## 0.0.1 — 2026-11-23

Initial scaffold.

### Added

- CMake/Ninja C++20 build against Qt 6, separate core/model/ui libraries and a
  single `qt-rsync` GUI executable.
- Inherited qpy launcher options via `QCommandLineParser`: `--dir-pair`,
  `--backup`, `--mode`, `--compare`, `--log-file`, `--no-log-file`,
  `--version` and `--help`.
- Initial core/model/ui skeletons, C++-constructed widgets, first QtTest case,
  architecture decisions and the phased port plan.
