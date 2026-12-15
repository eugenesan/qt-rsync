#include "ui/StatsBar.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QPixmap>

#include "ui/Icons.h"

namespace qt_rsync::ui {
namespace {

const char* const actionLabels[] = {
    "Create", "Update", "Metadata only", "Delete", "Keep in Destination"};

}  // namespace

StatsBar::StatsBar(QWidget* parent) : QWidget(parent) {
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  setMinimumHeight(fontMetrics().height() + 10);
  layout_ = new QHBoxLayout(this);
  layout_->setContentsMargins(6, 4, 6, 4);
  layout_->setSpacing(4);
  setToolTip(QStringLiteral(
      "Counts by change type for the items summarized in the Total row "
      "above. The icons are the same types."));
  for (int action = 0; action < 5; ++action) {
    auto* icon = new QLabel(this);
    icon->setToolTip(QString::fromLatin1(actionLabels[action]));
    auto* value = new QLabel(QStringLiteral("0"), this);
    value->setMinimumWidth(26);
    value->setToolTip(QString::fromLatin1(actionLabels[action]));
    layout_->addWidget(icon);
    layout_->addWidget(value);
    icons_.append(icon);
    values_.append(value);
  }
  layout_->addStretch(1);
}

void StatsBar::setEntries(const QVector<QPair<QString, QString>>& entries) {
  entries_ = entries;
  for (int action = 0; action < entries_.size(); ++action) {
    if (action >= values_.size()) break;
    values_.at(action)->setText(entries_.at(action).first);
    values_.at(action)->setStyleSheet(
        QStringLiteral("color: %1;").arg(entries_.at(action).second));
  }
  if (actionIcons_.isEmpty()) {
    for (int action = 0; action < 5; ++action) {
      actionIcons_.append(icons::actionIcon(action));
    }
  }
  refreshIcons();
}

void StatsBar::setActionColours(const QVector<QString>& colours) {
  actionIcons_.clear();
  for (int action = 0; action < 5; ++action) {
    if (action < colours.size() && !colours.at(action).isEmpty()) {
      actionIcons_.append(
          icons::actionIcon(action, QColor(colours.at(action))));
    } else {
      actionIcons_.append(icons::actionIcon(action));
    }
  }
  refreshIcons();
}

void StatsBar::refreshIcons() {
  for (int action = 0; action < icons_.size() && action < actionIcons_.size();
       ++action) {
    icons_.at(action)->setPixmap(actionIcons_.at(action).pixmap(16, 16));
  }
}

}  // namespace qt_rsync::ui
