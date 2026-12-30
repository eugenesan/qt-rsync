#include "app/StartupOptions.h"

namespace qt_rsync::app {

void StartupOptions::setupParser(QCommandLineParser& p) {
  p.setApplicationDescription(QStringLiteral("A pure Qt frontend for rsync"));
  p.addHelpOption();
  p.addVersionOption();
  p.addOptions({
      {{QStringLiteral("dir-pair"), QStringLiteral("d")},
       QStringLiteral("populate Source and Destination"),
       QStringLiteral("SOURCE")},
      {{QStringLiteral("profile"), QStringLiteral("p")},
       QStringLiteral("use PROFILE as the base profile for this launch"),
       QStringLiteral("PROFILE")},
      {QStringLiteral("backup"), QStringLiteral("populate the backup directory"),
       QStringLiteral("DIRECTORY")},
      {QStringLiteral("mode"),
       QStringLiteral("select update, mirror or new-only"),
       QStringLiteral("MODE"), QStringLiteral("update")},
      {QStringLiteral("compare"),
       QStringLiteral("start a comparison after the event loop initializes")},
      {QStringLiteral("no-log-file"),
       QStringLiteral("disable persistent logs (session and raw rsync) for this launch")},
      {QStringLiteral("rsync-path"),
       QStringLiteral("use PATH as the local rsync executable (overrides "
                      "Settings > Advanced > Rsync program; not rsync's "
                      "remote --rsync-path option)"),
       QStringLiteral("PATH")},
       {QStringLiteral("debug"),
        QStringLiteral("include diagnostics in the session log for this launch")},
  });
}

StartupOptions StartupOptions::parse(const QStringList& arguments, QString* error) {
  StartupOptions result;
  QCommandLineParser p;
  setupParser(p);
  // Accept common spellings of the directory-pair option in addition to the
  // documented --dir-pair / -d. A single-dash or punctuation-free variant
  // such as -dirpair would otherwise be treated as an unknown Qt switch and
  // silently ignored, restoring the recent profile instead.
  QStringList normalizedArguments;
  normalizedArguments.reserve(arguments.size());
  for (int index = 0; index < arguments.size(); ++index) {
    const QString arg = arguments.at(index);
    if (index == 0) {
      normalizedArguments.append(arg);
      continue;
    }
    const int equals = arg.indexOf(QLatin1Char('='));
    const QString option = equals >= 0 ? arg.left(equals) : arg;
    const QString value = equals >= 0 ? arg.mid(equals + 1) : QString();
    if (option.startsWith(QLatin1Char('-'))) {
      QString name = option.mid(option.startsWith(QStringLiteral("--")) ? 2 : 1);
      name.remove(QLatin1Char('-'));
      name.remove(QLatin1Char('_'));
      name = name.toLower();
      if (name == QLatin1String("dirpair") ||
          name == QLatin1String("dirpar") || option == QLatin1String("-d")) {
        normalizedArguments.append(QStringLiteral("--dir-pair"));
        if (!value.isEmpty()) normalizedArguments.append(value);
        continue;
      }
      if (option == QLatin1String("-profile")) {
        normalizedArguments.append(QStringLiteral("--profile"));
        if (!value.isEmpty()) normalizedArguments.append(value);
        continue;
      }
      if (option == QLatin1String("-help")) {
        normalizedArguments.append(QStringLiteral("--help"));
        if (!value.isEmpty()) normalizedArguments.append(value);
        continue;
      }
    }
    normalizedArguments.append(arg);
  }
  // Qt's own platform/style switches are forwarded to QApplication. They are
  // not application options, so separate them before QCommandLineParser sees
  // them (it rejects unknown switches).
  const QStringList known{QStringLiteral("--dir-pair"), QStringLiteral("-d"),
                          QStringLiteral("--profile"), QStringLiteral("-p"),
                          QStringLiteral("--backup"), QStringLiteral("--mode"),
                          QStringLiteral("--compare"),
                          QStringLiteral("--no-log-file"), QStringLiteral("--rsync-path"),
                          QStringLiteral("--debug"), QStringLiteral("--version"),
                          QStringLiteral("-v"), QStringLiteral("--help"),
                          QStringLiteral("-h")};
  QStringList appArguments;
  QStringList qtArgs;
  // QCommandLineParser::parse() expects the program name as argument zero,
  // exactly as QCoreApplication::arguments() provides it.
  for (int index = 0; index < normalizedArguments.size(); ++index) {
    const QString arg = normalizedArguments.at(index);
    // QCommandLineParser also accepts --option=value; keep those forms here
    // instead of forwarding them to Qt as unknown switches.
    const int equals = arg.indexOf(QLatin1Char('='));
    const QString optionName = equals > 0 ? arg.left(equals) : arg;
    if (arg.startsWith('-') && !known.contains(optionName)) {
      qtArgs.append(arg);
      if (equals < 0 && index + 1 < normalizedArguments.size() &&
          !normalizedArguments.at(index + 1).startsWith('-')) {
        qtArgs.append(normalizedArguments.at(++index));
      }
      continue;
    }
    appArguments.append(arg);
  }
  const bool ok = p.parse(appArguments);
  if (!ok && error) *error = p.errorText();
  QStringList positional = p.positionalArguments();
  if (p.isSet(QStringLiteral("dir-pair"))) {
    // QCommandLineParser consumes one value per option flag; the second
    // operand arrives as a positional argument.
    const auto pair = p.values(QStringLiteral("dir-pair"));
    if (!pair.isEmpty()) result.source = pair.first();
    if (pair.size() > 1) {
      result.destination = pair.at(1);
    } else if (!positional.isEmpty()) {
      result.destination = positional.takeFirst();
    }
  }
  result.qtArguments = positional + qtArgs;
  result.profile = p.value(QStringLiteral("profile"));
  result.backup = p.value(QStringLiteral("backup"));
  result.mode = p.value(QStringLiteral("mode"));
  result.modeSet = p.isSet(QStringLiteral("mode"));
  result.compare = p.isSet(QStringLiteral("compare"));
  result.noLogFile = p.isSet(QStringLiteral("no-log-file"));
  result.rsyncPath = p.value(QStringLiteral("rsync-path"));
  result.debug = p.isSet(QStringLiteral("debug"));
  result.version = p.isSet(QStringLiteral("version"));
  result.help = p.isSet(QStringLiteral("help"));
  if (result.mode != QStringLiteral("update") &&
      result.mode != QStringLiteral("mirror") &&
      result.mode != QStringLiteral("new-only")) {
    if (error != nullptr) {
      *error = QStringLiteral("Invalid mode: %1").arg(result.mode);
    }
    result.mode = QStringLiteral("update");
    return result;
  }
  if (result.compare && result.profile.isEmpty() &&
      (result.source.isEmpty() || result.destination.isEmpty())) {
    if (error != nullptr) {
      *error = QStringLiteral(
          "--compare requires --dir-pair SOURCE DESTINATION or --profile PROFILE");
    }
    result.compare = false;
  }
  return result;
}

void StartupOptions::printHelp() {
  QCommandLineParser p;
  setupParser(p);
  p.showHelp();
}

void StartupOptions::printVersion() {
  QCommandLineParser p;
  setupParser(p);
  p.showVersion();
}

}  // namespace qt_rsync::app
