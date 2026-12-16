#pragma once

#include <QEvent>
#include <QObject>
#include <QWidget>

#include "core/Storage.h"

namespace qt_rsync::ui {

// Persists dialog sizes (Settings → General → Reset window and dialog
// sizes clears them). Only the size is remembered, never the position:
// dialogs keep their usual centered placement, computed from the
// (possibly restored) size. The size is written when the dialog hides
// after being shown (close of a modeless window, end of a modal exec),
// so reopening reuses the size the user last chose.
class DialogSizeSaver : public QObject {
 public:
  DialogSizeSaver(QString name, QObject* parent)
      : QObject(parent), name_(std::move(name)) {}

  bool eventFilter(QObject* watched, QEvent* event) override {
    if (event->type() == QEvent::Hide) {
      auto* window = static_cast<QWidget*>(watched);
      if (window->width() > 0 && window->height() > 0) {
        core::storage::Settings settings;
        settings.setValue(
            QStringLiteral("dialogs/") + name_ + QStringLiteral("/size"),
            core::storage::encodeIntList({window->width(), window->height()}));
        settings.sync();
      }
    }
    return QObject::eventFilter(watched, event);
  }

 private:
  QString name_;
};

// Sizes the window from the saved size for `name`, or `fallback` when
// none is saved (or when no fallback is given and none is saved, the
// window keeps its auto size). Installs the saver for later hides; call
// once while constructing, before showing.
inline void applySavedDialogSize(QWidget& window, const QString& name,
                                 const QSize& fallback = {}) {
  const QList<int> sizes = core::storage::decodeIntList(
      core::storage::Settings()
          .value(QStringLiteral("dialogs/") + name + QStringLiteral("/size"))
          .toString());
  if (sizes.size() == 2 && sizes.at(0) > 0 && sizes.at(1) > 0) {
    window.resize(sizes.at(0), sizes.at(1));
  } else if (!fallback.isEmpty()) {
    window.resize(fallback);
  }
  window.installEventFilter(new DialogSizeSaver(name, &window));
}

}  // namespace qt_rsync::ui
