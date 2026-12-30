#pragma once

#include <QColor>
#include <QFont>
#include <QPalette>
#include <QString>
#include <QTextCharFormat>
#include <QVector>

#include "core/Parser.h"

namespace qt_rsync::ui {

// Shared line colouring for the live output window, the log viewer and the
// journal pane. The order of actionColours matches
// core::storage::actionColourKeys(): create, update, metadata, delete,
// destination-only.
inline QTextCharFormat logLineFormat(const QString& line,
                                     const QPalette& palette,
                                     const QVector<QString>& actionColours) {
  static const QStringList defaults{
      QStringLiteral("#208020"), QStringLiteral("#eab308"),
      QStringLiteral("#7c3aed"), QStringLiteral("#ef4444"),
      QStringLiteral("#a05020")};
  auto actionColour = [&](int index) {
    if (index < 0) return QColor();
    const QString value =
        index < actionColours.size()
            ? actionColours.at(index)
            : (index < defaults.size() ? defaults.at(index) : QString());
    // An explicit empty colour means "leave this action unmarked".
    return value.isEmpty() ? QColor() : QColor(value);
  };

  QTextCharFormat format;
  format.setForeground(palette.color(QPalette::Text));
  const auto setColour = [&format](const QColor& colour) {
    if (colour.isValid()) format.setForeground(colour);
  };

  if (line.startsWith(QLatin1String("$ ")) ||
      line.startsWith(QLatin1String("[qt-rsync:")) ||
      line.startsWith(QLatin1String("====="))) {
    setColour(QColor(QStringLiteral("#D97706")));
    format.setFontWeight(QFont::Bold);
    return format;
  }
  const QColor base = palette.color(QPalette::Base);
  const bool darkBackground =
      (base.red() * 299 + base.green() * 587 + base.blue() * 114) / 255 < 128;
  if (core::isRsyncBackupLine(line)) {
    setColour(QColor(QLatin1String(darkBackground ? "#F472B6" : "#DB2777")));
    return format;
  }
  if ((line.startsWith(QLatin1String("found tree basis:")) ||
       line.startsWith(QLatin1String("verified tree basis:"))) &&
      core::parseTreeBasisLine(line).has_value()) {
    setColour(QColor(QLatin1String(darkBackground ? "#60A5FA" : "#2563EB")));
    return format;
  }
  if ((line.contains(QLatin1String("to-chk=")) ||
       line.contains(QLatin1String("ir-chk="))) &&
      core::parseSyncProgress(line).has_value()) {
    setColour(QColor(QLatin1String(darkBackground ? "#9CA3AF" : "#6B7280")));
    format.setFontItalic(true);
    return format;
  }

  const bool fuzzyOption =
      line.contains(QStringLiteral("--fuzzy-tree"),
                    Qt::CaseInsensitive);
  if (fuzzyOption &&
      line.contains(QStringLiteral(": supported"), Qt::CaseInsensitive)) {
    setColour(QColor(QStringLiteral("#15803D")));
    return format;
  }
  if ((fuzzyOption &&
       line.contains(QStringLiteral(": not supported"), Qt::CaseInsensitive)) ||
      line.contains(QStringLiteral("does not support tree-basis detection"),
                    Qt::CaseInsensitive) ||
      line.contains(QStringLiteral("lacks --fuzzy-tree"),
                    Qt::CaseInsensitive) ||
      line.contains(QStringLiteral("cannot be combined with filters"),
                    Qt::CaseInsensitive) ||
      line.contains(QStringLiteral("only has baseline --fuzzy-tree"),
                    Qt::CaseInsensitive)) {
    setColour(QColor(QStringLiteral("#B45309")));
    return format;
  }

  // Itemized lines reach the display as "<code> <path>".
  const int split = line.indexOf(QLatin1Char(' '));
  if (split > 0) {
    const QString code = line.left(split);
    if (code == QLatin1String("*deleting")) {
      setColour(actionColour(3));
      return format;
    }
    if (code.size() >= 11) {
      const QString attributes = code.mid(2, 9);
      if (attributes.contains(QLatin1Char('+'))) {
        setColour(actionColour(0));
        return format;
      }
      const QChar marker = code.at(0);
      if (marker == QLatin1Char('>') || marker == QLatin1Char('<') ||
          marker == QLatin1Char('c') || marker == QLatin1Char('h')) {
        setColour(actionColour(1));
        return format;
      }
      setColour(actionColour(2));
      return format;
    }
  }

  if (line.contains(QStringLiteral("fail"), Qt::CaseInsensitive) ||
      line.contains(QStringLiteral("error"), Qt::CaseInsensitive) ||
      line.contains(QStringLiteral("cancel"), Qt::CaseInsensitive) ||
      line.contains(QStringLiteral("mismatch"), Qt::CaseInsensitive)) {
    setColour(QColor(QStringLiteral("#DC2626")));
  } else if (line.contains(QStringLiteral("complete"), Qt::CaseInsensitive) ||
             line.contains(QStringLiteral("matched"), Qt::CaseInsensitive)) {
    setColour(QColor(QStringLiteral("#15803D")));
  } else if (line.contains(QStringLiteral("warning"), Qt::CaseInsensitive)) {
    setColour(QColor(QStringLiteral("#B45309")));
  }
  return format;
}

}  // namespace qt_rsync::ui
