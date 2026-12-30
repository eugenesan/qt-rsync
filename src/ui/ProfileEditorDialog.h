#pragma once

#include <QDialog>

#include <QHash>
#include <QVariant>

#include "core/Profile.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QResizeEvent;

namespace qt_rsync::ui {

// Edits the transfer, preservation, backup and filter options of a profile.
// The Source and Destination endpoints stay in the main window, as in qpy.
class ProfileEditorDialog : public QDialog {
  Q_OBJECT
 public:
  explicit ProfileEditorDialog(const core::SyncProfile& profile,
                               QWidget* parent = nullptr,
                               const QString& section = QStringLiteral("options"));

  [[nodiscard]] core::SyncProfile profile() const { return profile_; }

 protected:
  void resizeEvent(QResizeEvent* event) override;

 private:
  void fitFuzzyHint();
  // The snapshot instance is built from a default profile to supply the
  // per-tab Defaults values; it has no Defaults button of its own.
  ProfileEditorDialog(const core::SyncProfile& profile, QWidget* parent,
                      const QString& section, bool snapshot);

  core::SyncProfile profile_;
  QComboBox* deleteTiming_ = nullptr;
  QComboBox* fuzzy_ = nullptr;
  QLabel* fuzzyHint_ = nullptr;
  QComboBox* wholeFileMode_ = nullptr;
  QCheckBox* fuzzyTreeLink_ = nullptr;
  QHash<QString, QVariant> widgetDefaults_;
};

}  // namespace qt_rsync::ui
