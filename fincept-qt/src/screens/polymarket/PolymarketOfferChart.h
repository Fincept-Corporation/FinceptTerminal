#pragma once
// PolymarketOfferChart — the offers of one side as chances: how many contracts are on offer up to each
// price, with the fee in it. A dot marks the user's order at its size and the chance at which it breaks
// even; a line marks the user's own estimate. What lies left of that line costs less than the estimate
// says it is worth and is filled in the accent colour.

#include "services/prediction/PredictionEdge.h"
#include "ui/theme/ChartStyle.h"

#include <QString>
#include <QVector>

#include <limits>

namespace fincept::screens::polymarket {

class PolymarketOfferChart : public ui::PaintedChart {
    Q_OBJECT
  public:
    explicit PolymarketOfferChart(QWidget* parent = nullptr);

    /// `steps`: offers with the cheapest first. `contracts` and `break_even`: the order (NaN = none).
    /// `estimate`: the user's own chance for this side, 0..1; NaN = none given. `with_fee`: the fee is known and
    /// part of the steps.
    void set_offers(const QVector<services::prediction::OfferStep>& steps, double contracts, double break_even,
                    double estimate, bool with_fee);

    QSize sizeHint() const override { return {460, 260}; }
    QSize minimumSizeHint() const override { return {240, 150}; }

  protected:
    void paint_chart(QPainter& p, const QRectF& r) override;
    void paint_overlay(QPainter& p, const QRectF& r) override;
    bool has_data() const override { return !steps_.isEmpty(); }
    void on_hover_left() override { hover_ = -1; }
    void mouseMoveEvent(QMouseEvent* e) override;

  private:
    struct Frame {
        QRectF plot;
        double x_lo = 0;
        double x_hi = 1;
        double y_hi = 1;
        int shown = 0; ///< offers inside the horizontal range
        int x_decimals = 0;
        QVector<double> x_ticks;
        QVector<double> y_ticks;
        qreal x(double chance) const { return plot.left() + (chance - x_lo) / (x_hi - x_lo) * plot.width(); }
        qreal y(double contracts) const { return plot.bottom() - contracts / y_hi * plot.height(); }
    };
    Frame frame(const QRectF& r) const;

    QVector<services::prediction::OfferStep> steps_;
    double contracts_ = std::numeric_limits<double>::quiet_NaN();
    double break_even_ = std::numeric_limits<double>::quiet_NaN();
    double estimate_ = std::numeric_limits<double>::quiet_NaN();
    bool with_fee_ = false;
    int hover_ = -1;
};

} // namespace fincept::screens::polymarket
