#pragma once

#include <QEvent>
#include <QObject>
#include <QWidget>

namespace qt_rsync::ui {

// Every dialog in the app is a dependent (transient) window of the main
// window, never a standalone one. Such windows must not be minimized or
// maximized: a maximized transient dialog overrides the main window's
// controls, has no taskbar entry of its own (closing it from the desktop
// hits the app instead), and restores badly. Decoration therefore shows
// only the close button; the window stays resizable by its borders
// (callers set no fixed size). Apply before the window is shown.
//
// The flags alone are not enough on KDE: KWin ignores the motif
// decoration bits and draws minimize/maximize buttons for any resizable
// dialog, and WM shortcuts can maximize regardless of buttons. The event
// filter therefore reverts any maximize/minimize state change right
// away, so functionally only the close button does anything.
class CloseOnlyFilter : public QObject {
 public:
  explicit CloseOnlyFilter(QObject* parent) : QObject(parent) {}

  bool eventFilter(QObject* watched, QEvent* event) override {
    if (event->type() == QEvent::WindowStateChange) {
      auto* window = static_cast<QWidget*>(watched);
      if ((window->windowState() &
           (Qt::WindowMaximized | Qt::WindowMinimized)) != 0) {
        window->showNormal();
      }
    }
    return QObject::eventFilter(watched, event);
  }
};

inline void applyCloseOnlyHints(QWidget& window) {
  window.setWindowFlags(
      (window.windowFlags() & ~Qt::WindowMinMaxButtonsHint &
       ~Qt::WindowContextHelpButtonHint) |
      Qt::WindowCloseButtonHint);
  window.installEventFilter(new CloseOnlyFilter(&window));
}

}  // namespace qt_rsync::ui
