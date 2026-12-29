#include "services/workflow/adapters/ServiceBridges.h"

#include "core/logging/Logger.h"
#include "mcp/McpService.h"
#include "mcp/server/CallApproval.h"
#include "network/http/HttpClient.h"
#include "python/PythonRunner.h"
#include "services/notifications/NotificationService.h"
#include "services/workflow/AuditLogger.h"
#include "services/workflow/ExpressionEngine.h"
#include "services/workflow/NodeRegistry.h"
#include "services/workflow/RiskManager.h"
#include "services/workflow/WorkflowExecutor.h"
#include "services/workflow/WorkflowGate.h"
#include "services/workflow/adapters/TradingBridgeLogic.h"
#include "services/workflow/adapters/WorkflowDbQuery.h"
#include "services/workflow/adapters/WorkflowPaperBook.h"
#include "storage/repositories/WorkflowRepository.h"
#include "storage/sqlite/Database.h"
#include "trading/AccountManager.h"
#include "trading/ActionCenter.h"
#include "trading/BrokerRegistry.h"
#include "trading/ExchangeService.h"
#include "trading/ExchangeSession.h"
#include "trading/ExchangeSessionManager.h"
#include "trading/ExitPlans.h"
#include "trading/OrderMatcher.h"
#include "trading/OrderThreadPool.h"
#include "trading/OrderValidator.h"
#include "trading/PaperMarkService.h"
#include "trading/PaperTrading.h"
#include "trading/TradeSizing.h"
#include "trading/TradingTypes.h"
#include "trading/UnifiedTrading.h"
#include "trading/instruments/InstrumentService.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPageSize>
#include <QPainter>
#include <QPointer>
#include <QPrinter>
#include <QRegularExpression>
#include <QSet>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QSqlRecord>
#include <QThread>
#include <QTimer>
#include <QXmlStreamReader>
#include <QtConcurrent/QtConcurrent>

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <utility>

using fincept::python::extract_json;
using fincept::python::PythonResult;
using fincept::python::PythonRunner;

namespace fincept::workflow {

// ── CSV helpers for the "Convert to File" bridge ──────────────────────

// One CSV cell: full-precision numbers (QString::number() kept 6 significant digits, so
// 1234.5678 was exported as 1234.57 and 12345678 as 1.23457e+07), true/false, empty for
// null, nested values as JSON, and RFC 4180 quoting where needed.
static QString bridge_csv_cell(const QJsonValue& v) {
    QString s = ExpressionEngine::value_to_string(v);
    if (s.contains(QLatin1Char(',')) || s.contains(QLatin1Char('"')) || s.contains(QLatin1Char('\n')) ||
        s.contains(QLatin1Char('\r')))
        s = QLatin1Char('"') + s.replace(QLatin1Char('"'), QLatin1String("\"\"")) + QLatin1Char('"');
    return s;
}

// The columns of a table: the union of every row's keys (first-seen order) — taking them
// from row 0 alone dropped any column that first appears later.
static QStringList bridge_row_headers(const QJsonArray& rows) {
    QStringList headers;
    for (const QJsonValue& row : rows) {
        if (!row.isObject())
            continue;
        for (const QString& key : row.toObject().keys()) {
            if (!headers.contains(key))
                headers << key;
        }
    }
    return headers;
}

// Rows -> CSV text.
static QString bridge_csv_from_rows(const QJsonArray& rows) {
    const QStringList headers = bridge_row_headers(rows);
    QString csv;
    if (headers.isEmpty())
        return csv;
    QStringList head_cells;
    for (const QString& h : headers)
        head_cells << bridge_csv_cell(h);
    csv += head_cells.join(QLatin1Char(',')) + QLatin1Char('\n');
    for (const QJsonValue& row : rows) {
        if (!row.isObject())
            continue;
        const QJsonObject obj = row.toObject();
        QStringList cells;
        for (const QString& h : headers)
            cells << bridge_csv_cell(obj.value(h));
        csv += cells.join(QLatin1Char(',')) + QLatin1Char('\n');
    }
    return csv;
}

// One value in a PDF report. A value that is missing prints as "-": it used to print as 0.0000,
// a price or a P&L of zero that nobody measured.
static QString bridge_pdf_text(const QJsonValue& v) {
    if (v.isDouble())
        return QString::number(v.toDouble(), 'f', 4);
    if (v.isNull() || v.isUndefined())
        return QStringLiteral("-");
    return ExpressionEngine::value_to_string(v);
}

// What a file node writes for a value: tables and objects as JSON, anything else as its text (a
// number used to be written as an empty list).
static QString bridge_file_text(const QJsonValue& v, QJsonDocument::JsonFormat format) {
    if (v.isObject())
        return QString::fromUtf8(QJsonDocument(v.toObject()).toJson(format));
    if (v.isArray())
        return QString::fromUtf8(QJsonDocument(v.toArray()).toJson(format));
    return ExpressionEngine::value_to_string(v);
}

// Writes `bytes` to the open `file` and closes it. False with the reason in `error` when they
// did not all reach the disk (full, unplugged, no permission): that used to be logged only,
// and the node reported success with the full size.
static bool bridge_write_all(QFile& file, const QByteArray& bytes, QString* error) {
    bool ok = file.write(bytes) == bytes.size() && file.flush();
    QString why = file.errorString();
    file.close();
    if (ok && file.error() != QFileDevice::NoError) {
        ok = false;
        why = file.errorString();
    }
    if (ok)
        return true;
    LOG_ERROR("ServiceBridges", logf("Workflow file node could not write",
                                     {{"path", log_path(file.fileName())}, {"bytes", bytes.size()}, {"error", why}}));
    *error = QCoreApplication::translate("ServiceBridges", "The file was not written completely: %1").arg(why);
    return false;
}

// Whether an account's orders go to the terminal's simulator: it is in PAPER mode, and its broker
// has no paper venue of its own.
static bool wfb_is_simulated(const fincept::trading::BrokerAccount& account) {
    return account.trading_mode == QLatin1String("paper") &&
           !fincept::trading::UnifiedTrading::instance().uses_native_paper(account.account_id);
}

// The most the exchange takes of `order`'s instrument in one order; 0 = there is no limit.
static double wfb_largest_order(const QString& account_id, const fincept::trading::UnifiedOrder& order) {
    using namespace fincept::trading;
    return wfb_is_simulated(AccountManager::instance().get_account(account_id))
               ? 0
               : UnifiedTrading::largest_order(order.symbol, order.exchange);
}

// Semi-Auto gate for headless workflow order nodes. When the account is in
// Semi-Auto mode, queue the (entry) order for manual approval — it surfaces in
// the status-bar Pending Orders popover — report a "queued" result via cb, and
// return true so the caller skips immediate placement. Auto mode returns false
// and the caller places as normal. Only use for entry/add ops; risk-reducing
// ops (close position, protective stops) must stay immediate.
static bool gate_or_queue(const QString& account_id, const fincept::trading::UnifiedOrder& order,
                          const std::function<void(bool, QJsonValue, QString)>& cb) {
    using fincept::trading::ActionCenter;
    if (!ActionCenter::instance().should_queue(account_id, "placeorder"))
        return false;
    QString kind = QStringLiteral("placeorder");
    QJsonObject request = ActionCenter::serialize_unified_order(order);
    if (const double most = wfb_largest_order(account_id, order); most > 0 && order.quantity > most) {
        kind = QStringLiteral("splitorder"); // approved, it goes out in orders the exchange takes
        request[QStringLiteral("splitsize")] = most;
    }
    const QString pid = ActionCenter::instance().queue_order(account_id, kind, request);
    QJsonObject out;
    out["status"] = pid.isEmpty() ? "queue_failed" : "queued_for_approval";
    out["pending_id"] = pid;
    cb(!pid.isEmpty(), out, pid.isEmpty() ? QString("Failed to queue order for approval") : QString());
    return true;
}

// UnifiedOrder::source of an order a workflow node creates: "workflow:<id>" (the
// executor passes the workflow's id as _workflow_id to every trading.* node). Entry /
// add orders carry it into UnifiedTrading's approval rule (Semi-Auto -> queued, like
// gate_or_queue). Risk-reducing orders (close position, trailing stop, flatten) carry
// bridge_exit_order_source() instead. Paper orders carry them too (audit only).
static QString bridge_order_source(const QJsonObject& params) {
    const QString id = params.value(QStringLiteral("_workflow_id")).toString().trimmed();
    return id.isEmpty() ? QStringLiteral("workflow") : QStringLiteral("workflow:") + id;
}

namespace {
// UnifiedOrder::source of a risk-reducing order a workflow node creates (close position,
// trailing stop, smart-order flatten): "workflow_exit:<id>". UnifiedTrading places it
// without approval only after verifying, at submission, that it reduces an open position
// of the account (opposite side, quantity <= the position); otherwise the approval rule
// treats it like "workflow:<id>" (Semi-Auto -> queued) — trading/OrderApprovalRule.h.
QString bridge_exit_order_source(const QJsonObject& params) {
    const QString id = params.value(QStringLiteral("_workflow_id")).toString().trimmed();
    return id.isEmpty() ? QStringLiteral("workflow_exit") : QStringLiteral("workflow_exit:") + id;
}
} // namespace

// ── Market Data Bridge ─────────────────────────────────────────────────

void wire_market_data_bridges(NodeRegistry& registry) {
    // market.get_quote and market.get_historical already have real Python-backed
    // executors from MarketDataNodes.cpp — do NOT overwrite them.

    // Crypto Price — uses ExchangeService (Kraken public API, no key needed)
    auto* crypto_price_def = const_cast<NodeTypeDef*>(registry.find("market.get_crypto_price"));
    if (crypto_price_def) {
        crypto_price_def->execute = [](const QJsonObject& params, const QVector<QJsonValue>&,
                                       std::function<void(bool, QJsonValue, QString)> cb) {
            QString base = params.value("symbol").toString("BTC").toUpper();
            QString quote = params.value("quote").toString("USD").toUpper();
            QString symbol = base + "/" + quote; // CCXT unified symbol, e.g. BTC/USD
            // The node's own exchange. This used to read the Crypto Trading screen's active
            // exchange instead (and label the result "kraken" whatever it was).
            const QString exchange = params.value("exchange").toString(QStringLiteral("kraken")).trimmed().toLower();

            (void)QtConcurrent::run([symbol, exchange, cb]() {
                trading::ExchangeSession* session = trading::ExchangeSessionManager::instance().session(exchange);
                if (!session) {
                    cb(false, {}, QString("Unknown exchange: %1").arg(exchange));
                    return;
                }
                trading::TickerData t = session->fetch_ticker(symbol);

                if (t.last <= 0.0) {
                    cb(false, {},
                       QString("No price for %1 on %2 — check that the pair is listed there (e.g. USDT, not USD, "
                               "on Binance)")
                           .arg(symbol, exchange));
                    return;
                }

                QJsonObject out;
                out["symbol"] = symbol;
                out["price"] = t.last;
                out["bid"] = t.bid;
                out["ask"] = t.ask;
                out["high"] = t.high;
                out["low"] = t.low;
                out["change"] = t.change;
                out["change_pct"] = t.percentage;
                out["volume"] = t.base_volume;
                out["exchange"] = exchange;
                out["timestamp"] = static_cast<qint64>(t.timestamp);
                cb(true, out, {});
                LOG_DEBUG("MarketBridge", QString("Crypto price fetched: %1 = %2").arg(symbol).arg(t.last));
            });
        };
    }

    // market.get_news already has a real executor from MarketDataNodes.cpp.
    // Remaining market nodes (depth, stats, fundamentals, economics) are wired
    // in MarketDataNodes.cpp directly — no stub overwrite needed here.

    LOG_DEBUG("ServiceBridges", "Market data bridges wired");
}

// ── Trading Bridge ─────────────────────────────────────────────────────

// Helper: find the first active account for a given broker_id, return its account_id
static QString find_account_for_broker(const QString& broker_id) {
    using namespace fincept::trading;
    auto accounts = AccountManager::instance().list_accounts(broker_id);
    for (const auto& acct : accounts)
        if (acct.is_active)
            return acct.account_id;
    return accounts.isEmpty() ? QString{} : accounts[0].account_id;
}

static QString wfb_tr(const char* text) {
    return QCoreApplication::translate("ServiceBridges", text);
}

// Whether the run a node belongs to may still place orders. A node that waited for a price or
// for its next tranche asks again before it sends anything: STOP may have come in between.
static bool wfb_run_alive(const QString& run_token) {
    return run_token.isEmpty() || WorkflowExecutor::is_run_active(run_token);
}

// A paper order of the workflow paper portfolio, by id (the paper engine has no by-id accessor).
static std::optional<fincept::trading::PtOrder> wfb_find_paper_order(const QString& order_id) {
    using namespace fincept::trading;
    for (const auto& o : pt_get_orders(paper_book::portfolio_id())) {
        if (o.id == order_id)
            return o;
    }
    return std::nullopt;
}

// Map a node's product param ("delivery"/"intraday"/"margin"/"mtf", or "CNC"/"MIS"/"NRML"/...)
// to ProductType with the trading layer's own mapping, product_from_broker_str() — the one the
// equity trading screen and the broker close paths use. Blank = the node default, Delivery.
// A position's product as the BROKER reports it must go through IBroker::product_from_wire()
// instead (Angel One's "MARGIN" is MTF).
static fincept::trading::ProductType parse_product(const QString& p) {
    using namespace fincept::trading;
    if (p.trimmed().isEmpty())
        return ProductType::Delivery;
    return product_from_broker_str(p);
}

// Why a node that acts on a position has none to act on, for bridge_logic::pick_position().
static QString wfb_pick_problem(int picked, const QString& symbol) {
    return picked == bridge_logic::kSeveralPositions
               ? wfb_tr("There is more than one open position in %1. Set Product Type and Exchange to choose one.")
                     .arg(symbol)
               : wfb_tr("There is no open position in %1").arg(symbol);
}

// The exchange of what the workflow paper book has in `symbol`: a position, else a resting order.
// Empty when there is nothing, or when it is not known.
static QString wfb_paper_venue(const QString& symbol) {
    using namespace fincept::trading;
    const QString book = paper_book::portfolio_id();
    for (const auto& p : pt_get_positions(book)) {
        if (p.quantity > 0 && bridge_logic::symbols_match(p.symbol, symbol))
            return paper_book::exchange_of(p.symbol);
    }
    for (const auto& o : pt_get_orders(book, QStringLiteral("pending"))) {
        if (bridge_logic::symbols_match(o.symbol, symbol))
            return o.exchange;
    }
    return {};
}

// The open position of the workflow paper book a node acts on; nullopt with `error` when there is
// none, or when the node does not say which.
static std::optional<fincept::trading::PtPosition>
wfb_pick_paper_position(const QString& symbol, const QString& exchange, const QString& product, QString* error) {
    using namespace fincept::trading;
    const auto book = pt_get_positions(paper_book::portfolio_id());
    QVector<bridge_logic::PositionLine> lines;
    for (const auto& p : book)
        lines.append({p.quantity > 0 && bridge_logic::symbols_match(p.symbol, symbol),
                      product_from_broker_str(p.product) == parse_product(product),
                      paper_book::exchange_of(p.symbol).compare(exchange, Qt::CaseInsensitive) == 0});
    const int picked = bridge_logic::pick_position(lines);
    if (picked >= 0)
        return book[picked];
    *error = wfb_pick_problem(picked, symbol);
    return std::nullopt;
}

// An order for the workflow paper book.
struct WfbPaperOrder {
    QString symbol;
    QString exchange;
    QString side; // "buy" | "sell"
    QString type; // "market" | "limit" | "stop" | "stop_limit"
    double quantity = 0;
    std::optional<double> price;
    std::optional<double> stop_price;
    double stop_loss = 0; // of the position it opens; 0 = none
    double take_profit = 0;
    double trail = 0; // > 0: the stop loss follows the price at this distance
    QString product;
    bool reduce_only = false;
    QString source;
};

// Why the stop loss and take profit of a paper order would protect nothing; empty when they would.
// Only the delayed public prices can reach them.
static QString wfb_paper_exits_problem(const WfbPaperOrder& o, double market_price,
                                       const fincept::trading::PtDelayedQuote& quote) {
    using namespace fincept::trading;
    if (!(o.stop_loss > 0) && !(o.take_profit > 0) && !(o.trail > 0))
        return {};
    const bool buy = o.side != QLatin1String("sell");
    double entry = o.type == QLatin1String("market") ? market_price : o.price.value_or(o.stop_price.value_or(0));
    if (o.type == QLatin1String("limit") && quote.valid()) // it may fill at a better price at once
        entry = buy ? std::min(entry, quote.price) : std::max(entry, quote.price);
    if (const QString problem = bridge_logic::exit_levels_problem(buy, entry, o.stop_loss, o.take_profit, o.trail);
        !problem.isEmpty())
        return problem;
    if (paper_book::price_symbol(o.symbol, o.exchange).isEmpty())
        return wfb_tr("There is no public price for %1 on %2, so its paper stop loss or take profit could never be "
                      "reached.")
            .arg(o.symbol, o.exchange);
    for (const auto& p : pt_get_positions(paper_book::portfolio_id())) {
        if (p.symbol == o.symbol && product_from_broker_str(p.product) == product_from_broker_str(o.product) &&
            (p.side == QLatin1String("short")) == buy && p.quantity >= o.quantity)
            return wfb_tr("This order only closes a position in %1, so there is nothing for its stop loss and take "
                          "profit to protect. Clear them.")
                .arg(o.symbol);
    }
    return {};
}

// Books a paper order. A market order fills at once at `market_price`. Any other order rests in
// the order matcher, which the delayed public prices feed (paper_book); it fills at once only
// when `quote`, the newest of them if there is one, already crosses it. nullopt with `error`
// when nothing was booked.
static std::optional<fincept::trading::PtOrder> wfb_book_paper_order(const WfbPaperOrder& o, double market_price,
                                                                     const fincept::trading::PtDelayedQuote& quote,
                                                                     QString* error) {
    using namespace fincept::trading;
    try {
        const QString book = paper_book::portfolio_id();
        // The book follows one price per symbol: the same name on another exchange is another
        // instrument, often in another currency, and the two cannot be kept apart.
        if (const QString venue = o.reduce_only ? QString() : wfb_paper_venue(o.symbol);
            !venue.isEmpty() &&
            paper_book::price_symbol(o.symbol, venue) != paper_book::price_symbol(o.symbol, o.exchange)) {
            *error =
                wfb_tr("The paper book already has %1 on %2. Close that position and cancel its open orders before "
                       "trading %1 on %3.")
                    .arg(o.symbol, venue, o.exchange);
            return std::nullopt;
        }
        if (const QString problem = wfb_paper_exits_problem(o, market_price, quote); !problem.isEmpty()) {
            *error = problem;
            return std::nullopt;
        }
        // Cash is booked in the book's currency at the per-symbol factor: a symbol priced in
        // another currency needs a real rate first — never 1:1.
        if (!paper_book::prepare_fx(o.symbol, o.exchange, o.reduce_only, error))
            return std::nullopt;

        PtOrder order;
        if (o.type == QLatin1String("market")) {
            // The fill price is the margin reference too: the engine refuses a market order without
            // one, so every order priced from the node's input was rejected.
            order = pt_place_order(book, o.symbol, o.side, o.type, o.quantity, market_price, std::nullopt,
                                   o.reduce_only, o.exchange, o.product, o.source);
            try {
                pt_fill_order(order.id, market_price);
            } catch (...) {
                pt_cancel_order(order.id); // releases its margin
                throw;
            }
            order.status = QStringLiteral("filled");
            order.filled_qty = o.quantity;
            order.avg_price = market_price;
        } else {
            PtSimRequest request;
            request.portfolio_id = book;
            request.symbol = o.symbol;
            request.side = o.side;
            request.order_type = o.type;
            request.quantity = o.quantity;
            request.price = o.price;
            request.stop_price = o.stop_price;
            request.exchange = o.exchange;
            request.product = o.product;
            request.reduce_only = o.reduce_only;
            request.fx_to_account = pt_get_symbol_fx(book, o.symbol); // as prepared above
            request.source = o.source;
            const PtSimResult placed = pt_submit_delayed_order(request, quote, QDateTime::currentMSecsSinceEpoch());
            if (placed.outcome == PtSimOutcome::Rejected) {
                *error = placed.message;
                return std::nullopt;
            }
            order = placed.order;
        }
        if (o.stop_loss > 0 || o.take_profit > 0)
            ExitPlans::instance().add_paper(book, order.id, o.stop_loss, o.take_profit, o.trail);
        paper_book::placed(o.symbol, o.exchange);
        return order;
    } catch (const std::exception& ex) {
        LOG_ERROR(
            "ServiceBridges",
            logf(
                "Workflow paper order failed",
                {{"symbol", o.symbol}, {"side", o.side}, {"type", o.type}, {"qty", o.quantity}, {"error", ex.what()}}));
        *error = wfb_tr("Paper trading error: %1").arg(QString::fromUtf8(ex.what()));
        return std::nullopt;
    }
}

// The output of a node that booked `asked` as the paper order `order`.
static QJsonObject wfb_paper_output(const WfbPaperOrder& asked, const fincept::trading::PtOrder& order) {
    QJsonObject out;
    out["order_id"] = order.id;
    out["symbol"] = order.symbol;
    out["side"] = order.side;
    out["quantity"] = order.quantity;
    out["status"] = order.status;
    out["state"] = fincept::trading::order_state(order.status);
    if (order.status == QLatin1String("filled") && order.avg_price)
        out["fill_price"] = *order.avg_price;
    if (asked.stop_loss > 0)
        out["stop_loss"] = asked.stop_loss;
    if (asked.take_profit > 0)
        out["take_profit"] = asked.take_profit;
    if (asked.trail > 0)
        out["trail"] = asked.trail;
    out["mode"] = "paper";
    return out;
}

// An order of a node as it went out: the exchange may take less in one order than the node asks for.
struct WfbSent {
    // For all of them; `order_id` is the first one's. A success only when everything went out.
    fincept::trading::UnifiedOrderResponse answer;
    QStringList ids;
    double quantity = 0; // of what was accepted

