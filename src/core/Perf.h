#pragma once

#include <QByteArray>
#include <QElapsedTimer>
#include <QFile>
#include <QString>
#include <QTime>

#include <cstdio>
#include <functional>
#include <utility>

namespace qt_rsync::core {

// Opt-in diagnostics controlled by Settings > Advanced > "Include diagnostics
// in the session log" (logging/timing), or by --debug for one launch. With
// the flag off a ScopedPerf does no work and the normal path is unaffected.
inline bool& perfFlag() {
  static bool enabled = false;
  return enabled;
}
inline QByteArray& perfLogPath() {
  static QByteArray path;
  return path;
}
inline void setPerfEnabled(bool enabled) { perfFlag() = enabled; }
inline bool perfEnabled() { return perfFlag(); }
inline void setPerfLogPath(const QByteArray& path) { perfLogPath() = path; }
// The UI installs a sink so diagnostics reach the journal as well as the log.
// Without a sink the line still goes to the log file or stderr.
inline std::function<void(const QString&)>& perfSink() {
  static std::function<void(const QString&)> sink;
  return sink;
}
inline void setPerfSink(std::function<void(const QString&)> sink) {
  perfSink() = std::move(sink);
}

inline void perfLog(const char* phase, qint64 ms) {
  if (!perfFlag()) return;
  if (const auto& sink = perfSink(); sink) {
    sink(QString::fromLatin1(phase) + QLatin1Char(' ') + QString::number(ms) +
         QStringLiteral(" ms"));
    return;
  }
  const QByteArray line = QTime::currentTime()
                              .toString(QStringLiteral("HH:mm:ss.zzz"))
                              .toLocal8Bit() +
                          " " + QByteArray(phase) + " " +
                          QByteArray::number(ms) + " ms\n";
  if (!perfLogPath().isEmpty()) {
    QFile file(QString::fromLocal8Bit(perfLogPath()));
    if (file.open(QIODevice::Append | QIODevice::Text)) file.write(line);
    return;
  }
  std::fprintf(stderr, "%s", line.constData());
}

class ScopedPerf {
 public:
  explicit ScopedPerf(const char* phase) : phase_(phase), enabled_(perfFlag()) {
    if (enabled_) timer_.start();
  }
  ~ScopedPerf() {
    if (enabled_) perfLog(phase_, timer_.elapsed());
  }

  ScopedPerf(const ScopedPerf&) = delete;
  ScopedPerf& operator=(const ScopedPerf&) = delete;

 private:
  const char* phase_;
  bool enabled_;
  QElapsedTimer timer_;
};

}  // namespace qt_rsync::core
