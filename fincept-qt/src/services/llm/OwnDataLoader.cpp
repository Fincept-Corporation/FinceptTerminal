// OwnDataLoader.cpp — see OwnDataLoader.h.

#include "services/llm/OwnDataLoader.h"

#include "core/logging/Logger.h"
#include "services/markets/FxRateService.h"
#include "services/markets/MarketDataService.h"
#include "services/portfolio/PortfolioService.h"
#include "services/portfolio/PortfolioValuation.h"
#include "storage/repositories/PortfolioRepository.h"
#include "storage/repositories/WatchlistRepository.h"

#include <QCoreApplication>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QTimeZone>
#include <QTimer>

#include <cmath>
#include <memory>
#include <optional>
#include <utility>

namespace fincept::ai_chat {

namespace own_data_loader_detail {

constexpr const char* kOdlTag = "OwnData";
/// Prices that have not arrived by then are left out: the user is waiting to send a message.
constexpr int kOdlDeadlineMs = 20000;
/// An exchange rate that is missing is usually on its way when the prices are here.
constexpr int kOdlRateWaitMs = 6000;
/// Quotes asked for with one watchlist.
constexpr int kOdlMaxQuotes = 300;

/// One request: a child of the caller's object, so that everything ends with that.
struct OdlRequest {
    QPointer<QObject> life;
    OwnData data;
    OwnDataCallback done;
    std::optional<portfolio::PortfolioSummary> last;
};

void odl_answer(const std::shared_ptr<OdlRequest>& r) {
    if (!r->life)
        return; // answered already, or the caller is gone
    // A valuation can be some minutes old (PortfolioService keeps it): say when it was made.
    r->data.read_at = QDateTime::fromString(r->data.book.last_updated, Qt::ISODate).toLocalTime();
    if (!r->data.read_at.isValid())
        r->data.read_at = QDateTime::currentDateTime();
    QObject* life = r->life;
    r->life.clear();
    // From the event loop: a cached portfolio is delivered while it is being asked for.
    QTimer::singleShot(0, life, [r, life]() {
        life->deleteLater(); // first: the callback may take the caller's object down with it
        r->done(r->data);
    });
}

/// The positions and what they cost, for when no valuation arrived in time.
std::optional<portfolio::PortfolioSummary> odl_unpriced_book(const QString& id) {
    const auto stored = PortfolioRepository::instance().get_portfolio(id);
    const auto assets = PortfolioRepository::instance().get_assets(id);
    if (stored.is_err() || assets.is_err())
        return std::nullopt;
    portfolio::ValuationInputs in;
    in.portfolio = stored.value();
    in.assets = assets.value();
    const QString base = portfolio::base_currency_of(in.portfolio);
    in.spot_fx = [base](const QString& currency) { return services::FxRateService::instance().rate(currency, base); };
    return portfolio::value_portfolio(in);
}

void odl_load_portfolio(const std::shared_ptr<OdlRequest>& r, bool fresh) {
    auto& service = services::PortfolioService::instance();
    const QString id = r->data.id;
    QObject::connect(&service, &services::PortfolioService::summary_loaded, r->life,
                     [r, id](const portfolio::PortfolioSummary& s) {
                         if (s.portfolio.id != id || !r->life)
                             return;
                         const bool first = !r->last.has_value();
                         r->last = s;
                         r->data.book = s;
                         if (s.fx_missing.isEmpty()) {
                             odl_answer(r);
                         } else if (first) { // valued again as soon as the rates are here
                             QTimer::singleShot(kOdlRateWaitMs, r->life, [r]() { odl_answer(r); });
                         }
                     });
    QObject::connect(&service, &services::PortfolioService::summary_error, r->life,
                     [r, id](const QString& failed, const QString& message) {
                         if (failed != id || !r->life)
                             return;
                         r->data.error = message.section(QLatin1Char('\n'), 0, 0);
                         odl_answer(r);
                     });
    QTimer::singleShot(kOdlDeadlineMs, r->life, [r, id]() {
        if (!r->life)
            return;
        if (!r->last) {
            LOG_WARN(kOdlTag, "The prices of a portfolio did not arrive in time, sending it without them");
            if (const auto book = odl_unpriced_book(id))
                r->data.book = *book;
            else
                r->data.error = QCoreApplication::translate("OwnDataLoader", "The portfolio could not be read.");
        }
        odl_answer(r);
    });
    if (fresh)
        service.refresh_summary(id);
    else
        service.load_summary(id);
}

WatchedSymbol odl_watched(const WatchlistStock& stock, const services::QuoteData* quote) {
    WatchedSymbol w;
    w.symbol = stock.symbol;
    w.name = stock.name;
    if (!quote || quote->price == 0 || !std::isfinite(quote->price)) // 0 is "none", see QuoteData
        return w;
    if (w.name.isEmpty())
        w.name = quote->name;
    w.price = quote->price;
    if (std::isfinite(quote->previous_close) || quote->change != 0) {
        w.change = quote->change;
        w.change_pct = quote->change_pct;
    }
    w.currency = quote->currency;
    w.price_date = quote->market_date;
    if (w.price_date.isEmpty() && quote->market_time > 0)
        w.price_date = QDateTime::fromSecsSinceEpoch(quote->market_time, QTimeZone::utc()).date().toString(Qt::ISODate);
    w.saved = quote->stale;
    return w;
}

void odl_load_watchlist(const std::shared_ptr<OdlRequest>& r) {
    const auto stored = WatchlistRepository::instance().get_stocks(r->data.id);
    if (stored.is_err()) {
        LOG_ERROR(kOdlTag, "A watchlist could not be read: " + QString::fromStdString(stored.error()));
        r->data.error = QCoreApplication::translate("OwnDataLoader", "The watchlist could not be read.");
        odl_answer(r);
        return;
    }
    QVector<WatchlistStock> stocks;
    QStringList symbols;
    for (const WatchlistStock& s : stored.value()) {
        if (s.symbol.isEmpty() || symbols.contains(s.symbol) || r->data.not_looked_up.contains(s.symbol))
            continue;
        if (symbols.size() >= kOdlMaxQuotes) {
            r->data.not_looked_up << s.symbol;
            continue;
        }
        symbols << s.symbol;
        stocks << s;
        r->data.watchlist << odl_watched(s, nullptr); // what there is when no quote arrives
    }
    if (symbols.isEmpty()) {
        odl_answer(r);
        return;
    }
    QTimer::singleShot(kOdlDeadlineMs, r->life, [r]() { odl_answer(r); });
    services::MarketDataService::instance().fetch_quotes(
        symbols, [r, stocks](bool, const QVector<services::QuoteData>& quotes) {
            if (!r->life)
                return;
            QHash<QString, const services::QuoteData*> by_symbol;
            for (const services::QuoteData& q : quotes)
                by_symbol.insert(q.symbol.toUpper(), &q);
            r->data.watchlist.clear();
            for (const WatchlistStock& s : stocks)
                r->data.watchlist << odl_watched(s, by_symbol.value(s.symbol.toUpper(), nullptr));
            odl_answer(r);
        });
}

} // namespace own_data_loader_detail

void load_own_data(OwnData::Kind kind, const QString& id, const QString& name, QObject* ctx, OwnDataCallback done,
                   bool fresh) {
    using namespace own_data_loader_detail;
    auto r = std::make_shared<OdlRequest>();
    r->life = new QObject(ctx);
    r->data.kind = kind;
    r->data.id = id;
    r->data.name = name;
    r->done = std::move(done);
    if (kind == OwnData::Kind::Portfolio)
        odl_load_portfolio(r, fresh);
    else
        odl_load_watchlist(r);
}

} // namespace fincept::ai_chat
