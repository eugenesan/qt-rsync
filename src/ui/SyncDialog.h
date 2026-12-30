#pragma once

#include <QDialog>

#include <QList>

class QCheckBox;
class QLabel;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QResizeEvent;
class QShowEvent;

#include "core/Command.h"
#include "core/Plan.h"

namespace qt_rsync::ui {

// The review dialog that Synchronize opens: endpoints, counts, the decision
// rules and the rsync command, with Verify and Synchronize Now. It never
// starts rsync itself: Verify asks the caller (verifyRequested) and is told
// the outcome (verificationStarted / verificationFinished); Synchronize Now
// accepts the dialog and the caller runs the sync.
class SyncDialog : public QDialog {
  Q_OBJECT
 public:
  enum class Outcome { Verified, Mismatch, Failed, Cancelled };

  explicit SyncDialog(
      const core::SyncProfile& profile, const core::ExecutionPlan& plan,
      const QString& filterFilePath, QWidget* parent = nullptr,
      bool verified = false, bool secondDryRun = false,
      const QString& rsyncProgram = QStringLiteral("rsync"),
      bool fuzzyTree = false, bool fuzzyTreeExtended = false,
      bool fuzzyTreeLink = false, bool comparisonHidden = false);

  // required: Synchronize Now waits for a successful Verify (the dialog then
  // shows and defaults to Verify). verifyCommand: the rsync command Verify
  // runs, or empty when it checks the reviewed comparison without rsync.
  void setVerification(bool required, const QString& verifyCommand);
  void verificationStarted();
  void verificationFinished(Outcome outcome, const QString& message, bool secondDryRun);

  [[nodiscard]] bool compareAfterSync() const;
  [[nodiscard]] bool dryRunRequested() const;
  [[nodiscard]] bool liveOutputRequested() const;
  [[nodiscard]] bool verifying() const { return verifying_; }

  bool eventFilter(QObject* watched, QEvent* event) override;
  void reject() override;
  void resizeEvent(QResizeEvent* event) override;
  void showEvent(QShowEvent* event) override;

 signals:
  void verifyRequested();
  void stopRequested();

 private:
  void showCommand(bool verify);
  void updateButtons();
  void setDetails(bool secondDryRun);
  void refreshEndpointLabels();

  QCheckBox* compareAfter_ = nullptr;
  QCheckBox* dryRun_ = nullptr;
  QCheckBox* liveOutput_ = nullptr;
  QLabel* comparisonHiddenNote_ = nullptr;
  QLabel* heading_ = nullptr;
  QLabel* details_ = nullptr;
  QLabel* commandLabel_ = nullptr;
  QPlainTextEdit* command_ = nullptr;
  QLabel* state_ = nullptr;
  QProgressBar* progress_ = nullptr;
  QPushButton* verify_ = nullptr;
  QPushButton* synchronize_ = nullptr;
  QPushButton* close_ = nullptr;
  QList<QLabel*> endpointLabels_;
  QString syncCommand_;
  QString verifyCommand_;
  QString fingerprint_;
  bool required_ = false;
  bool verified_ = false;
  bool verifying_ = false;
};

}  // namespace qt_rsync::ui
