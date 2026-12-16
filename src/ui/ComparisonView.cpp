#include "ui/ComparisonView.h"

#include "core/Filter.h"
#include "core/Storage.h"

#include <algorithm>
#include "core/Perf.h"
#include "ui/Icons.h"
#include "ui/TreeDelegate.h"

#include <QApplication>
#include <QClipboard>
#include <QEvent>
#include <QHash>
#include <QKeyEvent>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QMenu>
#include <QPainter>
#include <QResizeEvent>
#include <QRegularExpression>
#include <QScrollBar>
#include <QToolTip>
#include <QHBoxLayout>
#include <QTableView>

namespace qt_rsync::ui {
namespace {

class NavigationKeyFilter : public QObject {
 public:
  NavigationKeyFilter(ComparisonView* view, QObject* parent)
      : QObject(parent), view_(view) {}

  void watch(QObject* object, int pane) { panes_.insert(object, pane); }

  bool eventFilter(QObject* watched, QEvent* event) override {
    auto* key = dynamic_cast<QKeyEvent*>(event);
    if (key == nullptr || key->type() != QEvent::KeyPress) return false;
    auto it = panes_.constFind(watched);
    if (it == panes_.cend()) return false;
    const int keyValue = key->key();
    if (keyValue == Qt::Key_Tab || keyValue == Qt::Key_Backtab) {
      view_->cycleFocus(key->modifiers() & Qt::ShiftModifier ? -1 : 1);
      return true;
    }
    if (keyValue == Qt::Key_Return || keyValue == Qt::Key_Enter) {
      view_->showContextMenuForCurrent();
      return true;
    }
    if (keyValue == Qt::Key_Home || keyValue == Qt::Key_End) {
      view_->jumpToEdge(it.value(), keyValue == Qt::Key_End);
      return true;
    }
    if (key->modifiers() & Qt::ControlModifier) {
      if (keyValue == Qt::Key_Up || keyValue == Qt::Key_Down) {
        view_->moveHierarchy(it.value(), keyValue == Qt::Key_Down ? 1 : -1);
        return true;
      }
      return false;
    }
    if (keyValue == Qt::Key_Left || keyValue == Qt::Key_Right) {
      return view_->handleCollapseKey(it.value(), keyValue);
    }
    return false;
  }

 private:
  ComparisonView* view_;
  QHash<QObject*, int> panes_;
};

// Single-key navigation inside the context menu. QAction shortcuts with
// unmodified keys do not reliably fire on popup menus, so the menu handles the
// keys itself.
class ContextMenu : public QMenu {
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

class DecisionTableView : public QTableView {
 public:
  using QTableView::QTableView;
};

// The decisions header has a single visible section between the two
// panes, and Breeze paints no right separator for it there (the
// neighboring headers rely on separators between their own sections).
// Let the base class paint background, text and the bottom edge as
// usual, then overlay just the missing right separator on the
// viewport (QHeaderView paints into its viewport, not into itself).
class DecisionHeaderView : public QHeaderView {
 public:
  using QHeaderView::QHeaderView;

