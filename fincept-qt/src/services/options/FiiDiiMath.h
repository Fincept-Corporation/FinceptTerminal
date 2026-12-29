#pragma once
// FiiDiiMath — reading NSE's daily FII / DII figures, and adding them up. Qt Core only.

#include "services/options/FiiDiiTypes.h"

#include <QDate>
#include <QJsonArray>
#include <QJsonObject>
#include <QLocale>

#include <algorithm>
#include <cmath>
#include <functional>
#include <optional>

namespace fincept::services::options {

/// NSE's answer (api/fiidiiTradeReact) covers its last session, one object per category, amounts as text in
/// crores of rupees:
///   [{"category":"DII","date":"24-Dec-2026","buyValue":"14492.91","sellValue":"12281.71","netValue":"2211.2"},
///    {"category":"FII/FPI", ...}]
/// Nothing unless both categories are there, for the same day and with all their amounts.
inline std::optional<FiiDiiDay> fii_dii_from_nse(const QJsonArray& rows) {
    const auto amount = [](const QJsonObject& o, const char* key, double* out) {
        const QJsonValue v = o.value(QLatin1String(key));
        bool ok = v.isDouble();
        *out = ok ? v.toDouble() : v.toString().trimmed().remove(QLatin1Char(',')).toDouble(&ok);
        return ok && std::isfinite(*out);
    };
    FiiDiiDay day;
    bool fii = false, dii = false;
    for (const QJsonValue& v : rows) {
        const QJsonObject o = v.toObject();
        const QString category = o.value(QLatin1String("category")).toString();
        const bool is_fii = category.startsWith(QLatin1String("FII"), Qt::CaseInsensitive);
        if (!is_fii && !category.startsWith(QLatin1String("DII"), Qt::CaseInsensitive))
            continue;
        const QDate date =
            QLocale::c().toDate(o.value(QLatin1String("date")).toString().trimmed(), QStringLiteral("dd-MMM-yyyy"));
        double buy = 0, sell = 0, net = 0;
        if (!date.isValid() || !amount(o, "buyValue", &buy) || !amount(o, "sellValue", &sell) ||
            !amount(o, "netValue", &net))
            return std::nullopt;
        const QString iso = date.toString(Qt::ISODate);
        if (!day.date_iso.isEmpty() && day.date_iso != iso)
            return std::nullopt;
        day.date_iso = iso;
        (is_fii ? day.fii_buy : day.dii_buy) = buy;
        (is_fii ? day.fii_sell : day.dii_sell) = sell;
        (is_fii ? day.fii_net : day.dii_net) = net;
        (is_fii ? fii : dii) = true;
    }
    return fii && dii ? std::optional<FiiDiiDay>(day) : std::nullopt;
}

/// Net flows over several sessions. The stored days are those on which the terminal asked: a sum over
/// whatever is there would mix weeks, so a missing session is named instead.
struct FiiDiiSum {
    double fii = 0, dii = 0; ///< crores; meaningful only when nothing is missing
    int sessions = 0;
    QVector<QDate> missing; ///< oldest first
};

/// The sessions from `first` to the newest row; with `most` > 0 only that many, counted back from the newest.
inline FiiDiiSum fii_dii_sum(const QVector<FiiDiiDay>& rows, const QDate& first, int most,
                             const std::function<bool(const QDate&)>& is_trading_day) {
    FiiDiiSum sum;
    QDate newest;
    for (const FiiDiiDay& r : rows)
        if (const QDate d = QDate::fromString(r.date_iso, Qt::ISODate);
            d.isValid() && (!newest.isValid() || d > newest))
            newest = d;
    if (!newest.isValid() || !first.isValid())
        return sum;
    for (QDate d = newest; d >= first && (most <= 0 || sum.sessions < most); d = d.addDays(-1)) {
        const QString iso = d.toString(Qt::ISODate);
        const auto row =
            std::find_if(rows.cbegin(), rows.cend(), [&iso](const FiiDiiDay& r) { return r.date_iso == iso; });
        if (row != rows.cend()) {
            sum.fii += row->fii_net;
            sum.dii += row->dii_net;
        } else if (is_trading_day(d)) {
            sum.missing.prepend(d);
        } else {
            continue;
        }
        ++sum.sessions;
    }
    return sum;
}

} // namespace fincept::services::options
