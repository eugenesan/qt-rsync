// Lifted from qpy-rsync native-hybrid/model.hpp. Pure C++/Qt view layer.
#ifndef QT_RSYNC_DATASTORE_H
#define QT_RSYNC_DATASTORE_H

#include <QAbstractItemModel>
#include "core/Perf.h"
#include "core/Parser.h"
#include <QApplication>
#include <QColor>
#include <QFontMetrics>
#include <QIcon>
#include <QStyle>
#include <QVector>
#include <QWidget>
#include <QHelpEvent>
#include <QToolTip>

#include <cmath>

namespace qt_rsync::model {
inline const char* const kStaleHelpText =
    "A stale comparison is still browsable: you can move around the lists, "
    "open tools and add more filters. Decisions are disabled and "
    "synchronization is unavailable until you run Compare again.";

inline int tooltipWidth() {
  QWidget* window = QApplication::activeWindow();
  const int base = window != nullptr ? window->width() : 800;
  return qBound(240, base * 2 / 5, 1600);
}

inline QString wrapTooltipText(const QString& text, int maxLines = 2) {
  if (text.isEmpty()) return {};
  const QFontMetrics metrics(QApplication::font());
  const int width = tooltipWidth();
  QString remaining = text.trimmed();
  QStringList lines;
  while (!remaining.isEmpty() && lines.size() < maxLines) {
    int take = remaining.size();
    while (take > 0 &&
           metrics.horizontalAdvance(remaining.left(take)) > width) {
      --take;
    }
    if (take <= 0) take = 1;
    if (take < remaining.size()) {
      int best = take;
      for (int i = take; i > 0; --i) {
        const QChar c = remaining.at(i - 1);
        if (c.isSpace() || c == QLatin1Char('/') || c == QLatin1Char('\\')) {
          best = i;
          break;
        }
      }
      take = best;
    }
    lines.append(remaining.left(take).trimmed());
    remaining = remaining.mid(take).trimmed();
    if (lines.size() == maxLines && !remaining.isEmpty()) {
      lines.last() = metrics.elidedText(
          lines.last() + QLatin1Char(' ') + remaining, Qt::TextElideMode::ElideRight,
          width);
    }
  }
  return lines.join(QLatin1Char('\n'));
}

// Enforces the app-wide tooltip rule at display time for every plain-text
// tooltip: at most 40% of the app window's width, each paragraph spans at
// most two lines, further text is elided. Rich-text tooltips (they carry
// markup, e.g. the colored stats tooltip) are left to Qt's own wrapping.
class ToolTipWrapFilter : public QObject {
 public:
  using QObject::QObject;

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override {
    if (event->type() != QEvent::ToolTip) {
      return QObject::eventFilter(watched, event);
    }
    auto* widget = qobject_cast<QWidget*>(watched);
    if (widget == nullptr) return false;
    const QString text = widget->toolTip();
    if (text.isEmpty() || text.contains(QLatin1Char('<'))) return false;
    const auto* help = static_cast<QHelpEvent*>(event);
    QStringList wrappedLines;
    for (const QString& paragraph : text.split(QLatin1Char('\n'))) {
      if (paragraph.trimmed().isEmpty()) {
        wrappedLines.append(QString());
      } else {
        wrappedLines += wrapTooltipText(paragraph).split(QLatin1Char('\n'));
      }
    }
    QToolTip::showText(help->globalPos(), wrappedLines.join(QLatin1Char('\n')),
                       widget);
    return true;
  }
};

}  // namespace qt_rsync::model

#include "core/Change.h"
#include <QAbstractTableModel>
#include <QElapsedTimer>
#include <QVariant>
#include <QAbstractItemModel>

#include <algorithm>
#include <map>
#include <set>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <numeric>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace qt_rsync::model {


// Hash for path_to_id that accepts std::string_view lookups, so parent and
// ancestor lookups do not build a temporary std::string per row.
struct PathHash {
  using is_transparent = void;
  std::size_t operator()(std::string_view value) const noexcept {
    return std::hash<std::string_view>{}(value);
  }
};
using PathIndex = std::unordered_map<std::string, int, PathHash, std::equal_to<>>;

enum Action { Create = 0, Update = 1, Metadata = 2, Delete = 3, DestOnly = 4, NoChange = 5 };
enum Decision { Inherit = 0, Include = 1, Exclude = 2, DeleteRequest = 3 };

// Display settings for sizes (Settings → General). The binary/decimal
// choice applies everywhere, including journal/log text; the remaining
// options apply only to UI elements (qpy_format_size_ui). Journal and log
// lines keep the historical format (one decimal, a space, promotion only
// at the unit base) through qpy_format_size.
struct SizeFormatSettings {
  bool binary = false;   // KiB/MiB (1024) vs KB/MB (1000)
  int decimals = 2;      // decimal places in UI sizes
  int maxLength = 4;     // number length (digits incl. point) before
                         // cutting decimals / promoting the unit
  bool space = true;     // space between number and unit in UI sizes
  bool italicUnits = false;  // italic unit text in UI sizes
};

inline SizeFormatSettings& sizeFormatSettings() {
  static SizeFormatSettings settings;
  return settings;
}

namespace size_format_detail {
inline const char* const* units(bool binary) {
  static const char* const binaryUnits[] = {"B", "KiB", "MiB", "GiB", "TiB"};
  static const char* const decimalUnits[] = {"B", "KB", "MB", "GB", "TB"};
  return binary ? binaryUnits : decimalUnits;
}

struct FormattedSize {
  QString number;
  QString unit;
};

inline FormattedSize formatParts(long long bytes, bool binary, int decimals,
                                 int maxLength) {
  const char* const* unitNames = units(binary);
  const double base = binary ? 1024.0 : 1000.0;
  double value = static_cast<double>(qMax(0LL, bytes));
  int unit = 0;
  int places = decimals;
  // Standard promotion by the unit base first.
  while (unit < 4 && value >= base) {
    value /= base;
    ++unit;
  }
  for (;;) {
    if (unit == 0) {
      const QString text =
          QString::number(static_cast<long long>(value));
      if (text.size() <= maxLength || unit == 4) {
        return {text, QString::fromLatin1(unitNames[unit])};
      }
      value /= base;
      ++unit;
      places = decimals;
      continue;
    }
    const double scale = std::pow(10.0, places);
    const double rounded = std::round(value * scale) / scale;
    if (rounded >= base && unit < 4) {  // rounding overflowed the unit
      value /= base;
      ++unit;
      places = decimals;
      continue;
    }
    const QString text = QString::number(rounded, 'f', places);
    if (text.size() <= maxLength || unit == 4) {
      return {text, QString::fromLatin1(unitNames[unit])};
    }
    if (places > 0) {
      --places;  // cut decimals before jumping to the next unit
      continue;
    }
    value /= base;  // the whole part alone is too long: promote
    ++unit;
    places = decimals;
  }
}

inline QString format(long long bytes, bool binary, int decimals,
                      int maxLength, bool space) {
  const FormattedSize parts = formatParts(bytes, binary, decimals, maxLength);
  return parts.number + (space ? QStringLiteral(" ") : QString()) +
         parts.unit;
}
}  // namespace size_format_detail

// Splits a formatted size ("1.5 KiB", "240KB", "+1.3 MB") into its number
// part (sign, digits, point and any space) and trailing unit, for
// delegates that draw the unit in italic. False when there is no unit
// preceded by a digit.
inline bool splitSizeUnit(const QString& text, QString* numberPart,
                          QString* unitPart) {
  int start = text.size();
  while (start > 0 && text.at(start - 1).isLetter()) --start;
  if (start == text.size()) return false;
  bool hasDigit = false;
  for (int i = 0; i < start; ++i) {
    if (text.at(i).isDigit()) hasDigit = true;
  }
  if (!hasDigit) return false;
  *numberPart = text.left(start);
  *unitPart = text.mid(start);
  return true;
}

// Journal/log formatting: historical one-decimal form, but the
// binary/decimal unit choice applies here too.
inline QString qpy_format_size(long long bytes) {
  const bool binary = sizeFormatSettings().binary;
  const double base = binary ? 1024.0 : 1000.0;
  const char* const* unitNames = size_format_detail::units(binary);
  double value = static_cast<double>(bytes);
  for (int i = 0; i < 5; ++i) {
    if (value < base || i == 4) {
      if (i == 0) {
        return QString::number(static_cast<long long>(value)) +
               QStringLiteral(" ") + unitNames[i];
      }
      return QString::number(value, 'f', 1) + QStringLiteral(" ") +
             unitNames[i];
    }
    value /= base;
  }
  return {};
}

// Full UI formatting with the user's size settings.
inline QString qpy_format_size_ui(long long bytes) {
  const SizeFormatSettings& settings = sizeFormatSettings();
  return size_format_detail::format(bytes, settings.binary, settings.decimals,
                                    settings.maxLength, settings.space);
}

inline QString qpy_format_size_signed_ui(long long bytes) {
  if (bytes > 0) return QStringLiteral("+") + qpy_format_size_ui(bytes);
  if (bytes < 0) return QStringLiteral("-") + qpy_format_size_ui(-bytes);
  return qpy_format_size_ui(0);
}

// Rich-text variants for QLabel-style widgets: the unit is wrapped in
// <i> tags when the italic-units setting is on, plain otherwise.
inline QString qpy_format_size_ui_rich(long long bytes) {
  const SizeFormatSettings& settings = sizeFormatSettings();
  const size_format_detail::FormattedSize parts =
      size_format_detail::formatParts(bytes, settings.binary,
                                      settings.decimals, settings.maxLength);
  QString text = parts.number + (settings.space ? QStringLiteral(" ")
                                                : QString());
  return settings.italicUnits ? text + QLatin1String("<i>") + parts.unit +
                                     QLatin1String("</i>")
                              : text + parts.unit;
}

// Shell-pattern to regex body (unanchored: patterns match anywhere in
// the candidate, and '*' also crosses spaces and slashes). '*' is
// non-greedy, so a match ends at the first completion (searching for
// "basis:*conf" highlights up to the first "conf", not the last one on
// the line). An unclosed '[' is a literal. Dot does not match newlines,
// so log-line patterns stay within their line.
inline QString globPatternToRegexBody(const QString& pattern) {
  QString body;
  for (int i = 0; i < pattern.size(); ++i) {
    const QChar c = pattern.at(i);
    if (c == QLatin1Char('*')) {
      body += QStringLiteral(".*?");
    } else if (c == QLatin1Char('?')) {
      body += QLatin1Char('.');
    } else if (c == QLatin1Char('[')) {
      int j = i + 1;
      if (j < pattern.size() &&
          (pattern.at(j) == QLatin1Char('!') ||
           pattern.at(j) == QLatin1Char('^'))) {
        ++j;
      }
      if (j < pattern.size() && pattern.at(j) == QLatin1Char(']')) ++j;
      while (j < pattern.size() && pattern.at(j) != QLatin1Char(']')) ++j;
      if (j >= pattern.size()) {
        body += QStringLiteral("\\[");
      } else {
        QString charClass = pattern.mid(i + 1, j - i - 1);
        if (charClass.startsWith(QLatin1Char('!'))) {
          charClass = QLatin1Char('^') + charClass.mid(1);
        }
        body += QLatin1Char('[') + charClass + QLatin1Char(']');
        i = j;
      }
    } else {
      body += QRegularExpression::escape(QString(c));
    }
  }
  return body;
}

