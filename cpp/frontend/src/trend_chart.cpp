// AIMS Qt frontend — Interactive industrial TrendChart implementation.
#include "trend_chart.h"

#include <QChart>
#include <QContextMenuEvent>
#include <QFile>
#include <QFileDialog>
#include <QMenu>
#include <QMouseEvent>
#include <QPen>
#include <QTextStream>
#include <QTimer>
#include <QToolTip>
#include <QValueAxis>
#include <QWheelEvent>

#include "industrial_theme.h"

namespace aims {

TrendChart::TrendChart(QWidget *parent) : QChartView(parent) {
    series_ = new QLineSeries(this);
    series_->setUseOpenGL(false);  // offscreen/CI-safe

    auto makeLimitSeries = [this](const QColor &color, Qt::PenStyle style) {
        auto *s = new QLineSeries(this);
        s->setUseOpenGL(false);
        QPen pen(color, 1.3, style);
        s->setPen(pen);
        return s;
    };
    lowLine_ = makeLimitSeries(QColor("#F59E0B"), Qt::DashLine);
    highLine_ = makeLimitSeries(QColor("#F59E0B"), Qt::DashLine);
    critLine_ = makeLimitSeries(QColor("#EF4444"), Qt::DashDotLine);

    axisX_ = new QValueAxis(this);
    axisY_ = new QValueAxis(this);
    axisX_->setRange(0, 10000);
    axisY_->setRange(-1, 1);
    axisX_->setTitleText(QStringLiteral("采样点"));

    QChart *chart = new QChart();
    chart->addSeries(series_);
    chart->addSeries(lowLine_);
    chart->addSeries(highLine_);
    chart->addSeries(critLine_);
    chart->addAxis(axisX_, Qt::AlignBottom);
    chart->addAxis(axisY_, Qt::AlignLeft);
    for (QLineSeries *s : {series_, lowLine_, highLine_, critLine_}) {
        s->attachAxis(axisX_);
        s->attachAxis(axisY_);
    }
    chart->legend()->hide();
    chart->setAnimationOptions(QChart::NoAnimation);
    chart->setMargins(QMargins(8, 8, 8, 8));
    setChart(chart);
    applyIndustrialPalette();

    setRenderHint(QPainter::Antialiasing, false);  // 10k points: speed over AA
    setRubberBand(QChartView::RectangleRubberBand);
    setMouseTracking(true);

    flushTimer_ = new QTimer(this);
    flushTimer_->setInterval(100);
    connect(flushTimer_, &QTimer::timeout, this, &TrendChart::flushPending);
    flushTimer_->start();
}

void TrendChart::applyIndustrialPalette() {
    const auto &p = theme::palette(theme::currentMode());
    QChart *c = chart();
    if (!c) return;
    c->setBackgroundBrush(p.bgSurface);
    c->setPlotAreaBackgroundVisible(true);
    c->setPlotAreaBackgroundBrush(p.bgCanvas);
    c->setTitleBrush(p.textPrimary);
    series_->setPen(QPen(p.chartLine, 1.8));
    for (QValueAxis *ax : {axisX_, axisY_}) {
        ax->setLabelsColor(p.textSecondary);
        ax->setTitleBrush(p.textSecondary);
        ax->setGridLineColor(p.chartGrid);
        ax->setLinePenColor(p.border);
    }
}

void TrendChart::setThresholds(std::optional<double> low,
                               std::optional<double> high,
                               std::optional<double> criticalHigh) {
    threshLow_ = low;
    threshHigh_ = high;
    threshCrit_ = criticalHigh;
    updateThresholdLines();
}

void TrendChart::updateThresholdLines() {
    const double x0 = axisX_->min();
    const double x1 = axisX_->max();
    auto setLine = [x0, x1](QLineSeries *s, std::optional<double> y) {
        if (!y.has_value()) {
            s->clear();
        } else {
            s->replace(QVector<QPointF>{QPointF(x0, *y), QPointF(x1, *y)});
        }
    };
    setLine(lowLine_, threshLow_);
    setLine(highLine_, threshHigh_);
    setLine(critLine_, threshCrit_);
}

void TrendChart::flushPending() {
    if (pending_.isEmpty()) return;
    QVector<QPointF> pts = series_->points();
    pts.append(pending_);
    pending_.clear();
    while (pts.size() > maxPoints_) pts.removeFirst();
    series_->replace(pts);
    if (!pts.isEmpty()) {
        const double x1 = pts.last().x();
        origXMin_ = x1 - maxPoints_;
        origXMax_ = x1;
        axisX_->setRange(origXMin_, origXMax_);
        updateThresholdLines();
    }
}

void TrendChart::setPoints(const QVector<QPointF> &points, const QString &name) {
    pending_.clear();
    series_->replace(points);
    if (!name.isEmpty()) series_->setName(name);
    if (!points.isEmpty()) {
        double mn = points[0].y(), mx = points[0].y();
        double x0 = points[0].x(), x1 = points[0].x();
        for (const QPointF &p : points) {
            mn = qMin(mn, p.y());
            mx = qMax(mx, p.y());
            x0 = qMin(x0, p.x());
            x1 = qMax(x1, p.x());
        }
        const double pad = (mx - mn) * 0.05 + 1e-9;
        origYMin_ = mn - pad;
        origYMax_ = mx + pad;
        origXMin_ = x0;
        origXMax_ = qMax(x1, x0 + 1.0);
        axisY_->setRange(origYMin_, origYMax_);
        axisX_->setRange(origXMin_, origXMax_);
        updateThresholdLines();
    }
}

void TrendChart::appendPoint(const QPointF &p) {
    pending_.append(p);
    if (p.y() < axisY_->min()) {
        origYMin_ = p.y();
        axisY_->setMin(p.y());
    }
    if (p.y() > axisY_->max()) {
        origYMax_ = p.y();
        axisY_->setMax(p.y());
    }
    if (pending_.size() >= 100) flushPending();
}

int TrendChart::pointCount() const {
    return (series_ ? series_->count() : 0) + pending_.size();
}

void TrendChart::clear() {
    pending_.clear();
    if (series_) series_->clear();
    lowLine_->clear();
    highLine_->clear();
    critLine_->clear();
}

void TrendChart::resetZoom() {
    chart()->zoomReset();
    axisX_->setRange(origXMin_, origXMax_);
    axisY_->setRange(origYMin_, origYMax_);
    updateThresholdLines();
}

bool TrendChart::exportPng(const QString &filePath) {
    if (filePath.isEmpty()) return false;
    return grab().save(filePath, "PNG");
}

bool TrendChart::exportCsv(const QString &filePath) const {
    if (filePath.isEmpty() || !series_) return false;
    QFile f(filePath);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) return false;
    QTextStream out(&f);
    out << "x,y\n";
    for (const QPointF &pt : series_->points()) {
        out << QString::number(pt.x(), 'g', 12) << ","
            << QString::number(pt.y(), 'g', 12) << "\n";
    }
    return true;
}