    QJsonArray id_array() const { return QJsonArray::fromStringList(ids); }
};

// Sends `order`, in as many orders as its quantity needs. BLOCKING.
static WfbSent wfb_send(const QString& account_id, const fincept::trading::UnifiedOrder& order) {
    using namespace fincept::trading;
    const double most = wfb_largest_order(account_id, order);
    const auto pieces = order_pieces(order.quantity, most);
    WfbSent sent;
    if (pieces.size() > 1) {
        // The user's limits for one order are for the whole of it. The hub asks about each part.
        if (const auto gate = OrderValidator::pre_trade_risk(account_id, order, /*broker_routed=*/true); !gate.valid) {
            sent.answer.message = wfb_tr("Risk check failed: %1").arg(gate.errors.join(QStringLiteral("; ")));
            return sent;
        }
    }
    for (const double quantity : pieces) {
        UnifiedOrder piece = order;
        piece.quantity = quantity;
        const auto answer = UnifiedTrading::instance().place_order(account_id, piece);
        if (!answer.success) {
            const QString first = sent.answer.order_id;
            sent.answer = answer;
            if (!sent.ids.isEmpty()) {
                sent.answer.order_id = first;
                sent.answer.message =
                    wfb_tr("Only %1 of %2 %3 went out. The next order was not accepted: %4")
                        .arg(ExpressionEngine::value_to_string(sent.quantity),
                             ExpressionEngine::value_to_string(order.quantity), order.symbol, answer.message);
            }
            return sent;
        }
        if (sent.ids.isEmpty())
            sent.answer = answer;
        sent.ids << answer.order_id;
        sent.quantity += quantity;
    }
    if (pieces.size() > 1) {
        if (!sent.answer.message.isEmpty())
            sent.answer.message += QLatin1Char(' ');
        sent.answer.message +=
            wfb_tr("Sent as %1 orders: %2 takes at most %3 in one.")
                .arg(QString::number(pieces.size()), order.exchange, ExpressionEngine::value_to_string(most));
    }
    return sent;
}

// The output of a node that sent `order` to an account.
static QJsonObject wfb_live_output(const QString& account_id, const QString& broker,
                                   const fincept::trading::UnifiedOrder& order, const WfbSent& sent) {
    using namespace fincept::trading;
    const UnifiedOrderResponse& answer = sent.answer;
    QJsonObject out;
    out["order_id"] = answer.order_id;
    if (sent.ids.size() > 1)
        out["order_ids"] = sent.id_array();
    out["symbol"] = order.symbol;
    out["exchange"] = order.exchange;
    out["side"] = QString::fromLatin1(order_side_str(order.side));
    out["quantity"] = order.quantity;
    out["broker"] = broker;
    out["mode"] = answer.mode; // "paper" when the account itself is switched to PAPER
    if (order.stop_loss > 0)
        out["stop_loss"] = order.stop_loss;
    if (order.take_profit > 0)
        out["take_profit"] = order.take_profit;
    if (order.trail > 0)
        out["trail"] = order.trail;
    if (!answer.success) {
        out["error"] = answer.message;
        if (!sent.ids.isEmpty())
            out["quantity_ordered"] = sent.quantity;
        return out;
    }
    QStringList notes;
    if (!answer.message.isEmpty())
        notes << answer.message; // "Sent as a limit order at ..."
    if (order.stop_loss > 0 || order.take_profit > 0)
        notes << ExitPlans::means_text(account_id, order.product_type, order.stop_loss, order.take_profit, order.trail);
    if (!notes.isEmpty())
        out["note"] = notes.join(QLatin1Char(' '));
    return out;
}

// Why a paper order that waits for a price would wait for ever; empty when it would not.
static QString wfb_no_feed_reason(const QString& symbol, const QString& exchange) {
    if (!paper_book::price_symbol(symbol, exchange).isEmpty())
        return {};
    return wfb_tr("There is no public price for %1 on %2, so this paper order could never fill. Use a market order "
                  "with a price from the data, or an exchange with public prices.")
        .arg(symbol, exchange);
}

// Resolve an account_id for a trading node: prefer the explicit account_id param,
// otherwise fall back to the first active account for the given broker. Returns
// empty when neither resolves (caller reports a friendly "no account" error).
static QString resolve_account_id(const QString& account_id_param, const QString& broker_id) {
    using namespace fincept::trading;
    QString aid = account_id_param.trimmed();
    if (!aid.isEmpty() && AccountManager::instance().has_account(aid))
        return aid;
    return find_account_for_broker(broker_id);
}

// "paper" when the account itself is switched to PAPER, whatever the node's mode says.
static QString wfb_account_mode(const QString& account_id) {
    const auto account = fincept::trading::AccountManager::instance().get_account(account_id);
    return account.trading_mode == QLatin1String("paper") ? QStringLiteral("paper") : QStringLiteral("live");
}

// An account's positions, from the book its orders go to. A close sized from the other one, the
// broker's while the account is in PAPER mode, would open a position there. BLOCKING.
static fincept::trading::ApiResponse<QVector<fincept::trading::BrokerPosition>>
wfb_account_positions(const QString& account_id) {
    using namespace fincept::trading;
    const auto account = AccountManager::instance().get_account(account_id);
    if (!wfb_is_simulated(account)) {
        auto* broker = AccountManager::instance().broker_for(account_id);
        return broker ? broker->get_positions(AccountManager::instance().load_credentials(account_id))
                      : ApiResponse<QVector<BrokerPosition>>{false, std::nullopt, "Broker not found in registry"};
    }
    QVector<BrokerPosition> rows;
    for (const auto& p : pt_get_positions(account.paper_portfolio_id)) {
        BrokerPosition row;
        row.symbol = p.symbol;
        row.exchange = p.exchange;
        row.product_type = p.product;
        row.side = p.side;
        row.quantity = p.quantity;
        row.avg_price = p.entry_price;
        row.ltp = p.current_price;
        row.pnl = p.unrealized_pnl;
        row.multiplier = p.worth;
        const double cost = p.cost();
        row.pnl_pct = cost > 0 ? p.unrealized_pnl / cost * 100.0 : 0.0;
        rows.append(row);
    }
    return {true, rows, {}};
}

// An account's orders, from the book they are in (see wfb_account_positions). BLOCKING.
static fincept::trading::ApiResponse<QVector<fincept::trading::BrokerOrderInfo>>
wfb_account_orders(const QString& account_id) {
    using namespace fincept::trading;
    const auto account = AccountManager::instance().get_account(account_id);
    if (!wfb_is_simulated(account)) {
        auto* broker = AccountManager::instance().broker_for(account_id);
        return broker ? broker->get_orders(AccountManager::instance().load_credentials(account_id))
                      : ApiResponse<QVector<BrokerOrderInfo>>{false, std::nullopt, "Broker not found in registry"};
    }
    QVector<BrokerOrderInfo> rows;
    for (const auto& o : pt_get_orders(account.paper_portfolio_id)) {
        BrokerOrderInfo row;
        row.order_id = o.id;
        row.symbol = o.symbol;
        row.exchange = o.exchange;
        row.side = o.side;
        row.order_type = o.order_type;
        row.product_type = o.product;
        row.quantity = o.quantity;
        row.price = o.price.value_or(0);
        row.trigger_price = row.stop_price = o.stop_price.value_or(0);
        row.filled_qty = o.filled_qty;
        row.avg_price = o.avg_price.value_or(0);
        row.status = o.status;
        row.timestamp = o.created_at;
        rows.append(row);
    }
    return {true, rows, {}};
}

// The price step of an instrument by the broker's own list; 0 when that does not say. Worker thread.
static double wfb_tick(const QString& broker_id, const QString& symbol, const QString& exchange) {
    auto& names = fincept::trading::InstrumentService::instance();
    if (!names.has_list(broker_id))
        return 0;
    names.load_from_db_worker(broker_id);
    const auto listing = names.resolve(symbol, broker_id, exchange);
    return listing ? listing->tick_size : 0;
}

// The open position of `book` a node acts on: exact symbol match (normalised — never a substring,
// so RELIANCE cannot hit RELIANCEPP). nullopt with `error` when there is none, or when the node
// does not say which.
static std::optional<fincept::trading::BrokerPosition>
wfb_pick_position(const fincept::trading::IBroker& broker, const QVector<fincept::trading::BrokerPosition>& book,
                  const QString& symbol, const QString& exchange, const QString& product, QString* error) {
    QVector<bridge_logic::PositionLine> lines;
    for (const auto& p : book)
        lines.append(
            {bridge_logic::position_direction(p.quantity, p.side) != 0 && bridge_logic::symbols_match(p.symbol, symbol),
             broker.product_from_wire(p.product_type) == parse_product(product),
             p.exchange.compare(exchange, Qt::CaseInsensitive) == 0});
    const int picked = bridge_logic::pick_position(lines);
    if (picked >= 0)
        return book[picked];
    *error = wfb_pick_problem(picked, symbol);
    return std::nullopt;
}

// The order that closes `position`, or a part of it, at the market.
static fincept::trading::UnifiedOrder wfb_closing_order(const fincept::trading::IBroker& broker,
                                                        const fincept::trading::BrokerPosition& position,
                                                        const QString& exchange, const QString& product) {
    fincept::trading::UnifiedOrder order = broker.closing_order(position);
    if (order.exchange.isEmpty())
        order.exchange = exchange;
    if (position.product_type.isEmpty())
        order.product_type = parse_product(product);
    order.validity = QStringLiteral("DAY");
    return order;
}

// What an "all" node could not do, for its output and its error text.
static QJsonArray wfb_failures(const QVector<QPair<QString, QString>>& failed, const QString& key) {
    QJsonArray arr;
    for (const auto& f : failed)
        arr.append(QJsonObject{{key, f.first}, {QStringLiteral("error"), f.second}});
    return arr;
}

static QString wfb_failures_text(const QVector<QPair<QString, QString>>& failed) {
    QStringList parts;
    for (const auto& f : failed.first(std::min<qsizetype>(3, failed.size())))
        parts << (f.second.isEmpty() ? f.first : QStringLiteral("%1 (%2)").arg(f.first, f.second));
    return parts.join(QStringLiteral(", ")) + (failed.size() > 3 ? QStringLiteral(", …") : QString());
}

namespace {
// The paper side of a scale-in: one market order per tranche, `interval_sec` apart, each at the
// price of its own moment, as the live side sends them. Runs on the GUI thread's event loop and
// deletes itself when it has answered.
class WfbPaperScaleIn : public QObject {
  public:
    using Done = std::function<void(bool, QJsonValue, QString)>;

    static void start(const WfbPaperOrder& order, double total, const QVector<double>& sizes, int interval_sec,
                      const QString& run_token, Done done) {
        auto* run = new WfbPaperScaleIn(order, total, sizes, interval_sec, run_token, std::move(done));
        run->next();
    }

  private:
    WfbPaperScaleIn(const WfbPaperOrder& order, double total, const QVector<double>& sizes, int interval_sec,
                    const QString& run_token, Done done)
        : QObject(QCoreApplication::instance()),
          order_(order),
          journal_(total, sizes),
          interval_sec_(interval_sec),
          run_token_(run_token),
          done_(std::move(done)) {
        // Every second, so that a stopped workflow ends the wait at once.
        wait_.setInterval(1000);
        connect(&wait_, &QTimer::timeout, this, [this]() {
            if (wfb_run_alive(run_token_) && ++waited_ < interval_sec_)
                return;
            wait_.stop();
            next();
        });
    }

    void next() {
        if (!wfb_run_alive(run_token_)) {
            journal_.stop();
            finish();
            return;
        }
        QPointer<WfbPaperScaleIn> self = this;
        paper_book::fetch_price(order_.symbol, order_.exchange,
                                [self](const fincept::trading::PtDelayedQuote& quote, const QString& why) {
                                    if (self)
                                        self->book(quote, why);
                                });
    }

    void book(const fincept::trading::PtDelayedQuote& quote, const QString& why) {
        if (!wfb_run_alive(run_token_)) {
            journal_.stop();
            finish();
            return;
        }
        order_.quantity = journal_.next_size();
        QString error = why;
        std::optional<fincept::trading::PtOrder> placed;
        if (quote.valid())
            placed = wfb_book_paper_order(order_, quote.price, quote, &error);
        journal_.add(placed ? wfb_paper_output(order_, *placed) : QJsonObject{{"status", "failed"}, {"error", error}},
                     placed.has_value(), error);
        if (journal_.finished()) {
            finish();
            return;
        }
        waited_ = 0;
        if (interval_sec_ > 0)
            wait_.start();
        else
            next();
    }

    void finish() {
        const QString problem = journal_.problem();
        done_(problem.isEmpty(),
              journal_.output(order_.symbol, order_.side, QStringLiteral("paper"), QStringLiteral("paper")), problem);
        deleteLater();
    }

    WfbPaperOrder order_;
    bridge_logic::ScaleInJournal journal_;
    int interval_sec_ = 0;
    QString run_token_;
    Done done_;
    QTimer wait_;
    int waited_ = 0;
};

// Gives a position that is held a stop that follows the price. trading::ExitPlans keeps it: it is
// moved with the price, cut down when the position shrinks and taken back when that is closed. (The
// node used to leave a stop order in the market. Every run added another one for the whole position,
// and one that was left when the position had been closed opened the opposite position.) GUI thread;
// deletes itself when the stop is in place or has been refused.
class WfbTrailingStop : public QObject {
  public:
    struct Request {
        fincept::trading::ExitPlan plan; // whose position; its stop is worked out here
        double quantity = 0;             // of the position, to protect
        double last = 0;                 // the price now
        double tick = 0;                 // of the instrument; 0 = not known
        QString trail_type;
        double trail_value = 0;
    };
    using Done = std::function<void(bool, QJsonValue, QString)>;

    /// `out`: what the node's output says already.
    static void start(const Request& request, const QJsonObject& out, const Done& done) {
        auto* self = new WfbTrailingStop(request, out, done);
        self->begin();
    }

  private:
    WfbTrailingStop(const Request& request, const QJsonObject& out, const Done& done)
        : QObject(QCoreApplication::instance()), asked_(request), out_(out), done_(done) {
        wait_.setInterval(250);
        connect(&wait_, &QTimer::timeout, this, &WfbTrailingStop::check);
    }

    int direction() const { return asked_.plan.entry_side == fincept::trading::OrderSide::Buy ? 1 : -1; }

    /// The exits this position has, the ones on their way to the broker (covering nothing yet) too.
    QVector<fincept::trading::ExitPlan> exits() const {
        using namespace fincept::trading;
        const ExitPlan& mine = asked_.plan;
        const qint64 just_now = QDateTime::currentMSecsSinceEpoch() - 60'000;
        QVector<ExitPlan> found;
        for (const ExitPlan& plan :
             ExitPlans::instance().plans_of(mine.portfolio_id.isEmpty() ? mine.account_id : mine.portfolio_id)) {
            const bool held = exit_covers(plan) > 0 || (plan.entry_order_id.isEmpty() && plan.created_ms > just_now);
            if (held && bridge_logic::symbols_match(plan.symbol, mine.symbol) && plan.entry_side == mine.entry_side &&
                (plan.exchange.isEmpty() || plan.exchange.compare(mine.exchange, Qt::CaseInsensitive) == 0) &&
                product_from_broker_str(plan.product) == product_from_broker_str(mine.product))
                found.append(plan);
        }
        std::sort(found.begin(), found.end(), [](const ExitPlan& a, const ExitPlan& b) { return a.id < b.id; });
        return found;
    }

    bool in_place(const fincept::trading::ExitPlan& plan) const {
        // Taking: its order is at the target already, and leaves the position there.
        return plan.covered > 0 && (plan.state == fincept::trading::ExitState::Taking ||
                                    bridge_logic::trail_in_place({plan.stop, plan.trail, plan.covered}, direction(),
                                                                 asked_.plan.stop, asked_.plan.trail));
    }

    void begin() {
        using namespace fincept::trading;
        const QString& symbol = asked_.plan.symbol;
        double stop =
            bridge_logic::trailing_stop_price(asked_.last, direction(), asked_.trail_type, asked_.trail_value);
        if (stop > 0)
            stop = bridge_logic::round_to_tick(stop, asked_.plan.exchange, direction(), asked_.tick);
        if (!(stop > 0)) {
            finish(asked_.last > 0
                       ? wfb_tr("No stop was placed for %1: the trail is wider than the price").arg(symbol)
                       : wfb_tr("No stop was placed for %1: there is no price to place it from").arg(symbol));
            return;
        }
        asked_.plan.stop = stop;
        asked_.plan.trail = std::abs(asked_.last - stop);
        if (!asked_.plan.account_id.isEmpty())
            asked_.plan.method =
                exit_method(ExitPlans::means_for(asked_.plan.account_id, asked_.plan.product), stop, 0);

        const QVector<ExitPlan> before = exits();
        QVector<bridge_logic::KeptStop> kept;
        for (const ExitPlan& plan : before) {
            const bool leaving = plan.state == ExitState::Taking;
            // One on its way to the broker (from a run a moment ago) covers what it was made for.
            kept.append({leaving ? stop : plan.stop, leaving ? asked_.plan.trail : plan.trail,
                         exit_covers(plan) > 0 ? exit_covers(plan) : asked_.quantity});
        }
        const auto steps = bridge_logic::trail_steps(kept, direction(), asked_.quantity, stop, asked_.plan.trail);
        double covered = 0;
        for (int i = 0; i < before.size() && covered < asked_.quantity - 1e-9; ++i) {
            covered += kept[i].covered;
            watched_.insert(before[i].id, 0);
        }
        for (const auto& [index, price] : steps.move)
            watched_[before[index].id] = price;
        if (steps.uncovered > 0) {
            ExitPlans::instance().add(asked_.plan, steps.uncovered);
            // It is there at once, whatever the broker will say to its order.
            for (const ExitPlan& plan : exits()) {
                if (std::none_of(before.cbegin(), before.cend(), [&](const ExitPlan& b) { return b.id == plan.id; }))
                    watched_.insert(plan.id, 0);
            }
        }
        if (watched_.isEmpty()) {
            finish(wfb_tr("The stop for %1 could not be stored, so none was placed. Place one yourself.").arg(symbol));
            return;
        }
        wait_.start();
        check();
    }

    void check() {
        using namespace fincept::trading;
        const QVector<ExitPlan> now = exits();
        QVector<ExitPlan> done;
        for (auto it = watched_.begin(); it != watched_.end(); ++it) {
            const auto plan =
                std::find_if(now.cbegin(), now.cend(), [&](const ExitPlan& p) { return p.id == it.key(); });
            if (plan == now.cend()) {
                finish(
                    wfb_tr("The stop for %1 is NOT in place: it was refused, or the position was closed meanwhile. The "
                           "terminal's notification says which.")
                        .arg(asked_.plan.symbol));
                return;
            }
            if (in_place(*plan)) {
                done.append(*plan);
            } else if (it.value() > 0 &&
                       ExitPlans::instance().change(plan->id, it.value(), plan->target, asked_.plan.trail)) {
                it.value() = 0; // asked for; false while an earlier step of this stop is under way
            }
        }
        if (done.size() == watched_.size())
            succeed(done);
        else if (++checks_ > kChecks)
            finish(wfb_tr("The broker has not confirmed the stop for %1. Check its orders there.")
                       .arg(asked_.plan.symbol));
    }

