#include "core/Command.h"

#include <QDir>
#include <QFileInfo>
#include <QProcessEnvironment>
#include <QStandardPaths>

namespace qt_rsync::core {
namespace {

const char* outFormat() {
  return "%i|qpy-rsync|%l|qpy-rsync|%M|qpy-rsync|%n%L";
}

bool hasRemoteEndpoint(const SyncProfile& profile) {
  return profile.source.kind == EndpointKind::Ssh ||
         profile.destination.kind == EndpointKind::Ssh;
}

QStringList commonArguments(const SyncProfile& profile, const QString& filterFile) {
  QStringList args;
  const PreservationOptions& preserve = profile.preservation;
  const TransferOptions& transfer = profile.transfer;

  if (preserve.archive) args << QStringLiteral("--archive");
  if (preserve.hardLinks) args << QStringLiteral("--hard-links");
  if (preserve.acls) args << QStringLiteral("--acls");
  if (preserve.xattrs) args << QStringLiteral("--xattrs");
  if (preserve.numericIds) args << QStringLiteral("--numeric-ids");

  if (transfer.copyLinks) args << QStringLiteral("--copy-links");
  if (transfer.wholeFile) args << QStringLiteral("--whole-file");
  if (transfer.relative) args << QStringLiteral("--relative");
  args << (transfer.compress ? QStringLiteral("--compress")
                             : QStringLiteral("--no-compress"));
  if (transfer.checksum) args << QStringLiteral("--checksum");
  if (!transfer.partialDir.isEmpty()) {
    args << (QStringLiteral("--partial-dir=") + transfer.partialDir);
    args << QStringLiteral("--partial");
  }
  if (transfer.inplace) args << QStringLiteral("--inplace");
  if (transfer.oneFileSystem) args << QStringLiteral("--one-file-system");
  if (transfer.sparse) args << QStringLiteral("--sparse");
  if (transfer.ignoreTimes) args << QStringLiteral("--ignore-times");
  if (transfer.fuzzy) args << QStringLiteral("--fuzzy");

  if (transfer.mirrorEnabled()) {
    const DeleteTiming timing = transfer.fuzzy ? DeleteTiming::After
                                                : transfer.deleteTiming;
    const char* value = "during";
    switch (timing) {
      case DeleteTiming::Before: value = "before"; break;
      case DeleteTiming::During: value = "during"; break;
      case DeleteTiming::Delay: value = "delay"; break;
      case DeleteTiming::After: value = "after"; break;
    }
    args << (QStringLiteral("--delete-") + QLatin1String(value));
  }
  if (transfer.newOnlyEnabled()) args << QStringLiteral("--ignore-existing");

  if (profile.backup.enabled()) {
    args << QStringLiteral("--backup");
    args << (QStringLiteral("--backup-dir=") +
             destinationBackupDirectory(profile));
  }
  args << backupProtectionArguments(profile);
  if (!filterFile.isEmpty()) {
    args << (QStringLiteral("--filter=merge ") + filterFile);
  }
  args << filterArguments(profile.filters);
  return args;
}

QHash<QString, QString> processEnvironment(const SyncProfile& profile,
                                           QString* error) {
  if (!hasRemoteEndpoint(profile)) return {};
  return askpassEnvironment(QProcessEnvironment::systemEnvironment(), error);
}

QString remoteShellArgument() {
  const QString display = QString::fromLocal8Bit(qgetenv("DISPLAY")).trimmed();
  if (display.isEmpty()) return QStringLiteral("ssh");
  return QStringLiteral("env DISPLAY=") + display + QStringLiteral(" ssh");
}

QString resolveRsyncProgram(const QString& configured, QString* error) {
  QString program = configured.trimmed();
  if (program.isEmpty()) return QStringLiteral("rsync");
  if (program.startsWith(QLatin1String("~/"))) {
    program = QDir::homePath() + program.mid(1);
  }
  // A bare name keeps QProcess' PATH lookup (the fake-rsync tests and the
  // default rely on it). Anything with a separator is an explicit path: use
  // that exact path as one argv item, and refuse it when it is not a file
  // we can execute. There is no silent fallback to "rsync".
  if (program.contains(QLatin1Char('/'))) {
    const QFileInfo info(program);
    program = info.absoluteFilePath();
    if (!info.isFile() || !info.isExecutable()) {
      if (error != nullptr) {
        *error = QStringLiteral(
                     "Invalid rsync program \"%1\": not an executable file. "
                     "Check --rsync-path or Settings > Advanced > Rsync program.")
                     .arg(program);
      }
    }
  }
  return program;
}

ProcessSpec processSpec(const SyncProfile& profile, QStringList arguments,
                        const QString& rsyncProgram) {
  ProcessSpec spec;
  spec.environment = processEnvironment(profile, &spec.error);
  // Validate after the environment check: it clears error on entry, and an
  // explicitly configured program is the more specific reason to refuse.
  const QString program = resolveRsyncProgram(rsyncProgram, &spec.error);
  if (hasRemoteEndpoint(profile)) {
    spec.program = QStringLiteral("setsid");
    spec.arguments << QStringLiteral("--wait") << program << arguments;
  } else {
    spec.program = program;
    spec.arguments = arguments;
  }
  return spec;
}

QStringList syncArguments(const SyncProfile& profile, const QString& filterFile) {
  QStringList args{QStringLiteral("--itemize-changes"),
                   QStringLiteral("--info=progress2"),
                   QStringLiteral("--stats"),
                   QStringLiteral("--out-format=") + QLatin1String(outFormat())};
  if (hasRemoteEndpoint(profile)) {
    args << QStringLiteral("-e") << remoteShellArgument();
  }
  args << commonArguments(profile, filterFile);
  args << QStringLiteral("--") << profile.source.rsyncOperand()
       << profile.destination.rsyncOperand();
  return args;
}

}  // namespace

QHash<QString, QString> askpassEnvironment(const QProcessEnvironment& host,
                                           QString* error) {
  if (error) error->clear();
  QString askpass;
  QString configured = host.value(QStringLiteral("SSH_ASKPASS")).trimmed();
  if (configured.startsWith(QLatin1String("~/"))) {
    configured = QDir::homePath() + configured.mid(1);
  }
  if (!configured.isEmpty()) {
    const QFileInfo info(configured);
    if (info.isFile() && info.isExecutable()) askpass = info.filePath();
  }
  if (askpass.isEmpty()) {
    const QStringList paths =
        host.value(QStringLiteral("PATH")).split(QLatin1Char(':'), Qt::SkipEmptyParts);
    for (const char* candidate : {"ksshaskpass", "ssh-askpass",
                                  "ssh-askpass-gnome", "gnome-ssh-askpass"}) {
      if (paths.isEmpty()) break;
      const QString path =
          QStandardPaths::findExecutable(QLatin1String(candidate), paths);
      if (!path.isEmpty()) {
        askpass = path;
        break;
      }
    }
  }
  if (askpass.isEmpty()) {
    if (error) {
      *error = QStringLiteral(
          "No SSH askpass helper was found. On KDE Plasma install ksshaskpass, "
          "or set SSH_ASKPASS to an executable askpass program.");
    }
    return {};
  }
  QHash<QString, QString> environment;
  environment.insert(QStringLiteral("SSH_ASKPASS"), askpass);
  environment.insert(QStringLiteral("SSH_ASKPASS_REQUIRE"), QStringLiteral("force"));
  for (const char* name : {"DISPLAY", "XAUTHORITY", "WAYLAND_DISPLAY",
                           "XDG_RUNTIME_DIR", "DBUS_SESSION_BUS_ADDRESS",
                           "DESKTOP_STARTUP_ID"}) {
    const QString key = QLatin1String(name);
    const QString value = host.value(key).trimmed();
    if (!value.isEmpty()) environment.insert(key, value);
  }
  if (!environment.contains(QStringLiteral("DISPLAY")) &&
      !environment.contains(QStringLiteral("WAYLAND_DISPLAY"))) {
    if (error) {
      *error = QStringLiteral(
          "SSH askpass is installed, but no graphical session endpoint was "
          "found (neither WAYLAND_DISPLAY nor DISPLAY is set). Launch qt-rsync "
          "from the desktop session or configure SSH key authentication.");
    }
    return {};
  }
  // QT_QPA_PLATFORM is deliberately not forwarded: the system askpass
  // helper picks its own platform plugin.
  return environment;
}

ProcessSpec buildFetchSpec(const SyncProfile& profile, const Endpoint& endpoint,
                           const QString& remotePath, const QString& localPath,
                           const QString& rsyncProgram) {
  QStringList args{QStringLiteral("--archive"), QStringLiteral("--no-compress")};
  if (hasRemoteEndpoint(profile)) {
    args << QStringLiteral("-e") << remoteShellArgument();
  }
  QString operand = endpoint.rsyncOperand();
  while (operand.endsWith('/')) operand.chop(1);
  QString relative = remotePath;
  while (relative.startsWith('/')) relative.remove(0, 1);
  args << QStringLiteral("--") << operand + QLatin1Char('/') + relative
       << localPath;
  return processSpec(profile, args, rsyncProgram);
}

QStringList ProcessSpec::argv() const {
  QStringList result{program};
  result << arguments;
  return result;
}

ProcessSpec buildCompareSpec(const SyncProfile& profile, const QString& filterFile,
                             const QString& rsyncProgram) {
  QStringList args{QStringLiteral("--dry-run"),
                   QStringLiteral("--itemize-changes"),
                   QStringLiteral("--info=progress2"),
                   QStringLiteral("--out-format=") + QLatin1String(outFormat())};
  if (hasRemoteEndpoint(profile)) {
    args << QStringLiteral("-e") << remoteShellArgument();
  }
  args << commonArguments(profile, filterFile);
  // A one-way preview inventories destination-only objects even when the
  // execution profile keeps them. Dry-run makes this safe.
  if (!profile.transfer.mirrorEnabled()) args << QStringLiteral("--delete-during");
  args << QStringLiteral("--") << profile.source.rsyncOperand()
       << profile.destination.rsyncOperand();
  return processSpec(profile, args, rsyncProgram);
}

ProcessSpec buildVerifySpec(const SyncProfile& profile, const QString& filterFile,
                            const QString& rsyncProgram) {
  return buildCompareSpec(profile, filterFile, rsyncProgram);
}

ProcessSpec buildSyncSpec(const SyncProfile& profile, const QString& filterFile,
                          const QString& rsyncProgram) {
  return processSpec(profile, syncArguments(profile, filterFile), rsyncProgram);
}

ProcessSpec buildInventorySpec(const SyncProfile& profile, const Endpoint& endpoint,
                               const QString& rsyncProgram) {
  QString operand = endpoint.rsyncOperand();
  if (!operand.endsWith('/')) operand += '/';
  QStringList args{QStringLiteral("-r"), QStringLiteral("--list-only")};
  if (hasRemoteEndpoint(profile)) {
    args << QStringLiteral("-e") << remoteShellArgument();
  }
  args << filterArguments(profile.filters);
  args << QStringLiteral("--") << operand;
  return processSpec(profile, args, rsyncProgram);
}

QStringList buildSyncArgv(const SyncProfile& profile, const QString& filterFile,
                          const QString& rsyncProgram) {
  return processSpec(profile, syncArguments(profile, filterFile), rsyncProgram).argv();
}

QString explainRsyncExit(int code) {
  switch (code) {
    case 1: return QStringLiteral("rsync reported a syntax or usage error.");
    case 2: return QStringLiteral("rsync reported a protocol incompatibility.");
    case 3: return QStringLiteral("rsync reported file-selection errors.");
    case 5: return QStringLiteral("rsync could not start the client-server protocol.");
    case 10: return QStringLiteral("rsync reported a socket I/O error.");
    case 11: return QStringLiteral("rsync reported a file I/O error.");
    case 12: return QStringLiteral("rsync reported a protocol data-stream error.");
    case 20: return QStringLiteral("rsync received SIGUSR1 or SIGINT.");
    case 23: return QStringLiteral("rsync completed with a partial transfer due to an error.");
    case 24: return QStringLiteral("rsync completed with vanished source files.");
    case 30: return QStringLiteral("rsync timed out while sending or receiving data.");
    default: return QStringLiteral("rsync exited with status %1.").arg(code);
  }
}

}  // namespace qt_rsync::core
