#include "core/Parser.h"

#include <QHash>
#include <QRegularExpression>

#include <cmath>

namespace qt_rsync::core {
namespace {

const QString kSeparator = QStringLiteral("|qpy-rsync|");
constexpr QLatin1StringView kSeparatorLatin1("|qpy-rsync|");
constexpr qsizetype kSeparatorSize = 11;

Kind kindFromCode(QStringView code) {
  if (code.startsWith(QLatin1String("*deleting"))) return Kind::Unknown;
  if (code.size() < 2) return Kind::Unknown;
  switch (code.at(1).toLatin1()) {
    case 'f': return Kind::File;
    case 'd': return Kind::Directory;
    case 'L': return Kind::Symlink;
    case 'D': return Kind::Device;
    case 'S': return Kind::Special;
    default: return Kind::Unknown;
  }
}

bool isItemizedCode(QStringView code) {
  return code.startsWith(QLatin1String("*deleting")) || code.size() == 11;
}

// Itemized codes repeat across almost every line, and modification times
// repeat within a folder. Sharing one QString per distinct value saves an
// allocation per field and tens of megabytes on a large comparison. The
// keys are views into the text being parsed, which outlives the interner.
class Interner {
 public:
  QString get(QStringView value) {
    const auto it = values_.constFind(value);
    if (it != values_.cend()) return it.value();
    // Bound the table: distinct times can be as many as the lines.
    if (values_.size() >= 65536) values_.clear();
    QString owned = value.toString();
    values_.insert(value, owned);
    return owned;
  }

