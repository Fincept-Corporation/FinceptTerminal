// src/algo_engine/AlgoMarket.cpp
#include "algo_engine/AlgoMarket.h"

#include "algo_engine/PerformanceMetrics.h"
#include "core/instrument/VenueSymbols.h"
#include "core/market/MarketSessions.h"

#include <QDateTime>
#include <QTimeZone>

#include <algorithm>
#include <cmath>

namespace fincept::algo {

namespace mkt = fincept::core::market;

QString effective_bar_timeframe(const QString& tf) {
    const QString t = tf.trimmed();
    if (t.isEmpty())
        return QStringLiteral("1d");
    if (t.compare(QStringLiteral("live"), Qt::CaseInsensitive) == 0)
        return live_bar_timeframe();
    return t;
}

int bar_seconds_for(const QString& tf) {
    return timeframe_seconds(timeframe_from_string(effective_bar_timeframe(tf)));
}

namespace {

struct AlgoSymbolParts {
    QString name;
    QString exchange; // the symbol's own, else the hint
};

// "NSE:RELIANCE-EQ" → ("RELIANCE-EQ", "NSE"), "NASDAQ:AAPL:265598" (with a broker's number) →
// ("AAPL", "NASDAQ"). What stands before the colon of "BTC/USDC:USDC" is not an exchange.
AlgoSymbolParts algo_symbol_parts(const QString& symbol, const QString& exchange_hint) {
    const QString text = symbol.trimmed().toUpper();
    const QString own = text.section(QLatin1Char(':'), 0, 0).trimmed();
    const bool has_own = text.size() > own.size() + 1 && std::all_of(own.cbegin(), own.cend(), [](QChar c) {
                             return c.isLetterOrNumber() || c == QLatin1Char('_');
                         });
    if (has_own && !own.isEmpty())
        return {text.section(QLatin1Char(':'), 1, 1).trimmed(), own};
    return {text, exchange_hint.trimmed().toUpper()};
}

} // namespace

const mkt::Venue* algo_venue(const QString& symbol, const QString& exchange_hint) {
    const AlgoSymbolParts parts = algo_symbol_parts(symbol, exchange_hint);
    return parts.name.isEmpty() ? mkt::venue_by_code(parts.exchange)
                                : mkt::venue_for_symbol(parts.name, parts.exchange);
}

QString yahoo_symbol_for(const QString& symbol, const QString& exchange_hint) {
    const AlgoSymbolParts parts = algo_symbol_parts(symbol, exchange_hint);
    const QString yahoo = core::instrument::to_yahoo(parts.name, parts.exchange);
    // For spot gold it answers with the future, which has other prices.
    const mkt::Venue* venue = mkt::venue_by_code(parts.exchange);
    const bool spot = venue && venue->kind == mkt::VenueKind::Fx;
    return spot && yahoo.endsWith(QLatin1String("=F")) ? QString() : yahoo;
}

std::optional<BrokerSymbol> broker_symbol_for(const QString& symbol, const QString& exchange_hint,
                                              const QStringList& broker_exchanges) {
    auto [name, exchange] = algo_symbol_parts(symbol, exchange_hint);
    // Yahoo's names for indices, currencies and futures are nobody else's.
    if (name.isEmpty() || name.startsWith(QLatin1Char('^')) || name.contains(QLatin1Char('=')))
        return std::nullopt;

    const mkt::Venue* venue = mkt::venue_for_symbol(name, exchange);
    if (!venue && exchange.isEmpty())
        venue = mkt::venue_by_code(QStringLiteral("NYSE")); // BRK.B: a US share like every bare name
    const qsizetype dot = name.lastIndexOf(QLatin1Char('.'));
    const bool has_suffix = dot > 0 && mkt::venue_for_suffix(name.mid(dot + 1));
    if (venue && (has_suffix || venue != mkt::venue_by_code(exchange)))
        exchange = venue->id; // its own form says where it trades: VOD.L, BTC-USD
    if (has_suffix)
        name.truncate(dot);

    const auto us_shares = [](const mkt::Venue* v) {
        return v && v->country == QLatin1String("US") && v->kind == mkt::VenueKind::Equity;
    };
    if (us_shares(venue)) {
        const bool traded = std::any_of(broker_exchanges.cbegin(), broker_exchanges.cend(),
                                        [&](const QString& code) { return us_shares(mkt::venue_by_code(code)); });
        if (!traded)
            return std::nullopt;
        return BrokerSymbol{name, {}};
    }
    if (broker_exchanges.contains(exchange, Qt::CaseInsensitive))
        return BrokerSymbol{name, exchange};
    for (const QString& code : broker_exchanges) {
        // "EURONEXT" is Paris for a French share.
        const auto* info =
            venue ? core::instrument::venue_info_for_code(code, core::instrument::CodeSpace::Any, venue->country)
                  : nullptr;
        if (info && info->venue == venue->id)
            return BrokerSymbol{name, venue->id};
    }
    return std::nullopt;
}

int trading_day_key(const mkt::Venue* venue, int64_t utc_ms) {
    const QDateTime utc = QDateTime::fromMSecsSinceEpoch(utc_ms, QTimeZone::UTC);
    return perf::day_key(venue ? mkt::trading_date(*venue, utc) : utc.date());
}

void stamp_session_dates(QVector<OhlcvCandle>& candles, const mkt::Venue* venue) {
    if (candles.isEmpty())
        return;
    // Daily+ bars from Yahoo are stamped at the session open (or UTC midnight for
    // some feeds) — either way the venue's trading date of the open is the bar's
    // date. Intraday bars map one-to-one. A small cache avoids a time-zone
    // conversion per bar for runs of bars inside the same UTC hour.
    int64_t cached_hour = -1;
    int cached_key = 0;
    for (auto& c : candles) {
        const int64_t hour = c.open_time / 3600000LL;
        if (hour != cached_hour) {
            cached_hour = hour;
            cached_key = trading_day_key(venue, c.open_time);
        }
        c.session_date = cached_key;
    }
}

double algo_periods_per_year(const mkt::Venue* venue, int bar_seconds) {
    if (bar_seconds <= 0)
        return 0.0;
    if (venue) {
        const double bpy = mkt::bars_per_year(*venue, bar_seconds);
        if (bpy > 0)
            return bpy;
    }
    if (bar_seconds >= 86400)
        return 252.0 * 86400.0 / bar_seconds;
    return 252.0 * std::ceil(6.5 * 3600.0 / bar_seconds);
}

int64_t session_bar_start_ms(const mkt::Venue* venue, int64_t ts_ms, int bar_seconds) {
    if (bar_seconds <= 0)
        return ts_ms;
    const int64_t period = static_cast<int64_t>(bar_seconds) * 1000;
    if (!venue || venue->is_24x7())
        return (ts_ms / period) * period;
    const QDateTime start =
        mkt::session_bucket_start(*venue, QDateTime::fromMSecsSinceEpoch(ts_ms, QTimeZone::UTC), bar_seconds);
    if (!start.isValid())
        return (ts_ms / period) * period;
    return start.toMSecsSinceEpoch();
}

bool regular_session_open(const mkt::Venue* venue, int64_t utc_ms) {
    if (!venue || venue->is_24x7())
        return true;
    return mkt::session_status(*venue, QDateTime::fromMSecsSinceEpoch(utc_ms, QTimeZone::UTC)).state ==
           mkt::SessionState::Open;
}

QString venue_id_of(const mkt::Venue* venue) {
    return venue ? venue->id : QString();
}

QString venue_country_of(const mkt::Venue* venue) {
    if (!venue)
        return QString();
    return venue->country.isEmpty() ? venue->id : venue->country;
}

QString venue_currency_of(const mkt::Venue* venue) {
    return venue ? venue->currency : QString();
}

} // namespace fincept::algo
