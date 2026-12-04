#include "core/Plan.h"

#include <QCryptographicHash>

#include <array>

namespace qt_rsync::core {
namespace {

QString hashHex(const QByteArray& payload) {
  return QString::fromLatin1(
      QCryptographicHash::hash(payload, QCryptographicHash::Sha256).toHex());
}

// Standard reflected CRC-32 (polynomial 0xEDB88320), byte-at-a-time with a
// table. Same values as the bit-at-a-time loop it replaces, about eight
// times faster over the ~40 MB of keys a half-million-row comparison hashes.
std::uint32_t crc32(const QByteArray& bytes) {
  static const auto table = [] {
    std::array<std::uint32_t, 256> values{};
    for (std::uint32_t index = 0; index < 256; ++index) {
      std::uint32_t crc = index;
      for (int bit = 0; bit < 8; ++bit) {
        crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
      }
      values[index] = crc;
    }
    return values;
  }();
  std::uint32_t crc = 0xFFFFFFFFu;
  for (const char character : bytes) {
    crc = table[(crc ^ static_cast<unsigned char>(character)) & 0xFFu] ^ (crc >> 8);
  }
  return ~crc;
}

// Latin-1 spellings of actionName()/kindName() for byte payloads, without a
// QString round trip per item.
const char* actionBytes(Action action) {
  switch (action) {
    case Action::Create: return "create";
    case Action::UpdateContent: return "update_content";
    case Action::UpdateMetadata: return "update_metadata";
    case Action::Delete: return "delete";
    case Action::DestinationOnly: return "destination_only";
    case Action::NoChange: return "no_change";
    case Action::Message: return "message";
  }
  return "";
}

const char* kindBytes(Kind kind) {
  switch (kind) {
    case Kind::File: return "file";
    case Kind::Directory: return "directory";
    case Kind::Symlink: return "symlink";
    case Kind::Device: return "device";
    case Kind::Special: return "special";
    case Kind::Unknown: return "unknown";
  }
  return "";
}

QString normalized(const QString& path) {
  QString result = path;
  while (result.endsWith('/')) result.chop(1);
  return result;
}

// Walk every metadata entry once and accumulate its size into each ancestor.
// The old code scanned the entire metadata table for every deleted directory,
// which was O(deletes * metadata) on a half-million-row comparison.
QHash<QString, std::int64_t> buildDescendantSizes(
    const DestinationMetadata& metadata) {
  QHash<QString, std::int64_t> sums;
  for (auto it = metadata.cbegin(); it != metadata.cend(); ++it) {
    const std::int64_t size = it.value().first.value_or(0);
    QString path = normalized(it.key());
    int slash = path.lastIndexOf('/');
    while (slash >= 0) {
      const QString ancestor = path.left(slash);
      sums[ancestor] += size;
      if (slash == 0) break;
      slash = path.lastIndexOf('/', slash - 1);
    }
  }
  return sums;
}

std::int64_t destinationSubtreeSize(
    const QString& path, Kind kind, const DestinationMetadata& metadata,
    const QHash<QString, std::int64_t>& descendantSizes) {
  const QString clean = normalized(path);
  const auto own = metadata.value(clean).first;
  if (kind != Kind::Directory) return own.value_or(0);
  const std::int64_t sum = descendantSizes.value(clean, 0);
  if (sum > 0) return sum;
  return own.value_or(0);
}

QString patternFor(const PlanItem& item) {
  const QString path = item.path.trimmed();
  return QStringLiteral("/") + path +
         (item.kind == Kind::Directory ? QStringLiteral("/***") : QString());
}

}  // namespace

QString actionName(Action action) {
  switch (action) {
    case Action::Create: return QStringLiteral("create");
    case Action::UpdateContent: return QStringLiteral("update_content");
    case Action::UpdateMetadata: return QStringLiteral("update_metadata");
    case Action::Delete: return QStringLiteral("delete");
    case Action::DestinationOnly: return QStringLiteral("destination_only");
    case Action::NoChange: return QStringLiteral("no_change");
    case Action::Message: return QStringLiteral("message");
  }
  return {};
}

QString kindName(Kind kind) {
  switch (kind) {
    case Kind::File: return QStringLiteral("file");
    case Kind::Directory: return QStringLiteral("directory");
    case Kind::Symlink: return QStringLiteral("symlink");
    case Kind::Device: return QStringLiteral("device");
    case Kind::Special: return QStringLiteral("special");
    case Kind::Unknown: return QStringLiteral("unknown");
  }
  return {};
}

QString PlanItem::identity() const {
  return path + QChar('\x1f') + actionName(comparisonAction) +
         QChar('\x1f') + kindName(kind);
}

QVector<PlanItem> ExecutionPlan::includedItems() const {
  QVector<PlanItem> result;
  for (const PlanItem& item : items) {
    if (item.included) result.append(item);
  }
  return result;
}

QString planItemsFingerprint(const QVector<PlanItem>& items) {
  // Feed the hash incrementally; the bytes are the same as the single
  // concatenated payload this used to build.
  QCryptographicHash hash(QCryptographicHash::Sha256);
  QByteArray chunk;
  chunk.reserve(1 << 16);
  for (const PlanItem& item : items) {
    chunk += item.path.toUtf8();
    chunk += actionBytes(item.action);
    chunk += kindBytes(item.kind);
    chunk += item.included ? '1' : '0';
    if (item.syntheticDelete) chunk += 'D';
    if (chunk.size() >= (1 << 16)) {
      hash.addData(chunk);
      chunk.clear();
    }
  }
  hash.addData(chunk);
  return QString::fromLatin1(hash.result().toHex());
}

QString decisionSignature(const Decisions& decisions) {
  QString payload;
  const auto items = decisions.explicitItems();
  for (const auto& item : items) {
    payload += item.first;
    payload += QChar('=');
    payload += QString::number(static_cast<int>(item.second));
    payload += QChar('\n');
  }
  return hashHex(payload.toUtf8());
}

QString comparisonSignature(const QVector<Change>& changes,
                            const QSet<QString>& extraPaths) {
  std::uint32_t accumulator = 0;
  int count = 0;
  QByteArray key;
  for (const Change& change : changes) {
    if (!Decisions::selectable(change) &&
        (extraPaths.isEmpty() || !extraPaths.contains(normalized(change.path)))) {
      continue;
    }
    key = normalized(change.path).toUtf8();
    key += '\0';
    key += actionBytes(change.action);
    key += '\0';
    key += kindBytes(change.kind);
    key += '\0';
    accumulator ^= crc32(key);
    ++count;
  }
  return QString::number(count) + ':' +
         QString::number(accumulator, 16).rightJustified(8, '0');
}

ExecutionPlan buildExecutionPlan(const SyncProfile& profile,
                                 const QVector<Change>& changes,
                                 const Decisions& decisions,
                                 const DestinationMetadata& metadata,
                                 bool computeSignatures) {
  ExecutionPlan plan;
  const bool hasExplicit = decisions.hasExplicit();
  QHash<QString, Kind> deleteKinds;
  QSet<QString> deletePaths;
  QHash<QString, std::int64_t> deleteSizes;

  // One pass: resolve each decision and accumulate items and summary counts.
  for (const Change& change : changes) {
    const Action action = change.action;
    std::optional<Decision> decision;
    if (hasExplicit) decision = decisions.effective(change);
    const bool deleteDecision = decision == Decision::Delete;
    if ((action == Action::NoChange || action == Action::Message) &&
        !deleteDecision) {
      continue;
    }
    const QString clean = normalized(change.path);
    PlanItem item;
    item.comparisonAction = action;
    item.kind = change.kind;
    item.size = change.size;
    if (deleteDecision) {
      item.included = true;
      item.action = Action::Delete;
    } else {
      item.included = hasExplicit ? *decision != Decision::Exclude
                                  : action != Action::DestinationOnly;
      item.action = (action == Action::DestinationOnly && item.included)
                        ? Action::Delete
                        : action;
    }
    item.destructive = item.included && item.action == Action::Delete;

    // A Delete decision on a non-delete row becomes a synthetic deletion.
    item.syntheticDelete = deleteDecision && action != Action::Delete;
    item.path = clean;
    plan.items.append(item);

    if (item.included) {
      ++plan.summary.included;
      if (item.destructive) ++plan.summary.destructive;
      const std::int64_t size = item.size.value_or(0);
      plan.summary.includedSize += size;
      if (item.action == Action::Create || item.action == Action::UpdateContent) {
        plan.summary.totalSize += size;
      }
      switch (item.action) {
        case Action::Create: ++plan.summary.creates; break;
        case Action::UpdateContent: ++plan.summary.updates; break;
        case Action::UpdateMetadata: ++plan.summary.metadata; break;
        case Action::Delete:
          ++plan.summary.deletions;
          deletePaths.insert(clean);
          deleteKinds.insert(clean, change.kind);
          // Rsync deletion records carry no size; keep what was reported so a
          // missing destination listing does not make the deletion 0 B.
          if (const std::int64_t reported =
                  change.destinationSize.value_or(change.size.value_or(0));
              reported > 0) {
            deleteSizes.insert(clean, reported);
          }
          break;
        default: break;
      }
    } else if (action == Action::DestinationOnly) {
      ++plan.summary.retainedDestinationOnly;
    } else {
      ++plan.summary.excluded;
    }
  }

  // Count deleted bytes once per top-level deleted subtree. Without
  // destination metadata for it, a subtree counts the sizes reported on its
  // deletions (qpy's deleted_size fallback; nested deleted folders included).
  const QHash<QString, std::int64_t> descendantSizes =
      buildDescendantSizes(metadata);
  QHash<QString, std::int64_t> reportedBelow;
  for (auto it = deleteSizes.cbegin(); it != deleteSizes.cend(); ++it) {
    QString top = it.key();
    QString parent = top.section('/', 0, -2);
    while (!parent.isEmpty()) {
      if (deletePaths.contains(parent)) top = parent;
      parent = parent.section('/', 0, -2);
    }
    reportedBelow[top] += it.value();
  }
  for (const QString& path : deletePaths) {
    bool hasDeleteAncestor = false;
    QString parent = path.section('/', 0, -2);
    while (!parent.isEmpty()) {
      if (deletePaths.contains(parent)) {
        hasDeleteAncestor = true;
        break;
      }
      parent = parent.section('/', 0, -2);
    }
    if (!hasDeleteAncestor) {
      const std::int64_t listed = destinationSubtreeSize(
          path, deleteKinds.value(path, Kind::File), metadata, descendantSizes);
      plan.summary.deletedSize += listed > 0 ? listed : reportedBelow.value(path, 0);
    }
  }

  plan.summary.modified = decisions.modifiedCount(changes);
  plan.summary.backupEnabled = !profile.backup.directory.isEmpty();

  // Signatures let verify/sync detect stale plans.
  if (computeSignatures) {
    plan.itemsFingerprint = planItemsFingerprint(plan.items);
    plan.decisionSignature = decisionSignature(decisions);
    QSet<QString> syntheticPaths;
    for (const PlanItem& item : plan.items) {
      if (item.syntheticDelete) syntheticPaths.insert(item.path);
    }
    plan.comparisonSignature = comparisonSignature(changes, syntheticPaths);
  }
  plan.profileFingerprint = profile.fingerprint();
  plan.deletes = profile.transfer.mirrorEnabled();
  plan.sourceOperand = profile.source.rsyncOperand();
  plan.destinationOperand = profile.destination.rsyncOperand();
  return plan;
}

PlanSummary buildPlanSummary(const SyncProfile& profile,
                             const QVector<Change>& changes,
                             const Decisions& decisions) {
  PlanSummary summary;
  const bool hasExplicit = decisions.hasExplicit();
  for (const Change& change : changes) {
    const Action action = change.action;
    std::optional<Decision> decision;
    if (hasExplicit) decision = decisions.effective(change);
    const bool deleteDecision = decision == Decision::Delete;
    if ((action == Action::NoChange || action == Action::Message) &&
        !deleteDecision) {
      continue;
    }
    Action effective;
    bool included;
    if (deleteDecision) {
      included = true;
      effective = Action::Delete;
    } else {
      included = hasExplicit ? *decision != Decision::Exclude
                             : action != Action::DestinationOnly;
      effective = (action == Action::DestinationOnly && included)
                      ? Action::Delete : action;
    }
    if (!included) {
      if (action == Action::DestinationOnly) ++summary.retainedDestinationOnly;
      else ++summary.excluded;
      continue;
    }
    ++summary.included;
    if (effective == Action::Delete) ++summary.destructive;
    const std::int64_t size = change.size.value_or(0);
    summary.includedSize += size;
    if (effective == Action::Create || effective == Action::UpdateContent) {
      summary.totalSize += size;
    }
    switch (effective) {
      case Action::Create: ++summary.creates; break;
      case Action::UpdateContent: ++summary.updates; break;
      case Action::UpdateMetadata: ++summary.metadata; break;
      case Action::Delete: ++summary.deletions; break;
      default: break;
    }
  }
  summary.modified = decisions.modifiedCount(changes);
  summary.backupEnabled = !profile.backup.directory.isEmpty();
  return summary;
}

QStringList decisionFilterLines(const ExecutionPlan& plan) {
  QStringList lines;
  // Sender-side deletes lead: rsync evaluates filter rules first-match-wins.
  for (const PlanItem& item : plan.items) {
    if (!item.syntheticDelete) continue;
    const QString path = item.path.trimmed();
    lines << QStringLiteral("-s /") + path +
                 (item.kind == Kind::Directory ? QStringLiteral("/")
                                               : QString());
  }

  // Pass 2: collect excluded directories and the includes nested below them.
  QSet<QString> excludedDirectories;
  for (const PlanItem& item : plan.items) {
    if (!item.included && item.kind == Kind::Directory) {
      excludedDirectories.insert(item.path.trimmed());
    }
  }
  QVector<PlanItem> includedOverrides;
  for (const PlanItem& item : plan.items) {
    if (!item.included) continue;
    const QStringList parts = item.path.trimmed().split('/');
    for (int position = 1; position < parts.size(); ++position) {
      if (excludedDirectories.contains(
              QStringList(parts.mid(0, position)).join('/'))) {
        includedOverrides.append(item);
        break;
      }
    }
  }

  // Pass 3: traversal rules reopen those folders for the include overrides.
  QSet<QString> traversal;
  for (const PlanItem& item : includedOverrides) {
    const QStringList parts = item.path.trimmed().split('/');
    for (int position = 1; position < parts.size(); ++position) {
      traversal.insert('/' + QStringList(parts.mid(0, position)).join('/') + '/');
    }
  }
  QStringList sortedTraversal = traversal.values();
  sortedTraversal.sort();
  // In a merge file every line is a complete rule; a bare "/dir/" is
  // "Unknown filter rule" and rsync stops with a syntax error.
  for (const QString& folder : sortedTraversal) {
    lines << QStringLiteral("+ ") + folder;
  }
  for (const PlanItem& item : includedOverrides) {
    lines << QStringLiteral("+ ") + patternFor(item);
  }

  // Pass 4: one wildcard rule per excluded directory. Writing a rule for
  // every descendant made rsync match each file against tens of thousands
  // of patterns when a large folder was excluded; the directory wildcard
  // covers the same tree in one line. Included overrides were emitted above
  // and still win because rsync uses first-match-wins.
  QStringList sortedExcluded = excludedDirectories.values();
  sortedExcluded.sort();
  QSet<QString> topLevelExcluded;
  for (const QString& path : sortedExcluded) {
    const QString parent = path.section(QLatin1Char('/'), 0, -2);
    if (parent.isEmpty() || !excludedDirectories.contains(parent)) {
      topLevelExcluded.insert(path);
    }
  }
  QStringList sortedTopLevel = topLevelExcluded.values();
  sortedTopLevel.sort();
  const auto under = [](const QString& path, const QString& folder) {
    return path == folder || path.startsWith(folder + QLatin1Char('/'));
  };
  // Do not let a broad protect rule hide an explicitly included deletion
  // (for example, an included destination-only item nested in the folder).
  // Such a folder keeps the per-item rules; ordinary include overrides are
  // still safe because the directory wildcard only protects from deletion.
  QSet<QString> optimizedExcluded;
  for (const QString& folder : sortedTopLevel) {
    bool includedDeletion = false;
    for (const PlanItem& item : plan.items) {
      if (!item.included || !under(item.path.trimmed(), folder)) continue;
      if (item.action == Action::Delete ||
          item.action == Action::DestinationOnly) {
        includedDeletion = true;
        break;
      }
    }
    if (!includedDeletion) optimizedExcluded.insert(folder);
  }
  QStringList sortedOptimized = optimizedExcluded.values();
  sortedOptimized.sort();
  for (const QString& folder : sortedOptimized) {
    bool needsRule = false;
    bool needsProtection = false;
    for (const PlanItem& item : plan.items) {
      if (item.included || !under(item.path.trimmed(), folder)) continue;
      if (!plan.deletes && item.action == Action::DestinationOnly) continue;
      needsRule = true;
      if (item.action == Action::Delete ||
          item.action == Action::DestinationOnly) {
        needsProtection = true;
      }
    }
    if (!needsRule) continue;
    if (needsProtection) lines << QStringLiteral("P /") + folder +
                                      QStringLiteral("/***");
    lines << QStringLiteral("- /") + folder + QStringLiteral("/***");
  }

  // Pass 5: protect and exclude the remaining individual items. Items under
  // an excluded directory are already covered by its wildcard rule.
  // Without deletion (Update, New only) a destination-only item is never
  // touched, so it needs no rule.
  for (const PlanItem& item : plan.items) {
    if (item.included) continue;
    if (!plan.deletes && item.action == Action::DestinationOnly) continue;
    const QString path = item.path.trimmed();
    bool covered = false;
    for (const QString& folder : sortedOptimized) {
      if (under(path, folder)) {
        covered = true;
        break;
      }
    }
    if (covered) continue;
    if (item.action == Action::Delete || item.action == Action::DestinationOnly) {
      lines << QStringLiteral("P ") + patternFor(item);
    }
    lines << QStringLiteral("- ") + patternFor(item);
  }
  return lines;
}

QString decisionFilterText(const ExecutionPlan& plan) {
  return decisionFilterLines(plan).join('\n');
}

VerificationLists planVerificationLists(const ExecutionPlan& plan,
                                        const QVector<Change>& changes,
                                        const Decisions* decisions) {
  VerificationLists lists;
  for (const PlanItem& item : plan.items) {
    if (!item.included) continue;
    lists.expected << item.path + QChar('\x1f') + actionName(item.action) +
                          QChar('\x1f') + kindName(item.kind);
  }
  for (const Change& change : changes) {
    if (change.action == Action::NoChange || change.action == Action::Message ||
        change.action == Action::DestinationOnly) {
      continue;
    }
    if (decisions != nullptr &&
        decisions->inherited(change.path) == Decision::Exclude) {
      continue;
    }
    lists.actual << normalized(change.path) + QChar('\x1f') +
                        actionName(change.action) + QChar('\x1f') +
                        kindName(change.kind);
  }
  lists.expected.sort();
  lists.expected.removeDuplicates();
  lists.actual.sort();
  lists.actual.removeDuplicates();
  return lists;
}

PlanMismatch comparePlanToChanges(const ExecutionPlan& plan,
                                  const QVector<Change>& changes,
                                  const Decisions* decisions) {
  const VerificationLists lists = planVerificationLists(plan, changes, decisions);
  const QSet<QString> expected(lists.expected.cbegin(), lists.expected.cend());
  const QSet<QString> actual(lists.actual.cbegin(), lists.actual.cend());
  PlanMismatch result;
  // QSet::subtract mutates its receiver, so compare two independent copies.
  QSet<QString> missing = expected;
  missing.subtract(actual);
  QSet<QString> unexpected = actual;
  unexpected.subtract(expected);
  for (const QString& key : missing) result.missing << key;
  for (const QString& key : unexpected) result.unexpected << key;
  result.missing.sort();
  result.unexpected.sort();
  return result;
}

PlanFreshness checkPlanFreshness(const ExecutionPlan& plan,
                                 const SyncProfile& profile,
                                 const QVector<Change>& changes,
                                 const QString& signature) {
  PlanFreshness result;
  if (plan.profileFingerprint != profile.fingerprint()) {
    result.reasons << QStringLiteral("profile options changed");
  }
  if (plan.sourceOperand != profile.source.rsyncOperand()) {
    result.reasons << QStringLiteral("source endpoint changed");
  }
  if (plan.destinationOperand != profile.destination.rsyncOperand()) {
    result.reasons << QStringLiteral("destination endpoint changed");
  }
  if (!signature.isEmpty() && plan.decisionSignature != signature) {
    result.reasons << QStringLiteral("decisions changed");
  }

  QSet<QString> syntheticPaths;
  for (const PlanItem& item : plan.items) {
    if (item.syntheticDelete) syntheticPaths.insert(item.path);
  }
  const QString currentComparison = comparisonSignature(changes, syntheticPaths);
  if (plan.comparisonSignature.isEmpty() ||
      plan.comparisonSignature != currentComparison) {
    QSet<QString> existingPaths;
    for (const Change& change : changes) existingPaths.insert(normalized(change.path));
    QSet<QString> current;
    for (const Change& change : changes) {
      const QString path = normalized(change.path);
      if (Decisions::selectable(change) || syntheticPaths.contains(path)) {
        current.insert(path + QChar('\x1f') + actionName(change.action) +
                       QChar('\x1f') + kindName(change.kind));
      }
    }
    QSet<QString> planned;
    for (const PlanItem& item : plan.items) {
      if (!item.syntheticDelete || existingPaths.contains(item.path)) {
        planned.insert(item.identity());
      }
    }
    if (current != planned) result.reasons << QStringLiteral("comparison decisions changed");
  }
  result.fresh = result.reasons.isEmpty();
  return result;
}

}  // namespace qt_rsync::core
