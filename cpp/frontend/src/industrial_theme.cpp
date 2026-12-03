// AIMS Qt frontend — Industrial HMI/SCADA theme engine implementation.
#include "industrial_theme.h"

#include <QFont>
#include <QPalette>
#include <QSettings>

namespace aims::theme {

namespace {
Mode g_mode = Mode::Dark;

const Palette kDarkPalette{
    QColor("#0B1120"),  // bgCanvas
    QColor("#111827"),  // bgSurface
    QColor("#1E293B"),  // bgElevated
    QColor("#0F172A"),  // bgSidebar
    QColor("#334155"),  // border
    QColor("#F1F5F9"),  // textPrimary
    QColor("#94A3B8"),  // textSecondary
    QColor("#38BDF8"),  // accent (industrial cyan-blue)
    QColor("#10B981"),  // ok (emerald)
    QColor("#F59E0B"),  // warn (amber)
    QColor("#EF4444"),  // critical (crimson)
    QColor("#1E293B"),  // chartGrid
    QColor("#38BDF8"),  // chartLine
};

const Palette kLightPalette{
    QColor("#F1F5F9"),  // bgCanvas
    QColor("#FFFFFF"),  // bgSurface
    QColor("#E2E8F0"),  // bgElevated
    QColor("#0F172A"),  // bgSidebar (kept dark for clear navigation hierarchy)
    QColor("#CBD5E1"),  // border
    QColor("#0F172A"),  // textPrimary
    QColor("#475569"),  // textSecondary
    QColor("#0284C7"),  // accent
    QColor("#059669"),  // ok
    QColor("#D97706"),  // warn
    QColor("#DC2626"),  // critical
    QColor("#E2E8F0"),  // chartGrid
    QColor("#0284C7"),  // chartLine
};
}  // namespace

Mode savedMode() {
    QSettings s;
    const QString v = s.value(QStringLiteral("ui/theme"), QStringLiteral("dark")).toString();
    return v == QStringLiteral("light") ? Mode::Light : Mode::Dark;
}

void saveMode(Mode mode) {
    QSettings s;
    s.setValue(QStringLiteral("ui/theme"),
               mode == Mode::Light ? QStringLiteral("light") : QStringLiteral("dark"));
}

Mode currentMode() { return g_mode; }

const Palette &palette(Mode mode) {
    return mode == Mode::Light ? kLightPalette : kDarkPalette;
}

QString buildStyleSheet(Mode mode) {
    const Palette &p = palette(mode);
    const QString hoverBg = mode == Mode::Dark ? QStringLiteral("#263449")
                                               : QStringLiteral("#E2E8F0");
    const QString pressedBg = mode == Mode::Dark ? QStringLiteral("#1D4ED8")
                                                 : QStringLiteral("#0369A1");
    const QString rowAlt = mode == Mode::Dark ? QStringLiteral("#162032")
                                              : QStringLiteral("#F8FAFC");
    const QString inputBg = mode == Mode::Dark ? QStringLiteral("#0F172A")
                                               : QStringLiteral("#FFFFFF");

    return QStringLiteral(R"QSS(
QWidget {
    background-color: %1;
    color: %2;
    font-family: "Microsoft YaHei UI", "Noto Sans CJK SC", "Segoe UI", sans-serif;
    font-size: 13px;
}

QMainWindow, QDialog {
    background-color: %1;
}

/* Top Industrial Header Bar */
QWidget#aimsHeaderBar {
    background-color: %3;
    border-bottom: 1px solid %4;
}
QLabel#aimsBrandBadge {
    background-color: %5;
    color: #0B1120;
    font-weight: 700;
    font-size: 14px;
    padding: 4px 10px;
    border-radius: 4px;
    letter-spacing: 1px;
}
QLabel#aimsPageHeaderTitle {
    background: transparent;
    color: %2;
    font-size: 15px;
    font-weight: 600;
}
QLabel#aimsUserBadge {
    background-color: %6;
    color: %7;
    border: 1px solid %4;
    border-radius: 12px;
    padding: 3px 10px;
    font-size: 12px;
}
QLabel#aimsConnBadge {
    border-radius: 12px;
    padding: 3px 10px;
    font-size: 12px;
    font-weight: 600;
}
QPushButton#aimsAlarmBadge {
    border-radius: 12px;
    padding: 4px 12px;
    font-size: 12px;
    font-weight: 700;
    border: 1px solid transparent;
}

/* Sidebar Navigation */
QListWidget#aimsSidebar {
    background-color: %8;
    color: #CBD5E1;
    border: none;
    border-right: 1px solid %4;
    outline: none;
    padding: 8px 6px;
    font-size: 13px;
}
QListWidget#aimsSidebar::item {
    padding: 9px 12px;
    margin: 2px 0;
    border-radius: 6px;
    border-left: 3px solid transparent;
    color: #CBD5E1;
}
QListWidget#aimsSidebar::item:hover {
    background-color: #1E293B;
    color: #F8FAFC;
}
QListWidget#aimsSidebar::item:selected {
    background-color: #1E3A5F;
    color: #38BDF8;
    border-left: 3px solid #38BDF8;
    font-weight: 600;
}

/* Cards & GroupBoxes */
QGroupBox {
    background-color: %3;
    border: 1px solid %4;
    border-radius: 6px;
    margin-top: 14px;
    padding: 12px 10px 10px 10px;
    font-weight: 600;
}
QGroupBox::title {
    subcontrol-origin: margin;
    left: 10px;
    padding: 0 6px;
    color: %5;
}

