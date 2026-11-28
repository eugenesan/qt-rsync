#include "core/Decision.h"

#include <QSet>

#include <algorithm>

namespace qt_rsync::core {
namespace {

QString parentOf(const QString& path) {
  const int slash = path.lastIndexOf('/');
  return slash < 0 ? QString() : path.left(slash);
}

QString cleanPath(const QString& path) {
  QString result = path;
  while (result.endsWith('/')) result.chop(1);
  return result;
}

QStringView cleanView(QStringView path) {
  while (path.endsWith(u'/')) path.chop(1);
  return path;
}

// Calls visit(ancestor) for every proper ancestor of path, nearest first,
// without allocating. The root ("") is not visited.
template <typename Visit>
void forEachAncestor(QStringView path, Visit&& visit) {
  qsizetype slash = path.lastIndexOf(u'/');
  while (slash > 0) {
    path = path.left(slash);
    if (!visit(path)) return;
    slash = path.lastIndexOf(u'/');
  }
}

}  // namespace

const Decisions::KeyIndex& Decisions::keyIndex() const {
  if (indexValid_) return index_;
  index_.keys = explicit_.keys();
  index_.byPath.clear();
  index_.byPath.reserve(index_.keys.size());
  index_.root.reset();
  for (const QString& key : std::as_const(index_.keys)) {
    const Decision value = explicit_.value(key);
    if (key.isEmpty()) {
      index_.root = value;
    } else {
      index_.byPath.insert(QStringView(key), value);
    }
  }
  indexValid_ = true;
  return index_;
}

QString Decisions::normalize(const QString& path) { return cleanPath(path); }

void Decisions::set(const QString& path, Decision decision) {
  const QString key = normalize(path);
  conflicts_.remove(key);
  if (decision == Decision::Inherit) {
    explicit_.remove(key);
  } else {
    explicit_.insert(key, decision);
  }
  invalidateIndex();
}

void Decisions::reset(const QString& path) {
  const QString key = normalize(path);
  explicit_.remove(key);
  conflicts_.remove(key);
  invalidateIndex();
}

void Decisions::resetSubtree(const QString& path) {
  const QString root = normalize(path);
  const QString prefix = root + '/';
  const auto keys = explicit_.keys();
  for (const QString& key : keys) {
    if (key == root || key.startsWith(prefix)) explicit_.remove(key);
  }
  const auto conflictKeys = conflicts_.keys();
  for (const QString& key : conflictKeys) {
    if (key == root || key.startsWith(prefix)) conflicts_.remove(key);
  }
  invalidateIndex();
}

void Decisions::clear() {
  explicit_.clear();
  conflicts_.clear();
  invalidateIndex();
}

void Decisions::replace(const QHash<QString, Decision>& decisions) {
  explicit_ = decisions;
  invalidateIndex();
}

Decision Decisions::explicitDecision(const QString& path) const {
  return explicit_.value(normalize(path), Decision::Inherit);
}

std::optional<Decision> Decisions::inherited(const QString& path) const {
  if (explicit_.isEmpty()) return std::nullopt;
  // A decision set is normally a handful of paths while changes are hundreds
  // of thousands. Walk the ancestors as string views against an index of the
  // explicit keys: no allocation per change, and no per-key prefix scan,
  // which grew with every decision the user added.
  const KeyIndex& index = keyIndex();
  const QStringView current = cleanView(path);
  if (!current.isEmpty()) {
    const auto own = index.byPath.constFind(current);
    if (own != index.byPath.cend()) return own.value();
    std::optional<Decision> found;
    forEachAncestor(current, [&](QStringView ancestor) {
      const auto it = index.byPath.constFind(ancestor);
      if (it == index.byPath.cend()) return true;
      found = it.value();
      return false;
    });
    if (found.has_value()) return found;
  }
  return index.root;
}

Decision Decisions::defaultFor(const QString& path) const {
  if (!defaultsValid_) {
    defaults_ = buildDefaults(identities_);
    defaultsValid_ = true;
  }
  return defaults_.value(normalize(path), Decision::Include);
}

Decision Decisions::effective(const Change& change) const {
  const auto inheritedDecision = inherited(change.path);
  if (inheritedDecision == Decision::Delete) return Decision::Delete;
  if (!selectable(change)) return Decision::Exclude;
  if (inheritedDecision.has_value()) return *inheritedDecision;
  if (change.action == Action::DestinationOnly) return Decision::Exclude;
  return Decision::Include;
}

Decision Decisions::effectivePath(const QString& path) const {
  const auto value = inherited(path);
  return value.value_or(Decision::Include);
}

bool Decisions::selectable(const Change& change) {
  return change.action != Action::NoChange && change.action != Action::Message;
}

bool Decisions::isSelectable(const Change& change) const {
  return selectable(change) || inherited(change.path) == Decision::Delete;
}

QVector<QPair<QString, Decision>> Decisions::explicitItems() const {
  QVector<QPair<QString, Decision>> items;
  items.reserve(explicit_.size());
  for (auto it = explicit_.cbegin(); it != explicit_.cend(); ++it) {
    items.append({it.key(), it.value()});
  }
  std::sort(items.begin(), items.end(),
            [](const auto& left, const auto& right) { return left.first < right.first; });
  return items;
}

QHash<QString, Decision> Decisions::explicitItemsAsHash() const {
  return explicit_;
}

QSet<QString> Decisions::excludedPaths() const {
  QSet<QString> paths;
  for (auto it = explicit_.cbegin(); it != explicit_.cend(); ++it) {
    if (it.value() == Decision::Exclude) paths.insert(it.key());
  }
  return paths;
}

Decision Decisions::defaultForPath(const QString& path,
                                   const QVector<Change>& changes) {
  const QString key = cleanPath(path);
  bool hasDescendants = false;
  bool allDestinationOnly = true;
  for (const Change& change : changes) {
    const QString candidate = cleanPath(change.path);
    if (candidate == key) {
      return change.action == Action::DestinationOnly ? Decision::Exclude
                                                       : Decision::Include;
    }
    if (candidate.startsWith(key + '/')) {
      hasDescendants = true;
      if (change.action != Action::DestinationOnly) allDestinationOnly = false;
    }
  }
  if (hasDescendants && allDestinationOnly) return Decision::Exclude;
  return Decision::Include;
}

QSet<QString> Decisions::overridePaths(const QVector<Change>& changes) const {
  // The default of an explicit path is the default of its own row, or, for a
  // folder without a row, Exclude when everything below it is
  // destination-only. One pass over the changes resolves every explicit key
  // at once; resolving each key with its own scan of the changes made the
  // modified count O(decisions x changes) and dominated plan builds.
  struct Fallback {
    std::optional<Decision> own;
    bool hasDescendants = false;
    bool allDestinationOnly = true;
  };
  const KeyIndex& index = keyIndex();
  QHash<QStringView, Fallback> fallbacks;
  fallbacks.reserve(index.byPath.size());
  bool rootHasDescendants = false;
  bool rootAllDestinationOnly = true;
  for (const Change& change : changes) {
    const QStringView path = cleanView(change.path);
    const bool destinationOnly = change.action == Action::DestinationOnly;
    if (!path.isEmpty() && index.byPath.contains(path)) {
      // rsync lists a path once; should a list repeat one, the last row
      // decides, as it does for the identities kept by reconcile().
      fallbacks[path].own = destinationOnly ? Decision::Exclude : Decision::Include;
    }
    // Only an absolute path is "below" the empty root key, as in the
    // per-key scan (startsWith(key + '/')).
    if (index.root.has_value() && path.startsWith(u'/')) {
      rootHasDescendants = true;
      if (!destinationOnly) rootAllDestinationOnly = false;
    }
    forEachAncestor(path, [&](QStringView ancestor) {
      if (index.byPath.contains(ancestor)) {
        Fallback& entry = fallbacks[ancestor];
        entry.hasDescendants = true;
        if (!destinationOnly) entry.allDestinationOnly = false;
      }
      return true;
    });
  }
  const auto resolve = [](const Fallback& entry) {
    if (entry.own.has_value()) return *entry.own;
    return entry.hasDescendants && entry.allDestinationOnly ? Decision::Exclude
                                                           : Decision::Include;
  };
  QSet<QString> result;
  for (auto it = explicit_.cbegin(); it != explicit_.cend(); ++it) {
    Decision fallback;
    if (it.key().isEmpty()) {
      fallback = rootHasDescendants && rootAllDestinationOnly ? Decision::Exclude
                                                              : Decision::Include;
    } else {
      fallback = resolve(fallbacks.value(QStringView(it.key())));
    }
    if (it.value() != fallback) result.insert(it.key());
  }
  return result;
}

int Decisions::modifiedCount(const QVector<Change>& changes) const {
  return overridePaths(changes).size();
}

DecisionSummary Decisions::summary(const QVector<Change>& changes) const {
  DecisionSummary result;
  for (const Change& change : changes) {
    const Decision decision = effective(change);
    if (decision == Decision::Delete) {
      ++result.included;
      ++result.destructive;
      continue;
    }
    if (!selectable(change)) continue;
    if (decision == Decision::Exclude) {
      ++result.excluded;
    } else {
      ++result.included;
      if (change.action == Action::Delete) ++result.destructive;
    }
  }
  result.modified = modifiedCount(changes);
  return result;
}

bool Decisions::conflicted(const QString& path) const {
  return conflicts_.contains(normalize(path));
}

void Decisions::resolveConflict(const QString& path) {
  conflicts_.remove(normalize(path));
}

int Decisions::acceptDefaultsForConflicts() {
  const int count = conflicts_.size();
  for (const QString& path : conflicts_.keys()) explicit_.remove(path);
  conflicts_.clear();
  invalidateIndex();
  return count;
}

QHash<QString, Decision> Decisions::buildDefaults(
    const QHash<QString, QPair<Action, Kind>>& current) {
  QHash<QString, Decision> defaults;
  defaults.reserve(current.size());
  // An ancestor of any non-destination-only object is Include; everything
  // else is Exclude. Marking those ancestors in the first pass makes the
  // separate nonDestination set unnecessary.
  for (auto it = current.cbegin(); it != current.cend(); ++it) {
    const bool destinationOnly = it.value().first == Action::DestinationOnly;
    defaults.insert(it.key(), destinationOnly ? Decision::Exclude : Decision::Include);
    if (!destinationOnly) {
      QString ancestor = parentOf(it.key());
      while (!ancestor.isEmpty()) {
        if (!defaults.contains(ancestor)) defaults.insert(ancestor, Decision::Include);
        ancestor = parentOf(ancestor);
      }
    }
  }
  for (auto it = current.cbegin(); it != current.cend(); ++it) {
    QString ancestor = parentOf(it.key());
    while (!ancestor.isEmpty() && !defaults.contains(ancestor)) {
      defaults.insert(ancestor, Decision::Exclude);
      ancestor = parentOf(ancestor);
    }
  }
  return defaults;
}

int Decisions::reconcile(const QVector<Change>& changes, bool preserve,
                         bool detectInherited) {
  QHash<QString, QPair<Action, Kind>> current;
  current.reserve(changes.size());
  for (const Change& change : changes) {
    current.insert(cleanPath(change.path), {change.action, change.kind});
  }
  conflicts_.clear();
  QSet<QString> stale;

  if (explicit_.isEmpty()) {
    // The common case after a fresh comparison: nothing to reconcile or
    // inherit. Avoid building the ancestor/default indexes at all.
    identities_.swap(current);
    defaults_.clear();
    defaultsValid_ = false;
    return 0;
  }

  // Which explicit paths still have rows below them. Walking each current
  // path's ancestors against the explicit-key index is allocation-free; the
  // previous set of every ancestor of every path cost hundreds of thousands
  // of string copies per comparison.
  const KeyIndex& index = keyIndex();
  QSet<QStringView> withDescendants;
  QSet<QStringView> withChangedDescendants;  // a row other than NoChange below
  for (auto it = current.cbegin(); it != current.cend(); ++it) {
    const bool changed = it.value().first != Action::NoChange;
    forEachAncestor(QStringView(it.key()), [&](QStringView ancestor) {
      if (index.byPath.contains(ancestor)) {
        withDescendants.insert(ancestor);
        if (changed) withChangedDescendants.insert(ancestor);
      }
      return true;
    });
  }
  bool rootHasDescendants = false;
  if (index.root.has_value()) {
    for (auto it = current.cbegin(); it != current.cend(); ++it) {
      if (it.key().startsWith(u'/')) {
        rootHasDescendants = true;
        break;
      }
    }
  }

  for (auto it = explicit_.cbegin(); it != explicit_.cend(); ++it) {
    const QString& path = it.key();
    const Decision decision = it.value();
    const auto row = current.constFind(path);
    const bool exists = row != current.cend();
    const bool hasDescendants = path.isEmpty()
                                    ? rootHasDescendants
                                    : withDescendants.contains(QStringView(path));
    const auto previous = identities_.constFind(path);
    const bool identityChanged =
        previous != identities_.cend() &&
        previous.value() != (exists ? row.value() : QPair<Action, Kind>{});

    // No row and no descendants: the decision is stale.
    if (!exists && !hasDescendants) {
      stale.insert(path);
      continue;
    }

    // An include or exclude on an unchanged item no longer applies when
    // nothing at or below it changed: there is nothing to synchronize, and
    // the view offers no checkbox to clear it (DataStore::decidable).
    if ((decision == Decision::Exclude || decision == Decision::Include) &&
        !path.isEmpty() && (!exists || row.value().first == Action::NoChange) &&
        !withChangedDescendants.contains(QStringView(path))) {
      stale.insert(path);
      continue;
    }

    // Without preserving, changed identities and delete requests are dropped.
    if (!preserve) {
      if (identityChanged || decision == Decision::Delete) stale.insert(path);
      continue;
    }

    // Delete decisions are reapplied from the current comparison.
    if (decision == Decision::Delete) continue;

    // Keep an unchanged decision as it is.
    if (!identityChanged) continue;

    // An exclude survives a changed reported action.
    if (decision == Decision::Exclude) continue;

    // An include that now points at a destination-only item is a conflict.
    const Action newAction = exists ? row.value().first : Action::NoChange;
    if (newAction == Action::DestinationOnly) {
      stale.insert(path);
      conflicts_.insert(path, QStringLiteral(
          "The item is now destination-only; including it would delete it."));
    }
  }

  // Inherited conflicts: destination-only children appearing under includes.
  // A destination-only path "appeared" when it was not destination-only in
  // the previous comparison. Each appeared path is credited to itself and to
  // every ancestor that carries an explicit Include. This is the same count
  // as intersecting per-folder sets, without building a set per ancestor.
  if (detectInherited && preserve && !identities_.isEmpty()) {
    QHash<QStringView, int> appearedBelow;
    const auto credit = [&](QStringView candidate) {
      const auto it = index.byPath.constFind(candidate);
      if (it != index.byPath.cend() && it.value() == Decision::Include) {
        ++appearedBelow[candidate];
      }
      return true;
    };
    for (auto it = current.cbegin(); it != current.cend(); ++it) {
      if (it.value().first != Action::DestinationOnly) continue;
      const auto previous = identities_.constFind(it.key());
      if (previous != identities_.cend() &&
          previous.value().first == Action::DestinationOnly) {
        continue;
      }
      const QStringView path(it.key());
      credit(path);
      forEachAncestor(path, credit);
    }
    for (auto it = explicit_.cbegin(); it != explicit_.cend(); ++it) {
      const QString& path = it.key();
      if (stale.contains(path) || it.value() != Decision::Include) continue;
      const int appeared = appearedBelow.value(QStringView(path), 0);
      if (appeared > 0) {
        stale.insert(path);
        conflicts_.insert(path, QStringLiteral("%1 destination-only item(s) "
                                                "appeared below this included folder.")
                                     .arg(appeared));
      }
    }
  }

  for (const QString& path : stale) explicit_.remove(path);
  invalidateIndex();
  identities_.swap(current);
  defaults_.clear();
  defaultsValid_ = false;
  return stale.size();
}

}  // namespace qt_rsync::core
