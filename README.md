# qt-rsync

`qt-rsync` is a graphical frontend for `rsync` for the Linux desktop, written
in pure Qt 6 and C++20. It is a direct port of
[qpy-rsync](https://github.com/eugenesan/qpy-rsync): the same decision
semantics, execution plan, filter rules, rsync command construction, profiles
and UI model, with **no Python runtime and no second internal state**.

It compares two locations with a real `rsync --dry-run`, shows what would
change in a flat, sortable list, lets you decide item by item what to do, and
only writes after you have reviewed the plan and confirmed it. Every command
stays inspectable and no file is touched without a preview.

![The main window of qt-rsync](resources/main-window.png)

## What it does

- compares a local folder with another local folder, or with one folder on a
  remote host over SSH
- shows the source, the decision and the destination of every item in one flat
  list, with the folders painted as a hierarchy
- lets you include or exclude changed items and folders (unchanged items have
  nothing to decide)
- excludes items for the duration of one comparison, and folds folders away
  while you read a large tree
- keeps one ordered list of rsync include and exclude rules, with a live
  preview of the command
- takes a backup of everything it changes, in a directory you choose
- verifies the selected decisions in a review dialog — against the comparison
  you reviewed, or with an optional second dry run — and can require that
  verification before writing
- reports the progress, keeps a journal of every command, and can log the raw
  rsync output to a separate file
- opens an item in an external diff tool, or in any external tool you
  configure
- summarizes folders in a Visual or Sync overview with item counts, sizes and
  shares
- keeps one C++ decision store and one comparison dataset; the views only
  project them

## Using it

### 1. Enter the two locations

Both fields accept the same syntax:

```text
/home/alice/data          a local folder
~/data                    a local folder, ~ is expanded
server:/srv/data          a folder on a remote host
alice@server:/srv/data    a folder on a remote host, with a user
```

At most one side may be remote. `Host` aliases from `~/.ssh/config` work as
they do for `rsync`. Press **Enter** in the destination field to start the
comparison when both sides are filled in.

### 2. Choose the method

| Method | Behaviour |
|---|---|
| **Update** | copies new and changed items, keeps what only exists in the destination |
| **Mirror** | makes the destination match the source, deleting the items that only exist there |
| **New Only** | copies only the items that are missing in the destination |

Changing the method after a comparison marks it stale, disables Sync (and
verification inside the review dialog) and badges Compare until a fresh
comparison. Reverting the change makes the comparison current again.
**Preserve Decisions** stays as you set it.

### 3. Compare

**Compare** (F5) runs `rsync --dry-run`. The list fills with the items that
rsync reported, grouped by folder. The three panes stay synchronized: the
source on the left, the decision in the middle, the destination on the right.

The decision pane carries a checkbox for every changed item. Checking an item
includes it in the synchronization, unchecking it excludes it. A folder decides
for everything below it, and a child can override its folder. Unchanged files
have no checkbox: there is nothing to synchronize. An unchanged folder becomes
decidable only while a changed row sits below it. **Preserve Decisions** keeps
manual decisions (and their undo history) across the next comparison; its green
check shows the setting and a blue badge shows that decisions were carried into
the current comparison.

### 4. Filter, fold and exclude

The filter field above the panes matches the names of the items, or their
relative path when the pattern contains a slash. Shell-style globs work
(`*.jpg`, `file?.txt`, `[0-9]*`). A pattern that ends with a slash matches
the folder with that name exactly, and retains its complete subtree.

```text
guide        matches names containing "guide"
*.py         matches Python filenames
file?.txt    uses ? for one character
[0-9]*       matches names beginning with a digit
*            shows all changed objects
.            matches names containing a literal period
docs/        matches the docs folder exactly and retains its subtree
```

The branch marker in front of a folder folds its contents out of the list.
Folding is a view-only operation: the synchronization, the totals and the
overview keep every item.

**Space** excludes the selected item, except an unchanged file with no changes
below it. An excluded item is left out of the synchronization, stays in the
comparison so that you can restore it, and is forgotten with the next
comparison. The checkbox in the decision column includes or excludes an item;
the glyph beside it shows the action (`+` create, `↑` update, `←` delete, `×`
destructive, `=` unchanged). *Show excluded items* in the filter bar reveals
excluded rows, and its right-click menu offers *Reset All Exclusions*. **Exclude
via Filter** is the way to keep an unchanged item out of future comparisons.

The checkboxes above the panes filter the list by decision. A plain click
toggles one decision, **Ctrl+click** inverts the bar so that only the clicked
decision is shown, and the right-click menu of a checkbox offers *Show only
this*, *Show everything but this*, *Show all* and *Reset to default*. The
folder toggle next to them applies the same filters to reported directories:
off, directories ignore the decision filters; on, a directory whose own
change is filtered out stays as a faded parent when it still contains visible
items. The final toggle selects the **overview mode** (Visual or Sync); it is a
lens on the overview, not a list filter.

### 5. Verify and synchronize

**Synchronize** (F8) opens the review dialog: the endpoints, the counts, the
destructive operations, the backup configuration, the decision rules and the
rsync command (hover **Verify** or **Synchronize Now** to see the command each
runs). **Verify** checks the selected decisions against the comparison you
reviewed; with **Settings → Advanced → Verify with a second rsync dry run** it
instead runs a second dry run. Verification shows progress and its Cancel button
becomes **Stop**; the outcome is Verified, Mismatch, Failed or Cancelled. A
mismatch writes `<profile>-report-<timestamp>.txt` plus two full lists in the
per-process temporary directory, and the dialog's **Show Details...** opens the
report while the app runs. With
**Require verification before synchronizing** on, Synchronize Now stays
disabled until Verify succeeds; otherwise a mismatch only warns. After you
confirm, a write-capable `rsync` runs with the plan. **Compare again after
synchronization** is on by default; if you leave it off the comparison stays
stale until you press Compare, so the journal still shows what the sync did.

The dialog can also **Dry run instead of synchronizing**: it runs the sync
command with `--dry-run` and stops there, journaling the advisory tree-basis
lines. This is mainly useful with a profile that selects `--fuzzy-tree`; it
does not change the plan and writes nothing. **Review the rsync log
afterwards** opens `<profile>-rsync.log` after the run. It is never greyed out
and enables raw rsync logging temporarily for that run without changing
settings. The Log menu groups
"Open journal log"/"Open rsync log" and one "Clear logs..." entry; the
clearing dialog shows the journal and rsync-log sizes so either or both can be
cleared. Clearing stays available after raw logging is disabled, and clearing
the journal writes a fresh session header with the profile and rsync program
details. Raw runs are framed by `[qt-rsync:<run>:start] <timestamp>` and
`[qt-rsync:<run>:finish] <timestamp> [finished in X.XXs]` marker lines, with
blank lines around each block and no prefix on the rsync lines themselves.
The journal
header has buttons to jump to the beginning, the previous operation, the next
operation or the end; each operation starts at a yellow `$ ` command line.
Journal timestamps are rounded to seconds and slightly faded; the session log
keeps the full date and millisecond timestamps. Check **Show live rsync
output** in the same dialog to open a modeless tail window during the run
(dry or real): itemized lines are shown readably, progress updates collapse
onto one line, and the window stays open with start/finish marker lines
afterwards.
When backups are enabled the command also passes `--info=backup1`, so each
`backed up X to Y` reaches the raw log and this window. Lines are coloured
by operation — create/update/metadata/delete use the decision colours,
backups are pink and tree-basis matches blue (brightened on dark palettes).
The Log button menu also has **View journal log** / **View rsync log**,
which open the same shower as a viewer with beginning, previous/next entry
and end buttons. The viewer polls the file for new lines (partial lines wait
for their newline), has a Follow-tail toggle and a Reload button, and
reloads itself if the log is cleared.

![The review dialog of a synchronization](resources/sync-dialog.png)

### Overview

The overview summarizes the comparison by folder. **Total** carries the whole
selection, the synthetic **Files** row lists the objects that live in the
compared folder itself, and every folder shows its items, size and share of
its parent. A reported directory counts as one item of its parent; synthesized
navigation folders and faded, filtered-out parents do not. Both modes are plain
trees that start collapsed and sort by share by default.

The **overview mode** toggle beside *Apply filters to directories* switches
between:

- **Visual** — the rows the list shows, following the action filters, *Show
  excluded* and *Show unchanged*. Statistics count those rows, including
  excluded ones under *Show only excluded*.
- **Sync** — what Synchronize will do, including items hidden by filters and
  leaving out excluded and kept destination-only items.

The choice is remembered in `overview/sync-mode`. Click the **go-jump** icon to
the left of a folder to reveal it in the comparison panes; a normal click still
selects and expands the folder. Press **Space** on a folder to exclude it, or
use its right-click menu to exclude, restore, use it as a location, or add an
rsync filter. **Ctrl+Tab** cycles Normal, Compare only and Compare with
overview.

### Filters, backups and profiles

- **Filters** (F2) maintains the ordered include and exclude rules. The first
  matching rsync rule wins, and the rules apply to the comparison and to the
  execution. An excluded folder is written as one wildcard rule for its whole
  tree, with include rules first for any nested item that was explicitly kept;
  a large excluded folder no longer creates a rule per descendant.
- The **backup directory** turns on rsync's `--backup` for everything that is
  changed or removed on the destination, unless **Enable backups** is
  unchecked (the path is kept and the path/protection controls are disabled);
  syncs pass `--info=backup1` so rsync names each
  backup it makes. When the backup folder lies inside
  the compared tree, it is protected automatically.
- **Save Profile** and **Load Profile** (Profiles menu, F3) store the
  endpoints, the method, the rules and the backup settings. **Default
  profile** (D) loads or creates `default.json` for editing and as the base
  profile for command-line launches. A profile with an empty backup path
  starts and saves with backups disabled. Profile locks prevent two instances
  from writing the same profile at once.

### Fuzzy basis and delete timing

Edit Profile → Transfer options → **Fuzzy basis** offers:

- **Off** — no fuzzy search.
- **`--fuzzy`** — looks only in the file's own destination directory.
- **`--fuzzy-tree`** — searches the whole destination tree (requires the
  patched rsync; the startup journal reports plain, extended and link
  support).
- **Both** — tries the tree first and falls back to `--fuzzy`.

With tree matching active, the command uses the strongest locally supported
mode — `--fuzzy-tree-link` if selected, otherwise `--fuzzy-tree-extended`,
otherwise `--fuzzy-tree` — and always passes `--info=copy1`. Whole-file is
an independent selector: **Auto** adds neither flag, **Whole file** passes
`--whole-file` (for example for slow spinning disks), and **Force delta**
passes `--no-whole-file` (needed to keep delta/basis transfer on local
copies). The separate **Share inodes for tree matches
(`--fuzzy-tree-link`)** checkbox is opt-in, disabled without tree matching:
it allows exact extraneous matches to be hard-linked when `--delete` is active
and attributes match, and same-size/same-second delta bases to be verified
and then linked; inode sharing is visible in the destination.

**Both is rarely needed.** The tree search already covers same-directory
candidates, except when a same-directory basis is more than 4× smaller or
larger than the new file — the rotating-log case, where a log grows a lot
between runs — or when alternate basis trees are configured with
`--compare-dest`/`--copy-dest`/`--link-dest` and `-yy`; qt-rsync does not set
those.

Choosing `--fuzzy` or **Both** forces **Delete timing** to *After*. That keeps
a same-directory basis from being deleted before it is used, but the
destination can temporarily hold both old and new data — roughly twice its
size, plus backups — until the final delete. On large trees this can be a real
space cost. **`--fuzzy-tree` alone keeps the chosen delete timing**
(Before/During/Delay/After); rsync defers only the deletion of a basis it
actually uses, or of a directory containing one, until the transfer is
finished.

The Delete timing tooltip repeats the forced-*After* warning and points to the
Fuzzy basis tooltip for the full trade-off.

### External tools

The settings have a *Tools* page that lists the tools the context menu of a
row offers. A tool is a command with placeholders:

| Placeholder | Meaning |
|---|---|
| `%a` | the full path of the item in the pane you clicked |
| `%f` | its file name, `%x` its extension, `%b` the name without it |
| `%d` | its directory |
| `%A` | the full path of the item in the other pane |
| `%F` | its file name, `%X` its extension, `%B` the name without it |
| `%D` | its directory |
| `%R` `%U` `%V` `%W` `%P` | the host, the user, `@`, `:` and `://` of the other pane |
| `%T` `%O` | the name and the options of the tool |
| `%%` | a literal percent |

```text
kate %d/%f
meld %D %d
scp %d/%f %U%V%R%W%D/%F
```

The **diff tool** is the fixed first row of this table: it can be renamed,
disabled, given options and enabled on directories, but not removed. An empty
command uses the tool detected from Git's configuration or the installed
fallbacks (Meld, KDiff3, Kompare, Vimdiff). With **Allowed on directories**
it can diff folders as well as files.

Every other tool also has **Allowed on directories**, off by default; tools
without it are hidden for folder rows. While editing a tool command, an
*Unknown placeholder(s)* warning names any placeholder the app does not
recognise.

Two more flags suit CLI tools:

- **Send the tool's output to the Journal** runs the command in the background
  and appends its stdout and stderr, with the exit status, to the journal and
  session log.
- **Run the tool in a terminal window** starts the command in the system
  terminal emulator (`x-terminal-emulator`, Konsole, xfce4-terminal,
  gnome-terminal, xterm, kitty or Alacritty). The command line is journaled;
  terminal output stays in the terminal, so Journal mode is disabled while
  this is selected.

Both flags are visible as columns in the Tools table.

The context menu lists up to nine tools directly as **Open with TOOL** with
the keys 1–9; any further tools go into an **Open with ...** submenu. The
diff tool is the first entry when it is offered for the selected item.

### Sounds

**Settings → General → Play a sound when a comparison or a sync finishes**
(`sound/enabled`, off by default) enables completion and warning sounds for
Compare, Inventory, Verify and Synchronize. The app asks the desktop theme for
standard event sounds via `canberra-gtk-play`, then tries `pw-play`/`paplay`
with freedesktop sound files, and finally falls back to the terminal bell. No
audio files are bundled with qt-rsync.

![Settings, including the decision colours](resources/settings-dialog.png)

### Keyboard

| Key | Action |
|---|---|
| F1 | the how-to |
| F2 | filters |
| F3 | the profiles menu |
| F4 | edit the profile |
| F5 / F6 / F7 | compare, layouts menu, logs menu |
| F8 | review, verify and synchronize |
| F10 / F11 | cancel a running operation, pause it |
| F12 | cycle the synchronization method |
| Ctrl+F | focus the search field (Esc restores the previous pane and row) |
| Ctrl+G / Ctrl+Shift+G | find next / previous; focus moves to the result |
| Ctrl+S / Ctrl+D / Ctrl+N / Ctrl+W | focus the Source / Destination / Decisions / Overview pane |
| Tab / Shift+Tab | cycle focus between Source, Decisions and Destination |
| hold Shift | after 400 ms, show the focused item's tooltip; any other event cancels the wait or closes it |
| Ctrl+[ / Ctrl+] | focus the Source / Destination location field (Esc ends editing) |
| Alt / Ctrl+1..6, 8, 9 | click / invert Excluded, the five actions, Show unchanged, the directory filter (there is no 7) |
| Ctrl+Tab / Ctrl+Shift+Tab | next / previous layout |
| Enter / Alt+Enter | open the item context menu |
| Ctrl+, | the settings |
| Ctrl+Z / Ctrl+Shift+Z | undo / redo a decision |
| Space | exclude the selected item |
| Home / End | jump to the first / last visible item |
| Ctrl+Up / Ctrl+Down | jump to the parent / first child |
| Left / Right | fold/unfold a folder, then move to its parent / first child |
| Ctrl+click | invert the decision filter |
| Esc | clear the filter field, end editing in a location field, or leave the search field |
| Ctrl+Q | quit |

Inside the context menu: **P** copy path, **F** copy filename, **R** copy
relative path, **O** open file, **D** open directory / file location,
**Del** open the delete submenu, **X** open the exclude-via-filter submenu,
**C** collapse all, **E** expand all, and **1–9** run the corresponding
**Open with** tool. **Esc** closes the menu.

Typing in the search field moves the selection but keeps the cursor there;
Ctrl+G, Ctrl+Shift+G and Enter jump to the result and give the keyboard to
the pane where the search started. Pressing Esc in the search field clears
the search and restores that pane and its previously selected row.

Holding **Shift** for 400 ms while a comparison pane has focus shows the same
tooltip the item has on hover, without moving the mouse. Any other keyboard
or pointer event during that wait cancels it (for example Shift+Up/Down to
extend a selection). Once shown, it closes when Shift is released, on any
other keyboard or pointer event, when the window loses focus, or after ten
seconds.

## Requirements

- Linux
- Qt 6.4 or newer (Core, GUI, Widgets, DBus)
- CMake 3.20 or newer, Ninja and a C++20 compiler
- rsync 3.x
- OpenSSH for remote endpoints, with a passwordless key or a running ssh-agent
  (interactive password prompting is not implemented)
- `setsid` from util-linux for remote operations
- optionally, KDE Breeze for the matching desktop appearance

## Running under X11 with KDE

The app never forces a widget style. In a KDE Plasma session it inherits the
Breeze style and the configured colour scheme, including the dark palette.
Launch it from that session, or point Qt at one explicitly:

```sh
DISPLAY=:50 QT_QPA_PLATFORM=xcb QT_QPA_PLATFORMTHEME=kde XDG_CURRENT_DESKTOP=KDE \
  QT_XCB_GL_INTEGRATION=none "${QT_RSYNC_BUILD_DIR:-/tmp/opencode/qt-rsync-build}/bin/qt-rsync"
```

- `DISPLAY=:0` (or `:50`) selects the X server; `xdotool` and `wmctrl` can drive
  the window for manual checks.
- `QT_QPA_PLATFORMTHEME=kde` and `XDG_CURRENT_DESKTOP=KDE` load the KDE platform
  theme. The palette comes from `~/.config/kdeglobals` (or `XDG_CONFIG_HOME`);
  without them Qt may fall back to a light Fusion look.
- Qt switches such as `-style Breeze` and `-platform xcb` are accepted and
  passed through to Qt.
- Tests set `QT_QPA_PLATFORM=offscreen` and need no X server. Remote runs work
  headlessly with key-only authentication; no display or askpass helper is
  needed.

The screenshots in this README were captured with Breeze on X11.

## Build

```sh
QT_RSYNC_BUILD_DIR=/tmp/opencode/qt-rsync-build ./build.sh   # build only
"$QT_RSYNC_BUILD_DIR/bin/qt-rsync" --help
./test.sh                        # configure, build and run all QtTest cases
```

`build.sh` accepts extra CMake arguments, for example
`./build.sh -DQT_RSYNC_BUILD_TESTS=OFF`. The default build directory is
`/tmp/opencode/qt-rsync-build`; set `QT_RSYNC_BUILD_DIR` to override it.

Install the binary, desktop entry and icon with:

```sh
cmake --install "$QT_RSYNC_BUILD_DIR" --prefix /usr/local
```

`"$QT_RSYNC_BUILD_DIR/bin/qt-rsync" --version` includes the build's source
revision, so a shared binary can be traced to its origin.

### Command line options

There is one executable, `qt-rsync`; startup options are carried over from the
qpy-rsync GUI launcher. Unrecognised arguments are left in `argv` for Qt, so
switches such as `-style Breeze` work.

| Option | Meaning |
|---|---|
| `--dir-pair SOURCE DESTINATION`, `-d` | Populate Source and Destination. Also accepted: `-dirpair`, `-dirpar`. Required with `--compare` unless `--profile` is given. |
| `--profile PROFILE`, `-profile`, `-p` | Use PROFILE (name, JSON path, or `default.json`) as the base profile for this launch. |
| `--backup DIRECTORY` | Override the backup directory. |
| `--mode MODE` | `update`, `mirror` or `new-only`; only overrides the profile when given. |
| `--compare` | Start a comparison once the event loop initializes. |
| `--no-log-file` | Disable both persistent logs (session journal and raw rsync output) for this launch. |
| `--rsync-path PATH` | Use PATH as the **local** rsync executable; overrides Settings → Advanced → Rsync program for this launch. |
| `--debug` | Include diagnostics in the session log for this launch, without changing the setting. |
| `--version` | Print version and build, then exit. |
| `--help`, `-help`, `-h` | Show the Markdown How-To dialog and exit. |

`--profile` with `--dir-pair`, `--backup`, `--mode` or other launch overrides
runs in an isolated temporary copy and never modifies the base profile.
Without `--profile`, `--dir-pair` uses `default.json` (or built-in defaults).
The log paths are derived from the profile name and cannot be overridden from
the command line. For example, to fill both locations and start a comparison
immediately:

```sh
$QT_RSYNC_BUILD_DIR/bin/qt-rsync --dir-pair /home/alice/data server:/srv/data --compare
```

**Settings → Advanced → Rsync program** selects the rsync executable on *this*
host (default `rsync`). A bare name is found on `PATH`; an absolute path or one
starting with `~/` must name an executable file, otherwise the operation is
refused with the reason in the status bar. `--rsync-path` wins over the setting
for one launch. Do not confuse this with rsync's own remote `--rsync-path`
option, which names rsync on the remote host: this setting changes the local
program for both local and remote operations (remote runs still use
`setsid --wait`), and the review dialog's command preview shows the program
that will run.

`build.sh` and `test.sh` accept `--build-dir PATH` (or a bare first path) to
override the `QT_RSYNC_BUILD_DIR` environment variable; remaining arguments
are passed to CMake.

## Debian package

```sh
dpkg-buildpackage -us -uc -b -d
sudo apt install ../qt-rsync_0.4.4-0_amd64.deb
```

The package installs `/usr/bin/qt-rsync`, the desktop entry and the scalable
icon. It depends on Qt 6 and rsync; KDE Breeze is recommended for the matching
desktop appearance.

## Files and locations

| Path | Content |
|---|---|
| `~/.config/qt-rsync/profiles/` | JSON profiles (`*.json`) |
| `<profile>.lock` | PID lock beside a profile; stale locks are taken over automatically |
| `~/.config/qt-rsync/settingsrc` | Configuration: logging, sound, search, size format, verification, decisions, advanced (`overview/sync-mode`, rsync program, inventory preload, two-pass), tools, colours, comparison options, current profile |
| `$XDG_STATE_HOME/qt-rsyncstaterc` (default `~/.local/state/qt-rsyncstaterc`) | Window geometry, splitter/layout/column state, dialog sizes and other session state |
| `$XDG_CACHE_HOME/qt-rsync/<profile>-journal.log` | Session journal with commands, decisions and diagnostics (when logging is enabled) |
| `$XDG_CACHE_HOME/qt-rsync/<profile>-rsync.log` | Raw rsync output for the selected run types (when *Log raw rsync output* is enabled in Settings → Logging, which also requires *Enable logging*) |
| `<QDir::tempPath()>/qt-rsync.<PID>/plan.rules` | Decision rules shared by Verify and Synchronize |
| `<QDir::tempPath()>/qt-rsync.<PID>/rsync-<n>` | One stdout spool file per rsync run |
| `<QDir::tempPath()>/qt-rsync.<PID>/diff/<filename>` | Remote file staged for the diff tool |
| `<QDir::tempPath()>/qt-rsync.<PID>/<profile>-<purpose>-<timestamp>.txt` | Verification mismatch report, plan and full comparison/rsync lists (`purpose` is `report`, `plan`, `comparison` or `rsync`) |

The `qt-rsync.<PID>` directory is created when the window opens and removed
recursively when it closes; its files are temporary. Profile names are
sanitized before they are used in any of these filenames. All settings and
widget state are plain INI scalars, so these files can be read and edited by
hand; profiles are JSON. There is no base64 encoding, no import or migration
of qpy-rsync settings or profiles, and no handling of legacy keys, filenames
or formats — pre-1.x files are ignored, not upgraded.

## Remote hosts

Remote endpoints use OpenSSH exactly as `rsync` does; the app stores no remote
credentials. A remote run needs:

- a reachable sshd on the host and a working `rsync` there;
- a passwordless key or a key loaded into `ssh-agent` — encrypted keys and
  interactive password prompts are **not supported**;
- the host key pre-accepted through OpenSSH's normal prompt (run
  `ssh user@host` once beforehand); aliases from `~/.ssh/config` work;
