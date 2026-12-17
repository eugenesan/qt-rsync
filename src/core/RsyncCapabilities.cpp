#include "core/RsyncCapabilities.h"

#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QProcess>
#include <QStandardPaths>

namespace qt_rsync::core::capabilities {
namespace {

QHash<QString, bool>& cache() {
  static QHash<QString, bool> values;
  return values;
}

QHash<QString, QString>& versionCache() {
  static QHash<QString, QString> values;
  return values;
}

}  // namespace

QString resolvedProgram(const QString& program) {
  QString resolved = program.trimmed();
  if (resolved.isEmpty()) resolved = QStringLiteral("rsync");
  // Match the command builder: an explicit "~/" path is expanded before the
  // executable is validated/probed. QProcess does not expand tildes itself.
  if (resolved.startsWith(QLatin1String("~/"))) {
    resolved = QDir::homePath() + resolved.mid(1);
  }
  if (!resolved.contains(QLatin1Char('/'))) {
    const QString found = QStandardPaths::findExecutable(resolved);
    if (!found.isEmpty()) resolved = found;
  }
  const QFileInfo info(resolved);
  return info.exists() ? info.absoluteFilePath() : resolved;
}

namespace {

QString cacheKey(const QString& program) {
  const QString resolved = resolvedProgram(program);
  const QFileInfo info(resolved);
  if (!info.exists()) return resolved;
  return QStringLiteral("%1|%2|%3")
      .arg(info.absoluteFilePath())
      .arg(info.size())
      .arg(info.lastModified().toMSecsSinceEpoch());
}

}  // namespace

bool supportsFuzzyTree(const QString& program) {
  const QString key = cacheKey(program);
  const auto found = cache().constFind(key);
  if (found != cache().cend()) return found.value();

  const QString executable = resolvedProgram(program);
  bool capable = false;

  // Validate the option directly instead of trusting the help text: patched
  // and unpatched builds have differed in how (or whether) --help lists it.
  // An accepted option reaches the normal help output; an unknown option is
  // rejected before help runs with a non-zero exit status.
  QProcess optionProbe;
  optionProbe.setProcessChannelMode(QProcess::MergedChannels);
  optionProbe.start(executable,
                    QStringList{QStringLiteral("--fuzzy-tree"),
                                QStringLiteral("--help")});
  if (optionProbe.waitForFinished(5000) &&
      optionProbe.exitStatus() == QProcess::NormalExit &&
      optionProbe.exitCode() == 0) {
    const QString output =
        QString::fromLocal8Bit(optionProbe.readAllStandardOutput());
    capable = output.contains(QStringLiteral("Usage:")) &&
              !output.contains(QStringLiteral("unknown option"));
  }

  if (!capable) {
    // Fallback for unusual wrappers/builds where combining the option with
    // --help is rejected but the regular help screen advertises it.
    QProcess helpProbe;
    helpProbe.setProcessChannelMode(QProcess::MergedChannels);
    helpProbe.start(executable, QStringList{QStringLiteral("--help")});
    if (helpProbe.waitForFinished(5000)) {
      const QString help =
          QString::fromLocal8Bit(helpProbe.readAllStandardOutput());
      capable = help.contains(QStringLiteral("--fuzzy-tree"));
    }
  }

  cache().insert(key, capable);
  return capable;
}

QString versionLine(const QString& program) {
  const QString key = cacheKey(program);
  const auto found = versionCache().constFind(key);
  if (found != versionCache().cend()) return found.value();

  QString line;
  const QString executable = resolvedProgram(program);
  QProcess process;
  process.setProcessChannelMode(QProcess::MergedChannels);
  process.start(executable, QStringList{QStringLiteral("--version")});
  if (process.waitForFinished(5000)) {
    const QString text = QString::fromLocal8Bit(process.readAllStandardOutput());
    line = text.section(QLatin1Char('\n'), 0, 0).trimmed();
  }
  versionCache().insert(key, line);
  return line;
}

void clearCache() {
  cache().clear();
  versionCache().clear();
}

bool isFuzzyTreeUnknownOption(int exitCode, const QString& stderrText) {
  if (exitCode != 4 && exitCode != 12) return false;
  return stderrText.contains(QStringLiteral("--fuzzy-tree: unknown option"));
}

}  // namespace qt_rsync::core::capabilities
