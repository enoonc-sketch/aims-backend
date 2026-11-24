// AIMS Qt frontend — TrendChart implementation (Qt Charts).
#include "trend_chart.h"

#include <QChart>
#include <QTimer>
#include <QValueAxis>

namespace aims {

TrendChart::TrendChart(QWidget *parent) : QChartView(parent) {
    series_ = new QLineSeries(this);
    series_->setUseOpenGL(false);  // offscreen/CI-safe; OpenGL path untested here
    axisX_ = new QValueAxis(this);
    axisY_ = new QValueAxis(this);
    axisX_->setRange(0, 10000);
    axisY_->setRange(-1, 1);
    axisX_->setTitleText(QStringLiteral("采样点"));
    QChart *chart = new QChart();
    chart->addSeries(series_);
    chart->addAxis(axisX_, Qt::AlignBottom);
    chart->addAxis(axisY_, Qt::AlignLeft);
    series_->attachAxis(axisX_);
    series_->attachAxis(axisY_);
    chart->legend()->hide();
    chart->setAnimationOptions(QChart::NoAnimation);
    setChart(chart);
    setRenderHint(QPainter::Antialiasing, false);  // 10k points: speed over AA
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