- `setsid` from util-linux for the local remote-run wrapper.

Runs work headlessly: no X display and no askpass helper are needed, no helper
is searched for, and interactive passwords are never requested. A
terminal-interactive mode is **not implemented**. Remote rsync runs through
`setsid --wait`, which needs `util-linux`.

## Layout

```text
src/app/     entry point, CLI parsing, XDG/Qt environment setup
src/core/    domain: changes, decisions, filters, plan, command, parser, storage
src/model/   Qt item models over one C++ DataStore (lifted from native-hybrid)
src/ui/      main window, comparison panes, overview, settings, dialogs
resources/   icon, desktop entry and README screenshots
tests/       QtTest suite (core + UI)
docs/        architecture decisions, code map and testing notes
```

## Design constraint

There is exactly one decision store and one comparison dataset, both owned in
C++. The UI models only project them. This is the central lesson from the
qpy-rsync hybrid phase and is documented in ADR-002
([`docs/decisions.md`](docs/decisions.md)).

### Differences from qpy-rsync

- Pure C++20 / Qt 6 Widgets: no Python runtime, no headless CLI, no QML or
  `.ui` files, and no Python/native dual view.
- qt-rsync-native XDG paths; qpy settings and profiles are neither imported
  nor migrated. Profiles are JSON, settings are plain INI values (no base64).
