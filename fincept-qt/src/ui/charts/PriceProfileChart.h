#pragma once
// PriceProfileChart.h — a price line and, on the same price axis, the volume
// done at each price beside it. The price with the most volume and the range
// around it that holds most of the volume stand out: prices there were accepted
// by both sides, prices outside were not for long.
//
// The volume-by-price maths is the caller's (services/analytics/MarketMicro.h,
// volume_profile()); this widget only draws rows of it.

#include "ui/charts/ChartKit.h"
#include "ui/theme/ChartStyle.h"

#include <QString>
#include <QVector>

#include <limits>

namespace fincept::ui {

/// Volume between two prices, split by the direction of the bars it came from.
struct ProfileRow {
    double low = 0;
    double high = 0;
    double up = 0;
    double down = 0;
    double volume() const { return up + down; }
};

class PriceProfileChart : public PaintedChart {
    Q_OBJECT
  public:
    explicit PriceProfileChart(QWidget* parent = nullptr);

    /// Closes, oldest first (NaN = gap), and the texts under the two ends of the line.
    void set_prices(const QVector<double>& closes, const QString& from = {}, const QString& to = {});
    /// Rows in ascending price; `busiest` and `first`..`last` index into them (−1 = none).
    void set_profile(const QVector<ProfileRow>& rows, int busiest, int first, int last);
    /// A dashed level across the whole chart with its name (average cost, stop, VWAP).
    void add_level(double price, const QString& label, ChartColorRole role = ChartColorRole::Muted);
    void clear_levels();
    void clear();
    /// Formats volumes in the tooltip. Default: compact number.
    void set_volume_formatter(Formatter formatter);

    QSize sizeHint() const override { return {520, 300}; }
    QSize minimumSizeHint() const override { return {220, 140}; }

  protected:
    void paint_chart(QPainter& p, const QRectF& r) override;
    void paint_overlay(QPainter& p, const QRectF& r) override;
    bool has_data() const override { return !rows_.isEmpty(); }
    void on_hover_left() override;
    void mouseMoveEvent(QMouseEvent* e) override;

  private:
    struct Level {
        double price = 0;
        QString label;
        ChartColorRole role = ChartColorRole::Muted;
    };
    struct Frame {
        QRectF line;    // price over time
        QRectF profile; // volume by price
        double lo = 0;
        double hi = 1;
        QVector<double> ticks;
    };
    Frame frame(const QRectF& r) const;

    QVector<double> closes_;
    QString from_;
    QString to_;
    QVector<ProfileRow> rows_;
    int busiest_ = -1;
    int first_ = -1;
    int last_ = -1;
    QVector<Level> levels_;
    Formatter volume_formatter_;
    int hover_ = -1;
};

} // namespace fincept::ui
