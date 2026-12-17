# GUI smoke test for optional `--fuzzy-tree`

This repeats the qt-rsync part of the rsync fork's
`EXTENSIVE-TESTING-PLAN.md` (§8) against a real patched rsync, using the
actual GUI on an X display. It is a manual, opt-in check: the hermetic CTest
suite (`./test.sh`) uses a fake rsync and is always run first.

Everything below is disposable. Do not point it at real data: the Mirror
variant is write-capable and deletes destination-only files.

## 1. Prerequisites

```sh
QT_RSYNC_BUILD_DIR=/home/user/Develop/src/qt-rsync/build ./build.sh
R=/home/user/Develop/src/rsync/build/rsync-3.5.2+ds1/rsync
O=/home/user/Develop/src/rsync/work/pristine-build/rsync   # capability check only
command -v xdotool import                                   # X11 automation + screenshots
DISPLAY=:50 xdotool getdisplaygeometry                      # :50 or :0 on this machine
```

The patched binary reports plain `rsync 3.5.2`; only its `--help` contains
`--fuzzy-tree`. qt-rsync caches that probe by binary path, size and mtime.

## 2. Fixtures and isolated settings

```sh
cd /home/user/Develop/src/rsync
rm -rf /tmp/opencode/qt-ft
ROOT=$(testing/make-fixtures.py --root /tmp/opencode/qt-ft/fixtures \
       --size-mb 2 --sparse dir-move file-rename moved-edited \
       2>/dev/null | tail -1 | cut -d= -f2)
cp -a "$ROOT/dir-move"      /tmp/opencode/qt-ft/dir-move
cp -a "$ROOT/moved-edited"  /tmp/opencode/qt-ft/moved-edited
cp -a "$ROOT/file-rename"   /tmp/opencode/qt-ft/file-rename

mkdir -p /tmp/opencode/qt-ft/env/config/qt-rsync \
         /tmp/opencode/qt-ft/env/cache \
         /tmp/opencode/qt-ft/env/state
cat > /tmp/opencode/qt-ft/env/config/qt-rsync/settingsrc <<'EOF'
[logging]
enabled=true
rsync_output=true
EOF

In the GUI, open **Edit Profile** (F4) → Transfer options → Fuzzy basis and
select `--fuzzy-tree` (or Both). Alternatively write a profile JSON under
`<XDG_CONFIG_HOME>/qt-rsync/profiles/` with `transfer.fuzzy_tree: true` and
load it. The startup journal prints the resolved rsync path, version and
whether `--fuzzy-tree` is supported.
```

`rsync_output=true` is needed only to inspect itemized `hf`/`cf`/`*deleting`
lines; the journal always gets the aggregate and stats summary. Keep XDG
variables pointed at `/tmp/opencode/qt-ft/env/` for every launch so the real
user profile, logs and locks are untouched.

## 3. No-delete Update run (`dir-move`)

Launch with both locations filled and a comparison started:

```sh
cd /home/user/Develop/src/qt-rsync
DISPLAY=:50 \
XDG_CONFIG_HOME=/tmp/opencode/qt-ft/env/config \
XDG_STATE_HOME=/tmp/opencode/qt-ft/env/state \
XDG_CACHE_HOME=/tmp/opencode/qt-ft/env/cache \
./build/bin/qt-rsync --rsync-path "$R" \
  --dir-pair /tmp/opencode/qt-ft/dir-move/src /tmp/opencode/qt-ft/dir-move/dst \
  --compare
```

Once the status reads `Comparison complete`:

1. click the **Synchronize** toolbar button (or press F8) to open the review
   dialog;
2. confirm the command shows `--fuzzy-tree --info=copy1` and neither
   `--whole-file` nor `--no-whole-file` (ADR-016). Tick **Dry run instead of
   synchronizing** here to journal advisory basis lines without writing; it
   is mainly useful with `--fuzzy-tree`;
3. click **Synchronize Now**;
4. wait for `Synchronization complete`, then close the window.

The button coordinates below assume the default 1280x800 window centred on a
1920x1046 display; take a screenshot with `import -display :50 -window root
shot.png` and adjust if your layout differs.

Expected evidence:

```sh
J=/tmp/opencode/qt-ft/env/cache/qt-rsync/*-journal.log
RAW=/tmp/opencode/qt-ft/env/cache/qt-rsync/*-rsync.log

grep 'Tree basis' $J
# Tree basis: 3 match(es) - link 0, copy 3, delta 0
#   oldroot/.../alpha.dat => newroot/.../alpha.dat (copy)
#   ... Greek βήτα.dat ...                      (UTF-8 intact)

grep '\[synchronization\]' $RAW | grep -c 'found tree basis'   # 3
grep '\[synchronization\]' $RAW | grep -c 'cf++++'             # 3
grep '\[synchronization\]' $RAW | grep -c '\*deleting'        # 0
grep '\[synchronization\]' $RAW | grep 'blocks touched'        # 0 on a reflink/sparse fixture
diff -r /tmp/opencode/qt-ft/dir-move/src/newroot \
        /tmp/opencode/qt-ft/dir-move/dst/newroot               # no output
```