- Byte-size columns 9/10 are hidden by default; recent profiles are ordered by
  modification time; timing diagnostics go to the session journal/log, not to
  a separate perf-log file.
- Verification inside the F8 review dialog and the overview's Visual/Sync modes
  are Qt-only additions at qpy 0.4.1; completion sounds and the unchanged-row
  decision rule are shared with qpy's Python view.
- The test-level N/A list is in [`docs/testing.md`](docs/testing.md).
- With a patched rsync that supports `--fuzzy-tree`, a profile can choose a
  fuzzy basis in Edit Profile → Transfer options: Off, `--fuzzy` (same
  directory), `--fuzzy-tree` (whole destination tree) or both, plus an
  opt-in `--fuzzy-tree-link` inode-sharing checkbox. Commands prefer link
  over extended over plain tree with `--info=copy1`; whole-file is a
  three-way choice (Auto adds neither flag, Whole file passes
  `--whole-file`, Force delta passes `--no-whole-file`). Concurrent
  Compare/Verify/Sync starts are refused while another operation is
  running or paused.
  Compare and synchronization send the selected mode so a remote source or
  destination is checked before the transfer; when a remote rejects link or
  extended, or refuses baseline fuzzy-tree with filters, the run drops the
  tree matching rather than using upstream 3.5.3's limited baseline, with
  link falling back to extended once. Verify and inventory keep their plain
  output contract.
  The startup journal reports the local rsync path, version and local
  plain/extended/link support, and the journal records remote results and
  fallbacks in colour.

