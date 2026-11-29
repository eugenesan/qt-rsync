#pragma once

#include <QString>

namespace qt_rsync::core::paths {

// XDG layout for qt-rsync settings, profiles and logs.
QString configHome();
QString stateHome();
QString cacheHome();
// Creates the folder when it does not exist yet.
QString profilesDirectory();
QString settingsPath();
QString statePath();
QString configSettingsPath();
QString logDirectory();
QString appLogPath(const QString& profileName);
QString rsyncLogPath(const QString& profileName);

}  // namespace qt_rsync::core::paths