    void succeed(const QVector<fincept::trading::ExitPlan>& plans) {
        using namespace fincept::trading;
        double covered = 0;
        QStringList orders;
        for (const ExitPlan& plan : plans) {
            covered += plan.covered;
            orders << plan.orders;
        }
        const ExitPlan& plan = plans.last();
        if (!orders.isEmpty())
            out_[plan.method == ExitMethod::Trigger ? "trigger_order_id" : "order_id"] = orders.join(QLatin1Char(','));
        out_["quantity"] = covered;
        out_["stop_price"] = plan.stop;
        if (plan.target > 0)
            out_["take_profit"] = plan.target;
        out_["note"] = ExitPlans::means_text(plan.account_id, product_from_broker_str(plan.product), plan.stop,
                                             plan.target, plan.trail, /*held=*/true);
        finish({});
    }

    void finish(const QString& problem) {
        wait_.stop();
        out_["side"] = direction() > 0 ? "sell" : "buy";
        out_["reference_price"] = asked_.last;
        out_["trail_type"] = asked_.trail_type;
        out_["trail_value"] = asked_.trail_value;
        out_["status"] = problem.isEmpty() ? "active" : "failed";
        if (!problem.isEmpty())
            out_["error"] = problem;
        done_(problem.isEmpty(), out_, problem);
        deleteLater();
    }

    static constexpr int kChecks = 120; // 30 seconds: a refused trigger order is followed by a second try

