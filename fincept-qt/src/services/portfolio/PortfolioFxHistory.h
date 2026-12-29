// src/services/portfolio/PortfolioFxHistory.h
//
// Daily exchange rates for ledger rows that carry none of their own: which currencies need them,
// for which days, and whether what is loaded reaches far enough. A rate of a day is final only once
// that day is over, so a series asked for on the day of the last trade is asked for again later.
// Pure logic (Qt Core only, no clock), tested by tests/tst_portfolio_fx_history.cpp.
#pragma once

#include "core/market/InstrumentCurrency.h"
#include "screens/portfolio/PortfolioTypes.h"
#include "services/portfolio/PortfolioLots.h"

#include <QDate>
#include <QDateTime>
#include <QHash>
#include <QMap>
#include <QString>
#include <QVector>

#include <algorithm>
#include <optional>

namespace fincept::portfolio {

struct FxSpan {
    QDate from;
    QDate to;
};

/// Rates of one pair, base units per one unit of the currency.
struct FxHistorySeries {
    QMap<QDate, double> rates;
    QDate from;         ///< first day that was asked for
    QDate asked_on;     ///< the day of the last answer
    QDateTime retry_at; ///< after a failure: do not ask again before this time
};

/// Major currency -> the days its ledger rows without a rate of their own span.
inline QHash<QString, FxSpan> fx_history_needs(const QVector<Transaction>& ledger, const LedgerOptions& opt) {
    const QString base = core::market::major_currency(opt.base_currency);
    QHash<QString, FxSpan> out;
    for (const auto& t : ledger) {
        const QDate d = ledger_row_date(t);
        if (t.fx_rate > 0 || !d.isValid())
            continue;
        QString quoted = t.currency.trimmed();
        if (quoted.isEmpty())
            quoted = txn::is_cash_only(t.transaction_type) || t.symbol.trimmed().isEmpty() || !opt.instrument_currency
                         ? base
                         : opt.instrument_currency(t.symbol);
        const QString ccy = core::market::major_currency(quoted);
        if (ccy.isEmpty() || ccy == base)
            continue;
        FxSpan& s = out[ccy];
        s.from = s.from.isValid() ? std::min(s.from, d) : d;
        s.to = s.to.isValid() ? std::max(s.to, d) : d;
    }
    return out;
}

/// Whether `s` has everything there is to know today about the days of `need`.
inline bool fx_series_covers(const FxHistorySeries& s, const FxSpan& need, const QDate& today) {
    return !s.rates.isEmpty() && s.from.isValid() && s.from <= need.from &&
           (s.asked_on > need.to || s.asked_on >= today);
}

/// The rate of `date`, or the last one before it (weekends, holidays; at most 5 days old).
/// nullopt when there is none, and for days after the last answer: their rate is not in it.
inline std::optional<double> fx_rate_on(const FxHistorySeries& s, const QDate& date) {
    if (!date.isValid() || (s.asked_on.isValid() && date > s.asked_on))
        return std::nullopt;
    auto it = s.rates.upperBound(date);
    if (it == s.rates.constBegin())
        return std::nullopt;
    --it;
    if (it.key().daysTo(date) > 5)
        return std::nullopt;
    return it.value();
}

} // namespace fincept::portfolio
