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

// One plain-text paragraph per category. The global ToolTipWrapFilter
// wraps these at hover time (40% of the app width, two lines per
// paragraph, then elided). Rich text with per-category colors was tried
// first, but Qt's rich-text tip label rewraps HTML to its own narrower
// width regardless of pre-broken lines, so colors had to go.
QString buildTooltip() {
  QStringList lines;
  for (int action = 0; action < 5; ++action) {
    lines.append(QString::fromLatin1(actionLabels[action]) +
                 QStringLiteral(" — ") +
                 QString::fromLatin1(actionDescriptions[action]));
  }
  return lines.join(QLatin1Char('\n'));
}

}  // namespace

StatsBar::StatsBar(QWidget* parent) : QWidget(parent) {
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  // Same height as the overview tree's header row (see OverviewPane),
  // so the strip under the tree lines up with that header instead of
  // standing a few pixels taller. The labels are vertically centered,
  // so no vertical layout margins are needed.
  setFixedHeight(qMax(16, fontMetrics().height() + 2));
  layout_ = new QHBoxLayout(this);
  layout_->setContentsMargins(6, 0, 6, 0);
  layout_->setSpacing(4);
  setToolTip(buildTooltip());
  for (int action = 0; action < 5; ++action) {
    if (action > 0) {
      auto* separator = new QLabel(QStringLiteral("⁞"), this);
      // Hover must reach the strip itself (which owns the one tooltip);
      // the display-only labels would otherwise swallow it.
      separator->setAttribute(Qt::WA_TransparentForMouseEvents);
      layout_->addWidget(separator);
    }
    auto* icon = new QLabel(this);
    icon->setAttribute(Qt::WA_TransparentForMouseEvents);
    auto* value = new QLabel(QStringLiteral("0"), this);
    value->setAttribute(Qt::WA_TransparentForMouseEvents);
    value->setMinimumWidth(26);
    layout_->addWidget(icon);
    layout_->addWidget(value);
    icons_.append(icon);
    values_.append(value);
  }
}

void StatsBar::setEntries(const QVector<QPair<QString, QString>>& entries) {
  entries_ = entries;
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
