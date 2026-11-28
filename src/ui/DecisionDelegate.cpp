#include "ui/DecisionDelegate.h"

#include <algorithm>

#include "model/DataStore.h"

#include <QApplication>
#include <QKeyEvent>
#include <QSet>
#include <QDebug>
#include <QMouseEvent>
#include <QPainter>
#include <QStyleOptionViewItem>
#include <QTableView>

namespace qt_rsync::ui {
namespace {

int nextDecision(int decision) {
  // Model decisions: Inherit=0, Include=1, Exclude=2, Delete=3.
  return decision == 2 || decision == 3 ? 0 : 2;
}

}  // namespace

DecisionDelegate::DecisionDelegate(QObject* parent)
    : QStyledItemDelegate(parent) {}

void DecisionDelegate::paint(QPainter* painter, const QStyleOptionViewItem& option,
                             const QModelIndex& index) const {
  QStyleOptionViewItem styled(option);
  initStyleOption(&styled, index);
  styled.text.clear();
  styled.icon = QIcon();
  const QWidget* widget = styled.widget;
  QStyle* style = widget != nullptr ? widget->style() : QApplication::style();
  style->drawPrimitive(QStyle::PE_PanelItemViewItem, &styled, painter, widget);

  const int state = index.data(Qt::CheckStateRole).toInt();
  if (state == 0 && index.data(Qt::CheckStateRole).isValid() == false) {
    // A delete decision is represented by the red marker alone.
    painter->save();
    painter->setPen(QPen(QColor("#ef4444"), 2, Qt::SolidLine, Qt::RoundCap));
    const QRect rect = option.rect.adjusted(
        (option.rect.width() - 16) / 2, (option.rect.height() - 16) / 2,
        -(option.rect.width() - 16) / 2, -(option.rect.height() - 16) / 2);
    painter->drawLine(rect.topLeft(), rect.bottomRight());
    painter->drawLine(rect.topRight(), rect.bottomLeft());
    painter->restore();
    return;
  }
  const bool checked = index.data(Qt::CheckStateRole).toInt() == Qt::Checked;
  const int indicator = style->pixelMetric(QStyle::PM_IndicatorWidth, nullptr, widget);
  QRect box(QPoint(), QSize(indicator, indicator));
  box.moveCenter(option.rect.center());
  painter->save();
  if (checked) {
    painter->setPen(Qt::NoPen);
    painter->setBrush(option.palette.color(QPalette::Highlight));
    painter->drawRoundedRect(box, 3, 3);
    painter->setPen(QPen(option.palette.color(QPalette::HighlightedText), 2,
                         Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter->drawLine(box.left() + 3, box.center().y(), box.left() + 6, box.bottom() - 3);
    painter->drawLine(box.left() + 6, box.bottom() - 3, box.right() - 3, box.top() + 3);
  } else {
    painter->setPen(QPen(option.palette.color(QPalette::Mid), 1.5));
    painter->setBrush(Qt::NoBrush);
    painter->drawRoundedRect(box, 3, 3);
  }
  painter->restore();

  // Coloured action glyph, matching the qpy-rsync decision column semantics.
  const QString label =
      index.model()->data(index.siblingAtColumn(4), Qt::DisplayRole).toString();
  QString glyph = QStringLiteral("=");
  QString colour = QStringLiteral("#64748B");
  if (label == QLatin1String("new")) {
    glyph = QStringLiteral("+");
    colour = QStringLiteral("#16A34A");
  } else if (label == QLatin1String("updated")) {
    glyph = QStringLiteral("\u2191");
    colour = QStringLiteral("#EA580C");
  } else if (label == QLatin1String("destination only")) {
    glyph = QStringLiteral("\u2190");
    colour = QStringLiteral("#B45309");
  } else if (label == QLatin1String("delete")) {
    glyph = QStringLiteral("\u00D7");
    colour = QStringLiteral("#DC2626");
  }
  painter->save();
  painter->setPen(QColor(colour));
  QFont font = painter->font();
  font.setBold(true);
  painter->setFont(font);
  painter->drawText(option.rect.adjusted(0, 0, -6, 0),
                    Qt::AlignRight | Qt::AlignVCenter, glyph);
  painter->restore();
}

bool DecisionDelegate::editorEvent(QEvent* event, QAbstractItemModel* model,
                                   const QStyleOptionViewItem& option,
                                   const QModelIndex& index) {
  auto* mouse = dynamic_cast<QMouseEvent*>(event);
  if (mouse == nullptr || mouse->button() != Qt::LeftButton ||
      mouse->type() != QEvent::MouseButtonPress) {
    return QStyledItemDelegate::editorEvent(event, model, option, index);
  }
  const QString path = index.data(Qt::UserRole).toString();
  if (path.isEmpty()) return true;
  const int current = model->data(index, Qt::UserRole + 24).toInt();
  const int next = nextDecision(current);
  emit decisionToggled(path, next);
  return true;
}

DecisionKeyFilter::DecisionKeyFilter(QObject* parent) : QObject(parent) {}

bool DecisionKeyFilter::eventFilter(QObject* watched, QEvent* event) {
  auto* key = dynamic_cast<QKeyEvent*>(event);
  if (key == nullptr || key->key() != Qt::Key_Space ||
      key->type() != QEvent::KeyPress) {
    return false;
  }
  auto* view = dynamic_cast<QTableView*>(watched);
  if (view == nullptr && watched != nullptr) {
    view = dynamic_cast<QTableView*>(watched->parent());
  }
  if (view == nullptr) return false;
  // Read every selected row's decision before the first toggle. Toggling
  // in row order from that snapshot is deterministic; reading the state back
  // after each toggle depended on QSet order (a parent could flip its
  // selected child first) and needed a full scan of the rows per path.
  struct Pending {
    int row;
    QString path;
    int current;
  };
  QVector<Pending> pending;
  QSet<QString> seen;
  const QString root = QString::fromStdString(model::DataStore::root_path());
  if (view->selectionModel() != nullptr) {
    for (const QModelIndex& index : view->selectionModel()->selectedRows()) {
      const QString path = index.data(Qt::UserRole).toString();
      if (path.isEmpty() || path == root) continue;
      const int row = index.row();
      if (row < 0) continue;
      const int decision =
          view->model()->data(view->model()->index(row, 0), Qt::UserRole + 24).toInt();
      if (decision == model::DeleteRequest) continue;
      if (seen.contains(path)) continue;
      seen.insert(path);
      pending.append({row, path, decision});
    }
  }
  std::sort(pending.begin(), pending.end(),
            [](const Pending& left, const Pending& right) { return left.row < right.row; });
  if (!pending.isEmpty()) emit batchStarted();
  for (const Pending& item : pending) {
    emit decisionToggled(item.path, nextDecision(item.current));
  }
  if (!pending.isEmpty()) emit batchFinished();
  return true;
}

}  // namespace qt_rsync::ui
