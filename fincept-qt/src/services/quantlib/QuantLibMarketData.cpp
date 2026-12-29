#include "services/quantlib/QuantLibMarketData.h"

#include "datahub/DataHub.h"
#include "services/equity/EquityResearchService.h"
#include "services/markets/MarketDataTypes.h"

#include <QCoreApplication>
#include <QPointer>
#include <QTimer>

#include <cmath>
#include <memory>
#include <utility>

namespace fincept::services {

namespace {

/// The user looks at a form: later answers help the next time, from the hub's cache.
constexpr int kQlMarketDeadlineMs = 8000;

struct QlMarketRequest {
    QPointer<QObject> life; ///< child of the caller's object: subscriptions and timers end with it
    MarketInputs in;
    QVector<double> closes;
    bool every_day = false; ///< a coin: it trades at weekends
    bool wants_volatility = false;
    bool has_price = false, has_history = false;
    int open = 0; ///< answers still to come
    std::function<void(const MarketInputs&)> done;
};
using QlMarketRequestPtr = std::shared_ptr<QlMarketRequest>;

QString ql_market_first_line(const QString& error) {
    const QString line = error.section(QLatin1Char('\n'), 0, 0).trimmed();
    return line.isEmpty() ? QCoreApplication::translate("QuantLibMarket", "no answer") : line;
}

void ql_market_answer(const QlMarketRequestPtr& r) {
    if (!r->life)
        return; // answered already, or the caller is gone
    if (r->wants_volatility && r->in.volatility_problem.isEmpty())
        r->in.volatility = yearly_volatility(r->closes, r->every_day, &r->in.moves, &r->in.volatility_problem);
    QObject* life = r->life;
    r->life.clear();
    // From the event loop: the hub delivers a value it has while it is being asked for it.
    QTimer::singleShot(0, life, [r, life]() {
        life->deleteLater();
        r->done(r->in);
    });
}

void ql_market_arrived(const QlMarketRequestPtr& r) {
    if (r->life && --r->open <= 0)
        ql_market_answer(r);
}

void ql_market_ask_rate(const QlMarketRequestPtr& r, const QString& currency, MarketInputs::Rate MarketInputs::*to) {
    ++r->open;
    equity::EquityResearchService::instance().fetch_risk_free(
        currency, [r, to](bool ok, const equity::RiskFreeRate& rate, const QString& error) {
            if (!r->life)
                return;
            MarketInputs::Rate& out = r->in.*to;
            out.problem = ok ? QString() : ql_market_first_line(error);
            if (ok) {
                out.value = rate.rate_pct / 100.0;
                out.label = rate.label;
                out.as_of = rate.as_of;
                out.check = rate.source == QLatin1String("reference");
            }
            ql_market_arrived(r);
        });
}

} // namespace

void load_market_inputs(const QString& symbol, const QVector<MarketField>& fields, QObject* ctx,
                        std::function<void(const MarketInputs&)> done) {
    auto r = std::make_shared<QlMarketRequest>();
    r->life = new QObject(ctx);
    r->in.symbol = symbol;
    r->done = std::move(done);
    r->wants_volatility = has_role(fields, MarketRole::Volatility);
    const bool wants_rate = has_role(fields, MarketRole::Rate);
    const bool wants_foreign = has_role(fields, MarketRole::ForeignRate);

    const QString late = QCoreApplication::translate("QuantLibMarket", "no answer in time");
    r->in.spot_problem = r->in.rate.problem = r->in.foreign.problem = late;
    QTimer::singleShot(kQlMarketDeadlineMs, r->life, [r, late]() {
        if (r->wants_volatility && !r->has_history)
            r->in.volatility_problem = late;
        ql_market_answer(r);
    });

    auto& hub = datahub::DataHub::instance();
    r->open = r->wants_volatility ? 2 : 1;

    // The currency, and with it the rate to ask for, is known with the price.
    const QString quote = QStringLiteral("market:quote:") + symbol;
    const auto on_price = [r, wants_rate, wants_foreign](const QString& problem) {
        if (r->has_price)
            return;
        r->has_price = true;
        r->in.spot_problem = problem;
        if (problem.isEmpty()) {
            const auto [base, second] = pair_currencies(r->in.symbol);
            const QString own = second.isEmpty() ? r->in.currency : second;
            if (wants_rate && own.isEmpty())
                r->in.rate.problem = QCoreApplication::translate("QuantLibMarket", "the currency is not known");
            else if (wants_rate)
                ql_market_ask_rate(r, own, &MarketInputs::rate);
            if (wants_foreign && !base.isEmpty())
                ql_market_ask_rate(r, base, &MarketInputs::foreign);
        }
        ql_market_arrived(r);
    };
    hub.subscribe(r->life, quote, [r, on_price](const QVariant& v) {
        const QuoteData q = v.value<QuoteData>();
        if (!r->life || r->has_price)
            return;
        if (!(q.price > 0) || !std::isfinite(q.price)) { // 0 = none, see QuoteData
            on_price(QCoreApplication::translate("QuantLibMarket", "the source has none"));
            return;
        }
        const double unit = q.price_digits >= 0 ? std::pow(10.0, q.price_digits) : 0.0;
        r->in.spot = unit > 0 ? std::round(q.price * unit) / unit : q.price;
        r->in.currency = q.currency;
        if (q.market_time > 0)
            r->in.spot_at = QDateTime::fromSecsSinceEpoch(q.market_time);
        r->every_day = q.quote_type == QLatin1String("CRYPTOCURRENCY");
        on_price(QString());
    });
    hub.subscribe_errors(r->life, quote, [r, on_price](const QString& error) {
        if (r->life)
            on_price(ql_market_first_line(error));
    });

    if (!r->wants_volatility)
        return;
    const QString history = QStringLiteral("market:history:%1:1y:1d").arg(symbol);
    const auto on_history = [r](const QString& problem) {
        if (r->has_history)
            return;
        r->has_history = true;
        r->in.volatility_problem = problem;
        ql_market_arrived(r);
    };
    hub.subscribe(r->life, history, [r, on_history](const QVariant& v) {
        if (!r->life || r->has_history)
            return;
        const auto bars = v.value<QVector<HistoryPoint>>();
        for (const HistoryPoint& p : bars)
            r->closes.append(p.close); // adjusted for splits and dividends: every step is a return
        on_history(QString());
    });
    hub.subscribe_errors(r->life, history, [r, on_history](const QString& error) {
        if (r->life)
            on_history(ql_market_first_line(error));
    });
}

} // namespace fincept::services