 protected:
  void paintEvent(QPaintEvent* event) override {
    QHeaderView::paintEvent(event);
    QPainter painter(viewport());
    if (!painter.isActive()) return;
    const int sectionX = sectionViewportPosition(4);
    if (sectionX < 0 || sectionSize(4) <= 0) return;
    const int right = sectionX + sectionSize(4) - 1;
    painter.setPen(QColor(128, 128, 128, 115));
    painter.drawLine(right, 0, right, height() - 1);
  }
};

int logicalSortColumn(int section) {
  switch (section) {
    case 0: case 5: return 0;
    case 1: case 6: return 1;
    case 2: case 7: return 2;
    case 3: case 8: return 3;
    case 4: return 4;
    case 9: case 10: return 9;
    default: return 0;
  }
}

int sortSectionFor(int logical, int pane) {
  if (pane == 1) return logical == 4 ? 4 : -1;
  if (logical == 4) return -1;
  if (pane == 0) return logical;
  switch (logical) {
    case 0: return 5;
    case 1: return 6;
    case 2: return 7;
    case 3: return 8;
    case 9: return 10;
    default: return 5;
  }
}

}  // namespace

ComparisonView::ComparisonView(QWidget* parent) : QWidget(parent) {
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(0);
  auto* tableLayout = new QHBoxLayout();
  tableLayout->setContentsMargins(0, 0, 0, 0);
  tableLayout->setSpacing(0);

  for (int pane = 0; pane < 3; ++pane) {
    auto* view = pane == 1 ? static_cast<QTableView*>(new DecisionTableView(this))
                           : new QTableView(this);
    if (pane == 1) {
      view->setHorizontalHeader(new DecisionHeaderView(Qt::Horizontal, view));
    }
    view->verticalHeader()->hide();
    view->setFrameShape(QFrame::NoFrame);
    if (pane != 2) {
      view->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    }
    view->horizontalHeader()->setHighlightSections(false);
    view->setSelectionBehavior(QAbstractItemView::SelectRows);
    // qpy paints its own alternating group background in the delegate. The
    // view's per-row alternation put a second, brighter stripe on top of it.
    view->setAlternatingRowColors(false);
    auto* model = new model::TableModel(&store_, pane, this);
    model->decision_callback = [this](const QString& path, int decision) {
      applyDecision(path, decision);
    };
    view->setModel(model);
    views_.append(view);
    models_.append(model);
    tableLayout->addWidget(view, pane == 1 ? 0 : 1);
  }
  layout->addLayout(tableLayout, 1);

  // Same visible columns as the proven hybrid view: source columns on the
  // left, the decision column in the middle, destination columns on the right.
  for (int column : {3, 4, 5, 6, 7, 8, 9, 10}) views_[0]->setColumnHidden(column, true);
  for (int column = 0; column < 11; ++column) {
    views_[1]->setColumnHidden(column, column != 4);
  }
  for (int column : {0, 1, 2, 3, 4, 8, 9, 10}) views_[2]->setColumnHidden(column, true);
  // The header is just the "=>" marker: the pane only needs to fit the
  // centered checkbox and the right-aligned action glyph.
  views_[1]->setFixedWidth(58);
  for (QTableView* view : views_) {
    view->verticalHeader()->setDefaultSectionSize(22);
    view->horizontalHeader()->setFixedHeight(
        qMax(16, view->fontMetrics().height() + 2));
  }

  store_.action_colours = {
      QStringLiteral("#16A34A"),  // create
      QStringLiteral("#EA580C"),  // update
      QStringLiteral("#0891B2"),  // metadata
      QStringLiteral("#DC2626"),  // delete
      QStringLiteral("#B45309"),  // destination only
      QStringLiteral("#94A3B8"),  // unchanged
  };
  store_.folder_icon = icons::folderIcon();
  store_.root_icon = icons::rootFolderIcon();
  for (const char* extension : {".txt", ".md", ".json", ".py", ".log", ".zip"}) {
    store_.file_icons[extension] = icons::fileIcon(
        QString::fromLatin1("file") + QLatin1String(extension));
  }

  auto* navigationFilter = new NavigationKeyFilter(this, this);
  for (int i = 0; i < 3; ++i) {
    views_[i]->installEventFilter(this);
    views_[i]->installEventFilter(navigationFilter);
    navigationFilter->watch(views_[i], i);
    // QAbstractScrollArea may hold the focus on its viewport; key events
    // delivered there never pass through the view's own event filter.
    views_[i]->viewport()->installEventFilter(navigationFilter);
    // Viewport resizes (e.g. the destination pane's vertical scrollbar
    // appearing) must also trigger the name-column clamp.
    views_[i]->viewport()->installEventFilter(this);
    navigationFilter->watch(views_[i]->viewport(), i);
  }

  for (int pane = 0; pane < 3; ++pane) {
    auto* delegate = new NativeDelegate(&store_, pane, this);
    delegate->setDecisionCallback(
        [this](const QString& path, int decision) { applyDecision(path, decision); });
    delegate->setCollapseCallback(
        [this](int id, bool collapsed) { applyFold(id, collapsed); });
    views_[pane]->setItemDelegate(delegate);
    delegates_.append(delegate);
  }
  keyFilter_ = new DecisionKeyFilter(this);
  connect(keyFilter_, &DecisionKeyFilter::decisionToggled,
          this, &ComparisonView::applyDecision);
  connect(keyFilter_, &DecisionKeyFilter::batchStarted,
          this, &ComparisonView::startDecisionBatch);
  connect(keyFilter_, &DecisionKeyFilter::batchFinished,
          this, &ComparisonView::endDecisionBatch);
  // Column widths in the ballpark of qpy-rsync: a wide name column, narrow
  // Items and Size columns, and a compact decision pane. All visible columns
  // stay user-resizable (Interactive); the name column is fitted to the
  // pane width once laid out and absorbs later pane resizes (see
  // eventFilter), so Items/Size keep the widths the user chose.
  for (int pane : {0, 2}) {
    QHeaderView* header = views_[pane]->horizontalHeader();
    const int nameColumn = pane == 0 ? 0 : 5;
    const int itemsColumn = pane == 0 ? 1 : 6;
    const int sizeColumn = pane == 0 ? 2 : 7;
    header->setStretchLastSection(false);
    header->setMinimumSectionSize(36);
    header->setSectionResizeMode(nameColumn, QHeaderView::Interactive);
    header->setSectionResizeMode(itemsColumn, QHeaderView::Interactive);
    header->setSectionResizeMode(sizeColumn, QHeaderView::Interactive);
    header->resizeSection(itemsColumn, 60);
    header->resizeSection(sizeColumn, 85);
    header->resizeSection(nameColumn, 320);
  }
  QTimer::singleShot(0, this, [this]() { fitNameColumns(); });
  QHeaderView* decisionHeader = views_[1]->horizontalHeader();
  decisionHeader->setStretchLastSection(false);
  // Interactive (like every other section) rather than Stretch: Breeze
  // does not paint a lone stretch section's background/border at all,
  // and a flat stylesheet background looks pressed next to the themed
  // sections. The pane has a fixed width, so the section size is too.
  // Interactive sections get the full themed painting (background and
  // the light bottom edge), but Breeze draws no vertical separators
  // around this lone section between the two panes -- add only those.
  // (A full border here would override the themed bottom edge with a
  // dark one and make the section look pressed.)
  decisionHeader->setSectionResizeMode(4, QHeaderView::Interactive);
  // Without this the default minimum section size (60) overrides the
  // 58px resize below, pushing the section's right edge (and our
  // painted separator) outside the 58px pane.
  decisionHeader->setMinimumSectionSize(36);
  decisionHeader->resizeSection(4, 58);
  decisionHeader->setDefaultAlignment(Qt::AlignCenter);
  // No sort indicator on this header (its column is not a sort
  // column): showing the indicator area left-aligns the "=>" text and
  // suppresses the themed section borders.
  decisionHeader->setSortIndicatorShown(false);
  // Full border in translucent gray (matches the neighbors' separator
  // tone in both themes); left/right-only borders did not render.
  // (No stylesheet: DecisionHeaderView paints the missing edges.)
  // The sort indicator belongs to the shared tree, so show it on every pane
  // that has the corresponding column. The decisions pane has none (its
  // column is not a sort column): setting one there reserves indicator
  // space that left-aligns the "=>" text.
  for (int pane : {0, 2}) {
    QHeaderView* header = views_[pane]->horizontalHeader();
    header->setSortIndicatorShown(true);
    const int section = sortSectionFor(0, pane);
    header->setSortIndicator(section, Qt::AscendingOrder);
  }

  for (QTableView* view : views_) {
    view->installEventFilter(keyFilter_);
    view->viewport()->installEventFilter(keyFilter_);
    view->setContextMenuPolicy(Qt::CustomContextMenu);
    const int pane = views_.indexOf(view);
    connect(view, &QTableView::customContextMenuRequested, this,
            [this, pane](const QPoint& position) { showContextMenu(pane, position); });
    view->horizontalHeader()->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(view->horizontalHeader(), &QHeaderView::customContextMenuRequested,
            this, [this, pane](const QPoint& position) { showHeaderMenu(pane, position); });
  }
  for (int i = 0; i < 3; ++i) {
    for (int j = 0; j < 3; ++j) {
      if (i == j) continue;
      connect(views_[i]->verticalScrollBar(), &QScrollBar::valueChanged,
              views_[j]->verticalScrollBar(), &QScrollBar::setValue);
    }
    connect(views_[i]->selectionModel(), &QItemSelectionModel::currentChanged,
            this, [this, i](const QModelIndex& index) { onCurrentChanged(i, index); });
    connect(views_[i]->horizontalHeader(), &QHeaderView::sortIndicatorChanged,
            this, [this, i](int section, Qt::SortOrder order) {
              onSortIndicatorChanged(i, section, order);
            });
  }

  // A held Shift reveals the tooltip of the item under the keyboard focus,
  // like the hover tooltip but without moving the mouse.
  tooltipHoldTimer_.setSingleShot(true);
  tooltipHoldTimer_.setInterval(400);
  tooltipExpireTimer_.setSingleShot(true);
  connect(&tooltipHoldTimer_, &QTimer::timeout,
          this, &ComparisonView::showFocusedItemTooltip);
  connect(&tooltipExpireTimer_, &QTimer::timeout,
          this, &ComparisonView::hideFocusedItemTooltip);
  qApp->installEventFilter(this);
}

void ComparisonView::setExternalTools(const QVector<core::ExternalTool>& tools) {
  externalTools_ = tools;
}

void ComparisonView::setFilterBar(ActionFilterBar* bar) {
  filterBar_ = bar;
  if (filterBar_ != nullptr) {
    connect(filterBar_, &ActionFilterBar::filterChanged,
            this, &ComparisonView::applyFilters);
    connect(filterBar_, &ActionFilterBar::unchangedToggled, this,
            &ComparisonView::setShowUnchanged);
  }
}

void ComparisonView::setStale(bool stale) {
  if (store_.stale == stale) return;
  store_.stale = stale;
  for (model::TableModel* model : models_) model->reset();
}

void ComparisonView::applyFilters() {
  core::ScopedPerf perf("ui.applyFilters");
  if (filterBar_ == nullptr) return;
  const QString currentPath = views_.isEmpty()
                                  ? QString()
                                  : views_.first()
                                        ->currentIndex()
                                        .data(Qt::UserRole)
                                        .toString();
  int mask = 0;
  for (int action = 0; action < 5; ++action) {
    if (filterBar_->actionVisible(action)) mask |= (1 << action);
  }
  // NoChange rows come from the unchanged inventory. They are not one of the
  // five action checkboxes, so keep them allowed whenever Show Unchanged is on
  // (qpy adds NO_CHANGE to the visible action set for the same reason).
  if (store_.show_unchanged) mask |= (1 << 5);
  // 0 is the "no filtering" sentinel in DataStore, so an all-off bar needs
  // its own value; otherwise Ctrl+click Show excluded leaves every action
  // visible and merely adds the excluded rows.
  const int allVisible = store_.show_unchanged ? 0x3F : 0x1F;
  store_.action_mask = (mask == allVisible) ? 0 : (mask == 0 ? -2 : mask);
  store_.show_excluded = filterBar_->showExcluded();
  store_.filter_directories = filterBar_->filterDirectories();
  store_.conflicts_only = store_.conflicts_visible && filterBar_->showConflicts();
  store_.dirs_only = false;
  store_.rebuild_visible();
  for (model::TableModel* model : models_) model->reset();
  if (!currentPath.isEmpty()) {
    selectPath(currentPath);
  } else if (!store_.visible.empty()) {
    selectRow(firstItemRow());
  }
  emit viewChanged();
}

void ComparisonView::refreshDecisionHeader() {
  for (model::TableModel* model : models_) {
    emit model->headerDataChanged(Qt::Horizontal, 4, 4);
  }
}

void ComparisonView::setRootNames(const QString& source,
                                  const QString& destination,
                                  bool sourceLocal, bool destinationLocal) {
  store_.root_source = source.toStdString();
  store_.root_dest = destination.toStdString();
  sourceLocal_ = sourceLocal;
  destinationLocal_ = destinationLocal;
}

void ComparisonView::setShowUnchanged(bool show) {
  core::ScopedPerf perf("ui.showUnchanged");
  if (store_.show_unchanged == show) return;
  store_.show_unchanged = show;
  // Unchanged rows under a folded folder would be counted but never shown.
  if (show) foldAll(false);
  applyFilters();
}

QList<int> ComparisonView::sourceColumnWidths() const {
  QList<int> widths;
  if (views_.isEmpty()) return widths;
  QHeaderView* header = views_.at(0)->horizontalHeader();
  for (int column = 0; column < 4; ++column) {
    widths.append(header->sectionSize(column));
  }
  return widths;
}

QList<int> ComparisonView::destinationColumnWidths() const {
  QList<int> widths;
  if (views_.size() < 3) return widths;
  QHeaderView* header = views_.at(2)->horizontalHeader();
  for (int column = 5; column < 9; ++column) {
    widths.append(header->sectionSize(column));
  }
  return widths;
}

void ComparisonView::fitNameColumns() {
  for (int pane : {0, 2}) {
    if (pane >= static_cast<int>(views_.size())) continue;
    QHeaderView* header = views_[pane]->horizontalHeader();
    const int nameColumn = pane == 0 ? 0 : 5;
    const int fixed = header->sectionSize(pane == 0 ? 1 : 6) +
                      header->sectionSize(pane == 0 ? 2 : 7);
    // Fit to the viewport, not the full header width: the destination
    // pane shows a vertical scrollbar on long lists, and fitting to the
    // wider header width left a permanent horizontal overflow.
    const int viewportWidth = views_[pane]->viewport()->width();
    header->resizeSection(nameColumn,
                          qMax(120, viewportWidth - fixed));
    paneWidths_[pane] = views_[pane]->width();
  }
}

void ComparisonView::setSourceColumnWidths(const QList<int>& widths) {
  if (views_.isEmpty()) return;
  QHeaderView* header = views_.at(0)->horizontalHeader();
  for (int i = 0; i < widths.size() && i < 4; ++i) {
    if (widths.at(i) > 0) header->resizeSection(i, widths.at(i));
  }
  QTimer::singleShot(0, this, [this]() { fitNameColumns(); });
}

void ComparisonView::setDestinationColumnWidths(const QList<int>& widths) {
  if (views_.size() < 3) return;
  QHeaderView* header = views_.at(2)->horizontalHeader();
  for (int i = 0; i < widths.size() && i < 4; ++i) {
    if (widths.at(i) > 0) header->resizeSection(5 + i, widths.at(i));
  }
  QTimer::singleShot(0, this, [this]() { fitNameColumns(); });
}

void ComparisonView::setActionColours(const QVector<QString>& colours) {
  store_.action_colours.assign(colours.begin(), colours.end());
  for (QTableView* view : views_) view->viewport()->update();
}

int ComparisonView::setChanges(const QVector<core::Change>& changes, bool preserve,
                               bool detectInherited) {
  core::ScopedPerf perf("ui.setChanges");
  // Keep the cursor on the same item across a reload (a re-compare or the
  // unchanged items being added).
  QString currentPath;
  if (!views_.isEmpty() && views_.first()->currentIndex().isValid()) {
    currentPath = views_.first()->currentIndex().data(Qt::UserRole).toString();
  }
  int dropped = 0;
  const auto before = decisions_.explicitItemsAsHash();
  {
    core::ScopedPerf phase("ui.setChanges.reconcile");
    dropped = decisions_.reconcile(changes, preserve, detectInherited);
  }
  if (preserve) {
    // Preserved decisions keep their undo and redo steps. A step must not
    // bring back a decision (a delete, say) that this comparison dropped,
    // so those paths leave every step, and steps that became equal to their
    // neighbour go.
    const auto after = decisions_.explicitItemsAsHash();
    QStringList gone;
    for (auto it = before.cbegin(); it != before.cend(); ++it) {
      if (!after.contains(it.key())) gone << it.key();
    }
    const auto prune = [&gone](QVector<QHash<QString, core::Decision>>& steps,
                               const QHash<QString, core::Decision>& current) {
      QVector<QHash<QString, core::Decision>> kept;
      for (QHash<QString, core::Decision> step : std::as_const(steps)) {
        for (const QString& path : gone) step.remove(path);
        if (!kept.isEmpty() && kept.last() == step) continue;
        kept.append(std::move(step));
      }
      while (!kept.isEmpty() && kept.last() == current) kept.removeLast();
      steps = std::move(kept);
    };
    prune(decisionHistory_, after);
    prune(redoHistory_, after);
  } else {
    // A fresh start: the old steps describe decisions that are gone.
    decisionHistory_.clear();
    redoHistory_.clear();
  }
  {
    core::ScopedPerf phase("ui.setChanges.loadChanges");
    loadChanges(store_, changes);
  }
  // loadChanges() starts every row at Inherit. Mirror the decisions that
  // survived the reconcile, or the view shows preserved excludes as included
  // rows and hides preserved delete requests that the plan still executes.
  syncDecisionsToStore();
  if (decisions_.hasExplicit()) {
    core::ScopedPerf phase("ui.setChanges.rebuildVisible");
    store_.rebuild_visible();
  }
  {
    core::ScopedPerf phase("ui.setChanges.modelReset");
    for (model::TableModel* model : models_) model->reset();
  }
  // Start on the first real item: the compared folder (row 0) offers no
  // decision or tool, and leaving nothing selected let the first key press
  // land on it.
  const auto found = currentPath.isEmpty()
                         ? store_.path_to_id.end()
                         : store_.path_to_id.find(currentPath.toStdString());
  const int keptRow = found != store_.path_to_id.end() &&
                              found->second < static_cast<int>(store_.row_of_id.size())
                          ? store_.row_of_id[found->second]
                          : -1;
  selectRow(keptRow > 0 ? keptRow : firstItemRow());
  emit decisionChanged();
  emit undoAvailable(!decisionHistory_.isEmpty());
  emit redoAvailable(!redoHistory_.isEmpty());
  return dropped;
}

void ComparisonView::applyDestinationMetadata(
    const QHash<QString, QPair<qlonglong, QString>>& metadata) {
  core::ScopedPerf perf("ui.applyDestinationMetadata");
  std::unordered_map<std::string, std::pair<long long, std::string>> converted;
  converted.reserve(static_cast<std::size_t>(metadata.size()));
  for (auto it = metadata.cbegin(); it != metadata.cend(); ++it) {
    converted.emplace(it.key().toStdString(),
                      std::make_pair(static_cast<long long>(it.value().first),
                                     it.value().second.toStdString()));
  }
  const QString currentPath = views_.isEmpty()
                                  ? QString()
                                  : views_.first()
                                        ->currentIndex()
                                        .data(Qt::UserRole)
                                        .toString();
  store_.apply_destination_metadata(std::move(converted), false);
  for (model::TableModel* model : models_) model->reset();
  if (!currentPath.isEmpty()) {
    selectPath(currentPath);
  } else if (!store_.visible.empty()) {
    selectRow(firstItemRow());
  }
  // Destination sizes and dates are not a decision: emitting
  // decisionChanged here dropped the verified state and dirtied the plan
  // after every compare. Callers refresh the overview themselves.
}

void ComparisonView::resetDecision(const QString& path) {
  const std::vector<int> oldVisible = store_.visible;
  decisions_.reset(path);
  decisionHistory_.append(decisions_.explicitItemsAsHash());
  syncDecisionsToStore();
  store_.rebuild_visible();
  for (model::TableModel* model : models_) model->reset();
  restoreFocusAfterDecision(oldVisible, {path});
  emit decisionChanged();
  emit undoAvailable(true);
}

void ComparisonView::resetSubtreeDecisions(const QString& path) {
  const std::vector<int> oldVisible = store_.visible;
  QStringList affected{path};
  const QString prefix =
      path.endsWith(QLatin1Char('/')) ? path : path + QLatin1Char('/');
  for (auto it = decisions_.explicitItemsAsHash().cbegin();
       it != decisions_.explicitItemsAsHash().cend(); ++it) {
    if (it.key().startsWith(prefix)) affected.append(it.key());
  }
  decisions_.resetSubtree(path);
  syncDecisionsToStore();
  store_.rebuild_visible();
  for (model::TableModel* model : models_) model->reset();
  restoreFocusAfterDecision(oldVisible, affected);
  redoHistory_.clear();
  emit redoAvailable(false);
  emit decisionChanged();
  emit undoAvailable(!decisionHistory_.isEmpty());
}

void ComparisonView::resetAllDecisions() {
  const std::vector<int> oldVisible = store_.visible;
  QStringList affected;
  for (auto it = decisions_.explicitItemsAsHash().cbegin();
       it != decisions_.explicitItemsAsHash().cend(); ++it) {
    affected.append(it.key());
  }
  decisions_.clear();
  syncDecisionsToStore();
  store_.rebuild_visible();
  for (model::TableModel* model : models_) model->reset();
  restoreFocusAfterDecision(oldVisible, affected);
  redoHistory_.clear();
  emit redoAvailable(false);
  emit decisionChanged();
  emit undoAvailable(!decisionHistory_.isEmpty());
}

void ComparisonView::resetExclusions() {
  const auto before = decisions_.explicitItemsAsHash();
  bool changed = false;
  for (const auto& item : decisions_.explicitItems()) {
    if (item.second != core::Decision::Exclude) continue;
    decisions_.reset(item.first);
    changed = true;
  }
  if (!changed) return;
  decisionHistory_.append(before);
  if (decisionHistory_.size() > 100) decisionHistory_.removeFirst();
  syncDecisionsToStore();
  store_.rebuild_visible();
  for (model::TableModel* model : models_) model->reset();
  redoHistory_.clear();
  emit redoAvailable(false);
  emit decisionChanged();
  emit undoAvailable(true);
}

void ComparisonView::markDelete(const QString& path) {
  applyDecision(path, static_cast<int>(core::Decision::Delete));
}

void ComparisonView::startDecisionBatch() {
  batching_ = true;
  batchOldVisible_ = store_.visible;
  batchAffectedPaths_.clear();
  batchBefore_ = decisions_.explicitItemsAsHash();
}

void ComparisonView::endDecisionBatch() {
  batching_ = false;
  if (decisions_.explicitItemsAsHash() != batchBefore_) {
    decisionHistory_.append(batchBefore_);
    if (decisionHistory_.size() > 100) decisionHistory_.removeFirst();
    redoHistory_.clear();
    // Decisions inside a batch only touch the decision store; the views and
    // everything listening to decisionChanged are refreshed once here. Doing
    // it per item made excluding a few hundred selected rows take tens of
    // seconds on a large comparison.
    {
      core::ScopedPerf phase("ui.decision.batchSync");
      syncDecisionsToStore();
      store_.rebuild_visible();
      for (model::TableModel* model : models_) model->reset();
    }
    emit decisionChanged();
    emit undoAvailable(true);
    emit redoAvailable(false);
  }
  batchBefore_.clear();
  // Restore the cursor once, after the whole selection was removed.
  restoreFocusAfterDecision(batchOldVisible_, batchAffectedPaths_);
  batchOldVisible_.clear();
  batchAffectedPaths_.clear();
}

int ComparisonView::visibleColumn(int pane) const {
  if (pane == 1) return 4;  // Decisions shows only this column.
  if (pane == 2) return 5;  // Destination name column; column 0 is hidden.
  return 0;
}

void ComparisonView::selectPaneRow(int pane, int row) {
  QTableView* view = views_.value(pane, nullptr);
  if (view == nullptr || view->model() == nullptr) return;
  const QModelIndex index = view->model()->index(row, visibleColumn(pane));
  if (!index.isValid()) return;
  QItemSelectionModel* selection = view->selectionModel();
  // setCurrentIndex() with ClearAndSelect returns early when the row is
  // already current: it clears the old selection but does not select the
  // row again. Search stepping revisits the same row, so select explicitly.
  selection->clearSelection();
  selection->select(index, QItemSelectionModel::Select | QItemSelectionModel::Rows);
  // Keep the view-level current index in step with the selection: Qt's
  // Up/Down and PageUp/PageDown follow it. QTableView::setCurrentIndex()
  // clears the selection when the row is already current, so set it on the
  // selection model with NoUpdate instead.
  selection->setCurrentIndex(index, QItemSelectionModel::NoUpdate);
  view->scrollTo(index, QAbstractItemView::EnsureVisible);
}

void ComparisonView::selectRow(int row) {
  if (row < 0 || row >= static_cast<int>(store_.visible.size())) return;
  selecting_ = true;
  for (int pane = 0; pane < views_.size(); ++pane) selectPaneRow(pane, row);
  selecting_ = false;
}

void ComparisonView::restoreFocusAfterDecision(
    const std::vector<int>& oldVisible, const QStringList& affectedPaths) {
  if (store_.visible.empty()) return;

  // Row ids are stable; their positions are not. Only the old position of
  // the affected rows is needed; a full id -> row hash over half a million
  // rows made every single decision unnecessarily expensive.
  int lastOldIndex = -1;
  QVector<int> affectedRows;
  bool anyHidden = false;
  std::vector<char> affected(store_.paths.size(), 0);
  bool anyAffected = false;
  for (const QString& path : affectedPaths) {
    const auto found = store_.path_to_id.find(path.toStdString());
    if (found == store_.path_to_id.end()) continue;
    const int id = found->second;
    affected[id] = 1;
    anyAffected = true;
    const int row = id < static_cast<int>(store_.row_of_id.size())
                        ? store_.row_of_id[id] : -1;
    if (row >= 0) {
      affectedRows.append(row);
    } else {
      anyHidden = true;
    }
  }
  // One pass over the old order finds the last affected position; a scan per
  // path was quadratic for a large selection.
  if (anyAffected) {
    for (int index = static_cast<int>(oldVisible.size()) - 1; index >= 0; --index) {
      const int id = oldVisible[index];
      if (id >= 0 && id < static_cast<int>(affected.size()) && affected[id]) {
        lastOldIndex = index;
        break;
      }
    }
  }
  if (!anyHidden && !affectedRows.isEmpty()) {
    // Include and delete decisions keep the affected row visible.
    selectRow(affectedRows.first());
    return;
  }

  // Walk the old visible order around the affected row and pick the nearest
  // neighbour that survived the rebuild. The new row is a constant-time
  // lookup, so this stops almost immediately in the common case.
  if (lastOldIndex >= 0) {
    for (int index = lastOldIndex + 1; index < static_cast<int>(oldVisible.size());
         ++index) {
      const int id = oldVisible[index];
      if (id >= 0 && id < static_cast<int>(store_.row_of_id.size()) &&
          store_.row_of_id[id] >= 0) {
        selectRow(store_.row_of_id[id]);
        return;
      }
    }
    for (int index = lastOldIndex - 1; index >= 0; --index) {
      const int id = oldVisible[index];
      if (id >= 0 && id < static_cast<int>(store_.row_of_id.size()) &&
          store_.row_of_id[id] >= 0) {
        selectRow(store_.row_of_id[id]);
        return;
      }
    }
  }
  // Hidden rows that became visible again are not in the old positions.
  if (!affectedRows.isEmpty()) {
    selectRow(affectedRows.first());
    return;
  }
  // The compared folder is always visible; with no other row left it is the
  // only safe target.
  selectRow(0);
}

bool ComparisonView::undoDecision() {
  core::ScopedPerf perf("ui.undoDecision");
  if (decisionHistory_.isEmpty()) return false;
  const std::vector<int> oldVisible = store_.visible;
  const QHash<QString, core::Decision> before =
      decisions_.explicitItemsAsHash();
  redoHistory_.append(before);
  if (redoHistory_.size() > 100) redoHistory_.removeFirst();
  decisions_.replace(decisionHistory_.takeLast());
  syncDecisionsToStore();
  store_.rebuild_visible();
  for (model::TableModel* model : models_) model->reset();
  // Land on the first item whose decision the undo changed (e.g. the
  // item restored from exclusion), like applyDecision does.
  const QHash<QString, core::Decision> after = decisions_.explicitItemsAsHash();
  QStringList affected;
  for (auto it = before.cbegin(); it != before.cend(); ++it) {
    if (after.value(it.key()) != it.value()) affected.append(it.key());
  }
  for (auto it = after.cbegin(); it != after.cend(); ++it) {
    if (!before.contains(it.key())) affected.append(it.key());
  }
  restoreFocusAfterDecision(oldVisible, affected);
  emit decisionChanged();
  emit undoAvailable(!decisionHistory_.isEmpty());
  emit redoAvailable(true);
  return true;
}

bool ComparisonView::redoDecision() {
  core::ScopedPerf perf("ui.redoDecision");
  if (redoHistory_.isEmpty()) return false;
  const std::vector<int> oldVisible = store_.visible;
  const QHash<QString, core::Decision> before =
      decisions_.explicitItemsAsHash();
  decisionHistory_.append(before);
  if (decisionHistory_.size() > 100) decisionHistory_.removeFirst();
  decisions_.replace(redoHistory_.takeLast());
  syncDecisionsToStore();
  store_.rebuild_visible();
  for (model::TableModel* model : models_) model->reset();
  const QHash<QString, core::Decision> after = decisions_.explicitItemsAsHash();
  QStringList affected;
  for (auto it = before.cbegin(); it != before.cend(); ++it) {
    if (after.value(it.key()) != it.value()) affected.append(it.key());
  }
  for (auto it = after.cbegin(); it != after.cend(); ++it) {
    if (!before.contains(it.key())) affected.append(it.key());
  }
  restoreFocusAfterDecision(oldVisible, affected);
  emit decisionChanged();
  emit undoAvailable(true);
  emit redoAvailable(!redoHistory_.isEmpty());
  return true;
}

void ComparisonView::applyDecision(const QString& path, int decision) {
  core::ScopedPerf perf("ui.applyDecision");
  // The compared folder is the container, not a decidable row. Keep its row
  // and the whole comparison always reachable.
  if (path.isEmpty() ||
      path == QString::fromStdString(model::DataStore::root_path())) {
    return;
  }
  const core::Decision value = static_cast<core::Decision>(decision);
  if (decisions_.explicitDecision(path) == value) return;
  // Include and exclude apply only to rows with something to synchronize
  // (DataStore::decidable). This one guard covers the checkbox, Space, the
  // context menu, the overview and model edits. Delete and Inherit (clearing
  // a decision) stay available on every row.
  if (value == core::Decision::Exclude || value == core::Decision::Include) {
    const auto found = store_.path_to_id.find(path.toStdString());
    if (found != store_.path_to_id.end() && !store_.decidable(found->second)) return;
  }
  if (batching_) {
    // endDecisionBatch() records one undo step and refreshes the views once.
    batchAffectedPaths_.append(path);
    decisions_.set(path, value);
    return;
  }
  const std::vector<int> oldVisible = store_.visible;
  decisionHistory_.append(decisions_.explicitItemsAsHash());
  if (decisionHistory_.size() > 100) decisionHistory_.removeFirst();
  decisions_.set(path, value);
  {
    core::ScopedPerf phase("ui.decision.syncDecisions");
    syncDecisionsToStore();
  }
  {
    core::ScopedPerf phase("ui.decision.rebuildVisible");
    store_.rebuild_visible();
  }
  {
    core::ScopedPerf phase("ui.decision.modelReset");
    for (model::TableModel* model : models_) model->reset();
  }
  {
    core::ScopedPerf phase("ui.decision.restoreFocus");
    restoreFocusAfterDecision(oldVisible, {path});
  }
  redoHistory_.clear();
  emit redoAvailable(false);
  emit decisionChanged();
  emit undoAvailable(!decisionHistory_.isEmpty());
}

void ComparisonView::refreshConflictRows() {
  // A handful of entries at most; a fresh decision on an item resolves its
  // conflict (core::Decisions::set).
  store_.conflict.assign(store_.paths.size(), 0);
  const auto conflicts = decisions_.conflicts();
  for (auto it = conflicts.cbegin(); it != conflicts.cend(); ++it) {
    const auto found = store_.path_to_id.find(it.key().toStdString());
    if (found != store_.path_to_id.end()) store_.conflict[found->second] = 1;
  }
}

void ComparisonView::setConflictsVisible(bool visible) {
  if (store_.conflicts_visible == visible) return;
  store_.conflicts_visible = visible;
  if (!visible && store_.conflicts_only) {
    store_.conflicts_only = false;
    store_.rebuild_visible();
  }
  for (model::TableModel* model : models_) model->reset();
  emit viewChanged();
}

int ComparisonView::acceptDefaultsForConflicts() {
  if (decisions_.conflicts().isEmpty()) return 0;
  const std::vector<int> oldVisible = store_.visible;
  decisionHistory_.append(decisions_.explicitItemsAsHash());
  if (decisionHistory_.size() > 100) decisionHistory_.removeFirst();
  const int count = decisions_.acceptDefaultsForConflicts();
  syncDecisionsToStore();
  store_.rebuild_visible();
  for (model::TableModel* model : models_) model->reset();
  restoreFocusAfterDecision(oldVisible, {});
  redoHistory_.clear();
  emit redoAvailable(false);
  emit decisionChanged();
  emit undoAvailable(true);
  return count;
}

void ComparisonView::syncDecisionsToStore() {
  refreshConflictRows();
  // Clear the mirrored decisions first: an undo removes entries, and stale
  // values would otherwise keep the rows hidden.
  std::fill(store_.decisions.begin(), store_.decisions.end(), model::Inherit);
  store_.decision_log.clear();
  refreshModifiedCount();
  if (!decisions_.hasExplicit()) return;

  // The old implementation compared every explicit path against every record,
  // which was O(paths * decisions) on half-million-row comparisons. Walk each
  // decided subtree through the store's cached child index instead.
  const std::vector<std::vector<int>>& children = store_.children();
  std::vector<int> pending;
  for (const auto& item : decisions_.explicitItems()) {
    const auto found = store_.path_to_id.find(item.first.toStdString());
    if (found == store_.path_to_id.end()) continue;
    const int decision = static_cast<int>(item.second);
    pending.clear();
    pending.push_back(found->second);
    while (!pending.empty()) {
      const int id = pending.back();
      pending.pop_back();
      if (id >= 0 && id < static_cast<int>(store_.decisions.size())) {
        store_.decisions[id] = decision;
      }
      if (id >= 0 && id < static_cast<int>(children.size())) {
        for (int child : children[id]) pending.push_back(child);
      }
    }
  }
}

const std::vector<char>& ComparisonView::destinationOnlyBelow() {
  const std::size_t count = store_.paths.size();
  if (destinationOnlyGeneration_ == store_.structure_generation &&
      destinationOnlyBelow_.size() == count) {
    return destinationOnlyBelow_;
  }
  std::vector<char> hasBelow(count, 0);
  std::vector<char> otherBelow(count, 0);
  for (std::size_t i = 0; i < count; ++i) {
    if (i < store_.synthetic.size() && store_.synthetic[i]) continue;
    const bool destinationOnly =
        i < store_.actions.size() && store_.actions[i] == model::DestOnly;
    int parent = i < store_.parents.size() ? store_.parents[i] : -1;
    while (parent >= 0) {
      hasBelow[parent] = 1;
      if (!destinationOnly) otherBelow[parent] = 1;
      parent = parent < static_cast<int>(store_.parents.size()) ? store_.parents[parent] : -1;
    }
  }
  destinationOnlyBelow_.assign(count, 0);
  for (std::size_t i = 0; i < count; ++i) {
    destinationOnlyBelow_[i] = static_cast<char>(hasBelow[i] && !otherBelow[i]);
  }
  destinationOnlyGeneration_ = store_.structure_generation;
  return destinationOnlyBelow_;
}

void ComparisonView::refreshModifiedCount() {
  // The Decisions header count shows explicit decisions that differ from what
  // rsync proposed, like core::Decisions::modifiedCount(): a row's own
  // default (Exclude for destination-only, else Include), or for a folder
  // without its own row, Exclude when everything below it is
  // destination-only. Resolving that through the loaded rows is O(decisions)
  // per edit, so the header follows every decision as it does in qpy
  // instead of only the next plan build.
  int modified = 0;
  if (decisions_.hasExplicit()) {
    const std::vector<char>& onlyDestinationBelow = destinationOnlyBelow();
    const auto items = decisions_.explicitItemsAsHash();
    for (auto it = items.cbegin(); it != items.cend(); ++it) {
      core::Decision fallback = core::Decision::Include;
      const auto found = store_.path_to_id.find(it.key().toStdString());
      if (found != store_.path_to_id.end()) {
        const int id = found->second;
        const bool synthetic =
            id < static_cast<int>(store_.synthetic.size()) && store_.synthetic[id];
        if (!synthetic) {
          if (store_.actions[id] == model::DestOnly) fallback = core::Decision::Exclude;
        } else if (onlyDestinationBelow[id]) {
          fallback = core::Decision::Exclude;
        }
      }
      if (it.value() != fallback) ++modified;
    }
  }
  if (store_.modified_decisions != modified) {
    store_.modified_decisions = modified;
    refreshDecisionHeader();
  }
}

void ComparisonView::onCurrentChanged(int origin, const QModelIndex& index) {
  if (selecting_ || !index.isValid()) return;
  selecting_ = true;
  for (int pane = 0; pane < 3; ++pane) {
    if (pane == origin) continue;
    const QModelIndex target =
        views_[pane]->model()->index(index.row(), visibleColumn(pane));
    views_[pane]->setCurrentIndex(target);
  }
  selecting_ = false;
}

void ComparisonView::onSortIndicatorChanged(int pane, int section,
                                            Qt::SortOrder order) {
  if (sorting_) return;
  (void)pane;
  const int logical = logicalSortColumn(section);
  sorting_ = true;
  store_.sort_column = logical;
  store_.sort_desc = order == Qt::DescendingOrder;
  store_.rebuild_visible();
  for (model::TableModel* model : models_) model->reset();
  for (int other = 0; other < 3; ++other) {
    QHeaderView* header = views_[other]->horizontalHeader();
    const bool blocked = header->blockSignals(true);
    header->setSortIndicator(sortSectionFor(logical, other), order);
    header->blockSignals(blocked);
  }
  sorting_ = false;
}

void ComparisonView::jumpToEdge(int pane, bool last) {
  Q_UNUSED(pane)
  if (store_.visible.empty()) return;
  const int count = static_cast<int>(store_.visible.size());
  for (int offset = 0; offset < count; ++offset) {
    const int row = last ? count - 1 - offset : offset;
    const int id = store_.visible[row];
    if (id < static_cast<int>(store_.is_dir.size()) && store_.is_dir[id]) {
      continue;
    }
    selectRow(row);
    return;
  }
}

void ComparisonView::moveHierarchy(int pane, int direction) {
  Q_UNUSED(pane)
  if (views_.isEmpty() || store_.visible.empty()) return;
  const QModelIndex current = views_.first()->currentIndex();
  if (!current.isValid()) return;
  const int row = current.row();
  if (row < 0 || row >= static_cast<int>(store_.visible.size())) return;
  const int id = store_.visible[row];
  if (direction < 0) {
    int parent = id < static_cast<int>(store_.parents.size())
                     ? store_.parents[id] : -1;
    while (parent >= 0 &&
           (parent >= static_cast<int>(store_.row_of_id.size()) ||
            store_.row_of_id[parent] < 0)) {
      parent = parent < static_cast<int>(store_.parents.size())
                   ? store_.parents[parent] : -1;
    }
    if (parent >= 0) selectRow(store_.row_of_id[parent]);
    return;
  }
  for (int candidateRow = row + 1;
       candidateRow < static_cast<int>(store_.visible.size()); ++candidateRow) {
    const int candidate = store_.visible[candidateRow];
    int ancestor = candidate < static_cast<int>(store_.parents.size())
                       ? store_.parents[candidate] : -1;
    while (ancestor >= 0 && ancestor != id) {
      ancestor = ancestor < static_cast<int>(store_.parents.size())
                     ? store_.parents[ancestor] : -1;
    }
    if (ancestor == id) {
      selectRow(candidateRow);
      return;
    }
  }
}

bool ComparisonView::handleCollapseKey(int pane, int key) {
  if (pane < 0 || pane >= views_.size()) return false;
  const int row = views_.at(pane)->currentIndex().row();
  if (row < 0 || row >= static_cast<int>(store_.visible.size())) return false;
  const int id = store_.visible[row];
  const bool isDir = id < static_cast<int>(store_.is_dir.size()) &&
                     store_.is_dir[id];
  const bool isRoot = isDir && store_.paths[id] == model::DataStore::root_path();

  // Left collapses the folder or moves to its parent; Right expands or steps in.
  if (isDir && !isRoot) {
    const bool collapsed = store_.is_collapsed(id);
    if (key == Qt::Key_Left) {
      if (!collapsed) {
        applyFold(id, true);
      } else {
        int parent = id < static_cast<int>(store_.parents.size())
                         ? store_.parents[id] : -1;
        while (parent >= 0 &&
               (parent >= static_cast<int>(store_.row_of_id.size()) ||
                store_.row_of_id[parent] < 0)) {
          parent = parent < static_cast<int>(store_.parents.size())
                       ? store_.parents[parent] : -1;
        }
        if (parent >= 0) selectRow(store_.row_of_id[parent]);
      }
      return true;
    }
    if (key == Qt::Key_Right) {
      if (collapsed) {
        applyFold(id, false);
      } else if (row + 1 < static_cast<int>(store_.visible.size())) {
        const int candidate = store_.visible[row + 1];
        const int parent = candidate < static_cast<int>(store_.parents.size())
                               ? store_.parents[candidate] : -1;
        if (parent == id) selectRow(row + 1);
      }
      return true;
    }
  }
  if (key == Qt::Key_Left && !isDir) {
    int parent = id < static_cast<int>(store_.parents.size())
                     ? store_.parents[id] : -1;
    while (parent >= 0 &&
           (parent >= static_cast<int>(store_.row_of_id.size()) ||
            store_.row_of_id[parent] < 0)) {
      parent = parent < static_cast<int>(store_.parents.size())
                   ? store_.parents[parent] : -1;
    }
    if (parent >= 0) selectRow(store_.row_of_id[parent]);
    return true;
  }
  return isDir || key == Qt::Key_Left;
}

void ComparisonView::selectPath(const QString& path) {
  // Constant-time path -> id -> row; search stepping called this per match
  // and the old scan compared every visible path.
  const auto found = store_.path_to_id.find(path.toStdString());
  if (found == store_.path_to_id.end()) return;
  const int id = found->second;
  const int row = id < static_cast<int>(store_.row_of_id.size()) ? store_.row_of_id[id] : -1;
  if (row < 0) return;
  selecting_ = true;
  for (int pane = 0; pane < views_.size(); ++pane) selectPaneRow(pane, row);
  selecting_ = false;
}

int ComparisonView::firstItemRow() const {
  // Row 0 is the compared folder in every order; it is the target only
  // when there is nothing else.
  return store_.visible.size() > 1 ? 1 : 0;
}

void ComparisonView::focusPane(int pane) {
  if (pane < 0 || pane >= static_cast<int>(views_.size())) return;
  QTableView* view = views_[pane];
  QModelIndex index = view->currentIndex();
  if (!index.isValid() && view->model()->rowCount() > 0) {
    index = view->model()->index(firstItemRow(), visibleColumn(pane));
    view->selectionModel()->setCurrentIndex(
        index, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
  }
  view->setFocus(Qt::ShortcutFocusReason);
  if (index.isValid()) view->scrollTo(index, QAbstractItemView::EnsureVisible);
}

void ComparisonView::activatePath(const QString& path) {
  const auto found = store_.path_to_id.find(path.toStdString());
  if (found == store_.path_to_id.end()) return;
  const int id = found->second;
  bool expanded = false;
  int parent = id < static_cast<int>(store_.parents.size())
                   ? store_.parents[id] : -1;
  while (parent >= 0) {
    if (parent < static_cast<int>(store_.collapsed.size()) &&
        store_.collapsed[parent]) {
      store_.collapsed[parent] = 0;
      expanded = true;
    }
    parent = parent < static_cast<int>(store_.parents.size())
                 ? store_.parents[parent] : -1;
  }
  if (expanded) {
    store_.rebuild_visible();
    for (model::TableModel* model : models_) model->reset();
  }
  const int row = id < static_cast<int>(store_.row_of_id.size())
                      ? store_.row_of_id[id] : -1;
  if (row < 0) return;
  for (QTableView* view : views_) {
    if (view == nullptr || view->model() == nullptr) continue;
    const QModelIndex index =
        view->model()->index(row, visibleColumn(views_.indexOf(view)));
    if (!index.isValid()) continue;
    view->setCurrentIndex(index);
    view->scrollTo(index, QAbstractItemView::PositionAtCenter);
  }
  if (!views_.isEmpty() && views_.first() != nullptr) {
    views_.first()->setFocus();
  }
}

QStringList ComparisonView::searchMatches(const QString& text) const {
  // qpy's Find rules: a trailing slash matches directories only, a slash
  // inside the pattern searches the path, and * ? [ ] are globs. Matching
  // only moves the selection; it never changes the visible rows.
  QString value = text.trimmed().toLower();
  if (value.isEmpty()) return {};
  const bool directoriesOnly = value.endsWith('/');
  const QString pattern = directoriesOnly ? value.chopped(1) : value;
  if (pattern.isEmpty()) return {};
  const bool isGlob = pattern.contains('*') || pattern.contains('?') ||
                      pattern.contains('[');
  const bool byPath = pattern.contains('/');
  // Optional regex mode (Settings → General): the pattern is a
  // case-insensitive regular expression instead of a glob, matched
  // against the name (or the path when it contains a slash), as
  // directoriesOnly above still applies. An invalid expression simply
  // matches nothing.
  const bool regexMode =
      core::storage::Settings().value(QStringLiteral("search/regex"), false).toBool();
  QRegularExpression expression;
  if (regexMode) {
    const QString source =
        directoriesOnly ? text.trimmed().chopped(1) : text.trimmed();
    expression = QRegularExpression(source,
                                    QRegularExpression::CaseInsensitiveOption);
    if (!expression.isValid()) return {};
  } else if (isGlob) {
    // Substring glob (like plain search): '*' also matches spaces and
    // slashes anywhere in the candidate, not only whole-name matches.
    expression = QRegularExpression(model::globPatternToRegexBody(pattern),
                                    QRegularExpression::CaseInsensitiveOption);
  }
  QStringList matches;
  for (int row = 0; row < static_cast<int>(store_.visible.size()); ++row) {
    const int id = store_.visible[row];
    if (id < 0 || id >= static_cast<int>(store_.paths.size())) continue;
    const bool isDirectory =
        id < static_cast<int>(store_.is_dir.size()) && store_.is_dir[id];
    if (directoriesOnly && !isDirectory) continue;
    const QString candidate = QString::fromStdString(
        byPath ? store_.paths[id] : store_.names[id]).toLower();
    bool hit = false;
    if (regexMode || isGlob) {
      hit = expression.match(candidate).hasMatch();
    } else if (directoriesOnly) {
      hit = candidate == pattern;
    } else {
      hit = candidate.contains(pattern);
    }
    if (hit) matches << QString::fromStdString(store_.paths[id]);
  }
  return matches;
}

void ComparisonView::foldCurrent(int pane, bool collapse) {
  if (pane < 0 || pane >= views_.size()) return;
  const QModelIndex current = views_[pane]->currentIndex();
  if (!current.isValid()) return;
  const int row = current.row();
  if (row < 0 || row >= static_cast<int>(store_.visible.size())) return;
  const int id = store_.visible[row];
  if (id < 0 || id >= static_cast<int>(store_.is_dir.size()) || !store_.is_dir[id]) {
    return;
  }
  const QString path = QString::fromStdString(store_.paths[id]);
  if (path == QString::fromStdString(model::DataStore::root_path())) return;
  applyFold(id, collapse);
  selectPath(path);
}

void ComparisonView::applyFold(int id, bool collapsed) {
  if (id < 0 || id >= static_cast<int>(store_.is_dir.size()) ||
      !store_.is_dir[id]) return;
  // The virtual root is the tree container; folding it hides every row.
  if (store_.paths[id] == model::DataStore::root_path()) return;
  store_.set_collapsed(id, collapsed);
  store_.rebuild_visible();
  for (model::TableModel* model : models_) model->reset();
  // A short tree leaves large parts of each viewport empty. Force a full
  // repaint so stale rows are cleared instead of being painted over the panes
  // below, and refresh the overview counts.
  for (QTableView* view : views_) view->viewport()->update();
  if (id < static_cast<int>(store_.row_of_id.size()) &&
      store_.row_of_id[id] >= 0) {
    selectRow(store_.row_of_id[id]);
  } else if (!store_.visible.empty()) {
    selectRow(0);
  }
  emit viewChanged();
}

void ComparisonView::foldAll(bool collapse) {
  const std::string root = model::DataStore::root_path();
  const auto& children = store_.children();
  for (std::size_t id = 0; id < store_.is_dir.size(); ++id) {
    if (!store_.is_dir[id]) continue;
    if (id < store_.paths.size() && store_.paths[id] == root) continue;
    if (collapse && (id >= children.size() || children[id].empty())) continue;
    store_.set_collapsed(static_cast<int>(id), collapse);
  }
  store_.rebuild_visible();
  for (model::TableModel* model : models_) model->reset();
  if (!store_.visible.empty()) selectRow(0);
  for (QTableView* view : views_) view->viewport()->update();
  emit viewChanged();
}

bool ComparisonView::eventFilter(QObject* watched, QEvent* event) {
  // A pane resize is absorbed by its name column, so manually chosen
  // Items/Size widths survive window resizes.
  if (event->type() == QEvent::Resize) {
    for (int pane : {0, 2}) {
      const bool isView = watched == views_[pane];
      const bool isViewport = watched == views_[pane]->viewport();
      if (isView || isViewport) {
        const int width = isView
                              ? static_cast<QResizeEvent*>(event)->size().width()
                              : views_[pane]->width();
        const int old = paneWidths_[pane];
        if (isView) paneWidths_[pane] = width;
        QHeaderView* header = views_[pane]->horizontalHeader();
        const int nameColumn = pane == 0 ? 0 : 5;
        const int itemsColumn = pane == 0 ? 1 : 6;
        const int sizeColumn = pane == 0 ? 2 : 7;
        if (isView && old > 0 && width != old) {
          header->resizeSection(
              nameColumn,
              qMax(80, header->sectionSize(nameColumn) + width - old));
        }
        // Absolute clamp against the viewport width (not the full view
        // width: the destination pane's vertical scrollbar narrows the
        // viewport, and fitting to the wider header width left a
        // permanent horizontal overflow). Delta absorption alone also
        // leaves a restored too-wide name column overflowing forever.
        const int fixed = header->sectionSize(itemsColumn) +
                          header->sectionSize(sizeColumn);
        const int viewportWidth = views_[pane]->viewport()->width();
        const int fitted = qMax(80, viewportWidth - fixed);
        if (header->sectionSize(nameColumn) > fitted) {
          header->resizeSection(nameColumn, fitted);
        }
        break;
      }
    }
    return false;
  }
  const auto isKey = [](QEvent::Type type) {
    return type == QEvent::KeyPress || type == QEvent::KeyRelease;
  };
  if (isKey(event->type())) {
    auto* key = static_cast<QKeyEvent*>(event);
    const bool shift = key->key() == Qt::Key_Shift;
    if (event->type() == QEvent::KeyPress && shift && !key->isAutoRepeat()) {
      hideFocusedItemTooltip();
      if (focusedPane() >= 0) tooltipHoldTimer_.start();
      return false;
    }
    // A repeated Shift on its own is still the same hold; do not cancel it.
    if (shift && key->isAutoRepeat()) return false;
    // Any other key event means Shift is being used as a modifier (for
    // example Shift+Up to extend a selection). Cancel a pending tooltip
    // instead of showing it later for a row the user has moved away from.
    tooltipHoldTimer_.stop();
    // Auto-repeat does not dismiss a tooltip already on screen, or a held
    // modifier would close it as soon as it appeared.
    if (tooltipShown_ && !key->isAutoRepeat()) hideFocusedItemTooltip();
    return false;
  }
  switch (event->type()) {
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonRelease:
    case QEvent::MouseButtonDblClick:
    case QEvent::MouseMove:
    case QEvent::Wheel:
    case QEvent::FocusOut:
    case QEvent::ApplicationStateChange:
      tooltipHoldTimer_.stop();
      if (tooltipShown_) hideFocusedItemTooltip();
      break;
    default:
      break;
  }
  return false;
}

void ComparisonView::showFocusedItemTooltip() {
  const int pane = focusedPane();
  if (pane < 0 || pane >= views_.size()) return;
  QTableView* view = views_[pane];
  const QModelIndex current = view->currentIndex();
  if (!current.isValid()) return;
  const QModelIndex index =
      view->model()->index(current.row(), visibleColumn(pane));
  if (!index.isValid()) return;
  const QString text = index.data(Qt::ToolTipRole).toString();
  if (text.isEmpty()) return;
  view->scrollTo(index, QAbstractItemView::EnsureVisible);
  QRect rect = view->visualRect(index);
  if (rect.isEmpty()) return;
  const QPoint pos = view->viewport()->mapToGlobal(rect.center());
  QToolTip::showText(pos, text, view, QRect(), 10000);
  tooltipShown_ = true;
  tooltipExpireTimer_.start(10000);
}

void ComparisonView::hideFocusedItemTooltip() {
  tooltipHoldTimer_.stop();
  tooltipExpireTimer_.stop();
  if (!tooltipShown_) return;
  tooltipShown_ = false;
  QToolTip::hideText();
}

void ComparisonView::showContextMenu(int pane, const QPoint& position) {
  showContextMenuForIndex(pane, views_[pane]->indexAt(position), position);
}

void ComparisonView::showContextMenuForIndex(int pane, const QModelIndex& index,
                                            const QPoint& position) {
  QTableView* view = views_[pane];
  const QString path = index.data(Qt::UserRole).toString();
  ContextMenu menu(view);
  menu.setToolTipsVisible(true);
  const auto found = store_.path_to_id.find(path.toStdString());
  const bool isDirectory =
      found != store_.path_to_id.end() &&
      found->second < static_cast<int>(store_.is_dir.size()) &&
      store_.is_dir[found->second] != 0;
  const auto addKeyed = [&menu](const QString& text, Qt::Key key,
                                const std::function<void()>& slot) {
    QAction* action = menu.addAction(
        text + QLatin1Char('\t') + QKeySequence(key).toString());
    QObject::connect(action, &QAction::triggered, action, slot);
    menu.bindKey(key, action);
    return action;
  };
  if (!path.isEmpty()) {
    auto* heading = menu.addAction(path);
    heading->setEnabled(false);
    menu.addSeparator();
  }

  // Clipboard: full path, filename and path relative to the pane root.
  addKeyed(QStringLiteral("Copy Path"), Qt::Key_P, [path]() {
    QApplication::clipboard()->setText(path);
  });
  addKeyed(QStringLiteral("Copy Filename"), Qt::Key_F, [path]() {
    QApplication::clipboard()->setText(path.section('/', -1));
  });
  addKeyed(QStringLiteral("Copy Relative Path"), Qt::Key_R, [path]() {
    QString relative = path;
    while (relative.startsWith('/')) relative.remove(0, 1);
    QApplication::clipboard()->setText(relative);
  });

  // Local endpoints can open the item in the file manager.
  const bool paneLocal = pane == 2 ? destinationLocal_ : sourceLocal_;
  if (paneLocal && !path.isEmpty()) {
    menu.addSeparator();
    if (isDirectory) {
      addKeyed(QStringLiteral("Open Directory"), Qt::Key_D, [this, pane, path]() {
        emit openDirectoryRequested(pane, path);
      });
    } else {
      addKeyed(QStringLiteral("Open File"), Qt::Key_O, [this, pane, path]() {
        emit openFileRequested(pane, path);
      });
      addKeyed(QStringLiteral("Open File in a Directory"), Qt::Key_D,
               [this, pane, path]() {
                 emit openFileInDirectoryRequested(pane, path);
               });
    }
  }

  // The Tools list starts with the diff tool; up to 9 entries appear
  // directly in the menu, the rest in a submenu. Tools without directory
  // support are hidden for folders.
  struct ToolEntry {
    QString name;
    bool diff = false;
  };
  QVector<ToolEntry> tools;
  if (!path.isEmpty()) {
    for (const core::ExternalTool& tool : externalTools_) {
      if (!tool.enabled) continue;
      if (isDirectory && !tool.directories) continue;
      tools.append({tool.name, tool.isDiff});
    }
  }
  if (!tools.isEmpty()) {
    menu.addSeparator();
    constexpr int kDirectTools = 9;
    QMenu* more = nullptr;
    for (int position = 0; position < tools.size(); ++position) {
      const ToolEntry& tool = tools.at(position);
      const bool direct = position < kDirectTools;
      QMenu* target = &menu;
      if (!direct) {
        if (more == nullptr) more = menu.addMenu(QStringLiteral("Open with ..."));
        target = more;
      }
      QString text = QStringLiteral("Open with ") + tool.name;
      if (direct) {
        const Qt::Key key =
            static_cast<Qt::Key>(static_cast<int>(Qt::Key_1) + position);
        text += QLatin1Char('\t') + QKeySequence(key).toString();
        QAction* action = target->addAction(text);
        QObject::connect(action, &QAction::triggered, action,
                         [this, path, pane, tool]() {
                           if (tool.diff) {
                             emit diffRequested(path);
                           } else {
                             emit toolRequested(tool.name, path, pane);
                           }
                         });
        menu.bindKey(key, action);
      } else {
        QAction* action = target->addAction(text);
        QObject::connect(action, &QAction::triggered, action,
                         [this, path, pane, tool]() {
                           if (tool.diff) {
                             emit diffRequested(path);
                           } else {
                             emit toolRequested(tool.name, path, pane);
                           }
                         });
      }
    }
  }
  menu.addSeparator();

  // Decision reset: this item, its subtree, or everything.
  if (pane == 1 && !path.isEmpty()) {
    menu.addAction(QStringLiteral("Reset This Decision"),
                   [this, path]() { resetDecision(path); });
    menu.addAction(QStringLiteral("Reset Subtree Decisions"),
                   [this, path]() { resetSubtreeDecisions(path); });
    auto* resetAll = menu.addAction(QStringLiteral("Reset All Decisions"),
                                    [this]() { resetAllDecisions(); });
    resetAll->setEnabled(decisions_.hasExplicit());
    if (store_.conflicts_visible && !decisions_.conflicts().isEmpty()) {
      menu.addAction(QStringLiteral("Accept rsync default for all changed decisions"),
                     [this]() { acceptDefaultsForConflicts(); });
    }
    menu.addSeparator();
  }

  if (!path.isEmpty()) {
    const auto it = store_.path_to_id.find(path.toStdString());
    const bool isDirectory =
        it != store_.path_to_id.end() &&
        it->second < static_cast<int>(store_.is_dir.size()) &&
        store_.is_dir[it->second] != 0;

    // A real folder (not the root) can become a new endpoint.
    if (isDirectory && path != QString::fromStdString(model::DataStore::root_path())) {
      menu.addAction(QStringLiteral("Use as Source/Destination..."), [this, path]() {
        emit useAsLocationRequested(path);
      });
      menu.addSeparator();
    }

    // Filter and delete phrase menus are built from the item path.
    auto* excludeMenu = menu.addMenu(QStringLiteral("Exclude via Filter"));
    excludeMenu->menuAction()->setText(
        QStringLiteral("Exclude via Filter\t") +
        QKeySequence(Qt::Key_X).toString());
    menu.bindKey(Qt::Key_X, excludeMenu->menuAction());
    for (const core::FilterPhrase& phrase : core::phrasesFor(path, isDirectory)) {
      excludeMenu->addAction(phrase.label, [this, phrase, path]() {
        emit filterRequested(phrase.pattern, path);
      });
    }
    auto* deleteMenu = menu.addMenu(QStringLiteral("Delete on Destination"));
    deleteMenu->menuAction()->setText(
        QStringLiteral("Delete on Destination\t") +
        QKeySequence(Qt::Key_Delete).toString());
    menu.bindKey(Qt::Key_Delete, deleteMenu->menuAction());
    for (const core::FilterPhrase& phrase :
         core::deletePhrasesFor(path, isDirectory)) {
      deleteMenu->addAction(phrase.label, [this, phrase, path]() {
        emit deleteFilterRequested(phrase.pattern, path);
      });
    }
    deleteMenu->addSeparator();
    deleteMenu->addAction(QStringLiteral("Decision only (apply at sync)"),
                          [this, path]() { emit deleteRequested(path); });
    menu.addSeparator();

    // Toggle this item's explicit decision.
    const int decision = static_cast<int>(decisions_.explicitDecision(path));
    if (decision == static_cast<int>(core::Decision::Exclude)) {
      menu.addAction(QStringLiteral("Include Item"),
                     [this, path]() { applyDecision(path, 0); });
    } else if (decision == static_cast<int>(core::Decision::Delete)) {
      menu.addAction(QStringLiteral("Remove Delete Decision"),
                     [this, path]() { applyDecision(path, 0); });
    } else if (it != store_.path_to_id.end() && !store_.decidable(it->second)) {
      QAction* exclude = menu.addAction(QStringLiteral("Exclude Item\tSpace"));
      exclude->setEnabled(false);
      exclude->setToolTip(QStringLiteral(
          "Unchanged items have nothing to synchronize. Use Exclude via "
          "Filter to keep them out of future comparisons."));
    } else {
      menu.addAction(QStringLiteral("Exclude Item\tSpace"),
                     [this, path]() { applyDecision(path, 2); });
    }

    // Collapse / expand this folder or the whole tree.
    menu.addSeparator();
    if (isDirectory) {
      menu.addAction(store_.is_collapsed(it->second)
                         ? QStringLiteral("Expand Folder")
                         : QStringLiteral("Collapse Folder"),
                     [this, pane, it]() {
                       foldCurrent(pane, !store_.is_collapsed(it->second));
                     });
    }
    addKeyed(QStringLiteral("Collapse All Folders"), Qt::Key_C,
             [this]() { foldAll(true); });
    addKeyed(QStringLiteral("Expand All Folders"), Qt::Key_E,
             [this]() { foldAll(false); });
  }
  menu.exec(view->viewport()->mapToGlobal(position));
}

int ComparisonView::focusedPane() const {
  for (int candidate = 0; candidate < views_.size(); ++candidate) {
    if (views_.at(candidate)->hasFocus() ||
        views_.at(candidate)->viewport()->hasFocus()) {
      return candidate;
    }
  }
  return -1;
}

QString ComparisonView::currentPath(int* pane) const {
  const int focus = focusedPane();
  const int target = focus < 0 ? 0 : focus;
  if (pane != nullptr) *pane = target;
  if (target >= views_.size()) return {};
  const QModelIndex index = views_.at(target)->currentIndex();
  if (!index.isValid()) return {};
  return index.data(Qt::UserRole).toString();
}

void ComparisonView::cycleFocus(int direction) {
  const int current = focusedPane();
  const int next = current < 0
                       ? (direction > 0 ? 0 : static_cast<int>(views_.size()) - 1)
                       : (current + direction + views_.size()) % views_.size();
  focusPane(next);
}

void ComparisonView::showContextMenuForCurrent() {
  const int focused = focusedPane();
  const int pane = focused < 0 ? 0 : focused;
  QTableView* view = views_.at(pane);
  const QModelIndex current = view->currentIndex();
  if (!current.isValid()) return;
  // The destination pane hides column 0. Using it for visualRect() gives
  // an empty rectangle at the top of the viewport, so indexAt() picked a
  // different (often the root) row and the menu lost the file actions.
  const QModelIndex visible =
      view->model()->index(current.row(), visibleColumn(pane));
  if (!visible.isValid()) return;
  view->scrollTo(visible);
  showContextMenuForIndex(pane, visible, view->visualRect(visible).center());
}

void ComparisonView::showHeaderMenu(int pane, const QPoint& position) {
  QHeaderView* header = views_[pane]->horizontalHeader();
  QMenu menu(header);
  static const QVector<QPair<QString, int>> names{
      {QStringLiteral("Item"), 0},
      {QStringLiteral("Items"), 1},
      {QStringLiteral("Size"), 2},
      {QStringLiteral("Modified"), 3},
      {QStringLiteral("Size (bytes)"), 9},
  };
  for (const auto& name : names) {
    const int column = (pane == 2 && name.second < 4) ? name.second + 5
                                                      : name.second;
    auto* action = menu.addAction(name.first);
    action->setCheckable(true);
    action->setChecked(!header->isSectionHidden(column));
    action->setEnabled(pane != 1 || column == 4);
    connect(action, &QAction::toggled, header, [header, column](bool checked) {
      header->setSectionHidden(column, !checked);
    });
  }
  menu.exec(header->mapToGlobal(position));
}

}  // namespace qt_rsync::ui
