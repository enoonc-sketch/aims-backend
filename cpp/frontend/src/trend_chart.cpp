// AIMS Qt frontend — TrendChart implementation (Qt Charts, Industrial Light Theme).
#include "trend_chart.h"

#include <QChart>
#include <QMargins>
#include <QPen>
#include <QTimer>
#include <QValueAxis>

namespace aims {

TrendChart::TrendChart(QWidget *parent) : QChartView(parent) {
    series_ = new QLineSeries(this);
    series_->setUseOpenGL(false);
    series_->setPen(QPen(QColor("#1D4ED8"), 2.0));

    axisX_ = new QValueAxis(this);
    axisY_ = new QValueAxis(this);
    axisX_->setRange(0, 10000);
    axisY_->setRange(-1, 1);
    axisX_->setTickCount(6);
    axisY_->setTickCount(5);
    axisX_->setTitleText(QStringLiteral("采样点"));
    axisX_->setLabelsColor(QColor("#64748B"));
    axisY_->setLabelsColor(QColor("#64748B"));
    axisX_->setGridLineColor(QColor("#E2E8F0"));
    axisY_->setGridLineColor(QColor("#E2E8F0"));
    axisX_->setLinePenColor(QColor("#CBD5E1"));
    axisY_->setLinePenColor(QColor("#CBD5E1"));

    auto *chart = new QChart();
    chart->setBackgroundBrush(QBrush(QColor("#FFFFFF")));
    chart->setPlotAreaBackgroundVisible(false);
    chart->setMargins(QMargins(10, 8, 12, 8));
    chart->addSeries(series_);
    chart->addAxis(axisX_, Qt::AlignBottom);
    chart->addAxis(axisY_, Qt::AlignLeft);
    series_->attachAxis(axisX_);
    series_->attachAxis(axisY_);
    chart->legend()->hide();
    chart->setAnimationOptions(QChart::NoAnimation);
    setChart(chart);
    setStyleSheet(QStringLiteral("QChartView { background: #FFFFFF; border: 1px solid #E2E8F0; border-radius: 6px; }"));
    setRenderHint(QPainter::Antialiasing, false);

    flushTimer_ = new QTimer(this);
    flushTimer_->setInterval(100);
    connect(flushTimer_, &QTimer::timeout, this, &TrendChart::flushPending);
    flushTimer_->start();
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
        axisX_->setRange(x1 - maxPoints_, x1);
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
            mn = qMin(mn, p.y()); mx = qMax(mx, p.y());
            x0 = qMin(x0, p.x()); x1 = qMax(x1, p.x());
        }
        const double pad = (mx - mn) * 0.05 + 1e-9;
        axisY_->setRange(mn - pad, mx + pad);
        axisX_->setRange(x0, qMax(x1, x0 + 1));
    }
}

void TrendChart::appendPoint(const QPointF &p) {
    pending_.append(p);
    if (p.y() < axisY_->min()) axisY_->setMin(p.y());
    if (p.y() > axisY_->max()) axisY_->setMax(p.y());
    if (pending_.size() >= 100) flushPending();
}

int TrendChart::pointCount() const {
    return (series_ ? series_->count() : 0) + pending_.size();
}

void TrendChart::clear() {
    pending_.clear();
    if (series_) series_->clear();
}

}  // namespace aims