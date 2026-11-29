// AIMS Qt frontend — Industrial Light High-Contrast Theme & Reusable UI Components.
#pragma once

#include <QApplication>
#include <QFrame>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>
#include <QWidget>

namespace aims::ui {

inline QString appStyleSheet() {
    return QStringLiteral(R"(
        QMainWindow, QDialog {
            background-color: #F5F7FA;
            color: #0F172A;
            font-size: 10pt;
        }
        QWidget {
            color: #0F172A;
            font-size: 10pt;
        }
        /* Left navigation rail (196px fixed) */
        QListWidget#NavRail {
            background-color: #FFFFFF;
            border: none;
            border-right: 1px solid #E2E8F0;
            outline: none;
            padding: 8px 6px;
        }
        QListWidget#NavRail::item {
            height: 36px;
            padding: 0 12px;
            border-radius: 6px;
            color: #334155;
            margin: 1px 0;
        }
        QListWidget#NavRail::item:hover:!disabled {
            background-color: #F1F5F9;
            color: #0F172A;
        }
        QListWidget#NavRail::item:selected {
            background-color: #EFF6FF;
            color: #1D4ED8;
            font-weight: 600;
        }
        QListWidget#NavRail::item:disabled {
            height: 26px;
            padding: 6px 8px 2px 8px;
            color: #64748B;
            font-size: 8.5pt;
            font-weight: 700;
            background: transparent;
        }
        /* Cards */
        QFrame[role="card"] {
            background-color: #FFFFFF;
            border: 1px solid #E2E8F0;
            border-radius: 6px;
        }
        QLabel[role="pageTitle"] {
            font-size: 15pt;
            font-weight: 700;
            color: #0F172A;
            padding: 2px 0 6px 0;
        }
        QLabel[role="kpiLabel"] {
            font-size: 9pt;
            color: #64748B;
            font-weight: 500;
        }
        QLabel[role="kpiValue"] {
            font-size: 20pt;
            font-weight: 700;
            color: #0F172A;
        }
        /* Alarm red (#DC2626) reserved strictly for alarm/fault badges */
        QLabel[role="alarmBadge"] {
            background-color: #FEF2F2;
            color: #DC2626;
            border: 1px solid #FECACA;
            border-radius: 4px;
            padding: 2px 8px;
            font-size: 18pt;
            font-weight: 700;
        }
        /* Buttons */
        QPushButton {
            background-color: #FFFFFF;
            color: #0F172A;
            border: 1px solid #CBD5E1;
            border-radius: 6px;
            padding: 6px 14px;
            min-height: 24px;
            font-weight: 500;
        }
        QPushButton:hover {
            background-color: #F8FAFC;
            border-color: #94A3B8;
        }
        QPushButton:pressed {
            background-color: #E2E8F0;
        }
        QPushButton:disabled {
            color: #94A3B8;
            background-color: #F8FAFC;
            border-color: #E2E8F0;
        }
        QPushButton[role="primary"] {
            background-color: #1D4ED8;
            color: #FFFFFF;
            border: 1px solid #1D4ED8;
            font-weight: 600;
        }
        QPushButton[role="primary"]:hover {
            background-color: #1E40AF;
            border-color: #1E40AF;
        }
        /* Danger action: outlined by default, solid red only on hover/pressed */
        QPushButton[role="danger"] {
            background-color: #FFFFFF;
            color: #DC2626;
            border: 1px solid #DC2626;
            font-weight: 500;
        }
        QPushButton[role="danger"]:hover, QPushButton[role="danger"]:pressed {
            background-color: #DC2626;
            color: #FFFFFF;
            border-color: #B91C1C;
        }
        /* Inputs */
        QLineEdit, QComboBox, QSpinBox, QDoubleSpinBox, QTextEdit {
            background-color: #FFFFFF;
            border: 1px solid #CBD5E1;
            border-radius: 6px;
            padding: 5px 8px;
            min-height: 22px;
            color: #0F172A;
        }
        QLineEdit:focus, QComboBox:focus, QSpinBox:focus, QDoubleSpinBox:focus, QTextEdit:focus {
            border-color: #1D4ED8;
        }
        /* Tables */
        QTableWidget {
            background-color: #FFFFFF;
            border: 1px solid #E2E8F0;
            border-radius: 6px;
            gridline-color: #F1F5F9;
            selection-background-color: #EFF6FF;
            selection-color: #0F172A;
        }
        QHeaderView::section {
            background-color: #F8FAFC;
            color: #475569;
            font-weight: 600;
            border: none;
            border-bottom: 1px solid #E2E8F0;
            border-right: 1px solid #F1F5F9;
            padding: 6px 10px;
            min-height: 26px;
        }
        /* Tabs */
        QTabWidget::pane {
            background-color: #FFFFFF;
            border: 1px solid #E2E8F0;
            border-radius: 6px;
            top: -1px;
        }
        QTabBar::tab {
            background-color: #F1F5F9;
            color: #475569;
            border: 1px solid #E2E8F0;
            border-bottom: none;
            border-top-left-radius: 6px;
            border-top-right-radius: 6px;
            padding: 7px 14px;
            margin-right: 3px;
            font-weight: 500;
        }
        QTabBar::tab:selected {
            background-color: #FFFFFF;
            color: #1D4ED8;
            font-weight: 600;
        }
        QStatusBar {
            background-color: #FFFFFF;
            border-top: 1px solid #E2E8F0;
            color: #64748B;
            font-size: 9pt;
        }
    )");
}

