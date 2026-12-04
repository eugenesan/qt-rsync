#pragma once

#include <QHash>
#include <QString>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QVector>
#include <QStringList>
#include <functional>

#include "core/Profile.h"

namespace qt_rsync::core {

struct ExternalTool {
  QString name;
  QString command;
  QString options;
  bool enabled = true;
  bool directories = false;
  // CLI tools can send their stdout/stderr to the session journal, and can
  // run inside a terminal emulator instead of detached with no console.
  bool journal = false;
  bool terminal = false;
  // The fixed first item of the Tools list. It is stored separately and
  // cannot be removed; an empty command means auto-detect.
  bool isDiff = false;
};

// The diff tool is a first-class entry in the Tools list but lives in its own
// settings keys, so the external list keeps its own numbering.
ExternalTool loadDiffTool();
void saveDiffTool(const ExternalTool& tool);

QVector<ExternalTool> loadExternalTools();
void saveExternalTools(const QVector<ExternalTool>& tools);

struct ToolContext {
  QString pickedFullPath;
  QString pickedDirectory;
  QString pickedName;
  QString otherFullPath;
  QString otherDirectory;
  QString otherName;
  Endpoint pickedEndpoint;
  Endpoint otherEndpoint;
  QString toolName;
  QString options;
};

ToolContext itemContext(const QString& path, bool isDirectory,
                        const QString& pickedRoot, const QString& otherRoot,
                        const Endpoint& pickedEndpoint,
                        const Endpoint& otherEndpoint,
                        const QString& toolName = QString(),
                        const QString& options = QString());

QHash<QString, QString> placeholderValues(const ToolContext& context);
QString expandPlaceholders(const QString& text,
                           const QHash<QString, QString>& values);
QStringList unknownPlaceholders(const QString& text);

// Splits and expands a tool command into an argument vector. Errors (empty
// command or unbalanced quotes) are returned in `error`.
QStringList buildToolCommand(const QString& command,
                             const QHash<QString, QString>& values,
                             QString* error = nullptr);

QString joinToolPath(const QString& root, const QString& path);

// The diff tool used when no diff command is configured: Git's
// diff.guitool, then diff.tool, each with an optional difftool.<name>.path,
// then the first installed of meld, kdiff3, kompare and vimdiff. On failure
// the result has an empty executable and `error` says what to do.
struct DiffTool {
  QString name;
  QString executable;
};
using ConfigLookup = std::function<QString(const QString& key)>;
using ExecutableLookup = std::function<QString(const QString& name)>;
QString gitConfigValue(const QString& key);
DiffTool resolveDiffTool(QString* error,
                         const ConfigLookup& configGet = gitConfigValue,
                         const ExecutableLookup& executableFind = {});

}  // namespace qt_rsync::core
