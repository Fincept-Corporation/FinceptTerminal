#pragma once
// LiquidityMap.h — the order book through time: every column is one snapshot,
// every row a price, brighter = more size waiting there. Resting orders show as
// horizontal streaks that hold, move away or vanish as the price comes near;
// the price itself runs across as a line.
//
// The map keeps the last `capacity` snapshots it was given. It needs a live
// feed: feed it only while it is on screen, and clear() it on a market change.

#include "ui/theme/ChartStyle.h"

#include <QImage>
#include <QPair>
#include <QVector>
#include <QtGlobal>

namespace fincept::ui {

class LiquidityMap : public PaintedChart {
    Q_OBJECT
  public:
    using Levels = QVector<QPair<double, double>>; ///< price, size

    explicit LiquidityMap(QWidget* parent = nullptr);

    /// One snapshot. Ignored when it is older than the last one or has no two sides.
    void add_snapshot(qint64 ms, const Levels& bids, const Levels& asks);
    void clear();
    int snapshot_count() const { return static_cast<int>(columns_.size()); }

    /// Snapshots kept (default 360).
    void set_capacity(int n);
    /// Formats sizes in the tooltip. Default: compact number. (Prices: set_value_formatter.)
    void set_size_formatter(Formatter formatter);

    QSize sizeHint() const override { return {520, 280}; }
    QSize minimumSizeHint() const override { return {220, 130}; }

  protected:
    void paint_chart(QPainter& p, const QRectF& r) override;
    void paint_overlay(QPainter& p, const QRectF& r) override;
    bool has_data() const override { return columns_.size() >= 2; }
    void on_hover_left() override;
    void mouseMoveEvent(QMouseEvent* e) override;

  private:
    struct Column {
        qint64 ms = 0;
        double mid = 0;
        Levels levels; // both sides
    };
    struct Frame {
        QRectF plot;
        QRectF legend;
        double lo = 0;
        double hi = 1;
        QVector<double> ticks;
        int rows = 0;
    };
    Frame frame(const QRectF& r) const;
    /// Size per price row of one column.
    QVector<double> rows_of(const Column& c, const Frame& f) const;

    QVector<Column> columns_;
    int capacity_ = 360;
    Formatter size_formatter_;
    QPointF hover_{-1, -1};
};

} // namespace fincept::ui
