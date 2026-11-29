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
QString configSettingsPath();
QString logDirectory();
// Profile names are used in filenames. Replace path separators and characters
// that are unsafe in a filename; an empty name becomes "session".
QString sanitizeProfileName(const QString& profileName);
QString appLogPath(const QString& profileName);
QString rsyncLogPath(const QString& profileName);

// One flat temporary directory per application process. Its name contains the
// PID, so no random suffix is needed; MainWindow removes it recursively at
// shutdown.
QString tempRootPath();
QString planRulesPath();
QString rsyncSpoolPath(int runNumber);
QString diffDirectory();
// purpose is one of report, plan, comparison or rsync.
QString mismatchReportPath(const QString& profileName, const QString& purpose,
                           const QString& timestamp);

}  // namespace qt_rsync::core::paths
