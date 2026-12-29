#include "services/workflow/adapters/WorkflowPaperBook.h"

#include "core/instrument/SymbolInput.h"
#include "core/instrument/VenueSymbols.h"
#include "core/logging/Logger.h"
#include "core/market/MarketProfile.h"
#include "datahub/DataHub.h"
#include "services/markets/MarketDataService.h"
#include "trading/PaperMarkService.h"
#include "ui/formatting/NumberFormat.h"

#include <QCoreApplication>
#include <QHash>

#include <algorithm>
#include <utility>

namespace fincept::workflow::paper_book {

namespace {

constexpr const char* kWorkflowPaperBookTag = "WorkflowPaperBook";
constexpr const char* kWorkflowPaperBookName = "workflow_default";

struct WpbState {
    QString portfolio;                 // the book being tracked; empty = not yet
    QHash<QString, QString> exchanges; // stored symbol -> exchange; "" = its orders name none
};

WpbState& wpb_state() {
    static WpbState s;
    return s;
}

QString wpb_currency(const QString& exchange) {
    const core::instrument::VenueInfo* venue = core::instrument::venue_info_for_code(exchange);
    return venue ? venue->currency : QString();
}

void wpb_track(const QString& id) {
    WpbState& s = wpb_state();
    auto& marks = trading::PaperMarkService::instance();
    if (s.portfolio != id) {
        if (!s.portfolio.isEmpty())
            marks.untrack_public_portfolio(s.portfolio);
        s.portfolio = id;
        s.exchanges.clear();
    }
    if (!marks.is_public_tracked(id))
        marks.track_public_portfolio(id, QString(),
                                     [](const QString& stored) { return price_symbol(stored, exchange_of(stored)); });
}

} // namespace

QString portfolio_id() {
    QString id;
    if (const auto book = trading::pt_find_portfolio(kWorkflowPaperBookName, QString()))
        id = book->id;
    else
        // The cash of a new book is in the user's display currency (Settings > Currency &
        // Number Format), about a million dollars' worth; orders in other currencies convert at a
        // real rate.
        id = trading::pt_create_portfolio(kWorkflowPaperBookName,
                                          1000000.0 * core::market::currency_scale(ui::formatting::display_currency()),
                                          ui::formatting::display_currency())
                 .id;
    wpb_track(id);
    return id;
}

void resume() {
    const auto book = trading::pt_find_portfolio(kWorkflowPaperBookName, QString());
    if (!book)
        return;
    const auto positions = trading::pt_get_positions(book->id);
    const bool holds = std::any_of(positions.cbegin(), positions.cend(),
                                   [](const trading::PtPosition& p) { return p.quantity != 0.0; });
    if (!holds && trading::pt_get_orders(book->id, QStringLiteral("pending")).isEmpty())
        return;
    wpb_track(book->id);
    LOG_INFO(kWorkflowPaperBookTag, "Workflow paper positions and resting orders are followed again");
}

QString price_symbol(const QString& symbol, const QString& exchange) {
    // Without an exchange only a symbol that names its own market is safe ("RELIANCE.NS").
    if (exchange.trimmed().isEmpty() && !symbol.contains(QLatin1Char('.')) && !symbol.contains(QLatin1Char(':')))
        return {};
    return core::instrument::canonical_symbol(symbol, exchange);
}

QString exchange_of(const QString& stored_symbol) {
    WpbState& s = wpb_state();
    if (const auto it = s.exchanges.constFind(stored_symbol); it != s.exchanges.constEnd())
        return *it;
    QString found;
    for (const trading::PtPosition& p : trading::pt_get_positions(s.portfolio)) {
        if (p.symbol == stored_symbol && p.quantity > 0 && found.isEmpty())
            found = p.exchange.trimmed();
    }
    // Positions of earlier versions carry none; their orders do (newest first).
    const auto orders = found.isEmpty() ? trading::pt_get_orders(s.portfolio) : QVector<trading::PtOrder>{};
    for (const trading::PtOrder& o : orders) {
        if (o.symbol == stored_symbol && !o.exchange.trimmed().isEmpty()) {
            found = o.exchange.trimmed();
            break;
        }
    }
    s.exchanges.insert(stored_symbol, found);
    return found;
}

QString currency_of(const QString& stored_symbol) {
    return wpb_currency(exchange_of(stored_symbol));
}

bool is_priced(const QString& stored_symbol) {
    return !price_symbol(stored_symbol, exchange_of(stored_symbol)).isEmpty();
}

bool prepare_fx(const QString& symbol, const QString& exchange, bool closing, QString* why) {
    using trading::PaperMarkService;
    const QString book = portfolio_id();
    if (!(closing ? PaperMarkService::prepare_close_fx(book, symbol, exchange, PaperMarkService::kCloseFxWaitMs, why)
                  : PaperMarkService::prepare_symbol_fx(book, symbol, exchange, why)))
        return false;
    if (trading::pt_has_symbol_fx(book, symbol))
        return true;
    // That step knows the exchanges whose trading hours the terminal models. A contract of
    // another one (NCDEX, in rupees) would be booked 1:1 in a dollar book.
    const QString quoted = wpb_currency(exchange);
    const QString account = trading::pt_get_portfolio(book).currency.trimmed();
    if (quoted.isEmpty() || account.isEmpty() || quoted == account)
        return true;
    const auto rate = PaperMarkService::fx_factor(quoted, account);
    if (!rate) {
        *why = QCoreApplication::translate(
                   "WorkflowPaperBook", "The %1 to %2 exchange rate has not arrived yet, so the order for %3 was not "
                                        "placed. Try again in a few seconds.")
                   .arg(quoted, account, symbol);
        return false;
    }
    trading::pt_set_symbol_fx(book, symbol, *rate);
    return true;
}

void placed(const QString& symbol, const QString& exchange) {
    if (!exchange.trimmed().isEmpty())
        wpb_state().exchanges.insert(symbol, exchange.trimmed());
    trading::PaperMarkService::instance().resync();
}

void fetch_price(const QString& symbol, const QString& exchange, PriceCallback cb) {
    const QString yahoo = price_symbol(symbol, exchange);
    if (yahoo.isEmpty()) {
        cb({}, QCoreApplication::translate("WorkflowPaperBook", "there is no public price for %1 on %2")
                   .arg(symbol, exchange.trimmed().isEmpty()
                                    ? QCoreApplication::translate("WorkflowPaperBook", "an unknown exchange")
                                    : exchange));
        return;
    }
    auto& market = services::MarketDataService::instance();
    market.fetch_quotes({yahoo}, [symbol, yahoo, cb = std::move(cb)](bool, const QVector<services::QuoteData>& rows) {
        for (const services::QuoteData& q : rows) {
            if (q.symbol.compare(yahoo, Qt::CaseInsensitive) != 0)
                continue;
            const qint64 published =
                datahub::DataHub::instance().last_publish_ms(services::MarketDataService::quote_topic(yahoo));
            const trading::PtDelayedQuote quote = trading::PaperMarkService::make_delayed_quote(
                yahoo, q, services::MarketDataService::quote_fetched_ms(q, published));
            if (quote.valid()) {
                cb(quote, {});
                return;
            }
        }
        const QString reason = services::MarketDataService::instance().last_fetch_error();
        cb({},
           reason.isEmpty()
               ? QCoreApplication::translate("WorkflowPaperBook", "no price for %1 (%2) was found").arg(symbol, yahoo)
               : reason);
    });
}

} // namespace fincept::workflow::paper_book
