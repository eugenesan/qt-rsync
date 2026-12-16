#pragma once

#include <QDialog>

class QLineEdit;
class QPushButton;
class QSpinBox;
class QTableWidget;
class QTabWidget;

class QCheckBox;
class QComboBox;

namespace qt_rsync::ui {

class SettingsDialog : public QDialog {
  Q_OBJECT
 public:
  explicit SettingsDialog(QWidget* parent = nullptr);
  // Selects the tab of a settings section: "general", "logging", "tools" or
  // "advanced"; anything else selects the first tab.
  void showSection(const QString& section);

 private slots:
  void save();

 private:
  QTabWidget* tabs_ = nullptr;
  QCheckBox* sound_ = nullptr;
  QCheckBox* searchRegex_ = nullptr;
  QComboBox* sizeBase_ = nullptr;
  QSpinBox* sizeDecimals_ = nullptr;
  QSpinBox* sizeMaxLength_ = nullptr;
  QCheckBox* sizeSpace_ = nullptr;
  QCheckBox* sizeItalicUnits_ = nullptr;
  QCheckBox* timing_ = nullptr;
  QSpinBox* logSizeWarning_ = nullptr;
  QCheckBox* verification_ = nullptr;
  QCheckBox* verificationRsync_ = nullptr;
  QCheckBox* sessionLogging_ = nullptr;
  QTableWidget* tools_ = nullptr;
  QCheckBox* detectInherited_ = nullptr;
  QCheckBox* rawRsync_ = nullptr;
  QCheckBox* rsyncCompare_ = nullptr;
  QCheckBox* rsyncMetadata_ = nullptr;
  QCheckBox* rsyncSynchronization_ = nullptr;
  QCheckBox* rsyncVerification_ = nullptr;
  QCheckBox* twoPass_ = nullptr;
  QCheckBox* inventoryPreload_ = nullptr;
  QLineEdit* rsyncProgram_ = nullptr;
  QTableWidget* colours_ = nullptr;
};

}  // namespace qt_rsync::ui
