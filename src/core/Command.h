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
  // Set when the process must not start: a remote endpoint without an SSH
  // askpass helper or without a graphical session for it. Starting anyway
  // leaves ssh with no way to ask for a password.
  QString error;

  [[nodiscard]] QStringList argv() const;
};

// The environment a graphical SSH askpass helper needs, taken from `host`:
// an executable SSH_ASKPASS, else the first of ksshaskpass, ssh-askpass,
// ssh-askpass-gnome and gnome-ssh-askpass on host's PATH; plus the session
// variables. QT_QPA_PLATFORM is never forwarded. Without a helper or
// without DISPLAY/WAYLAND_DISPLAY the result is empty and `error` says what
// to do.
QHash<QString, QString> askpassEnvironment(const QProcessEnvironment& host,
                                           QString* error);

// Compare and verify always use --dry-run. Only buildSyncSpec is write-capable
// and it is still gated by the confirmation dialog in the UI layer.
// rsyncProgram selects the LOCAL executable: a bare name is resolved on PATH,
// an explicit path (including a leading "~/" or a relative path with a "/")
// is validated and used verbatim as one argv item. Remote runs still use
// setsid --wait; only the rsync token after --wait changes. An invalid
// explicit path is reported in ProcessSpec::error, never replaced by "rsync".
ProcessSpec buildCompareSpec(const SyncProfile& profile,
                             const QString& filterFile = {},
                             const QString& rsyncProgram = QStringLiteral("rsync"));
ProcessSpec buildVerifySpec(const SyncProfile& profile,
                            const QString& filterFile = {},
                            const QString& rsyncProgram = QStringLiteral("rsync"));
ProcessSpec buildSyncSpec(const SyncProfile& profile,
                          const QString& filterFile = {},
                          const QString& rsyncProgram = QStringLiteral("rsync"));
ProcessSpec buildInventorySpec(
    const SyncProfile& profile, const Endpoint& endpoint,
    const QString& rsyncProgram = QStringLiteral("rsync"));
// Fetch one file from either endpoint into a local staging path for diffing.
ProcessSpec buildFetchSpec(const SyncProfile& profile, const Endpoint& endpoint,
                           const QString& remotePath, const QString& localPath,
                           const QString& rsyncProgram = QStringLiteral("rsync"));
QStringList buildSyncArgv(const SyncProfile& profile,
                          const QString& filterFile = {},
                          const QString& rsyncProgram = QStringLiteral("rsync"));
QString explainRsyncExit(int code);

}  // namespace qt_rsync::core