inline QString qpy_format_size_signed_ui_rich(long long bytes) {
  if (bytes > 0) {
    return QStringLiteral("+") + qpy_format_size_ui_rich(bytes);
  }
  if (bytes < 0) {
    return QStringLiteral("-") + qpy_format_size_ui_rich(-bytes);
  }
  return qpy_format_size_ui_rich(0);
}

struct DataStore {
  std::vector<std::string> paths;
  std::vector<int> actions;
  std::vector<int> kinds;
  std::vector<long long> sizes;
  std::vector<std::string> times;
  std::vector<std::string> codes;
  std::vector<int> decisions;
  // Volatile view state owned by native.
  std::vector<int> parents;
  std::vector<int> is_dir;
  // Synthesized parent folders are navigation rows, not comparison items.
  // They must not be counted in the Items column or the overview totals.
  std::vector<char> synthetic;
  std::vector<int> depth;
  std::vector<std::string> names;
  std::vector<std::string> folded_names;
  mutable std::vector<std::string> folded_paths;
  mutable bool folded_paths_ready_ = false;
  std::vector<char> collapsed;
  PathIndex path_to_id;
  int action_mask = 0;  // 0 means "all actions"
  std::string pattern;
  bool pattern_glob = false;
  bool dirs_only = false;
  bool include_contents = false;
  int sort_column = 0;
  bool sort_desc = false;
  // Stable decision key: row positions are volatile after sort/filter.
  std::vector<std::pair<int, int>> decision_log;
  std::vector<int> visible;
  // Rows that pass the view filters, whether or not a collapsed folder hides
  // them: what the overview's Visual mode counts.
  std::vector<char> shown;
  std::vector<int> row_of_id;
  bool show_excluded = false;
  bool show_unchanged = false;
  bool filter_directories = false;
  // Decisions that need review after a re-compare (core::Decisions
  // conflicts), per id. Tinted when conflicts_visible; conflicts_only keeps
  // just those rows and the folders above them.
  std::vector<char> conflict;
  bool conflicts_visible = false;
  bool conflicts_only = false;
  bool stale = false;
  int modified_decisions = 0;
  std::vector<char> faded;
  // Folder aggregates and per-visible-row striping owned by native.
  std::vector<long long> dir_items;
  std::vector<long long> dir_size;
  std::vector<char> stripe;
  mutable std::vector<int> cached_tree_order_;
  mutable bool tree_order_dirty_ = true;
  mutable bool tree_order_is_preorder_ = false;
  mutable std::vector<std::vector<int>> cached_children_;
  mutable bool children_dirty_ = true;
  std::string root_source = "Source";
  std::string root_dest = "Destination";
  std::vector<QString> action_colours;
  // Destination-side content, filled in by the async destination listing.
  std::unordered_map<std::string, std::pair<long long, std::string>> dest_metadata;
  std::vector<long long> dest_sizes;
  std::vector<std::string> dest_times;
  std::vector<long long> dest_items;
  std::vector<char> dir_has_children;
  // Folders with a changed row (any action but NoChange) somewhere below.
  std::vector<char> changed_below;
  std::unordered_map<std::string, QIcon> file_icons;
  // Bumped whenever rows are added, removed or reordered by id, so views
  // that cache per-id structure (the overview) know when to rebuild.
  std::uint64_t structure_generation = 0;
  QIcon folder_icon;
  QIcon root_icon;
  static const char* root_path() {
    static const char* value = "\x01__qpy_root__";
    return value;
  }

  void generate(int count) {
    ++structure_generation;
    paths.clear();
    actions.clear();
    kinds.clear();
    sizes.clear();
    decisions.clear();
    decision_log.clear();
    paths.reserve(count);
    actions.reserve(count);
    kinds.reserve(count);
    sizes.reserve(count);
    decisions.reserve(count);
    for (int i = 0; i < count; ++i) {
      std::string path = "d" + std::to_string(i % 30000) +
                         "/f" + std::to_string(i) + ".txt";
      paths.push_back(std::move(path));
      actions.push_back(i % 17 == 0 ? Delete : (i % 5 == 0 ? Update : Create));
      kinds.push_back(i % 97 == 0 ? 1 : 0);  // 1 = directory
      sizes.push_back((i * 37) % 100000);
      decisions.push_back(Inherit);
    }
    synthetic.assign(count, 0);
    visible.resize(count);
    std::iota(visible.begin(), visible.end(), 0);
  }

  void derive_structure(int start, int end) {
    for (int i = start; i < end; ++i) {
      const std::string& path = paths[i];
      std::size_t slash = path.rfind('/');
      parents[i] = -1;
      if (slash != std::string::npos) {
        auto parent_it = path_to_id.find(std::string_view(path).substr(0, slash));
        if (parent_it != path_to_id.end()) parents[i] = parent_it->second;
      }
      is_dir[i] = (i < static_cast<int>(kinds.size()) && kinds[i] == 1) ? 1 : 0;
      depth[i] = parents[i] >= 0 ? depth[parents[i]] + 1 : 0;
    }
  }

  void derive_text(int start, int end) {
    for (int i = start; i < end; ++i) {
      const std::string& path = paths[i];
      std::size_t slash = path.rfind('/');
      std::string name = slash == std::string::npos
                             ? path
                             : path.substr(slash + 1);
      names[i] = name;
      folded_names[i].resize(name.size());
      for (std::size_t j = 0; j < name.size(); ++j) {
        folded_names[i][j] = static_cast<char>(
            std::tolower(static_cast<unsigned char>(name[j])));
      }
    }
  }

  void derive_range(int start, int end) {
    derive_structure(start, end);
    derive_text(start, end);
  }

  // Takes the columns by value: callers that pass temporaries (loadChanges)
  // move half a million strings in instead of copying them.
  void load_direct(std::vector<std::string> paths_,
                   std::vector<int> actions_,
                   std::vector<int> kinds_,
                   std::vector<long long> sizes_,
                   std::vector<int> decisions_,
                   std::vector<std::string> times_,
                   std::vector<std::string> codes_ = {}) {
    ++structure_generation;
    paths = std::move(paths_);
    actions = std::move(actions_);
    kinds = std::move(kinds_);
    sizes = std::move(sizes_);
    times = std::move(times_);
    codes = std::move(codes_);
    decisions = std::move(decisions_);
    const int count = static_cast<int>(paths.size());
    parents.resize(count);
    is_dir.resize(count);
    synthetic.assign(count, 0);
    depth.resize(count);
    names.resize(count);
    folded_names.resize(count);
    folded_paths.resize(count);
    path_to_id.clear();
    path_to_id.reserve(static_cast<std::size_t>(count) + count / 8);
    for (int i = 0; i < count; ++i) path_to_id[paths[i]] = i;
    derive_range(0, count);
    decision_log.clear();
    tree_order_dirty_ = true;
    folded_paths_ready_ = false;
    children_dirty_ = true;
    collapsed.assign(paths.size(), 0);
    action_mask = 0;
    pattern.clear();
    sort_column = 0;
    sort_desc = false;
    visible.resize(paths.size());
    std::iota(visible.begin(), visible.end(), 0);
  }

  // Append extra records (typically unchanged items) without re-deriving the
  // rows that were already loaded.
  void append_direct(const std::vector<std::string>& paths_,
                     const std::vector<int>& actions_,
                     const std::vector<int>& kinds_,
                     const std::vector<long long>& sizes_,
                     const std::vector<int>& decisions_,
                     const std::vector<std::string>& times_) {
    ++structure_generation;
    const int start = static_cast<int>(paths.size());
    const int added = static_cast<int>(paths_.size());
    paths.insert(paths.end(), paths_.begin(), paths_.end());
    actions.insert(actions.end(), actions_.begin(), actions_.end());
    kinds.insert(kinds.end(), kinds_.begin(), kinds_.end());
    sizes.insert(sizes.end(), sizes_.begin(), sizes_.end());
    times.insert(times.end(), times_.begin(), times_.end());
    decisions.insert(decisions.end(), decisions_.begin(), decisions_.end());
    const int count = static_cast<int>(paths.size());
    parents.resize(count);
    is_dir.resize(count);
    synthetic.resize(count, 0);
    depth.resize(count);
    names.resize(count);
    folded_names.resize(count);
    folded_paths.resize(count);
    for (int i = start; i < count; ++i) path_to_id[paths[i]] = i;
    derive_range(start, count);
    tree_order_dirty_ = true;
    folded_paths_ready_ = false;
    children_dirty_ = true;
    collapsed.resize(count, 0);
    visible.resize(count);
    std::iota(visible.begin(), visible.end(), 0);
  }

  // Drop trailing records when unchanged items are removed.
  void truncate(int count) {
    if (count < 0 || count >= static_cast<int>(paths.size())) return;
    ++structure_generation;
    paths.resize(count);
    actions.resize(count);
    kinds.resize(count);
    sizes.resize(count);
    times.resize(count);
    decisions.resize(count);
    parents.resize(count);
    is_dir.resize(count);
    synthetic.resize(count);
    depth.resize(count);
    names.resize(count);
    folded_names.resize(count);
    folded_paths.resize(count);
    collapsed.resize(count);
    // Erase only the removed tail; the prefix keeps its id mapping.
    for (auto it = path_to_id.begin(); it != path_to_id.end();) {
      if (it->second >= count) it = path_to_id.erase(it);
      else ++it;
    }
    decision_log.clear();
    tree_order_dirty_ = true;
    folded_paths_ready_ = false;
    children_dirty_ = true;
    visible.resize(count);
    std::iota(visible.begin(), visible.end(), 0);
  }