inline void applyTheme() {
    if (qApp) qApp->setStyleSheet(appStyleSheet());
}

inline void markPrimary(QPushButton *b) {
    if (!b) return;
    b->setProperty("role", QStringLiteral("primary"));
    b->style()->unpolish(b);
    b->style()->polish(b);
}

inline void markDanger(QPushButton *b) {
    if (!b) return;
    b->setProperty("role", QStringLiteral("danger"));
    b->style()->unpolish(b);
    b->style()->polish(b);
}

inline void styleTable(QTableWidget *t) {
    if (!t) return;
    t->horizontalHeader()->setStretchLastSection(true);
    t->verticalHeader()->setVisible(false);
    t->verticalHeader()->setDefaultSectionSize(36);
    t->setSelectionBehavior(QAbstractItemView::SelectRows);
    t->setSelectionMode(QAbstractItemView::SingleSelection);
    t->setEditTriggers(QAbstractItemView::NoEditTriggers);
    t->setAlternatingRowColors(false);
    t->setShowGrid(true);
}

class KpiCard : public QFrame {
public:
    explicit KpiCard(const QString &title, QWidget *parent = nullptr) : QFrame(parent) {
        setProperty("role", QStringLiteral("card"));
        setMinimumWidth(148);
        auto *lay = new QVBoxLayout(this);
        lay->setContentsMargins(14, 10, 14, 10);
        lay->setSpacing(4);
        titleLabel_ = new QLabel(title, this);
        titleLabel_->setProperty("role", QStringLiteral("kpiLabel"));
        valueLabel_ = new QLabel(QStringLiteral("--"), this);
        valueLabel_->setProperty("role", QStringLiteral("kpiValue"));
        lay->addWidget(titleLabel_);
        lay->addWidget(valueLabel_);
    }

    void setValue(const QString &val, bool alarmHighlight = false) {
        valueLabel_->setText(val.isEmpty() ? QStringLiteral("0") : val);
        const QString role = alarmHighlight ? QStringLiteral("alarmBadge") : QStringLiteral("kpiValue");
        if (valueLabel_->property("role").toString() != role) {
            valueLabel_->setProperty("role", role);
            valueLabel_->style()->unpolish(valueLabel_);
            valueLabel_->style()->polish(valueLabel_);
        }
    }

private:
    QLabel *titleLabel_ = nullptr;
    QLabel *valueLabel_ = nullptr;
};

}  // namespace aims::ui