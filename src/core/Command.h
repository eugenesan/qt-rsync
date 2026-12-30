#pragma once

#include <QHash>
#include <QProcessEnvironment>
#include <QString>
#include <QStringList>

#include "core/Profile.h"

namespace qt_rsync::core {

struct ProcessSpec {
  QString program;
  QStringList arguments;
  QHash<QString, QString> environment;
  // Set only when the configured rsync program is invalid; the SSH
  // environment never refuses a run.
  QString error;

  [[nodiscard]] QStringList argv() const;
  // Shell-quoted form for the journal and the command preview, so copying it
  // into a terminal reproduces the exact argv (filter rules and paths can
  // contain spaces or shell metacharacters).
  [[nodiscard]] QString shellCommand() const;
};

// Session environment for a remote rsync, taken from `host`: a valid
// user-provided SSH_ASKPASS is passed through, plus any non-empty DISPLAY,
// XAUTHORITY, WAYLAND_DISPLAY, XDG_RUNTIME_DIR, DBUS_SESSION_BUS_ADDRESS and
// DESKTOP_STARTUP_ID. No helper search, no SSH_ASKPASS_REQUIRE=force and no
// QT_QPA_PLATFORM forwarding. `error` is always cleared; no missing helper or
// display is an error.
QHash<QString, QString> askpassEnvironment(const QProcessEnvironment& host,
                                           QString* error);

// Compare and verify always use --dry-run. buildSyncSpec is write-capable by
// default and is still gated by the confirmation dialog in the UI layer; pass
// dryRun=true to add --dry-run to the rsync arguments (after the setsid --wait
// wrapper for remote runs, never before it).
// rsyncProgram selects the LOCAL executable: a bare name is resolved on PATH,
// an explicit path (including a leading "~/" or a relative path with a "/")
// is validated and used verbatim as one argv item. Remote runs still use
// setsid --wait; only the rsync token after --wait changes. An invalid
// explicit path is reported in ProcessSpec::error, never replaced by "rsync".
ProcessSpec buildCompareSpec(const SyncProfile& profile,
                             const QString& filterFile = {},
                             const QString& rsyncProgram = QStringLiteral("rsync"),
                             bool fuzzyTree = false,
                             bool fuzzyTreeExtended = false,
                             bool fuzzyTreeLink = false);
ProcessSpec buildVerifySpec(const SyncProfile& profile,
                            const QString& filterFile = {},
                            const QString& rsyncProgram = QStringLiteral("rsync"));
// Fuzzy options are profile transfer options. --fuzzy is added only to the
// sync command; --fuzzy-tree-link / --fuzzy-tree-extended / --fuzzy-tree
// (plus --info=copy1) is added to sync and, when the tree capability flag is
// set, to the compare dry run too so the remote receiver is checked before
// synchronization. Verify keeps its contract.
ProcessSpec buildSyncSpec(const SyncProfile& profile,
                          const QString& filterFile = {},
                          const QString& rsyncProgram = QStringLiteral("rsync"),
                          bool fuzzyTree = false, bool dryRun = false,
                          bool fuzzyTreeExtended = false,
                          bool fuzzyTreeLink = false);
ProcessSpec buildInventorySpec(
    const SyncProfile& profile, const Endpoint& endpoint,
    const QString& rsyncProgram = QStringLiteral("rsync"));
// Fetch one file from either endpoint into a local staging path for diffing.
ProcessSpec buildFetchSpec(const SyncProfile& profile, const Endpoint& endpoint,
                           const QString& remotePath, const QString& localPath,
                           const QString& rsyncProgram = QStringLiteral("rsync"));
QStringList buildSyncArgv(const SyncProfile& profile,
                          const QString& filterFile = {},
                          const QString& rsyncProgram = QStringLiteral("rsync"),
                          bool fuzzyTree = false, bool dryRun = false,
                          bool fuzzyTreeExtended = false,
                          bool fuzzyTreeLink = false);
QString explainRsyncExit(int code);

}  // namespace qt_rsync::core
