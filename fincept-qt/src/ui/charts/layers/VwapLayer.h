#pragma once

#include "ui/charts/SeriesLayer.h"

class QLineSeries;

namespace fincept::core::market {
struct Venue;
}

namespace fincept::ui {

/// VWAP of the trading session with its bands. Bars of a day or longer have none.
class VwapLayer : public SeriesLayer {
    Q_OBJECT
  public:
    explicit VwapLayer(bool show_bands = true, QObject* parent = nullptr);

    /// The market whose sessions count; none (the default): the UTC day, as crypto trades.
    void set_venue(const core::market::Venue* venue) { venue_ = venue; }

    void compute(const QVector<CandleData>& candles) override;
    void attach(QGraphicsScene* scene, QChart* chart) override;
    void detach(QGraphicsScene* scene, QChart* chart) override;

  protected:
    QColor default_color() const override;
    void refresh_theme_colors() override;

  private:
    QColor band_color(int sigma) const;

    bool show_bands_;
    const core::market::Venue* venue_ = nullptr;
    QLineSeries* upper_1_ = nullptr;
    QLineSeries* lower_1_ = nullptr;
    QLineSeries* upper_2_ = nullptr;
    QLineSeries* lower_2_ = nullptr;
    QChart* chart_ref_ = nullptr;

    void attach_band(QLineSeries*& s, QChart* chart, const QColor& color, int width);
    void detach_band(QLineSeries*& s, QChart* chart);
    void update_band(QLineSeries* s, const QVector<int64_t>& ts, const QVector<double>& base,
                     const QVector<double>& dev, double mult);
};

} // namespace fincept::ui