  // Synthesize one row per parent directory plus a virtual root row, then
  // lay the rows out in tree order (folder, its files, then its subfolders).
  void add_directories() {
    ++structure_generation;
    synthetic.resize(paths.size(), 0);
    // Collect the missing ancestor folders. rsync reports most folders
    // itself, so the walk up from a path stops at the first ancestor that
    // is already a row or already collected; inserting every ancestor of
    // every path into an ordered set cost several string copies per row.
    std::vector<std::string> dirs;
    {
      core::ScopedPerf collectPerf("addDirs.collect");
      std::unordered_set<std::string_view, PathHash, std::equal_to<>> seen;
      for (const std::string& path : paths) {
        if (path == root_path()) continue;
        std::string_view parent(path);
        std::size_t slash = parent.rfind('/');
        while (slash != std::string_view::npos && slash > 0) {
          parent = parent.substr(0, slash);
          if (path_to_id.find(parent) != path_to_id.end()) break;
          if (!seen.insert(parent).second) break;
          dirs.emplace_back(parent);
          slash = parent.rfind('/');
        }
      }
      // Same id order as before: synthesized folders in path order.
      std::sort(dirs.begin(), dirs.end());
    }
    const int start = static_cast<int>(paths.size());
    for (const std::string& dir : dirs) {
      int id = static_cast<int>(paths.size());
      paths.push_back(dir);
      actions.push_back(NoChange);
      kinds.push_back(1);
      sizes.push_back(0);
      times.push_back("");
      decisions.push_back(Inherit);
      synthetic.push_back(1);
      path_to_id[dir] = id;
    }
    core::ScopedPerf appendPerf("addDirs.append");
    int root = -1;
    auto root_it = path_to_id.find(root_path());
    if (root_it == path_to_id.end()) {
      root = static_cast<int>(paths.size());
      paths.push_back(root_path());
      actions.push_back(NoChange);
      kinds.push_back(1);
      sizes.push_back(0);
      times.push_back("");
      decisions.push_back(Inherit);
      synthetic.push_back(1);
      path_to_id[root_path()] = root;
    } else {
      root = root_it->second;
    }
    const int count = static_cast<int>(paths.size());
    parents.resize(count);
    is_dir.resize(count);
    depth.resize(count);
    names.resize(count);
    folded_names.resize(count);
    folded_paths.resize(count);
    collapsed.resize(count, 0);
    // Re-derive the structure now that the synthesized folders are in the
    // map; the display text of the existing rows is already cached.
    {
      core::ScopedPerf perf("addDirs.deriveStructure");
      derive_structure(0, count);
    }
    {
      core::ScopedPerf perf("addDirs.deriveText");
      derive_text(start, count);
    }
    // Top-level rows hang off the virtual root.
    for (int i = 0; i < count; ++i) {
      if (i == root) continue;
      if (parents[i] < 0) parents[i] = root;
    }
    parents[root] = -1;
    is_dir[root] = 1;
    for (int i = 0; i < count; ++i) {
      int d = 0;
      int parent = parents[i];
      while (parent >= 0 && d < 64) {
        ++d;
        parent = parent < static_cast<int>(parents.size()) ? parents[parent] : -1;
      }
      depth[i] = d;
    }
    depth[root] = 0;
    names[root] = root_source;
    folded_names[root] = root_source;
    dir_has_children.assign(count, 0);
    for (int i = 0; i < count; ++i) {
      const int parent = i < static_cast<int>(parents.size()) ? parents[i] : -1;
      if (parent >= 0 && parent < count && parent != root) {
        dir_has_children[parent] = 1;
      }
    }
    changed_below.assign(count, 0);
    for (int i = 0; i < count; ++i) {
      if (i >= static_cast<int>(actions.size()) || actions[i] == NoChange) continue;
      int parent = i < static_cast<int>(parents.size()) ? parents[i] : -1;
      while (parent >= 0 && parent < count && !changed_below[parent]) {
        changed_below[parent] = 1;
        parent = parent < static_cast<int>(parents.size()) ? parents[parent] : -1;
      }
    }
    tree_order_dirty_ = true;
    folded_paths_ready_ = false;
    children_dirty_ = true;
    {
      core::ScopedPerf perf("addDirs.treeOrder");
      visible = tree_order();
    }
    row_of_id.assign(count, -1);
    for (int row = 0; row < static_cast<int>(visible.size()); ++row) {
      row_of_id[visible[row]] = row;
    }
    faded.assign(count, 0);
    compute_aggregates();
    compute_stripes();
  }

  // Whether the user can include or exclude a row. Unchanged files (most of
  // them added by an inventory) have nothing to synchronize, so excluding
  // one only confused the plan and the counts; Delete on Destination still
  // applies to them. An unchanged folder is decidable only while it holds a
  // changed row somewhere below, so it can be excluded as a whole. The
  // compared folder is the container, never a decidable row.
  bool decidable(int id) const {
    if (id < 0 || id >= static_cast<int>(paths.size())) return false;
    if (paths[id] == root_path()) return false;
    const int action = id < static_cast<int>(actions.size()) ? actions[id] : NoChange;
    if (action != NoChange) return true;
    const bool directory = id < static_cast<int>(is_dir.size()) && is_dir[id] != 0;
    return directory && id < static_cast<int>(changed_below.size()) &&
           changed_below[id] != 0;
  }

  // A row is an item of its parent folder when it survives the filters.
  // Reported directories count as items; synthesized navigation folders and
  // unchanged folders that are only shown on request do not.
  bool counts_as_item(int i) const {
    if (i < 0 || i >= static_cast<int>(paths.size())) return false;
    const bool directory =
        i < static_cast<int>(is_dir.size()) && is_dir[i] != 0;
    if (directory) {
      // A directory is an item only when it is a real reported folder and is
      // visible. Synthetic navigation folders never count; a filtered-out
      // directory stays visible only as an ancestor and is not counted when
      // the directory filter fades it.
      if (i < static_cast<int>(synthetic.size()) && synthetic[i]) return false;
      if (i >= static_cast<int>(row_of_id.size()) || row_of_id[i] < 0) {
        return false;
      }
      if (i < static_cast<int>(faded.size()) && faded[i]) return false;
    }
    if (i < static_cast<int>(decisions.size()) &&
        decisions[i] == Exclude) {
      return false;
    }
    if (directory) return true;
    return matches(i);
  }

  void compute_destination_counts() {
    dest_items.assign(paths.size(), 0);
    const std::vector<int>& order = tree_order();
    if (tree_order_is_preorder_) {
      // Children before parents: each row hands its subtree total to its
      // parent. Same counts as adding every item to each ancestor.
      for (auto it = order.rbegin(); it != order.rend(); ++it) {
        const int i = *it;
        const int parent = parents[i];
        if (parent < 0) continue;
        long long own = 0;
        if (counts_as_item(i)) {
          const int action = i < static_cast<int>(actions.size()) ? actions[i] : NoChange;
          own = action == Create ? 0 : 1;
        }
        dest_items[parent] += dest_items[i] + own;
      }
      return;
    }
    for (int i = 0; i < static_cast<int>(paths.size()); ++i) {
      if (!counts_as_item(i)) continue;
      const int action = i < static_cast<int>(actions.size()) ? actions[i] : NoChange;
      if (action == Create) continue;
      int parent = parents[i];
      while (parent >= 0) {
        dest_items[parent] += 1;
        parent = parents[parent];
      }
    }
  }

  // Takes the listing by value so a caller handing over a temporary moves
  // it in instead of copying every key and date.
  void apply_destination_metadata(
      std::unordered_map<std::string, std::pair<long long, std::string>> metadata,
      bool merge) {
    if (!merge) {
      dest_metadata = std::move(metadata);
    } else {
      for (auto& entry : metadata) dest_metadata[entry.first] = std::move(entry.second);
    }
    dest_sizes.assign(paths.size(), 0);
    dest_times.assign(paths.size(), "");
    dest_items.assign(paths.size(), 0);
    for (int i = 0; i < static_cast<int>(paths.size()); ++i) {
      auto it = dest_metadata.find(paths[i]);
      if (it != dest_metadata.end()) {
        // A folder's listing size (often 4096) is filesystem metadata, not
        // content; source folder totals exclude it too. The children roll
        // up below to give the folder's destination total.
        const bool directory = i < static_cast<int>(is_dir.size()) && is_dir[i];
        dest_sizes[i] = directory ? 0 : it->second.first;
        dest_times[i] = it->second.second;
      }
    }
    // Roll the per-file values up through the parent chain. The old
    // per-directory scan of every path was O(dirs * paths) and froze the UI
    // on trees with tens of thousands of folders.
    for (int i = 0; i < static_cast<int>(paths.size()); ++i) {
      if (i < static_cast<int>(is_dir.size()) && is_dir[i]) continue;
      const int action = i < static_cast<int>(actions.size()) ? actions[i] : NoChange;
      if (action == Create) continue;
      if (i < static_cast<int>(decisions.size()) && decisions[i] == Exclude) continue;
      int parent = i < static_cast<int>(parents.size()) ? parents[i] : -1;
      while (parent >= 0) {
        dest_sizes[parent] += dest_sizes[i];
        dest_items[parent] += 1;
        parent = parent < static_cast<int>(parents.size()) ? parents[parent] : -1;
      }
    }
    compute_destination_counts();
  }

  void compute_aggregates() {
    // Count only the rows that pass the current filters and are not excluded.
    // A reported directory is an item of its parent folder; synthesized
    // navigation folders are not counted at all. Folded subtrees still keep
    // their aggregate counts.
    dir_items.assign(paths.size(), 0);
    dir_size.assign(paths.size(), 0);
    const std::vector<int>& order = tree_order();
    if (tree_order_is_preorder_) {
      // Children before parents: each row hands its subtree totals to its
      // parent. Same totals as adding every item to each ancestor.
      for (auto it = order.rbegin(); it != order.rend(); ++it) {
        const int i = *it;
        const int parent = parents[i];
        if (parent < 0) continue;
        long long own_items = 0;
        long long own_size = 0;
        if (counts_as_item(i)) {
          own_items = 1;
          const bool dir_row = i < static_cast<int>(is_dir.size()) && is_dir[i];
          own_size = dir_row ? 0 : (i < static_cast<int>(sizes.size()) ? sizes[i] : 0);
        }
        dir_items[parent] += dir_items[i] + own_items;
        dir_size[parent] += dir_size[i] + own_size;
      }
      return;
    }
    for (int i = 0; i < static_cast<int>(paths.size()); ++i) {
      if (!counts_as_item(i)) continue;
      const bool dir_row = i < static_cast<int>(is_dir.size()) && is_dir[i];
      const long long size =
          dir_row ? 0 : (i < static_cast<int>(sizes.size()) ? sizes[i] : 0);
      int parent = parents[i];
      while (parent >= 0) {
        dir_items[parent] += 1;
        dir_size[parent] += size;
        parent = parents[parent];
      }
    }
  }

  void compute_stripes() {
    // The Python model stripes every visible row by its position, folders
    // included; do the same here instead of resetting the count per folder.
    stripe.assign(visible.size(), 0);
    for (int row = 0; row < static_cast<int>(visible.size()); ++row) {
      stripe[row] = static_cast<char>(row % 2);
    }
  }

  const std::vector<std::vector<int>>& children() const {
    if (children_dirty_ || cached_children_.size() != paths.size()) {
      cached_children_.assign(paths.size(), {});
      for (int i = 0; i < static_cast<int>(paths.size()); ++i) {
        const int parent = i < static_cast<int>(parents.size()) ? parents[i] : -1;
        if (parent >= 0 && parent < static_cast<int>(cached_children_.size())) {
          cached_children_[parent].push_back(i);
        }
      }
      children_dirty_ = false;
    }
    return cached_children_;
  }

