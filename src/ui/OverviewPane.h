#pragma once

#include <QHash>
#include <QPoint>
#include <QSet>
#include <QString>
#include <QWidget>

#include <functional>

#include "core/Decision.h"
#include "core/ExternalTools.h"

#include "model/DataStore.h"
#include "ui/StatsBar.h"

class QTreeView;

namespace qt_rsync::ui {

class OverviewPane : public QWidget {
  Q_OBJECT
 public:
  explicit OverviewPane(QWidget* parent = nullptr);
  ~OverviewPane() override;

  void rebuild(const model::DataStore& store);
  void refreshStats(const model::DataStore& store);
  // Refreshes counts, totals and order after decisions, filters or folding
  // without resetting the tree (expanded folders and selection survive).
  // Falls back to rebuild() when the rows were reloaded or a folder gained
  // or lost its "Files" row.
  void rebuildForDecision(const model::DataStore& store);
  void setActionColours(const QVector<QString>& colours);
  // Column widths for persistence across runs (Item column refits to the
  // remaining width on show, as usual).
  [[nodiscard]] QList<int> columnWidths() const;
  void setColumnWidths(const QList<int>& widths);
  // Visual (default): what the comparison shows. Sync: what the plan
  // synchronizes, with what it leaves out under "Not synced".
  void setSyncMode(const model::DataStore& store, bool sync);
  [[nodiscard]] bool syncMode() const { return syncMode_; }

  bool eventFilter(QObject* watched, QEvent* event) override;

  // Lookups supplied by MainWindow for the folder context menu.
  std::function<core::Decision(const QString&)> explicitDecisionLookup;
  std::function<bool(const QString&)> decidableLookup;
  std::function<bool()> canUndoLookup;
  std::function<bool(int)> paneLocalLookup;
  std::function<QVector<core::ExternalTool>()> externalToolsLookup;

 signals:
  void folderActivated(const QString& path);
  void excludeRequested(const QString& path);
  void undoRequested();
  void resetDecisionRequested(const QString& path);
  void filterRequested(const QString& pattern, const QString& path);
  void deleteFilterRequested(const QString& pattern, const QString& path);
  void deleteRequested(const QString& path);
  void diffRequested(const QString& path);
  void toolRequested(const QString& name, const QString& path, int pane);
  void openDirectoryRequested(int pane, const QString& path);
  void useAsLocationRequested(const QString& path);

 private:
  void showFolderMenu(const QString& path, const QPoint& globalPosition);
  void showHeaderMenu(const QPoint& position);
  void fitColumns();
  void sortExpandedFolders(int column, Qt::SortOrder order);
  void updateStats(const model::DataStore& store);
  void rebuild(const model::DataStore& store, bool reuseExpanded);

  QTreeView* tree_;
  model::OverviewModel* model_;
  StatsBar* stats_;
  QSet<QString> expandedPaths_;
  bool firstBuild_ = true;
  bool syncMode_ = false;
  int lastTreeWidth_ = 0;
  QHash<int, int> hiddenColumnWidths_;
  bool fittingColumns_ = false;
  bool disposing_ = false;
  int lastSortSection_ = 1;
  bool rebuildingExpansion_ = false;
};

}  // namespace qt_rsync::ui
