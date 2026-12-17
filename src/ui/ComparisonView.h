#pragma once

#include <QVector>

#include <vector>
#include <QTimer>
#include <QWidget>

#include "core/Change.h"
#include "core/ExternalTools.h"
#include "core/Decision.h"
#include "model/DataStore.h"
#include "ui/ActionFilterBar.h"
#include "ui/DecisionDelegate.h"
#include "ui/NativeDelegate.h"

class QTableView;

namespace qt_rsync::ui {

// Three synchronized panes over one lifted DataStore. Sort/filter/decoration
// live in the C++ models; there is no parallel decision state here.
class ComparisonView : public QWidget {
  Q_OBJECT
 public:
  explicit ComparisonView(QWidget* parent = nullptr);
  ~ComparisonView() override;

  // A held Shift shows the tooltip of the focused item in this view.
  bool eventFilter(QObject* watched, QEvent* event) override;

  [[nodiscard]] model::DataStore& store() { return store_; }
  [[nodiscard]] ActionFilterBar* filterBar() { return filterBar_; }
  void applyFilters();
  void refreshDecisionHeader();
  void setFilterBar(ActionFilterBar* bar);
  void setExternalTools(const QVector<core::ExternalTool>& tools);
  [[nodiscard]] core::Decisions& decisions() { return decisions_; }
  // Loads a new comparison. Decisions are reconciled against it (preserve
  // and detectInherited as in core::Decisions::reconcile) and the undo and
  // redo history, which refers to the previous comparison, is cleared.
  // Returns the number of decisions dropped because they no longer apply.
  int setChanges(const QVector<core::Change>& changes, bool preserve = true,
                 bool detectInherited = false);
  void setShowUnchanged(bool show);
  void setStale(bool stale);
  // Tint (and allow filtering to) the decisions that need review after a
  // re-compare; on only with decisions/detect-inherited, as in qpy.
  void setConflictsVisible(bool visible);
  // Clears every decision that needs review; one undo step.
  int acceptDefaultsForConflicts();
  void setActionColours(const QVector<QString>& colours);
  // Visible column widths for persistence across runs (the name columns
  // refit to the pane widths on show, as usual).
  [[nodiscard]] QList<int> sourceColumnWidths() const;
  [[nodiscard]] QList<int> destinationColumnWidths() const;
  void setSourceColumnWidths(const QList<int>& widths);
  void setDestinationColumnWidths(const QList<int>& widths);
  void setRootNames(const QString& source, const QString& destination,
                    bool sourceLocal = true, bool destinationLocal = true);
  void selectPath(const QString& path);
  // Path and pane of the current row of the focused pane (or pane 0 when
  // nothing has focus). Used to remember where a search started.
  [[nodiscard]] QString currentPath(int* pane = nullptr) const;
  void focusPane(int pane);
  // Moves focus to the next/previous pane, wrapping around.
  void cycleFocus(int direction);
  // Reveal a folder from the overview: expand its ancestors, keep the row
  // centered in all panes and move the keyboard focus to the list.
  void activatePath(const QString& path);
  void jumpToEdge(int pane, bool last);
  void moveHierarchy(int pane, int direction);
  bool handleCollapseKey(int pane, int key);
  [[nodiscard]] QStringList searchMatches(const QString& text) const;
  void foldCurrent(int pane, bool collapse);
  void foldAll(bool collapse);
  void applyFold(int id, bool collapsed);
  void applyDestinationMetadata(
      const QHash<QString, QPair<qlonglong, QString>>& metadata);
  void markDelete(const QString& path);
  void resetDecision(const QString& path);
  void resetSubtreeDecisions(const QString& path);
  void resetAllDecisions();
  void resetExclusions();
  void applyDecision(const QString& path, int decision);
  bool undoDecision();
  bool redoDecision();

 signals:
  void decisionChanged();
  void viewChanged();
  void undoAvailable(bool available);
  void redoAvailable(bool available);
  void batchStarted();
  void batchFinished();
  void filterRequested(const QString& pattern, const QString& path);
  void deleteFilterRequested(const QString& pattern, const QString& path);
  void deleteRequested(const QString& path);
  void diffRequested(const QString& path);
  void openDirectoryRequested(int pane, const QString& path);
  void openFileRequested(int pane, const QString& path);
  void openFileInDirectoryRequested(int pane, const QString& path);
  void useAsLocationRequested(const QString& path);
  void toolRequested(const QString& name, const QString& path, int pane);

 public slots:
  void showContextMenu(int pane, const QPoint& position);
  // Opens the context menu for the current row of the focused comparison
  // pane; Enter and Alt+Enter use this.
  void showContextMenuForCurrent();
  void showHeaderMenu(int pane, const QPoint& position);

 private slots:
  void showFocusedItemTooltip();
  void hideFocusedItemTooltip();
  void startDecisionBatch();
  void endDecisionBatch();

 private:
  void syncDecisionsToStore();
  // Fits both name columns to their panes' current widths (used at
  // startup and deferred after column-width restores, so a restored
  // too-wide column cannot leave a permanent horizontal scrollbar
  // regardless of restore/fit ordering).
  void fitNameColumns();
  void refreshConflictRows();
  void refreshModifiedCount();
  const std::vector<char>& destinationOnlyBelow();
  void onSortIndicatorChanged(int pane, int section, Qt::SortOrder order);
  void onCurrentChanged(int origin, const QModelIndex& index);
  void selectRow(int row);
  void selectPaneRow(int pane, int row);
  [[nodiscard]] int focusedPane() const;
  void showContextMenuForIndex(int pane, const QModelIndex& index,
                               const QPoint& position);
  [[nodiscard]] int firstItemRow() const;
  int visibleColumn(int pane) const;
  void restoreFocusAfterDecision(const std::vector<int>& oldVisible,
                                 const QStringList& affectedPaths);

  QVector<core::ExternalTool> externalTools_;
  bool sourceLocal_ = true;
  bool destinationLocal_ = true;
  bool batching_ = false;
  std::vector<int> batchOldVisible_;
  QStringList batchAffectedPaths_;
  QHash<QString, core::Decision> batchBefore_;
  bool sorting_ = false;
  bool selecting_ = false;

  model::DataStore store_;
  ActionFilterBar* filterBar_ = nullptr;
  core::Decisions decisions_;
  QVector<QTableView*> views_;
  QVector<model::TableModel*> models_;
  QVector<NativeDelegate*> delegates_;
  DecisionKeyFilter* keyFilter_ = nullptr;
  QTimer tooltipHoldTimer_;
  QTimer tooltipExpireTimer_;
  bool tooltipShown_ = false;
  // Last pane widths, so a pane resize is absorbed by the name column while
  // the other columns keep their user-chosen widths.
  int paneWidths_[3] = {0, 0, 0};
  bool fittingName_ = false;
  bool disposing_ = false;
  QVector<QHash<QString, core::Decision>> decisionHistory_;
  QVector<QHash<QString, core::Decision>> redoHistory_;
  // Per row: it has rows below it and all of them are destination-only.
  // Cached per loaded comparison (DataStore::structure_generation).
  std::vector<char> destinationOnlyBelow_;
  std::uint64_t destinationOnlyGeneration_ = ~std::uint64_t{0};
};

}  // namespace qt_rsync::ui
