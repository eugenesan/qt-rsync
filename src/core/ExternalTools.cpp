#include "core/ExternalTools.h"

#include "core/Storage.h"

#include <QDir>
#include <QProcess>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>

namespace qt_rsync::core {
namespace {

const QSet<QString> kKnown{QStringLiteral("a"), QStringLiteral("f"),
                           QStringLiteral("x"), QStringLiteral("b"),
                           QStringLiteral("d"), QStringLiteral("A"),
                           QStringLiteral("F"), QStringLiteral("X"),
                           QStringLiteral("B"), QStringLiteral("D"),
                           QStringLiteral("R"), QStringLiteral("U"),
                           QStringLiteral("V"), QStringLiteral("W"),
                           QStringLiteral("P"), QStringLiteral("T"),
                           QStringLiteral("O")};

void splitName(const QString& name, QString* stem, QString* extension) {
  const int dot = name.lastIndexOf(QLatin1Char('.'));
  if (dot <= 0) {
    *stem = name;
    extension->clear();
    return;
  }
  *stem = name.left(dot);
  *extension = name.mid(dot + 1);
}

}  // namespace

ExternalTool loadDiffTool() {
  core::storage::Settings settings;
  ExternalTool tool;
  tool.isDiff = true;
  tool.name = settings.value(QStringLiteral("tools/diff/name"),
                             QStringLiteral("Diff Tool")).toString();
  // Older versions kept only the command under tools/diff-command.
  tool.command = settings
                     .value(QStringLiteral("tools/diff/command"),
                            settings.value(QStringLiteral("tools/diff-command")))
                     .toString();
  tool.options = settings.value(QStringLiteral("tools/diff/options")).toString();
  tool.enabled =
      settings.value(QStringLiteral("tools/diff/enabled"), true).toBool();
  tool.directories =
      settings.value(QStringLiteral("tools/diff/directories"), false).toBool();
  tool.journal =
      settings.value(QStringLiteral("tools/diff/journal"), false).toBool();
  tool.terminal =
      settings.value(QStringLiteral("tools/diff/terminal"), false).toBool();
  if (tool.name.isEmpty()) tool.name = QStringLiteral("Diff Tool");
  return tool;
}

void saveDiffTool(const ExternalTool& tool) {
  core::storage::Settings settings;
  settings.setValue(QStringLiteral("tools/diff/name"), tool.name);
  settings.setValue(QStringLiteral("tools/diff/command"), tool.command);
  settings.setValue(QStringLiteral("tools/diff/options"), tool.options);
  settings.setValue(QStringLiteral("tools/diff/enabled"), tool.enabled);
  settings.setValue(QStringLiteral("tools/diff/directories"), tool.directories);
  settings.setValue(QStringLiteral("tools/diff/journal"), tool.journal);
  settings.setValue(QStringLiteral("tools/diff/terminal"), tool.terminal);
  // Keep the old key in step for readers that predate the tool entry.
  settings.setValue(QStringLiteral("tools/diff-command"), tool.command);
  settings.sync();
}

QVector<ExternalTool> loadExternalTools() {
  QVector<ExternalTool> tools;
  core::storage::Settings settings;
  const int count =
      settings.value(QStringLiteral("tools/external/count"), 0).toInt();
  for (int index = 1; index <= count; ++index) {
    const QString prefix =
        QStringLiteral("tools/external/%1/").arg(index);
    ExternalTool tool;
    tool.name = settings.value(prefix + QStringLiteral("name")).toString();
    tool.command = settings.value(prefix + QStringLiteral("command")).toString();
    tool.options = settings.value(prefix + QStringLiteral("options")).toString();
    tool.enabled =
        settings.value(prefix + QStringLiteral("enabled"), true).toBool();
    tool.directories =
        settings.value(prefix + QStringLiteral("directories"), false).toBool();
    tool.journal =
        settings.value(prefix + QStringLiteral("journal"), false).toBool();
    tool.terminal =
        settings.value(prefix + QStringLiteral("terminal"), false).toBool();
    if (!tool.name.isEmpty() && !tool.command.isEmpty()) tools.append(tool);
  }
  return tools;
}

void saveExternalTools(const QVector<ExternalTool>& tools) {
  core::storage::Settings settings;
  const QStringList oldKeys = settings.allKeys();
  for (const QString& key : oldKeys) {
    if (key.startsWith(QStringLiteral("tools/external/"))) settings.remove(key);
  }
  settings.setValue(QStringLiteral("tools/external/count"), tools.size());
  for (int index = 0; index < tools.size(); ++index) {
    const ExternalTool& tool = tools.at(index);
    const QString prefix =
        QStringLiteral("tools/external/%1/").arg(index + 1);
    settings.setValue(prefix + QStringLiteral("name"), tool.name);
    settings.setValue(prefix + QStringLiteral("command"), tool.command);
    settings.setValue(prefix + QStringLiteral("options"), tool.options);
    settings.setValue(prefix + QStringLiteral("enabled"), tool.enabled);
    settings.setValue(prefix + QStringLiteral("directories"), tool.directories);
    settings.setValue(prefix + QStringLiteral("journal"), tool.journal);
    settings.setValue(prefix + QStringLiteral("terminal"), tool.terminal);
  }
  settings.sync();
}

QString joinToolPath(const QString& root, const QString& path) {
  const QString cleanRoot = root;
  const QString cleanPath = path;
  if (cleanRoot.isEmpty()) return cleanPath;
  if (cleanPath.isEmpty()) return cleanRoot;
  const QString base = cleanRoot.endsWith(QLatin1Char('/'))
                            ? cleanRoot.chopped(1)
                            : cleanRoot;
  const QString item = cleanPath.startsWith(QLatin1Char('/'))
                           ? cleanPath.mid(1)
                           : cleanPath;
  return base + QLatin1Char('/') + item;
}

ToolContext itemContext(const QString& path, bool isDirectory,
                        const QString& pickedRoot, const QString& otherRoot,
                        const Endpoint& pickedEndpoint,
                        const Endpoint& otherEndpoint,
                        const QString& toolName, const QString& options) {
  ToolContext context;
  context.pickedFullPath = joinToolPath(pickedRoot, path);
  context.otherFullPath = joinToolPath(otherRoot, path);
  const QString name = path.split(QLatin1Char('/')).last();
  context.pickedName = name;
  context.otherName = name;
  if (isDirectory) {
    context.pickedDirectory = context.pickedFullPath;
    context.otherDirectory = context.otherFullPath;
  } else {
    context.pickedDirectory = context.pickedFullPath.section(
        QLatin1Char('/'), 0, -2);
    context.otherDirectory = context.otherFullPath.section(
        QLatin1Char('/'), 0, -2);
  }
  context.pickedEndpoint = pickedEndpoint;
  context.otherEndpoint = otherEndpoint;
  context.toolName = toolName;
  context.options = options;
  return context;
}

QHash<QString, QString> placeholderValues(const ToolContext& context) {
  QString pickedStem, pickedExtension, otherStem, otherExtension;
  splitName(context.pickedName, &pickedStem, &pickedExtension);
  splitName(context.otherName, &otherStem, &otherExtension);
  const Endpoint& endpoint = context.otherEndpoint;
  const QString host = endpoint.host;
  const QString user = endpoint.user;
  const bool remote = endpoint.kind == EndpointKind::Ssh;
  QHash<QString, QString> values;
  values.insert(QStringLiteral("a"), context.pickedFullPath);
  values.insert(QStringLiteral("f"), context.pickedName);
  values.insert(QStringLiteral("x"), pickedExtension);
  values.insert(QStringLiteral("b"), pickedStem);
  values.insert(QStringLiteral("d"), context.pickedDirectory);
  values.insert(QStringLiteral("A"), context.otherFullPath);
  values.insert(QStringLiteral("F"), context.otherName);
  values.insert(QStringLiteral("X"), otherExtension);
  values.insert(QStringLiteral("B"), otherStem);
  values.insert(QStringLiteral("D"), context.otherDirectory);
  values.insert(QStringLiteral("R"), host);
  values.insert(QStringLiteral("U"), user);
  values.insert(QStringLiteral("V"), user.isEmpty() ? QString() : QStringLiteral("@"));
  values.insert(QStringLiteral("W"), host.isEmpty() ? QString() : QStringLiteral(":"));
  values.insert(QStringLiteral("P"), remote ? QStringLiteral("://") : QString());
  values.insert(QStringLiteral("T"), context.toolName);
  values.insert(QStringLiteral("O"), context.options);
  return values;
}

QString expandPlaceholders(const QString& text,
                           const QHash<QString, QString>& values) {
  static const QRegularExpression placeholder(
      QStringLiteral("%(%|[A-Za-z])"));
  QString result;
  int position = 0;
  auto it = placeholder.globalMatch(text);
  while (it.hasNext()) {
    const QRegularExpressionMatch match = it.next();
    result += text.mid(position, match.capturedStart() - position);
    const QString key = match.captured(1);
    if (key == QStringLiteral("%")) {
      result += QStringLiteral("%");
    } else {
      result += values.value(key, match.captured(0));
    }
    position = match.capturedEnd();
  }
  result += text.mid(position);
  return result;
}

QStringList unknownPlaceholders(const QString& text) {
  static const QRegularExpression placeholder(
      QStringLiteral("%(%|[A-Za-z])"));
  QStringList unknown;
  auto it = placeholder.globalMatch(text);
  while (it.hasNext()) {
    const QRegularExpressionMatch match = it.next();
    const QString key = match.captured(1);
    if (key != QStringLiteral("%") && !kKnown.contains(key) &&
        !unknown.contains(match.captured(0))) {
      unknown.append(match.captured(0));
    }
  }
  return unknown;
}

QStringList buildToolCommand(const QString& command,
                             const QHash<QString, QString>& values,
                             QString* error) {
  const QStringList parts = QProcess::splitCommand(command);
  if (parts.isEmpty()) {
    if (error != nullptr) *error = QStringLiteral("The tool command is empty.");
    return {};
  }
  QStringList argv;
  for (const QString& part : parts) {
    const QString expanded = expandPlaceholders(part, values);
    if (expanded.isEmpty() && !part.isEmpty()) continue;
    if (part.contains(QStringLiteral("%O"))) {
      argv.append(QProcess::splitCommand(expanded));
    } else {
      argv.append(expanded);
    }
  }
  return argv;
}

QString gitConfigValue(const QString& key) {
  QProcess git;
  git.start(QStringLiteral("git"),
            {QStringLiteral("config"), QStringLiteral("--get"), key});
  if (!git.waitForFinished(2000)) {
    git.kill();
    git.waitForFinished(500);
    return {};
  }
  if (git.exitStatus() != QProcess::NormalExit || git.exitCode() != 0) return {};
  return QString::fromLocal8Bit(git.readAllStandardOutput()).trimmed();
}

DiffTool resolveDiffTool(QString* error, const ConfigLookup& configGet,
                         const ExecutableLookup& executableFind) {
  const auto config = [&configGet](const QString& key) {
    return configGet ? configGet(key).trimmed() : QString();
  };
  const auto find = [&executableFind](const QString& name) {
    return executableFind ? executableFind(name)
                          : QStandardPaths::findExecutable(name);
  };
  QString configured = config(QStringLiteral("diff.guitool"));
  if (configured.isEmpty()) configured = config(QStringLiteral("diff.tool"));
  const QStringList candidates =
      configured.isEmpty()
          ? QStringList{QStringLiteral("meld"), QStringLiteral("kdiff3"),
                        QStringLiteral("kompare"), QStringLiteral("vimdiff")}
          : QStringList{configured};
  for (const QString& name : candidates) {
    QString executable = config(QStringLiteral("difftool.%1.path").arg(name));
    if (executable.isEmpty()) executable = find(name);
    if (!executable.isEmpty()) {
      if (error) error->clear();
      return {name, executable};
    }
  }
  if (error) {
    *error = configured.isEmpty()
                 ? QStringLiteral(
                       "No supported diff tool was found. Install meld, kdiff3, "
                       "kompare, or vimdiff, or configure Git's diff.guitool.")
                 : QStringLiteral("Configured diff tool is not available: %1")
                       .arg(configured);
  }
  return {};
}

}  // namespace qt_rsync::core