    Request asked_;
    QJsonObject out_;
    Done done_;
    QHash<qint64, double> watched_; // plan -> the stop it still has to be asked for; 0 = none
    QTimer wait_;
    int checks_ = 0;
};
} // namespace

void wire_trading_bridges(NodeRegistry& registry) {
    using namespace fincept::trading;

    // ── Place Order ───────────────────────────────────────────────
    auto* place_def = const_cast<NodeTypeDef*>(registry.find("trading.place_order"));
    if (place_def) {
        place_def->execute = [](const QJsonObject& params, const QVector<QJsonValue>& inputs,
                                std::function<void(bool, QJsonValue, QString)> cb) {
            QString mode = params.value("mode").toString("paper");
            QString broker = params.value("broker").toString("fyers");
            QString symbol = params.value("symbol").toString();
            QString exchange = params.value("exchange").toString(wf_gate::default_exchange());
            QString side = params.value("side").toString("buy");
            QString product_str = params.value("product_type").toString("delivery");
            QString order_type_str = params.value("order_type").toString("market");
            double qty = params.value("quantity").toDouble(1);
            double price = params.value("price").toDouble(0);
            const double stop_price = params.value("stop_price").toDouble(0);
            const double stop_loss = params.value("stop_loss").toDouble(0);
            const double take_profit = params.value("take_profit").toDouble(0);
            const double trail = params.value("trail").toDouble(0);
            QString validity = params.value("validity").toString("DAY");
            bool paper = (mode == "paper");

            // Refuse an order that cannot be what the node says, before anything is sent. A stop
            // order used to go out with trigger 0 (live) or always fail (paper), and an unknown
            // order type was sent live as a MARKET order.
            const bool is_stop = order_type_str == "stop" || order_type_str == "stop_limit";
            const bool needs_limit = order_type_str == "limit" || order_type_str == "stop_limit";
            if (!is_stop && !needs_limit && order_type_str != "market") {
                cb(false, {}, QString("Unknown order type '%1' — use market, limit, stop or stop_limit").arg(order_type_str));
                return;
            }
            if (is_stop && !(stop_price > 0)) {
                cb(false, {}, QString("Trigger Price is required for %1 orders").arg(order_type_str));
                return;
            }
            if (needs_limit && !(price > 0)) {
                cb(false, {}, QString("Limit Price is required for %1 orders").arg(order_type_str));
                return;
            }
            if (const QString problem = bridge_logic::exit_levels_problem(side != "sell",
                                                                          needs_limit ? price
                                                                          : is_stop   ? stop_price
                                                                                      : 0,
                                                                          stop_loss, take_profit, trail);
                !problem.isEmpty()) {
                cb(false, {}, problem);
                return;
            }

            AuditLogger::instance().log(
                AuditAction::OrderPlaced, {}, {}, symbol,
                QString("[%1] %2 %3 %4 x%5 via %6").arg(mode.toUpper(), product_str, side, symbol).arg(qty).arg(broker),
                params, paper);

            if (paper) {
                WfbPaperOrder order;
                order.symbol = symbol;
                order.exchange = exchange;
                order.side = side;
                order.type = order_type_str;
                order.quantity = qty;
                // A plain stop is a stop-MARKET order: no limit price, only the trigger.
                if (needs_limit)
                    order.price = price;
                if (is_stop)
                    order.stop_price = stop_price;
                order.stop_loss = stop_loss;
                order.take_profit = take_profit;
                order.trail = trail;
                // The product goes with the order (it used to be dropped, so every workflow
                // paper position was intraday/MIS — auto-squared at the close — whatever
                // Product Type said, and never a holding).
                order.product = QString::fromLatin1(product_to_broker_str(parse_product(product_str)));
                order.source = bridge_order_source(params);
                auto book = [cb, order](double market_price, const PtDelayedQuote& quote) {
                    QString error;
                    const auto placed = wfb_book_paper_order(order, market_price, quote, &error);
                    cb(placed.has_value(), placed ? QJsonValue(wfb_paper_output(order, *placed)) : QJsonValue(), error);
                };

                // A paper MARKET order fills at a real price: the node's own, else the one its
                // input carries for this symbol, else the newest public one.
                const bool market = order_type_str == "market";
                const double known = !market ? 0 : price > 0 ? price : bridge_logic::reference_price(inputs, symbol);
                if (known > 0) {
                    book(known, {});
                    return;
                }
                if (!market) {
                    if (const QString reason = wfb_no_feed_reason(symbol, exchange); !reason.isEmpty()) {
                        cb(false, {}, reason);
                        return;
                    }
                }
                const QString run_token = params.value("_run_token").toString();
                paper_book::fetch_price(
                    symbol, exchange,
                    [cb, book, market, symbol, run_token](const PtDelayedQuote& quote, const QString& why) {
                        if (!wfb_run_alive(run_token)) {
                            cb(false, {}, wfb_tr("The workflow was stopped before the order was placed"));
                            return;
                        }
                        if (market && !quote.valid()) {
                            cb(false, {},
                               wfb_tr("Paper market order for %1 has no price to fill at: %2. Connect a quote for %1 "
                                      "in front of it, or set Limit Price.")
                                   .arg(symbol, why));
                            return;
                        }
                        book(quote.price, quote);
                    });
                return;
            }

            const QString order_source = bridge_order_source(params);
            (void)QtConcurrent::run(&order_thread_pool(), [cb, symbol, exchange, side, product_str, order_type_str, qty,
                                                           price, stop_price, stop_loss, take_profit, trail, validity,
                                                           broker, order_source]() {
                QString account_id = find_account_for_broker(broker);
                if (account_id.isEmpty()) {
                    cb(false, {}, QString("No account configured for broker: %1").arg(broker));
                    return;
                }

                UnifiedOrder order;
                order.symbol = symbol;
                order.exchange = exchange;
                order.side = (side == "sell") ? OrderSide::Sell : OrderSide::Buy;
                if (order_type_str == "limit")
                    order.order_type = OrderType::Limit;
                else if (order_type_str == "stop")
                    order.order_type = OrderType::StopLoss;
                else if (order_type_str == "stop_limit")
                    order.order_type = OrderType::StopLossLimit;
                else
                    order.order_type = OrderType::Market;
                order.quantity = qty;
                // SL-M (stop) carries only the trigger; SL (stop_limit) carries both. A market order
                // has no price: an account in PAPER mode would fill it at a number left in that field.
                if (order_type_str == "limit" || order_type_str == "stop_limit")
                    order.price = price;
                if (order_type_str == "stop" || order_type_str == "stop_limit")
                    order.stop_price = stop_price;
                order.stop_loss = stop_loss;
                order.take_profit = take_profit;
                order.trail = trail;
                order.validity = validity;
                order.product_type = parse_product(product_str);
                order.source = order_source;

                if (gate_or_queue(account_id, order, cb))
                    return;

                const WfbSent sent = wfb_send(account_id, order);

                if (!sent.answer.success) {
                    QString friendly = sent.answer.message;
                    if (friendly.contains("Margin Shortfall", Qt::CaseInsensitive))
                        friendly += "\n→ Insufficient margin. Add funds or reduce order size.";
                    else if (friendly.contains("No Holdings uploaded", Qt::CaseInsensitive))
                        friendly += "\n→ Authorize TPIN via your broker app, then retry.";
                    cb(false, sent.ids.isEmpty() ? QJsonValue() : wfb_live_output(account_id, broker, order, sent),
                       friendly);
                    return;
                }

                // Poll order status to catch async rejections (TPIN, risk checks).
                // The order is already out, so the 2 s wait + poll hops to the
                // blocking-jobs pool and this order-pool thread is free at once.
                (void)QtConcurrent::run(&blocking_thread_pool(), [cb, order, sent, account_id, product_str, broker]() {
                    QThread::msleep(2000);

                    QVector<bridge_logic::OrderLine> lines(sent.ids.size(), {"submitted", "pending", 0, {}, false});
                    if (const auto orders = wfb_account_orders(account_id); orders.success && orders.data) {
                        for (const auto& o : *orders.data) {
                            if (const auto i = sent.ids.indexOf(o.order_id); i >= 0)
                                lines[i] = {o.status.toLower(), order_state(o.status), o.filled_qty, o.message,
                                            order_is_done(o.status)};
                        }
                    }
                    const bridge_logic::OrderLine now = bridge_logic::combined_line(lines);

                    QJsonObject out = wfb_live_output(account_id, broker, order, sent);
                    out["product_type"] = product_str;
                    out["status"] = now.status; // in the broker's words
                    out["state"] = now.state;   // in the words of a paper order
                    if (now.filled > 0)
                        out["filled_qty"] = now.filled;

                    if (now.over && now.state != "filled") {
                        const QString& reject_reason = now.message;
                        out.remove("note"); // about an order that is still there
                        QString friendly =
                            reject_reason.isEmpty() ? wfb_tr("The order is %1.").arg(now.state) : reject_reason;
                        if (now.filled > 0)
                            friendly += "\n→ " + wfb_tr("%1 of %2 were executed before that.")
                                                     .arg(ExpressionEngine::value_to_string(now.filled),
                                                          ExpressionEngine::value_to_string(order.quantity));
                        if (reject_reason.contains("Margin Shortfall", Qt::CaseInsensitive))
                            friendly += "\n→ Insufficient margin. Add funds or reduce order size.";
                        else if (reject_reason.contains("No Holdings uploaded", Qt::CaseInsensitive) ||
                                 reject_reason.contains("TPIN", Qt::CaseInsensitive))
                            friendly += "\n→ Authorize TPIN in your broker app to sell from holdings.";
                        else if (reject_reason.contains("market", Qt::CaseInsensitive) &&
                                 reject_reason.contains("close", Qt::CaseInsensitive))
                            friendly += "\n→ Market is closed. Retry during trading hours or enable AMO.";
                        else if (reject_reason.contains("RMS", Qt::CaseInsensitive) ||
                                 reject_reason.contains("RISK", Qt::CaseInsensitive))
                            friendly += "\n→ Broker risk check failed. Verify your account limits.";
                        out["error"] = friendly;
                        cb(false, out, friendly);
                    } else {
                        cb(true, out, {});
                    }
                });
            });
        };
    }

    // ── Cancel Order ──────────────────────────────────────────────
    auto* cancel_def = const_cast<NodeTypeDef*>(registry.find("trading.cancel_order"));
    if (cancel_def) {
        cancel_def->execute = [](const QJsonObject& params, const QVector<QJsonValue>& inputs,
                                 std::function<void(bool, QJsonValue, QString)> cb) {
            QString order_id = params.value("order_id").toString();
            QString mode = params.value("mode").toString("paper");
            QString broker = params.value("broker").toString("fyers");
            QStringList order_ids; // an order may have gone out as several (WfbSent)

            if (order_id.isEmpty() && !inputs.isEmpty() && inputs[0].isObject()) {
                order_id = inputs[0].toObject().value("order_id").toString();
                for (const QJsonValue& id : inputs[0].toObject().value("order_ids").toArray())
                    order_ids << id.toString();
            }
            if (order_id.isEmpty()) {
                cb(false, {}, "Order ID is required");
                return;
            }

            if (mode == "paper") {
                // Look the order up first: pt_cancel_order() is silent for an unknown id and for
                // an order that is no longer resting, and the node reported "cancelled" for both.
                try {
                    const std::optional<PtOrder> order = wfb_find_paper_order(order_id);
                    if (!order) {
                        cb(false, {}, QString("No paper order %1 in the workflow paper portfolio").arg(order_id));
                        return;
                    }
                    if (order->status != "pending" && order->status != "partial") {
                        cb(false, {}, QString("Paper order %1 is %2 — nothing to cancel").arg(order_id, order->status));
                        return;
                    }
                    // Out of the matcher first: a cancelled order must not fill on the next price.
                    OrderMatcher::instance().remove_order(order_id);
                    pt_cancel_order(order_id);
                    QJsonObject out;
                    out["order_id"] = order_id;
                    out["symbol"] = order->symbol;
                    out["side"] = order->side;
                    out["cancelled_quantity"] = order->quantity - order->filled_qty;
                    out["filled_qty"] = order->filled_qty;
                    out["status"] = "cancelled";
                    out["mode"] = "paper";
                    cb(true, out, {});
                } catch (const std::exception& ex) {
                    LOG_ERROR("ServiceBridges",
                              logf("Workflow paper cancel failed", {{"order_id", order_id}, {"error", ex.what()}}));
                    cb(false, {}, QString("Paper trading error: %1").arg(ex.what()));
                }
                return;
            }

            (void)QtConcurrent::run(&order_thread_pool(), [cb, order_id, order_ids, broker]() {
                QString account_id = find_account_for_broker(broker);
                if (account_id.isEmpty()) {
                    cb(false, {}, QString("No account configured for broker: %1").arg(broker));
                    return;
                }

                QJsonObject out;
                out["order_id"] = order_id;
                out["broker"] = broker;
                QVector<QPair<QString, QString>> failed;
                for (const QString& id : order_ids.size() > 1 ? order_ids : QStringList{order_id}) {
                    if (const auto r = UnifiedTrading::instance().cancel_order(account_id, id); !r.success)
                        failed.append({order_ids.size() > 1 ? id : QString(), r.message});
                }
                if (order_ids.size() > 1)
                    out["order_ids"] = QJsonArray::fromStringList(order_ids);
                out["status"] = failed.isEmpty() ? "cancelled" : "failed";
                const QString problem = failed.isEmpty()       ? QString()
                                        : order_ids.size() > 1 ? wfb_failures_text(failed)
                                                               : failed.first().second;
                if (!failed.isEmpty())
                    out["error"] = problem;
                cb(failed.isEmpty(), out, problem);
            });
        };
    }

    // ── Modify Order ──────────────────────────────────────────────
    auto* modify_def = const_cast<NodeTypeDef*>(registry.find("trading.modify_order"));
    if (modify_def) {
        modify_def->execute = [](const QJsonObject& params, const QVector<QJsonValue>& inputs,
                                 std::function<void(bool, QJsonValue, QString)> cb) {
            QString order_id = params.value("order_id").toString();
            QString mode = params.value("mode").toString("paper");
            QString broker = params.value("broker").toString("fyers");
            double new_qty = params.value("quantity").toDouble(0);
            double new_price = params.value("price").toDouble(0);
            const double new_trigger = params.value("stop_price").toDouble(0);

            if (order_id.isEmpty() && !inputs.isEmpty() && inputs[0].isObject()) {
                const QJsonObject from = inputs[0].toObject();
                order_id = from.value("order_id").toString();
                if (const auto ids = from.value("order_ids").toArray().toVariantList(); ids.size() > 1) {
                    cb(false, {},
                       wfb_tr("The order went out as %1 orders (%2). Name the one to modify in Order ID.")
                           .arg(QString::number(ids.size()), QVariant(ids).toStringList().join(QStringLiteral(", "))));
                    return;
                }
            }
            if (order_id.isEmpty()) {
                cb(false, {}, "Order ID is required");
                return;
            }
            if (!(new_qty > 0) && !(new_price > 0) && !(new_trigger > 0)) {
                cb(false, {}, wfb_tr("Set New Quantity, New Price or New Trigger Price to modify the order"));
                return;
            }

            if (mode == "paper") {
                // A modify in the paper engine is a cancel and a replacement with the new
                // quantity / price / trigger (same symbol, side and type).
                try {
                    const std::optional<PtOrder> order = wfb_find_paper_order(order_id);
                    if (!order) {
                        cb(false, {}, QString("No paper order %1 in the workflow paper portfolio").arg(order_id));
                        return;
                    }
                    if (order->status != "pending") {
                        cb(false, {},
                           QString("Paper order %1 is %2 — only a pending order can be modified").arg(order_id, order->status));
                        return;
                    }
                    if (new_price > 0 && order->order_type == "stop") {
                        cb(false, {}, "A stop (market) order has no limit price to modify");
                        return;
                    }
                    if (new_trigger > 0 && !order->stop_price) {
                        cb(false, {}, wfb_tr("A %1 order has no trigger price to modify").arg(order->order_type));
                        return;
                    }
                    // The replacement blocks margin at the per-symbol factor: check the
                    // rate BEFORE the original is cancelled, so a missing rate leaves it intact.
                    if (QString fx_reason;
                        !paper_book::prepare_fx(order->symbol, order->exchange, order->reduce_only, &fx_reason)) {
                        cb(false, {}, fx_reason);
                        return;
                    }
                    // Replaces the order in the matcher too, and puts the original back when the
                    // new one is refused (its message says which happened).
                    const PtOrder replacement = pt_modify_order(order_id, new_qty, new_price, new_trigger);
                    QJsonObject out;
                    out["order_id"] = replacement.id;
                    out["replaced_order_id"] = order_id;
                    out["symbol"] = replacement.symbol;
                    out["side"] = replacement.side;
                    out["quantity"] = replacement.quantity;
                    if (replacement.price)
                        out["price"] = *replacement.price;
                    if (replacement.stop_price)
                        out["stop_price"] = *replacement.stop_price;
                    out["status"] = "modified";
                    out["note"] = "Paper modify = cancel + replace: the order has a new id";
                    out["mode"] = "paper";
                    cb(true, out, {});
                } catch (const std::exception& ex) {
                    LOG_ERROR("ServiceBridges",
                              logf("Workflow paper modify failed", {{"order_id", order_id}, {"error", ex.what()}}));
                    cb(false, {}, QString("Paper trading error: %1").arg(ex.what()));
                }
                return;
            }

            (void)QtConcurrent::run(&order_thread_pool(), [cb, order_id, broker, new_qty, new_price, new_trigger,
                                                           source = bridge_order_source(params)]() {
                QString account_id = find_account_for_broker(broker);
                if (account_id.isEmpty()) {
                    cb(false, {}, QString("No account configured for broker: %1").arg(broker));
                    return;
                }

                OrderEdit edit;
                if (new_qty > 0)
                    edit.quantity = new_qty;
                if (new_price > 0)
                    edit.price = new_price;
                if (new_trigger > 0)
                    edit.stop_price = new_trigger;
                edit.source = source;

                auto response = UnifiedTrading::instance().change_order(account_id, order_id, edit);
                QJsonObject out;
                out["order_id"] = response.order_id;
                if (response.order_id != order_id)
                    out["replaced_order_id"] = order_id;
                out["broker"] = broker;
                out["mode"] = response.mode;
                out["status"] = response.success ? "modified" : "failed";
                if (!response.message.isEmpty())
                    out[response.success ? "note" : "error"] = response.message;
                cb(response.success, out, response.success ? QString{} : response.message);
            });
        };
    }

    // ── Get Orders ────────────────────────────────────────────────
    auto* orders_def = const_cast<NodeTypeDef*>(registry.find("trading.get_orders"));
    if (orders_def) {
        orders_def->execute = [](const QJsonObject& params, const QVector<QJsonValue>&,
                                 std::function<void(bool, QJsonValue, QString)> cb) {
            QString mode = params.value("mode").toString("paper");
            QString broker = params.value("broker").toString("fyers");
            QString status_filter = params.value("status").toString("all");

            if (mode == "paper") {
                QString portfolio_id = paper_book::portfolio_id();
                // Filter in C++ with the paper engine's own statuses: "open" was passed straight
                // to SQL ("AND status = 'open'") and matched nothing — resting paper orders are
                // "pending" / "partial".
                auto orders = pt_get_orders(portfolio_id);
                QJsonArray arr;
                for (const auto& o : orders) {
                    if (status_filter == "open" && o.status != "pending" && o.status != "partial")
                        continue;
                    if (status_filter == "filled" && o.status != "filled")
                        continue;
                    if (status_filter == "cancelled" && o.status != "cancelled" && o.status != "rejected")
                        continue;
                    if (status_filter != "all" && status_filter != "open" && status_filter != "filled" &&
                        status_filter != "cancelled" && o.status != status_filter)
                        continue;
                    QJsonObject obj;
                    obj["order_id"] = o.id;
                    obj["symbol"] = o.symbol;
                    obj["side"] = o.side;
                    obj["order_type"] = o.order_type;
                    obj["product_type"] = o.product;
                    obj["quantity"] = o.quantity;
                    obj["filled_qty"] = o.filled_qty;
                    obj["status"] = o.status;
                    obj["state"] = order_state(o.status);
                    obj["mode"] = "paper";
                    if (o.price)
                        obj["price"] = *o.price;
                    if (o.stop_price)
                        obj["stop_price"] = *o.stop_price;
                    if (o.avg_price)
                        obj["avg_price"] = *o.avg_price;
                    arr.append(obj);
                }
                cb(true, arr, {});
                return;
            }

            (void)QtConcurrent::run([cb, broker, status_filter]() {
                QString account_id = find_account_for_broker(broker);
                if (account_id.isEmpty()) {
                    cb(false, {}, QString("No account configured for broker: %1").arg(broker));
                    return;
                }

                const auto result = wfb_account_orders(account_id);
                if (!result.success || !result.data) {
                    cb(false, {}, result.error.isEmpty() ? wfb_tr("The orders could not be read") : result.error);
                    return;
                }

                QJsonArray arr;
                for (const auto& o : *result.data) {
                    // "open" is every order that can still fill, a partly filled one too.
                    const bool filled = order_state(o.status) == QLatin1String("filled");
                    if ((status_filter == "open" && order_is_done(o.status)) ||
                        (status_filter == "filled" && !filled) ||
                        (status_filter == "cancelled" && (filled || !order_is_done(o.status))))
                        continue;
                    QJsonObject obj;
                    obj["order_id"] = o.order_id;
                    obj["symbol"] = o.symbol;
                    obj["exchange"] = o.exchange;
                    obj["side"] = o.side;
                    obj["order_type"] = o.order_type;
                    obj["product_type"] = o.product_type;
                    obj["quantity"] = o.quantity;
                    obj["price"] = o.price;
                    if (o.trigger_price > 0)
                        obj["stop_price"] = o.trigger_price;
                    obj["filled_qty"] = o.filled_qty;
                    obj["avg_price"] = o.avg_price;
                    obj["status"] = o.status;
                    obj["state"] = order_state(o.status);
                    obj["timestamp"] = o.timestamp;
                    obj["mode"] = wfb_account_mode(account_id);
                    arr.append(obj);
                }
                cb(true, arr, {});
            });
        };
    }

    // ── Get Positions ─────────────────────────────────────────────
    auto* pos_def = const_cast<NodeTypeDef*>(registry.find("trading.get_positions"));
    if (pos_def) {
        pos_def->execute = [](const QJsonObject& params, const QVector<QJsonValue>&,
                              std::function<void(bool, QJsonValue, QString)> cb) {
            QString mode = params.value("mode").toString("paper");
            QString broker = params.value("broker").toString("fyers");

            if (mode == "paper") {
                QString portfolio_id = paper_book::portfolio_id();
                auto positions = pt_get_positions(portfolio_id);
                QJsonArray arr;
                for (const auto& p : positions) {
                    QJsonObject obj;
                    obj["symbol"] = p.symbol;
                    obj["exchange"] = paper_book::exchange_of(p.symbol);
                    // What the prices and the P&L below are in: the instrument's currency, not the book's.
                    if (const QString ccy = paper_book::currency_of(p.symbol); !ccy.isEmpty())
                        obj["currency"] = ccy;
                    obj["side"] = p.side;
                    obj["product_type"] = p.product;
                    obj["quantity"] = p.quantity;
                    obj["entry_price"] = p.entry_price;
                    // Blank, not the entry price and a P&L of zero, when nothing prices the symbol.
                    const bool priced = paper_book::is_priced(p.symbol);
                    obj["current_price"] = priced ? QJsonValue(p.current_price) : QJsonValue();
                    obj["unrealized_pnl"] = priced ? QJsonValue(p.unrealized_pnl) : QJsonValue();
                    if (!priced)
                        obj["note"] =
                            wfb_tr("There is no public price for this symbol, so its value now is not known.");
                    obj["realized_pnl"] = p.realized_pnl;
                    obj["mode"] = "paper";
                    arr.append(obj);
                }
                cb(true, arr, {});
                return;
            }

            (void)QtConcurrent::run([cb, broker]() {
                QString account_id = find_account_for_broker(broker);
                if (account_id.isEmpty()) {
                    cb(false, {}, QString("No account configured for broker: %1").arg(broker));
                    return;
                }

                const auto result = wfb_account_positions(account_id);
                if (!result.success || !result.data) {
                    cb(false, {}, result.error.isEmpty() ? wfb_tr("The positions could not be read") : result.error);
                    return;
                }

                QJsonArray arr;
                for (const auto& p : *result.data) {
                    QJsonObject obj;
                    obj["symbol"] = p.symbol;
                    obj["exchange"] = p.exchange;
                    obj["side"] = p.side;
                    obj["quantity"] = p.quantity;
                    obj["avg_price"] = p.avg_price;
                    obj["ltp"] = p.ltp;
                    obj["pnl"] = p.pnl;
                    obj["pnl_pct"] = p.pnl_pct;
                    obj["product_type"] = p.product_type;
                    obj["mode"] = wfb_account_mode(account_id);
                    arr.append(obj);
                }
                cb(true, arr, {});
            });
        };
    }

    // ── Get Holdings ──────────────────────────────────────────────
    auto* hold_def = const_cast<NodeTypeDef*>(registry.find("trading.get_holdings"));
    if (hold_def) {
        hold_def->execute = [](const QJsonObject& params, const QVector<QJsonValue>&,
                               std::function<void(bool, QJsonValue, QString)> cb) {
            QString mode = params.value("mode").toString("paper");
            QString broker = params.value("broker").toString("fyers");

            if (mode == "paper") {
                // Delivery (CNC) paper positions are the holdings, as on the Equity Trading
                // screen. This used to return an empty list whatever the paper book held.
                try {
                    QJsonArray arr;
                    for (const auto& p : pt_get_positions(paper_book::portfolio_id())) {
                        if (!product_is_delivery(p.product))
                            continue;
                        const double ltp = p.current_price > 0.0 ? p.current_price : p.entry_price;
                        const double invested = p.entry_price * p.quantity;
                        const double current = ltp * p.quantity;
                        const double pnl = p.side.compare("short", Qt::CaseInsensitive) == 0 ? invested - current
                                                                                              : current - invested;
                        QJsonObject obj;
                        obj["symbol"] = p.symbol;
                        obj["exchange"] = paper_book::exchange_of(p.symbol);
                        if (const QString ccy = paper_book::currency_of(p.symbol); !ccy.isEmpty())
                            obj["currency"] = ccy; // of the prices and values below
                        obj["quantity"] = p.quantity;
                        obj["avg_price"] = p.entry_price;
                        obj["invested_value"] = invested;
                        // Blank, not the entry price and a P&L of zero, when nothing prices the symbol.
                        const bool priced = paper_book::is_priced(p.symbol);
                        obj["ltp"] = priced ? QJsonValue(ltp) : QJsonValue();
                        obj["pnl"] = priced ? QJsonValue(pnl) : QJsonValue();
                        obj["pnl_pct"] =
                            priced ? QJsonValue(invested > 0.0 ? pnl / invested * 100.0 : 0.0) : QJsonValue();
                        obj["current_value"] = priced ? QJsonValue(current) : QJsonValue();
                        if (!priced)
                            obj["note"] =
                                wfb_tr("There is no public price for this symbol, so its value now is not known.");
                        obj["mode"] = "paper";
                        arr.append(obj);
                    }
                    cb(true, arr, {});
                } catch (const std::exception& ex) {
                    LOG_ERROR("ServiceBridges", logf("Workflow paper holdings read failed", {{"error", ex.what()}}));
                    cb(false, {}, QString("Paper trading error: %1").arg(ex.what()));
                }
                return;
            }

            (void)QtConcurrent::run([cb, broker]() {
                QString account_id = find_account_for_broker(broker);
                if (account_id.isEmpty()) {
                    cb(false, {}, QString("No account configured for broker: %1").arg(broker));
                    return;
                }

                auto creds = AccountManager::instance().load_credentials(account_id);
                auto* ibk = AccountManager::instance().broker_for(account_id);
                if (!ibk) {
                    cb(false, {}, "Broker not found in registry");
                    return;
                }

                auto result = ibk->get_holdings(creds);
                if (!result.success) {
                    cb(false, {}, result.error);
                    return;
                }

                QJsonArray arr;
                for (const auto& h : result.data.value()) {
                    QJsonObject obj;
                    obj["symbol"] = h.symbol;
                    obj["exchange"] = h.exchange;
                    obj["quantity"] = h.quantity;
                    obj["avg_price"] = h.avg_price;
                    obj["ltp"] = h.ltp;
                    obj["pnl"] = h.pnl;
                    obj["pnl_pct"] = h.pnl_pct;
                    obj["invested_value"] = h.invested_value;
                    obj["current_value"] = h.current_value;
                    arr.append(obj);
                }
                cb(true, arr, {});
            });
        };
    }

    // ── Get Balance ───────────────────────────────────────────────
    auto* balance_def = const_cast<NodeTypeDef*>(registry.find("trading.get_balance"));
    if (balance_def) {
        balance_def->execute = [](const QJsonObject& params, const QVector<QJsonValue>&,
                                  std::function<void(bool, QJsonValue, QString)> cb) {
            QString mode = params.value("mode").toString("paper");
            QString broker = params.value("broker").toString("fyers");

            if (mode == "paper") {
                // The workflow paper portfolio's real funds (computed as the Equity Trading
                // screen's paper funds card does) — not a constant 1,000,000.
                try {
                    const QString portfolio_id = paper_book::portfolio_id();
                    const PtPortfolio portfolio = pt_get_portfolio(portfolio_id);
                    double used_margin = 0.0, intraday_unrealized = 0.0;
                    double holdings_value = 0.0, holdings_unrealized = 0.0;
                    QStringList at_cost;
                    for (const auto& p : pt_get_positions(portfolio_id)) {
                        if (!paper_book::is_priced(p.symbol))
                            at_cost << p.symbol;
                        // Values are in the instrument's currency, the cash is in the book's: adding
                        // dollars to rupees gave a total that was neither.
                        const QString ccy = paper_book::currency_of(p.symbol);
                        const double fx =
                            trading::PaperMarkService::display_fx(portfolio_id, p.symbol, ccy, portfolio.currency);
                        if (!std::isfinite(fx)) {
                            cb(false, {},
                               wfb_tr("The balance cannot be added up yet: the %1 to %2 exchange rate for %3 has not "
                                      "arrived. Try again in a few seconds.")
                                   .arg(ccy, portfolio.currency, p.symbol));
                            return;
                        }
                        if (product_is_delivery(p.product)) {
                            const double ltp = p.current_price > 0.0 ? p.current_price : p.entry_price;
                            const double invested = p.entry_price * p.quantity * fx;
                            const double current = ltp * p.quantity * fx;
                            holdings_value += current;
                            holdings_unrealized += p.side.compare("short", Qt::CaseInsensitive) == 0
                                                       ? invested - current
                                                       : current - invested;
                        } else {
                            used_margin += p.held_margin; // cash, already in the book's currency
                            intraday_unrealized += p.unrealized_pnl * fx;
                        }
                    }
                    QJsonObject out;
                    out["available_balance"] = portfolio.balance;
                    out["used_margin"] = used_margin;
                    out["holdings_value"] = holdings_value;
                    out["unrealized_pnl"] = intraday_unrealized + holdings_unrealized;
                    out["total_balance"] = portfolio.balance + used_margin + holdings_value + intraday_unrealized;
                    out["opening_balance"] = portfolio.initial_balance;
                    out["currency"] = portfolio.currency;
                    if (!at_cost.isEmpty())
                        out["note"] =
                            wfb_tr("Counted at the price they were bought at, because there is no public price "
                                   "for them: %1")
                                .arg(at_cost.join(QStringLiteral(", ")));
                    out["broker"] = "paper";
                    out["mode"] = "paper";
                    cb(true, out, {});
                } catch (const std::exception& ex) {
                    LOG_ERROR("ServiceBridges", logf("Workflow paper balance read failed", {{"error", ex.what()}}));
                    cb(false, {}, QString("Paper trading error: %1").arg(ex.what()));
                }
                return;
            }

            (void)QtConcurrent::run([cb, broker]() {
                QString account_id = find_account_for_broker(broker);
                if (account_id.isEmpty()) {
                    cb(false, {}, QString("No account configured for broker: %1").arg(broker));
                    return;
                }

                auto creds = AccountManager::instance().load_credentials(account_id);
                auto* ibk = AccountManager::instance().broker_for(account_id);
                if (!ibk) {
                    cb(false, {}, "Broker not found in registry");
                    return;
                }

                auto result = ibk->get_funds(creds);
                if (!result.success) {
                    cb(false, {}, result.error);
                    return;
                }

                auto& f = result.data.value();
                QJsonObject out;
                out["available_balance"] = f.available_balance;
                out["used_margin"] = f.used_margin;
                out["total_balance"] = f.total_balance;
                out["collateral"] = f.collateral;
                out["broker"] = broker;
                cb(true, out, {});
            });
        };
    }

    // ── Close Position ────────────────────────────────────────────
    auto* close_def = const_cast<NodeTypeDef*>(registry.find("trading.close_position"));
    if (close_def) {
        close_def->execute = [](const QJsonObject& params, const QVector<QJsonValue>& inputs,
                                std::function<void(bool, QJsonValue, QString)> cb) {
            QString mode = params.value("mode").toString("paper");
            QString broker = params.value("broker").toString("fyers");
            QString symbol = params.value("symbol").toString();
            QString exchange = params.value("exchange").toString(wf_gate::default_exchange());
            QString product_str = params.value("product_type").toString();
            double qty = params.value("quantity").toDouble(0);

            if (symbol.isEmpty()) {
                cb(false, {}, "Symbol is required");
                return;
            }

            if (mode == "paper") {
                // Close the paper position for real (opposite side, capped at its size) at the
                // newest public price. It used to close at the position's last mark, which for a
                // book nothing marked was its entry price: every trade ended at a P&L of zero.
                QString no_position;
                const auto held = wfb_pick_paper_position(symbol, exchange, product_str, &no_position);
                if (!held) {
                    cb(false, {}, no_position);
                    return;
                }
                const QString booked_on = paper_book::exchange_of(held->symbol);
                const QString venue = booked_on.isEmpty() ? exchange : booked_on;
                const double carried = bridge_logic::reference_price(inputs, symbol);
                const QString source = bridge_exit_order_source(params); // paper: audit provenance only
                const QString run_token = params.value("_run_token").toString();
                paper_book::fetch_price(
                    held->symbol, venue,
                    [cb, symbol, exchange, product_str, venue, qty, carried, source,
                     run_token](const PtDelayedQuote& quote, const QString& why) {
                        if (!wfb_run_alive(run_token)) {
                            cb(false, {}, wfb_tr("The workflow was stopped before the position was closed"));
                            return;
                        }
                        const double px = quote.valid() ? quote.price : carried;
                        if (!(px > 0)) {
                            cb(false, {},
                               wfb_tr("The paper position in %1 was not closed, there is no price to close it at: %2")
                                   .arg(symbol, why));
                            return;
                        }
                        QString error;
                        const auto pos = wfb_pick_paper_position(symbol, exchange, product_str, &error);
                        if (!pos) { // closed meanwhile
                            cb(false, {}, error);
                            return;
                        }
                        WfbPaperOrder order;
                        order.symbol = pos->symbol;
                        order.exchange = venue;
                        order.side =
                            pos->side == QLatin1String("short") ? QStringLiteral("buy") : QStringLiteral("sell");
                        order.type = QStringLiteral("market");
                        order.quantity = bridge_logic::close_quantity(qty, pos->quantity);
                        order.product = pos->product;
                        order.reduce_only = true;
                        order.source = source;
                        const auto placed = wfb_book_paper_order(order, px, quote, &error);
                        if (!placed) {
                            cb(false, {}, error);
                            return;
                        }
                        QJsonObject out = wfb_paper_output(order, *placed);
                        out["product_type"] = order.product;
                        out["quantity_closed"] = order.quantity;
                        out["position_quantity"] = pos->quantity;
                        out["status"] = order.quantity < pos->quantity ? "partially_closed" : "closed";
                        cb(true, out, {});
                    });
                return;
            }

            const QString exit_source = bridge_exit_order_source(params);
            (void)QtConcurrent::run(&order_thread_pool(), [cb, symbol, exchange, product_str, qty, broker,
                                                           exit_source]() {
                QString account_id = find_account_for_broker(broker);
                if (account_id.isEmpty()) {
                    cb(false, {}, QString("No account configured for broker: %1").arg(broker));
                    return;
                }

                auto* ibk = AccountManager::instance().broker_for(account_id);
                if (!ibk) {
                    cb(false, {}, "Broker not found in registry");
                    return;
                }

                // Always read the position first: the close goes on the OPPOSITE side
                // of what is actually held (a short is bought back), in the position's
                // own product, and never for more than is held — the old code always
                // SOLD, so closing a short added to it.
                const auto book = wfb_account_positions(account_id);
                if (!book.success || !book.data) {
                    cb(false, {}, QString("Could not read positions to close %1: %2").arg(symbol, book.error));
                    return;
                }
                QString pick_error;
                const auto pos = wfb_pick_position(*ibk, *book.data, symbol, exchange, product_str, &pick_error);
                if (!pos) {
                    cb(false, {}, pick_error);
                    return;
                }
                const double held = std::abs(pos->quantity);
                UnifiedOrder order = wfb_closing_order(*ibk, *pos, exchange, product_str);
                order.quantity = bridge_logic::close_quantity(qty, held);
                order.source = exit_source;

                WfbSent sent;
                UnifiedOrderResponse& answer = sent.answer;
                if (order.quantity < held) {
                    // Risk-reducing: "workflow_exit:<id>". UnifiedTrading places it without
                    // approval only after re-reading the account's positions and verifying it
                    // reduces one; otherwise it is treated like an entry (Semi-Auto: queued).
                    sent = wfb_send(account_id, order);
                } else {
                    // The whole of it, the way every screen closes one: its stop and target orders
                    // are taken back first, or they would sell it a second time.
                    const auto closed = UnifiedTrading::instance().close_position(
                        account_id, pos->symbol, pos->exchange, pos->product_type, exit_source);
                    answer.success = closed.success;
                    answer.order_id = closed.data ? closed.data->order_id : QString();
                    answer.message = !closed.success ? closed.error : closed.data ? closed.data->note : QString();
                    answer.mode = wfb_account_mode(account_id);
                }
                QJsonObject out = wfb_live_output(account_id, broker, order, sent);
                out["symbol"] = symbol;
                out["product_type"] = QString::fromLatin1(product_to_broker_str(order.product_type));
                out["position_quantity"] = held;
                out["quantity_closed"] = answer.success ? order.quantity : sent.quantity;
                out["status"] = answer.success ? (order.quantity < held ? "partially_closed" : "closed") : "failed";
                cb(answer.success, out, answer.success ? QString{} : answer.message);
            });
        };
    }

    // ── Bracket Order ─────────────────────────────────────────────
    auto* bracket_def = const_cast<NodeTypeDef*>(registry.find("trading.bracket_order"));
    if (bracket_def) {
        bracket_def->execute = [](const QJsonObject& params, const QVector<QJsonValue>&,
                                  std::function<void(bool, QJsonValue, QString)> cb) {
            QString mode = params.value("mode").toString("paper");
            QString broker = params.value("broker").toString("fyers");
            QString symbol = params.value("symbol").toString();
            QString exchange = params.value("exchange").toString(wf_gate::default_exchange());
            QString side = params.value("side").toString("buy");
            double qty = params.value("quantity").toDouble(1);
            double entry = params.value("entry_price").toDouble(0);
            double sl = params.value("stop_loss").toDouble(0);
            double tp = params.value("take_profit").toDouble(0);
            const double trail = params.value("trail").toDouble(0);

            if (symbol.isEmpty()) {
                cb(false, {}, "Symbol is required");
                return;
            }
            if (sl <= 0) {
                cb(false, {}, "Stop loss is required for bracket orders");
                return;
            }
            if (tp <= 0) {
                cb(false, {}, "Take profit is required for bracket orders");
                return;
            }
            if (const QString problem = bridge_logic::exit_levels_problem(side != "sell", entry, sl, tp, trail);
                !problem.isEmpty()) {
                cb(false, {}, problem);
                return;
            }

            if (mode == "paper") {
                // A real paper bracket: the entry is booked, and the paper engine closes the
                // position when a delayed price reaches the stop loss or the target.
                WfbPaperOrder order;
                order.symbol = symbol;
                order.exchange = exchange;
                order.side = side;
                order.type = entry > 0 ? QStringLiteral("limit") : QStringLiteral("market");
                order.quantity = qty;
                if (entry > 0)
                    order.price = entry;
                order.stop_loss = sl;
                order.take_profit = tp;
                order.trail = trail;
                // Intraday, as a bracket is at the brokers.
                order.product = QString::fromLatin1(product_to_broker_str(ProductType::Intraday));
                order.source = bridge_order_source(params);
                const QString run_token = params.value("_run_token").toString();
                paper_book::fetch_price(
                    symbol, exchange, [cb, order, entry, run_token](const PtDelayedQuote& quote, const QString& why) {
                        if (!wfb_run_alive(run_token)) {
                            cb(false, {}, wfb_tr("The workflow was stopped before the order was placed"));
                            return;
                        }
                        if (!(entry > 0) && !quote.valid()) {
                            cb(false, {},
                               wfb_tr("Paper bracket for %1 has no price to enter at: %2").arg(order.symbol, why));
                            return;
                        }
                        QString error;
                        const auto placed = wfb_book_paper_order(order, quote.price, quote, &error);
                        if (!placed) {
                            cb(false, {}, error);
                            return;
                        }
                        QJsonObject out = wfb_paper_output(order, *placed);
                        out["entry_price"] = placed->avg_price.value_or(entry);
                        out["broker"] = "paper";
                        cb(true, out, {});
                    });
                return;
            }

            const QString order_source = bridge_order_source(params);
            (void)QtConcurrent::run(
                &order_thread_pool(), [cb, symbol, exchange, side, qty, entry, sl, tp, trail, broker, order_source]() {
                    QString account_id = find_account_for_broker(broker);
                    if (account_id.isEmpty()) {
                        cb(false, {}, QString("No account configured for broker: %1").arg(broker));
                        return;
                    }

                    UnifiedOrder order;
                    order.symbol = symbol;
                    order.exchange = exchange; // was never set — the order went out with no exchange
                    order.side = (side == "sell") ? OrderSide::Sell : OrderSide::Buy;
                    order.order_type = entry > 0 ? OrderType::Limit : OrderType::Market;
                    order.quantity = qty;
                    order.price = entry;
                    order.stop_loss = sl;
                    order.take_profit = tp;
                    order.trail = trail;
                    // An ordinary intraday order: most brokers have given up their "bracket" product. Its
                    // stop and target go out with it or, where the broker does not take them, once it fills.
                    order.product_type = ProductType::Intraday;
                    order.validity = "DAY";
                    order.source = order_source; // an entry order: under the approval rule

                    if (gate_or_queue(account_id, order, cb))
                        return;

                    const WfbSent sent = wfb_send(account_id, order);
                    QJsonObject out = wfb_live_output(account_id, broker, order, sent);
                    if (entry > 0) // a market entry has no price yet
                        out["entry_price"] = entry;
                    out["status"] = sent.answer.success ? "submitted" : "failed";
                    cb(sent.answer.success, out, sent.answer.success ? QString{} : sent.answer.message);
                });
        };
    }

    // ── Trailing Stop ─────────────────────────────────────────────
    auto* trail_def = const_cast<NodeTypeDef*>(registry.find("trading.trailing_stop"));
    if (trail_def) {
        trail_def->execute = [](const QJsonObject& params, const QVector<QJsonValue>&,
                                std::function<void(bool, QJsonValue, QString)> cb) {
            QString mode = params.value("mode").toString("paper");
            QString broker = params.value("broker").toString("fyers");
            QString symbol = params.value("symbol").toString();
            QString exchange = params.value("exchange").toString(wf_gate::default_exchange());
            QString product_str = params.value("product_type").toString();
            QString trail_type = params.value("trail_type").toString("percent");
            double trail_value = params.value("trail_value").toDouble(5.0);
            double qty = params.value("quantity").toDouble(0);

            if (symbol.isEmpty()) {
                cb(false, {}, "Symbol is required");
                return;
            }
            if (!(trail_value > 0)) {
                cb(false, {}, "Trail value must be greater than 0");
                return;
            }

            if (mode == "paper") {
                // A real paper stop order on the paper position, a trail away from the newest
                // public price; the same prices trigger it.
                QString no_position;
                const auto held = wfb_pick_paper_position(symbol, exchange, product_str, &no_position);
                if (!held) {
                    cb(false, {}, no_position);
                    return;
                }
                const QString booked_on = paper_book::exchange_of(held->symbol);
                const QString venue = booked_on.isEmpty() ? exchange : booked_on;
                if (const QString reason = wfb_no_feed_reason(held->symbol, venue); !reason.isEmpty()) {
                    cb(false, {}, reason);
                    return;
                }
                const QString run_token = params.value("_run_token").toString();
                paper_book::fetch_price(
                    held->symbol, venue,
                    [cb, symbol, exchange, product_str, venue, trail_type, trail_value, qty,
                     run_token](const PtDelayedQuote& quote, const QString& why) {
                        if (!wfb_run_alive(run_token)) {
                            cb(false, {}, wfb_tr("The workflow was stopped before the order was placed"));
                            return;
                        }
                        QString error;
                        const auto pos = wfb_pick_paper_position(symbol, exchange, product_str, &error);
                        if (!pos) { // closed meanwhile
                            cb(false, {}, error);
                            return;
                        }
                        if (!quote.valid()) {
                            cb(false, {},
                               wfb_tr("No stop was placed for %1, there is no price to place it from: %2")
                                   .arg(symbol, why));
                            return;
                        }
                        ExitPlan plan;
                        plan.portfolio_id = paper_book::portfolio_id();
                        plan.symbol = pos->symbol;
                        plan.exchange = venue;
                        plan.product = pos->product;
                        plan.entry_side = pos->side == QLatin1String("short") ? OrderSide::Sell : OrderSide::Buy;
                        WfbTrailingStop::start({.plan = plan,
                                                .quantity = bridge_logic::close_quantity(qty, pos->quantity),
                                                .last = quote.price,
                                                .trail_type = trail_type,
                                                .trail_value = trail_value},
                                               QJsonObject{{"symbol", symbol}, {"broker", "paper"}, {"mode", "paper"}},
                                               cb);
                    });
                return;
            }

            const QString source = bridge_exit_order_source(params);
            (void)QtConcurrent::run(&order_thread_pool(), [cb, symbol, exchange, product_str, trail_type, trail_value,
                                                           qty, broker, source]() {
                QString account_id = find_account_for_broker(broker);
                if (account_id.isEmpty()) {
                    cb(false, {}, QString("No account configured for broker: %1").arg(broker));
                    return;
                }
                auto* ibk = AccountManager::instance().broker_for(account_id);
                if (!ibk) {
                    cb(false, {}, "Broker not found in registry");
                    return;
                }

                // The trail used to be sent as an ABSOLUTE stop price (a 5% trail became a
                // stop at 5.00), with quantity 0 and always on the SELL side. Now: read the
                // position (side + size), read the last price, and place the stop the trail
                // away from it on the protective side.
                const auto book = wfb_account_positions(account_id);
                if (!book.success || !book.data) {
                    cb(false, {}, QString("Could not read positions for %1: %2").arg(symbol, book.error));
                    return;
                }
                QString pick_error;
                const auto pos = wfb_pick_position(*ibk, *book.data, symbol, exchange, product_str, &pick_error);
                if (!pos) {
                    cb(false, {}, pick_error);
                    return;
                }
                const UnifiedOrder close = wfb_closing_order(*ibk, *pos, exchange, product_str);

                double last = 0;
                const auto quote =
                    UnifiedTrading::instance().get_multi_quotes(account_id, {{close.symbol, close.exchange}});
                if (quote.success && quote.data.has_value() && !quote.data->isEmpty())
                    last = quote.data->first().ltp;
                if (!(last > 0))
                    last = pos->ltp;

                const auto account = AccountManager::instance().get_account(account_id);
                const bool simulated = wfb_is_simulated(account);
                ExitPlan plan;
                (simulated ? plan.portfolio_id : plan.account_id) = simulated ? account.paper_portfolio_id : account_id;
                plan.symbol = close.symbol;
                plan.exchange = close.exchange;
                plan.product = QString::fromLatin1(product_to_broker_str(close.product_type));
                plan.instrument_token = close.instrument_token;
                plan.entry_side = close.side == OrderSide::Sell ? OrderSide::Buy : OrderSide::Sell;
                const WfbTrailingStop::Request request{.plan = plan,
                                                       .quantity = bridge_logic::close_quantity(qty, close.quantity),
                                                       .last = last,
                                                       .tick = wfb_tick(account.broker_id, plan.symbol, plan.exchange),
                                                       .trail_type = trail_type,
                                                       .trail_value = trail_value};
                LOG_AUDIT(
                    "Orders",
                    logf("Trailing stop asked for by a workflow",
                         {{"source", source}, {"symbol", plan.symbol}, {"qty", request.quantity}, {"last", last}}));
                const QJsonObject out{{"symbol", symbol},
                                      {"exchange", plan.exchange},
                                      {"broker", broker},
                                      {"mode", wfb_account_mode(account_id)}};
                QMetaObject::invokeMethod(
                    QCoreApplication::instance(), [request, out, cb]() { WfbTrailingStop::start(request, out, cb); },
                    Qt::QueuedConnection);
            });
        };
    }

    // ── Scale In ──────────────────────────────────────────────────
    auto* scale_def = const_cast<NodeTypeDef*>(registry.find("trading.scale_in"));
    if (scale_def) {
        scale_def->execute = [](const QJsonObject& params, const QVector<QJsonValue>&,
                                std::function<void(bool, QJsonValue, QString)> cb) {
            QString mode = params.value("mode").toString("paper");
            QString broker = params.value("broker").toString("fyers");
            QString symbol = params.value("symbol").toString();
            QString exchange = params.value("exchange").toString(wf_gate::default_exchange());
            QString product_str = params.value("product_type").toString("delivery");
            QString side = params.value("side").toString("buy");
            const double total_qty = params.value("total_quantity").toDouble(100);
            const int tranches = static_cast<int>(std::clamp(params.value("tranches").toDouble(4), 1.0, 10000.0));
            const int interval_sec =
                static_cast<int>(std::clamp(params.value("interval_sec").toDouble(60), 0.0, 86400.0));
            const double stop_loss = params.value("stop_loss").toDouble(0);
            const double take_profit = params.value("take_profit").toDouble(0);
            const double trail = params.value("trail").toDouble(0);
            const QString run_token = params.value("_run_token").toString();

            if (symbol.isEmpty()) {
                cb(false, {}, "Symbol is required");
                return;
            }
            if (const QString problem =
                    bridge_logic::exit_levels_problem(side != "sell", 0, stop_loss, take_profit, trail);
                !problem.isEmpty()) {
                cb(false, {}, problem);
                return;
            }
            const QVector<double> sizes = bridge_logic::split_tranches(total_qty, tranches);
            if (sizes.isEmpty()) {
                cb(false, {},
                   wfb_tr("%1 cannot be split into %2 orders of at least 1 each. Lower Tranches or raise Total Qty.")
                       .arg(ExpressionEngine::value_to_string(total_qty))
                       .arg(tranches));
                return;
            }

            const QString order_source = bridge_order_source(params);
            if (mode == "paper") {
                WfbPaperOrder order;
                order.symbol = symbol;
                order.exchange = exchange;
                order.side = side;
                order.type = QStringLiteral("market");
                order.stop_loss = stop_loss;
                order.take_profit = take_profit;
                order.trail = trail;
                order.product = QString::fromLatin1(product_to_broker_str(parse_product(product_str)));
                order.source = order_source;
                WfbPaperScaleIn::start(order, total_qty, sizes, interval_sec, run_token, std::move(cb));
                return;
            }

            // Sleeps interval_sec between tranches (minutes by default), so it
            // lives on the blocking-jobs pool, never the global or order pool.
            (void)QtConcurrent::run(&blocking_thread_pool(), [cb, symbol, exchange, product_str, side, sizes, total_qty,
                                                              stop_loss, take_profit, trail, interval_sec, broker,
                                                              run_token, order_source]() {
                QString account_id = find_account_for_broker(broker);
                if (account_id.isEmpty()) {
                    cb(false, {}, QString("No account configured for broker: %1").arg(broker));
                    return;
                }

                UnifiedOrder order; // of every tranche; each has a stop and target for its own size
                order.symbol = symbol;
                order.exchange = exchange;
                order.side = (side == "sell") ? OrderSide::Sell : OrderSide::Buy;
                order.order_type = OrderType::Market;
                order.quantity = total_qty;
                order.stop_loss = stop_loss;
                order.take_profit = take_profit;
                order.trail = trail;
                order.validity = "DAY";
                // Same mapping as Place Order: "mtf" used to fall through to Delivery.
                order.product_type = parse_product(product_str);
                order.source = order_source;

                // Semi-Auto gate (headless entry): scale-in adds to a position,
                // so queue the full size for one-shot approval rather than placing
                // individual tranches. Auto mode falls through to the loop below.
                if (gate_or_queue(account_id, order, cb))
                    return;

                // Stop / abort of the workflow must halt the tranches: check the run before
                // every order and wake up every second while waiting between tranches.
                bridge_logic::ScaleInJournal journal(total_qty, sizes);
                for (qsizetype i = 0; i < sizes.size(); ++i) {
                    if (i > 0) {
                        for (int waited = 0; waited < interval_sec && wfb_run_alive(run_token); ++waited)
                            QThread::sleep(1);
                    }
                    if (!wfb_run_alive(run_token)) {
                        journal.stop();
                        break;
                    }

                    order.quantity = journal.next_size();
                    const WfbSent sent = wfb_send(account_id, order);
                    const UnifiedOrderResponse& response = sent.answer;
                    QJsonObject r;
                    r["order_id"] = response.order_id;
                    if (sent.ids.size() > 1)
                        r["order_ids"] = sent.id_array();
                    r["status"] = response.success ? "submitted" : "failed";
                    if (!response.message.isEmpty())
                        r[response.success ? "note" : "error"] = response.message;
                    journal.add(r, response.success, response.message, sent.quantity);
                    if (!response.success)
                        break;
                }

                // Before, a rejected tranche ended the loop and the node still reported success, so
                // the nodes after it acted on a position that was never built.
                const QString problem = journal.problem();
                if (!problem.isEmpty())
                    LOG_WARN("ServiceBridges", QString("Scale-in %1: %2").arg(symbol, problem));
                QJsonObject out = journal.output(symbol, side, broker, QStringLiteral("live"));
                if (stop_loss > 0 || take_profit > 0)
                    out["note"] = ExitPlans::means_text(account_id, order.product_type, stop_loss, take_profit, trail);
                cb(problem.isEmpty(), out, problem);
            });
        };
    }

    // ── Phase 3 §6: Get Quote ─────────────────────────────────────
    auto* quote_def = const_cast<NodeTypeDef*>(registry.find("trading.get_quote"));
    if (quote_def) {
        quote_def->execute = [](const QJsonObject& params, const QVector<QJsonValue>&,
                                std::function<void(bool, QJsonValue, QString)> cb) {
            QString account_id_param = params.value("account_id").toString();
            QString broker = params.value("broker").toString("fyers");
            QString symbol = params.value("symbol").toString();
            QString exchange = params.value("exchange").toString(wf_gate::default_exchange());
            if (symbol.isEmpty()) {
                cb(false, {}, "Symbol is required");
                return;
            }

            (void)QtConcurrent::run([cb, account_id_param, broker, symbol, exchange]() {
                QString account_id = resolve_account_id(account_id_param, broker);
                if (account_id.isEmpty()) {
                    cb(false, {}, QString("No account configured for broker: %1").arg(broker));
                    return;
                }

                QVector<QPair<QString, QString>> syms{{symbol, exchange}};
                auto resp = UnifiedTrading::instance().get_multi_quotes(account_id, syms);
                if (!resp.success || !resp.data.has_value() || resp.data->isEmpty()) {
                    cb(false, {}, resp.error.isEmpty() ? QString("No quote for %1").arg(symbol) : resp.error);
                    return;
                }

                const BrokerQuote& q = resp.data->first();
                QJsonObject out;
                out["symbol"] = symbol;
                out["exchange"] = exchange;
                out["ltp"] = q.ltp;
                out["bid"] = q.bid;
                out["ask"] = q.ask;
                out["volume"] = q.volume;
                out["oi"] = static_cast<double>(q.oi);
                out["open"] = q.open;
                out["high"] = q.high;
                out["low"] = q.low;
                out["close"] = q.close;
                out["change"] = q.change;
                out["change_pct"] = q.change_pct;
                cb(true, out, {});
            });
        };
    }

    // ── Phase 3 §6: Get Position (single symbol) ──────────────────
    auto* single_pos_def = const_cast<NodeTypeDef*>(registry.find("trading.get_position"));
    if (single_pos_def) {
        single_pos_def->execute = [](const QJsonObject& params, const QVector<QJsonValue>&,
                                     std::function<void(bool, QJsonValue, QString)> cb) {
            QString account_id_param = params.value("account_id").toString();
            QString broker = params.value("broker").toString("fyers");
            QString symbol = params.value("symbol").toString();
            QString product = params.value("product").toString();
            const QString exchange = params.value("exchange").toString().trimmed();
            if (symbol.isEmpty()) {
                cb(false, {}, "Symbol is required");
                return;
            }

            (void)QtConcurrent::run([cb, account_id_param, broker, symbol, product, exchange]() {
                QString account_id = resolve_account_id(account_id_param, broker);
                if (account_id.isEmpty()) {
                    cb(false, {}, QString("No account configured for broker: %1").arg(broker));
                    return;
                }

                auto* ibk = AccountManager::instance().broker_for(account_id);
                if (!ibk) {
                    cb(false, {}, "Broker not found in registry");
                    return;
                }

                const auto result = wfb_account_positions(account_id);
                if (!result.success || !result.data) {
                    cb(false, {}, result.error.isEmpty() ? wfb_tr("The positions could not be read") : result.error);
                    return;
                }

                // Exact, normalised symbol match on OPEN rows only (as the close / stop bridges
                // match). A substring match let "RELIANCE" return RELIANCEPP or a RELIANCE
                // option, "NIFTY" any NIFTY contract, and a closed (quantity 0) row win.
                // Product is a filter, read as this broker means it; Exchange narrows several
                // hits (it is not a hard filter: the select always holds a value, NSE by default).
                QVector<bridge_logic::PositionLine> lines;
                for (const auto& p : *result.data)
                    lines.append(
                        {bridge_logic::position_direction(p.quantity, p.side) != 0 &&
                             bridge_logic::symbols_match(p.symbol, symbol) &&
                             (product.isEmpty() || ibk->product_from_wire(p.product_type) == parse_product(product)),
                         true, p.exchange.compare(exchange, Qt::CaseInsensitive) == 0});
                const int picked = bridge_logic::pick_position(lines);
                if (picked == bridge_logic::kSeveralPositions) {
                    cb(false, {}, wfb_pick_problem(picked, symbol));
                    return;
                }
                if (picked >= 0) {
                    const BrokerPosition& p = result.data->at(picked);
                    QJsonObject out;
                    out["symbol"] = p.symbol;
                    out["exchange"] = p.exchange;
                    out["product"] = p.product_type;
                    out["quantity"] = p.quantity;
                    out["avg_price"] = p.avg_price;
                    out["ltp"] = p.ltp;
                    out["pnl"] = p.pnl;
                    out["pnl_pct"] = p.pnl_pct;
                    out["side"] = p.side;
                    cb(true, out, {});
                    return;
                }

                // No open position — return a flat (zero) position rather than error.
                QJsonObject out;
                out["symbol"] = symbol;
                out["quantity"] = 0.0;
                out["avg_price"] = 0.0;
                out["pnl"] = 0.0;
                cb(true, out, {});
            });
        };
    }

    // ── Phase 3 §6: Smart Order ───────────────────────────────────
    auto* smart_def = const_cast<NodeTypeDef*>(registry.find("trading.smart_order"));
    if (smart_def) {
        smart_def->execute = [](const QJsonObject& params, const QVector<QJsonValue>&,
                                std::function<void(bool, QJsonValue, QString)> cb) {
            QString account_id_param = params.value("account_id").toString();
            QString broker = params.value("broker").toString("fyers");
            QString symbol = params.value("symbol").toString();
            QString exchange = params.value("exchange").toString(wf_gate::default_exchange());
            double position_size = params.value("position_size").toDouble(0);
            QString order_type_str = params.value("order_type").toString("market");
            double price = params.value("price").toDouble(0);
            QString product = params.value("product").toString("intraday");
            if (symbol.isEmpty()) {
                cb(false, {}, "Symbol is required");
                return;
            }

            // A non-zero target opens / adjusts a position: "workflow:<id>" (approval rule —
            // queued on a Semi-Auto account). A flatten (target 0, no quantity) is risk-reducing:
            // "workflow_exit:<id>" — UnifiedTrading places it without approval as the engine's
            // own close path (it sizes the order from the live position), like Close Position.
            const QString order_source =
                position_size != 0.0 ? bridge_order_source(params) : bridge_exit_order_source(params);
            (void)QtConcurrent::run(&order_thread_pool(), [cb, account_id_param, broker, symbol, exchange,
                                                           position_size, order_type_str, price, product,
                                                           order_source]() {
                QString account_id = resolve_account_id(account_id_param, broker);
                if (account_id.isEmpty()) {
                    cb(false, {}, QString("No account configured for broker: %1").arg(broker));
                    return;
                }

                SmartOrder so;
                so.symbol = symbol;
                so.exchange = exchange;
                so.position_size = position_size;
                so.action = position_size >= 0 ? OrderSide::Buy : OrderSide::Sell;
                so.order_type = (order_type_str == "limit") ? OrderType::Limit : OrderType::Market;
                so.price = price;
                so.product_type = parse_product(product);
                so.source = order_source;

                auto resp = UnifiedTrading::instance().place_smart_order(account_id, so);
                if (!resp.success || !resp.data.has_value()) {
                    cb(false, {}, resp.error.isEmpty() ? "Smart order failed" : resp.error);
                    return;
                }

                const SmartOrderResult& r = resp.data.value();
                QJsonObject out;
                out["symbol"] = symbol;
                out["exchange"] = exchange;
                out["order_id"] = r.order_id;
                out["action_taken"] = r.action_taken;
                out["executed_action"] = QString(order_side_str(r.executed_action));
                out["executed_quantity"] = r.executed_quantity;
                out["message"] = r.message;
                out["broker"] = broker;
                cb(true, out, {});
            });
        };
    }

    // ── Phase 3 §6: Cancel All Orders ─────────────────────────────
    auto* cancel_all_def = const_cast<NodeTypeDef*>(registry.find("trading.cancel_all"));
    if (cancel_all_def) {
        cancel_all_def->execute = [](const QJsonObject& params, const QVector<QJsonValue>&,
                                     std::function<void(bool, QJsonValue, QString)> cb) {
            QString account_id_param = params.value("account_id").toString();
            QString broker = params.value("broker").toString("fyers");

            (void)QtConcurrent::run(&order_thread_pool(), [cb, account_id_param, broker]() {
                QString account_id = resolve_account_id(account_id_param, broker);
                if (account_id.isEmpty()) {
                    cb(false, {}, QString("No account configured for broker: %1").arg(broker));
                    return;
                }

                auto resp = UnifiedTrading::instance().cancel_all_orders(account_id);
                if (!resp.success || !resp.data.has_value()) {
                    cb(false, {}, resp.error.isEmpty() ? "Cancel all failed" : resp.error);
                    return;
                }

                const CancelAllResult& r = resp.data.value();
                QJsonObject out;
                out["canceled_count"] = r.canceled_order_ids.size();
                out["failed_count"] = r.failed.size();
                out["total_attempted"] = r.total_attempted;
                QJsonArray ids;
                for (const auto& id : r.canceled_order_ids)
                    ids.append(id);
                out["canceled_ids"] = ids;
                out["broker"] = broker;
                // An order that is still working at the broker is not "all cancelled".
                if (!r.failed.isEmpty()) {
                    out["failed"] = wfb_failures(r.failed, QStringLiteral("order_id"));
                    cb(false, out,
                       wfb_tr("%1 of %2 orders were not cancelled: %3")
                           .arg(QString::number(r.failed.size()), QString::number(r.total_attempted),
                                wfb_failures_text(r.failed)));
                    return;
                }
                cb(true, out, {});
            });
        };
    }

    // ── Phase 3 §6: Close All Positions ───────────────────────────
    auto* close_all_def = const_cast<NodeTypeDef*>(registry.find("trading.close_all"));
    if (close_all_def) {
        close_all_def->execute = [](const QJsonObject& params, const QVector<QJsonValue>&,
                                    std::function<void(bool, QJsonValue, QString)> cb) {
            QString account_id_param = params.value("account_id").toString();
            QString broker = params.value("broker").toString("fyers");

            (void)QtConcurrent::run(&order_thread_pool(), [cb, account_id_param, broker]() {
                QString account_id = resolve_account_id(account_id_param, broker);
                if (account_id.isEmpty()) {
                    cb(false, {}, QString("No account configured for broker: %1").arg(broker));
                    return;
                }

                auto resp = UnifiedTrading::instance().close_all_positions(account_id);
                if (!resp.success || !resp.data.has_value()) {
                    cb(false, {}, resp.error.isEmpty() ? "Close all failed" : resp.error);
                    return;
                }

                const CloseAllResult& r = resp.data.value();
                QJsonObject out;
                out["closed_count"] = r.closed_symbols.size();
                out["failed_count"] = r.failed.size();
                out["total_positions"] = r.total_positions;
                QJsonArray syms;
                for (const auto& s : r.closed_symbols)
                    syms.append(s);
                out["closed_symbols"] = syms;
                out["broker"] = broker;
                // A position that is still open is not "all closed".
                if (!r.failed.isEmpty()) {
                    out["failed"] = wfb_failures(r.failed, QStringLiteral("symbol"));
                    cb(false, out,
                       wfb_tr("%1 of %2 positions were not closed: %3")
                           .arg(QString::number(r.failed.size()), QString::number(r.total_positions),
                                wfb_failures_text(r.failed)));
                    return;
                }
                cb(true, out, {});
            });
        };
    }

    // ── Phase 3 §6: Trading Alert ─────────────────────────────────
    auto* alert_def = const_cast<NodeTypeDef*>(registry.find("trading.alert"));
    if (alert_def) {
        alert_def->execute = [](const QJsonObject& params, const QVector<QJsonValue>& inputs,
                                std::function<void(bool, QJsonValue, QString)> cb) {
            using namespace fincept::notifications;
            QString message = params.value("message").toString();
            QString channel = params.value("channel").toString("notification");
            if (message.isEmpty() && !inputs.isEmpty() && inputs[0].isObject())
                message = inputs[0].toObject().value("message").toString();
            if (message.isEmpty()) {
                cb(false, {}, "Alert message is required");
                return;
            }

            const QJsonValue pass_through = inputs.isEmpty() ? QJsonValue{} : inputs[0];

            if (channel == "log") {
                LOG_INFO("TradingAlert", message);
                cb(true, pass_through, {});
                return;
            }

            NotificationRequest req;
            req.title = "Trading Alert";
            req.message = message;
            req.level = NotifLevel::Alert;
            req.trigger = NotifTrigger::WorkflowNode;
            NotificationService::instance().send(req);
            cb(true, pass_through, {});
        };
    }

    LOG_DEBUG("ServiceBridges", "Trading bridges wired (17 nodes)");
}

// ── Agent Bridge ───────────────────────────────────────────────────────

void wire_agent_bridges(NodeRegistry& /*registry*/) {
    // agent.run and agent.tool_picker have real executors from AgentNodes.cpp.
    // agent.single/agent.multi/agent.mediator are legacy stubs — leave their
    // executors to the fallback pass-through in wire_all_bridges if still null.
    LOG_DEBUG("ServiceBridges", "Agent bridges wired");
}

// ── Wire All ───────────────────────────────────────────────────────────

static void wire_utility_bridges(NodeRegistry& registry) {
    // ── HTTP Request — via HttpClient ──────────────────────────────
    auto* http_def = const_cast<NodeTypeDef*>(registry.find("utility.http_request"));
    if (http_def && !http_def->execute) {
        http_def->execute = [](const QJsonObject& params, const QVector<QJsonValue>& inputs,
                               std::function<void(bool, QJsonValue, QString)> cb) {
            QString url = params.value("url").toString();
            QString method = params.value("method").toString("GET");
            if (url.isEmpty()) {
                cb(false, {}, "URL is required");
                return;
            }

            // HttpClient only does GET/POST and has no header support: PUT and DELETE used to be
            // sent as GET and the Headers parameter was dropped. The API Call node already does
            // all of that (methods, headers, timeout) — route those requests through it.
            if (method == "PUT" || method == "DELETE" || !params.value("headers").toObject().isEmpty()) {
                const auto* api = NodeRegistry::instance().find("utility.api_call");
                if (api && api->execute) {
                    QJsonObject api_params = params;
                    api_params["auth_type"] = "none";
                    api->execute(api_params, inputs, cb);
                    return;
                }
            }

            // A user-entered URL can answer with megabytes: the large forms parse the body on
            // HttpClient's worker, never on the GUI thread. The answer is delivered to the run
            // that launched this node (its executor) and dropped once that run is gone. Every
            // result is what post() / get() gave: a non-JSON 2xx is still a failure carrying
            // the parse text, an HTTP error still "HTTP_<status>: <message>". Outside a run
            // (no executor) the client itself is the context, as before.
            const QObject* run_context = WorkflowExecutor::launching_executor();
            auto& http = HttpClient::instance();
            if (method == "POST") {
                QJsonObject body = params.value("body").toObject();
                if (body.isEmpty() && !inputs.isEmpty() && inputs[0].isObject())
                    body = inputs[0].toObject();
                // timeout 0: the client-wide transfer timeout, as post() has.
                http.post_large(url, body, 0, [cb, url](Result<QJsonDocument> result) {
                    if (result.is_err()) {
                        cb(false, {}, QString::fromStdString(result.error()));
                        return;
                    }
                    // No status_code: HttpClient's JSON callback does not carry it (a constant 200
                    // was reported here); any non-2xx reply already arrives as a failure.
                    QJsonObject out;
                    out["url"] = url;
                    out["data"] = result.value().isObject() ? QJsonValue(result.value().object())
                                                            : QJsonValue(result.value().array());
                    cb(true, out, {});
                }, run_context);
            } else {
                http.get_large(url, [cb, url](Result<QJsonDocument> result) {
                    if (result.is_err()) {
                        cb(false, {}, QString::fromStdString(result.error()));
                        return;
                    }
                    QJsonObject out;
                    out["url"] = url;
                    out["data"] = result.value().isObject() ? QJsonValue(result.value().object())
                                                            : QJsonValue(result.value().array());
                    cb(true, out, {});
                }, run_context);
            }
            LOG_DEBUG("UtilityBridge", QString("HTTP %1 %2").arg(method, log_url(QUrl(url))));
        };
    }

    // ── Code node — via PythonRunner ──────────────────────────────
    auto* code_def = const_cast<NodeTypeDef*>(registry.find("utility.code"));
    if (code_def && !code_def->execute) {
        code_def->execute = [](const QJsonObject& params, const QVector<QJsonValue>& inputs,
                               std::function<void(bool, QJsonValue, QString)> cb) {
            QString language = params.value("language").toString("python");
            QString code = params.value("code").toString();
            if (code.isEmpty()) {
                cb(false, {}, "Code is empty");
                return;
            }
            // The Language select offers JavaScript, but only a Python runtime is wired: the old
            // code ran JavaScript source through Python and reported a baffling SyntaxError.
            if (language.compare("python", Qt::CaseInsensitive) != 0) {
                cb(false, {}, QString("The Code node can only run Python — '%1' is not supported").arg(language));
                return;
            }

            // Inject the upstream input as `_input`. It travels base64-encoded: pasting the JSON
            // text into a single-quoted Python literal broke on any backslash, quote or newline
            // inside a string value (the \n escape became a raw newline -> invalid JSON), and a
            // scalar input arrived as [].
            if (!inputs.isEmpty() && !inputs[0].isNull() && !inputs[0].isUndefined()) {
                const QByteArray encoded =
                    QJsonDocument(QJsonArray{inputs[0]}).toJson(QJsonDocument::Compact).toBase64();
                code = QString("import json, base64\n_input = json.loads(base64.b64decode('%1').decode('utf-8'))[0]\n")
                           .arg(QString::fromLatin1(encoded)) +
                       code;
            }

            // Append a JSON output wrapper if user doesn't print JSON themselves
            if (!code.contains("json.dumps") && !code.contains("print(")) {
                code += "\nimport json as _json\ntry:\n    print(_json.dumps({'result': result}))\nexcept NameError:\n "
                        "   print(_json.dumps({'executed': True}))\n";
            }

            PythonRunner::instance().run_code(code, [cb](const PythonResult& res) {
                if (!res.success) {
                    cb(false, {}, res.error.isEmpty() ? "Code execution failed" : res.error);
                    return;
                }
                QString json_str = extract_json(res.output).trimmed();
                if (!json_str.isEmpty()) {
                    auto doc = QJsonDocument::fromJson(json_str.toUtf8());
                    if (!doc.isNull()) {
                        cb(true, doc.isObject() ? QJsonValue(doc.object()) : QJsonValue(doc.array()), {});
                        return;
                    }
                }
                // Return raw output as text
                QJsonObject out;
                out["output"] = res.output;
                cb(true, out, {});
            });
        };
    }

    // ── Analytics nodes already have executors from AnalyticsNodes.cpp — skip

    // ── File operations — via Qt file I/O ─────────────────────────
    auto* file_def = const_cast<NodeTypeDef*>(registry.find("file.operations"));
    if (file_def && !file_def->execute) {
        file_def->execute = [](const QJsonObject& params, const QVector<QJsonValue>& inputs,
                               std::function<void(bool, QJsonValue, QString)> cb) {
            QString operation = params.value("operation").toString("read");
            QString path = params.value("path").toString();
            if (path.isEmpty()) {
                cb(false, {}, "File path is required");
                return;
            }

            if (operation == "read") {
                QFile file(path);
                if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
                    cb(false, {}, QString("Cannot open file: %1").arg(file.errorString()));
                    return;
                }
                QJsonObject out;
                out["path"] = path;
                out["content"] = QString::fromUtf8(file.readAll());
                out["size"] = file.size();
                cb(true, out, {});
            } else if (operation == "write" || operation == "append") {
                // Without data there is nothing to write, and opening the file would empty it.
                if (inputs.isEmpty() || inputs[0].isUndefined()) {
                    cb(false, {}, QCoreApplication::translate("ServiceBridges", "No input data to write"));
                    return;
                }
                QDir().mkpath(QFileInfo(path).absolutePath()); // "output/x.csv" used to fail when output/ was missing
                QFile file(path);
                auto mode = QIODevice::WriteOnly | QIODevice::Text;
                if (operation == "append")
                    mode |= QIODevice::Append;
                if (!file.open(mode)) {
                    cb(false, {}, QString("Cannot open file for writing: %1").arg(file.errorString()));
                    return;
                }
                const QByteArray bytes_out = bridge_file_text(inputs[0], QJsonDocument::Indented).toUtf8();
                if (QString error; !bridge_write_all(file, bytes_out, &error)) {
                    cb(false, {}, error);
                    return;
                }
                QJsonObject out;
                out["path"] = path;
                out["operation"] = operation;
                out["bytes_written"] = bytes_out.size();
                cb(true, out, {});
            } else if (operation == "delete") {
                bool ok = QFile::remove(path);
                QJsonObject out;
                out["path"] = path;
                out["deleted"] = ok;
                cb(ok, out, ok ? QString{} : "Failed to delete file");
            } else if (operation == "exists") {
                QJsonObject out;
                out["path"] = path;
                out["exists"] = QFile::exists(path);
                cb(true, out, {});
            } else {
                cb(false, {}, "Unknown file operation: " + operation);
            }
        };
    }

