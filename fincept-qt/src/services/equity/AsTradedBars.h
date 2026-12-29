// src/services/equity/AsTradedBars.h
//
// Price bars as they traded.
//
// yfinance_data.py adjusts open to close for splits AND dividends, which makes its close a
// total-return series: the further back, the lower it reads. Shown as a price, compared with
// a price index or divided by earnings it is wrong by every dividend paid since (HSBC over
// five years: +253 % for a price that rose 160 %). On every bar where the two differ the
// script also sends the close adjusted for splits only, "price_close"; as_traded_bars() puts
// the whole bar back on it and keeps the dividend-adjusted close as "adj_close".
#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include <algorithm>

namespace fincept::services::equity {

/// Bars without a "price_close" (nothing was paid since, or a broker's bars) come back as they are.
inline QJsonArray as_traded_bars(const QJsonArray& bars) {
    const QString close_key = QStringLiteral("close"), price_key = QStringLiteral("price_close");
    const QString high_key = QStringLiteral("high"), low_key = QStringLiteral("low");
    QJsonArray out;
    for (const auto& v : bars) {
        QJsonObject bar = v.toObject();
        const double price = bar.take(price_key).toDouble();
        const double adjusted = bar.value(close_key).toDouble();
        if (price > 0.0 && adjusted > 0.0) {
            const double factor = price / adjusted;
            for (const QString& key : {QStringLiteral("open"), high_key, low_key})
                if (bar.value(key).isDouble())
                    bar.insert(key, bar.value(key).toDouble() * factor);
            // A close at the day's high stays there whatever the rounding of the factor.
            if (bar.value(high_key).isDouble())
                bar.insert(high_key, std::max(bar.value(high_key).toDouble(), price));
            if (bar.value(low_key).isDouble())
                bar.insert(low_key, std::min(bar.value(low_key).toDouble(), price));
            bar.insert(close_key, price);
            bar.insert(QStringLiteral("adj_close"), adjusted);
        }
        out.append(bar);
    }
    return out;
}

} // namespace fincept::services::equity
