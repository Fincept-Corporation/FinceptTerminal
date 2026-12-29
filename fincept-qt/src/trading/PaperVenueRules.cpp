#include "trading/PaperVenueRules.h"

#include "core/market/MarketSessions.h"

#include <QCoreApplication>
#include <QLocale>
#include <QMutex>
#include <QMutexLocker>
#include <QTimeZone>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::trading::paper_venue {

namespace mk = core::market;

namespace {

QMutex s_paper_venue_mutex;
ListingSource& paper_venue_source() {
    static ListingSource source;
    return source;
}

QString pv_tr(const char* text) {
    return QCoreApplication::translate("fincept::trading::PaperVenueRules", text);
}

QString pv_number(double v) {
    QString s = QLocale().toString(v, 'f', std::abs(v - std::round(v)) < 1e-9 ? 0 : 4);
    if (const QString point = QLocale().decimalPoint(); s.contains(point)) {
        while (s.endsWith(QLocale().zeroDigit()))
            s.chop(1);
        if (s.endsWith(point))
            s.chop(point.size());
    }
    return s;
}

const mk::Venue* pv_venue(const QString& symbol, const QString& exchange) {
    const mk::Venue* v = mk::venue_for_symbol(symbol);
    return v ? v : mk::venue_by_code(exchange);
}

QDate pv_day(const QString& symbol, const QString& exchange, const QDateTime& utc) {
    const mk::Venue* v = pv_venue(symbol, exchange);
    return v ? mk::trading_date(*v, utc) : utc.date();
}

QDateTime pv_time(const PtTrade& t) {
    QDateTime at = QDateTime::fromString(t.timestamp, Qt::ISODateWithMs);
    if (!at.isValid())
        at = QDateTime::fromString(t.timestamp, Qt::ISODate);
    if (at.isValid() && at.timeSpec() == Qt::LocalTime && !t.timestamp.endsWith(QLatin1Char('Z')))
        at = QDateTime(at.date(), at.time(), QTimeZone::UTC); // the engine writes UTC
    return at.toUTC();
}

} // namespace

void set_listing_source(ListingSource source) {
    QMutexLocker lock(&s_paper_venue_mutex);
    paper_venue_source() = std::move(source);
}

mk::Listing listing_of(const QString& symbol, const QString& exchange) {
    ListingSource source;
    {
        QMutexLocker lock(&s_paper_venue_mutex);
        source = paper_venue_source();
    }
    if (source)
        return source(symbol, exchange);
    mk::Listing l;
    l.symbol = symbol;
    l.exchange = exchange;
    return l;
}

QString refusal(const OrderToCheck& o, const QDateTime& now_utc) {
    const mk::Listing share = listing_of(o.symbol, o.exchange);
    const QDate day = pv_day(o.symbol, o.exchange, now_utc);
    const double price = o.limit.value_or(o.last_price);

    // A position is always closed as a whole, whatever its size.
    const bool whole = o.closing && (o.buy || o.quantity >= o.held - 1e-9);
    if (!whole && mk::quantity_fits(share, o.buy, o.quantity, o.held, price) == mk::OrderFit::Refused) {
        if (const auto lot = mk::board_lot(share, price)) {
            if (lot->minimum > lot->step)
                return pv_tr("The exchange takes at least %1 shares of %2, then steps of %3.")
                    .arg(pv_number(lot->minimum), o.symbol, pv_number(lot->step));
            if (std::abs(std::remainder(o.quantity, lot->step)) > 1e-9)
                return pv_tr("The exchange takes %1 only in multiples of %2 shares.")
                    .arg(o.symbol, pv_number(lot->step));
        }
        return pv_tr("The exchange does not take an order for %1 shares of %2.").arg(pv_number(o.quantity), o.symbol);
    }
    for (const auto& p : {o.limit, o.stop}) {
        if (!p || mk::price_fits(share, *p, day) != mk::OrderFit::Refused)
            continue;
        const double step = mk::price_step(share, *p, day).value_or(0);
        if (step <= 0)
            continue;
        const double below = std::floor(*p / step + 1e-9) * step;
        return pv_tr("Prices of %1 go in steps of %2 at this level: enter %3 or %4.")
            .arg(o.symbol, pv_number(step), pv_number(below), pv_number(below + step));
    }
    if (o.buy) {
        const auto from = mk::sellable_from(share, now_utc);
        if (o.intraday && from && pv_day(o.symbol, o.exchange, *from) > day)
            return pv_tr("Shares of %1 bought today cannot be sold on the same day, so an intraday order is not "
                         "possible. Choose delivery.")
                .arg(o.symbol);
        return {};
    }
    const double sold = o.closing ? std::min(o.quantity, o.held) : o.quantity;
    if (o.held > 0 && sold <= o.held + 1e-9 && sold > o.sellable + 1e-9)
        return pv_tr("%1 of your %2 shares of %3 were bought too recently to be sold: this exchange delivers them "
                     "later. Now you can sell %4.")
            .arg(pv_number(o.held - o.sellable), pv_number(o.held), o.symbol, pv_number(o.sellable));
    if (!o.closing && o.quantity > o.held + 1e-9 && mk::short_sale(share) == mk::ShortSale::Refused)
        return pv_tr("You hold %1 shares of %2. Selling more than that (a short sale) is not open to private "
                     "investors on this exchange.")
            .arg(pv_number(o.held), o.symbol);
    return {};
}