    // ── File convert — export data as JSON/CSV ────────────────────
    auto* convert_def = const_cast<NodeTypeDef*>(registry.find("file.convert"));
    if (convert_def && !convert_def->execute) {
        convert_def->execute = [](const QJsonObject& params, const QVector<QJsonValue>& inputs,
                                  std::function<void(bool, QJsonValue, QString)> cb) {
            QString format = params.value("format").toString("json");
            QString path = params.value("path").toString();
            if (path.isEmpty()) {
                cb(false, {}, "Output path is required");
                return;
            }
            if (inputs.isEmpty()) {
                cb(false, {}, "No input data to convert");
                return;
            }

            // Only JSON and CSV are produced here. xlsx / xml / pdf used to fall into a branch that
            // wrote compact JSON under the requested name — a "report.pdf" that no PDF reader
            // can open, reported as a success.
            if (format != "json" && format != "csv") {
                cb(false, {},
                   QString("Convert to File cannot write '%1' — use the Spreadsheet node for xlsx, the PDF Report "
                           "node for pdf, or the XML node for xml")
                       .arg(format));
                return;
            }

            // Anything the format cannot hold is refused before the file is touched: a single
            // object gave an empty CSV and a number an empty JSON list, both reported as success.
            QByteArray bytes_out;
            if (format == "json") {
                if (!inputs[0].isObject() && !inputs[0].isArray()) {
                    cb(false, {},
                       QCoreApplication::translate("ServiceBridges", "The input is neither a table nor an object. Use "
                                                                     "File Operations to write plain text."));
                    return;
                }
                bytes_out = bridge_file_text(inputs[0], QJsonDocument::Indented).toUtf8();
            } else {
                const QJsonArray rows = inputs[0].isObject() ? QJsonArray{inputs[0]} : inputs[0].toArray();
                if (!inputs[0].isObject() &&
                    (!inputs[0].isArray() || (!rows.isEmpty() && bridge_row_headers(rows).isEmpty()))) {
                    cb(false, {},
                       QCoreApplication::translate(
                           "ServiceBridges", "A CSV file needs rows with named columns, and the input has none."));
                    return;
                }
                bytes_out = bridge_csv_from_rows(rows).toUtf8();
            }

            QDir().mkpath(QFileInfo(path).absolutePath());
            QFile file(path);
            if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
                cb(false, {}, QString("Cannot open: %1").arg(file.errorString()));
                return;
            }
            if (QString error; !bridge_write_all(file, bytes_out, &error)) {
                cb(false, {}, error);
                return;
            }

            QJsonObject out;
            out["path"] = path;
            out["format"] = format;
            out["size"] = QFileInfo(path).size();
            cb(true, out, {});
        };
    }

    // ── File binary — read/write raw bytes ────────────────────────
    auto* binary_def = const_cast<NodeTypeDef*>(registry.find("file.binary"));
    if (binary_def && !binary_def->execute) {
        binary_def->execute = [](const QJsonObject& params, const QVector<QJsonValue>& inputs,
                                 std::function<void(bool, QJsonValue, QString)> cb) {
            QString op = params.value("operation").toString("read");
            QString path = params.value("path").toString();
            if (path.isEmpty()) {
                cb(false, {}, "File path is required");
                return;
            }

            if (op == "read") {
                QFile file(path);
                if (!file.open(QIODevice::ReadOnly)) {
                    cb(false, {}, "Cannot open file: " + file.errorString());
                    return;
                }
                QByteArray data = file.readAll();
                QJsonObject out;
                out["path"] = path;
                out["size"] = data.size();
                out["base64"] = QString::fromLatin1(data.toBase64());
                cb(true, out, {});
            } else {
                // write: decode base64 from input and write to path
                QByteArray bytes;
                if (!inputs.isEmpty()) {
                    if (inputs[0].isObject()) {
                        QString b64 = inputs[0].toObject().value("base64").toString();
                        if (!b64.isEmpty())
                            bytes = QByteArray::fromBase64(b64.toLatin1());
                        else
                            bytes = QJsonDocument(inputs[0].toObject()).toJson(QJsonDocument::Compact);
                    } else if (inputs[0].isString()) {
                        bytes = QByteArray::fromBase64(inputs[0].toString().toLatin1());
                    }
                }
                if (bytes.isEmpty()) {
                    cb(false, {}, "No binary data to write (pass {\"base64\": \"...\"} or base64 string as input)");
                    return;
                }

                QFileInfo fi(path);
                QDir().mkpath(fi.absolutePath());
                QFile file(path);
                if (!file.open(QIODevice::WriteOnly)) {
                    cb(false, {}, "Cannot open file for writing: " + file.errorString());
                    return;
                }
                if (QString error; !bridge_write_all(file, bytes, &error)) {
                    cb(false, {}, error);
                    return;
                }

                QJsonObject out;
                out["path"] = path;
                out["operation"] = "write";
                out["bytes_written"] = bytes.size();
                cb(true, out, {});
            }
        };
    }

    // ── File compress — compress/decompress ─────────────────────────
    auto* compress_def = const_cast<NodeTypeDef*>(registry.find("file.compress"));
    if (compress_def && !compress_def->execute) {
        compress_def->execute = [](const QJsonObject& params, const QVector<QJsonValue>&,
                                   std::function<void(bool, QJsonValue, QString)> cb) {
            QString op = params.value("operation").toString("compress");
            QString path = params.value("path").toString();
            if (path.isEmpty()) {
                cb(false, {}, "File path is required");
                return;
            }

            QFile file(path);
            if (!file.open(QIODevice::ReadOnly)) {
                cb(false, {}, "Cannot open file: " + file.errorString());
                return;
            }
            QByteArray data = file.readAll();
            file.close();

            if (op == "decompress") {
                QByteArray decompressed = qUncompress(data);
                if (decompressed.isEmpty()) {
                    cb(false, {}, "Decompression failed — file may not be qCompress format");
                    return;
                }
                QString out_path = path.endsWith(".qz") ? path.chopped(3) : path + ".decompressed";
                QFile out_file(out_path);
                if (!out_file.open(QIODevice::WriteOnly)) {
                    cb(false, {}, "Cannot write decompressed file: " + out_file.errorString());
                    return;
                }
                if (QString error; !bridge_write_all(out_file, decompressed, &error)) {
                    cb(false, {}, error);
                    return;
                }

                QJsonObject out;
                out["input_path"] = path;
                out["output_path"] = out_path;
                out["compressed_size"] = data.size();
                out["original_size"] = decompressed.size();
                out["operation"] = "decompress";
                out["format_note"] = "Qt qCompress container (.qz) — not a .zip / .gz / .tar.gz archive";
                cb(true, out, {});
            } else {
                QByteArray compressed = qCompress(data);
                QString out_path = path + ".qz";
                QFile out_file(out_path);
                if (!out_file.open(QIODevice::WriteOnly)) {
                    cb(false, {}, "Cannot write compressed file: " + out_file.errorString());
                    return;
                }
                if (QString error; !bridge_write_all(out_file, compressed, &error)) {
                    cb(false, {}, error);
                    return;
                }

                QJsonObject out;
                out["input_path"] = path;
                out["output_path"] = out_path;
                out["original_size"] = data.size();
                out["compressed_size"] = compressed.size();
                out["ratio"] = data.size() > 0 ? static_cast<double>(compressed.size()) / data.size() : 0.0;
                out["operation"] = "compress";
                // The Format select offers zip / gzip / tar.gz, but the file written is Qt's own
                // qCompress container: other tools cannot open it. Say so.
                out["format_note"] = "Qt qCompress container (.qz) — not a .zip / .gz / .tar.gz archive";
                cb(true, out, {});
            }
        };
    }

    // ── HTML Extract — regex-based extraction ─────────────────────
    auto* html_def = const_cast<NodeTypeDef*>(registry.find("format.html_extract"));
    if (html_def && !html_def->execute) {
        html_def->execute = [](const QJsonObject& params, const QVector<QJsonValue>& inputs,
                               std::function<void(bool, QJsonValue, QString)> cb) {
            if (inputs.isEmpty()) {
                cb(false, {}, "No HTML input");
                return;
            }
            QString html;
            if (inputs[0].isString())
                html = inputs[0].toString();
            else if (inputs[0].isObject())
                html = inputs[0].toObject().value("content").toString(inputs[0].toObject().value("data").toString());
            if (html.isEmpty()) {
                cb(false, {}, "No HTML content found in input");
                return;
            }

            QString selector = params.value("selector").toString();
            const QString attr = params.value("attribute").toString("text").trimmed();

            // The element the selector targets is its LAST compound ("div.price > span" ->
            // span), with its tag, .class and #id filters. The old code kept only the tag
            // name before the first '.' / '#' ("div.price > span" returned every <div>) and
            // ignored Attribute. Ancestor parts of a selector are not checked.
            QString compound;
            {
                static const QRegularExpression comb_re(QStringLiteral(R"([\s>+~]+)"));
                const QStringList parts = selector.trimmed().split(comb_re, Qt::SkipEmptyParts);
                compound = parts.isEmpty() ? QString() : parts.last();
            }
            QString tag;
            QString id;
            QStringList classes;
            static const QRegularExpression tok_re(QStringLiteral(R"(([.#]?)([A-Za-z0-9_-]+))"));
            for (auto tit = tok_re.globalMatch(compound); tit.hasNext();) {
                const auto t = tit.next();
                if (t.captured(1) == QLatin1String("."))
                    classes << t.captured(2);
                else if (t.captured(1) == QLatin1String("#"))
                    id = t.captured(2);
                else if (tag.isEmpty())
                    tag = t.captured(2);
            }
            if (tag.isEmpty() && classes.isEmpty() && id.isEmpty()) {
                cb(false, {}, "Set a selector: a tag (span), .class, #id or tag.class");
                return;
            }

            auto attr_value = [](const QString& attrs, const QString& name) -> std::optional<QString> {
                const QRegularExpression a_re(
                    QString(R"re((?:^|\s)%1\s*=\s*(?:"([^"]*)"|'([^']*)'|([^\s"'>]+)))re").arg(QRegularExpression::escape(name)),
                    QRegularExpression::CaseInsensitiveOption);
                const auto m = a_re.match(attrs);
                if (!m.hasMatch())
                    return std::nullopt;
                for (int g = 1; g <= 3; ++g) {
                    if (m.capturedStart(g) >= 0)
                        return m.captured(g);
                }
                return QString();
            };
            auto passes_filters = [&](const QString& attrs) {
                if (!id.isEmpty() && attr_value(attrs, QStringLiteral("id")).value_or(QString()) != id)
                    return false;
                if (!classes.isEmpty()) {
                    static const QRegularExpression ws_re(QStringLiteral("\\s+"));
                    const QStringList have =
                        attr_value(attrs, QStringLiteral("class")).value_or(QString()).split(ws_re, Qt::SkipEmptyParts);
                    for (const QString& c : classes) {
                        if (!have.contains(c))
                            return false;
                    }
                }
                return true;
            };

            // "text" = inner text, "html" = inner HTML, anything else = that attribute's value.
            const bool want_attr =
                !attr.isEmpty() && attr.compare("text", Qt::CaseInsensitive) != 0 && attr.compare("html", Qt::CaseInsensitive) != 0;
            const QString tag_pat = tag.isEmpty() ? QStringLiteral("[A-Za-z][A-Za-z0-9-]*") : QRegularExpression::escape(tag);
            const QRegularExpression open_re(QString("<(%1)(\\s[^>]*)?/?>").arg(tag_pat),
                                             QRegularExpression::CaseInsensitiveOption);
            static const QRegularExpression strip_tags_re(QStringLiteral("<[^>]*>"));
            QJsonArray results;
            for (auto it = open_re.globalMatch(html); it.hasNext();) {
                const auto m = it.next();
                const QString attrs = m.captured(2);
                if (!passes_filters(attrs))
                    continue;
                if (want_attr) {
                    if (const auto v = attr_value(attrs, attr))
                        results.append(*v);
                    continue;
                }
                // Content up to the first closing tag of the same name (same-name nesting is
                // not balanced — this is a regex reader, not a DOM).
                const qsizetype content_start = m.capturedEnd(0);
                const QRegularExpression close_re(QString("</%1\\s*>").arg(QRegularExpression::escape(m.captured(1))),
                                                  QRegularExpression::CaseInsensitiveOption);
                const auto cm = close_re.match(html, content_start);
                if (!cm.hasMatch())
                    continue;
                QString inner = html.mid(content_start, cm.capturedStart(0) - content_start);
                if (attr.compare("html", Qt::CaseInsensitive) != 0)
                    inner = inner.remove(strip_tags_re).simplified();
                results.append(inner.trimmed());
            }

            QJsonObject out;
            out["selector"] = selector;
            out["matches"] = results;
            out["count"] = results.size();
            cb(true, out, {});
        };
    }

    // ── RSS Read — fetch and parse RSS/Atom XML ───────────────────
    auto* rss_def = const_cast<NodeTypeDef*>(registry.find("utility.rss_read"));
    if (rss_def && !rss_def->execute) {
        rss_def->execute = [](const QJsonObject& params, const QVector<QJsonValue>&,
                              std::function<void(bool, QJsonValue, QString)> cb) {
            QString url = params.value("url").toString();
            int limit = static_cast<int>(params.value("limit").toDouble(20));
            if (url.isEmpty()) {
                cb(false, {}, "RSS URL is required");
                return;
            }

            static QNetworkAccessManager* rss_nam = nullptr;
            if (!rss_nam)
                rss_nam = new QNetworkAccessManager;

            QNetworkRequest request{QUrl{url}};
            request.setRawHeader("Accept", "application/rss+xml, application/atom+xml, application/xml, text/xml");
            request.setTransferTimeout(15000);
            QNetworkReply* reply = rss_nam->get(request);

            QObject::connect(reply, &QNetworkReply::finished, [reply, cb, url, limit]() {
                reply->deleteLater();
                if (reply->error() != QNetworkReply::NoError) {
                    cb(false, {}, QString("RSS fetch failed: %1").arg(reply->errorString()));
                    return;
                }

                QByteArray xml_data = reply->readAll();
                QXmlStreamReader xml(xml_data);
                QJsonArray items;
                bool is_atom = false;
                // Titles, texts and authors may carry markup of their own (Atom's <author><name>):
                // read without its child elements such a field is a parse error, and that ended the
                // feed after its first entry.
                constexpr auto kWithChildren = QXmlStreamReader::IncludeChildElements;

                while (!xml.atEnd() && !xml.hasError()) {
                    xml.readNext();
                    if (xml.isStartElement()) {
                        if (xml.name() == u"feed")
                            is_atom = true;

                        bool is_item = is_atom ? (xml.name() == u"entry") : (xml.name() == u"item");
                        if (is_item) {
                            QJsonObject item;
                            // Stop at end-of-input / a parse error as well: on a truncated or malformed
                            // feed the end tag never arrives and this loop used to spin forever —
                            // on the UI thread.
                            while (!(xml.isEndElement() && (xml.name() == u"item" || xml.name() == u"entry")) &&
                                   !xml.atEnd() && !xml.hasError()) {
                                xml.readNext();
                                if (xml.isStartElement()) {
                                    QString tag = xml.name().toString();
                                    if (tag == "title") {
                                        item["title"] = xml.readElementText(kWithChildren).trimmed();
                                    } else if (tag == "link") {
                                        if (is_atom) {
                                            item["link"] = xml.attributes().value("href").toString();
                                            xml.skipCurrentElement();
                                        } else {
                                            item["link"] = xml.readElementText(kWithChildren).trimmed();
                                        }
                                    } else if (tag == "description" || tag == "summary" || tag == "content") {
                                        item["description"] = xml.readElementText(kWithChildren);
                                    } else if (tag == "pubDate" || tag == "published" || tag == "updated") {
                                        item["pubDate"] = xml.readElementText(kWithChildren);
                                    } else if (tag == "author" || tag == "creator") {
                                        item["author"] = xml.readElementText(kWithChildren).simplified();
                                    } else if (tag == "category") {
                                        QString cat = xml.attributes().value("term").toString();
                                        if (cat.isEmpty())
                                            cat = xml.readElementText(kWithChildren);
                                        else
                                            xml.skipCurrentElement();
                                        if (!cat.isEmpty())
                                            item["category"] = cat;
                                    } else {
                                        xml.skipCurrentElement();
                                    }
                                }
                            }
                            if (!item.isEmpty()) {
                                items.append(item);
                                if (items.size() >= limit)
                                    break;
                            }
                        }
                    }
                }

                if (xml.hasError() && items.isEmpty()) {
                    cb(false, {}, QString("XML parse error: %1").arg(xml.errorString()));
                    return;
                }

                QJsonObject out;
                out["url"] = url;
                out["format"] = is_atom ? "atom" : "rss";
                out["count"] = items.size();
                out["items"] = items;
                cb(true, out, {});
            });
        };
    }

    // ── Crypto/Hash — QCryptographicHash ──────────────────────────
    auto* crypto_def = const_cast<NodeTypeDef*>(registry.find("utility.crypto"));
    if (crypto_def && !crypto_def->execute) {
        crypto_def->execute = [](const QJsonObject& params, const QVector<QJsonValue>& inputs,
                                 std::function<void(bool, QJsonValue, QString)> cb) {
            QString op = params.value("operation").toString("sha256");
            const QString input_str =
                inputs.isEmpty() ? QString() : bridge_file_text(inputs[0], QJsonDocument::Compact);

            QCryptographicHash::Algorithm algo = QCryptographicHash::Sha256;
            if (op == "md5")
                algo = QCryptographicHash::Md5;
            else if (op == "sha1")
                algo = QCryptographicHash::Sha1;
            else if (op == "sha512")
                algo = QCryptographicHash::Sha512;

            QByteArray hash = QCryptographicHash::hash(input_str.toUtf8(), algo);

            QJsonObject out;
            out["algorithm"] = op;
            out["hash"] = QString::fromLatin1(hash.toHex());
            out["input_length"] = input_str.length();
            cb(true, out, {});
        };
    }

    // ── Database — SQLite via Qt SQL ──────────────────────────────
    auto* db_def = const_cast<NodeTypeDef*>(registry.find("utility.database"));
    if (db_def && !db_def->execute) {
        db_def->execute = [](const QJsonObject& params, const QVector<QJsonValue>& inputs,
                             std::function<void(bool, QJsonValue, QString)> cb) {
            QString op = params.value("operation").toString("select");
            QString query = params.value("query").toString();
            QString db_source = params.value("database").toString("local");
            if (query.isEmpty()) {
                cb(false, {}, "SQL query is required");
                return;
            }

            // The policy, the private per-run connection and the masking live in
            // WorkflowDbQuery.h: the application's database is read-only for workflows
            // (SQL console guard + SQLITE_OPEN_READONLY + query_only, secrets masked);
            // "select" is read-only on any file; nothing reuses the app's connections.
            const QString app_db_path = fincept::Database::instance().path();
            QString db_path;
            db_node::Source source = db_node::Source::AppDatabase;
            if (db_source == "custom") {
                // The node's Database File first, else an upstream {"database_path"}. (The SQL
                // text used to be tried as a file path as a last resort.)
                db_path = params.value("database_path").toString().trimmed();
                if (db_path.isEmpty() && !inputs.isEmpty() && inputs[0].isObject())
                    db_path = inputs[0].toObject().value("database_path").toString();
                if (db_path.isEmpty() || !QFile::exists(db_path)) {
                    cb(false, {},
                       db_path.isEmpty() ? QString("Choose the Database File for a custom database")
                                         : QString("Database file not found: %1").arg(db_path));
                    return;
                }
                // Pointing "custom" at fincept.db itself gets the application-database rules.
                if (!db_node::same_file(db_path, app_db_path))
                    source = db_node::Source::CustomFile;
            } else {
                if (app_db_path.isEmpty()) {
                    cb(false, {}, "No database connection available");
                    return;
                }
                db_path = app_db_path;
            }

            // Off the GUI thread; the connection is created, used and removed on the
            // worker. The executor accepts the callback from any thread.
            (void)QtConcurrent::run([cb, op, query, db_path, source]() {
                const db_node::Outcome r = db_node::run(db_path, source, op, query);
                if (!r.log_detail.isEmpty())
                    LOG_WARN("WorkflowDbNode", QString("%1 — %2").arg(r.error, r.log_detail));
                cb(r.ok, r.ok ? QJsonValue(r.output) : QJsonValue(), r.error);
            });
        };
    }

    // ── API Call — via QNetworkAccessManager with auth, headers, timeout, retry
    auto* api_def = const_cast<NodeTypeDef*>(registry.find("utility.api_call"));
    if (api_def && !api_def->execute) {
        struct ApiCallState {
            QNetworkRequest request;
            QByteArray body_bytes;
            QString method;
            QString url;
            int retries_left;
            int retries_made = 0;
            std::function<void(bool, QJsonValue, QString)> cb;
        };

        static std::function<void(std::shared_ptr<ApiCallState>)> execute_request;
        execute_request = [](std::shared_ptr<ApiCallState> state) {
            static QNetworkAccessManager* api_nam = nullptr;
            if (!api_nam)
                api_nam = new QNetworkAccessManager;

            QNetworkReply* reply = nullptr;
            if (state->method == "POST")
                reply = api_nam->post(state->request, state->body_bytes);
            else if (state->method == "PUT")
                reply = api_nam->put(state->request, state->body_bytes);
            else if (state->method == "PATCH")
                reply = api_nam->sendCustomRequest(state->request, "PATCH", state->body_bytes);
            else if (state->method == "DELETE")
                reply = api_nam->deleteResource(state->request);
            else
                reply = api_nam->get(state->request);

            QObject::connect(reply, &QNetworkReply::finished, [reply, state]() {
                reply->deleteLater();
                int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();

                if (reply->error() != QNetworkReply::NoError) {
                    if (state->retries_left > 0) {
                        state->retries_left--;
                        state->retries_made++;
                        // 1 s, 2 s, 3 s ... up to 10 s. Counted from the retries left, the wait went
                        // negative with more than three of them.
                        QTimer::singleShot(1000 * std::min(state->retries_made, 10),
                                           [state]() { execute_request(state); });
                        return;
                    }
                    state->cb(
                        false, {},
                        QString("HTTP %1 failed (%2): %3").arg(state->method).arg(status).arg(reply->errorString()));
                    return;
                }

                QByteArray data = reply->readAll();

                // Include response headers
                QJsonObject resp_headers;
                for (const auto& pair : reply->rawHeaderPairs())
                    resp_headers[QString::fromUtf8(pair.first)] = QString::fromUtf8(pair.second);

                // The body of a user-entered URL can be megabytes: it is parsed (and the
                // output built — the same output) on a worker, never on the GUI thread. The
                // executor accepts the callback from any thread, and drops it once the run
                // is gone. This is also the HTTP Request node's PUT / DELETE / headers path.
                (void)QtConcurrent::run([state, data = std::move(data), status, resp_headers]() {
                    QJsonDocument doc = QJsonDocument::fromJson(data);

                    QJsonObject out;
                    out["url"] = state->url;
                    out["method"] = state->method;
                    out["status_code"] = status;
                    if (!doc.isNull())
                        out["data"] = doc.isObject() ? QJsonValue(doc.object()) : QJsonValue(doc.array());
                    else
                        out["data"] = QString::fromUtf8(data);
                    out["headers"] = resp_headers;

                    state->cb(true, out, {});
                });
            });
        };

        api_def->execute = [](const QJsonObject& params, const QVector<QJsonValue>& inputs,
                              std::function<void(bool, QJsonValue, QString)> cb) {
            QString url = params.value("url").toString();
            QString method = params.value("method").toString("GET");
            if (url.isEmpty()) {
                cb(false, {}, "URL is required");
                return;
            }

            QString auth_type = params.value("auth_type").toString("none");
            QString auth_value = params.value("auth_value").toString();
            QJsonObject custom_headers = params.value("headers").toObject();
            QJsonObject body = params.value("body").toObject();
            int timeout_sec = static_cast<int>(params.value("timeout_sec").toDouble(30));
            int retry_count = static_cast<int>(params.value("retry_count").toDouble(0));

            if (body.isEmpty() && !inputs.isEmpty() && inputs[0].isObject())
                body = inputs[0].toObject();

            QNetworkRequest request{QUrl{url}};
            request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
            request.setTransferTimeout(timeout_sec * 1000);

            if (auth_type == "bearer" && !auth_value.isEmpty()) {
                request.setRawHeader("Authorization", QByteArray("Bearer ") + auth_value.toUtf8());
            } else if (auth_type == "api_key" && !auth_value.isEmpty()) {
                request.setRawHeader("X-API-Key", auth_value.toUtf8());
            } else if (auth_type == "basic" && !auth_value.isEmpty()) {
                request.setRawHeader("Authorization", QByteArray("Basic ") + auth_value.toUtf8().toBase64());
            } else if (auth_type == "oauth2" && !auth_value.isEmpty()) {
                request.setRawHeader("Authorization", QByteArray("Bearer ") + auth_value.toUtf8());
            }

            for (auto it = custom_headers.begin(); it != custom_headers.end(); ++it)
                request.setRawHeader(it.key().toUtf8(), it.value().toString().toUtf8());

            auto state = std::make_shared<ApiCallState>();
            state->request = request;
            state->body_bytes = QJsonDocument(body).toJson(QJsonDocument::Compact);
            state->method = method;
            state->url = url;
            state->retries_left = retry_count;
            state->cb = cb;

            execute_request(state);
        };
    }

    // ── PDF Generate — via QPrinter/QPainter ─────────────────────
    auto* pdf_def = const_cast<NodeTypeDef*>(registry.find("file.pdf_generate"));
    if (pdf_def && !pdf_def->execute) {
        pdf_def->execute = [](const QJsonObject& params, const QVector<QJsonValue>& inputs,
                              std::function<void(bool, QJsonValue, QString)> cb) {
            QString title = params.value("title").toString("Report");
            QString tmpl = params.value("template").toString("default");
            QString path = params.value("path").toString("output/report.pdf");
            if (path.isEmpty()) {
                cb(false, {}, "Output path is required");
                return;
            }

            QFileInfo fi(path);
            QDir().mkpath(fi.absolutePath());

            QPrinter printer(QPrinter::HighResolution);
            printer.setOutputFormat(QPrinter::PdfFormat);
            printer.setOutputFileName(path);
            printer.setPageSize(QPageSize(QPageSize::A4));

            QPainter painter;
            if (!painter.begin(&printer)) {
                cb(false, {}, "Cannot open PDF file for writing");
                return;
            }

            int dpi = printer.resolution();
            int page_w = printer.pageLayout().paintRectPixels(dpi).width();
            int margin = dpi / 2; // 0.5 inch margin
            int y = margin;

            // The PDF is a printed document, not terminal UI: white paper, dark
            // ink and its own document fonts and point sizes, whatever the theme.

            // Title
            QFont title_font("Segoe UI", 18, QFont::Bold);
            if (tmpl == "financial")
                title_font = QFont("Georgia", 20, QFont::Bold);
            else if (tmpl == "research")
                title_font = QFont("Palatino", 18, QFont::Bold);
            painter.setFont(title_font);
            painter.drawText(margin, y + painter.fontMetrics().ascent(), title);
            y += painter.fontMetrics().height() + dpi / 4;

            // Subtitle line
            QFont sub_font("Segoe UI", 9);
            painter.setFont(sub_font);
            painter.setPen(QColor(100, 100, 100));
            painter.drawText(margin, y + painter.fontMetrics().ascent(),
                             QString("Generated: %1").arg(QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm")));
            y += painter.fontMetrics().height() + dpi / 6;
            painter.setPen(Qt::black);

            // Separator line
            painter.drawLine(margin, y, page_w - margin, y);
            y += dpi / 4;

            // Body: render input data as a table
            QFont body_font("Consolas", 9);
            painter.setFont(body_font);
            int line_h = painter.fontMetrics().height();
            int page_h = printer.pageLayout().paintRectPixels(dpi).height();

            auto new_page = [&]() {
                printer.newPage();
                y = margin;
            };

            if (!inputs.isEmpty() && inputs[0].isArray()) {
                QJsonArray arr = inputs[0].toArray();
                const QStringList headers = bridge_row_headers(arr);
                if (!headers.isEmpty()) {
                    int col_w = (page_w - 2 * margin) / qMax(1, headers.size());

                    // Header row
                    QFont hdr_font("Segoe UI", 9, QFont::Bold);
                    painter.setFont(hdr_font);
                    for (int c = 0; c < headers.size(); ++c)
                        painter.drawText(margin + c * col_w, y, col_w, line_h, Qt::AlignLeft, headers[c]);
                    y += line_h;
                    painter.drawLine(margin, y, page_w - margin, y);
                    y += 4;

                    // Data rows
                    painter.setFont(body_font);
                    for (const QJsonValue& row_val : arr) {
                        if (y + line_h > page_h - margin)
                            new_page();
                        QJsonObject row = row_val.toObject();
                        for (int c = 0; c < headers.size(); ++c)
                            painter.drawText(margin + c * col_w, y, col_w - 8, line_h, Qt::AlignLeft,
                                             bridge_pdf_text(row.value(headers[c])));
                        y += line_h;
                    }
                }
            } else if (!inputs.isEmpty() && inputs[0].isObject()) {
                // Key-value pairs
                QJsonObject obj = inputs[0].toObject();
                for (auto it = obj.begin(); it != obj.end(); ++it) {
                    if (y + line_h > page_h - margin)
                        new_page();
                    painter.drawText(margin, y, it.key() + ": " + bridge_pdf_text(it.value()));
                    y += line_h;
                }
            } else if (!inputs.isEmpty() && inputs[0].isString()) {
                // Plain text
                QStringList lines = inputs[0].toString().split('\n');
                for (const QString& line : lines) {
                    if (y + line_h > page_h - margin)
                        new_page();
                    painter.drawText(margin, y + painter.fontMetrics().ascent(), line);
                    y += line_h;
                }
            }

            const bool written = painter.end();
            const qint64 pdf_size = QFileInfo(path).size();
            if (!written || pdf_size <= 0) {
                cb(false, {}, QCoreApplication::translate("ServiceBridges", "The PDF file could not be written"));
                return;
            }

            QJsonObject out;
            out["path"] = path;
            out["title"] = title;
            out["template"] = tmpl;
            out["size"] = pdf_size;
            cb(true, out, {});
        };
    }

    // ── Image Chart — via PythonRunner + matplotlib ──────────────
    auto* chart_def = const_cast<NodeTypeDef*>(registry.find("file.image_chart"));
    if (chart_def && !chart_def->execute) {
        chart_def->execute = [](const QJsonObject& params, const QVector<QJsonValue>& inputs,
                                std::function<void(bool, QJsonValue, QString)> cb) {
            QString chart_type = params.value("chart_type").toString("line");
            static const QSet<QString> kChartTypes = {"line", "bar", "candlestick", "scatter", "pie", "heatmap"};
            if (!kChartTypes.contains(chart_type))
                chart_type = "line"; // it is spliced into the script text — only known names get through
            QString title = params.value("title").toString("");
            int width = static_cast<int>(params.value("width").toDouble(800));
            int height = static_cast<int>(params.value("height").toDouble(600));
            QString path = params.value("path").toString("output/chart.png");
            if (path.isEmpty()) {
                cb(false, {}, "Output path is required");
                return;
            }

            QJsonValue data = inputs.isEmpty() ? QJsonValue{} : inputs[0];
            QString data_json =
                QString::fromUtf8(data.isObject() ? QJsonDocument(data.toObject()).toJson(QJsonDocument::Compact)
                                                  : QJsonDocument(data.toArray()).toJson(QJsonDocument::Compact));

            // The chart is an exported PNG file with its own fixed colour scheme;
            // it is not drawn by the terminal and does not follow the theme.
            QString code = QString(R"PY(
import json, os, sys
try:
    import matplotlib
    matplotlib.use('Agg')
    import matplotlib.pyplot as plt
    import matplotlib.dates as mdates
except ImportError:
    print(json.dumps({"error": "matplotlib not installed"}))
    sys.exit(0)

import base64 as _b64
# Text values arrive base64-encoded: quoting them into the script broke on quotes and backslashes.
data = json.loads(_b64.b64decode('%1').decode('utf-8'))
chart_type = '%2'
title = _b64.b64decode('%3').decode('utf-8')
width = %4
height = %5
path = _b64.b64decode('%6').decode('utf-8')

os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)

def num(v):
    # A missing value is a gap in the chart, not a zero.
    return v if isinstance(v, (int, float)) and not isinstance(v, bool) else float('nan')

fig, ax = plt.subplots(figsize=(width/100, height/100), dpi=100)
fig.patch.set_facecolor('#1a1a2e')
ax.set_facecolor('#16213e')
ax.tick_params(colors='#a0a0a0')
ax.spines['bottom'].set_color('#404060')
ax.spines['left'].set_color('#404060')
ax.spines['top'].set_visible(False)
ax.spines['right'].set_visible(False)

if isinstance(data, list) and len(data) > 0:
    if isinstance(data[0], dict):
        keys = list(data[0].keys())
        x_key = keys[0]
        y_keys = [k for k in keys[1:] if any(num(row.get(k)) == num(row.get(k)) for row in data)]
        x_vals = [row.get(x_key, i) for i, row in enumerate(data)]
        if not y_keys:
            y_keys = [x_key]
            x_vals = list(range(len(data)))

        if chart_type == 'bar':
            import numpy as np
            x_pos = np.arange(len(x_vals))
            bar_w = 0.8 / max(1, len(y_keys))
            for i, yk in enumerate(y_keys):
                vals = [num(row.get(yk)) for row in data]
                ax.bar(x_pos + i * bar_w, vals, bar_w, label=yk, alpha=0.85)
            ax.set_xticks(x_pos + bar_w * (len(y_keys)-1) / 2)
            ax.set_xticklabels([str(v)[:12] for v in x_vals], rotation=45, ha='right', fontsize=7)
        elif chart_type == 'scatter':
            if len(y_keys) >= 2:
                xs = [num(row.get(y_keys[0])) for row in data]
                ys = [num(row.get(y_keys[1])) for row in data]
                ax.scatter(xs, ys, alpha=0.7, c='#00d4aa', s=30)
                ax.set_xlabel(y_keys[0], color='#a0a0a0')
                ax.set_ylabel(y_keys[1], color='#a0a0a0')
            else:
                vals = [num(row.get(y_keys[0])) for row in data]
                ax.scatter(range(len(vals)), vals, alpha=0.7, c='#00d4aa', s=30)
        elif chart_type == 'pie':
            slices = [(num(row.get(y_keys[0])), str(v)[:15]) for row, v in zip(data, x_vals)]
            slices = [(v, label) for v, label in slices if v == v]
            vals = [v for v, _ in slices]
            labels = [label for _, label in slices]
            ax.set_facecolor('#1a1a2e')
            ax.pie(vals, labels=labels, autopct=lambda pct: '{:.1f}%'.format(pct), textprops={'color': '#d0d0d0', 'fontsize': 8})
        elif chart_type == 'heatmap':
            import numpy as np
            matrix = [[num(row.get(k)) for k in y_keys] for row in data]
            im = ax.imshow(matrix, aspect='auto', cmap='viridis')
            ax.set_xticks(range(len(y_keys)))
            ax.set_xticklabels(y_keys, rotation=45, ha='right', fontsize=7)
            ax.set_yticks(range(len(x_vals)))
            ax.set_yticklabels([str(v)[:12] for v in x_vals], fontsize=7)
            fig.colorbar(im, ax=ax)
        elif chart_type == 'candlestick':
            ohlc_keys = {'open': None, 'high': None, 'low': None, 'close': None}
            for k in keys:
                kl = k.lower()
                for ok in ohlc_keys:
                    if ok in kl:
                        ohlc_keys[ok] = k
            if all(ohlc_keys.values()):
                for i, row in enumerate(data):
                    o, h, l, c = (num(row.get(ohlc_keys[k])) for k in ('open', 'high', 'low', 'close'))
                    if o + h + l + c != o + h + l + c:
                        continue  # a bar without all four prices cannot be drawn
                    color = '#00d4aa' if c >= o else '#ff6b6b'
                    ax.plot([i, i], [l, h], color=color, linewidth=0.8)
                    ax.plot([i, i], [o, c], color=color, linewidth=3.5)
            else:
                vals = [num(row.get(y_keys[0])) for row in data]
                ax.plot(vals, color='#00d4aa', linewidth=1.2)
        else:  # line
            for yk in y_keys:
                vals = [num(row.get(yk)) for row in data]
                ax.plot(vals, label=yk, linewidth=1.2)
            if len(y_keys) > 1:
                ax.legend(fontsize=8, facecolor='#1a1a2e', edgecolor='#404060', labelcolor='#d0d0d0')
    else:
        ax.plot([num(v) for v in data], color='#00d4aa', linewidth=1.2)

if title:
    ax.set_title(title, color='#e0e0e0', fontsize=12, pad=10)

plt.tight_layout()
plt.savefig(path, dpi=100, facecolor=fig.get_facecolor(), bbox_inches='tight')
plt.close()

print(json.dumps({"path": path, "chart_type": chart_type, "size": os.path.getsize(path)}))
)PY")
                               .arg(QString::fromLatin1(data_json.toUtf8().toBase64()))
                               .arg(chart_type)
                               .arg(QString::fromLatin1(title.toUtf8().toBase64()))
                               .arg(width)
                               .arg(height)
                               .arg(QString::fromLatin1(path.toUtf8().toBase64()));

            PythonRunner::instance().run_code(code, [cb, path, chart_type](const PythonResult& res) {
                if (!res.success) {
                    cb(false, {}, res.error.isEmpty() ? "Chart generation failed" : res.error);
                    return;
                }
                QString json_str = extract_json(res.output).trimmed();
                if (!json_str.isEmpty()) {
                    auto doc = QJsonDocument::fromJson(json_str.toUtf8());
                    if (!doc.isNull() && doc.isObject()) {
                        QJsonObject out = doc.object();
                        if (out.contains("error")) {
                            cb(false, {}, out.value("error").toString());
                            return;
                        }
                        cb(true, out, {});
                        return;
                    }
                }
                QJsonObject out;
                out["path"] = path;
                out["chart_type"] = chart_type;
                cb(true, out, {});
            });
        };
    }

    // ── Execute Workflow — run another saved workflow as a sub-workflow ──
    auto* subwf_def = const_cast<NodeTypeDef*>(registry.find("control.execute_workflow"));
    if (subwf_def && !subwf_def->execute) {
        subwf_def->execute = [](const QJsonObject& params, const QVector<QJsonValue>& inputs,
                                std::function<void(bool, QJsonValue, QString)> cb) {
            const QString wf_id = params.value("workflow_id").toString().trimmed();
            if (wf_id.isEmpty()) {
                cb(false, {}, "Workflow ID is required");
                return;
            }

            // A workflow must not run inside itself (A→A, A→B→A). Two nodes that run the
            // same one side by side are fine, so only the runs above this one count.
            const WorkflowExecutor* parent = WorkflowExecutor::launching_executor();
            if (parent && parent->is_within(wf_id)) {
                cb(false, {}, QString("Cyclic sub-workflow execution detected for '%1'").arg(wf_id));
                return;
            }

            auto loaded = fincept::WorkflowRepository::instance().load(wf_id);
            if (loaded.is_err()) {
                cb(false, {},
                   QString("Failed to load workflow '%1': %2").arg(wf_id, QString::fromStdString(loaded.error())));
                return;
            }

            WorkflowDef sub = loaded.value();
            if (sub.nodes.isEmpty()) {
                cb(false, {}, QString("Sub-workflow '%1' has no executable nodes").arg(wf_id));
                return;
            }

            // Expose this node's inbound payload to the sub-workflow via static_data.
            if (!inputs.isEmpty() && !inputs[0].isNull() && !inputs[0].isUndefined()) {
                QJsonObject sd = sub.static_data;
                sd["parent_input"] = inputs[0];
                sub.static_data = sd;
            }

            auto* exec = new WorkflowExecutor();
            QObject::connect(exec, &WorkflowExecutor::execution_finished, exec,
                             [cb, exec](const WorkflowExecutionResult& result) {
                                 QJsonObject out;
                                 out["workflow_id"] = result.workflow_id;
                                 out["success"] = result.success;
                                 out["duration_ms"] = result.total_duration_ms;
                                 QJsonObject node_outputs;
                                 for (const auto& nr : result.node_results)
                                     node_outputs[nr.node_id] = nr.output;
                                 out["nodes"] = node_outputs;
                                 if (!result.error.isEmpty())
                                     out["error"] = result.error;

                                 if (result.success)
                                     cb(true, out, {});
                                 else
                                     cb(false, out, result.error.isEmpty() ? "Sub-workflow failed" : result.error);

                                 exec->deleteLater();
                             });
            exec->execute(sub);
        };
        LOG_DEBUG("ServiceBridges", "control.execute_workflow bridge wired");
    }

    LOG_DEBUG("ServiceBridges", "Utility bridges wired");
}