  void invalidate_tree_order() {
    tree_order_dirty_ = true;
    folded_paths_ready_ = false;
    children_dirty_ = true;
    children_dirty_ = true;
  }

  void set_collapsed(int path_id, bool value) {
    if (path_id >= 0 && path_id < static_cast<int>(collapsed.size())) {
      collapsed[path_id] = value ? 1 : 0;
    }
  }

  bool is_collapsed(int id) const {
    return id >= 0 && id < static_cast<int>(collapsed.size()) && collapsed[id] != 0;
  }

  bool action_allowed(int id) const {
    if (action_mask == 0) return true;
    if (action_mask == -2) {
      // No action selected: only excluded items survive, and only while the
      // Show excluded toggle is on.
      return show_excluded && id >= 0 &&
             id < static_cast<int>(decisions.size()) &&
             decisions[id] == Exclude;
    }
    if (id < 0 || id >= static_cast<int>(actions.size())) return true;
    const int bit = actions[id];
    return bit >= 0 && bit < 32 && (action_mask & (1 << bit)) != 0;
  }

  // Whether an item exists on the source (0) or destination (2) side.
  bool present_on_pane(int id, int pane) const {
    const int action = id >= 0 && id < static_cast<int>(actions.size())
                           ? actions[id] : NoChange;
    if (pane == 0) return action != DestOnly && action != Delete;
    if (pane == 2) return action != Create;
    return true;
  }

  void ensure_folded_paths() const {
    if (folded_paths_ready_) return;
    for (std::size_t i = 0; i < paths.size(); ++i) {
      folded_paths[i].resize(paths[i].size());
      for (std::size_t j = 0; j < paths[i].size(); ++j) {
        folded_paths[i][j] = static_cast<char>(
            std::tolower(static_cast<unsigned char>(paths[i][j])));
      }
    }
    auto root = path_to_id.find(root_path());
    if (root != path_to_id.end() && root->second < folded_paths.size()) {
      folded_paths[root->second] = root_source;
    }
    folded_paths_ready_ = true;
  }

  bool matches(int id) const {
    // NoChange files are inventory-only and stay hidden until the user turns
    // on the Unchanged toggle. Directories remain as navigation rows.
    if (!show_unchanged && id >= 0 && id < static_cast<int>(actions.size()) &&
        actions[id] == NoChange &&
        (id >= static_cast<int>(is_dir.size()) || !is_dir[id])) {
      return false;
    }
    if (action_mask == -1) {
      // "Only excluded" mode: only excluded items pass; their ancestor
      // folders are added by rebuild_visible().
      return show_excluded && id < static_cast<int>(decisions.size()) &&
             decisions[id] == Exclude;
    }
    if (action_mask != 0 && id < static_cast<int>(actions.size())) {
      // Directories are filtered too. Those whose own action is filtered out
      // still stay as ancestors of visible rows through keep_ancestor(); an
      // unrelated directory is not kept just because it is a directory.
      if (!action_allowed(id)) return false;
    }
    if (dirs_only && (id >= static_cast<int>(is_dir.size()) || !is_dir[id])) {
      return false;
    }
    if (!pattern.empty() && id < static_cast<int>(folded_paths.size())) {
      const bool by_path = pattern.find('/') != std::string::npos;
      if (by_path) ensure_folded_paths();
      const std::string& candidate = by_path ? folded_paths[id] : folded_names[id];
      if (dirs_only && !pattern_glob) {
        const std::string& exact = by_path ? folded_paths[id] : folded_names[id];
        if (exact != pattern) return false;
        return true;
      }
      if (pattern_glob) {
        // Minimal glob: '*' and '?' over the folded candidate.
        const std::string& p = pattern;
        std::size_t ti = 0, pi = 0, star = std::string::npos, mark = 0;
        while (ti < candidate.size()) {
          if (pi < p.size() && (p[pi] == '?' || p[pi] == candidate[ti])) {
            ++pi; ++ti; continue;
          }
          if (pi < p.size() && p[pi] == '*') { star = pi++; mark = ti; continue; }
          if (star != std::string::npos) { pi = star + 1; ti = ++mark; continue; }
          return false;
        }
        while (pi < p.size() && p[pi] == '*') ++pi;
        if (pi != p.size()) return false;
      } else if (candidate.find(pattern) == std::string::npos) {
        return false;
      }
    }
    return true;
  }

  bool folded_out(int id) const {
    int parent = id < static_cast<int>(parents.size()) ? parents[id] : -1;
    while (parent >= 0) {
      if (parent < static_cast<int>(collapsed.size()) && collapsed[parent]) {
        return true;
      }
      parent = parent < static_cast<int>(parents.size()) ? parents[parent] : -1;
    }
    return false;
  }

  const std::vector<int>& tree_order() const {
    if (!tree_order_dirty_ && cached_tree_order_.size() == paths.size()) {
      return cached_tree_order_;
    }
    std::vector<std::vector<int>> children(paths.size());
    for (int i = 0; i < static_cast<int>(paths.size()); ++i) {
      int parent = i < static_cast<int>(parents.size()) ? parents[i] : -1;
      if (parent >= 0 && parent < static_cast<int>(children.size())) {
        children[parent].push_back(i);
      }
    }
    int root = -1;
    auto it = path_to_id.find(root_path());
    if (it != path_to_id.end()) root = it->second;
    auto name_less = [&](int a, int b) {
      const std::string& left = a < static_cast<int>(folded_names.size())
                                    ? folded_names[a] : paths[a];
      const std::string& right = b < static_cast<int>(folded_names.size())
                                     ? folded_names[b] : paths[b];
      return sort_desc ? right < left : left < right;
    };
    std::vector<int> order;
    std::function<void(int)> walk = [&](int id) {
      // The Python flat list shows a folder, then that folder's files, then
      // its child folders. Keep the same layout, sorting siblings by name.
      std::vector<int> files = children[id];
      files.erase(
          std::remove_if(files.begin(), files.end(),
                         [&](int child) {
                           return child < static_cast<int>(is_dir.size()) &&
                                  is_dir[child];
                         }),
          files.end());
      std::vector<int> dirs = children[id];
      dirs.erase(
          std::remove_if(dirs.begin(), dirs.end(),
                         [&](int child) {
                           return !(child < static_cast<int>(is_dir.size()) &&
                                    is_dir[child]);
                         }),
          dirs.end());
      std::stable_sort(files.begin(), files.end(), name_less);
      std::stable_sort(dirs.begin(), dirs.end(), name_less);
      order.insert(order.end(), files.begin(), files.end());
      for (int dir : dirs) {
        order.push_back(dir);
        walk(dir);
      }
    };
    if (root >= 0) {
      order.push_back(root);
      walk(root);
    }
    if (order.size() != paths.size()) {
      std::vector<char> seen(paths.size(), 0);
      for (int id : order) seen[id] = 1;
      for (int i = 0; i < static_cast<int>(paths.size()); ++i) {
        if (!seen[i]) order.push_back(i);
      }
    }
    cached_tree_order_ = std::move(order);
    tree_order_dirty_ = false;
    // Every row follows its parent in a proper pre-order, which lets the
    // aggregate and fold passes run once over the order instead of walking
    // each row's ancestor chain.
    tree_order_is_preorder_ = true;
    std::vector<int> position(paths.size(), -1);
    for (std::size_t k = 0; k < cached_tree_order_.size(); ++k) {
      position[cached_tree_order_[k]] = static_cast<int>(k);
    }
    for (int i = 0; i < static_cast<int>(paths.size()); ++i) {
      const int parent = i < static_cast<int>(parents.size()) ? parents[i] : -1;
      if (parent >= 0 && (parent >= static_cast<int>(paths.size()) ||
                          position[parent] >= position[i])) {
        tree_order_is_preorder_ = false;
        break;
      }
    }
    return cached_tree_order_;
  }

  // The overview's Sync mode: 1 when the plan synchronizes the item, 2 when
  // it is a change the plan leaves out (excluded, or a destination-only item
  // that is kept), 0 when it is no item or nothing to synchronize. Mirrors
  // core::buildExecutionPlan's included rule; Sync lists class 1.
  int sync_class(int i) const {
    if (i < 0 || i >= static_cast<int>(paths.size())) return 0;
    if (paths[i] == root_path() || paths[i].empty()) return 0;
    if (i < static_cast<int>(is_dir.size()) && is_dir[i] &&
        i < static_cast<int>(synthetic.size()) && synthetic[i]) {
      return 0;
    }
    const int decision = i < static_cast<int>(decisions.size()) ? decisions[i] : Inherit;
    const int action = i < static_cast<int>(actions.size()) ? actions[i] : NoChange;
    if (decision == DeleteRequest) return 1;
    if (action == NoChange) return 0;
    if (decision == Exclude) return 2;
    if (decision == Include) return 1;
    return action == DestOnly ? 2 : 1;
  }

  // The source size, or for a deletion (which has none) what the
  // destination listing reported, so excluded and deleted weight shows.
  long long object_size(int i) const {
    long long size = i < static_cast<int>(sizes.size()) ? sizes[i] : 0;
    if (size == 0 && i < static_cast<int>(actions.size()) &&
        (actions[i] == Delete || actions[i] == DestOnly) &&
        i < static_cast<int>(dest_sizes.size())) {
      size = dest_sizes[i];
    }
    return size;
  }

