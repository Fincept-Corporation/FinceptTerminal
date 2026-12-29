#pragma once
// QuoteFallbackRules — when a price from another source may stand in for Yahoo Finance's, and what
// is kept of the quote it replaces.
//
// The dangers are a price in another currency, of another instrument with the same ticker, from
// before a split, or simply older than the one on screen. Each of them is refused here, whoever the
// source is. No state, Qt Core only: tests/tst_provider_quotes.cpp.

#include "core/market/MarketSessions.h"
#include "services/markets/MarketDataTypes.h"

#include <QDateTime>
#include <QTimeZone>

#include <algorithm>
#include <cmath>

namespace fincept::services::fallback_rules {

enum class Verdict {
    Take,
    NoPrice,
    OtherCurrency,
    OtherInstrument, ///< too far from the last price to be the same share, or from before a split
    NotNewer,        ///< the price there is is at least as recent
};

/// Further from the last known close than this is another instrument or an unadjusted split, not a
/// move of the day.
inline constexpr double kFarthestMove = 2.5;

/// May `offer` replace `have`, the last quote there is of the symbol (price 0 = none)?
inline Verdict judge(const QuoteData& have, const QuoteData& offer) {
    if (!(offer.price > 0) || !std::isfinite(offer.price))
        return Verdict::NoPrice;
    if (!(have.price > 0))
        return Verdict::Take;
    // Exactly: "GBp" and "GBP" are a hundredfold apart.
    if (!have.currency.isEmpty() && !offer.currency.isEmpty() && have.currency != offer.currency)
        return Verdict::OtherCurrency;
    // Close against close, so that a crash or a jump of today does not look like another share.
    const double close = offer.previous_close > 0 ? offer.previous_close : offer.price;
    const auto within_reach = [close](double known) {
        return known > 0 && close < known * kFarthestMove && close > known / kFarthestMove;
    };
    if (!within_reach(have.price) && !within_reach(have.previous_close))
        return Verdict::OtherInstrument;
    if (have.market_time > 0 && offer.market_time > 0 && offer.market_time <= have.market_time)
        return Verdict::NotNewer;
    return Verdict::Take;
}

/// Has another session begun since the one of `day` (exchange calendar)? Friday's close is still the
/// price on Sunday, and no longer on Monday after the open.
inline bool session_is_past(const core::market::Venue& venue, QDate day, const QDateTime& now) {
    const QDate today = core::market::trading_date(venue, now);
    if (day.daysTo(today) > 14)
        return true;
    for (QDate d = day.addDays(1); d <= today; d = d.addDays(1)) {
        const QDateTime open = core::market::session_open_utc(venue, d);
        if (open.isValid() && now >= open)
            return true;
    }
    return false;
}

/// When a price stamped `at` was made. Brokers stamp a quote that has no trade time with the time of
/// the answer; outside the session that can only be the last close.
inline qint64 trade_time(const core::market::Venue& venue, qint64 at) {
    const QDateTime t = QDateTime::fromSecsSinceEpoch(at, QTimeZone::UTC);
    if (venue.is_24x7() || core::market::session_status(venue, t).state == core::market::SessionState::Open)
        return at;
    QDate day = core::market::trading_date(venue, t);
    for (int i = 0; i < 14; ++i, day = day.addDays(-1)) {
        const QDateTime close = core::market::session_close_utc(venue, day);
        if (close.isValid() && close <= t)
            return close.toSecsSinceEpoch();
    }
    return at;
}

/// The market is closed and a second source has nothing after `have` either: then the saved quote is
/// not an old price but the last one there was.
inline bool confirms(const QuoteData& have, const QuoteData& offer, const QDateTime& now) {
    const core::market::Venue* venue = core::market::venue_for_symbol(have.symbol, have.exchange);
    if (!venue || venue->is_24x7() || have.market_time <= 0 || offer.market_time <= 0)
        return false;
    if (core::market::session_status(*venue, now).state == core::market::SessionState::Open)
        return false;
    const auto day = [venue](qint64 secs) {
        return core::market::trading_date(*venue, QDateTime::fromSecsSinceEpoch(secs, QTimeZone::UTC));
    };
    return day(have.market_time) == day(offer.market_time) && !session_is_past(*venue, day(have.market_time), now);
}

/// `offer` with what only `have` knows about the instrument: its name, averages, 52-week range. Of
/// the day itself nothing is taken over but the previous close, and that only within one session.
/// `end_of_day`: the source has closes only, so once the next session has begun this one is old.
inline QuoteData completed(const QuoteData& have, QuoteData offer, const QDateTime& now, bool end_of_day = false) {
    namespace mk = core::market;
    const auto prefer = [](QString& value, const QString& known) {
        if (!known.isEmpty())
            value = known;
    };
    offer.fetched_at = now.toSecsSinceEpoch();
    prefer(offer.name, have.name);
    if (offer.name.isEmpty())
        offer.name = offer.symbol;
    if (offer.currency.isEmpty())
        offer.currency = have.currency;
    offer.price_digits = have.price_digits;
    prefer(offer.quote_type, have.quote_type);
    prefer(offer.exchange, have.exchange);
    prefer(offer.exchange_name, have.exchange_name);
    prefer(offer.exchange_timezone, have.exchange_timezone);
    offer.average_volume = have.average_volume;
    offer.average_volume_10d = have.average_volume_10d;
    offer.fifty_day_average = have.fifty_day_average;
    offer.two_hundred_day_average = have.two_hundred_day_average;

    if (const mk::Venue* venue = mk::venue_for_symbol(offer.symbol, offer.exchange)) {
        if (offer.exchange_timezone.isEmpty())
            offer.exchange_timezone = venue->tz_id;
        if (offer.market_time > 0) {
            const QDate day =
                mk::trading_date(*venue, QDateTime::fromSecsSinceEpoch(offer.market_time, QTimeZone::UTC));
            offer.market_date = day.toString(Qt::ISODate);
            // Good to see, not to act on.
            offer.stale = offer.stale || (end_of_day && session_is_past(*venue, day, now));
        }
        switch (mk::session_status(*venue, now).state) {
            case mk::SessionState::Open:
                offer.market_state = QStringLiteral("REGULAR");
                break;
            case mk::SessionState::Pre:
                offer.market_state = QStringLiteral("PRE");
                break;
            case mk::SessionState::Post:
                offer.market_state = QStringLiteral("POST");
                break;
            case mk::SessionState::Closed:
            case mk::SessionState::Lunch:
            case mk::SessionState::Holiday:
                offer.market_state = QStringLiteral("CLOSED");
                break;
        }
    }

    if (!(offer.previous_close > 0) && have.previous_close > 0 && !offer.market_date.isEmpty() &&
        have.market_date == offer.market_date)
        offer.previous_close = have.previous_close;
    if (offer.previous_close > 0) {
        offer.change = offer.price - offer.previous_close;
        offer.change_pct = offer.change / offer.previous_close * 100.0;
    } else { // not known, which is not "unchanged"
        offer.change = kMarketDataAbsent;
        offer.change_pct = kMarketDataAbsent;
    }

    // The range up to today's quote. Yahoo's own takes over again when it answers.
    if (have.fifty_two_week_high > 0)
        offer.fifty_two_week_high = std::max({have.fifty_two_week_high, offer.high, offer.price});
    if (have.fifty_two_week_low > 0)
        offer.fifty_two_week_low =
            std::min({have.fifty_two_week_low, offer.low > 0 ? offer.low : offer.price, offer.price});
    return offer;
}

} // namespace fincept::services::fallback_rules
