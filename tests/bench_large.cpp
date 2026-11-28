// Large-tree benchmark: drives the real MainWindow against a fake rsync that
// replays a synthetic comparison, then times the interactive operations that
// matter on big trees (decisions, undo/redo, filters, sort, folding, plan).
//
// Not part of CTest. Build with -DQT_RSYNC_BUILD_BENCH=ON and run:
//   QT_QPA_PLATFORM=offscreen ./build/tests/bench_large [items]
// The default is about 530k items (37k folders, 8-way, 5 levels deep).
// QT_RSYNC_BENCH_CORE_ONLY=1 stops after the core-only phases;
// QT_RSYNC_BENCH_PERF=1 also prints the ScopedPerf phase timings;
// QT_RSYNC_BENCH_GUI_LOAD_MS=N keeps the GUI thread busy for N ms out of
// every 2N ms while rsync runs, to see whether rsync waits on its output.

#include <QAbstractButton>
#include <QApplication>
#include <QCheckBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QLineEdit>
#include <QMetaObject>
#include <QHeaderView>
#include <QTableView>
#include <QTemporaryDir>
#include <QPlainTextEdit>
#include <QTextStream>
#include <QTimer>
#include <QThread>

#include <cstdio>
#include <cstdlib>
#include <functional>

#include "core/Decision.h"
#include "core/Parser.h"
#include "core/Perf.h"
#include "core/Plan.h"
#include "model/DataStore.h"
#include "ui/ActionFilterBar.h"
#include "ui/ComparisonView.h"
#include "ui/MainWindow.h"

using namespace qt_rsync;