 private:
  QHash<QStringView, QString> values_;
};

// One itemized record, parsed from a view. Same rules as the original
// QString::split() implementation: exactly four fields, an itemized code,
// and a real path.
std::optional<Change> parseRecordView(QStringView rawLine, bool deleteEnabled,
                                      Interner* codes, Interner* times) {
  const QStringView line = rawLine.trimmed();
  if (line.isEmpty()) return std::nullopt;
  const qsizetype first = line.indexOf(kSeparatorLatin1);
  if (first < 0) return std::nullopt;
  const qsizetype second = line.indexOf(kSeparatorLatin1, first + kSeparatorSize);
  if (second < 0) return std::nullopt;
  const qsizetype third = line.indexOf(kSeparatorLatin1, second + kSeparatorSize);
  if (third < 0) return std::nullopt;
  if (line.indexOf(kSeparatorLatin1, third + kSeparatorSize) >= 0) return std::nullopt;
  const QStringView code = line.left(first);
  if (!isItemizedCode(code)) return std::nullopt;
  const QStringView sizeText =
      line.mid(first + kSeparatorSize, second - first - kSeparatorSize).trimmed();
  const QStringView modifiedTime =
      line.mid(second + kSeparatorSize, third - second - kSeparatorSize);
  const QStringView nameAndLink = line.mid(third + kSeparatorSize);
  if (nameAndLink.contains(QChar('\0'))) return std::nullopt;

  const bool deleting = code.startsWith(QLatin1String("*deleting"));
  Change change;
  if (deleting) {
    change.action = deleteEnabled ? Action::Delete : Action::DestinationOnly;
    change.kind = nameAndLink.endsWith(u'/') ? Kind::Directory : Kind::File;
  } else {
    bool ok = false;
    const qlonglong size = sizeText.toLongLong(&ok);
    change.size = ok ? size : 0;
    if (!modifiedTime.isEmpty()) {
      change.modifiedTime = times != nullptr ? times->get(modifiedTime)
                                             : modifiedTime.toString();
    }
    change.kind = kindFromCode(code);
    const QStringView attributes = code.mid(2);
    const char marker = code.isEmpty() ? ' ' : code.at(0).toLatin1();
    if (attributes.contains(u'+')) {
      change.action = Action::Create;
    } else if (marker == '>' || marker == '<' || marker == 'c' || marker == 'h') {
      change.action = Action::UpdateContent;
    } else {
      bool metadataChanged = false;
      for (const QChar character : attributes) {
        if (character != QLatin1Char('.') && character != QLatin1Char(' ')) {
          metadataChanged = true;
          break;
        }
      }
      change.action = metadataChanged ? Action::UpdateMetadata : Action::NoChange;
    }
  }

  QStringView path = nameAndLink;
  if (change.kind == Kind::Symlink) {
    const qsizetype marker = path.indexOf(QLatin1String(" -> "));
    if (marker >= 0) {
      change.linkTarget = path.mid(marker + 4).toString();
      path = path.left(marker);
    }
  }
  if (path.isEmpty() || path == QLatin1String(".") || path == QLatin1String("./")) {
    return std::nullopt;
  }
  change.itemizedCode = codes != nullptr ? codes->get(code) : code.toString();
  change.path = path.toString();
  return change;
}

const QStringList kSummaryPrefixes{
    QStringLiteral("Number of files"),
    QStringLiteral("Number of created files"),
    QStringLiteral("Number of deleted files"),
    QStringLiteral("Number of regular files transferred"),
    QStringLiteral("Total file size:"),
    QStringLiteral("Total transferred file size:"),
    QStringLiteral("Literal data:"),
    QStringLiteral("Matched data:"),
    QStringLiteral("File list size:"),
    QStringLiteral("File list generation time:"),
    QStringLiteral("File list transfer time:"),
    QStringLiteral("Total bytes sent:"),
    QStringLiteral("Total bytes received:"),
    QStringLiteral("sent "),
    QStringLiteral("received "),
    QStringLiteral("Speedup is"),
    QStringLiteral("sending incremental file list"),
};

}  // namespace

std::optional<SyncProgress> parseSyncProgress(const QString& rawLine) {
  const QString line = rawLine.trimmed();
  if (!line.contains(QLatin1String("to-chk=")) &&
      !line.contains(QLatin1String("ir-chk="))) {
    return std::nullopt;
  }
  static const QRegularExpression counter(
      QStringLiteral(R"((?:xfr#(\d+),\s*)?(?:ir-chk|to-chk)=(\d+)/(\d+))"));
  const QRegularExpressionMatch match = counter.match(line);
  if (!match.hasMatch()) return std::nullopt;
  SyncProgress result;
  result.filesCompleted = match.captured(1).toInt();
  result.filesRemaining = match.captured(2).toInt();
  result.filesTotal = match.captured(3).toInt();
  if (result.filesTotal > 0) {
    result.percent = static_cast<int>(
        std::round(100.0 * (result.filesTotal - result.filesRemaining) /
                   result.filesTotal));
  } else {
    const int denominator = result.filesCompleted + result.filesRemaining;
    result.percent = denominator > 0
                         ? static_cast<int>(std::round(
                               100.0 * result.filesCompleted / denominator))
                         : 0;
  }
  result.percent = qBound(0, result.percent, 100);
  return result;
}

bool isRsyncSummaryLine(const QString& rawLine) {
  const QString line = rawLine.trimmed();
  if (line.contains(QLatin1String("error"), Qt::CaseInsensitive) ||
      line.contains(QLatin1String("failed"), Qt::CaseInsensitive) ||
      line.contains(QLatin1String("warning"), Qt::CaseInsensitive)) {
    return true;
  }
  for (const QString& prefix : kSummaryPrefixes) {
    if (line.startsWith(prefix)) return true;
  }
  return false;
}

QString describeItemized(const QString& code) {
  if (code.startsWith(QLatin1String("*deleting"))) {
    return QStringLiteral("destination-only object will be deleted");
  }
  if (code.size() < 11) return QStringLiteral("unrecognized rsync action");
  const QString attributes = code.mid(2, 9);
  if (attributes.contains('+')) return QStringLiteral("new object");
  static const QVector<QPair<int, QString>> labels{
      {0, QStringLiteral("checksum/value")},
      {1, QStringLiteral("size")},
      {2, QStringLiteral("modification time")},
      {3, QStringLiteral("permissions")},
      {4, QStringLiteral("owner")},
      {5, QStringLiteral("group")},
      {6, QStringLiteral("ACL")},
      {7, QStringLiteral("extended attributes")},
  };
  QStringList reasons;
  for (const auto& label : labels) {
    if (label.first < attributes.size() &&
        attributes.at(label.first) != QLatin1Char('.') &&
        attributes.at(label.first) != QLatin1Char(' ')) {
      reasons << label.second;
    }
  }
  return reasons.isEmpty() ? QStringLiteral("rsync reported a change")
                           : reasons.join(QStringLiteral(", "));
}

bool looksLikeItemizedRecord(const QString& rawLine) {
  const qsizetype first = rawLine.indexOf(kSeparator);
  if (first <= 0) return false;
  const qsizetype second = rawLine.indexOf(kSeparator, first + kSeparator.size());
  if (second < 0) return false;
  const qsizetype third = rawLine.indexOf(kSeparator, second + kSeparator.size());
  if (third < 0) return false;
  if (rawLine.indexOf(kSeparator, third + kSeparator.size()) >= 0) return false;
  const QString code = rawLine.first(first).trimmed();
  if (!isItemizedCode(code)) return false;
  const QString path = rawLine.mid(third + kSeparator.size()).trimmed();
  return !path.isEmpty() && path != QLatin1String(".") &&
         path != QLatin1String("./");
}

bool looksLikeItemizedRecord(QByteArrayView rawLine) {
  constexpr QByteArrayView separator("|qpy-rsync|");
  const qsizetype first = rawLine.indexOf(separator);
  if (first <= 0) return false;
  const qsizetype second = rawLine.indexOf(separator, first + separator.size());
  if (second < 0) return false;
  const qsizetype third = rawLine.indexOf(separator, second + separator.size());
  if (third < 0) return false;
  if (rawLine.indexOf(separator, third + separator.size()) >= 0) return false;
  const QByteArrayView code = rawLine.first(first).trimmed();
  if (!code.startsWith("*deleting") && code.size() != 11) return false;
  const QByteArrayView path = rawLine.sliced(third + separator.size()).trimmed();
  return !path.isEmpty() && path != "." && path != "./";
}

std::optional<Change> parseRecord(const QString& rawLine, bool deleteEnabled) {
  return parseRecordView(rawLine, deleteEnabled, nullptr, nullptr);
}

QVector<Change> parseInventory(const QString& text) {
  QVector<Change> changes;
  static const QRegularExpression line(
      QStringLiteral("^([-dDL])\\S*\\s+([\\d,]+)\\s+(\\d{4}/\\d{2}/\\d{2})\\s+"
                     "(\\d{2}:\\d{2}:\\d{2})\\s+(.+)$"));
  for (const QString& entry : text.split('\n')) {
    const auto match = line.match(entry.trimmed());
    if (!match.hasMatch()) continue;
    QString path = match.captured(5).trimmed();
    if (path.isEmpty() || path == QLatin1String(".") || path == QLatin1String("./")) continue;
    while (path.endsWith('/')) path.chop(1);
    Change change;
    change.path = path;
    change.action = Action::NoChange;
    change.kind = match.captured(1) == QLatin1String("d") ? Kind::Directory : Kind::File;
    change.itemizedCode = QStringLiteral("=");
    bool ok = false;
    const qlonglong size = match.captured(2).remove(',').toLongLong(&ok);
    if (ok) change.size = size;
    change.modifiedTime =
        match.captured(3) + QLatin1Char('-') + match.captured(4);
    changes.append(change);
  }
  return changes;
}

ParseResult parseOutput(const QString& text, bool deleteEnabled) {
  // Walk the lines as views; splitting into a QStringList first allocated
  // one string per line on top of the fields of every record.
  ParseResult result;
  result.changes.reserve(text.count(u'\n') + 1);
  Interner codes;
  Interner times;
  const QStringView all(text);
  qsizetype start = 0;
  while (start <= all.size()) {
    qsizetype end = all.indexOf(u'\n', start);
    if (end < 0) end = all.size();
    const QStringView line = all.mid(start, end - start);
    auto change = parseRecordView(line, deleteEnabled, &codes, &times);
    if (change.has_value()) {
      result.changes.append(std::move(*change));
    } else if (!line.trimmed().isEmpty() && !line.contains(kSeparatorLatin1)) {
      result.diagnostics.append(line.trimmed().toString());
    }
    start = end + 1;
  }
  result.changes.squeeze();
  return result;
}

}  // namespace qt_rsync::core
