#include "services/trade_journal/JournalFills.h"

#include "core/market/InstrumentCurrency.h"
#include "core/market/MarketSessions.h"
#include "services/trade_journal/JournalKeys.h"

namespace fincept::services::journal {

namespace {

constexpr int kJlIstOffset = 19800; // India's clock, the same all year
constexpr qint64 kJlDayMs = 86'400'000;
constexpr qint64 kJlClockErrorMs = 3'600'000; // how wrong this computer's clock may be

/// The quote asset of a pair: "BTC/USDT:USDT" is priced in USDT. Empty for anything else.
QString jl_pair_currency(const QString& symbol) {
    const QString pair = symbol.section(QLatin1Char(':'), 0, 0);
    return pair.contains(QLatin1Char('/')) ? pair.section(QLatin1Char('/'), -1).trimmed().toUpper() : QString();
}

/// "NSE:RELIANCE" names its exchange itself; the colon of "BTC/USDT:USDT" says something else.
void jl_split_exchange(Fill& fill) {
    const qsizetype colon = fill.symbol.indexOf(QLatin1Char(':'));
    if (colon <= 0 || fill.symbol.contains(QLatin1Char('/')))
        return;
    if (fill.exchange.isEmpty())
        fill.exchange = fill.symbol.left(colon);
    fill.symbol = fill.symbol.mid(colon + 1);
}

} // namespace

int clock_offset_s(const QString& exchange, qint64 time_ms, int otherwise) {
    if (trading::charges::is_indian_exchange(exchange))
        return kJlIstOffset;
    const core::market::Venue* venue = exchange.isEmpty() ? nullptr : core::market::venue_by_code(exchange);
    if (!venue || !venue->tz.isValid())
        return otherwise;
    return venue->tz.offsetFromUtc(QDateTime::fromMSecsSinceEpoch(time_ms, QTimeZone::utc()));
}

void complete_money(Fill& fill, const QString& broker_currency, double lot_size) {
    if (trading::charges::is_indian_exchange(fill.exchange))
        fill.currency = QStringLiteral("INR");
    if (fill.currency.isEmpty())
        fill.currency = jl_pair_currency(fill.symbol);
    if (fill.currency.isEmpty())
        fill.currency = core::market::currency_for_symbol(fill.symbol, fill.exchange);
    if (fill.currency.isEmpty())
        fill.currency = broker_currency;
    const double unit = trading::charges::point_value(fill.exchange, fill.symbol, lot_size).value_or(0);
    fill.multiplier = unit / core::market::minor_unit_divisor(fill.currency);
    fill.currency = core::market::major_currency(fill.currency);
}

QVector<Fill> fills_of_broker(const QVector<trading::BrokerFill>& executions, const FillOwner& owner,
                              const std::function<trading::ProductType(const QString&)>& product_of,
                              const std::function<double(const QString& symbol, const QString& exchange)>& lot_size_of,
                              qint64 now_ms) {
    QVector<Fill> out;
    out.reserve(executions.size());
    for (const trading::BrokerFill& execution : executions) {
        Fill fill;
        fill.account_id = owner.account_id;
        fill.account_name = owner.account_name;
        fill.broker_id = owner.broker_id;
        fill.paper = owner.paper;
        fill.source = kFromBroker;
        fill.fill_id = execution.fill_id.trimmed();
        fill.order_id = execution.order_id.trimmed();
        fill.symbol = execution.symbol.trimmed().toUpper();
        fill.exchange = execution.exchange.trimmed().toUpper();
        jl_split_exchange(fill);
        if (const QString product = execution.product_type.trimmed(); !product.isEmpty())
            fill.product = QString::fromLatin1(trading::product_to_broker_str(product_of(product)));
        fill.buy = execution.side == trading::OrderSide::Buy;
        fill.quantity = std::abs(execution.quantity);
        fill.price = execution.price;
        if (fill.symbol.isEmpty() || !(fill.quantity > 0) || !(fill.price >= 0) || !std::isfinite(fill.quantity) ||
            !std::isfinite(fill.price))
            continue;

        // A lot of which only a part was filled means that this broker counts lots, not units.
        double lot_size = lot_size_of ? lot_size_of(fill.symbol, fill.exchange) : 0;
        if (lot_size > 0 && std::fmod(fill.quantity, lot_size) != 0)
            lot_size = 0;
        complete_money(fill, owner.currency, lot_size);

        QDateTime time = QDateTime::fromString(execution.timestamp.trimmed(), Qt::ISODateWithMs);
        if (time.isValid() && time.timeSpec() == Qt::LocalTime) // without its offset: the exchange's clock
            time.setTimeZone(QTimeZone::fromSecondsAheadOfUtc(clock_offset_s(fill.exchange, now_ms)));
        fill.time_known = time.isValid();
        if (time.isValid()) {
            fill.time_ms = time.toMSecsSinceEpoch();
            fill.utc_offset_s = clock_offset_s(fill.exchange, fill.time_ms, time.offsetFromUtc());
            // Some brokers say only the time of day, and it was given today's date. Until their list
            // begins anew in the morning it still holds the last day of trading.
            if (fill.time_ms > now_ms + kJlClockErrorMs) {
                do
                    fill.time_ms -= kJlDayMs;
                while (fill.time_ms > now_ms || day_of(fill).dayOfWeek() > 5);
            }
        } else { // they are today's
            fill.utc_offset_s = clock_offset_s(fill.exchange, now_ms);
            fill.time_ms = journal_day(now_ms, fill.utc_offset_s)
                               .startOfDay(QTimeZone::fromSecondsAheadOfUtc(fill.utc_offset_s))
                               .toMSecsSinceEpoch();
        }
        out.append(fill);
    }
    assign_keys(out);
    return out;
}

QVector<Fill> fills_of_paper(const QVector<trading::PtTrade>& trades, const QHash<QString, trading::PtOrder>& orders,
                             const trading::PtPortfolio& portfolio, const FillOwner& owner) {
    QVector<Fill> out;
    out.reserve(trades.size());
    for (const trading::PtTrade& trade : trades) {
        QDateTime time = QDateTime::fromString(trade.timestamp, Qt::ISODateWithMs);
        if (!(trade.quantity > 0) || !time.isValid())
            continue;
        if (time.timeSpec() == Qt::LocalTime) // stored without its zone, which is UTC
            time.setTimeZone(QTimeZone::utc());
        const trading::PtOrder order = orders.value(trade.order_id);
        Fill fill;
        fill.account_id = owner.account_id;
        fill.account_name = owner.account_name;
        fill.broker_id = owner.broker_id;
        fill.paper = true;
        fill.source = kFromPaper;
        fill.fill_id = trade.id;
        fill.order_id = trade.order_id;
        fill.symbol = trade.symbol.trimmed().toUpper();
        fill.exchange = order.exchange.trimmed().toUpper();
        jl_split_exchange(fill);
        if (!order.product.trimmed().isEmpty())
            fill.product =
                QString::fromLatin1(trading::product_to_broker_str(trading::product_from_broker_str(order.product)));
        fill.buy = trade.side.compare(QLatin1String("buy"), Qt::CaseInsensitive) == 0;
        fill.quantity = trade.quantity;
        fill.price = trade.price;
        fill.time_ms = time.toMSecsSinceEpoch();
        fill.utc_offset_s = clock_offset_s(fill.exchange, fill.time_ms);
        complete_money(fill, portfolio.currency, 0);
        // The engine books price times quantity for whatever is traded.
        fill.multiplier =
            1.0 / core::market::minor_unit_divisor(core::market::currency_for_symbol(fill.symbol, fill.exchange));
        // Its fee is in the portfolio's currency, at that day's rate where the instrument has another.
        fill.charges = fill.currency == portfolio.currency
                           ? trade.fee
                           : trade.quantity * trade.price * fill.multiplier * portfolio.fee_rate;
        out.append(fill);
    }
    assign_keys(out);
    return out;
}

} // namespace fincept::services::journal
