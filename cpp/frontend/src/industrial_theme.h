// AIMS Qt frontend — Industrial HMI/SCADA theme engine (ISA-101 inspired).
// Provides high-contrast Dark Control Room (default) and Bright Field Daylight
// themes with semantic alarm colors, crisp tabular numerals, and QSettings persistence.
#pragma once

#include <QApplication>
#include <QColor>
#include <QString>

namespace aims::theme {

enum class Mode {
    Dark,   // Control room / low-ambient lighting (ISA-101 muted slate)
    Light,  // Bright field / sunlit workshop
};

struct Palette {
    QColor bgCanvas;
    QColor bgSurface;
    QColor bgElevated;
    QColor bgSidebar;
    QColor border;
    QColor textPrimary;
    QColor textSecondary;
    QColor accent;
    QColor ok;
    QColor warn;
    QColor critical;
    QColor chartGrid;
    QColor chartLine;
};

Mode savedMode();
void saveMode(Mode mode);
Mode currentMode();
const Palette &palette(Mode mode);
QString buildStyleSheet(Mode mode);
void applyTheme(QApplication &app, Mode mode);
void applySavedTheme(QApplication &app);
Mode toggleTheme(QApplication &app);

}  // namespace aims::theme
