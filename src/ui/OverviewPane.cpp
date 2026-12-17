#include "ui/OverviewPane.h"

#include "core/Perf.h"

#include <QApplication>
#include <QClipboard>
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

class OverviewContextMenu : public QMenu {
 public:
  using QMenu::QMenu;

  void bindKey(int key, QAction* action) { actions_.insert(key, action); }

 protected:
  void keyPressEvent(QKeyEvent* event) override {
    if (event->key() == Qt::Key_Escape) {
      close();
      event->accept();
      return;
    }
    const auto found = actions_.constFind(event->key());
    if (found != actions_.cend() && found.value() != nullptr &&
        found.value()->isEnabled()) {
      QAction* action = found.value();
      if (action->menu() != nullptr) {
        setActiveAction(action);
        QKeyEvent right(QEvent::KeyPress, Qt::Key_Right, Qt::NoModifier);
        QMenu::keyPressEvent(&right);
      } else {
        action->trigger();
        close();
      }
      event->accept();
      return;
    }
    QMenu::keyPressEvent(event);
  }

 private:
  QHash<int, QAction*> actions_;
};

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
    if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) &&
        contextCallback) {
      const QModelIndex index = currentIndex();
      const QString path = index.data(Qt::UserRole).toString();
      if (index.isValid() && !path.isEmpty()) {
        const QRect row = visualRect(index);
        contextCallback(path, viewport()->mapToGlobal(row.center()));
        event->accept();
        return;
      }
    }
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

// Draws a size's unit in italic when the setting is on: the Size and Delta
// columns. Everything else falls back to the default delegate.
class SizeUnitDelegate : public QStyledItemDelegate {
 public:
  using QStyledItemDelegate::QStyledItemDelegate;

