#pragma once

#include <QByteArrayView>
#include <QRegularExpression>
#include <QString>

#include <optional>
#include <QStringList>
#include <QVector>

#include "core/Change.h"

namespace qt_rsync::core {

struct ParseResult {
  QVector<Change> changes;
  QStringList diagnostics;
  // Set when a line with the field separator breaks the output contract
  // ("line N: reason"); the parse stops there and `changes` is incomplete.
  QString error;
  QString errorLine;
};

// Derives progress from rsync's to-chk/ir-chk counters. Rsync's own
// percentage counts transferred bytes and stays at zero while it only lists
// the trees, so the counter is a more useful progress signal.
struct SyncProgress {
  int filesCompleted = 0;
  int filesRemaining = 0;
  int filesTotal = 0;
  int percent = 0;
};

std::optional<SyncProgress> parseSyncProgress(const QString& line);
// Raw backup notices from --info=backup1: "backed up X to Y" and
// "[ (new) ] backup_dir is DIR". They belong to live/raw logs, not the
// journal summary.
bool isRsyncBackupLine(const QString& line);
bool isRsyncSummaryLine(const QString& line);

// Advisory lines from patched rsync with --info=copy1:
//   found tree basis: OLD => NEW (link|copy|delta|verify)
//   verified tree basis: OLD => NEW (link|copy)
// `verify` is provisional: the receiver later reports the final link/copy
// outcome with the second prefix. Neither is an itemized record; itemized
// changes remain authoritative.
struct TreeBasis {
  enum class Kind { Link, Copy, Delta, Verify };
  QString oldPath;
  QString newPath;
  Kind kind = Kind::Delta;
};
[[nodiscard]] std::optional<TreeBasis> parseTreeBasisLine(const QString& rawLine);

// A line that is not a record gives no value and no error; a malformed
// record gives no value and sets `error`.
std::optional<Change> parseRecord(const QString& line, bool deleteEnabled = true,
                                  QString* error = nullptr);
ParseResult parseOutput(const QString& text, bool deleteEnabled = true);
QString describeItemized(const QString& code);
// Cheap structural check used for live progress counting. Accepts exactly the
// lines parseRecord() would turn into a change, without building a Change.
bool looksLikeItemizedRecord(const QString& rawLine);
// The same check on raw output bytes, so a stream can be counted before it
// is decoded (the separator and itemized codes are ASCII).
bool looksLikeItemizedRecord(QByteArrayView rawLine);
QVector<Change> parseInventory(const QString& text);

// One line of `rsync --list-only`: "<mode> <size> <yyyy/mm/dd> <hh:mm:ss>
// <name>". The views point into the line. Accepts exactly what the
// listing regular expression accepted, without running it per line.
struct ListingLine {
  QStringView mode;
  QStringView size;  // digits and thousands separators
  QStringView date;
  QStringView time;
  QStringView name;  // the rest of the line
};
std::optional<ListingLine> parseListingLine(QStringView line);

}  // namespace qt_rsync::core
