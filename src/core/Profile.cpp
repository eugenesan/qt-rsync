#include "core/Profile.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QRegularExpression>

namespace qt_rsync::core {
namespace {

QString expandUser(const QString& value) {
  if (value == QLatin1String("~")) return QDir::homePath();
  if (value.startsWith(QLatin1String("~/"))) {
    return QDir::homePath() + value.mid(1);
  }
  return value;
}

QString endpointPath(const Endpoint& endpoint) {
  const QString path = endpoint.kind == EndpointKind::Local
                           ? expandUser(endpoint.path)
                           : endpoint.path;
  return normalizePosixPath(path);
}

bool isWithin(const QString& path, const QString& root) {
  if (!path.startsWith('/') || !root.startsWith('/')) return false;
  if (path == root) return false;
  QString trimmed = root;
  while (trimmed.endsWith('/') && trimmed.size() > 1) trimmed.chop(1);
  return path.startsWith(trimmed + '/');
}

QString relativePattern(const QString& path, const QString& root) {
  if (!isWithin(path, root)) return QString();
  QString trimmed = root;
  while (trimmed.endsWith('/') && trimmed.size() > 1) trimmed.chop(1);
  const QString relative = path.mid(trimmed.size() + 1);
  return '/' + relative + QStringLiteral("/***");
}

}  // namespace

QString Endpoint::rsyncOperand() const {
  if (kind == EndpointKind::Local) return expandUser(path);
  if (host.isEmpty()) return QString();
  const QString authority = user.isEmpty() ? host : user + '@' + host;
  return authority + ':' + path;
}

bool TransferOptions::mirrorEnabled() const {
  return mode == SyncMode::Mirror;
}

Endpoint parseEndpoint(const QString& text) {
  Endpoint endpoint;
  const QString value = text.trimmed();
  static const QRegularExpression remote(
      QStringLiteral("^(?:([^@/:]+)@)?([^/:]+):(/.+)$"));
  const auto match = remote.match(value);
  if (match.hasMatch()) {
    endpoint.kind = EndpointKind::Ssh;
    endpoint.user = match.captured(1);
    endpoint.host = match.captured(2);
    endpoint.path = match.captured(3);
  } else {
    endpoint.kind = EndpointKind::Local;
    endpoint.path = value;
  }
  return endpoint;
}

QString endpointParseError(const QString& text) {
  const QString value = text.trimmed();
  if (value.isEmpty()) return {};
  if (value.contains(QLatin1String("::"))) {
    return QStringLiteral("rsync daemon syntax (host::module) is not supported");
  }
  static const QRegularExpression remote(
      QStringLiteral("^(?:([^@/:]+)@)?([^/:]+):(/.+)$"));
  if (remote.match(value).hasMatch()) return {};
  const int colon = value.indexOf(QLatin1Char(':'));
  if (colon > 0 && !value.mid(colon + 1).startsWith(QLatin1Char('/'))) {
    return QStringLiteral("a remote path must be absolute");
  }
  return {};
}

QStringList validateProfile(const SyncProfile& profile) {
  QStringList messages;
  if (profile.source.kind == EndpointKind::Ssh &&
      profile.destination.kind == EndpointKind::Ssh) {
    messages << QStringLiteral(
        "endpoints.two_remote: at most one endpoint may be remote");
  }
  const QString backup = profile.backup.directory.trimmed();
  if (!backup.isEmpty()) {
    if (backup == QLatin1String("/")) {
      messages << QStringLiteral(
          "backup.directory.root: backup directory cannot be the filesystem root");
    }
    if (!endpointParseError(backup).isEmpty() ||
        (!backup.startsWith('/') && backup.contains(':'))) {
      messages << QStringLiteral(
          "backup.directory.remote_operand: backup directory must be local");
    }
    const QString destination = normalizePosixPath(profile.destination.path);
    const QString normalizedBackup = normalizePosixPath(backup);
    if (profile.destination.kind == EndpointKind::Local &&
        !destination.isEmpty() && !normalizedBackup.isEmpty() &&
        (normalizedBackup == destination ||
         normalizedBackup.startsWith(destination + QLatin1Char('/')))) {
      messages << QStringLiteral(
          "backup.directory.inside_destination: backup is inside Destination");
      if (!profile.backup.protectNested) {
        messages << QStringLiteral(
            "backup.directory.unprotected: a nested backup needs the "
            "protection rule enabled");
      }
    }
  }
  return messages;
}

BackupDirectoryStatus inspectBackupDirectory(const SyncProfile& profile) {
  if (!profile.backup.enabled()) {
    return {BackupDirectoryState::Disabled, {}, QStringLiteral("Backups are disabled.")};
  }
  QString directory = profile.backup.directory.trimmed();
  if (profile.destination.kind == EndpointKind::Ssh) {
    return {BackupDirectoryState::UncheckedRemote, directory,
            QStringLiteral("Remote backup directory contents were not checked.")};
  }
  if (directory.startsWith(QLatin1String("~/"))) {
    directory = QDir::homePath() + directory.mid(1);
  }
  const QFileInfo info(directory);
  if (!info.exists()) {
    return {BackupDirectoryState::Missing, directory,
            QStringLiteral(
                "Backup directory does not exist yet and may be created by rsync.")};
  }
  if (!info.isDir()) {
    return {BackupDirectoryState::Unknown, directory,
            QStringLiteral("Backup path exists but is not a directory.")};
  }
  if (!info.isReadable()) {
    return {BackupDirectoryState::Unknown, directory,
            QStringLiteral("Backup directory contents could not be checked: "
                           "permission denied")};
  }
  QDirIterator entries(directory, QDir::AllEntries | QDir::Hidden | QDir::System |
                                      QDir::NoDotAndDotDot);
  if (entries.hasNext()) {
    return {BackupDirectoryState::NonEmpty, directory,
            QStringLiteral("Backup directory is not empty; new backups may replace "
                           "older files with the same relative paths.")};
  }
  return {BackupDirectoryState::Empty, directory,
          QStringLiteral("Backup directory is empty.")};
}

QString normalizePosixPath(const QString& value) {
  QString text = value.trimmed();
  if (text.isEmpty()) return {};
  QStringList parts;
  const bool absolute = text.startsWith('/');
  for (const QString& part : text.split('/')) {
    if (part.isEmpty() || part == QLatin1String(".")) continue;
    if (part == QLatin1String("..")) {
      if (!parts.isEmpty() && parts.last() != QLatin1String("..")) {
        parts.removeLast();
      } else if (!absolute) {
        parts.append(part);
      }
      continue;
    }
    parts.append(part);
  }
  QString result = absolute ? QStringLiteral("/") : QString();
  result += parts.join('/');
  if (result.isEmpty()) return QStringLiteral(".");
  return result;
}

QString destinationBackupDirectory(const SyncProfile& profile) {
  QString directory = profile.backup.directory.trimmed();
  if (profile.destination.kind == EndpointKind::Local) {
    directory = expandUser(directory);
  }
  return normalizePosixPath(directory);
}

QStringList backupProtectionArguments(const SyncProfile& profile) {
  if (!profile.backup.enabled() || !profile.backup.protectNested) return {};
  const QString directory = destinationBackupDirectory(profile);
  QString resolved = directory;
  if (!directory.startsWith('/')) {
    const QString destination = endpointPath(profile.destination);
    resolved = destination.startsWith('/')
                   ? normalizePosixPath(destination + '/' + directory)
                   : directory;
  }
  const QString source = endpointPath(profile.source);
  const QString destination = endpointPath(profile.destination);
  const QString pattern = relativePattern(resolved, source).isEmpty()
                              ? relativePattern(resolved, destination)
                              : relativePattern(resolved, source);
  if (pattern.isEmpty()) return {};
  return {QStringLiteral("--filter"), QStringLiteral("P ") + pattern,
          QStringLiteral("--filter"), QStringLiteral("- ") + pattern};
}

QString SyncProfile::fingerprint() const {
  // Identity fields (id, name, description, schema_version) are excluded:
  // ad-hoc profiles get a new UUID on every reconstruction.
  QStringList parts;
  parts << source.rsyncOperand() << destination.rsyncOperand();
  parts << QString::number(static_cast<int>(transfer.mode));
  parts << QString::number(static_cast<int>(transfer.deleteTiming));
  parts << QString::number(transfer.fuzzy ? 1 : 0);
  parts << QString::number(transfer.fuzzyTree ? 1 : 0);
  parts << QString::number(transfer.fuzzyTreeLink ? 1 : 0);
  parts << QString::number(transfer.copyLinks ? 1 : 0);
  parts << QString::number(static_cast<int>(transfer.wholeFileMode));
  parts << QString::number(transfer.relative ? 1 : 0);
  parts << QString::number(transfer.compress ? 1 : 0);
  parts << QString::number(transfer.checksum ? 1 : 0);
  parts << transfer.partialDir;
  parts << QString::number(transfer.inplace ? 1 : 0);
  parts << QString::number(transfer.oneFileSystem ? 1 : 0);
  parts << QString::number(transfer.sparse ? 1 : 0);
  parts << QString::number(transfer.ignoreTimes ? 1 : 0);
  parts << QString::number(preservation.archive ? 1 : 0);
  parts << QString::number(preservation.hardLinks ? 1 : 0);
  parts << QString::number(preservation.acls ? 1 : 0);
  parts << QString::number(preservation.xattrs ? 1 : 0);
  parts << QString::number(preservation.numericIds ? 1 : 0);
  parts << destinationBackupDirectory(*this);
  parts << QString::number(backup.protectNested ? 1 : 0);
  parts << QString::number(static_cast<int>(conflict));
  parts << filterText;
  const QByteArray payload = parts.join(QChar('\x1f')).toUtf8();
  return QString::fromLatin1(
      QCryptographicHash::hash(payload, QCryptographicHash::Sha256).toHex());
}

}  // namespace qt_rsync::core
