#include "services/portfolio/PortfolioDay.h"

#include "core/market/InstrumentCurrency.h"

#include <QDateTime>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::portfolio {

namespace {

/// Whether `q` is a price from after the one the summary has, which was valued at `valued` (epoch seconds).
bool pday_newer(const HoldingWithQuote& h, const services::QuoteData& q, qint64 valued) {
    if (!std::isfinite(q.price) || q.price <= 0)
        return false;
    if (!h.priced)
        return true;
    // A price without a session date is a broker's, of the moment of the valuation. A feed that runs minutes
    // behind may replace it only with a trade made since.
    if (h.as_of.isEmpty())
        return q.market_time > valued;
    return q.fetched_at >= valued && (q.market_date.isEmpty() || q.market_date >= h.as_of);
}

/// As value_portfolio() prices a holding. `rates`: the summary's, by major currency.
void pday_reprice(HoldingWithQuote& h, const services::QuoteData& q, const QHash<QString, double>& rates) {
    if (const QString quoted = q.currency.trimmed(); !quoted.isEmpty()) {
        h.price_currency = quoted;
        const QString currency = core::market::major_currency(quoted);
        if (currency != h.currency) { // without a quote it had been guessed from the symbol
            h.currency = currency;
            h.fx_rate = rates.value(currency, kAbsent);
            h.fx_ok = std::isfinite(h.fx_rate);
        }
    }
    const double divisor = core::market::minor_unit_divisor(h.price_currency);
    h.priced = true;
    h.current_price = q.price;
    h.day_change = q.change;
    h.day_change_percent = q.change_pct;
    h.previous_close = std::isfinite(q.previous_close) ? q.previous_close : q.price - q.change;
    h.market_state = q.market_state;
    h.as_of = q.market_date;
    h.market_value_local = h.quantity * (q.price / divisor);
    if (h.fx_ok) {
        h.market_value = h.market_value_local * h.fx_rate;
        h.day_change_value = h.quantity * (h.day_change / divisor) * h.fx_rate;
    }
}

} // namespace

PortfolioSummary with_quotes(PortfolioSummary summary, const QHash<QString, services::QuoteData>& quotes) {
    const QDateTime at = QDateTime::fromString(summary.last_updated, Qt::ISODate);
    const qint64 valued = at.isValid() ? at.toSecsSinceEpoch() : 0;
    QHash<QString, double> rates{{summary.base_currency, 1.0}};
    for (const HoldingWithQuote& h : std::as_const(summary.holdings)) {
        if (std::isfinite(h.fx_rate))
            rates.insert(h.currency, h.fx_rate);
    }
    summary.as_of.clear();
    for (HoldingWithQuote& h : summary.holdings) {
        const auto it = quotes.constFind(h.symbol);
        if (it != quotes.constEnd() && pday_newer(h, *it, valued))
            pday_reprice(h, *it, rates);
        if (h.valued() && h.as_of > summary.as_of)
            summary.as_of = h.as_of;
    }
    return summary;
}

BookDay book_day(const PortfolioSummary& summary, int rows) {
    BookDay out;
    QVector<DayMover> all;
    double before = 0;
    for (const HoldingWithQuote& h : summary.holdings) {
        if (!h.priced || !std::isfinite(h.day_change)) {
            out.unpriced.append(h.symbol);
            continue;
        }
        if (!h.fx_ok || !std::isfinite(h.market_value) || !std::isfinite(h.day_change_value)) {
            out.no_rate.append(h.currency.isEmpty() ? h.symbol : QStringLiteral("%1 (%2)").arg(h.symbol, h.currency));
            continue;
        }
        DayMover m;
        m.symbol = h.symbol;
        m.name = h.name;
        m.amount = h.day_change_value;
        m.move = h.day_change_percent;
        m.share = h.market_value - h.day_change_value; // money until the total is known
        before += m.share;
        all.append(m);
        out.earlier += !h.as_of.isEmpty() && h.as_of < summary.as_of ? 1 : 0;
        out.foreign = out.foreign || h.currency.compare(summary.base_currency, Qt::CaseInsensitive) != 0;
    }
    if (!(before > 0))
        return out;

    double movement = 0;
    out.points = 0;
    for (DayMover& m : all) {
        m.points = m.amount / before * 100;
        m.share = m.share / before * 100;
        out.points += m.points;
        out.amount += m.amount;
        movement += std::abs(m.points);
        ++(m.amount > 0 ? out.up : m.amount < 0 ? out.down : out.flat);
    }
    std::stable_sort(all.begin(), all.end(),
                     [](const DayMover& a, const DayMover& b) { return std::abs(a.points) > std::abs(b.points); });
    if (movement > 0) {
        out.largest = all.first().symbol;
        out.largest_points = all.first().points;
        out.carried = std::abs(all.first().points) / movement * 100;
    }
    const int room = std::max(2, rows);
    const int shown = all.size() <= room ? static_cast<int>(all.size()) : room - 1;
    for (int i = shown; i < all.size(); ++i) {
        ++out.others;
        out.others_points += all.at(i).points;
    }
    all.resize(shown);
    std::stable_sort(all.begin(), all.end(), [](const DayMover& a, const DayMover& b) { return a.points > b.points; });
    out.movers = std::move(all);
    return out;
}

} // namespace fincept::portfolio
