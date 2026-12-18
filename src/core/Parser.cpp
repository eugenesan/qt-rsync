#include "core/Parser.h"

#include <QHash>
#include <QRegularExpression>

#include <cmath>

namespace qt_rsync::core {
namespace {

const QString kSeparator = QStringLiteral("|qt-rsync|");
constexpr QLatin1StringView kSeparatorLatin1("|qt-rsync|");
constexpr qsizetype kSeparatorSize = 10;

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

// rsync's itemized code (%i) is always 11 characters ("*deleting  " too).
// When the source is remote, rsync prints deletions right after a progress
// update without ending its line, so a record can arrive as
// "23,633,524   0%   22.01GB/s    0:00:00 (xfr#1044, to-chk=0/141820)*deleting  |...".
// The record is complete; only the progress text in front of the code must
// go. Recognized narrowly: a progress update ends with "-chk=N/M)".
template <typename View>
View withoutProgressPrefix(View code) {
  constexpr qsizetype width = 11;
  if (code.size() <= width) return code;
  const View prefix = code.first(code.size() - width).trimmed();
  if (prefix.isEmpty() || prefix.back() != ')') return code;
  // "-chk=" after the last '(' (the "(xfr#N, to-chk=N/M)" counter).
  const qsizetype open = prefix.lastIndexOf('(');
  if (open < 0) return code;
  const View counter = prefix.sliced(open);
  bool found = false;
  for (qsizetype i = 0; i + 5 <= counter.size(); ++i) {
    if (counter[i] == '-' && counter[i + 1] == 'c' && counter[i + 2] == 'h' &&
        counter[i + 3] == 'k' && counter[i + 4] == '=') {
      found = true;
      break;
    }
  }
  return found ? code.last(width) : code;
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

// One itemized record, parsed from a view. A line without the field
// separator is not a record (rsync's own messages) and gives no error. A
// line with the separator must follow the output contract exactly, as in
// qpy's parse_record(): four fields, an itemized code, a numeric size, a
// real path. Anything else sets `error`: such a line was mixed up with
// other output, and reading it as a change (or dropping it) would show or
// synchronize the wrong thing.
std::optional<Change> parseRecordView(QStringView rawLine, bool deleteEnabled,
                                      Interner* codes, Interner* times,
                                      QString* error) {
  const auto fail = [error](const QString& message) -> std::optional<Change> {
    if (error != nullptr) *error = message;
    return std::nullopt;
  };
  const QStringView line = rawLine.trimmed();
  if (line.isEmpty()) return std::nullopt;
  const qsizetype first = line.indexOf(kSeparatorLatin1);
  if (first < 0) return std::nullopt;
  const qsizetype second = line.indexOf(kSeparatorLatin1, first + kSeparatorSize);
  const qsizetype third =
      second < 0 ? -1 : line.indexOf(kSeparatorLatin1, second + kSeparatorSize);
  if (third < 0) {
    return fail(QStringLiteral("Expected four output fields, got %1")
                    .arg(second < 0 ? 2 : 3));
  }
  const QStringView code = withoutProgressPrefix(line.left(first));
  if (!isItemizedCode(code)) {
    return fail(QStringLiteral("Invalid itemized code: '%1'").arg(code));
  }
  if (line.indexOf(kSeparatorLatin1, third + kSeparatorSize) >= 0) {
    return fail(QStringLiteral(
        "Field separator appears in filename; record is ambiguous"));
  }
  const QStringView sizeText =
      line.mid(first + kSeparatorSize, second - first - kSeparatorSize).trimmed();
  const QStringView modifiedTime =
      line.mid(second + kSeparatorSize, third - second - kSeparatorSize);
  const QStringView nameAndLink = line.mid(third + kSeparatorSize);
  if (nameAndLink.contains(QChar('\0'))) {
    return fail(QStringLiteral("NUL in rsync output is unsupported"));
  }
  if (!code.startsWith(QLatin1String("*deleting"))) {
    bool digits = !sizeText.isEmpty();
    for (const QChar character : sizeText) {
      if (character < u'0' || character > u'9') {
        digits = false;
        break;
      }
    }
    if (!digits) return fail(QStringLiteral("Invalid size field: '%1'").arg(sizeText));
  }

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
  if (!code.isEmpty() && code.at(0) == u'h') {
    // Hard-link records name the created file first, then the first link
    // it shares the inode with: "path => first-link". With --fuzzy-tree
    // every tree-basis link match arrives this way, so keeping the suffix
    // would invent a bogus "a => b" path (and folders) in the comparison.
    const qsizetype arrow = path.indexOf(QLatin1String(" => "));
    if (arrow >= 0) path = path.left(arrow);
  }
  // The compared folder itself is "." or "./": the root, not an item.
  if (path == QLatin1String(".") || path == QLatin1String("./")) return std::nullopt;
  if (path.isEmpty()) return fail(QStringLiteral("Empty change path"));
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
    // Patched rsync reports receiver writes here; the line is a real summary
    // and belongs in the journal with the rest of the --stats block.
    QStringLiteral("Number of 4 KiB logical blocks touched:"),
    QStringLiteral("File list size:"),
    QStringLiteral("File list generation time:"),
    QStringLiteral("File list transfer time:"),
    QStringLiteral("Total bytes sent:"),
    QStringLiteral("Total bytes received:"),
    QStringLiteral("sent "),
    QStringLiteral("received "),
    QStringLiteral("Speedup is"),
    // rsync's final stats line reads "total size is N  speedup is X", not
    // "Speedup is ...", so it needs its own prefix to reach the journal.
    QStringLiteral("total size is "),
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

bool isRsyncBackupLine(const QString& rawLine) {
  const QString line = rawLine.trimmed();
  return line.startsWith(QLatin1String("backed up ")) ||
         line.contains(QLatin1String("backup_dir is"));
}

bool isRsyncSummaryLine(const QString& rawLine) {
  const QString line = rawLine.trimmed();
  if (isRsyncBackupLine(line)) return false;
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

std::optional<TreeBasis> parseTreeBasisLine(const QString& rawLine) {
  static const QString found = QStringLiteral("found tree basis: ");
  static const QString verified = QStringLiteral("verified tree basis: ");
  const QString line = rawLine.trimmed();
  const bool isVerified = line.startsWith(verified);
  const QString& prefix = isVerified ? verified : found;
  if (!line.startsWith(prefix) || !line.endsWith(QLatin1Char(')'))) {
    return std::nullopt;
  }
  const qsizetype tag = line.lastIndexOf(QStringLiteral(" ("));
  if (tag < static_cast<qsizetype>(prefix.size())) return std::nullopt;
  const QString kindText = line.mid(tag + 2, line.size() - tag - 3);
  TreeBasis basis;
  if (kindText == QLatin1String("link")) {
    basis.kind = TreeBasis::Kind::Link;
  } else if (kindText == QLatin1String("copy")) {
    basis.kind = TreeBasis::Kind::Copy;
  } else if (!isVerified && kindText == QLatin1String("delta")) {
    basis.kind = TreeBasis::Kind::Delta;
  } else if (!isVerified && kindText == QLatin1String("verify")) {
    basis.kind = TreeBasis::Kind::Verify;
  } else {
    return std::nullopt;
  }
  const QString body = line.mid(prefix.size(), tag - prefix.size());
  const qsizetype arrow = body.lastIndexOf(QStringLiteral(" => "));
  if (arrow <= 0 || arrow + 4 >= body.size()) return std::nullopt;
  basis.oldPath = body.left(arrow);
  basis.newPath = body.mid(arrow + 4);
  if (basis.oldPath.isEmpty() || basis.newPath.isEmpty()) return std::nullopt;
  return basis;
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
  const QStringView code = withoutProgressPrefix(QStringView(rawLine).first(first)).trimmed();
  if (!isItemizedCode(code)) return false;
  if (!code.startsWith(QLatin1String("*deleting"))) {
    const QStringView size =
        QStringView(rawLine)
            .mid(first + kSeparator.size(), second - first - kSeparator.size())
            .trimmed();
    if (size.isEmpty()) return false;
    for (const QChar character : size) {
      if (character < u'0' || character > u'9') return false;
    }
  }
  const QString path = rawLine.mid(third + kSeparator.size()).trimmed();
  return !path.isEmpty() && path != QLatin1String(".") &&
         path != QLatin1String("./");
}

bool looksLikeItemizedRecord(QByteArrayView rawLine) {
  constexpr QByteArrayView separator("|qt-rsync|");
  const qsizetype first = rawLine.indexOf(separator);
  if (first <= 0) return false;
  const qsizetype second = rawLine.indexOf(separator, first + separator.size());
  if (second < 0) return false;
  const qsizetype third = rawLine.indexOf(separator, second + separator.size());
  if (third < 0) return false;
  if (rawLine.indexOf(separator, third + separator.size()) >= 0) return false;
  const QByteArrayView code = withoutProgressPrefix(rawLine.first(first)).trimmed();
  const bool deleting = code.startsWith("*deleting");
  if (!deleting && code.size() != 11) return false;
  if (!deleting) {
    const QByteArrayView size =
        rawLine.sliced(first + separator.size(), second - first - separator.size())
            .trimmed();
    if (size.isEmpty()) return false;
    for (const char character : size) {
      if (character < '0' || character > '9') return false;
    }
  }
  const QByteArrayView path = rawLine.sliced(third + separator.size()).trimmed();
  return !path.isEmpty() && path != "." && path != "./";
}

std::optional<Change> parseRecord(const QString& rawLine, bool deleteEnabled,
                                  QString* error) {
  if (error != nullptr) error->clear();
  return parseRecordView(rawLine, deleteEnabled, nullptr, nullptr, error);
}

namespace {

// The listing regex used PCRE's default (ASCII) \s and \d classes.
bool isRegexSpace(QChar character) {
  const char16_t value = character.unicode();
  return value == u' ' || (value >= u'\t' && value <= u'\r');
}

bool isRegexDigit(QChar character) {
  return character.unicode() >= u'0' && character.unicode() <= u'9';
}

qsizetype skipSpaces(QStringView text, qsizetype at) {
  while (at < text.size() && isRegexSpace(text.at(at))) ++at;
  return at;
}

qsizetype skipNonSpaces(QStringView text, qsizetype at) {
  while (at < text.size() && !isRegexSpace(text.at(at))) ++at;
  return at;
}

bool allDigits(QStringView text) {
  for (const QChar character : text) {
    if (!isRegexDigit(character)) return false;
  }
  return true;
}

// "dddd/dd/dd" or "dd:dd:dd" style fixed patterns: digit groups of the
// given sizes joined by one separator.
bool matchesGroups(QStringView text, std::initializer_list<int> groups, QChar separator) {
  qsizetype at = 0;
  bool first = true;
  for (const int group : groups) {
    if (!first) {
      if (at >= text.size() || text.at(at) != separator) return false;
      ++at;
    }
    first = false;
    if (at + group > text.size() || !allDigits(text.mid(at, group))) return false;
    at += group;
  }
  return at == text.size();
}

}  // namespace

std::optional<ListingLine> parseListingLine(QStringView raw) {
  const QStringView line = raw.trimmed();
  ListingLine result;
  qsizetype at = 0;
  qsizetype end = skipNonSpaces(line, at);
  if (end == at) return std::nullopt;
  result.mode = line.mid(at, end - at);
  // Each field must be followed by at least one space.
  const auto nextField = [&](QStringView& field) {
    const qsizetype start = skipSpaces(line, end);
    if (start == end || start >= line.size()) return false;
    end = skipNonSpaces(line, start);
    field = line.mid(start, end - start);
    return true;
  };
  if (!nextField(result.size)) return std::nullopt;
  for (const QChar character : result.size) {
    if (!isRegexDigit(character) && character != QLatin1Char(',')) return std::nullopt;
  }
  if (!nextField(result.date) ||
      !matchesGroups(result.date, {4, 2, 2}, QLatin1Char('/'))) {
    return std::nullopt;
  }
  if (!nextField(result.time) ||
      !matchesGroups(result.time, {2, 2, 2}, QLatin1Char(':'))) {
    return std::nullopt;
  }
  const qsizetype nameStart = skipSpaces(line, end);
  if (nameStart == end || nameStart >= line.size()) return std::nullopt;
  result.name = line.mid(nameStart);
  return result;
}

QVector<Change> parseInventory(const QString& text) {
  QVector<Change> changes;
  const QStringView all(text);
  qsizetype start = 0;
  while (start <= all.size()) {
    qsizetype end = all.indexOf(u'\n', start);
    if (end < 0) end = all.size();
    const auto entry = parseListingLine(all.mid(start, end - start));
    start = end + 1;
    if (!entry.has_value()) continue;
    const QChar type = entry->mode.at(0);
    // rsync --list-only uses lowercase 'l' for symlinks and can also list
    // devices/specials. qpy accepts these; skipping them made their inventory
    // paths disappear from the unchanged comparison.
    if (type != QLatin1Char('-') && type != QLatin1Char('d') &&
        type != QLatin1Char('l') && type != QLatin1Char('D') &&
        type != QLatin1Char('L') && type != QLatin1Char('c') &&
        type != QLatin1Char('p') && type != QLatin1Char('s')) {
      continue;
    }
    QStringView path = entry->name.trimmed();
    if (path.isEmpty() || path == QLatin1String(".") || path == QLatin1String("./")) continue;
    while (path.endsWith(u'/')) path.chop(1);
    Change change;
    change.action = Action::NoChange;
    if (type == QLatin1Char('l') || type == QLatin1Char('L')) {
      change.kind = Kind::Symlink;
      const qsizetype marker = path.indexOf(QLatin1String(" -> "));
      if (marker >= 0) {
        change.linkTarget = path.mid(marker + 4).toString();
        path = path.left(marker);
      }
    } else if (type == QLatin1Char('d') || type == QLatin1Char('D')) {
      change.kind = Kind::Directory;
    } else {
      change.kind = Kind::File;
    }
    change.path = path.toString();
    change.itemizedCode = QStringLiteral("=");
    bool ok = false;
    const qlonglong size = entry->size.toString().remove(',').toLongLong(&ok);
    if (ok) change.size = size;
    change.modifiedTime.reserve(entry->date.size() + 1 + entry->time.size());
    change.modifiedTime.append(entry->date).append(QLatin1Char('-')).append(entry->time);
    changes.append(change);
  }
  return changes;
}

ParseResult parseOutput(const QString& text, bool deleteEnabled) {
  // Walk the lines as views; splitting into a QStringList first allocated
  // one string per line on top of the fields of every record. Rsync ends
  // records with newlines and progress updates with carriage returns, so
  // both end a line (as in qpy and the live record count).
  ParseResult result;
  result.changes.reserve(text.count(u'\n') + 1);
  Interner codes;
  Interner times;
  const QStringView all(text);
  const qsizetype size = all.size();
  qsizetype lineNumber = 0;
  QString error;
  // Newlines are found with QStringView::indexOf (vectorized); carriage
  // returns are rare (progress updates), so each line is only searched for
  // one when needed.
  const auto parseLine = [&](QStringView line) {
    ++lineNumber;
    auto change = parseRecordView(line, deleteEnabled, &codes, &times, &error);
    if (change.has_value()) {
      result.changes.append(std::move(*change));
      return true;
    }
    if (!error.isEmpty()) {
      // A broken record ends the parse: the result would be incomplete.
      result.error = QStringLiteral("line %1: %2").arg(lineNumber).arg(error);
      result.errorLine = line.trimmed().toString();
      return false;
    }
    const QStringView trimmed = line.trimmed();
    if (!trimmed.isEmpty() && !trimmed.contains(kSeparatorLatin1)) {
      result.diagnostics.append(trimmed.toString());
    }
    return true;
  };
  qsizetype start = 0;
  while (start <= size) {
    qsizetype end = all.indexOf(u'\n', start);
    if (end < 0) end = size;
    QStringView line = all.mid(start, end - start);
    bool ok = true;
    qsizetype carriage = line.indexOf(u'\r');
    while (ok && carriage >= 0) {
      ok = parseLine(line.first(carriage));
      line = line.sliced(carriage + 1);
      carriage = line.indexOf(u'\r');
    }
    if (!ok || !parseLine(line)) break;
    start = end + 1;
  }
  result.changes.squeeze();
  return result;
}

}  // namespace qt_rsync::core