  void rebuild_visible() {
    visible.clear();
    shown.assign(paths.size(), 0);
    row_of_id.assign(paths.size(), -1);
    faded.assign(paths.size(), 0);
    const std::vector<int>& order = tree_order();
    std::vector<char> matched(paths.size(), 0);
    // Rows below a collapsed folder, computed once in tree order instead of
    // walking each row's ancestors.
    std::vector<char> folded;
    const bool any_collapsed =
        std::find(collapsed.begin(), collapsed.end(), 1) != collapsed.end();
    if (any_collapsed && tree_order_is_preorder_) {
      folded.assign(paths.size(), 0);
      for (int i : order) {
        const int parent = parents[i];
        if (parent >= 0) {
          folded[i] = static_cast<char>(folded[parent] || collapsed[parent]);
        }
      }
    }
    const auto is_folded = [&](int i) {
      if (!any_collapsed) return false;
      if (!folded.empty()) return folded[i] != 0;
      return folded_out(i);
    };

    // Keep the ancestor directories of every row that passes the action
    // filters, even when the directory's own action is filtered out. This is
    // what makes a single visible file stay reachable in the tree.
    std::vector<char> keep_ancestor(paths.size(), 0);
    for (int i = 0; i < static_cast<int>(paths.size()); ++i) {
      // A row the walk below hides (an excluded one while Show excluded is
      // off) keeps no ancestor: a folder whose only changes are excluded
      // stayed listed as an empty "unchanged" row, typically after a sync
      // left only the excluded items different.
      if (!show_excluded && i < static_cast<int>(decisions.size()) &&
          decisions[i] == Exclude) {
        continue;
      }
      if (!matches(i)) continue;
      if (!dirs_only && !show_unchanged && i < static_cast<int>(is_dir.size()) &&
          is_dir[i] && i < static_cast<int>(actions.size()) &&
          actions[i] == NoChange) {
        continue;
      }
      int parent = i < static_cast<int>(parents.size()) ? parents[i] : -1;
      while (parent >= 0) {
        if (keep_ancestor[parent]) break;
        keep_ancestor[parent] = 1;
        parent = parent < static_cast<int>(parents.size()) ? parents[parent] : -1;
      }
    }

    // include_contents: a matched directory also matches its ancestors.
    if (include_contents) {
      for (int i = 0; i < static_cast<int>(paths.size()); ++i) {
        if (is_dir[i] && matches(i)) matched[i] = 1;
      }
      // Ancestors of a matched directory also match, so their children are
      // included when the pattern names a parent folder.
      for (int i = 0; i < static_cast<int>(paths.size()); ++i) {
        if (!matched[i]) continue;
        int parent = parents[i];
        while (parent >= 0) {
          matched[parent] = 1;
          parent = parents[parent];
        }
      }
    }
    int root_id = -1;
    auto root_it = path_to_id.find(root_path());
    if (root_it != path_to_id.end()) root_id = root_it->second;

    std::vector<char> conflict_keep;
    if (conflicts_only) {
      conflict_keep.assign(paths.size(), 0);
      for (int i = 0; i < static_cast<int>(conflict.size()) &&
                      i < static_cast<int>(paths.size());
           ++i) {
        if (!conflict[i]) continue;
        conflict_keep[i] = 1;
        int parent = parents[i];
        while (parent >= 0 && !conflict_keep[parent]) {
          conflict_keep[parent] = 1;
          parent = parents[parent];
        }
      }
    }
    const auto conflict_hidden = [&](int i) {
      return conflicts_only && !conflict_keep[i];
    };

    // Only-excluded fast path: keep excluded rows and their ancestors.
    if (action_mask == -1 && show_excluded) {
      std::vector<char> keep(paths.size(), 0);
      for (int i = 0; i < static_cast<int>(paths.size()); ++i) {
        if (i >= static_cast<int>(decisions.size()) || decisions[i] != Exclude) continue;
        keep[i] = 1;
        int parent = i < static_cast<int>(parents.size()) ? parents[i] : -1;
        while (parent >= 0) {
          keep[parent] = 1;
          parent = parent < static_cast<int>(parents.size()) ? parents[parent] : -1;
        }
      }
      for (int i : order) {
        if (i != root_id && (!keep[i] || conflict_hidden(i))) continue;
        shown[i] = 1;
        if (is_folded(i)) continue;
        visible.push_back(i);
      }
      if (sort_column != 0) sort_visible(sort_column, sort_desc);
      for (int row = 0; row < static_cast<int>(visible.size()); ++row) {
        row_of_id[visible[row]] = row;
      }
      compute_aggregates();
      compute_destination_counts();
      compute_stripes();
      return;
    }

    // Tree-order walk: apply path, filter and fold checks to every row.
    for (int i : order) {
      if (i == root_id) {
        shown[i] = 1;
        visible.push_back(i);
        continue;
      }
      if (!show_excluded && decisions[i] == Exclude) continue;
      if (conflict_hidden(i)) continue;
      bool path_ok = matches(i);
      if (!dirs_only && !show_unchanged && i < static_cast<int>(is_dir.size()) &&
          is_dir[i] && i < static_cast<int>(actions.size()) &&
          actions[i] == NoChange) {
        path_ok = false;
      }
      if (!path_ok && include_contents) {
        int parent = parents[i];
        while (parent >= 0) {
          if (matched[parent]) { path_ok = true; break; }
          parent = parents[parent];
        }
      }
      if (!path_ok && i < static_cast<int>(keep_ancestor.size()) &&
          keep_ancestor[i]) {
        path_ok = true;
      }
      if (!path_ok) continue;
      shown[i] = 1;
      if (is_folded(i)) continue;
      visible.push_back(i);
    }

    // Sort non-tree columns, then fade directories whose own action is hidden.
    if (sort_column == 0) {
      // Column 0 keeps the natural folder-tree order built by add_directories().
    } else {
      core::ScopedPerf perf("store.sortVisible");
      sort_visible(sort_column, sort_desc);
    }
    for (int row = 0; row < static_cast<int>(visible.size()); ++row) {
      row_of_id[visible[row]] = row;
    }
    faded.assign(paths.size(), 0);
    if (filter_directories) {
      for (int id : visible) {
        if (id < 0 || id >= static_cast<int>(is_dir.size()) || !is_dir[id]) {
          continue;
        }
        if (id >= static_cast<int>(actions.size()) || actions[id] == NoChange) {
          continue;
        }
        if (!action_allowed(id)) faded[id] = 1;
      }
    }

    // Recompute aggregates, destination counts and stripe flags.
    compute_aggregates();
    compute_destination_counts();
    compute_stripes();
  }

  // Fast path for a single decision edit: update the visible vector without
  // re-sorting half a million rows.
  bool update_single_visibility(int path_id, int decision) {
    if (path_id < 0 || path_id >= static_cast<int>(decisions.size())) return false;
    bool was_hidden = decisions[path_id] == Exclude;
    bool now_hidden = decision == Exclude;
    decisions[path_id] = decision;
    if (was_hidden == now_hidden) return false;
    if (sort_column != 0 || !pattern.empty() || conflicts_only) return false;
    int row = row_of_id[path_id];
    if (now_hidden) {
      if (row < 0) return false;
      visible.erase(visible.begin() + row);
      if (path_id < static_cast<int>(shown.size())) shown[path_id] = 0;
    } else {
      // `visible` is in tree order, not lexicographic order; inserting by
      // path made restored rows appear at a random place. Rebuild instead.
      rebuild_visible();
      compute_destination_counts();
      return true;
    }
    for (int r = row; r < static_cast<int>(visible.size()); ++r) {
      row_of_id[visible[r]] = r;
    }
    compute_stripes();
    return true;
  }

  std::vector<int> search(const std::string& text) const {
    std::vector<int> result;
    for (int row = 0; row < static_cast<int>(visible.size()); ++row) {
      int id = visible[row];
      if (id < static_cast<int>(folded_names.size()) &&
          folded_names[id].find(text) != std::string::npos) {
        result.push_back(row);
      }
    }
    return result;
  }

  void sort_by(int column) {
    std::stable_sort(visible.begin(), visible.end(), [&](int a, int b) {
      if (column == 1) return actions[a] < actions[b];
      if (column == 2) return sizes[a] < sizes[b];
      return paths[a] < paths[b];
    });
  }

  void apply_filter() {
    visible.clear();
    for (int i = 0; i < static_cast<int>(decisions.size()); ++i) {
      if (show_excluded || decisions[i] != Exclude) visible.push_back(i);
    }
  }

  void set_decision_id(int id, int decision, bool subtree = false) {
    if (id < 0 || id >= static_cast<int>(decisions.size())) return;
    decisions[id] = decision;
    decision_log.emplace_back(id, decision);
    if (!subtree || id >= static_cast<int>(is_dir.size()) || !is_dir[id]) return;
    const std::string prefix = paths[id] + "/";
    for (int i = 0; i < static_cast<int>(paths.size()); ++i) {
      if (paths[i].compare(0, prefix.size(), prefix) != 0) continue;
      if (decisions[i] == decision) continue;
      decisions[i] = decision;
      decision_log.emplace_back(i, decision);
    }
  }

  void toggle_decision(int path_id, bool subtree = false) {
    if (path_id < 0 || path_id >= static_cast<int>(decisions.size())) return;
    const int next = decisions[path_id] == Exclude ||
                             decisions[path_id] == DeleteRequest
                         ? Inherit
                         : Exclude;
    set_decision_id(path_id, next, subtree);
  }

  void sort_visible(int column, bool descending) {
    const bool by_name = column == 0 || column == 5;
    if (by_name) return;  // name keeps the folder-tree order built in tree_order()
    auto dir_flag = [&](int id) {
      return id < static_cast<int>(is_dir.size()) && is_dir[id] != 0;
    };
    auto name_of = [&](int id) -> const std::string& {
      return id < static_cast<int>(folded_names.size()) ? folded_names[id]
                                                       : paths[id];
    };
    static const int action_rank[] = {0, 5, 3, 1, 2, 4, 6};
    struct SortKey {
      long long number;
      std::string text;
    };
    std::vector<SortKey> keys(visible.size());
    for (std::size_t i = 0; i < visible.size(); ++i) {
      const int id = visible[i];
      SortKey& key = keys[i];
      if (column == 1 || column == 6) {
        key.number = dir_flag(id) && id < static_cast<int>(dir_items.size())
                         ? dir_items[id] : 0;
        key.text = name_of(id);
      } else if (column == 3 || column == 8) {
        key.number = 0;
        key.text = id < static_cast<int>(times.size()) ? times[id] : std::string();
      } else if (column == 4) {
        if (dir_flag(id)) {
          key.number = -1;
        } else {
          const int code = id < static_cast<int>(actions.size()) ? actions[id] : 5;
          key.number = code >= 0 && code < 7 ? action_rank[code] : 6;
        }
        key.text = name_of(id);
      } else {
        key.number = dir_flag(id) && id < static_cast<int>(dir_size.size())
                         ? dir_size[id]
                         : (id < static_cast<int>(sizes.size()) ? sizes[id] : 0);
        key.text = name_of(id);
      }
    }
    std::vector<int> order(visible.size());
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
      const SortKey& left = keys[a];
      const SortKey& right = keys[b];
      if (left.number != right.number) {
        return descending ? left.number > right.number
                          : left.number < right.number;
      }
      if (left.text != right.text) {
        return descending ? left.text > right.text : left.text < right.text;
      }
      return paths[visible[a]] < paths[visible[b]];
    });
    std::vector<int> sorted;
    sorted.reserve(visible.size());
    int root_id = -1;
    auto root_it = path_to_id.find(root_path());
    if (root_it != path_to_id.end()) root_id = root_it->second;
    for (int index : order) {
      if (visible[index] != root_id) sorted.push_back(visible[index]);
    }
    visible.clear();
    if (root_id >= 0) visible.push_back(root_id);
    visible.insert(visible.end(), sorted.begin(), sorted.end());
  }

};

class TableModel : public QAbstractTableModel {
 public:
  TableModel(DataStore* store, int pane, QObject* parent = nullptr)
      : QAbstractTableModel(parent), store_(store), pane_(pane) {}

  int rowCount(const QModelIndex& parent = QModelIndex()) const override {
    return parent.isValid() ? 0 : static_cast<int>(store_->visible.size());
  }

