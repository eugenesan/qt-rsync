#pragma once

#include <QCommandLineParser>
#include <QString>

namespace qt_rsync::app {

// Same options as the qpy-rsync GUI launcher, parsed with QCommandLineParser.
// There is no separate CLI binary; --version just prints and exits.
struct StartupOptions {
  QString source;
  QString destination;
  QString backup;
  QString mode = QStringLiteral("update");
  // --mode was given; otherwise the profile's own mode is kept.
  bool modeSet = false;
  bool compare = false;
  bool noLogFile = false;
  // Selects the LOCAL rsync executable. This is not rsync's own remote
  // --rsync-path option (which names rsync on the remote host).
  QString rsyncPath;
  // --debug turns on the single diagnostics knob for this launch, on top of
  // the "Include diagnostics in the session log" setting.
  bool debug = false;
  bool version = false;
  bool help = false;
  // --profile selects the base profile for this launch (a profile name in the
  // profiles directory, or a path to a JSON profile).
  QString profile;
  QStringList qtArguments;

  static StartupOptions parse(const QStringList& arguments, QString* error);
  static void setupParser(QCommandLineParser& parser);
  static void printHelp();
  static void printVersion();
};

}  // namespace qt_rsync::app
