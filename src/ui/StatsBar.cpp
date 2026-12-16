#include "ui/StatsBar.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QPixmap>

#include "ui/Icons.h"

namespace qt_rsync::ui {
namespace {

const char* const actionLabels[] = {
    "Create", "Update", "Metadata only", "Delete", "Keep in Destination"};

const char* const actionDescriptions[] = {
    "new items: count and total size added on the destination",
    "content-changed items: count and size differential",
    "metadata-only changes: count and total size (content unchanged)",
    "deleted items: count and total size freed on the destination",
    "kept destination-only items: count and their total size"};

const char* const defaultColours[] = {"#208020", "#eab308", "#7c3aed",
                                      "#ef4444", "#a05020"};

QString buildTooltip(const QVector<QPair<QString, QString>>& entries) {
  QString tip;
  for (int action = 0; action < 5; ++action) {
    const QString colour =
        action < entries.size() ? entries.at(action).second
                                : QString::fromLatin1(defaultColours[action]);
    tip += QStringLiteral("<span style=\"color:%1\"><b>%2</b></span> — %3<br>")
               .arg(colour, QString::fromLatin1(actionLabels[action]),
                    QString::fromLatin1(actionDescriptions[action]));
  }
  tip.chop(4);  // trailing <br>
  return tip;
}

}  // namespace

StatsBar::StatsBar(QWidget* parent) : QWidget(parent) {
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  setMinimumHeight(fontMetrics().height() + 10);
  layout_ = new QHBoxLayout(this);
  layout_->setContentsMargins(6, 4, 6, 4);
  layout_->setSpacing(4);
  setToolTip(buildTooltip({}));
  for (int action = 0; action < 5; ++action) {
    if (action > 0) {
      auto* separator = new QLabel(QStringLiteral("⁞"), this);
      layout_->addWidget(separator);
    }
    auto* icon = new QLabel(this);
    auto* value = new QLabel(QStringLiteral("0"), this);
    value->setMinimumWidth(26);
    layout_->addWidget(icon);
    layout_->addWidget(value);
    icons_.append(icon);
    values_.append(value);
  }
}

void StatsBar::setEntries(const QVector<QPair<QString, QString>>& entries) {
  entries_ = entries;
  setToolTip(buildTooltip(entries_));
  for (int action = 0; action < entries_.size(); ++action) {
    if (action >= values_.size()) break;
    // Entries may carry italic-unit markup from the rich size formatter.
    values_.at(action)->setTextFormat(
        entries_.at(action).first.contains(QLatin1Char('<'))
            ? Qt::RichText
            : Qt::PlainText);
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