namespace {

long rssKiB(const char* field) {
  QFile status(QStringLiteral("/proc/self/status"));
  if (!status.open(QIODevice::ReadOnly)) return -1;
  for (const QByteArray& line : status.readAll().split('\n')) {
    if (line.startsWith(field)) {
      return line.mid(static_cast<int>(qstrlen(field))).trimmed().split(' ').first().toLong();
    }
  }
  return -1;
}

struct Fixture {
  int items = 0;
  int folders = 0;
  QString deepFile;
  QString topFolder;
  QStringList batchFiles;
};

// Writes compare.txt (itemized dry run) and dest.txt (destination listing).
Fixture writeFixture(const QString& dir, int wanted) {
  constexpr int branching = 8;
  constexpr int levels = 5;
  int leaves = 1;
  for (int level = 0; level < levels; ++level) leaves *= branching;
  const int filesPerLeaf = qMax(1, wanted / leaves);

  QFile compare(dir + QStringLiteral("/compare.txt"));
  QFile dest(dir + QStringLiteral("/dest.txt"));
  if (!compare.open(QIODevice::WriteOnly) || !dest.open(QIODevice::WriteOnly)) {
    std::fprintf(stderr, "cannot write the fixture in %s\n", qPrintable(dir));
    std::exit(1);
  }
  QByteArray out;
  QByteArray listing;
  out.reserve(64 << 20);
  listing.reserve(32 << 20);
  Fixture fixture;
  int serial = 0;
  const QByteArray sep("|qpy-rsync|");
  std::function<void(const QByteArray&, int)> walk = [&](const QByteArray& prefix,
                                                         int level) {
    for (int b = 0; b < branching; ++b) {
      const QByteArray folder = prefix + (prefix.isEmpty() ? "" : "/") +
                                QByteArray("dir_") + QByteArray::number(level) +
                                '_' + QByteArray::number(b) +
                                (b == 3 ? QByteArray("_\xc3\xbc\xd0\xb6") : QByteArray());
      out += ".d..t......" + sep + "4096" + sep + "2026/11/20-10:00:00" + sep +
             folder + "/\n";
      listing += "drwxr-xr-x          4,096 2026/11/20 10:00:00 " + folder + "\n";
      ++fixture.folders;
      ++fixture.items;
      if (fixture.topFolder.isEmpty() && level == 0) {
        fixture.topFolder = QString::fromUtf8(folder);
      }
      if (level + 1 < levels) {
        walk(folder, level + 1);
        continue;
      }
      for (int f = 0; f < filesPerLeaf; ++f) {
        ++serial;
        const QByteArray name = folder + "/file_" + QByteArray::number(serial) +
                                (serial % 50 == 0 ? "_\xc3\xa9t\xc3\xa9" : "") +
                                (serial % 3 == 0 ? ".txt" : ".dat");
        // 64-bit: serial * 7919 overflows int past 271k items, and a negative
        // size is not valid rsync output.
        const QByteArray size = QByteArray::number((static_cast<qint64>(serial) * 7919) % 5000000);
        const int kind = serial % 10;
        if (kind < 6) {
          out += ">f+++++++++" + sep + size + sep + "2026/11/21-11:00:00" + sep + name + "\n";
        } else if (kind < 8) {
          out += ">f.st......" + sep + size + sep + "2026/11/21-11:00:00" + sep + name + "\n";
          listing += "-rw-r--r--      " + size + " 2026/11/01 09:00:00 " + name + "\n";
        } else if (kind < 9) {
          out += ".f...p....." + sep + size + sep + "2026/11/21-11:00:00" + sep + name + "\n";
          listing += "-rw-r--r--      " + size + " 2026/11/21 11:00:00 " + name + "\n";
        } else {
          out += "*deleting  " + sep + "0" + sep + sep + name + "\n";
          listing += "-rw-r--r--      " + size + " 2026/10/01 08:00:00 " + name + "\n";
        }
        ++fixture.items;
        if (fixture.deepFile.isEmpty() && serial == filesPerLeaf * 37 + 2) {
          fixture.deepFile = QString::fromUtf8(name);
        }
        if (fixture.batchFiles.size() < 200 && serial > filesPerLeaf * 900 &&
            kind < 6) {
          fixture.batchFiles << QString::fromUtf8(name);
        }
      }
      if (out.size() > (32 << 20)) { compare.write(out); out.clear(); }
      if (listing.size() > (16 << 20)) { dest.write(listing); listing.clear(); }
    }
  };
  walk(QByteArray(), 0);
  compare.write(out);
  dest.write(listing);
  return fixture;
}

void writeFakeRsync(const QString& dir) {
  QFile script(dir + QStringLiteral("/rsync"));
  if (!script.open(QIODevice::WriteOnly)) {
    std::fprintf(stderr, "cannot write the fake rsync in %s\n", qPrintable(dir));
    std::exit(1);
  }
  QTextStream(&script) << "#!/bin/sh\n"
                          "for a in \"$@\"; do\n"
                          "  if [ \"$a\" = --list-only ]; then exec cat '" << dir
                       << "/dest.txt'; fi\n"
                          "done\n"
                          "exec cat '" << dir << "/compare.txt'\n";
  script.close();
  script.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                        QFileDevice::ExeOwner);
}

void settle() {
  for (int i = 0; i < 3; ++i) QCoreApplication::processEvents();
}

double timed(const char* label, const std::function<void()>& action) {
  QElapsedTimer clock;
  clock.start();
  action();
  settle();
  const double ms = clock.nsecsElapsed() / 1e6;
  std::printf("%-44s %10.1f ms\n", label, ms);
  std::fflush(stdout);
  return ms;
}

QCheckBox* box(ui::MainWindow& window, const QString& name) {
  for (QCheckBox* candidate : window.findChildren<QCheckBox*>()) {
    if (candidate->accessibleName() == name) return candidate;
  }
  return nullptr;
}

}  // namespace