## Development and debugging

```sh
QT_RSYNC_BUILD_DIR=/path/to/build ./build.sh   # build only
QT_RSYNC_BUILD_DIR=/path/to/build ./test.sh    # build + all QtTest cases
ctest --test-dir /path/to/build --output-on-failure
QT_QPA_PLATFORM=offscreen "$QT_RSYNC_BUILD_DIR/tests/ui_tests" <FunctionName>  # one case
```

Qt tests use `Qt6::Test` with the `offscreen` platform, so no X server is
needed. Settings → Advanced offers one **Include diagnostics in the session
log** checkbox (`logging/timing`, off by default). It records phase timings
plus rsync/SSH commands, process state, exit codes and samples of
stdout/stderr in the journal and
`$XDG_CACHE_HOME/qt-rsync/<profile>-journal.log`; the volume is low. It applies immediately, and `--debug` enables the
same diagnostics for one launch without changing the setting. Raw rsync output
is controlled separately by *Log raw rsync output* in Settings → Logging;
it requires *Enable logging*, and its sub-options choose Compare, destination
metadata, Synchronization and Verification. `--no-log-file` disables both logs
for one launch, and Settings → Logging's size warning checks the combined
size of this profile's two logs.

The qpy-rsync suite in `/home/user/Develop/src/qpy-rsync/tests/unit` is the
behavioural oracle. `docs/bootstrap.md` is a hand-off prompt for continuing
this project in a new session. An opt-in large-tree benchmark is available with
`./build.sh -DQT_RSYNC_BUILD_BENCH=ON` and
`QT_QPA_PLATFORM=offscreen "$QT_RSYNC_BUILD_DIR/tests/bench_large"`; it is not
part of CTest.

