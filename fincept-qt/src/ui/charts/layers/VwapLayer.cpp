#include "ui/charts/layers/VwapLayer.h"

#include "ui/charts/ChartDrawings.h"
#include "ui/charts/ChartIndicators.h"
#include "ui/theme/Theme.h"

#include <QChart>
#include <QGraphicsScene>
#include <QLineSeries>

#include <algorithm>
#include <cmath>

namespace fincept::ui {

VwapLayer::VwapLayer(bool show_bands, QObject* parent)
    : SeriesLayer("vwap", "VWAP", QColor(), 2, parent), show_bands_(show_bands) {}

QColor VwapLayer::default_color() const {
    return colors::chart_color(4); // a categorical slot, never a direction colour
}

QColor VwapLayer::band_color(int sigma) const {
    QColor c = line_color();
    c.setAlpha(sigma == 1 ? 60 : 30);
    return c;
}

void VwapLayer::refresh_theme_colors() {
    const auto recolor = [this](QLineSeries* s, int sigma) {
        if (!s)
            return;
        QPen pen = s->pen();
        pen.setColor(band_color(sigma));
        s->setPen(pen);
    };
    recolor(upper_1_, 1);
    recolor(lower_1_, 1);
    recolor(upper_2_, 2);
    recolor(lower_2_, 2);
}

void VwapLayer::compute(const QVector<CandleData>& candles) {
    QVector<double> highs, lows, closes, volumes;
    QVector<int64_t> timestamps, opened;
    const int n = candles.size();
    highs.reserve(n);
    lows.reserve(n);
    closes.reserve(n);
    volumes.reserve(n);
    timestamps.reserve(n);
    opened.reserve(n);

    for (const auto& c : candles) {
        highs.append(c.high);
        lows.append(c.low);
        closes.append(c.close);
        volumes.append(c.volume);
        timestamps.append(c.timestamp);
        opened.append(c.opened());
    }

    constexpr int64_t kDayMs = int64_t(chart_drawings::kDaySecs) * 1000;
    int64_t bar_ms = kDayMs; // the shortest step: gaps at night and at weekends are longer
    for (int i = 1; i < n; ++i) {
        if (opened[i] > opened[i - 1])
            bar_ms = std::min(bar_ms, opened[i] - opened[i - 1]);
    }
    QVector<int> sessions;
    if (bar_ms < kDayMs) {
        sessions.reserve(n);
        chart_drawings::SessionNumbers numbers(int(bar_ms / 1000), venue_);
        for (const int64_t t : opened)
            sessions.append(numbers.of(t).value_or(int(t / kDayMs)));
    }

    const auto [vwap_vals, dev] = indicators::vwap(highs, lows, closes, volumes, sessions);
    update_series_data(timestamps, vwap_vals);

    if (show_bands_) {
        update_band(upper_1_, timestamps, vwap_vals, dev, 1.0);
        update_band(lower_1_, timestamps, vwap_vals, dev, -1.0);
        update_band(upper_2_, timestamps, vwap_vals, dev, 2.0);
        update_band(lower_2_, timestamps, vwap_vals, dev, -2.0);
    }
}

void VwapLayer::attach(QGraphicsScene* scene, QChart* chart) {
    chart_ref_ = chart;
    SeriesLayer::attach(scene, chart);
    if (show_bands_) {
        attach_band(upper_1_, chart, band_color(1), 1);
        attach_band(lower_1_, chart, band_color(1), 1);
        attach_band(upper_2_, chart, band_color(2), 1);
        attach_band(lower_2_, chart, band_color(2), 1);
    }
}

void VwapLayer::detach(QGraphicsScene* scene, QChart* chart) {
    if (show_bands_) {
        detach_band(upper_1_, chart);
        detach_band(lower_1_, chart);
        detach_band(upper_2_, chart);
        detach_band(lower_2_, chart);
    }
    SeriesLayer::detach(scene, chart);
    chart_ref_ = nullptr;
}

void VwapLayer::attach_band(QLineSeries*& s, QChart* chart, const QColor& color, int width) {
    if (!s)
        s = new QLineSeries();
    QPen pen(color);
    pen.setWidth(width);
    pen.setStyle(Qt::DotLine);
    s->setPen(pen);
    if (!chart->series().contains(s))
        chart->addSeries(s);
    for (auto* axis : chart->axes(Qt::Horizontal))
        s->attachAxis(axis);
    for (auto* axis : chart->axes(Qt::Vertical))
        s->attachAxis(axis);
}

void VwapLayer::detach_band(QLineSeries*& s, QChart* chart) {
    if (s && chart->series().contains(s))
        chart->removeSeries(s);
    delete s;
    s = nullptr;
}

void VwapLayer::update_band(QLineSeries* s, const QVector<int64_t>& ts, const QVector<double>& base,
                            const QVector<double>& dev, double mult) {
    if (!s)
        return;
    QList<QPointF> pts;
    pts.reserve(ts.size());
    for (int i = 0; i < ts.size(); ++i) {
        if (!std::isnan(base[i]) && !std::isnan(dev[i]))
            pts.append(QPointF(static_cast<qreal>(ts[i]), base[i] + mult * dev[i]));
    }
    s->replace(pts);
}

} // namespace fincept::ui