  int columnCount(const QModelIndex& parent = QModelIndex()) const override {
    return parent.isValid() ? 0 : 11;
  }

  // Qt::UserRole carries the path; +21 depth, +22 collapsed, +23 isDir and
  // +24 decision are view-private roles. Columns: 0/5 name, 1/6 item counts,
  // 2/7 formatted size, 3/8 time, 9/10 raw bytes; column 4 is the decision.
  QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override {
    if (!index.isValid()) return {};
    int row = index.row();
    if (row < 0 || row >= static_cast<int>(store_->visible.size())) return {};
    int id = store_->visible[row];
    if (role == Qt::CheckStateRole) {
      if (pane_ == 1 && index.column() == 4) {
        // The compared folder is the container: it has no exclude checkbox.
        if (store_->paths[id] == DataStore::root_path()) return {};
        // A delete decision is shown by the red marker alone; a checkbox
        // here looked disabled and clicking it created an Exclude decision.
        if (id < static_cast<int>(store_->decisions.size()) &&
            store_->decisions[id] == DeleteRequest) {
          return {};
        }
        // Unchanged files carry no checkbox, only their action marker.
        if (!store_->decidable(id)) return {};
        return store_->decisions[id] == Exclude ? Qt::Unchecked : Qt::Checked;
      }
      return {};
    }

    if (role == Qt::UserRole) {
      return QString::fromStdString(store_->paths[id]);
    }

    if (role == Qt::UserRole + 21) {
      return id < static_cast<int>(store_->depth.size()) ? store_->depth[id] : 0;
    }

    if (role == Qt::UserRole + 22) {
      return id < static_cast<int>(store_->is_dir.size()) &&
                     store_->is_dir[id] && store_->is_collapsed(id);
    }

    if (role == Qt::UserRole + 23) {
      return id < static_cast<int>(store_->is_dir.size()) && store_->is_dir[id];
    }

    if (role == Qt::UserRole + 24) {
      return id < static_cast<int>(store_->decisions.size())
                 ? store_->decisions[id] : Inherit;
    }

    if (role == Qt::DecorationRole) {
      if (index.column() != 0 && index.column() != 5) return {};
      if (!store_->present_on_pane(id, pane_)) return {};
      const std::string& path = store_->paths[id];
      if (path == DataStore::root_path()) return store_->root_icon;
      if (id < static_cast<int>(store_->is_dir.size()) && store_->is_dir[id]) {
        return store_->folder_icon;
      }
      const std::size_t dot = path.find_last_of('.');
      if (dot != std::string::npos) {
        const std::string extension = path.substr(dot);
        auto it = store_->file_icons.find(extension);
        if (it != store_->file_icons.end()) return it->second;
      }
      return {};
    }

    if (role == Qt::ToolTipRole) {
      const std::string& path = id < static_cast<int>(store_->paths.size())
                                    ? store_->paths[id] : std::string();
      if (path == DataStore::root_path()) {
        return store_->stale ? QString::fromLatin1(kStaleHelpText)
                             : QStringLiteral("Compared folder");
      }
      if (index.column() == 4) {
        const bool isDir = id < static_cast<int>(store_->is_dir.size()) &&
                           store_->is_dir[id];
        int action = id < static_cast<int>(store_->actions.size())
                         ? store_->actions[id] : NoChange;
        if (id < static_cast<int>(store_->decisions.size()) &&
            store_->decisions[id] == DeleteRequest) {
          action = Delete;
        }
        QString tip = wrapTooltipText(QString::fromStdString(path));
        if (isDir) {
          const long long inside = id < static_cast<int>(store_->dir_items.size())
                                       ? store_->dir_items[id] : 0;
          if (inside > 0) {
            tip += QStringLiteral("\n%1 changed item(s) inside").arg(inside);
          }
        }
        tip += QStringLiteral("\nStatus: ") +
               QString::fromStdString(action_label(action));
        if (id < static_cast<int>(store_->codes.size()) &&
            !store_->codes[id].empty()) {
          const QString reasons =
              core::describeItemized(QString::fromStdString(store_->codes[id]));
          if (!reasons.isEmpty()) {
            tip += QStringLiteral("\nChanged: ") + reasons;
          }
        }
        const QString sourceTime = id < static_cast<int>(store_->times.size())
                                       ? QString::fromStdString(store_->times[id])
                                       : QString();
        const QString destTime = id < static_cast<int>(store_->dest_times.size())
                                     ? QString::fromStdString(store_->dest_times[id])
                                     : QString();
        if (!sourceTime.isEmpty() || !destTime.isEmpty()) {
          tip += QStringLiteral("\nModified:");
          if (!sourceTime.isEmpty()) tip += QStringLiteral(" source ") + sourceTime;
          if (!destTime.isEmpty()) {
            tip += sourceTime.isEmpty() ? QStringLiteral(" destination ")
                                        : QStringLiteral(", destination ");
            tip += destTime;
          }
        }
        return tip;
      }
      return wrapTooltipText(QString::fromStdString(path));
    }

    if (role == Qt::ForegroundRole) {
      if (pane_ == 1) return {};
      int action = id < static_cast<int>(store_->actions.size())
                       ? store_->actions[id] : NoChange;
      if (id < static_cast<int>(store_->decisions.size()) &&
          store_->decisions[id] == DeleteRequest) {
        action = Delete;
      }
      if (action >= 0 && action < static_cast<int>(store_->action_colours.size())) {
        const QString hex = store_->action_colours[action];
        if (!hex.isEmpty()) return QColor(hex);
      }
      if (id < static_cast<int>(store_->decisions.size()) &&
          store_->decisions[id] == Exclude) {
        return QColor("#9CA3AF");
      }
      return {};
    }

    if (role != Qt::DisplayRole) return {};

    // Display role: the 11 columns of both panes.
    const int column = index.column();
    const int action = id < static_cast<int>(store_->actions.size())
                           ? store_->actions[id] : NoChange;
    if (!store_->present_on_pane(id, pane_)) return {};
    const std::string& path = store_->paths[id];
    const std::string time = id < static_cast<int>(store_->times.size())
                                 ? store_->times[id] : std::string();
    const bool is_dir = id < static_cast<int>(store_->is_dir.size()) && store_->is_dir[id];
    const bool is_root = path == DataStore::root_path();

    // Folders keep their name and icon on both sides. Only their counts and
    // sizes are blank when that side has no items below the folder.
    if (is_dir && !is_root) {
      if (pane_ == 0 && (column == 1 || column == 2 || column == 9)) {
        const long long owned = id < static_cast<int>(store_->dir_items.size())
                                    ? store_->dir_items[id] : 0;
        if (owned == 0) return {};
      }
      if (pane_ == 2 && (column == 6 || column == 7 || column == 10)) {
        const long long owned = id < static_cast<int>(store_->dest_items.size())
                                    ? store_->dest_items[id] : 0;
        if (owned == 0) return {};
      }
    }
    if (column == 0 || column == 5) {
      if (is_root) {
        return QString::fromStdString(pane_ == 0 ? store_->root_source : store_->root_dest);
      }
      return QString::fromStdString(
          id < static_cast<int>(store_->names.size()) ? store_->names[id] : path);
    }
    if (column == 1) {
      if (is_dir && id < static_cast<int>(store_->dir_items.size())) {
        return QVariant(static_cast<qlonglong>(store_->dir_items[id]));
      }
      return {};
    }
    if (column == 6) {
      if (is_dir && id < static_cast<int>(store_->dest_items.size())) {
        return QVariant(static_cast<qlonglong>(store_->dest_items[id]));
      }
      return {};
    }
    if (column == 2) {
      long long size = (is_dir && id < static_cast<int>(store_->dir_size.size()))
                           ? store_->dir_size[id]
                           : (id < static_cast<int>(store_->sizes.size())
                                  ? store_->sizes[id] : 0);
      return qpy_format_size_ui(size);
    }
    if (column == 7 || column == 10) {
      long long size = id < static_cast<int>(store_->dest_sizes.size())
                           ? store_->dest_sizes[id] : 0;
      if (size == 0 && !is_dir) return QString();
      return qpy_format_size_ui(size);
    }
    if (column == 3) return QString::fromStdString(time);
    if (column == 8) {
      return id < static_cast<int>(store_->dest_times.size())
                 ? QString::fromStdString(store_->dest_times[id]) : QString();
    }
    if (column == 9) {
      return QVariant(static_cast<qlonglong>(
          id < static_cast<int>(store_->sizes.size()) ? store_->sizes[id] : 0));
    }
    if (column == 4) {
      int shown_action = store_->actions[id];
      if (id < static_cast<int>(store_->decisions.size()) &&
          store_->decisions[id] == DeleteRequest) {
        shown_action = Delete;
      }
      return QString::fromStdString(action_label(shown_action));
    }
    return {};
  }

  QVariant headerData(int section, Qt::Orientation, int role) const override {
    static const char* headers[11] = {
        "Item", "Items", "Size", "Modified", "Decisions",
        "Item", "Items", "Size", "Modified", "Size (bytes)", "Size (bytes)"};
    if (section == 4) {
      // The header text is a compact heavy-arrow marker (the word and
      // what the column does live in the tooltip); the modified count
      // is not repeated here — the excluded toggle and the overview
      // show it. Modified decisions tint the marker bold orange.
      const int modified = store_->modified_decisions;
      if (role == Qt::DisplayRole) {
        return QStringLiteral("🠲");
      }
      if (role == Qt::FontRole) {
        if (modified <= 0) return {};
        QFont font = QApplication::font();
        font.setBold(true);
        // The arrow glyph (U+1F832) lives in symbol fonts such as
        // Noto Sans Symbols 2; list one as a fallback so the bold
        // marker does not degrade to a placeholder box.
        QStringList families = font.families();
        if (!families.contains(QStringLiteral("Noto Sans Symbols2"))) {
          families.append(QStringLiteral("Noto Sans Symbols2"));
        }
        font.setFamilies(families);
        return font;
      }
      if (role == Qt::ForegroundRole) {
        return modified > 0 ? QVariant(QColor(QStringLiteral("#EA580C")))
                            : QVariant();
      }
      if (role == Qt::ToolTipRole) {
        QString tip = QStringLiteral(
            "Decisions — tick an item to exclude it from synchronization, "
            "untick to include it again.");
        tip += modified > 0
                   ? QStringLiteral(
                         "\n\nState: changed — %1 decision(s) differ from "
                         "the default (the rsync proposal). Right-click "
                         "an item to reset its decision.")
                         .arg(modified)
                   : QStringLiteral(
                         "\n\nState: unchanged — no decisions differ from "
                         "the default (the rsync proposal). Right-click "
                         "an item to reset its decision.");
        return tip;
      }
      return {};
    }
    if (role != Qt::DisplayRole) return {};
    return section >= 0 && section < 11 ? QString(headers[section]) : QString();
  }

