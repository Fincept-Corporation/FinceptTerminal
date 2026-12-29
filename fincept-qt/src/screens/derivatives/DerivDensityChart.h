#pragma once
// DerivDensityChart — how likely the option prices of one expiry make every price at expiry: a curve whose
// area is the chance. The middle half is filled strongest, the two tails (5 % each) in the direction
// colours, and a dashed curve shows a plain bell curve with the same at-the-money volatility. A line splits
// the picture at a price of the user's choice, with the chance on either side; a click moves it.
//
// The curve ends where the quoted strikes end. It has no value axis: only its area means something.

#include "services/options/ImpliedDistribution.h"
#include "ui/theme/ChartStyle.h"

#include <limits>

namespace fincept::screens::deriv {

class DerivDensityChart : public ui::PaintedChart {
    Q_OBJECT
  public:
    explicit DerivDensityChart(QWidget* parent = nullptr);

    /// `spot`: today's price; `level`: where the picture is split (NaN = nowhere). Prices are written with
    /// the value formatter.
    void set_slice(const services::options::implied::Slice& slice, double spot, double level);
    void clear();

    QSize sizeHint() const override { return {560, 260}; }
    QSize minimumSizeHint() const override { return {260, 150}; }

  signals:
    void level_picked(double price);

  protected:
    void paint_chart(QPainter& p, const QRectF& r) override;
    void paint_overlay(QPainter& p, const QRectF& r) override;
    bool has_data() const override { return !curve_.isEmpty(); }
    void on_hover_left() override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;

  private:
    QRectF plot(const QRectF& r) const;
    qreal x_of(const QRectF& plot, double price) const;
    double price_of(const QRectF& plot, qreal x) const;

    services::options::implied::Slice slice_;
    services::options::implied::Outlook outlook_;
    QVector<services::options::implied::DensityPoint> curve_;
    double spot_ = std::numeric_limits<double>::quiet_NaN();
    double level_ = std::numeric_limits<double>::quiet_NaN();
    double hover_ = std::numeric_limits<double>::quiet_NaN(); ///< price under the mouse
};

} // namespace fincept::screens::deriv