int main(int argc, char** argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  QTemporaryDir home;
  qputenv("XDG_CONFIG_HOME", (home.path() + "/config").toUtf8());
  qputenv("XDG_STATE_HOME", (home.path() + "/state").toUtf8());
  qputenv("XDG_CACHE_HOME", (home.path() + "/cache").toUtf8());
  QApplication app(argc, argv);
  const int wanted = argc > 1 ? QString::fromLocal8Bit(argv[1]).toInt() : 500000;

  QTemporaryDir fixtureDir;
  QElapsedTimer clock;
  clock.start();
  const Fixture fixture = writeFixture(fixtureDir.path(), wanted);
  writeFakeRsync(fixtureDir.path());
  std::printf("fixture: %d items, %d folders (%.1f s to generate)\n",
              fixture.items, fixture.folders, clock.elapsed() / 1000.0);

  // Core-only phases, isolated from the UI.
  QFile compareFile(fixtureDir.path() + QStringLiteral("/compare.txt"));
  if (!compareFile.open(QIODevice::ReadOnly)) {
    std::fprintf(stderr, "cannot read %s\n", qPrintable(compareFile.fileName()));
    return 1;
  }
  const QString compareText = QString::fromUtf8(compareFile.readAll());
  core::ParseResult parsed;
  timed("core.parseOutput", [&] { parsed = core::parseOutput(compareText, true); });
  std::printf("  parsed %lld changes\n", static_cast<long long>(parsed.changes.size()));
  if (!parsed.error.isEmpty()) {
    std::printf("  parse error: %s\n", qPrintable(parsed.error));
    return 1;
  }
  core::Decisions decisions;
  timed("core.reconcile (fresh)", [&] { decisions.reconcile(parsed.changes, true); });
  timed("core.buildExecutionPlan (no decisions)", [&] {
    core::buildExecutionPlan(core::SyncProfile{}, parsed.changes, decisions);
  });
  for (int i = 0; i < 64; ++i) {
    decisions.set(parsed.changes.at((i * 7919) % parsed.changes.size()).path,
                  core::Decision::Exclude);
  }
  timed("core.buildExecutionPlan (64 decisions)", [&] {
    core::buildExecutionPlan(core::SyncProfile{}, parsed.changes, decisions);
  });
  timed("core.buildPlanSummary (64 decisions)", [&] {
    core::buildPlanSummary(core::SyncProfile{}, parsed.changes, decisions);
  });
  timed("core.reconcile (64 decisions, inherited)", [&] {
    decisions.reconcile(parsed.changes, true, true);
  });
  parsed = {};
  if (qEnvironmentVariableIsSet("QT_RSYNC_BENCH_CORE_ONLY")) return 0;

  // End-to-end through the real window.
  const QByteArray oldPath = qgetenv("PATH");
  qputenv("PATH", (fixtureDir.path() + ':' + QString::fromLocal8Bit(oldPath)).toLocal8Bit());
  ui::MainWindow window;
  window.resize(1600, 1000);
  window.show();
  settle();
  // Phase timings (ScopedPerf) go to stderr when this is set.
  if (qEnvironmentVariableIsSet("QT_RSYNC_BENCH_PERF")) core::setPerfEnabled(true);
  // Compare refuses local folders that do not exist.
  QDir().mkpath(fixtureDir.path() + QStringLiteral("/src"));
  QDir().mkpath(fixtureDir.path() + QStringLiteral("/dst"));
  window.findChild<QLineEdit*>("source-edit")->setText(fixtureDir.path() + QStringLiteral("/src"));
  window.findChild<QLineEdit*>("destination-edit")->setText(fixtureDir.path() +
                                                            QStringLiteral("/dst"));
  QAbstractButton* compare = nullptr;
  for (QAbstractButton* button : window.findChildren<QAbstractButton*>()) {
    if (button->text() == QLatin1String("Compare")) compare = button;
  }
  auto* status = window.findChild<QLineEdit*>("status-label");
  const long rssBefore = rssKiB("VmRSS:");
  // Optional synthetic GUI-thread load (slow painting, slow machine).
  QTimer load;
  const int loadMs = qEnvironmentVariableIntValue("QT_RSYNC_BENCH_GUI_LOAD_MS");
  if (loadMs > 0) {
    load.setInterval(loadMs);
    QObject::connect(&load, &QTimer::timeout, [loadMs]() {
      QElapsedTimer spin;
      spin.start();
      while (spin.elapsed() < loadMs) {}
    });
    load.start();
  }
  timed("ui.compare (click -> complete)", [&] {
    compare->click();
    while (!status->text().startsWith(QStringLiteral("Comparison complete"))) {
      QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
      if (status->text().startsWith(QStringLiteral("Compare failed"))) break;
    }
  });
  load.stop();
  std::printf("  status: %s\n", qPrintable(status->text()));
  for (QPlainTextEdit* edit : window.findChildren<QPlainTextEdit*>()) {
    for (const QString& line : edit->toPlainText().split('\n')) {
      if (line.contains(QStringLiteral("rsync dry run finished")) ||
          line.contains(QStringLiteral("rsync destination listing finished"))) {
        std::printf("  journal: %s\n", qPrintable(line));
      }
    }
  }
  std::printf("  rss: %ld -> %ld MiB (peak %ld MiB)\n", rssBefore / 1024,
              rssKiB("VmRSS:") / 1024, rssKiB("VmHWM:") / 1024);

  auto* comparison = window.findChild<ui::ComparisonView*>();
  model::DataStore& store = comparison->store();
  std::printf("  visible rows: %zu, store rows: %zu\n", store.visible.size(),
              store.paths.size());

  timed("exclude one deep file", [&] {
    comparison->applyDecision(fixture.deepFile, static_cast<int>(core::Decision::Exclude));
  });
  timed("exclude one top-level folder", [&] {
    comparison->applyDecision(fixture.topFolder, static_cast<int>(core::Decision::Exclude));
  });
  timed("undo (folder)", [&] { comparison->undoDecision(); });
  timed("undo (file)", [&] { comparison->undoDecision(); });
  timed("redo (file)", [&] { comparison->redoDecision(); });
  timed("exclude 200 files as one batch", [&] {
    QMetaObject::invokeMethod(comparison, "startDecisionBatch");
    for (const QString& path : fixture.batchFiles) {
      comparison->applyDecision(path, static_cast<int>(core::Decision::Exclude));
    }
    QMetaObject::invokeMethod(comparison, "endDecisionBatch");
  });
  timed("undo (batch)", [&] { comparison->undoDecision(); });
  timed("redo (batch, 200 decisions)", [&] { comparison->redoDecision(); });
  timed("exclude another deep file", [&] {
    comparison->applyDecision(fixture.deepFile, static_cast<int>(core::Decision::Exclude));
  });

  QCheckBox* create = box(window, QStringLiteral("Show new items"));
  QCheckBox* excluded = box(window, QStringLiteral("Show excluded items"));
  QCheckBox* unchanged = box(window, QStringLiteral("Show unchanged items"));
  if (create != nullptr) {
    timed("filter: hide new", [&] { create->click(); });
    timed("filter: show new", [&] { create->click(); });
  }
  if (excluded != nullptr) {
    timed("filter: show excluded", [&] { excluded->click(); });
    timed("filter: hide excluded", [&] { excluded->click(); });
  }
  Q_UNUSED(unchanged)
  auto* sourceTable = window.findChildren<QTableView*>().value(0);
  timed("sort by size", [&] {
    sourceTable->horizontalHeader()->setSortIndicator(2, Qt::DescendingOrder);
  });
  timed("include a file while sorted by size", [&] {
    comparison->applyDecision(fixture.batchFiles.value(0),
                              static_cast<int>(core::Decision::Include));
  });
  timed("sort by name", [&] {
    sourceTable->horizontalHeader()->setSortIndicator(0, Qt::AscendingOrder);
  });
  timed("collapse all folders", [&] { comparison->foldAll(true); });
  timed("expand all folders", [&] { comparison->foldAll(false); });
  timed("search 'file_12'", [&] {
    const QStringList hits = comparison->searchMatches(QStringLiteral("file_12"));
    std::printf("  %lld matches\n", static_cast<long long>(hits.size()));
  });
  timed("full plan (verify/sync path)", [&] {
    QMetaObject::invokeMethod(&window, "refreshPlan", Q_ARG(bool, false));
  });
  std::printf("  rss after interactions: %ld MiB (peak %ld MiB)\n",
              rssKiB("VmRSS:") / 1024, rssKiB("VmHWM:") / 1024);
  qputenv("PATH", oldPath);
  return 0;
}