  void sort(int column, Qt::SortOrder order = Qt::AscendingOrder) override {
    store_->sort_column = column;
    store_->sort_desc = order == Qt::DescendingOrder;
    store_->rebuild_visible();
    reset();
  }

  void reset() {
    beginResetModel();
    endResetModel();
  }

  void layout_refresh() { emit layoutChanged(); }

  Qt::ItemFlags flags(const QModelIndex& index) const override {
    if (pane_ == 1 && index.column() == 4 && index.isValid()) {
      const int id = store_->visible[index.row()];
      if (store_->paths[id] == DataStore::root_path()) {
        return Qt::ItemIsEnabled | Qt::ItemIsSelectable;
      }
      if (id >= 0 && id < static_cast<int>(store_->decisions.size()) &&
          store_->decisions[id] == DeleteRequest) {
        return Qt::ItemIsEnabled | Qt::ItemIsSelectable;
      }
      if (!store_->decidable(id)) return Qt::ItemIsEnabled | Qt::ItemIsSelectable;
      return Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable;
    }
    return QAbstractTableModel::flags(index);
  }

  bool setData(const QModelIndex& index, const QVariant& value,
               int role = Qt::EditRole) override {
    if (pane_ != 1 || index.column() != 4 || role != Qt::CheckStateRole) {
      return false;
    }
    int row = index.row();
    if (row < 0 || row >= static_cast<int>(store_->visible.size())) return false;
    int path_id = store_->visible[row];
    if (store_->paths[path_id] == DataStore::root_path()) return false;
    if (store_->decisions[path_id] == DeleteRequest) return false;
    if (!store_->decidable(path_id)) return false;
    // The decision store owns decisions (ADR-002). Toggling the mirrored
    // value here, as this used to, changed the view without changing the
    // plan for anything that sets the check state through the model, such
    // as accessibility tools. Same toggle as a click on the box.
    if (!decision_callback) return false;
    const int next = store_->decisions[path_id] == Exclude ? Inherit : Exclude;
    decision_callback(QString::fromStdString(store_->paths[path_id]), next);
    return true;
  }

  // Receives check-state edits made through setData(); ComparisonView
  // routes them to applyDecision().
  std::function<void(const QString&, int)> decision_callback;

 private:
  static std::string action_label(int action) {
    switch (action) {
      case Create: return "new";
      case Update: return "updated";
      case Metadata: return "metadata";
      case Delete: return "delete";
      case DestOnly: return "destination only";
      default: return "unchanged";
    }
  }

  static QString action_name(int action) {
    switch (action) {
      case Create: return QString("new");
      case Update: return QString("updated");
      case Metadata: return QString("metadata");
      case Delete: return QString("delete");
      case DestOnly: return QString("destination only");
      default: return QString("unchanged");
    }
  }

  DataStore* store_;
  int pane_;
};


struct OverviewNode {
  std::string name;
  std::string path;
  int count = 0;
  long long size = 0;
  long long delta = 0;
  long long total_count = 0;
  long long total_size = 0;
  long long total_delta = 0;
  OverviewNode* parent = nullptr;
  std::vector<OverviewNode*> children;
  // A folder's synthetic "Files" child, when it has one.
  OverviewNode* files = nullptr;
  // Scratch totals used while recounting a folder's direct objects.
  int pending_count = 0;
  long long pending_size = 0;
  long long pending_delta = 0;
  // name as a QString, for the case-insensitive sort.
  QString sort_name = QString::fromStdString(name);
};

class OverviewModel : public QAbstractItemModel {
 public:
  explicit OverviewModel(QObject* parent = nullptr) : QAbstractItemModel(parent) {
    root_ = new OverviewNode{"", "", 0, 0, 0, 0, 0, 0, nullptr, {}};
    nodes_.push_back(root_);
  }

  ~OverviewModel() override {
    for (OverviewNode* node : nodes_) delete node;
  }

  // Visual lists what the comparison shows (filters, Show excluded, Show
  // unchanged; collapsed folders do not matter). Sync lists what
  // Synchronize will do, whether or not the filters show it.
  enum Mode { Visual = 0, Sync = 1 };

  void build(const DataStore& store, int mode = Visual) {
    beginResetModel();
    for (OverviewNode* node : nodes_) delete node;
    nodes_.clear();
    root_ = new OverviewNode{"", "", 0, 0, 0, 0, 0, 0, nullptr, {}};
    nodes_.push_back(root_);
    total_ = new OverviewNode{"Total", "", 0, 0, 0, 0, 0, 0, root_, {}};
    root_->children.push_back(total_);
    nodes_.push_back(total_);
    mode_ = mode;

    // One node per folder that holds a counted object. The parent chain
    // already lives in DataStore, so no path parsing or hashing is needed.
    {
      core::ScopedPerf perf("overview.build.classify");
      classify(store, classes_, needed_);
    }
    node_by_id_.assign(store.paths.size(), nullptr);
    {
      std::vector<OverviewNode*>& by_id = node_by_id_;
      for (int i = 0; i < static_cast<int>(store.paths.size()); ++i) {
        if (!needed_[i]) continue;
        const std::string& path = store.paths[i];
        const std::string& name = i < static_cast<int>(store.names.size())
                                      ? store.names[i] : path;
        auto* node = new OverviewNode{name, path, 0, 0, 0, 0, 0, 0, nullptr, {}};
        nodes_.push_back(node);
        by_id[i] = node;
      }
      for (int i = 0; i < static_cast<int>(by_id.size()); ++i) {
        OverviewNode* node = by_id[i];
        if (node == nullptr) continue;
        const int parent = i < static_cast<int>(store.parents.size()) ? store.parents[i] : -1;
        OverviewNode* parentNode = parent >= 0 && parent < static_cast<int>(by_id.size())
                                       ? by_id[parent] : nullptr;
        node->parent = parentNode != nullptr ? parentNode : total_;
        node->parent->children.push_back(node);
      }
    }
    {
      core::ScopedPerf perf("overview.build.nodes");
      count_objects(store);
    }
    const std::size_t folders = nodes_.size();
    for (std::size_t index = 0; index < folders; ++index) {
      OverviewNode* folder = nodes_[index];
      if (folder->pending_count == 0) continue;
      // Every direct object of a folder lives in its synthetic "Files" row.
      auto* files = new OverviewNode{"Files", "", 0, 0, 0, 0, 0, 0, folder, {}};
      folder->children.push_back(files);
      nodes_.push_back(files);
      folder->files = files;
      files->count = folder->pending_count;
      files->size = folder->pending_size;
      files->delta = folder->pending_delta;
    }
    {
      core::ScopedPerf perf("overview.build.sort");
      sort_by_size(root_);
    }
    {
      core::ScopedPerf perf("overview.build.totals");
      compute_totals(root_);
    }
    total_->total_count = root_->total_count;
    total_->total_size = root_->total_size;
    grand_total_ = root_->total_count > 0 ? root_->total_count : 1;
    built_generation_ = store.structure_generation;
    built_ = true;
    endResetModel();
  }

  [[nodiscard]] int mode() const { return mode_; }

  // Total net size change on the destination, shown in the Total row's
  // Delta column. Set by the pane that counted the same rows for the stats
  // strip, after every build/recount.
  void setChangeSize(long long bytes) {
    change_size_ = bytes;
    if (total_ == nullptr) return;
    total_->delta = bytes;
    total_->total_delta = bytes;
    if (built_) {
      const QModelIndex deltaIndex = index(0, 4);
      const QModelIndex nameIndex = index(0, 0);
      if (deltaIndex.isValid()) emit dataChanged(deltaIndex, deltaIndex);
      if (nameIndex.isValid()) emit dataChanged(nameIndex, nameIndex);
    }
  }

  // Recounts the folders' direct objects after a decision or filter change
  // without rebuilding the tree, when the same folders and "Files" rows
  // are needed: the nodes, their expansion state and the selection survive;
  // only the counts, totals and sibling order are updated (a layout change,
  // not a reset). Returns false, changing nothing, when the store was
  // reloaded or the set of folders changed; the caller then rebuilds.
  bool update_counts(const DataStore& store) {
    if (!built_ || built_generation_ != store.structure_generation ||
        node_by_id_.size() != store.paths.size()) {
      return false;
    }
    std::vector<char> classes;
    std::vector<char> needed;
    classify(store, classes, needed);
    if (needed != needed_) return false;
    classes_.swap(classes);
    count_objects(store);
    for (OverviewNode* folder : nodes_) {
      if ((folder->pending_count > 0) != (folder->files != nullptr)) {
        classes_.swap(classes);
        return false;
      }
    }
    relayout([&]() {
      for (OverviewNode* folder : nodes_) {
        if (folder->files == nullptr) continue;
        folder->files->count = folder->pending_count;
        folder->files->size = folder->pending_size;
        folder->files->delta = folder->pending_delta;
      }
      compute_totals(root_);
      grand_total_ = root_->total_count > 0 ? root_->total_count : 1;
    });
    return true;
  }

  void sort(int column, Qt::SortOrder order = Qt::AscendingOrder) override {
    const bool descending = order == Qt::DescendingOrder;
    if (root_ == nullptr || root_->children.empty()) return;
    // Sort only the visible top level here. Deeper directory levels are
    // sorted lazily when expanded, so a giant collapsed tree does not pay
    // for a recursive sort on every header click.
    OverviewNode* top = total_ != nullptr ? total_ : root_;
    relayout([&]() { sortNodeChildren(top, column, descending); });
  }

  // Sorts the direct children of an expanded folder, so expanding a
  // directory always shows its content in the active column order.
  void sortSubtree(const QModelIndex& parent, int column,
                   Qt::SortOrder order = Qt::AscendingOrder) {
    if (!parent.isValid()) return;
    OverviewNode* node = this->node(parent);
    if (node == nullptr || node->children.size() < 2) return;
    const bool descending = order == Qt::DescendingOrder;
    const std::vector<OverviewNode*> before = node->children;
    sortNodeChildren(node, column, descending);
    if (node->children != before) {
      node->children = before;
      relayout([&]() { sortNodeChildren(node, column, descending); });
    }
  }

  QModelIndex index_for_path(const std::string& path) const {
    for (OverviewNode* node : nodes_) {
      if (node == root_ || node->path != path) continue;
      return createIndex(row_of(node), 0, node);
    }
    return {};
  }

  int rowCount(const QModelIndex& parent = QModelIndex()) const override {
    if (parent.isValid() && parent.column() != 0) return 0;
    return static_cast<int>(node(parent)->children.size());
  }

  int columnCount(const QModelIndex&) const override { return 5; }

  QModelIndex index(int row, int column,
                    const QModelIndex& parent = QModelIndex()) const override {
    if (!hasIndex(row, column, parent)) return {};
    auto* node = node_at(parent)->children[row];
    return createIndex(row, column, node);
  }

