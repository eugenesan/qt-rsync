#pragma once

#include <QDialog>

class QWidget;

namespace qt_rsync::ui {

// A scrollable Markdown How-To, shown from Help -> How-To and --help.
class HelpDialog : public QDialog {
  Q_OBJECT

 public:
  explicit HelpDialog(QWidget* parent = nullptr);
};

}  // namespace qt_rsync::ui
