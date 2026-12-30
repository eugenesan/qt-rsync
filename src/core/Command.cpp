#include "core/Command.h"

#include <QDir>
#include <QFileInfo>
#include <QProcessEnvironment>

namespace qt_rsync::core {
namespace {

const char* outFormat() {
  return "%i|qt-rsync|%l|qt-rsync|%M|qt-rsync|%n%L";
}

bool hasRemoteEndpoint(const SyncProfile& profile) {
  return profile.source.kind == EndpointKind::Ssh ||
         profile.destination.kind == EndpointKind::Ssh;
}

QStringList commonArguments(const SyncProfile& profile, const QString& filterFile,
                            bool fuzzyTreeEffective) {
  QStringList args;
  const PreservationOptions& preserve = profile.preservation;
  const TransferOptions& transfer = profile.transfer;

  if (preserve.archive) args << QStringLiteral("--archive");
  if (preserve.hardLinks) args << QStringLiteral("--hard-links");
  if (preserve.acls) args << QStringLiteral("--acls");
  if (preserve.xattrs) args << QStringLiteral("--xattrs");
  if (preserve.numericIds) args << QStringLiteral("--numeric-ids");

  if (transfer.copyLinks) args << QStringLiteral("--copy-links");
  if (transfer.wholeFile) {
    // An explicit whole-file choice wins over fuzzy-tree's default
    // --no-whole-file (slow disks may prefer whole-file transfers).
    args << QStringLiteral("--whole-file");
  } else if (fuzzyTreeEffective) {
    // Local rsync implies --whole-file, which disables delta transfer and
    // most fuzzy-tree gains. Say so explicitly so delta/basis search can
    // work when whole-file was not requested.
    args << QStringLiteral("--no-whole-file");
  }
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
  // The SSH environment never refuses a run; only an explicitly configured
  // rsync program can set the error.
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

QString fuzzyTreeOption(const SyncProfile& profile, bool fuzzyTree,
                        bool fuzzyTreeExtended, bool fuzzyTreeLink) {
  if (!fuzzyTree || !profile.transfer.fuzzyTree) return {};
  if (fuzzyTreeLink && profile.transfer.fuzzyTreeLink) {
    // --fuzzy-tree-link implies --fuzzy-tree-extended and --fuzzy-tree.
    return QStringLiteral("--fuzzy-tree-link");
  }
  if (fuzzyTreeExtended) return QStringLiteral("--fuzzy-tree-extended");
  return QStringLiteral("--fuzzy-tree");
}

QStringList syncArguments(const SyncProfile& profile, const QString& filterFile,
                          bool fuzzyTree, bool fuzzyTreeExtended,
                          bool fuzzyTreeLink, bool dryRun) {
  QStringList args;
  if (dryRun) args << QStringLiteral("--dry-run");
  args << QStringLiteral("--itemize-changes")
       << QStringLiteral("--info=progress2")
       << QStringLiteral("--stats")
       << QStringLiteral("--out-format=") + QLatin1String(outFormat());
  if (hasRemoteEndpoint(profile)) {
    args << QStringLiteral("-e") << remoteShellArgument();
  }
  if (profile.transfer.fuzzy) args << QStringLiteral("--fuzzy");
  const QString treeOption =
      fuzzyTreeOption(profile, fuzzyTree, fuzzyTreeExtended, fuzzyTreeLink);
  const bool fuzzyTreeEffective = !treeOption.isEmpty();
  if (fuzzyTreeEffective) {
    args << treeOption << QStringLiteral("--info=copy1");
  }
  // Ask rsync to name each backup it makes ("backed up X to Y"). The lines
  // reach the raw log and the live-output window; they are not journaled.
  if (profile.backup.enabled()) args << QStringLiteral("--info=backup1");
  args << commonArguments(profile, filterFile, fuzzyTreeEffective);
  args << QStringLiteral("--") << profile.source.rsyncOperand()
       << profile.destination.rsyncOperand();
  return args;
}

}  // namespace

QHash<QString, QString> askpassEnvironment(const QProcessEnvironment& host,
                                           QString* error) {
  // Key-only authentication (or an ssh-agent) works headlessly: neither a
  // helper nor a graphical session is required to start an rsync run.
  if (error) error->clear();
  QHash<QString, QString> environment;
  QString configured = host.value(QStringLiteral("SSH_ASKPASS")).trimmed();
  if (configured.startsWith(QLatin1String("~/"))) {
    configured = QDir::homePath() + configured.mid(1);
  }
  if (!configured.isEmpty()) {
    const QFileInfo info(configured);
    // Only a user-provided, executable helper is passed through. We never
    // search PATH and never set SSH_ASKPASS_REQUIRE=force, which would make
    // ssh prompt for unrelated keys as well.
    if (info.isFile() && info.isExecutable()) {
      environment.insert(QStringLiteral("SSH_ASKPASS"), info.filePath());
    }
  }
  for (const char* name : {"DISPLAY", "XAUTHORITY", "WAYLAND_DISPLAY",
                           "XDG_RUNTIME_DIR", "DBUS_SESSION_BUS_ADDRESS",
                           "DESKTOP_STARTUP_ID"}) {
    const QString key = QLatin1String(name);
    const QString value = host.value(key).trimmed();
    if (!value.isEmpty()) environment.insert(key, value);
  }
  // QT_QPA_PLATFORM is deliberately not forwarded: it selects this app's Qt
  // platform plugin, not ssh's or rsync's.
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

namespace {
QString shellQuote(const QString& value) {
  const QString safe = QStringLiteral("_./:=,@%+~-");
  bool needsQuotes = value.isEmpty();
  for (const QChar character : value) {
    if (!character.isLetterOrNumber() && !safe.contains(character)) {
      needsQuotes = true;
      break;
    }
  }
  if (!needsQuotes) return value;
  QString quoted = value;
  quoted.replace(QLatin1Char('\''), QStringLiteral("'\\''"));
  return QLatin1Char('\'') + quoted + QLatin1Char('\'');
}
}  // namespace

QString ProcessSpec::shellCommand() const {
  QStringList result{shellQuote(program)};
  for (const QString& argument : arguments) result << shellQuote(argument);
  return result.join(QLatin1Char(' '));
}

ProcessSpec buildCompareSpec(const SyncProfile& profile, const QString& filterFile,
                             const QString& rsyncProgram, bool fuzzyTree,
                             bool fuzzyTreeExtended, bool fuzzyTreeLink) {
  QStringList args{QStringLiteral("--dry-run"),
                   QStringLiteral("--itemize-changes"),
                   QStringLiteral("--info=progress2"),
                   QStringLiteral("--out-format=") + QLatin1String(outFormat())};
  if (hasRemoteEndpoint(profile)) {
    args << QStringLiteral("-e") << remoteShellArgument();
  }
  const QString treeOption =
      fuzzyTreeOption(profile, fuzzyTree, fuzzyTreeExtended, fuzzyTreeLink);
  const bool fuzzyTreeEffective = !treeOption.isEmpty();
  if (fuzzyTreeEffective) {
    args << treeOption << QStringLiteral("--info=copy1");
  }
  args << commonArguments(profile, filterFile, fuzzyTreeEffective);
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
                          const QString& rsyncProgram, bool fuzzyTree,
                          bool dryRun, bool fuzzyTreeExtended,
                          bool fuzzyTreeLink) {
  return processSpec(
      profile,
      syncArguments(profile, filterFile, fuzzyTree, fuzzyTreeExtended,
                    fuzzyTreeLink, dryRun),
      rsyncProgram);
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
                          const QString& rsyncProgram, bool fuzzyTree,
                          bool dryRun, bool fuzzyTreeExtended,
                          bool fuzzyTreeLink) {
  return processSpec(
             profile,
             syncArguments(profile, filterFile, fuzzyTree, fuzzyTreeExtended,
                           fuzzyTreeLink, dryRun),
             rsyncProgram)
      .argv();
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