static void wire_mcp_bridges(NodeRegistry& registry) {
    auto* def = const_cast<NodeTypeDef*>(registry.find("mcp.tool_call"));
    if (!def)
        return;

    def->execute = [](const QJsonObject& params, const QVector<QJsonValue>& inputs,
                      std::function<void(bool, QJsonValue, QString)> cb) {
        // An empty Tool param is legitimate: a Tool Picker upstream names the tool. The
        // old early "tool is required" return made that path unreachable.
        QString tool = params.value("tool").toString().trimmed();

        // If input is from a Tool Picker node it carries { "tool": "...", "args": {...} }
        // — use those values when the param isn't explicitly set.
        QJsonObject input_obj;
        if (!inputs.isEmpty() && inputs[0].isObject())
            input_obj = inputs[0].toObject();

        if (tool.isEmpty())
            tool = input_obj.value("tool").toString().trimmed();
        if (tool.isEmpty()) {
            cb(false, {}, "MCP Tool: no tool selected — set the 'Tool' param or connect a Tool Picker node");
            return;
        }

        // Args: prefer "args" sub-object from Tool Picker, else pass the whole input object
        QJsonObject args;
        if (input_obj.contains("args") && input_obj.value("args").isObject())
            args = input_obj.value("args").toObject();
        else if (!input_obj.contains("tool"))
            args = input_obj; // plain data input, not a Tool Picker output

        // Set by WorkflowExecutor::enforce_trading_mode when the run is in PAPER mode.
        const bool paper_run = params.value("_paper_run").toBool();

        (void)QtConcurrent::run([tool, args, cb, paper_run]() {
            auto& svc = mcp::McpService::instance();
            mcp::ToolResult result;

            // PAPER: the core tools refuse anything that would place, change or
            // cancel a real order or move money (no approval prompt is offered).
            std::optional<mcp::ScopedPaperRun> paper_guard;
            if (paper_run)
                paper_guard.emplace();

            // Support both "serverId__toolName" and bare tool name
            if (tool.contains("__")) {
                result = svc.execute_openai_function(tool, args);
            } else {
                result = svc.execute_tool(mcp::INTERNAL_SERVER_ID, tool, args);
            }

            if (!result.success) {
                cb(false, {}, result.error.isEmpty() ? "MCP tool failed" : result.error);
                return;
            }

            // Return the result data; wrap primitive values in an object
            QJsonValue out =
                result.data.isNull() || result.data.isUndefined() ? QJsonValue(result.to_json()) : result.data;
            cb(true, out, {});
            LOG_DEBUG("McpBridge", QString("Tool '%1' executed successfully").arg(tool));
        });
    };

    LOG_DEBUG("ServiceBridges", "MCP bridge wired");
}

void wire_all_bridges(NodeRegistry& registry) {
    wire_mcp_bridges(registry);
    wire_market_data_bridges(registry);
    wire_trading_bridges(registry);
    wire_agent_bridges(registry);
    wire_utility_bridges(registry);

    // Wire any remaining nullptr executors with pass-through
    int wired_count = 0;
    for (const auto& def : registry.all()) {
        if (!def.execute) {
            auto* mutable_def = const_cast<NodeTypeDef*>(registry.find(def.type_id));
            if (mutable_def) {
                mutable_def->execute = [type_id = def.type_id](const QJsonObject&, const QVector<QJsonValue>& inputs,
                                                               std::function<void(bool, QJsonValue, QString)> cb) {
                    auto data = inputs.isEmpty() ? QJsonValue(QJsonObject{{"node", type_id}}) : inputs[0];
                    cb(true, data, {});
                };
                wired_count++;
            }
        }
    }

    LOG_DEBUG("ServiceBridges", QString("All bridges wired (%1 pass-through fallbacks)").arg(wired_count));
}

} // namespace fincept::workflow
