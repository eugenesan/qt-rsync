#pragma once

#include <QSet>
#include <QString>
#include <QWidget>

#include "model/DataStore.h"
#include "ui/StatsBar.h"

class QTreeView;

namespace qt_rsync::ui {

class OverviewPane : public QWidget {
  Q_OBJECT
 public:
  explicit OverviewPane(QWidget* parent = nullptr);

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

 signals:
  void folderActivated(const QString& path);
  void excludeRequested(const QString& path);
  void restoreRequested(const QString& path);
  void filterRequested(const QString& pattern, const QString& path);
  void useAsLocationRequested(const QString& path);

 private:
  void showFolderMenu(const QString& path, const QPoint& globalPosition);
  void updateStats(const model::DataStore& store);
  void rebuild(const model::DataStore& store, bool reuseExpanded);

  QTreeView* tree_;
  model::OverviewModel* model_;
  StatsBar* stats_;
  QSet<QString> expandedPaths_;
  bool firstBuild_ = true;
  bool syncMode_ = false;
  int lastTreeWidth_ = 0;
};

}  // namespace qt_rsync::ui
