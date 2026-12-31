#pragma once

#include <QDialog>
#include <QElapsedTimer>
#include <QVector>
#include <QString>
#include <QStringList>

class QCheckBox;
class QLabel;
class QKeyEvent;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QTextCharFormat;
class QTimer;
class QToolButton;

namespace qt_rsync::ui {

// Modeless tail view for one synchronization (or synchronization dry run),
// and log viewer for existing journal/rsync logs. MainWindow feeds it the
// live rsync lines; progress updates replace the previous progress line
// instead of flooding the view. Viewer mode polls the log file for new
// lines and adds beginning/end and previous/next-entry buttons.
class RsyncOutputWindow : public QDialog {
  Q_OBJECT
 public:
  explicit RsyncOutputWindow(QWidget* parent = nullptr, bool embedded = false);

  // Clears the view, shows the command and makes the window visible.
  void beginRun(const QString& title, const QString& commandLine);
  // Loads an existing log file (last 16 MB at most) and shows it.
  // rsyncLoggingDisabled adds an orange note after the file name when the
  // raw rsync log is shown while logging is turned off.
  void showLogFile(const QString& title, const QString& path,
                   bool rsyncLoggingDisabled = false);
  void appendLine(const QString& line);
  void appendLines(const QStringList& lines);
  void finishRun(const QString& status);
  [[nodiscard]] bool isViewerMode() const;
  [[nodiscard]] bool holdsOnlyCopy() const;
  void confirmDiscardClose();
  // Append this live output to the profile's rsync log file and remember
  // which profile log the Save button (and close prompt) writes to.
  void setSaveTarget(const QString& path);
  [[nodiscard]] bool saveLiveOutput();
  [[nodiscard]] bool promptCloseOnlyCopy(QWidget* parent = nullptr);
  [[nodiscard]] QString saveTooltip() const;
  // Colours for create, update_content, update_metadata, delete and
  // destination_only, in that order (see core::storage::actionColourKeys()).
  // An empty entry leaves that operation in the default text colour.
  void setActionColours(const QVector<QString>& colours);
  // With raw rsync logging off, this window is the only record of the run,
  // so the anti-freeze caps must not discard early lines.
  void setRetainAllOutput(bool retain);
  [[nodiscard]] bool retainAllOutput() const { return retainAll_; }
  void activateView();
  [[nodiscard]] QString text() const;
  [[nodiscard]] bool followTail() const;
  [[nodiscard]] bool isEmbedded() const { return embedded_; }
  // Docked mode: the main window's search bar drives this viewer.
  void setDockedSearchQuery(const QString& text);
  void stepDockedSearch(int direction, bool focusResult);
  [[nodiscard]] int dockedSearchCount() const {
    return searchMatches_.size();
  }
  [[nodiscard]] QString dockedSearchStatus() const;

 signals:
  // Emitted when the embedded viewer's Close button asks to return to the
  // comparison pane.
  void closed();
  void searchStateChanged();

 protected:
  void closeEvent(QCloseEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;

 private:
  enum class Mode { Tail, Viewer };

  void scrollToBottomIfFollowing(bool wasAtBottom);
  [[nodiscard]] QTextCharFormat formatForLine(const QString& line) const;
  void jumpToBlock(int blockNumber);
  void jumpToFirst();
  void jumpToLast();
  void jumpEntry(int direction);
  void rebuildEntryBlocks();
  void rebuildEntryBlocksFrom(int firstBlock);
  void refreshSearchMatches();
  void stepSearch(int direction, bool focusResult);
  void findNext();
  void findPrevious();
  void updateSearchHighlights();
  bool eventFilter(QObject* watched, QEvent* event) override;
  void loadLogFile();
  void reloadLogFile();
  void appendNewLogData();
  void formatVisibleBlocks();
  void resetFormatTracker(bool formatted);

  QPlainTextEdit* view_ = nullptr;
  QLineEdit* searchEdit_ = nullptr;
  QLabel* searchStatus_ = nullptr;
  QToolButton* searchPrev_ = nullptr;
  QToolButton* searchNext_ = nullptr;
  QTimer* searchTimer_ = nullptr;
  struct SearchMatch {
    int position = 0;
    int length = 0;
  };
  QVector<SearchMatch> searchMatches_;
  int searchPosition_ = -1;
  QString searchText_;
  QTimer* scrollTimer_ = nullptr;
  bool followScrollPending_ = false;
  bool adjustingFollowScroll_ = false;
  QCheckBox* follow_ = nullptr;
  QLabel* pathLabel_ = nullptr;
  QLabel* logDisabledLabel_ = nullptr;
  QLabel* status_ = nullptr;
  QPushButton* reload_ = nullptr;
  QPushButton* saveButton_ = nullptr;
  QToolButton* navStart_ = nullptr;
  QToolButton* navPrev_ = nullptr;
  QToolButton* navNext_ = nullptr;
  QToolButton* navEnd_ = nullptr;
  QTimer* tailTimer_ = nullptr;
  QString baseTitle_;
  QString runToken_;
  QString saveTarget_;
  QElapsedTimer runClock_;
  QString logPath_;
  qint64 logOffset_ = 0;
  QVector<QString> actionColours_;
  QVector<int> entryBlocks_;
  // Set when appendLines dropped blocks from the front (block numbers
  // shifted); the next entry navigation rebuilds the index first.
  bool entryBlocksStale_ = false;
  Mode mode_ = Mode::Tail;
  bool embedded_ = false;
  bool retainAll_ = false;
  bool discardConfirmed_ = false;
  // Large retained runs insert plain text in bulk and apply line colours
  // lazily to the visible blocks only (a full 200k-line sync stays light).
  QVector<quint8> formattedBlocks_;
  bool formattingVisible_ = false;
  static constexpr int kMaxDocumentBlocks = 10000;
  static constexpr int kLazyFormattingAfter = 2000;
};

}  // namespace qt_rsync::ui
