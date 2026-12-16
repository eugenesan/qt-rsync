#include "ui/OverviewPane.h"

#include "core/Perf.h"

#include <QApplication>
#include <QContextMenuEvent>
#include <QHeaderView>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QResizeEvent>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QTreeView>

#include <functional>
#include <QVBoxLayout>

#include "core/Filter.h"
#include "ui/Icons.h"

namespace qt_rsync::ui {
namespace {

class OverviewTree : public QTreeView {
 public:
  explicit OverviewTree(QWidget* parent = nullptr) : QTreeView(parent) {}

  std::function<void(const QString&)> jumpCallback;
  std::function<void(const QString&)> excludeCallback;
  std::function<void(const QString&, const QPoint&)> contextCallback;

  QRect jumpRect(const QModelIndex& index) const {
    const QRect row = visualRect(index);
    return QRect(2, row.top() + 4, 14, qMax(0, row.height() - 8));
  }

 protected:
  void drawBranches(QPainter* painter, const QRect& rect,
                    const QModelIndex& index) const override {
    QTreeView::drawBranches(painter, rect, index);
    const QString path = index.data(Qt::UserRole).toString();
    if (path.isEmpty()) return;
    const QIcon icon = icons::toolbarIcon(QStringLiteral("go-jump"));
    if (icon.isNull()) return;
    QRect target = jumpRect(index);
    target.moveLeft(rect.left() + 2);
    icon.paint(painter, target, Qt::AlignCenter, QIcon::Normal, QIcon::Off);
  }

  void mousePressEvent(QMouseEvent* event) override {
    const QModelIndex index = indexAt(event->pos());
    if (index.isValid() && !index.data(Qt::UserRole).toString().isEmpty() &&
        jumpRect(index).contains(event->pos())) {
      if (jumpCallback) jumpCallback(index.data(Qt::UserRole).toString());
      event->accept();
      return;
    }
    QTreeView::mousePressEvent(event);
  }

  void mouseMoveEvent(QMouseEvent* event) override {
    const QModelIndex index = indexAt(event->pos());
    const bool overJump =
        index.isValid() && !index.data(Qt::UserRole).toString().isEmpty() &&
        jumpRect(index).contains(event->pos());
    setCursor(overJump ? Qt::PointingHandCursor : Qt::ArrowCursor);
    QTreeView::mouseMoveEvent(event);
  }

  void keyPressEvent(QKeyEvent* event) override {
    if (event->key() == Qt::Key_Space && excludeCallback) {
      const QString path = currentIndex().data(Qt::UserRole).toString();
      if (!path.isEmpty()) {
        excludeCallback(path);
        event->accept();
        return;
      }
    }
    QTreeView::keyPressEvent(event);
  }

  void contextMenuEvent(QContextMenuEvent* event) override {
    const QModelIndex index = indexAt(event->pos());
    const QString path = index.data(Qt::UserRole).toString();
    if (!path.isEmpty() && contextCallback) {
      contextCallback(path, event->globalPos());
      event->accept();
      return;
    }
    QTreeView::contextMenuEvent(event);
  }
};

class ShareDelegate : public QStyledItemDelegate {
 public:
  using QStyledItemDelegate::QStyledItemDelegate;

  void paint(QPainter* painter, const QStyleOptionViewItem& option,
             const QModelIndex& index) const override {
    if (index.column() != 1) {
      QStyledItemDelegate::paint(painter, option, index);
      return;
    }
    QStyleOptionViewItem blank(option);
    initStyleOption(&blank, index);
    blank.text.clear();
    blank.icon = QIcon();
    const QWidget* widget = blank.widget;
    QStyle* style = widget != nullptr ? widget->style() : QApplication::style();
    style->drawPrimitive(QStyle::PE_PanelItemViewItem, &blank, painter, widget);

    const double share = index.data(Qt::UserRole + 20).toDouble();
    if (share > 0.0) {
      QColor colour(QStringLiteral("#0891B2"));
      colour.setAlpha(110);
      painter->fillRect(option.rect.left(), option.rect.top(),
                        static_cast<int>(option.rect.width() * qMin(1.0, share)),
                        option.rect.height(), colour);
    }
    painter->save();
    painter->setPen(option.state & QStyle::State_Selected
                        ? option.palette.color(QPalette::HighlightedText)
                        : option.palette.color(QPalette::Text));
    painter->drawText(option.rect.adjusted(4, 0, -4, 0),
                      Qt::AlignLeft | Qt::AlignVCenter,
                      index.data(Qt::DisplayRole).toString());
    painter->restore();
  }
};

// Draws a size's unit in italic when the setting is on: the Size column,
// and the Δ size inside the Total root row's label. Everything else
// falls back to the default delegate.
class SizeUnitDelegate : public QStyledItemDelegate {
 public:
  using QStyledItemDelegate::QStyledItemDelegate;