void TrendChart::wheelEvent(QWheelEvent *event) {
    if (event->angleDelta().y() > 0) chart()->zoomIn();
    else chart()->zoomOut();
    event->accept();
}

void TrendChart::mouseMoveEvent(QMouseEvent *event) {
    QChartView::mouseMoveEvent(event);
    if (!series_ || series_->count() == 0) return;
    const QPointF val = chart()->mapToValue(event->position(), series_);
    if (chart()->plotArea().contains(event->position())) {
        const QString title = series_->name().isEmpty() ? QStringLiteral("测量值") : series_->name();
        QToolTip::showText(
            event->globalPosition().toPoint(),
            QStringLiteral("%1\nX: %2\nY: %3")
                .arg(title)
                .arg(val.x(), 0, 'f', 1)
                .arg(val.y(), 0, 'f', 4),
            this);
    }
}

void TrendChart::contextMenuEvent(QContextMenuEvent *event) {
    QMenu menu(this);
    auto *resetAct = menu.addAction(QStringLiteral("重置缩放"));
    auto *aaAct = menu.addAction(QStringLiteral("切换平滑抗锯齿"));
    aaAct->setCheckable(true);
    aaAct->setChecked(renderHints().testFlag(QPainter::Antialiasing));
    menu.addSeparator();
    auto *pngAct = menu.addAction(QStringLiteral("导出趋势图 (PNG)..."));
    auto *csvAct = menu.addAction(QStringLiteral("导出曲线数据 (CSV)..."));

    QAction *chosen = menu.exec(event->globalPos());
    if (chosen == resetAct) {
        resetZoom();
    } else if (chosen == aaAct) {
        setRenderHint(QPainter::Antialiasing, aaAct->isChecked());
    } else if (chosen == pngAct) {
        const QString path = QFileDialog::getSaveFileName(
            this, QStringLiteral("导出趋势图"), QStringLiteral("trend.png"),
            QStringLiteral("PNG 图片 (*.png)"));
        exportPng(path);
    } else if (chosen == csvAct) {
        const QString path = QFileDialog::getSaveFileName(
            this, QStringLiteral("导出趋势数据"), QStringLiteral("trend.csv"),
            QStringLiteral("CSV 文件 (*.csv)"));
        exportCsv(path);
    }
}

}  // namespace aims
