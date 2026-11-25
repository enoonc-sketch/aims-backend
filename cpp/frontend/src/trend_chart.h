// AIMS Qt frontend — trend chart (Qt Charts).
// The web frontend draws trends on a hand-written canvas; the Qt port uses
// Qt Charts (Qt6 Charts 6.4.2, apt qt6-charts-dev) per the plan §4.2:
// "图表先用 Qt Charts，大数据量再换 QCustomPlot". 10k-point scrolling is
// measured in the Qt Test suite (see tests/test_frontend.cpp).
#pragma once
#include <QChartView>
#include <QLineSeries>
#include <QPointF>
#include <QValueAxis>
#include <QVector>

namespace aims {

class TrendChart : public QChartView {
    Q_OBJECT
public:
    explicit TrendChart(QWidget *parent = nullptr);

    // Replace the whole series (e.g. after a trend query).
    void setPoints(const QVector<QPointF> &points, const QString &name = {});
    // Append one point, dropping the oldest past maxPoints_ (live scroll).
    // Batched: per-point QLineSeries updates cost ~6 ms at a 10k window
    // (each append/remove re-walks the series), so points accumulate in
    // pending_ and flush via a single replace() every 100 points or 100 ms.
    // At the ~1 Hz acquisition rate this is invisible; at high rates it
    // keeps scrolling smooth. pointCount() includes pending points.
    void appendPoint(const QPointF &p);
    void flushPending();
    void setMaxPoints(int n) { maxPoints_ = n; }
    int pointCount() const;
    void clear();

private:
    QLineSeries *series_ = nullptr;
    QValueAxis *axisX_ = nullptr;
    QValueAxis *axisY_ = nullptr;
    QVector<QPointF> pending_;
    QTimer *flushTimer_ = nullptr;
    int maxPoints_ = 10000;
};

}  // namespace aims
