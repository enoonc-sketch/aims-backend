// AIMS Qt frontend — Interactive industrial trend chart (Qt Charts).
// Supports 10k-point batched scrolling, rubber-band zoom, mouse-wheel zoom,
// hover value readout, configurable alarm threshold lines (Low / High / Critical),
// and right-click PNG/CSV export.
#pragma once
#include <QChartView>
#include <QLineSeries>
#include <QPointF>
#include <QValueAxis>
#include <QVector>

#include <optional>

namespace aims {

class TrendChart : public QChartView {
    Q_OBJECT
public:
    explicit TrendChart(QWidget *parent = nullptr);

    // Replace the whole series (e.g. after a trend query).
    void setPoints(const QVector<QPointF> &points, const QString &name = {});
    // Append one point, dropping the oldest past maxPoints_ (live scroll).
    void appendPoint(const QPointF &p);
    void flushPending();
    void setMaxPoints(int n) { maxPoints_ = n; }
    int pointCount() const;
    void clear();

    // Industrial alarm limit reference lines (pass std::nullopt to hide).
    void setThresholds(std::optional<double> low,
                       std::optional<double> high,
                       std::optional<double> criticalHigh = std::nullopt);
    void resetZoom();
    bool exportPng(const QString &filePath);
    bool exportCsv(const QString &filePath) const;

protected:
    void wheelEvent(QWheelEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;

private:
    void updateThresholdLines();
    void applyIndustrialPalette();

    QLineSeries *series_ = nullptr;
    QLineSeries *lowLine_ = nullptr;
    QLineSeries *highLine_ = nullptr;
    QLineSeries *critLine_ = nullptr;
    QValueAxis *axisX_ = nullptr;
    QValueAxis *axisY_ = nullptr;
    QVector<QPointF> pending_;
    QTimer *flushTimer_ = nullptr;
    int maxPoints_ = 10000;
    std::optional<double> threshLow_;
    std::optional<double> threshHigh_;
    std::optional<double> threshCrit_;
    double origXMin_ = 0.0, origXMax_ = 10000.0;
    double origYMin_ = -1.0, origYMax_ = 1.0;
};

}  // namespace aims
