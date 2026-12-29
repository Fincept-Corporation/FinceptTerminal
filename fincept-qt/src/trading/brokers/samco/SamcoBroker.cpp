// SamcoBroker — Samco's Trade API 3.2, https://docs-tradeapi.samco.in/
//
// BrokerCredentials: api_key and api_secret of the app, access_token = the day's session,
// additional_data = JSON {token_expires_at, secret_api_key: see refresh_session()}.

#include "trading/brokers/samco/SamcoBroker.h"

#include "core/logging/Logger.h"
#include "trading/brokers/BrokerHttp.h"
#include "trading/brokers/BrokerListing.h"
#include "trading/brokers/BrokerTokenUtil.h"
#include "trading/brokers/LostAnswer.h"
#include "trading/brokers/MarketProtection.h"
#include "trading/brokers/angelone/BrokerBars.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QRegularExpression>
#include <QSet>
#include <QThread>
#include <QUrl>
#include <QUrlQuery>

namespace fincept::trading {
namespace {

constexpr const char* kSamcoTag = "SamcoBroker";
const QString kSamcoId = QStringLiteral("samco");
const QString kSamcoName = QStringLiteral("Samco");
constexpr qsizetype kSamcoQuotesPerCall = 25;
const QString kSamcoPair = QStringLiteral("oco-"); // begins our id of a pair: it has calls of its own

// Its numbers are text, some with commas ("1,550.00"), and "--" or "NA" stand for nothing.
QString samco_text(const QJsonObject& row, const char* key) {
    const QString text = row.value(QLatin1String(key)).toVariant().toString().trimmed();
    static const QSet<QString> kNothing{"NA", "N/A", "--", "-"};
    return kNothing.contains(text) ? QString() : text;
}

double samco_num(const QJsonObject& row, const char* key) {
    return samco_text(row, key).remove(',').toDouble();
}

QString samco_reason(const BrokerHttpResponse& resp) {
    if (resp.status_code == 429)
        return kSamcoName + ": too many requests at once. Try again in a minute.";
    QStringList lines;
    const QJsonArray wrong = resp.json.value("validationErrors").toArray();
    for (const QJsonValue& line : wrong)
        lines << line.toString().trimmed();
    const QString message = samco_text(resp.json, "statusMessage");
    const QString text = !lines.isEmpty()        ? lines.join(QLatin1Char(' '))
                         : !message.isEmpty()    ? message
                         : !resp.error.isEmpty() ? resp.error
                                                 : kSamcoName + " gave no readable answer: outcome unknown.";
    const QString code = samco_text(resp.json, "errorCode");
    return code.isEmpty() ? text : text + " (" + code + ')';
}

bool samco_session_over(const BrokerHttpResponse& resp) {
    static const QRegularExpression kOver(
        QStringLiteral("session\\b.*(expired|invalid)|(expired|invalid)\\b.*session|session token is mandatory"),
        QRegularExpression::CaseInsensitiveOption);
    return resp.status_code == 401 || kOver.match(samco_reason(resp)).hasMatch();
}

bool samco_nothing_there(const QString& reason) {
    static const QRegularExpression kNone(
        QStringLiteral("\\bno (data|records?|orders?|trades?|positions?|holdings?|details|gtt|triggers?)\\b"),
        QRegularExpression::CaseInsensitiveOption);
    return kNone.match(reason).hasMatch();
}

bool samco_is_contract(const Instrument& listing) {
    return listing.instrument_type == InstrumentType::FUT || listing.instrument_type == InstrumentType::CE ||
           listing.instrument_type == InstrumentType::PE;
}

// "symbolName": a share goes by its ticker, a contract by the trading symbol of the list, an index by
// the name Samco has for it.
QString samco_symbol(const Instrument& listing) {
    const bool share = !samco_is_contract(listing) && listing.instrument_type != InstrumentType::INDEX;
    return share && !listing.name.isEmpty() ? listing.name : listing.brsymbol;
}

// Our name for a row. The list calls a weekly option "NIFTY05JAN2728500CE", answers may call it
// "NIFTY2710528500CE": year, month (O, N, D from October) and day.
ListingName samco_app_name(const QString& symbol, const QString& exchange) {
    const QString ours = app_exchange(exchange);
    if (const auto listing = broker_listing(symbol, ours, kSamcoId))
        return {listing->symbol, listing->exchange};
    static const QRegularExpression kWeekly(QStringLiteral("^(.+?)(\\d\\d)([1-9OND])(\\d\\d)([\\d.]+[CP]E)$"));
    const QRegularExpressionMatch name = kWeekly.match(symbol);
    if (name.hasMatch()) {
        const int month = static_cast<int>(QStringLiteral("123456789OND").indexOf(name.captured(3))) + 1;
        const QString spelt = name.captured(1) + name.captured(4) +
                              QLocale::c().monthName(month, QLocale::ShortFormat).toUpper() + name.captured(2) +
                              name.captured(5);
        if (const auto listing = broker_listing(spelt, ours, kSamcoId))
            return {listing->symbol, listing->exchange};
    }
    return {symbol, ours};
}

ListingName samco_app_name(const QJsonObject& row) {
    return samco_app_name(samco_text(row, "tradingSymbol"), samco_text(row, "exchange"));
}

// "06-Dec-2019 13:47:04", "22/05/2024 17:17:15", "2024-05-30 11:42:25", "06DEC2019 02:14:47 PM"
QString samco_iso_time(const QString& text) {
    for (const char* format :
         {"dd-MMM-yyyy HH:mm:ss", "dd/MM/yyyy HH:mm:ss", "yyyy-MM-dd HH:mm:ss", "ddMMMyyyy hh:mm:ss AP"}) {
        if (const QString time = ist_iso_time(text, QLatin1String(format)); !time.isEmpty())
            return time;
    }
    return {};
}

QString samco_product(ProductType product) {
    return product == ProductType::Delivery ? QStringLiteral("CNC")
           : product == ProductType::Margin ? QStringLiteral("NRML")
                                            : QStringLiteral("MIS");
}

QString samco_side(OrderSide side) {
    return side == OrderSide::Buy ? QStringLiteral("BUY") : QStringLiteral("SELL");
}

// Why Samco trades no such thing through its API; empty when it does.
QString samco_trade_problem(const Instrument& listing, ProductType product) {
    if (listing.instrument_type == InstrumentType::INDEX)
        return listing.symbol + QStringLiteral(" is an index. Trade its futures or options.");
    if (product != ProductType::Intraday && product != ProductType::Delivery && product != ProductType::Margin)
        return QStringLiteral("Samco's API takes MIS, CNC and NRML orders, but no MTF, bracket or cover orders.");
    if (product == ProductType::Delivery && samco_is_contract(listing))
        return QStringLiteral("Derivatives are traded as Intraday (MIS) or Margin (NRML).");
    // In a wrong unit this order would be a hundred times too large.
    if (listing.exchange == QLatin1String("MCX") && listing.lot_size > 1)
        return QStringLiteral("Samco does not say whether its API counts %1 in lots or in units. Trade it in Samco's "
                              "own app.")
            .arg(listing.name);
    return {};
}

QString samco_order_state(const QJsonObject& order) {
    const QString word = samco_text(order, "orderStatus").toLower();
    const QString state =
        word == QLatin1String("after market order req received") ? QStringLiteral("pending") : order_state(word);
    const bool working = state == QLatin1String("open") || state == QLatin1String("pending");
    return working && samco_num(order, "filledQuantity") > 0 ? QStringLiteral("partial") : state;
}

TokenExchangeResponse samco_session(const BrokerHttpResponse& resp, const QString& user, const QJsonObject& keep) {
    const QString token = samco_text(resp.json, "sessionToken");
    if (token.isEmpty()) {
        const QString reason = samco_reason(resp);
        LOG_ERROR(kSamcoTag, logf("Broker sign-in failed", {{"broker", kSamcoId}, {"error", reason}}));
        return {.success = false, .error = reason};
    }
    LOG_INFO(kSamcoTag, logf("Broker sign-in succeeded", {{"broker", kSamcoId}, {"account", log_mask(user)}}));
    const QString extra = QString::fromUtf8(QJsonDocument(keep).toJson(QJsonDocument::Compact));
    return {.success = true,
            .access_token = token,
            .user_id = user,
            .additional_data = with_token_expiry(extra, next_ist_flush_epoch(8, 0))};
}

} // namespace

QMap<QString, QString> SamcoBroker::auth_headers(const BrokerCredentials& creds) const {
    return {{"x-session-token", creds.access_token}, {"Accept", "application/json"}};
}

ApiResponse<QJsonObject> SamcoBroker::ask(const BrokerCredentials& creds, const char* method, const QString& path,
                                          const QJsonObject& body) const {
    const bool reading = qstrcmp(method, "GET") == 0;
    const auto send = [&] {
        return BrokerHttp::instance().send(
            QLatin1String(method), QLatin1String(base_url()) + path,
            body.isEmpty() ? QByteArray() : QJsonDocument(body).toJson(QJsonDocument::Compact),
            body.isEmpty() ? QString() : QStringLiteral("application/json"), auth_headers(creds));
    };
    BrokerHttpResponse resp = send();
    // Turned away, not carried out. Its price history also fails now and then for no reason.
    for (int pause = 1; pause <= 2 && (resp.status_code == 429 || (reading && resp.status_code >= 500)); ++pause) {
        QThread::sleep(pause);
        resp = send();
    }
    if (resp.success && resp.json.value("status").toString() == QLatin1String("Success"))
        return {true, resp.json};
    // 403 is about the internet address an order came from, or about the account; not about the session.
    const QString reason = samco_reason(resp);
    return {false, std::nullopt, samco_session_over(resp) ? "[TOKEN_EXPIRED] " + reason : http_failure(resp, reason)};
}

ApiResponse<QJsonArray> SamcoBroker::rows(const BrokerCredentials& creds, const QString& path, const char* name) const {
    const auto answer = ask(creds, "GET", path);
    if (!answer.success && !samco_nothing_there(answer.error))
        return {false, std::nullopt, answer.error};
    return {true, answer.data.value_or(QJsonObject()).value(QLatin1String(name)).toArray()};
}

// ── Session ─────────────────────────────────────────────────────────────────

TokenExchangeResponse SamcoBroker::exchange_token(const QString& api_key, const QString& api_secret,
                                                  const QString& /*auth_code*/) {
    const auto resp =
        BrokerHttp::instance().post_json(QLatin1String(base_url()) + QStringLiteral("/session/token"),
                                         {{"apiKey", api_key.trimmed()}, {"apiSecret", api_secret.trimmed()}});
    auto session = samco_session(resp, samco_text(resp.json, "accountID"), {});
    if (!session.success && session.error.contains(QLatin1String("EOAUTH")))
        session.error += QStringLiteral(" Samco signs in with the key and the secret of an app now, not with the user "
                                        "id and the password: make one at tradeapi.samco.in/app.");
    const QString here = samco_text(resp.json, "srcIp");
    if (session.success && !here.isEmpty() && here != samco_text(resp.json, "primaryIp") &&
        here != samco_text(resp.json, "secondaryIp"))
        LOG_WARN(kSamcoTag, "Samco will refuse orders: the internet address of this computer is not registered at "
                            "tradeapi.samco.in/app/static-ips");
    return session;
}

TokenExchangeResponse SamcoBroker::refresh_session(const BrokerCredentials& creds) {
    const QJsonObject extra = QJsonDocument::fromJson(creds.additional_data.toUtf8()).object();
    const QString old_secret = extra.value("secret_api_key").toString();
    if (old_secret.isEmpty())
        return exchange_token(creds.api_key, creds.api_secret, {});
    // An account connected before Samco had apps: its api_key is the user id, its api_secret the password.
    // Samco still takes these, and means to stop.
    auto& http = BrokerHttp::instance();
    const QString url = QLatin1String(base_url());
    const auto access =
        http.post_json(url + "/accessToken/token", {{"uid", creds.api_key}, {"secretApiKey", old_secret}});
    const QString access_token = samco_text(access.json, "accessToken");
    if (access_token.isEmpty())
        return {.success = false, .error = samco_reason(access)};
    return samco_session(
        http.post_json(url + "/login",
                       {{"userId", creds.api_key}, {"password", creds.api_secret}, {"accessToken", access_token}}),
        creds.api_key, {{"secret_api_key", old_secret}});
}

// ── Orders ──────────────────────────────────────────────────────────────────

SamcoBroker::Terms SamcoBroker::terms_of(const BrokerCredentials& creds, const Instrument& listing, OrderSide side,
                                         OrderType type, double price, double stop_price) const {
    const bool stop = type == OrderType::StopLoss || type == OrderType::StopLossLimit;
    Terms terms;
    if (type == OrderType::Market || type == OrderType::StopLoss) {
        MarketProtection order{.side = side,
                               .reference = stop_price,
                               .option = listing.instrument_type == InstrumentType::CE ||
                                         listing.instrument_type == InstrumentType::PE,
                               .tick = listing.tick_size};
        if (!stop) {
            const auto quote = quote_of(creds, listing);
            if (!quote.success)
                return {.problem = "Samco takes no market orders from an API, and there is no last price to set a "
                                   "limit by: " +
                                   quote.error};
            order.reference = samco_num(*quote.data, "lastTradedPrice");
            order.lower_band = samco_num(*quote.data, "lowerCircuitLimit");
            order.upper_band = samco_num(*quote.data, "upperCircuitLimit");
        }
        const auto limit = protected_limit(order);
        if (!limit)
            return {.problem = "Samco takes no market orders from an API, and there is no last price of " +
                               listing.symbol + " to set a limit by. Enter a limit price."};
        price = *limit;
        terms.note = protection_note(kSamcoName, tick_price_text(price, listing.tick_size), stop);
    }
    terms.fields = {{"orderType", stop ? "SL" : "L"}, {"price", tick_price_text(price, listing.tick_size)}};
    if (stop)
        terms.fields["triggerPrice"] = tick_price_text(stop_price, listing.tick_size);
    return terms;
}

QString SamcoBroker::find_order(const BrokerCredentials& creds, const Instrument& listing, const QJsonObject& body,
                                const QDateTime& sent) const {
    QStringList found;
    for (const QJsonValue& row : rows(creds, "/order/orderBook", "orderBookDetails").data.value_or(QJsonArray())) {
        const QJsonObject o = row.toObject();
        const ListingName name = samco_app_name(o);
        const QDateTime time = QDateTime::fromString(samco_iso_time(samco_text(o, "orderTime")), Qt::ISODate);
        if (name.symbol == listing.symbol && name.exchange == listing.exchange && time >= sent &&
            samco_text(o, "transactionType") == body.value("transactionType").toString() &&
            samco_text(o, "productCode") == body.value("productType").toString() &&
            samco_text(o, "orderType") == body.value("orderType").toString() &&
            samco_num(o, "quantity") == body.value("quantity").toString().toDouble() &&
            samco_num(o, "orderPrice") == body.value("price").toString().toDouble())
            found << samco_text(o, "orderNumber");
    }
    return found.size() == 1 ? found.first() : QString();
}

OrderPlaceResponse SamcoBroker::place_order(const BrokerCredentials& creds, const UnifiedOrder& order) {
    const auto listing = broker_listing(order.symbol, order.exchange, kSamcoId);
    if (!listing)
        return {false, {}, no_listing_reason(order.symbol, order.exchange, kSamcoId, kSamcoName)};
    if (const QString problem = samco_trade_problem(*listing, order.product_type); !problem.isEmpty())
        return {false, {}, problem};
    const QString validity = order.validity.isEmpty() ? QStringLiteral("DAY") : order.validity.toUpper();
    if (validity != QLatin1String("DAY") && validity != QLatin1String("IOC"))
        return {false, {}, "Samco takes DAY and IOC orders, not " + validity + '.'};
    const Terms terms = terms_of(creds, *listing, order.side, order.order_type, order.price, order.stop_price);
    if (!terms.problem.isEmpty())
        return {false, {}, terms.problem};

    QJsonObject body = terms.fields;
    body["symbolName"] = samco_symbol(*listing);
    body["exchange"] = listing->exchange;
    body["transactionType"] = samco_side(order.side);
    body["quantity"] = QString::number(qRound64(order.quantity));
    body["productType"] = samco_product(order.product_type);
    body["orderValidity"] = validity;
    body["afterMarketOrderFlag"] = order.amo ? "YES" : "NO";
    const QDateTime sent = QDateTime::currentDateTimeUtc().addSecs(-30); // its clock may be behind
    const auto answer = ask(creds, "POST", "/order/placeOrder", body);
    const QJsonObject placed = answer.data.value_or(QJsonObject());
    QString order_id = samco_text(placed, "orderNumber");
    // An order has no reference of ours in it. After an answer that got lost, one like it that came in
    // just then is this one.
    if (order_id.isEmpty() && (answer.success || answer_lost(answer.error)))
        order_id = find_order(creds, *listing, body, sent);
    if (order_id.isEmpty())
        return {false,
                {},
                answer.success ? "Samco gave no number for the order: outcome unknown. Look in the order book."
                               : answer.error};
    if (order_state(samco_text(placed, "exchangeOrderStatus")) == QLatin1String("rejected")) {
        const QString why = samco_text(placed, "rejectionReason");
        return {false, order_id, why.isEmpty() ? QStringLiteral("Samco rejected the order.") : why};
    }
    return {true, order_id, {}, terms.note};
}

OrderPlaceResponse SamcoBroker::change_order(const BrokerCredentials& creds, const OrderChange& change) {
    const auto refuse = [&change](const QString& why) { return OrderPlaceResponse{false, change.now.order_id, why}; };
    const auto listing = broker_listing(change.now.symbol, change.now.exchange, kSamcoId);
    if (!listing)
        return refuse(no_listing_reason(change.now.symbol, change.now.exchange, kSamcoId, kSamcoName));
    const OrderSide side = order_side_from_str(change.now.side).value_or(OrderSide::Buy);
    const Terms terms = terms_of(creds, *listing, side, change.type, change.price, change.stop_price);
    if (!terms.problem.isEmpty())
        return refuse(terms.problem);
    QJsonObject body = terms.fields;
    body["orderValidity"] = "DAY"; // an IOC order does not rest
    if (change.quantity != change.now.quantity) {
        // Whether it would mean the whole order or its open part, Samco does not say.
        if (change.now.filled_qty > 0)
            return refuse("This order is partly filled: its quantity cannot be changed. Cancel what is left of it and "
                          "place a new one.");
        body["quantity"] = QString::number(qRound64(change.quantity));
    }
    const auto answer = ask(creds, "PUT", "/order/modifyOrder/" + change.now.order_id, body);
    if (!answer.success)
        return refuse(answer.error);
    QString order_id = samco_text(*answer.data, "orderNumber");
    if (order_id.isEmpty())
        order_id = samco_text(*answer.data, "ordernumber"); // so spelt in its answers
    return {true, order_id.isEmpty() ? change.now.order_id : order_id, {}, terms.note};
}

ApiResponse<QJsonObject> SamcoBroker::cancel_order(const BrokerCredentials& creds, const QString& order_id) {
    return ask(creds, "DELETE",
               "/order/cancelOrder?" + QUrlQuery({{"orderNumber", order_id}}).toString(QUrl::FullyEncoded));
}

ApiResponse<QVector<BrokerOrderInfo>> SamcoBroker::get_orders(const BrokerCredentials& creds) {
    const auto book = rows(creds, "/order/orderBook", "orderBookDetails");
    if (!book.success)
        return {false, std::nullopt, book.error};
    QVector<BrokerOrderInfo> orders;
    for (const QJsonValue& row : *book.data) {
        const QJsonObject o = row.toObject();
        const ListingName name = samco_app_name(o);
        const QString type = samco_text(o, "orderType");
        const auto known_type = order_type_from_str(type);
        BrokerOrderInfo info;
        info.order_id = samco_text(o, "orderNumber");
        info.exchange_order_id = samco_text(o, "exchangeOrderId");
        info.symbol = name.symbol;
        info.exchange = name.exchange;
        info.side = samco_text(o, "transactionType").toLower();
        info.order_type = known_type ? QLatin1String(order_type_str(*known_type)) : type;
        info.product_type = samco_text(o, "productCode");
        info.quantity = samco_num(o, "quantity");
        info.price = samco_num(o, "orderPrice");
        info.trigger_price = info.stop_price = samco_num(o, "triggerPrice");
        info.filled_qty = samco_num(o, "filledQuantity");
        info.avg_price = samco_num(o, "averagePrice");
        if (!(info.avg_price > 0))
            info.avg_price = samco_num(o, "fillPrice");
        info.status = samco_order_state(o);
        info.timestamp = samco_iso_time(samco_text(o, "orderTime"));
        info.message = samco_text(o, "rejectionReason");
        orders.append(info);
    }
    return {true, orders};
}

ApiResponse<QVector<BrokerFill>> SamcoBroker::get_fills(const BrokerCredentials& creds) {
    const auto book = rows(creds, "/trade/tradeBook", "tradeBookDetails");
    if (!book.success)
        return {false, std::nullopt, book.error};
    QVector<BrokerFill> fills;
    for (const QJsonValue& row : *book.data) {
        const QJsonObject t = row.toObject();
        const auto side = order_side_from_str(samco_text(t, "transactionType"));
        if (!side)
            continue;
        const ListingName name = samco_app_name(t);
        BrokerFill fill;
        fill.fill_id = samco_text(t, "tradeNumber");
        fill.order_id = samco_text(t, "orderNumber");
        fill.symbol = name.symbol;
        fill.exchange = name.exchange;
        fill.product_type = samco_text(t, "productCode");
        fill.side = *side;
        fill.quantity = samco_num(t, "filledQuantity");
        fill.price = samco_num(t, "tradePrice");
        fill.timestamp = samco_iso_time(samco_text(t, "tradeDate") + ' ' + samco_text(t, "tradeTime"));
        fills.append(fill);
    }
    return {true, fills};
}

// ── Portfolio ───────────────────────────────────────────────────────────────

ApiResponse<QVector<BrokerPosition>> SamcoBroker::get_positions(const BrokerCredentials& creds) {
    QVector<BrokerPosition> positions;
    QSet<QString> seen;
    // "NET" is what is held in the end; what was opened and closed today may be in "DAY" alone.
    for (const char* book : {"NET", "DAY"}) {
        const auto list = rows(creds, QStringLiteral("/position/getPositions?positionType=") + QLatin1String(book),
                               "positionDetails");
        if (!list.success)
            return {false, std::nullopt, list.error};
        for (const QJsonValue& row : *list.data) {
            const QJsonObject o = row.toObject();
            const QString key =
                samco_text(o, "tradingSymbol") + '|' + samco_text(o, "exchange") + '|' + samco_text(o, "productCode");
            if (seen.contains(key))
                continue;
            seen.insert(key);
            BrokerPosition p;
            p.quantity = samco_num(o, "netQuantity"); // without a sign, which the side gives
            if (p.quantity > 0 && samco_text(o, "transactionType").toUpper() == QLatin1String("SELL"))
                p.quantity = -p.quantity;
            const double booked = samco_num(o, "realizedGainAndLoss");
            if (p.quantity == 0 && booked == 0)
                continue;
            const ListingName name = samco_app_name(o);
            p.symbol = name.symbol;
            p.exchange = name.exchange;
            p.product_type = samco_text(o, "productCode");
            p.side = p.quantity > 0 ? "LONG" : p.quantity < 0 ? "SHORT" : "";
            p.avg_price = samco_num(o, "averagePrice");
            if (!(p.avg_price > 0))
                p.avg_price = samco_num(o, p.quantity < 0 ? "averageSellPrice" : "averageBuyPrice");
            p.ltp = samco_num(o, "lastTradedPrice");
            const double open = samco_num(o, "unrealizedGainAndLoss"), worth = samco_num(o, "multiplier");
            p.pnl = booked + open;
            // Whether its quantity counts lots, it does not say. Its own result does.
            const double move = (p.ltp - p.avg_price) * p.quantity;
            const bool lots = worth > 1 && std::abs(open - move * worth) < std::abs(open - move);
            p.multiplier = lots ? worth : worth == 1 ? 1 : 0;
            if (p.quantity != 0 && p.ltp > 0 && p.avg_price > 0)
                p.pnl_pct = (p.ltp - p.avg_price) / p.avg_price * (p.quantity > 0 ? 100.0 : -100.0);
            // Today's result, where the day's trades and what came in from yesterday add up.
            const double sold_at = samco_num(o, "averageSellPrice"), sold = samco_num(o, "soldValue");
            const double sold_quantity = sold_at > 0 ? std::round(sold / sold_at) : 0;
            const double carried = p.quantity - samco_num(o, "buyQuantity") + sold_quantity;
            const double before = samco_num(o, "previousClose");
            if (std::abs(carried) == std::abs(samco_num(o, "carryForwardQuantity")) && (carried == 0 || before > 0) &&
                (p.quantity == 0 || p.ltp > 0) && worth <= 1)
                p.day_pnl = day_result(samco_num(o, "boughtPrice"), sold, p.quantity, p.ltp, carried, before);
            positions.append(p);
        }
    }
    return {true, positions};
}

ApiResponse<QVector<BrokerHolding>> SamcoBroker::get_holdings(const BrokerCredentials& creds) {
    const auto list = rows(creds, "/holding/getHoldings", "holdingDetails");
    if (!list.success)
        return {false, std::nullopt, list.error};
    QVector<BrokerHolding> holdings;
    for (const QJsonValue& row : *list.data) {
        const QJsonObject o = row.toObject();
        BrokerHolding h;
        h.quantity = samco_num(o, "holdingsQuantity"); // whether today's sales are still in it, Samco does not say
        if (h.quantity == 0)                           // sold
            continue;
        const ListingName name = samco_app_name(o);
        h.symbol = name.symbol;
        h.exchange = name.exchange;
        h.avg_price = samco_num(o, "averagePrice");
        h.ltp = samco_num(o, "lastTradedPrice");
        h.prev_close = samco_num(o, "previousClose");
        h.invested_value = h.quantity * h.avg_price;
        h.current_value = h.quantity * h.ltp;
        if (h.ltp > 0 && h.invested_value > 0) { // shares that were given have no cost price
            h.pnl = h.current_value - h.invested_value;
            h.pnl_pct = h.pnl / h.invested_value * 100.0;
        }
        holdings.append(h);
    }
    return {true, holdings};
}

ApiResponse<BrokerFunds> SamcoBroker::get_funds(const BrokerCredentials& creds) {
    const auto answer = ask(creds, "GET", "/limit/getLimits");
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    // "commodityLimit" beside it is the same money once more.
    const QJsonObject equity = answer.data->value("equityLimit").toObject();
    BrokerFunds funds;
    funds.available_balance = samco_num(equity, "netAvailableMargin");
    funds.used_margin = samco_num(equity, "marginUsed");
    funds.collateral = samco_num(equity, "collateralMarginAgainstShares");
    funds.total_balance = funds.available_balance + funds.used_margin;
    funds.raw_data = *answer.data;
    return {true, funds};
}

// ── Prices ──────────────────────────────────────────────────────────────────

ApiResponse<QJsonObject> SamcoBroker::quote_of(const BrokerCredentials& creds, const Instrument& listing) const {
    const QUrlQuery query{{"symbolName", samco_symbol(listing)}, {"exchange", listing.brexchange}};
    const auto answer = ask(creds, "GET", "/quote/getQuote?" + query.toString(QUrl::FullyEncoded));
    if (!answer.success || !answer.data)
        return answer;
    return {true, answer.data->value("quoteDetails").toObject()};
}

ApiResponse<QVector<BrokerQuote>> SamcoBroker::get_quotes(const BrokerCredentials& creds,
                                                          const QVector<QString>& symbols) {
    QVector<QuoteTarget> indices, others;
    for (const QuoteTarget& t : quote_targets(symbols, kSamcoId))
        (t.listing.instrument_type == InstrumentType::INDEX ? indices : others).append(t);

    QVector<BrokerQuote> quotes;
    QString error;
    for (qsizetype at = 0; at < others.size(); at += kSamcoQuotesPerCall) {
        const QVector<QuoteTarget> batch = others.mid(at, kSamcoQuotesPerCall);
        QMap<QString, QJsonArray> names; // by exchange
        for (const QuoteTarget& t : batch)
            names[t.listing.brexchange].append(samco_symbol(t.listing));
        QJsonObject body;
        for (auto it = names.cbegin(); it != names.cend(); ++it)
            body.insert(it.key(), it.value());
        const auto answer = ask(creds, "POST", "/quote/multiQuote", body);
        if (!answer.success)
            error = answer.error;
        // It answers with its own code ("2885_NSE"): contract names come back in another spelling.
        QHash<QString, QJsonObject> by_code;
        for (const QJsonValue& row : answer.data.value_or(QJsonObject()).value("multiQuotes").toArray())
            by_code.insert(samco_text(row.toObject(), "symbol"), row.toObject());
        for (const QuoteTarget& t : batch) {
            const QJsonObject o = by_code.value(t.listing.broker_token);
            BrokerQuote quote;
            quote.ltp = samco_num(o, "lastTradePrice");
            if (!(quote.ltp > 0))
                continue;
            quote.open = samco_num(o, "open");
            quote.high = samco_num(o, "high");
            quote.low = samco_num(o, "low");
            quote.close = samco_num(o, "previousClose");
            quote.volume = samco_num(o, "totalTradeVolume");
            quote.bid = samco_num(o, "bidPrice");
            quote.bid_size = samco_num(o, "bidSize");
            quote.ask = samco_num(o, "askPrice");
            quote.ask_size = samco_num(o, "askSize");
            quote.oi = qRound64(samco_num(o, "openInterest"));
            if (const double before = samco_num(o, "previousOpenInterest"); before > 0)
                quote.oi_change_pct = (samco_num(o, "openInterest") - before) / before * 100.0;
            quotes.append(t.named(quote));
        }
    }
    for (const QuoteTarget& t : std::as_const(indices)) { // one a call
        const auto answer = rows(
            creds, "/quote/indexQuote?" + QUrlQuery({{"indexName", t.listing.brsymbol}}).toString(QUrl::FullyEncoded),
            "indexDetails");
        if (!answer.success)
            error = answer.error;
        const QJsonObject o = answer.data.value_or(QJsonArray()).at(0).toObject();
        BrokerQuote quote;
        quote.ltp = samco_num(o, "spotPrice");
        if (!(quote.ltp > 0))
            continue;
        quote.open = samco_num(o, "openValue");
        quote.high = samco_num(o, "highValue");
        quote.low = samco_num(o, "lowValue");
        quote.close = samco_num(o, "closeValue"); // of the previous session
        quotes.append(t.named(quote));
    }
    if (quotes.isEmpty() && !error.isEmpty())
        return {false, std::nullopt, error};
    return {true, quotes};
}

ApiResponse<MarketDepth> SamcoBroker::get_market_depth(const BrokerCredentials& creds, const QString& symbol,
                                                       const QString& exchange) {
    const auto listing = broker_listing(symbol, exchange, kSamcoId);
    if (!listing)
        return {false, std::nullopt, no_listing_reason(symbol, exchange, kSamcoId, kSamcoName)};
    const auto quote = quote_of(creds, *listing);
    if (!quote.success)
        return {false, std::nullopt, quote.error};
    const auto side = [&quote](const char* name) {
        QVector<DepthLevel> levels;
        const QJsonArray rows = quote.data->value(QLatin1String(name)).toArray();
        for (const QJsonValue& row : rows) {
            const QJsonObject o = row.toObject();
            if (const double price = samco_num(o, "price"); price > 0)
                levels.append({price, qRound(samco_num(o, "quantity")), 0});
        }
        return levels;
    };
    MarketDepth depth;
    depth.symbol = listing->symbol;
    depth.exchange = listing->exchange;
    depth.bids = side("bestBids");
    depth.asks = side("bestAsks");
    depth.ltp = samco_num(*quote.data, "lastTradedPrice");
    depth.volume = samco_num(*quote.data, "totalTradedVolume");
    depth.oi = samco_num(*quote.data, "openInterest");
    return {true, depth};
}

ApiResponse<QVector<BrokerCandle>> SamcoBroker::get_history(const BrokerCredentials& creds, const QString& symbol,
                                                            const QString& resolution, const QString& from_date,
                                                            const QString& to_date) {
    // It has bars of other minutes too, but does not say whether those start with the market.
    static const QHash<QString, int> kDaysPerRequest{{"1", 10}, {"5", 30}, {"15", 90}, {"D", 365}};
    const auto listing = broker_listing(symbol, {}, kSamcoId);
    if (!listing)
        return {false, std::nullopt, no_listing_reason(symbol, {}, kSamcoId, kSamcoName)};
    const bool index = listing->instrument_type == InstrumentType::INDEX;

    const auto candles = [&](const QString& size, const QDateTime& from, const QDateTime& to,
                             QVector<BrokerCandle>& bars) -> QString {
        const bool days = size == QLatin1String("D");
        const QString format = days ? QStringLiteral("yyyy-MM-dd") : QStringLiteral("yyyy-MM-dd HH:mm:ss");
        QUrlQuery query{{index ? "indexName" : "symbolName", samco_symbol(*listing)},
                        {"fromDate", from.toString(format)},
                        {"toDate", to.toString(format)}};
        if (!index)
            query.addQueryItem("exchange", listing->exchange);
        if (!days)
            query.addQueryItem("interval", size);
        const auto answer = ask(creds, "GET",
                                (days ? QStringLiteral("/history/") : QStringLiteral("/intraday/")) +
                                    (index ? "indexCandleData?" : "candleData?") + query.toString(QUrl::FullyEncoded));
        if (!answer.success)
            return samco_nothing_there(answer.error) ? QString() : answer.error;
        // The minutes of an index come under the name of a share's, not under the documented one.
        QJsonArray rows;
        for (const char* name :
             {"historicalCandleData", "indexCandleData", "intradayCandleData", "indexIntraDayCandleData"}) {
            if (rows.isEmpty())
                rows = answer.data->value(QLatin1String(name)).toArray();
        }
        for (const QJsonValue& row : std::as_const(rows)) {
            const QJsonObject o = row.toObject();
            const QString time = samco_text(o, days ? "date" : "dateTime"); // "2019-11-01", "2019-11-11 10:01:00"
            const QTime minute = days ? QTime(0, 0) : QTime::fromString(time.mid(11, 5), QStringLiteral("HH:mm"));
            const QDateTime start(QDate::fromString(time.left(10), Qt::ISODate), minute, ist_zone());
            if (start.isValid() && minute.isValid())
                bars.append({start.toMSecsSinceEpoch(), samco_num(o, "open"), samco_num(o, "high"), samco_num(o, "low"),
                             samco_num(o, "close"), samco_num(o, "volume")});
        }
        return {};
    };
    const auto fetch = [&](const QString& size, const QDateTime& from, const QDateTime& to,
                           QVector<BrokerCandle>& bars) -> QString {
        const QString error = candles(size, from, to, bars);
        const QDate today = QDateTime::currentDateTimeUtc().toTimeZone(ist_zone()).date();
        const int64_t midnight = QDateTime(today, QTime(0, 0), ist_zone()).toMSecsSinceEpoch();
        const auto is_today = [midnight](const BrokerCandle& bar) { return bar.timestamp == midnight; };
        if (!error.isEmpty() || size != QLatin1String("D") || to.date() != today ||
            std::any_of(bars.cbegin(), bars.cend(), is_today))
            return error;
        // The daily bars end with yesterday's: today's is made of its minutes.
        QVector<BrokerCandle> minutes;
        const QString none = candles(QStringLiteral("15"), QDateTime(today, QTime(0, 0), ist_zone()), to, minutes);
        sort_bars(minutes);
        bars += wider_bars(minutes, 24 * 60, 0);
        return none;
    };
    return fetch_bars({kSamcoName, resolution, from_date, to_date, listing->exchange}, kDaysPerRequest, fetch);
}

// ── Margin calculator ───────────────────────────────────────────────────────

ApiResponse<double> SamcoBroker::margin_of(const BrokerCredentials& creds, const QVector<UnifiedOrder>& orders) const {
    QJsonArray legs;
    for (const UnifiedOrder& order : orders) {
        const auto listing = broker_listing(order.symbol, order.exchange, kSamcoId);
        if (!listing)
            return {false, std::nullopt, no_listing_reason(order.symbol, order.exchange, kSamcoId, kSamcoName)};
        if (!samco_is_contract(*listing))
            return {false, std::nullopt, "Samco works out margins for futures and options only."};
        if (const QString problem = samco_trade_problem(*listing, order.product_type); !problem.isEmpty())
            return {false, std::nullopt, problem};
        const bool stop = order.order_type == OrderType::StopLoss || order.order_type == OrderType::StopLossLimit;
        legs.append(QJsonObject{{"exchange", listing->brexchange},
                                {"tradingSymbol", listing->brsymbol},
                                {"qty", QString::number(qRound64(order.quantity))},
                                {"transactionType", samco_side(order.side)},
                                {"price", tick_price_text(order.price, listing->tick_size)},
                                {"productType", samco_product(order.product_type)},
                                {"orderType", stop ? "SL" : "L"}});
    }
    const auto answer = ask(creds, "POST", "/spanMargin", {{"request", legs}});
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    const QJsonObject span = answer.data->value("spanDetails").toObject();
    const double one = samco_num(span, "totalMargin"), several = samco_num(span, "totalRequirement");
    if (!(std::max(one, several) > 0))
        return {false, std::nullopt, "Samco gave no margin."};
    return {true, std::max(one, several)};
}

ApiResponse<OrderMargin> SamcoBroker::get_order_margins(const BrokerCredentials& creds, const UnifiedOrder& order) {
    const auto total = margin_of(creds, {order});
    if (!total.success)
        return {false, std::nullopt, total.error};
    OrderMargin margin;
    margin.symbol = order.symbol;
    margin.exchange = order.exchange;
    margin.side = samco_side(order.side);
    margin.quantity = order.quantity;
    margin.price = order.price;
    margin.total = *total.data;
    margin.leverage = order.price * order.quantity / margin.total;
    return {true, margin};
}

ApiResponse<BasketMargin> SamcoBroker::get_basket_margins(const BrokerCredentials& creds,
                                                          const QVector<UnifiedOrder>& orders) {
    const auto total = margin_of(creds, orders);
    if (!total.success)
        return {false, std::nullopt, total.error};
    BasketMargin basket; // it says only what is needed after netting
    basket.initial_margin = basket.final_margin = *total.data;
    return {true, basket};
}

// ── Trigger orders ──────────────────────────────────────────────────────────

static GttOrder samco_trigger_order(const QJsonObject& row, const QString& list) {
    const QJsonObject summary = row.value("summary").toObject();
    const QJsonObject triggers = row.value("triggers").toObject();
    const QString code = samco_text(summary, "symbol"); // "14366_NSE"
    const ListingName name = app_name(samco_text(summary, "symbolName"), code.section('_', 1), kSamcoId,
                                      code.section('_', 0, 0).toLongLong());
    GttOrder order;
    order.symbol = name.symbol;
    order.exchange = name.exchange;
    order.created_at = samco_iso_time(samco_text(summary, "createdAt"));
    order.type = triggers.contains("stopLoss") ? GttOrderType::OCO : GttOrderType::Single;
    order.gtt_id = (order.type == GttOrderType::OCO ? kSamcoPair : QString()) + samco_text(summary, "gttSummaryId");
    order.status = !samco_text(summary, "deletedAt").isEmpty() ? QStringLiteral("cancelled") : list;
    for (const char* leg : {"gtt", "stopLoss", "target"}) {
        const QJsonObject o = triggers.value(QLatin1String(leg)).toObject();
        if (o.isEmpty())
            continue;
        GttTrigger trigger;
        trigger.trigger_price = samco_num(o, "triggerPrice");
        trigger.limit_price = samco_num(o, "limitPrice");
        trigger.order_type = trigger.limit_price > 0 ? OrderType::Limit : OrderType::Market;
        trigger.quantity = samco_num(o, "quantity");
        trigger.side = order_side_from_str(samco_text(o, "transactionType")).value_or(OrderSide::Buy);
        trigger.product = product_from_broker_str(samco_text(summary, "productType"));
        order.triggers.append(trigger);
        if (!samco_text(o, "rejectReason").isEmpty())
            order.status = QStringLiteral("rejected");
    }
    return order;
}

// What the call for a new trigger order says; `problem` instead when Samco has no such order.
static QJsonObject samco_trigger_terms(const Instrument& listing, const GttOrder& order, QString& problem) {
    const bool pair = order.type == GttOrderType::OCO;
    if (order.triggers.size() != (pair ? 2 : 1)) {
        problem = QStringLiteral("A trigger order has one leg, a pair has two.");
        return {};
    }
    const GttTrigger& first = order.triggers.first();
    const GttTrigger& last = order.triggers.last();
    problem = first.product == ProductType::Intraday
                  ? QStringLiteral("Samco's trigger orders are for CNC and NRML. Use a stop-loss order for MIS.")
                  : samco_trade_problem(listing, first.product);
    if (problem.isEmpty() && (first.side != last.side || first.quantity != last.quantity ||
                              (first.limit_price > 0) != (last.limit_price > 0)))
        problem = QStringLiteral("Both legs of a pair need the same side, quantity and order type at Samco.");
    if (!problem.isEmpty())
        return {};
    const bool limit = first.limit_price > 0;
    QJsonObject terms{{"exchange", listing.exchange},
                      {"symbolName", samco_symbol(listing)},
                      {"transactionType", samco_side(first.side)},
                      {"quantity", QString::number(qRound64(first.quantity))},
                      {"productType", samco_product(first.product)},
                      {"orderType", limit ? "L" : "MKT"},
                      {"marketProtection", ""}}; // its usual 3%
    const auto put = [&](const char* trigger_key, const char* limit_key, const GttTrigger& leg) {
        terms.insert(QLatin1String(trigger_key), tick_price_text(leg.trigger_price, listing.tick_size));
        terms.insert(QLatin1String(limit_key), limit ? tick_price_text(leg.limit_price, listing.tick_size) : QString());
    };
    if (!pair) {
        put("triggerPrice", "limitPrice", first);
        return terms;
    }
    // Whoever sells has the target above the stop.
    const bool target_first = (first.trigger_price > last.trigger_price) == (first.side == OrderSide::Sell);
    put("targetTriggerPrice", "targetLimitPrice", target_first ? first : last);
    put("stoplossTriggerPrice", "stoplossLimitPrice", target_first ? last : first);
    return terms;
}

GttPlaceResponse SamcoBroker::gtt_place(const BrokerCredentials& creds, const GttOrder& order) {
    const auto listing = broker_listing(order.symbol, order.exchange, kSamcoId);
    if (!listing)
        return {false, {}, no_listing_reason(order.symbol, order.exchange, kSamcoId, kSamcoName)};
    QString problem;
    const QJsonObject terms = samco_trigger_terms(*listing, order, problem);
    if (!problem.isEmpty())
        return {false, {}, problem};
    const bool pair = order.type == GttOrderType::OCO;
    const auto answer = ask(creds, "POST", pair ? "/gttoco/addOco" : "/gttoco/addGtt", terms);
    if (!answer.success)
        return {false, {}, answer.error};
    const QString id = samco_text(*answer.data, "gttSummaryId");
    if (id.isEmpty())
        return {false, {}, "Samco gave no number for the trigger order: outcome unknown. Look in its app."};
    return {true, (pair ? kSamcoPair : QString()) + id, {}};
}

ApiResponse<QVector<GttOrder>> SamcoBroker::gtt_list(const BrokerCredentials& creds) {
    QVector<GttOrder> orders;
    for (const QString& list : {QStringLiteral("active"), QStringLiteral("triggered"), QStringLiteral("expired")}) {
        const auto answer = rows(creds, "/gttoco/listGttOco?listType=" + list, "orderDetails");
        if (!answer.success)
            return {false, std::nullopt, answer.error};
        for (const QJsonValue& row : *answer.data)
            orders.append(samco_trigger_order(row.toObject(), list));
    }
    return {true, orders};
}

ApiResponse<GttOrder> SamcoBroker::gtt_get(const BrokerCredentials& creds, const QString& gtt_id) {
    const auto list = gtt_list(creds); // it has no other way
    if (!list.success)
        return {false, std::nullopt, list.error};
    for (const GttOrder& order : *list.data) {
        if (order.gtt_id == gtt_id)
            return {true, order};
    }
    return {false, std::nullopt, "Samco has no trigger order " + gtt_id + '.'};
}

ApiResponse<GttOrder> SamcoBroker::gtt_modify(const BrokerCredentials& creds, const QString& gtt_id,
                                              const GttOrder& updated) {
    const auto listing = broker_listing(updated.symbol, updated.exchange, kSamcoId);
    if (!listing)
        return {false, std::nullopt, no_listing_reason(updated.symbol, updated.exchange, kSamcoId, kSamcoName)};
    const bool pair = gtt_id.startsWith(kSamcoPair);
    if (pair != (updated.type == GttOrderType::OCO))
        return {false, std::nullopt, "A single trigger order cannot become a pair at Samco, nor a pair a single one."};
    QString problem;
    QJsonObject terms = samco_trigger_terms(*listing, updated, problem);
    if (!problem.isEmpty())
        return {false, std::nullopt, problem};
    terms["gttSummaryId"] = gtt_id.section('-', -1).toLongLong();
    const auto answer = ask(creds, "PUT", pair ? "/gttoco/modifyOco" : "/gttoco/modifyGtt", terms);
    if (!answer.success)
        return {false, std::nullopt, answer.error};
    GttOrder order = updated;
    const QString id = samco_text(*answer.data, "gttSummaryId"); // a new one; the old one is gone
    order.gtt_id = id.isEmpty() ? gtt_id : (pair ? kSamcoPair : QString()) + id;
    order.status = QStringLiteral("active");
    return {true, order};
}

ApiResponse<QJsonObject> SamcoBroker::gtt_cancel(const BrokerCredentials& creds, const QString& gtt_id) {
    return ask(creds, "DELETE", gtt_id.startsWith(kSamcoPair) ? "/gttoco/deleteOco" : "/gttoco/deleteGtt",
               {{"gttSummaryId", gtt_id.section('-', -1).toLongLong()}});
}

} // namespace fincept::trading
