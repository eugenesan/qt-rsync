#include "core/RsyncCapabilities.h"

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

  bool capable = false;
  QProcess process;
  process.setProcessChannelMode(QProcess::MergedChannels);
  process.start(program, QStringList{QStringLiteral("--help")});
  if (process.waitForFinished(5000)) {
    const QString help = QString::fromLocal8Bit(process.readAllStandardOutput());
    capable = help.contains(QStringLiteral("--fuzzy-tree"));
  }
  cache().insert(key, capable);
  return capable;
}

QString versionLine(const QString& program) {
  const QString key = cacheKey(program);
  const auto found = versionCache().constFind(key);
  if (found != versionCache().cend()) return found.value();

  QString line;
  QProcess process;
  process.setProcessChannelMode(QProcess::MergedChannels);
  process.start(program, QStringList{QStringLiteral("--version")});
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