Without a delete option the old tree must remain byte-for-byte unchanged.

## 4. Delta run (`moved-edited`)

Copy the pristine scenario into the working directory again, launch with its
`src`/`dst`, and repeat the review/sync steps. On a reflink root the expected
journal is:

```
Tree basis: 3 match(es) - link 0, copy 0, delta 3
  oldroot/.../data-v1.bin => newroot/.../data-v2.bin (delta)
  oldroot/.../report-v1.dat => newroot/.../report-v2.dat (delta)
  oldroot/.../レポート-v1.txt => newroot/.../レポート-v2.txt (delta)
Literal data: ~4 KB        # for ~6 MB of sparse fixture files
```

Check `diff -r` on the new tree and `sha256sum` on an old destination file
against `$ROOT/moved-edited/dst/...`: the old file must not be modified. On
a non-reflink root the default sends these files whole: no basis lines and
`Literal data` equal to the file sizes (see §7).

## 5. Mirror run (`dir-move`, deferred deletions)

Reset the working directory, clear the XDG cache logs, and add `--mode mirror`
to the launch command. The review dialog warns about destructive operations
and shows `--delete-during`. After syncing:

```sh
grep '\[synchronization\]' $RAW | grep -E 'found tree basis|hf\+\+\+|\*deleting'
```

Expect three `(link)` lines, three `hf+++++++++ NEW => OLD` records, and the
`*deleting` entries for the old bases/directories **after** them (deferred
deletion). `Tree basis: 3 … link 3` reaches the journal and
`diff -r <src> <dst>` is clean — the old tree is gone.

### 5b. Verify-then-link (`file-rename`, Mirror, non-reflink root)

On tmpfs/ext4 class filesystems the patched rsync verifies a same-size,
same-second basis and hard-links it instead of rewriting the file. Reset the
`file-rename` fixture, launch with `--mode mirror`, and sync. The raw log
contains both advisory forms:

```
found tree basis: OLD => NEW (verify)
verified tree basis: OLD => NEW (link)
```

The journal must show `Tree basis: 3 match(es) - link 3, copy 0, delta 0`
once per file — the provisional `(verify)` line is superseded by the final
`(link)` line — with `Literal data: 0 bytes` and `blocks touched: 0`. On a
reflink root the same case reports `(delta)` instead, since cloning wins.

## 6. Capability gate (unpatched binary)

Keep the profile's `--fuzzy-tree` choice, relaunch with
`--rsync-path "$O"`, and inspect the startup journal: it should report
`Local rsync --fuzzy-tree: not supported`. Compare and open the review dialog; the
command must **not** contain `--fuzzy-tree` or `--info=copy1`. This is the
guard that keeps pushes to ordinary rsync servers working.

A push to an unpatched remote with a patched local client is covered by the
hermetic UI case `syncRetriesWithoutFuzzyTreeWhenRemoteRejects`: it must
retry once without the flag and journal a one-time notice.

## 7. Repeat on non-reflink and reflink filesystems

Use two disposable roots, for example `/tmp/opencode/qt-ft2` (tmpfs, ext4
class) and `/tmp2/opencode/qt-ft2` (Btrfs). Copy the pristine fixtures into
each, give each its own `env/config`, `env/cache` and `env/state`, and repeat
§3–§5 with the corresponding `--dir-pair` and XDG variables.

The rsync-level difference is confirmed with:

```sh
cd /home/user/Develop/src/rsync
R=/home/user/Develop/src/rsync/build/rsync-3.5.2+ds1/rsync \
  R=$R testing/local-default.sh /tmp /tmp2
```

Expected for `moved-edited`:

| Root | Default command | Basis lines | Literal data | Blocks touched |
|---|---|---|---|---|
| `/tmp` (tmpfs) | whole files, `-v` notice "missing files without an identical match" | 0 | ~6 MB | 1,536 |
| `/tmp2` (Btrfs) | delta where a reflink clone is possible | 3 × `(delta)` | ~4 KB | a few hundred |

`file-rename` Mirror differs too: on tmpfs/ext4 the bases are verified and
linked (`(verify)` then `verified tree basis: … (link)`, 0 blocks), while on
Btrfs they are cloned as `(delta)`. The journal counts one match per file in
both cases. The exact-match `dir-move` cases behave the same on both:
`copy`/`link`, `cf`/`hf`, no `*deleting` without a delete option, and
deferred `*deleting` at the end of a Mirror run.

## 8. Cleanup

Close the window, then `rm -rf /tmp/opencode/qt-ft`. Nothing in the source
trees is modified by this procedure.