  void paint(QPainter* painter, const QStyleOptionViewItem& option,
             const QModelIndex& index) const override {
    const QString text = index.data(Qt::DisplayRole).toString();
    QString numberPart;
    QString unitPart;
    if (!model::sizeFormatSettings().italicUnits ||
        !(index.column() == 3 || index.column() == 4) ||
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
  tree_->setItemDelegateForColumn(4, new SizeUnitDelegate(tree_));
  tree_->header()->setStretchLastSection(false);
  tree_->header()->setSectionsClickable(true);
  tree_->header()->setSortIndicatorShown(true);
  tree_->header()->setDefaultAlignment(Qt::AlignHCenter);
  // All columns stay user-resizable (Interactive). The item column is
  // fitted to the remaining width once laid out and absorbs later tree
  // resizes (see eventFilter), so Share/Items/Size keep chosen widths.
  tree_->header()->setMinimumSectionSize(36);
  for (int column = 0; column <= 4; ++column) {
    tree_->header()->setSectionResizeMode(column, QHeaderView::Interactive);
  }
  tree_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  tree_->header()->setFixedHeight(qMax(16, tree_->fontMetrics().height() + 2));
  tree_->header()->resizeSection(0, 260);
  tree_->header()->resizeSection(1, 96);
  tree_->header()->resizeSection(2, 64);
  tree_->header()->resizeSection(3, 84);
  tree_->header()->resizeSection(4, 96);
  tree_->header()->setContextMenuPolicy(Qt::CustomContextMenu);
  connect(tree_->header(), &QHeaderView::customContextMenuRequested, this,
          [this](const QPoint& position) {
            showHeaderMenu(tree_->header()->mapToGlobal(position));
          });
  connect(tree_->header(), &QHeaderView::sectionResized, this,
          [this](int, int, int) {
            if (!fittingColumns_) fitColumns();
          });
  connect(tree_->header(), &QHeaderView::geometriesChanged, this,
          [this]() {
            if (!fittingColumns_) fitColumns();
          });
  connect(tree_, &QTreeView::expanded, this, [this](const QModelIndex& index) {
    const QString path = index.data(Qt::UserRole).toString();
    if (rebuildingExpansion_) return;
    if (!path.isEmpty()) expandedPaths_.insert(path);
    const int column = tree_->header()->sortIndicatorSection();
    if (column >= 0) {
      model_->sortSubtree(index, column,
                          tree_->header()->sortIndicatorOrder());
    }
  });
  connect(tree_, &QTreeView::collapsed, this, [this](const QModelIndex& index) {
    if (rebuildingExpansion_) return;
    const QString path = index.data(Qt::UserRole).toString();
    if (!path.isEmpty()) expandedPaths_.remove(path);
  });
  connect(tree_->header(), &QHeaderView::sortIndicatorChanged, this,
          [this](int column, Qt::SortOrder order) {
            if (!rebuildingExpansion_ && column >= 0) {
              sortExpandedFolders(column, order);
            }
          });
  connect(tree_->header(), &QHeaderView::sectionClicked, this,
          [this](int section) {
            // The Delta column reads naturally largest positive to largest
            // negative on the first click.
            if (section == 4 && lastSortSection_ != 4) {
              tree_->header()->setSortIndicator(4, Qt::DescendingOrder);
            }
            lastSortSection_ = section;
          });
  tree_->installEventFilter(this);
  QTimer::singleShot(0, this, [this]() {
    fitColumns();
    lastTreeWidth_ = tree_->width();
  });
  layout->addWidget(tree_);
  layout->addWidget(stats_);
}

QList<int> OverviewPane::columnWidths() const {
  QList<int> widths;
  for (int column = 0; column < 5; ++column) {
    widths.append(tree_->header()->sectionSize(column));
  }
  return widths;
}

void OverviewPane::setColumnWidths(const QList<int>& widths) {
  fittingColumns_ = true;
  for (int column = 0; column < widths.size() && column < 5; ++column) {
    if (widths.at(column) > 0) {
      tree_->header()->resizeSection(column, widths.at(column));
    }
  }
  fittingColumns_ = false;
  fitColumns();
}

OverviewPane::~OverviewPane() { disposing_ = true; }

void OverviewPane::fitColumns() {
  if (disposing_ || fittingColumns_ || tree_ == nullptr) return;
  QHeaderView* header = tree_->header();
  fittingColumns_ = true;
  int flexible = !header->isSectionHidden(0) ? 0 : -1;
  if (flexible < 0) {
    for (int column = 4; column >= 0; --column) {
      if (!header->isSectionHidden(column)) {
        flexible = column;
        break;
      }
    }
  }
  if (flexible >= 0) {
    int fixed = 0;
    for (int column = 0; column < 5; ++column) {
      if (column != flexible && !header->isSectionHidden(column)) {
        fixed += header->sectionSize(column);
      }
    }
    const int available = tree_->viewport()->width();
    const int width =
        qMax(header->minimumSectionSize(), available - fixed);
    if (header->sectionSize(flexible) != width) {
      header->resizeSection(flexible, width);
    }
  }
  fittingColumns_ = false;
}

void OverviewPane::sortExpandedFolders(int column, Qt::SortOrder order) {
  if (model_ == nullptr || tree_ == nullptr || column < 0) return;
  QStringList paths;
  paths.reserve(expandedPaths_.size());
  for (const QString& path : std::as_const(expandedPaths_)) {
    if (!path.isEmpty()) paths.append(path);
  }
  // Parents before children: sorting a parent first also moves its
  // descendants' rows, and index_for_path resolves the final rows.
  std::sort(paths.begin(), paths.end(), [](const QString& a, const QString& b) {
    const int depthA = a.count(QLatin1Char('/'));
    const int depthB = b.count(QLatin1Char('/'));
    if (depthA != depthB) return depthA < depthB;
    return a < b;
  });
  for (const QString& path : std::as_const(paths)) {
    const QModelIndex index = model_->index_for_path(path.toStdString());
    if (index.isValid() && tree_->isExpanded(index)) {
      model_->sortSubtree(index, column, order);
    }
  }
}

void OverviewPane::setActionColours(const QVector<QString>& colours) {
  stats_->setActionColours(colours);
}

bool OverviewPane::eventFilter(QObject* watched, QEvent* event) {
  if (disposing_) return false;
  if (watched == tree_ && event->type() == QEvent::Resize) {
    const int width = static_cast<QResizeEvent*>(event)->size().width();
    const int old = lastTreeWidth_;
    lastTreeWidth_ = width;
    if (old > 0 && width != old) fitColumns();
    return false;
  }
  return QWidget::eventFilter(watched, event);
}

void OverviewPane::showHeaderMenu(const QPoint& position) {
  QHeaderView* header = tree_->header();
  QMenu menu(header);
  static const QVector<QPair<QString, int>> names{
      {QStringLiteral("Item"), 0},
      {QStringLiteral("Share"), 1},
      {QStringLiteral("Items"), 2},
      {QStringLiteral("Size"), 3},
      {QStringLiteral("Delta"), 4},
  };
  for (const auto& name : names) {
    auto* action = menu.addAction(name.first);
    action->setCheckable(true);
    action->setChecked(!header->isSectionHidden(name.second));
    const int column = name.second;
    connect(action, &QAction::toggled, this,
            [this, header, column](bool checked) {
              if (!checked) {
                hiddenColumnWidths_.insert(column,
                                           header->sectionSize(column));
                header->setSectionHidden(column, true);
              } else {
                header->setSectionHidden(column, false);
                if (hiddenColumnWidths_.contains(column)) {
                  const int width = hiddenColumnWidths_.take(column);
                  if (width > 0) header->resizeSection(column, width);
                }
              }
              fitColumns();
            });
  }
  menu.exec(position);
}

void OverviewPane::showFolderMenu(const QString& path,
                                  const QPoint& globalPosition) {
  OverviewContextMenu menu(this);
  menu.setToolTipsVisible(true);
  const auto addKeyed = [&menu](const QString& text, Qt::Key key,
                                const std::function<void()>& slot) {
    QAction* action = menu.addAction(
        text + QLatin1Char('\t') + QKeySequence(key).toString());
    QObject::connect(action, &QAction::triggered, action, slot);
    menu.bindKey(key, action);
    return action;
  };

  QAction* heading = menu.addAction(path);
  heading->setEnabled(false);
  menu.addSeparator();

  // Clipboard works on the relative comparison path.
  addKeyed(QStringLiteral("Copy Path"), Qt::Key_P, [path]() {
    QApplication::clipboard()->setText(path);
  });
  addKeyed(QStringLiteral("Copy Filename"), Qt::Key_F, [path]() {
    QApplication::clipboard()->setText(path.section(QLatin1Char('/'), -1));
  });
  addKeyed(QStringLiteral("Copy Relative Path"), Qt::Key_R, [path]() {
    QString relative = path;
    while (relative.startsWith(QLatin1Char('/'))) relative.remove(0, 1);
    QApplication::clipboard()->setText(relative);
  });

  // A folder can exist on either side of the comparison, so both local
  // endpoints get their own open action when they are local.
  const bool sourceLocal = !paneLocalLookup || paneLocalLookup(0);
  const bool destinationLocal = !paneLocalLookup || paneLocalLookup(2);
  if (sourceLocal || destinationLocal) {
    menu.addSeparator();
    if (sourceLocal) {
      addKeyed(QStringLiteral("Open Source Directory"), Qt::Key_D,
               [this, path]() { emit openDirectoryRequested(0, path); });
    }
    if (destinationLocal) {
      QAction* openDestination =
          menu.addAction(QStringLiteral("Open Destination Directory"));
      QObject::connect(openDestination, &QAction::triggered, openDestination,
                       [this, path]() { emit openDirectoryRequested(2, path); });
      if (!sourceLocal) {
        menu.bindKey(Qt::Key_D, openDestination);
        openDestination->setText(
            QStringLiteral("Open Destination Directory\t") +
            QKeySequence(Qt::Key_D).toString());
      }
    }
  }

  // Tools: the diff tool works on both sides cross-pane; external tools
  // need a picked side, so they are offered for Source and Destination.
  QVector<core::ExternalTool> tools;
  if (externalToolsLookup) tools = externalToolsLookup();
  core::ExternalTool diffTool;
  bool hasDiffTool = false;
  QVector<core::ExternalTool> externalTools;
  for (const core::ExternalTool& tool : std::as_const(tools)) {
    if (!tool.enabled) continue;
    if (tool.isDiff) {
      if (!hasDiffTool) {
        diffTool = tool;
        hasDiffTool = true;
      }
      continue;
    }
    if (tool.directories) externalTools.append(tool);
  }
  if (hasDiffTool || !externalTools.isEmpty()) {
    menu.addSeparator();
    if (hasDiffTool) {
      addKeyed(QStringLiteral("Open with ") + diffTool.name, Qt::Key_1,
               [this, path]() { emit diffRequested(path); });
    }
    if (!externalTools.isEmpty()) {
      QMenu* sourceMenu = menu.addMenu(QStringLiteral("Open Source with ..."));
      menu.bindKey(Qt::Key_2, sourceMenu->menuAction());
      QMenu* destMenu = menu.addMenu(QStringLiteral("Open Destination with ..."));
      menu.bindKey(Qt::Key_3, destMenu->menuAction());
      for (const core::ExternalTool& tool : std::as_const(externalTools)) {
        sourceMenu->addAction(tool.name, [this, tool, path]() {
          emit toolRequested(tool.name, path, 0);
        });
        destMenu->addAction(tool.name, [this, tool, path]() {
          emit toolRequested(tool.name, path, 2);
        });
      }
    }
  }

  menu.addSeparator();
  menu.addAction(QStringLiteral("Use as Source/Destination..."),
                 [this, path]() { emit useAsLocationRequested(path); });
  menu.addSeparator();

  QMenu* excludeMenu = menu.addMenu(QStringLiteral("Exclude via Filter"));
  excludeMenu->menuAction()->setText(
      QStringLiteral("Exclude via Filter\t") +
      QKeySequence(Qt::Key_X).toString());
  menu.bindKey(Qt::Key_X, excludeMenu->menuAction());
  for (const core::FilterPhrase& phrase : core::phrasesFor(path, true)) {
    excludeMenu->addAction(phrase.label, [this, phrase, path]() {
      emit filterRequested(phrase.pattern, path);
    });
  }
  QMenu* deleteMenu = menu.addMenu(QStringLiteral("Delete on Destination"));
  deleteMenu->menuAction()->setText(
      QStringLiteral("Delete on Destination\t") +
      QKeySequence(Qt::Key_Delete).toString());
  menu.bindKey(Qt::Key_Delete, deleteMenu->menuAction());
  for (const core::FilterPhrase& phrase : core::deletePhrasesFor(path, true)) {
    deleteMenu->addAction(phrase.label, [this, phrase, path]() {
      emit deleteFilterRequested(phrase.pattern, path);
    });
  }
  deleteMenu->addSeparator();
  deleteMenu->addAction(QStringLiteral("Decision only (apply at sync)"),
                        [this, path]() { emit deleteRequested(path); });
  menu.addSeparator();

  QAction* undo = menu.addAction(QStringLiteral("Undo"));
  undo->setEnabled(canUndoLookup && canUndoLookup());
  QObject::connect(undo, &QAction::triggered, undo, [this]() {
    emit undoRequested();
  });

  const core::Decision explicitDecision =
      explicitDecisionLookup ? explicitDecisionLookup(path)
                             : core::Decision::Inherit;
  if (explicitDecision == core::Decision::Delete) {
    menu.addAction(QStringLiteral("Remove Delete Decision"),
                   [this, path]() { emit resetDecisionRequested(path); });
  } else if (explicitDecision != core::Decision::Exclude) {
    const bool decidable =
        !decidableLookup || decidableLookup(path);
    if (!decidable) {
      QAction* exclude =
          menu.addAction(QStringLiteral("Exclude Folder\tSpace"));
      exclude->setEnabled(false);
      exclude->setToolTip(QStringLiteral(
          "Unchanged folders have nothing to synchronize. Use Exclude via "
          "Filter to keep them out of future comparisons."));
    } else {
      addKeyed(QStringLiteral("Exclude Folder"), Qt::Key_Space,
               [this, path]() { emit excludeRequested(path); });
    }
  }

  // Folder view navigation, like the comparison's folder menu.
  menu.addSeparator();
  const QModelIndex folderIndex =
      model_->index_for_path(path.toStdString());
  if (folderIndex.isValid()) {
    menu.addAction(tree_->isExpanded(folderIndex)
                       ? QStringLiteral("Collapse Folder")
                       : QStringLiteral("Expand Folder"),
                   [this, folderIndex]() {
                     tree_->setExpanded(folderIndex,
                                        !tree_->isExpanded(folderIndex));
                   });
  }
  addKeyed(QStringLiteral("Collapse All Folders"), Qt::Key_C, [this]() {
    tree_->collapseAll();
  });
  addKeyed(QStringLiteral("Expand All Folders"), Qt::Key_E,
           [this]() { tree_->expandAll(); });

  menu.exec(globalPosition);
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
    const Qt::SortOrder sortOrder = tree_->header()->sortIndicatorOrder();
    model_->sort(sortSection, sortOrder);
    sortExpandedFolders(sortSection, sortOrder);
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
  rebuildingExpansion_ = true;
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
    for (const QString& path : std::as_const(expandedPaths_)) {
      const QModelIndex index = model_->index_for_path(path.toStdString());
      if (index.isValid()) tree_->setExpanded(index, true);
    }
  }
  if (sortSection >= 0) sortExpandedFolders(sortSection, sortOrder);
  rebuildingExpansion_ = false;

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