  void paint(QPainter* painter, const QStyleOptionViewItem& option,
             const QModelIndex& index) const override {
    const QString text = index.data(Qt::DisplayRole).toString();
    QString numberPart;
    QString unitPart;
    const bool totalRow =
        index.column() == 0 && !index.parent().isValid() &&
        text.startsWith(QLatin1String("Total - Δ "));
    if (!model::sizeFormatSettings().italicUnits ||
        !(index.column() == 3 || totalRow) ||
        !model::splitSizeUnit(text, &numberPart, &unitPart)) {
      QStyledItemDelegate::paint(painter, option, index);
      return;
    }
    QStyleOptionViewItem blank(option);
    initStyleOption(&blank, index);
    blank.text.clear();
    blank.icon = QIcon();
    const QWidget* widget = blank.widget;
    QStyle* style = widget != nullptr ? widget->style() : QApplication::style();
    style->drawPrimitive(QStyle::PE_PanelItemViewItem, &blank, painter, widget);
    painter->save();
    painter->setPen(option.state & QStyle::State_Selected
                        ? option.palette.color(QPalette::HighlightedText)
                        : option.palette.color(QPalette::Text));
    const QRect area = option.rect.adjusted(4, 0, -4, 0);
    painter->setFont(option.font);
    painter->drawText(area, Qt::AlignLeft | Qt::AlignVCenter, numberPart);
    QFont italic = option.font;
    italic.setItalic(true);
    painter->setFont(italic);
    QRect unitRect = area;
    unitRect.setLeft(area.left() +
                     QFontMetrics(option.font).horizontalAdvance(numberPart));
    painter->drawText(unitRect, Qt::AlignLeft | Qt::AlignVCenter, unitPart);
    painter->restore();
  }
};

}  // namespace

OverviewPane::OverviewPane(QWidget* parent)
    : QWidget(parent), tree_(new OverviewTree(this)),
      model_(new model::OverviewModel(this)), stats_(new StatsBar(this)) {
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  auto* overviewTree = static_cast<OverviewTree*>(tree_);
  overviewTree->jumpCallback = [this](const QString& path) {
    emit folderActivated(path);
  };
  overviewTree->excludeCallback = [this](const QString& path) {
    emit excludeRequested(path);
  };
  overviewTree->contextCallback = [this](const QString& path,
                                          const QPoint& globalPosition) {
    showFolderMenu(path, globalPosition);
  };
  tree_->setModel(model_);
  tree_->setUniformRowHeights(true);
  tree_->setAlternatingRowColors(true);
  tree_->setRootIsDecorated(true);
  tree_->setSortingEnabled(true);
  // Share is the default order; its indicator is shown on the Share header.
  tree_->sortByColumn(1, Qt::DescendingOrder);
  tree_->setItemDelegateForColumn(1, new ShareDelegate(tree_));
  tree_->setItemDelegateForColumn(3, new SizeUnitDelegate(tree_));
  tree_->setItemDelegateForColumn(0, new SizeUnitDelegate(tree_));
  tree_->header()->setStretchLastSection(false);
  tree_->header()->setSectionsClickable(true);
  tree_->header()->setSortIndicatorShown(true);
  tree_->header()->setDefaultAlignment(Qt::AlignHCenter);
  // All columns stay user-resizable (Interactive). The item column is
  // fitted to the remaining width once laid out and absorbs later tree
  // resizes (see eventFilter), so Share/Items/Size keep chosen widths.
  tree_->header()->setMinimumSectionSize(36);
  for (int column = 0; column <= 3; ++column) {
    tree_->header()->setSectionResizeMode(column, QHeaderView::Interactive);
  }
  tree_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  tree_->header()->setFixedHeight(qMax(16, tree_->fontMetrics().height() + 2));
  tree_->header()->resizeSection(0, 260);
  tree_->header()->resizeSection(1, 96);
  tree_->header()->resizeSection(2, 64);
  tree_->header()->resizeSection(3, 84);
  tree_->installEventFilter(this);
  QTimer::singleShot(0, this, [this]() {
    QHeaderView* header = tree_->header();
    const int fixed =
        header->sectionSize(1) + header->sectionSize(2) + header->sectionSize(3);
    header->resizeSection(0, qMax(120, header->width() - fixed));
    lastTreeWidth_ = tree_->width();
  });
  layout->addWidget(tree_);
  layout->addWidget(stats_);
}

QList<int> OverviewPane::columnWidths() const {
  QList<int> widths;
  for (int column = 0; column < 4; ++column) {
    widths.append(tree_->header()->sectionSize(column));
  }
  return widths;
}

void OverviewPane::setColumnWidths(const QList<int>& widths) {
  for (int column = 0; column < widths.size() && column < 4; ++column) {
    if (widths.at(column) > 0) {
      tree_->header()->resizeSection(column, widths.at(column));
    }
  }
}

void OverviewPane::setActionColours(const QVector<QString>& colours) {
  stats_->setActionColours(colours);
}

bool OverviewPane::eventFilter(QObject* watched, QEvent* event) {
  if (watched == tree_ && event->type() == QEvent::Resize) {
    const int width = static_cast<QResizeEvent*>(event)->size().width();
    const int old = lastTreeWidth_;
    lastTreeWidth_ = width;
    if (old > 0 && width != old) {
      QHeaderView* header = tree_->header();
      header->resizeSection(
          0, qMax(100, header->sectionSize(0) + width - old));
    }
    return false;
  }
  return QWidget::eventFilter(watched, event);
}

void OverviewPane::showFolderMenu(const QString& path,
                                  const QPoint& globalPosition) {
  QMenu menu(this);
  QAction* heading = menu.addAction(path);
  heading->setEnabled(false);
  menu.addSeparator();
  QAction* exclude = menu.addAction(QStringLiteral("Exclude Folder\tSpace"));
  QAction* restore = menu.addAction(QStringLiteral("Restore Folder"));
  menu.addSeparator();
  // Overview rows with a path are always folders, so each can become a new
  // endpoint (as in the comparison's context menu and qpy's overview).
  QAction* useAsLocation =
      menu.addAction(QStringLiteral("Use as Source/Destination..."));
  menu.addSeparator();
  QMenu* filterMenu = menu.addMenu(QStringLiteral("Exclude via Filter"));
  QVector<QPair<QAction*, QString>> filterActions;
  for (const core::FilterPhrase& phrase : core::phrasesFor(path, true)) {
    QAction* action = filterMenu->addAction(phrase.label);
    filterActions.append({action, phrase.pattern});
  }
  QAction* chosen = menu.exec(globalPosition);
  if (chosen == exclude) {
    emit excludeRequested(path);
  } else if (chosen == restore) {
    emit restoreRequested(path);
  } else if (chosen == useAsLocation) {
    emit useAsLocationRequested(path);
  } else {
    for (const auto& entry : filterActions) {
      if (entry.first == chosen) {
        emit filterRequested(entry.second, path);
        break;
      }
    }
  }
}

void OverviewPane::rebuild(const model::DataStore& store) {
  rebuild(store, false);
}

void OverviewPane::setSyncMode(const model::DataStore& store, bool sync) {
  if (syncMode_ == sync) return;
  syncMode_ = sync;
  rebuild(store, false);
}

void OverviewPane::rebuildForDecision(const model::DataStore& store) {
  // A decision does not change the folder hierarchy: recount in place so
  // the tree keeps its expanded folders and selection. The previous reset
  // re-expanded the folders remembered at the last full rebuild, which
  // collapsed anything the user had opened since then.
  core::ScopedPerf perf("ui.overviewRebuild");
  bool updated = false;
  {
    core::ScopedPerf phase("ui.overviewCounts");
    updated = model_->update_counts(store);
  }
  if (!updated) {
    rebuild(store, false);
    return;
  }
  const int sortSection = tree_->header()->sortIndicatorSection();
  if (sortSection >= 0) {
    core::ScopedPerf phase("ui.overviewSort");
    model_->sort(sortSection, tree_->header()->sortIndicatorOrder());
  }
  updateStats(store);
}

void OverviewPane::rebuild(const model::DataStore& store, bool reuseExpanded) {
  core::ScopedPerf perf("ui.overviewRebuild");
  // Remember which folders were open; a reset of the model collapses them.
  if (!firstBuild_ && !reuseExpanded) {
    expandedPaths_.clear();
    std::function<void(const QModelIndex&)> walk = [&](const QModelIndex& parent) {
      for (int row = 0; row < model_->rowCount(parent); ++row) {
        const QModelIndex index = model_->index(row, 0, parent);
        if (!index.isValid()) continue;
        if (tree_->isExpanded(index)) {
          expandedPaths_.insert(index.data(Qt::UserRole).toString());
        }
        walk(index);
      }
    };
    walk(QModelIndex());
  }

  // The overview still scans every data-store row; filtering happens inside
  // OverviewModel::build via counts_as_item. Folded compare rows stay in the
  // totals, like qpy's overview.
  const int sortSection = tree_->header()->sortIndicatorSection();
  const Qt::SortOrder sortOrder = tree_->header()->sortIndicatorOrder();
  {
    core::ScopedPerf phase("ui.overviewBuild");
    model_->build(store, syncMode_ ? model::OverviewModel::Sync
                                   : model::OverviewModel::Visual);
  }
  if (sortSection >= 0) {
    core::ScopedPerf phase("ui.overviewSort");
    model_->sort(sortSection, sortOrder);
  }
  core::ScopedPerf expandPhase("ui.overviewExpand");

  if (firstBuild_) {
    // Expand only the synthetic Total row; every real directory starts
    // collapsed, matching qpy's overview.
    const QModelIndex total = model_->index(0, 0);
    if (total.isValid()) tree_->setExpanded(total, true);
    firstBuild_ = false;
  } else {
    for (const QString& path : expandedPaths_) {
      const QModelIndex index = model_->index_for_path(path.toStdString());
      if (index.isValid()) tree_->setExpanded(index, true);
    }
  }

  updateStats(store);
}

void OverviewPane::updateStats(const model::DataStore& store) {
  core::ScopedPerf perf("ui.overviewStats");
  int creates = 0, updates = 0, metadata = 0, deletes = 0, kept = 0;
  long long createdSize = 0;
  long long updatedDelta = 0;  // sum of (new - old) over updated items
  long long metadataSize = 0;
  long long deletedSize = 0;
  long long keptSize = 0;
  // The same objects the tree counts: shown rows, excluded or not (collapsed
  // folders do not matter), in Visual mode; what Synchronize will do in Sync
  // mode.
  const int rows = static_cast<int>(store.paths.size());
  for (int id = 0; id < rows; ++id) {
    if (id < static_cast<int>(store.is_dir.size()) && store.is_dir[id]) continue;
    if (store.paths[id] == model::DataStore::root_path()) continue;
    int action = id < static_cast<int>(store.actions.size())
                     ? store.actions[id] : model::NoChange;
    if (syncMode_) {
      if (store.sync_class(id) != 1) continue;
    } else if (id >= static_cast<int>(store.shown.size()) || !store.shown[id]) {
      // Visual ignores decisions: an excluded row the list shows is counted,
      // so "Show only excluded" summarizes what is left out.
      continue;
    }
    if (id < static_cast<int>(store.decisions.size()) &&
        store.decisions[id] == model::DeleteRequest) {
      action = model::Delete;
    }
    const auto sourceSize = [&store, id]() {
      return id < static_cast<int>(store.sizes.size())
                 ? qMax(0LL, store.sizes[id])
                 : 0LL;
    };
    const auto destSize = [&store, id]() {
      return id < static_cast<int>(store.dest_sizes.size())
                 ? qMax(0LL, store.dest_sizes[id])
                 : 0LL;
    };
    if (action == model::Create) {
      ++creates;
      createdSize += sourceSize();
    } else if (action == model::Update) {
      ++updates;
      updatedDelta += sourceSize() - destSize();
    } else if (action == model::Metadata) {
      ++metadata;
      metadataSize += sourceSize();
    } else if (action == model::Delete) {
      ++deletes;
      deletedSize += destSize();
    } else if (action == model::DestOnly) {
      ++kept;
      keptSize += destSize();
    }
  }
  const auto formatSize = [](long long bytes) {
    return model::qpy_format_size_ui_rich(qMax(0LL, bytes));
  };
  const auto formatSigned = [](long long bytes) {
    return model::qpy_format_size_signed_ui_rich(bytes);
  };
  // Signs (add/remove) belong to the size, not the count; the signed
  // formatter omits the sign for a zero size.
  stats_->setEntries({
      {QStringLiteral("%1 %2").arg(creates).arg(formatSigned(createdSize)),
       QStringLiteral("#208020")},
      {QStringLiteral("%1 %2").arg(updates).arg(formatSigned(updatedDelta)),
       QStringLiteral("#eab308")},
      {QStringLiteral("%1 %2").arg(metadata).arg(formatSize(metadataSize)),
       QStringLiteral("#7c3aed")},
      {QStringLiteral("%1 %2").arg(deletes).arg(formatSigned(-deletedSize)),
       QStringLiteral("#ef4444")},
      {QStringLiteral("%1 %2").arg(kept).arg(formatSize(keptSize)),
       QStringLiteral("#a05020")},
  });
  // Net change of the destination's total size if the counted items are
  // applied: new items add their size, deleted items free theirs, and
  // updated items contribute the growth of their new version. Shown in
  // the overview tree's Total root row.
  const long long changeSize = createdSize - deletedSize + updatedDelta;
  model_->setChangeSize(changeSize);

}

void OverviewPane::refreshStats(const model::DataStore& store) {
  updateStats(store);
}

}  // namespace qt_rsync::ui