QString limit_refusal(const QString& symbol, const QString& exchange, double price, double reference, double low,
                      double high, const QDateTime& now_utc) {
    if (!(price > 0) || !(reference > 0))
        return {};
    const mk::DayLimits d =
        mk::day_limits(listing_of(symbol, exchange), reference, pv_day(symbol, exchange, now_utc), low, high);
    if (d.state != mk::DayLimits::State::Known || !d.certain || (price >= d.low - 1e-9 && price <= d.high + 1e-9))
        return {};
    return pv_tr("The exchange takes orders for %1 only between %2 and %3 today (limits around the previous close).")
        .arg(symbol, pv_number(d.low), pv_number(d.high));
}

double sellable_now(const QString& symbol, const QString& exchange, double held, const QVector<PtTrade>& trades,
                    const QDateTime& now_utc) {
    if (!(held > 0))
        return 0;
    const mk::Listing share = listing_of(symbol, exchange);
    const auto from_now = mk::sellable_from(share, now_utc);
    if (!from_now || *from_now <= now_utc)
        return held; // sold at once here, or not known
    double locked = 0;
    for (const PtTrade& t : trades) {
        if (t.symbol != symbol || t.side.compare(QLatin1String("buy"), Qt::CaseInsensitive) != 0)
            continue;
        const QDateTime at = pv_time(t);
        if (!at.isValid())
            continue;
        const auto from = mk::sellable_from(share, at);
        if (from && *from > now_utc)
            locked += t.quantity;
    }
    return std::max(0.0, held - std::min(held, locked));
}

std::optional<mk::VenueCosts> costs(const Fill& f, const QVector<PtTrade>& trades, const QDateTime& at_utc) {
    const QDate day = pv_day(f.symbol, f.exchange, at_utc);
    mk::VenueTrade trade;
    trade.buy = f.buy;
    trade.quantity = f.quantity;
    trade.price = f.price;
    trade.day = day;
    trade.commission = f.commission;
    trade.resting = f.resting;
    double bought = 0, sold = 0;
    for (const PtTrade& t : trades) {
        if (t.symbol != f.symbol)
            continue;
        const QDateTime at = pv_time(t);
        if (!at.isValid() || pv_day(f.symbol, f.exchange, at) != day)
            continue;
        (t.side.compare(QLatin1String("buy"), Qt::CaseInsensitive) == 0 ? bought : sold) += t.quantity;
    }
    trade.same_day = f.buy ? std::clamp(sold - bought, 0.0, f.quantity) : std::clamp(bought - sold, 0.0, f.quantity);
    return mk::trade_costs(listing_of(f.symbol, f.exchange), trade);
}

} // namespace fincept::trading::paper_venue