## Troubleshooting

- **Sync disabled, Compare badged:** the comparison is stale after a location,
  method or filter change. Verify inside the review dialog is unavailable too.
  Press **Compare** before deciding again.
- **"Temporary profile name is locked" / locked-profile dialog:** another
  instance holds `<profile>.lock`. Check again, work on a temporary copy, or
  quit; do not delete the lock while the other instance is running.
- **Verify reports a mismatch:** the status bar and journal list missing and
  unexpected items. With *Require verification* on, Synchronize Now stays
  disabled; otherwise it only warns. Open **Show Details** or the
  `<profile>-report-*.txt` file in the `qt-rsync.<PID>` temp directory, then
  re-compare and review.
- **Remote operation fails or hangs:** check `ssh user@host`, the pre-accepted
  host key, the remote rsync, and that the key works without a passphrase
  (`ssh-add -l`). Interactive password prompts are not supported. Enable
  **Include diagnostics in the session log** (or pass `--debug`) to see the
  command and process state.
- **A rebuilt binary behaves like an older one:** when building over NFS, the
  mount can cache stale executables. Remount with
  `mount -o remount,nofacache,noac`.

## Documentation

| Document | Content |
|---|---|
| [`docs/code-map.md`](docs/code-map.md) | where each class, model, dialog and rule lives |
| [`docs/decisions.md`](docs/decisions.md) | the architecture decisions, including ADR-002 |
| [`docs/testing.md`](docs/testing.md) | test commands, oracle strategy and deliberate differences |
| [`docs/fuzzy-tree-gui-testing.md`](docs/fuzzy-tree-gui-testing.md) | repeatable X11 smoke test for the optional patched-rsync `--fuzzy-tree` |
| [`docs/bootstrap.md`](docs/bootstrap.md) | hand-off prompt for continuing the project in a new session |
| [`CHANGELOG.md`](CHANGELOG.md) | the history of every change |

Detailed product specifications, performance research and the native-view
experiment remain in the [qpy-rsync repository](https://github.com/eugenesan/qpy-rsync)
(`docs/design.md`, `docs/installation.md`, `docs/debugging.md`,
`docs/performance-analysis.md`, `native-hybrid/README.md`,
`native-qt-model/CONCLUSION.md`) and are not duplicated here. For Qt, the
equivalent host/SSH setup and build instructions are in **Requirements**,
**Build** and **Debian package** above.

## Safety status

qt-rsync is a young release. Synchronization is tested against disposable
trees, mirror-mode deletions and filtered transfers. The F8 review dialog,
verification (required or optional, against the reviewed comparison or a second
dry run) and the profile locks stand between a comparison and a write, and the
application never runs a command through a shell.

## License

GPL-3.0-or-later. See [`LICENSE`](LICENSE).
