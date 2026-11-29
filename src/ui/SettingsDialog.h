#pragma once

#include <QDialog>

class QLineEdit;
class QPushButton;
class QTableWidget;
class QTabWidget;

class QCheckBox;

namespace qt_rsync::ui {

class SettingsDialog : public QDialog {
  Q_OBJECT
 public:
  explicit SettingsDialog(QWidget* parent = nullptr,
                          const QString& defaultLogPath = QString());
  // Selects the tab of a settings section: "general", "logging", "tools" or
  // "advanced"; anything else selects the first tab.
  void showSection(const QString& section);

 private slots:
  void save();

 private:
  QTabWidget* tabs_ = nullptr;
  QCheckBox* sound_ = nullptr;
  QCheckBox* timing_ = nullptr;
  QCheckBox* debug_ = nullptr;
  QCheckBox* verification_ = nullptr;
  QCheckBox* verificationRsync_ = nullptr;
  QCheckBox* sessionLogging_ = nullptr;
  QLineEdit* logFile_ = nullptr;
  QPushButton* logBrowse_ = nullptr;
  QTableWidget* tools_ = nullptr;
  QLineEdit* diffCommand_ = nullptr;
  QCheckBox* detectInherited_ = nullptr;
  QCheckBox* rawRsync_ = nullptr;
  QCheckBox* twoPass_ = nullptr;
  QCheckBox* inventoryPreload_ = nullptr;
  QLineEdit* rsyncProgram_ = nullptr;
  QTableWidget* colours_ = nullptr;
};

}  // namespace qt_rsync::ui
