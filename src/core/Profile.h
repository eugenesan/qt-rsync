#pragma once

#include <QString>
#include <QStringList>

#include "core/Filter.h"

namespace qt_rsync::core {

enum class EndpointKind { Local, Ssh };
enum class SyncMode { Update, Mirror, NewOnly };
enum class DeleteTiming { Before, During, Delay, After };
enum class WholeFileMode { Auto, Whole, Delta };
enum class ConflictPolicy { Override, Skip, Unselect };

struct Endpoint {
  EndpointKind kind = EndpointKind::Local;
  QString path;
  QString host;
  QString user;

  [[nodiscard]] QString rsyncOperand() const;
};

struct PreservationOptions {
  bool archive = true;
  bool hardLinks = false;
  bool acls = false;
  bool xattrs = false;
  bool numericIds = false;
};

struct TransferOptions {
  SyncMode mode = SyncMode::Update;
  DeleteTiming deleteTiming = DeleteTiming::During;
  bool fuzzy = false;
  bool fuzzyTree = false;
  bool fuzzyTreeLink = false;
  bool copyLinks = false;
  WholeFileMode wholeFileMode = WholeFileMode::Auto;
  bool relative = false;
  bool compress = false;
  bool checksum = false;
  QString partialDir;
  bool inplace = false;
  bool oneFileSystem = false;
  bool sparse = false;
  bool ignoreTimes = false;

  [[nodiscard]] bool mirrorEnabled() const;
  [[nodiscard]] bool newOnlyEnabled() const { return mode == SyncMode::NewOnly; }
};

struct BackupOptions {
  QString directory;
  bool protectNested = true;
  bool enabledFlag = true;
  [[nodiscard]] bool enabled() const {
    return enabledFlag && !directory.trimmed().isEmpty();
  }
};

struct SyncProfile {
  QString id;
  QString name;
  QString description;
  Endpoint source;
  Endpoint destination;
  PreservationOptions preservation;
  TransferOptions transfer;
  BackupOptions backup;
  ConflictPolicy conflict = ConflictPolicy::Override;
  QString filterText;
  QVector<FilterRule> filters;
  bool inventoryAfterCompare = false;
  int schemaVersion = 3;

  [[nodiscard]] QString fingerprint() const;
};

QString normalizePosixPath(const QString& value);
QString destinationBackupDirectory(const SyncProfile& profile);
QStringList backupProtectionArguments(const SyncProfile& profile);
Endpoint parseEndpoint(const QString& text);
QString endpointParseError(const QString& text);
QStringList validateProfile(const SyncProfile& profile);

// What is at the backup directory before a sync, as in qpy's
// inspect_backup_directory(): a remote Destination is not probed, a missing
// folder is fine (rsync creates it), a non-empty one may have older files
// replaced.
enum class BackupDirectoryState { Disabled, Missing, Empty, NonEmpty, UncheckedRemote, Unknown };
struct BackupDirectoryStatus {
  BackupDirectoryState state = BackupDirectoryState::Disabled;
  QString directory;
  QString message;
};
BackupDirectoryStatus inspectBackupDirectory(const SyncProfile& profile);

}  // namespace qt_rsync::core
