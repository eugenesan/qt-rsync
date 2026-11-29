#include "core/Paths.h"

#include <QCoreApplication>
#include <QDir>
#include <QStandardPaths>

namespace qt_rsync::core::paths {

QString configHome() {
  return QStandardPaths::writableLocation(QStandardPaths::ConfigLocation);
}

QString stateHome() {
  const QByteArray value = qgetenv("XDG_STATE_HOME");
  return value.isEmpty() ? QDir::homePath() + "/.local/state"
                         : QString::fromLocal8Bit(value);
}

QString cacheHome() {
  // GenericCacheLocation avoids appending the organisation/application name
  // twice: logDirectory() already adds /qt-rsync.
  return QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
}

QString profilesDirectory() {
  // Created on first use (as in qpy), so the profile dialogs and the
  // "open profiles folder" action never point at a missing folder.
  const QString directory = configHome() + "/qt-rsync/profiles";
  QDir().mkpath(directory);
  return directory;
}

QString settingsPath() { return stateHome() + "/qt-rsyncstaterc"; }

QString configSettingsPath() { return configHome() + "/qt-rsync/settingsrc"; }

QString logDirectory() { return cacheHome() + "/qt-rsync"; }

QString sanitizeProfileName(const QString& profileName) {
  QString result;
  result.reserve(profileName.size());
  for (const QChar character : profileName) {
    const ushort code = character.unicode();
    const bool unsafe = character == QLatin1Char('/') ||
                        character == QLatin1Char('\\') ||
                        code < 0x20 || code == 0x7f ||
                        QStringLiteral("<>:\"|?*").contains(character);
    result.append(unsafe ? QLatin1Char('_') : character);
  }
  // A profile name can be empty (no association yet); logs and reports still
  // need a stable basename.
  return result.isEmpty() ? QStringLiteral("session") : result;
}

QString appLogPath(const QString& profileName) {
  return logDirectory() + '/' + sanitizeProfileName(profileName) +
         QStringLiteral("-journal.log");
}

QString rsyncLogPath(const QString& profileName) {
  return logDirectory() + '/' + sanitizeProfileName(profileName) +
         QStringLiteral("-rsync.log");
}

QString tempRootPath() {
  return QDir::tempPath() + QStringLiteral("/qt-rsync.") +
         QString::number(QCoreApplication::applicationPid());
}

QString planRulesPath() { return tempRootPath() + QStringLiteral("/plan.rules"); }

QString rsyncSpoolPath(int runNumber) {
  return tempRootPath() + QStringLiteral("/rsync-") + QString::number(runNumber);
}

QString diffDirectory() { return tempRootPath() + QStringLiteral("/diff"); }

QString mismatchReportPath(const QString& profileName, const QString& purpose,
                           const QString& timestamp) {
  return tempRootPath() + '/' + sanitizeProfileName(profileName) +
         QLatin1Char('-') + purpose + QLatin1Char('-') + timestamp +
         QStringLiteral(".txt");
}

}  // namespace qt_rsync::core::paths
