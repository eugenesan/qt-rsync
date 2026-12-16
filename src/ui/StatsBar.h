#pragma once

#include <QIcon>
#include <QVector>
#include <QWidget>

#include <QPair>

class QHBoxLayout;
class QLabel;

namespace qt_rsync::ui {

// One-line statistics strip for the overview: the per-action counts and
// sizes. The item total lives in the overview tree's Total row now (with
// the net size change Δ). Labels rather than painted text, so long entries
// cannot be clipped. One tooltip for the whole strip explains every
// category (plain text; the global filter wraps it to the app rule).
class StatsBar : public QWidget {
  Q_OBJECT
 public:
  explicit StatsBar(QWidget* parent = nullptr);

  void setEntries(const QVector<QPair<QString, QString>>& entries);
  void setActionColours(const QVector<QString>& colours);

 private:
  void refreshIcons();

  QHBoxLayout* layout_ = nullptr;
  QVector<QLabel*> icons_;
  QVector<QLabel*> values_;
  QVector<QPair<QString, QString>> entries_;
  QVector<QIcon> actionIcons_;
};

}  // namespace qt_rsync::ui