  QModelIndex parent(const QModelIndex& index) const override {
    if (!index.isValid()) return {};
    OverviewNode* parent = node(index)->parent;
    if (!parent || parent == root_) return {};
    OverviewNode* grandparent = parent->parent;
    int row = 0;
    for (OverviewNode* child : grandparent->children) {
      if (child == parent) break;
      ++row;
    }
    return createIndex(row, 0, parent);
  }

  QVariant headerData(int section, Qt::Orientation, int role) const override {
    if (role != Qt::DisplayRole) return {};
    static const char* headers[5] = {"Item", "Share", "Items", "Size",
                                      "Delta"};
    return section >= 0 && section < 5 ? QString(headers[section]) : QString();
  }

  QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override {
    if (!index.isValid()) return {};
    OverviewNode* item = node(index);
    if (role == Qt::UserRole) return QString::fromStdString(item->path);
    if (role == Qt::UserRole + 20) {
      // Share of this node among its siblings, by size (like the Python view).
      long long siblings = 0;
      if (item->parent != nullptr) {
        for (OverviewNode* child : item->parent->children) {
          siblings += child->total_size;
        }
      }
      return siblings > 0
                 ? static_cast<double>(item->total_size) / static_cast<double>(siblings)
                 : 0.0;
    }
    if (role == Qt::TextAlignmentRole) {
      return static_cast<int>(Qt::AlignLeft | Qt::AlignVCenter);
    }
    if (role != Qt::DisplayRole) return {};
    switch (index.column()) {
      case 0: return QString::fromStdString(item->name);
      case 1: {
        long long siblings = 0;
        if (item->parent != nullptr) {
          for (OverviewNode* child : item->parent->children) {
            siblings += child->total_size;
          }
        }
        const double share = siblings > 0
                                 ? static_cast<double>(item->total_size) /
                                       static_cast<double>(siblings)
                                 : 0.0;
        return QString::number(static_cast<int>(share * 100.0 + 0.5)) + "%";
      }
      case 2: return QVariant(static_cast<qlonglong>(item->total_count));
      case 3: return qpy_format_size_ui(item->total_size);
      case 4: return qpy_format_size_signed_ui(item->total_delta);
    }
    return {};
  }

 private:
  static void sortNodeChildren(OverviewNode* node, int column,
                               bool descending) {
    std::stable_sort(node->children.begin(), node->children.end(),
                     [&](OverviewNode* a, OverviewNode* b) {
                       int comparison = 0;
                       switch (column) {
                         case 0:
                           comparison = a->sort_name.compare(b->sort_name,
                                                            Qt::CaseInsensitive);
                           break;
                         case 1:
                         case 3:
                           comparison = (a->total_size > b->total_size) -
                                        (a->total_size < b->total_size);
                           break;
                         case 2:
                           comparison = (a->total_count > b->total_count) -
                                        (a->total_count < b->total_count);
                           break;
                         case 4:
                           comparison = (a->total_delta > b->total_delta) -
                                        (a->total_delta < b->total_delta);
                           break;
                         default:
                           break;
                       }
                       if (comparison == 0) {
                         comparison = a->sort_name.compare(b->sort_name,
                                                          Qt::CaseInsensitive);
                       }
                       return descending ? comparison > 0 : comparison < 0;
                     });
  }

  // Accumulates every counted object into its folder's pending totals.
  // Which objects the mode counts (1) and which folders hold one (1).
  void classify(const DataStore& store, std::vector<char>& classes,
                std::vector<char>& needed) const {
    const int n = static_cast<int>(store.paths.size());
    classes.assign(n, 0);
    needed.assign(n, 0);
    for (int i = 0; i < n; ++i) {
      int cls = 0;
      if (mode_ == Sync) {
        cls = store.sync_class(i) == 1 ? 1 : 0;
      } else if (i < static_cast<int>(store.shown.size()) && store.shown[i] &&
                 store.paths[i] != DataStore::root_path() && !store.paths[i].empty()) {
        const bool directory = i < static_cast<int>(store.is_dir.size()) && store.is_dir[i];
        const bool synthetic =
            directory && i < static_cast<int>(store.synthetic.size()) && store.synthetic[i];
        const bool faded = i < static_cast<int>(store.faded.size()) && store.faded[i];
        if (!synthetic && !faded) cls = 1;
      }
      classes[i] = static_cast<char>(cls);
      if (cls == 0) continue;
      int parent = i < static_cast<int>(store.parents.size()) ? store.parents[i] : -1;
      while (parent >= 0 && !needed[parent]) {
        if (store.paths[parent] != DataStore::root_path() && !store.paths[parent].empty()) {
          needed[parent] = 1;
        }
        parent = parent < static_cast<int>(store.parents.size()) ? store.parents[parent] : -1;
      }
    }
  }

  // Accumulates every counted object into its folder's pending totals.
  void count_objects(const DataStore& store) {
    for (OverviewNode* node : nodes_) {
      node->pending_count = 0;
      node->pending_size = 0;
      node->pending_delta = 0;
    }
    for (int i = 0; i < static_cast<int>(classes_.size()); ++i) {
      if (classes_[i] == 0) continue;
      const bool dir_row = i < static_cast<int>(store.is_dir.size()) && store.is_dir[i];
      const int parent = i < static_cast<int>(store.parents.size()) ? store.parents[i] : -1;
      OverviewNode* folder = parent >= 0 && parent < static_cast<int>(node_by_id_.size())
                                 ? node_by_id_[parent] : nullptr;
      if (folder == nullptr) folder = total_;
      // A reported directory is one of its parent's objects; its own node
      // holds its contents.
      ++folder->pending_count;
      if (!dir_row) {
        folder->pending_size += store.object_size(i);
        int action = i < static_cast<int>(store.actions.size())
                         ? store.actions[i] : NoChange;
        if (i < static_cast<int>(store.decisions.size()) &&
            store.decisions[i] == DeleteRequest) {
          action = Delete;
        }
        const long long source_size =
            i < static_cast<int>(store.sizes.size())
                ? qMax(0LL, store.sizes[i]) : 0LL;
        const long long dest_size =
            i < static_cast<int>(store.dest_sizes.size())
                ? qMax(0LL, store.dest_sizes[i]) : 0LL;
        if (action == Create) {
          folder->pending_delta += source_size;
        } else if (action == Update) {
          folder->pending_delta += source_size - dest_size;
        } else if (action == Delete) {
          folder->pending_delta -= dest_size;
        }
      }
    }
  }

  // Default order: siblings by their own size, then by name.
  static void sort_by_size(OverviewNode* node) {
    std::sort(node->children.begin(), node->children.end(),
              [](const OverviewNode* a, const OverviewNode* b) {
                if (a->size != b->size) return a->size > b->size;
                return a->name < b->name;
              });
    for (OverviewNode* child : node->children) sort_by_size(child);
  }

  int row_of(const OverviewNode* node) const {
    const OverviewNode* parent = node->parent;
    if (parent == nullptr) return 0;
    const auto it = std::find(parent->children.begin(), parent->children.end(), node);
    return static_cast<int>(it - parent->children.begin());
  }

  // Runs reorder() inside a layout change and moves every persistent index
  // to its node's new row.
  template <typename Reorder>
  void relayout(Reorder&& reorder) {
    emit layoutAboutToBeChanged();
    const QModelIndexList before = persistentIndexList();
    std::vector<OverviewNode*> targets;
    targets.reserve(before.size());
    for (const QModelIndex& index : before) {
      targets.push_back(index.isValid() ? node(index) : nullptr);
    }
    reorder();
    QModelIndexList after;
    after.reserve(before.size());
    for (int i = 0; i < before.size(); ++i) {
      OverviewNode* target = targets[static_cast<std::size_t>(i)];
      after.append(target == nullptr || target == root_
                       ? QModelIndex()
                       : createIndex(row_of(target), before.at(i).column(), target));
    }
    changePersistentIndexList(before, after);
    emit layoutChanged();
  }

  static void compute_totals(OverviewNode* node) {
    for (OverviewNode* child : node->children) compute_totals(child);
    node->total_count = node->count;
    node->total_size = node->size;
    node->total_delta = node->delta;
    for (OverviewNode* child : node->children) {
      node->total_count += child->total_count;
      node->total_size += child->total_size;
      node->total_delta += child->total_delta;
    }
  }

  OverviewNode* node(const QModelIndex& index) const {
    return index.isValid() ? static_cast<OverviewNode*>(index.internalPointer())
                           : root_;
  }
  OverviewNode* node_at(const QModelIndex& index) const { return node(index); }

  std::vector<OverviewNode*> nodes_;
  OverviewNode* root_ = nullptr;
  OverviewNode* total_ = nullptr;
  std::vector<OverviewNode*> node_by_id_;
  std::vector<char> classes_;
  std::vector<char> needed_;
  int mode_ = Visual;
  std::uint64_t built_generation_ = 0;
  bool built_ = false;
  long long grand_total_ = 1;
  long long change_size_ = 0;
};


// Convenience bridge from the C++ core into the lifted view store.
inline void loadChanges(DataStore& store, const QVector<core::Change>& changes) {
  std::vector<std::string> paths;
  std::vector<int> actions;
  std::vector<int> kinds;
  std::vector<long long> sizes;
  std::vector<int> decisions;
  std::vector<std::string> times;
  std::vector<std::string> codes;
  paths.reserve(changes.size());
  actions.reserve(changes.size());
  kinds.reserve(changes.size());
  sizes.reserve(changes.size());
  decisions.reserve(changes.size());
  times.reserve(changes.size());
  codes.reserve(changes.size());
  for (const core::Change& change : changes) {
    QStringView path(change.path);
    while (path.endsWith(u'/') && path.size() > 1) path.chop(1);
    paths.push_back(path.toUtf8().toStdString());
    switch (change.action) {
      case core::Action::Create: actions.push_back(Create); break;
      case core::Action::UpdateContent: actions.push_back(Update); break;
      case core::Action::UpdateMetadata: actions.push_back(Metadata); break;
      case core::Action::Delete: actions.push_back(Delete); break;
      case core::Action::DestinationOnly: actions.push_back(DestOnly); break;
      default: actions.push_back(NoChange); break;
    }
    kinds.push_back(change.kind == core::Kind::Directory ? 1 : 0);
    sizes.push_back(change.size.value_or(0));
    decisions.push_back(Inherit);
    times.push_back(change.modifiedTime.toStdString());
    codes.push_back(change.itemizedCode.toStdString());
  }
  {
    core::ScopedPerf perf("loadChanges.load_direct");
    store.load_direct(std::move(paths), std::move(actions), std::move(kinds),
                      std::move(sizes), std::move(decisions), std::move(times),
                      std::move(codes));
  }
  {
    core::ScopedPerf perf("loadChanges.add_directories");
    store.add_directories();
  }
  {
    core::ScopedPerf perf("loadChanges.rebuild_visible");
    store.rebuild_visible();
  }
}

}  // namespace qt_rsync::model

#endif  // QT_RSYNC_DATASTORE_H