/* Buttons */
QPushButton {
    background-color: %6;
    color: %2;
    border: 1px solid %4;
    border-radius: 5px;
    padding: 6px 14px;
    font-weight: 500;
    min-height: 20px;
}
QPushButton:hover {
    background-color: %9;
    border-color: %5;
}
QPushButton:pressed {
    background-color: %10;
    color: #FFFFFF;
}
QPushButton:disabled {
    opacity: 0.5;
    color: %7;
}
QPushButton[primary="true"] {
    background-color: %5;
    color: #0B1120;
    border-color: %5;
    font-weight: 700;
}
QPushButton[primary="true"]:hover {
    background-color: #0EA5E9;
    color: #FFFFFF;
}

/* Inputs */
QLineEdit, QTextEdit, QPlainTextEdit, QComboBox, QSpinBox, QDoubleSpinBox, QDateTimeEdit {
    background-color: %11;
    color: %2;
    border: 1px solid %4;
    border-radius: 4px;
    padding: 5px 8px;
    selection-background-color: %5;
    selection-color: #0B1120;
}
QLineEdit:focus, QTextEdit:focus, QPlainTextEdit:focus, QComboBox:focus,
QSpinBox:focus, QDoubleSpinBox:focus, QDateTimeEdit:focus {
    border: 1px solid %5;
}
QComboBox QAbstractItemView {
    background-color: %3;
    color: %2;
    border: 1px solid %4;
    selection-background-color: %5;
    selection-color: #0B1120;
}

/* Tables (SCADA tabular density) */
QTableWidget, QTableView, QTreeWidget, QTreeView {
    background-color: %3;
    alternate-background-color: %12;
    color: %2;
    gridline-color: %4;
    border: 1px solid %4;
    border-radius: 5px;
    selection-background-color: #1E3A5F;
    selection-color: #F8FAFC;
}
QHeaderView::section {
    background-color: %6;
    color: %2;
    padding: 6px 8px;
    border: none;
    border-right: 1px solid %4;
    border-bottom: 1px solid %4;
    font-weight: 600;
}

/* Tabs */
QTabWidget::pane {
    border: 1px solid %4;
    background-color: %3;
    border-radius: 4px;
}
QTabBar::tab {
    background-color: %6;
    color: %7;
    padding: 7px 16px;
    margin-right: 2px;
    border-top-left-radius: 5px;
    border-top-right-radius: 5px;
    border: 1px solid %4;
    border-bottom: none;
}
QTabBar::tab:selected {
    background-color: %3;
    color: %5;
    font-weight: 600;
    border-bottom: 2px solid %5;
}

/* Status Bar */
QStatusBar {
    background-color: %3;
    color: %7;
    border-top: 1px solid %4;
    font-size: 12px;
}
QStatusBar::item {
    border: none;
}

/* Scrollbars */
QScrollBar:vertical {
    background: %1;
    width: 10px;
    margin: 0;
}
QScrollBar::handle:vertical {
    background: %4;
    min-height: 24px;
    border-radius: 5px;
}
QScrollBar::handle:vertical:hover {
    background: %5;
}
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical {
    height: 0;
}
QScrollBar:horizontal {
    background: %1;
    height: 10px;
    margin: 0;
}
QScrollBar::handle:horizontal {
    background: %4;
    min-width: 24px;
    border-radius: 5px;
}
QScrollBar::handle:horizontal:hover {
    background: %5;
}
QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal {
    width: 0;
}

QToolTip {
    background-color: %6;
    color: %2;
    border: 1px solid %5;
    padding: 4px 8px;
    border-radius: 4px;
}
)QSS")
        .arg(p.bgCanvas.name(),      // %1
             p.textPrimary.name(),   // %2
             p.bgSurface.name(),     // %3
             p.border.name(),        // %4
             p.accent.name(),        // %5
             p.bgElevated.name(),    // %6
             p.textSecondary.name(), // %7
             p.bgSidebar.name(),     // %8
             hoverBg)                // %9
        .arg(pressedBg,              // %10
             inputBg,                // %11
             rowAlt);                // %12
}

void applyTheme(QApplication &app, Mode mode) {
    g_mode = mode;
    app.setStyleSheet(buildStyleSheet(mode));
    const Palette &p = palette(mode);
    QPalette pal;
    pal.setColor(QPalette::Window, p.bgCanvas);
    pal.setColor(QPalette::WindowText, p.textPrimary);
    pal.setColor(QPalette::Base, p.bgSurface);
    pal.setColor(QPalette::AlternateBase, p.bgElevated);
    pal.setColor(QPalette::Text, p.textPrimary);
    pal.setColor(QPalette::Button, p.bgElevated);
    pal.setColor(QPalette::ButtonText, p.textPrimary);
    pal.setColor(QPalette::Highlight, p.accent);
    pal.setColor(QPalette::HighlightedText, QColor("#0B1120"));
    app.setPalette(pal);
}

void applySavedTheme(QApplication &app) {
    applyTheme(app, savedMode());
}

Mode toggleTheme(QApplication &app) {
    const Mode next = (g_mode == Mode::Dark) ? Mode::Light : Mode::Dark;
    saveMode(next);
    applyTheme(app, next);
    return next;
}

}  // namespace aims::theme
