// AliceBlueBroker — Alice Blue's ANT API, https://ant.aliceblueonline.com/productdocumentation/
//
// BrokerCredentials: access_token = the day's session, user_id = the client id (the live feed signs in
// with both), additional_data = JSON {token_expires_at}.

#include "trading/brokers/aliceblue/AliceBlueBroker.h"

#include "core/logging/Logger.h"
#include "trading/brokers/BrokerClientOrderId.h"
#include "trading/brokers/BrokerHttp.h"
#include "trading/brokers/BrokerListing.h"
#include "trading/brokers/BrokerTokenUtil.h"
#include "trading/brokers/LostAnswer.h"
#include "trading/brokers/MarketProtection.h"
#include "trading/brokers/angelone/BrokerBars.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QThread>
#include <QUrl>
#include <QUrlQuery>

namespace fincept::trading {
namespace {

constexpr const char* kAliceTag = "AliceBlueBroker";
const QString kAliceId = QStringLiteral("aliceblue");
const QString kAliceName = QStringLiteral("Alice Blue");
const QString kAliceLimits = QStringLiteral("/v1/limits/");
const QString kAlicePlace = QStringLiteral("/v1/orders/placeorder");
constexpr int kAliceTokensPerCall = 100;

double alice_num(const QJsonObject& row, const char* key) {
    return row.value(QLatin1String(key)).toVariant().toDouble(); // some of its numbers are text
}

QString alice_text(const QJsonObject& row, const char* key) {
    return row.value(QLatin1String(key)).toVariant().toString().trimmed();
}

// Its refusals are often nothing but a code ("EC912"). From the table in its documentation:
QString alice_meaning(const QString& code) {
    static const QString kWrongSide = QStringLiteral("The limit price is on the wrong side of the trigger price.");
    static const QString kUnknown = QStringLiteral("The order is not in the order book.");
    static const QHash<QString, QString> kMeanings{
        {"EC003", "An error occurred at Alice Blue. Try again later."},
        {"EC086", "This user may look, but not trade."},
        {"EC087", "Session expired."},
        {"EC088", "The order would have to be cut into too many slices."},
        {"EC092", "Alice Blue does not know this product."},
        {"EC801", "An order on BSE or BFO cannot become a stop-loss order."},
        {"EC819", "Only the trigger price of this order can be changed."},
        {"EC822", kWrongSide},
        {"EC823", kWrongSide},
        {"EC829", "There are no after-market orders for this product."},
        {"EC830", "There are no after-market orders of this type."},
        {"EC831", "There are no after-market orders with this validity."},
        {"EC832", "There are no after-market orders for this segment."},
        {"EC837", "This product does not exist in this segment."},
        {"EC838", "This order type is not allowed."},
        {"EC843", "Only the price and the quantity of this order can be changed."},
        {"EC844", "Only the price and the type of this order can be changed."},
        {"EC848", kWrongSide},
        {"EC849", kWrongSide},
        {"EC852", "This product is not allowed."},
        {"EC855", "This order cannot be changed."},
        {"EC858", "The exchange takes no orders."},
        {"EC865", "Derivatives are not traded as Delivery."},
        {"EC912", "Alice Blue could not place the order."},
        {"EC915", "Alice Blue could not read the order book."},
        {"EC919", "Alice Blue could not read the positions."},
        {"EC921", "Alice Blue could not read the holdings."},
        {"EC924", "Alice Blue could not read the limits."},
        {"EC927", "Alice Blue could not read the trade book."},
        {"EC935", "Alice Blue could not work out the margin."},
        {"EC947", "Alice Blue does not know this instrument."},
        {"EC948", "The quantity is too large."},
        {"EC954", "The quantity is not a multiple of the lot size."},
        {"EC957", "Alice Blue does not accept this price."},
        {"EC958", "The price has to be above zero."},
        {"EC959", "Alice Blue does not accept this trigger price."},
        {"EC960", "The trigger price has to be above zero."},
        {"EC969", "Derivatives do not have this product."},
        {"EC973", kWrongSide},
        {"EC974", kWrongSide},
        {"EC990", "The quantity is not a multiple of the lot size."},
        {"EC992", kUnknown},
        {"EC993", "The order can no longer be changed."},
        {"EC994", kUnknown},
        {"EC996", "An after-market order cannot be an IOC order."},
        {"EC997", kUnknown},
        {"EC999", kUnknown},
    };
    return kMeanings.value(code);
}

QString alice_explained(const QString& message) {
    static const QRegularExpression kCode(QStringLiteral("^(EC\\d{3})\\W*$"));
    const QString code = kCode.match(message).captured(1);
    if (code.isEmpty())
        return message;
    const QString meaning = alice_meaning(code);
    return (meaning.isEmpty() ? QStringLiteral("Alice Blue refused it.") : meaning) + " (" + code + ')';
}

// "status" and "message" in most answers, "stat" and "emsg" in some
bool alice_ok(const BrokerHttpResponse& resp) {
    const QString status = alice_text(resp.json, "status") + alice_text(resp.json, "stat");
    return resp.success && status.compare(QLatin1String("Ok"), Qt::CaseInsensitive) == 0;
}

QString alice_reason(const BrokerHttpResponse& resp) {
    if (resp.status_code == 429)
        return kAliceName + ": too many requests at once. Try again in a minute.";
    for (const char* key : {"emsg", "message"}) {
        if (const QString text = alice_text(resp.json, key); !text.isEmpty())
            return alice_explained(text);
    }
    return resp.error.isEmpty() ? kAliceName + " gave no readable answer: outcome unknown." : resp.error;
}

bool alice_session_over(const QString& reason) {
    static const QRegularExpression kOver(
        QStringLiteral("session\\b.*(expired|invalid)|(expired|invalid)\\b.*session|does not login"),
        QRegularExpression::CaseInsensitiveOption);
    return kOver.match(reason).hasMatch();
}

bool alice_nothing_there(const QString& reason) {
    static const QRegularExpression kNone(QStringLiteral("\\bEC9(16|20|22|26)\\b|(^|: )No \\w+ (found|available)"),
                                          QRegularExpression::CaseInsensitiveOption);
    return kNone.match(reason).hasMatch();
}

bool alice_wrong_product(const QString& reason) {
    static const QRegularExpression kProduct(QStringLiteral("\\bEC(092|837|852|865|969)\\b|'product'"),
                                             QRegularExpression::CaseInsensitiveOption);
    return kProduct.match(reason).hasMatch();
}

// "2025-05-26 14:27:43", "04-03-2026 15:21:01", "16:37:17 25-06-2025", or "15:21:01" for today
QString alice_iso_time(const QString& text) {
    for (const char* format : {"yyyy-MM-dd HH:mm:ss", "dd-MM-yyyy HH:mm:ss", "HH:mm:ss dd-MM-yyyy"}) {
        if (const QString time = ist_iso_time(text, QLatin1String(format)); !time.isEmpty())
            return time;
    }
    const QString today = QDateTime::currentDateTimeUtc().toTimeZone(ist_zone()).date().toString(Qt::ISODate);
    return ist_iso_time(today + ' ' + text, QStringLiteral("yyyy-MM-dd HH:mm:ss"));
}

bool alice_is_contract(const Instrument& listing) {
    return listing.instrument_type == InstrumentType::FUT || listing.instrument_type == InstrumentType::CE ||
           listing.instrument_type == InstrumentType::PE;
}

// Its words for a product, the likelier one first. The documentation has none for a contract that is
// carried overnight: other clients send NRML, one of its own examples says LONGTERM.
QStringList alice_products(ProductType product, const Instrument& listing) {
    if (listing.instrument_type == InstrumentType::INDEX)
        return {};
    const bool contract = alice_is_contract(listing);
    switch (product) {
        case ProductType::Intraday:
            return {QStringLiteral("INTRADAY")};
        case ProductType::Delivery:
            return contract ? QStringList() : QStringList{QStringLiteral("LONGTERM")};
        case ProductType::MTF:
            return contract ? QStringList() : QStringList{QStringLiteral("MTF")};
        case ProductType::Margin:
            return contract ? QStringList{QStringLiteral("NRML"), QStringLiteral("LONGTERM")} : QStringList();
        case ProductType::CoverOrder:
        case ProductType::BracketOrder:
            break;
    }
    return {};
}

QString alice_no_product(const Instrument& listing) {
    if (listing.instrument_type == InstrumentType::INDEX)
        return listing.symbol + QStringLiteral(" is an index. Trade its futures or options.");
    return alice_is_contract(listing)
               ? QStringLiteral("Alice Blue trades derivatives as Intraday (MIS) or Margin (NRML) only.")
               : QStringLiteral("Alice Blue trades shares as Intraday (MIS), Delivery (CNC) or MTF only.");
}

QString alice_side(OrderSide side) {
    return side == OrderSide::Buy ? QStringLiteral("BUY") : QStringLiteral("SELL");
}

double alice_price(double price, const Instrument& listing) {
    return tick_price_text(price, listing.tick_size).toDouble();
}

QJsonObject alice_type_and_prices(const Instrument& listing, OrderType type, double price, double stop_price) {
    const bool stop = type == OrderType::StopLoss || type == OrderType::StopLossLimit;
    const bool limit = type == OrderType::Limit || type == OrderType::StopLossLimit;
    return {{"orderType", stop ? (limit ? "SL" : "SLM") : (limit ? "LIMIT" : "MARKET")},
            {"price", limit ? alice_price(price, listing) : 0.0},
            {"slTriggerPrice", stop ? alice_price(stop_price, listing) : 0.0}};
}

QJsonObject alice_order_terms(const Instrument& listing, const UnifiedOrder& order) {
    QJsonObject terms = alice_type_and_prices(listing, order.order_type, order.price, order.stop_price);
    terms["exchange"] = listing.brexchange;
    terms["instrumentId"] = QString::number(listing.instrument_token);
    terms["transactionType"] = alice_side(order.side);
    terms["quantity"] = qRound64(order.quantity);
    terms["orderComplexity"] = order.amo ? "AMO" : "REGULAR";
    terms["validity"] = order.validity.isEmpty() ? QStringLiteral("DAY") : order.validity.toUpper();
    return terms;
}

QString alice_order_state(const QJsonObject& order) {
    static const QHash<QString, QString> kOwnWords{
        {"after market order req received", "pending"},
        {"modify after market order req received", "pending"},
        {"cancelled after market order", "cancelled"},
    };
    const QString word = alice_text(order, "orderStatus").toLower();
    const QString state = kOwnWords.value(word, order_state(word));
    return state == QLatin1String("open") && alice_num(order, "filledQuantity") > 0 ? QStringLiteral("partial") : state;
}

// A contract that is carried is NRML in the app, whatever it is called there.
QString alice_app_product(const QJsonObject& row, const QString& exchange) {
    const QString word = alice_text(row, "product");
    const bool shares = exchange == QLatin1String("NSE") || exchange == QLatin1String("BSE");
    return !shares && product_from_broker_str(word) == ProductType::Delivery ? QStringLiteral("NRML") : word;
}

ListingName alice_app_name(const QJsonObject& row) {
    return app_name(alice_text(row, "tradingSymbol"), alice_text(row, "exchange"), kAliceId,
                    alice_text(row, "instrumentId").toLongLong());
}

// The exchange of a price call: an index is "NSE::index" there.
QString alice_price_exchange(const Instrument& listing) {
    const QString exchange = listing.brexchange.toUpper();
    return listing.instrument_type == InstrumentType::INDEX ? exchange + "::index" : exchange;
}

QString alice_price_key(const QString& exchange, const QString& token) {
    return exchange.section(QLatin1String("::"), 0, 0) + '|' + token;
}

} // namespace

QMap<QString, QString> AliceBlueBroker::auth_headers(const BrokerCredentials& creds) const {
    return {{"Authorization", "Bearer " + creds.access_token}};
}

ApiResponse<QJsonArray> AliceBlueBroker::ask(const BrokerCredentials& creds, const QString& path,
                                             const QJsonValue& body) const {
    const QString url = QLatin1String(base_url()) + path;
    const QByteArray bytes = (body.isArray() ? QJsonDocument(body.toArray()) : QJsonDocument(body.toObject()))
                                 .toJson(QJsonDocument::Compact);
    const auto send = [&] {
        auto& http = BrokerHttp::instance();
        return body.isNull() ? http.get(url, auth_headers(creds))
                             : http.send("POST", url, bytes, "application/json", auth_headers(creds));
    };
    BrokerHttpResponse resp = send();
    for (int pause = 1; resp.status_code == 429 && pause <= 2; ++pause) { // turned away, not carried out
        QThread::sleep(pause);
        resp = send();
    }
    if (alice_ok(resp))
        return {true, resp.json.value("result").toArray()};
    // "Forbidden" may be about this one thing; an account that may not see its own limits has no session.
    const QString reason = alice_reason(resp);
    const bool over =
        resp.status_code == 401 || (resp.status_code == 403 && path == kAliceLimits) || alice_session_over(reason);
    return {false, std::nullopt, over ? "[TOKEN_EXPIRED] " + reason : http_failure(resp, reason)};
}

ApiResponse<QJsonArray> AliceBlueBroker::rows(const BrokerCredentials& creds, const QString& path) const {
    const auto answer = ask(creds, path);
    return answer.success || !alice_nothing_there(answer.error) ? answer : ApiResponse<QJsonArray>{true, QJsonArray()};
}

ApiResponse<QJsonObject> AliceBlueBroker::ask_about_order(const BrokerCredentials& creds, const QString& path,
                                                          const QJsonValue& body) const {
    const auto answer = ask(creds, path, body);
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    const QJsonObject entry = answer.data->at(0).toObject();
    const QString status = alice_text(entry, "status").toLower();
    if (status.isEmpty() || status == QLatin1String("ok") || status == QLatin1String("success"))
        return {true, entry};
    const QString why = alice_explained(alice_text(entry, "message"));
    return {false, std::nullopt, why.isEmpty() ? QStringLiteral("Alice Blue refused it.") : why};
}

ApiResponse<QJsonObject> AliceBlueBroker::ask_in_product(const BrokerCredentials& creds, const QString& path,
                                                         QJsonObject terms, const QStringList& products) const {
    ApiResponse<QJsonObject> answer;
    for (const QString& product : products) {
        terms["product"] = product;
        answer = ask_about_order(creds, path, path == kAlicePlace ? QJsonValue(QJsonArray{terms}) : QJsonValue(terms));
        if (answer.success || !alice_wrong_product(answer.error))
            break;
    }
    return answer;
}

// ── Session ─────────────────────────────────────────────────────────────────

TokenExchangeResponse AliceBlueBroker::exchange_token(const QString& api_key, const QString& api_secret,
                                                      const QString& auth_code) {
    // "https://…/?authCode=…&userId=…", or the code alone
    const QUrlQuery address(QUrl(auth_code.trimmed()));
    const bool pasted = address.hasQueryItem("authCode");
    const QString code = pasted ? address.queryItemValue("authCode", QUrl::FullyDecoded) : auth_code.trimmed();
    const QString user =
        address.hasQueryItem("userId") ? address.queryItemValue("userId", QUrl::FullyDecoded) : api_key.trimmed();
    const QByteArray checksum =
        QCryptographicHash::hash((user + code + api_secret.trimmed()).toUtf8(), QCryptographicHash::Sha256).toHex();
    const auto resp = BrokerHttp::instance().post_json(QLatin1String(base_url()) + "/v1/vendor/getUserDetails",
                                                       {{"checkSum", QString::fromLatin1(checksum)}});
    BrokerCredentials session;
    session.access_token = resp.json.value("userSession").toString();
    if (session.access_token.isEmpty()) {
        const QString reason = alice_reason(resp);
        LOG_ERROR(kAliceTag, logf("Broker sign-in failed", {{"broker", kAliceId}, {"error", reason}}));
        return {.success = false,
                .error = reason + QStringLiteral(" A code works once: sign in again at "
                                                 "ant.aliceblueonline.com/?appcode=(your app code) and paste the "
                                                 "address it ends at.")};
    }
    const QString client = resp.json.value("clientId").toString();
    LOG_INFO(kAliceTag, logf("Broker sign-in succeeded", {{"broker", kAliceId}, {"account", log_mask(client)}}));

    // The live feed lets nobody in before this.
    const QJsonObject feed{{"source", "API"}, {"userId", client}};
    ask(session, "/v1/profile/invalidateWsSess", feed); // that of an earlier sign-in, if there is one
    if (const auto opened = ask(session, "/v1/profile/createWsSess", feed); !opened.success)
        LOG_WARN(kAliceTag, logf("No session for the live feed", {{"broker", kAliceId}, {"error", opened.error}}));
    return {.success = true,
            .access_token = session.access_token,
            .user_id = client,
            .additional_data = with_token_expiry({}, next_ist_flush_epoch(6, 0))};
}

// ── Orders ──────────────────────────────────────────────────────────────────

OrderPlaceResponse AliceBlueBroker::place_order(const BrokerCredentials& creds, const UnifiedOrder& order) {
    const auto listing = broker_listing(order.symbol, order.exchange, kAliceId);
    if (!listing)
        return {false, {}, no_listing_reason(order.symbol, order.exchange, kAliceId, kAliceName)};
    const QStringList products = alice_products(order.product_type, *listing);
    if (products.isEmpty())
        return {false, {}, alice_no_product(*listing)};
    const QString tag = client_order_ref_for(order, 20);
    QJsonObject terms = alice_order_terms(*listing, order);
    const QString validity = terms.value("validity").toString();
    if (validity != QLatin1String("DAY") && validity != QLatin1String("IOC"))
        return {false, {}, "Alice Blue takes DAY and IOC orders, not " + validity + '.'};
    terms["orderTag"] = tag;
    terms["slLegPrice"] = 0;
    terms["targetLegPrice"] = 0;
    terms["disclosedQuantity"] = 0;
    terms["marketProtectionPercent"] = "";
    terms["trailingSlAmount"] = "";

    const auto answer = ask_in_product(creds, kAlicePlace, terms, products);
    QString order_id = alice_text(answer.data.value_or(QJsonObject()), "brokerOrderId");
    // No answer in time says nothing about the order: look whether it is there.
    if (order_id.isEmpty() && (answer.success || answer_lost(answer.error))) {
        const QJsonArray book = rows(creds, "/v1/orders/book").data.value_or(QJsonArray());
        for (const QJsonValue& row : book) {
            if (alice_text(row.toObject(), "orderTag") == tag)
                order_id = alice_text(row.toObject(), "brokerOrderId");
        }
    }
    if (order_id.isEmpty())
        return {false,
                {},
                answer.success ? "Alice Blue gave no number for the order: outcome unknown. Look in the order book."
                               : answer.error};
    return {true, order_id};
}

OrderPlaceResponse AliceBlueBroker::change_order(const BrokerCredentials& creds, const OrderChange& change) {
    const auto refuse = [&change](const QString& why) { return OrderPlaceResponse{false, change.now.order_id, why}; };
    const auto listing = broker_listing(change.now.symbol, change.now.exchange, kAliceId);
    if (!listing)
        return refuse(no_listing_reason(change.now.symbol, change.now.exchange, kAliceId, kAliceName));
    // It wants a quantity with every change; whether of the whole order or its open part, it does not say.
    if (change.now.filled_qty > 0)
        return refuse("This order is partly filled. Cancel what is left of it and place a new one.");
    QJsonObject terms = alice_type_and_prices(*listing, change.type, change.price, change.stop_price);
    terms["brokerOrderId"] = change.now.order_id;
    terms["quantity"] = qRound64(change.quantity);
    terms["validity"] = "DAY"; // an IOC order does not rest
    terms["slLegPrice"] = 0;
    terms["targetLegPrice"] = 0;
    terms["disclosedQuantity"] = 0;
    terms["marketProtectionPercent"] = "";
    terms["trailingSlAmount"] = 0;
    const auto answer = ask_about_order(creds, "/v1/orders/modify", terms);
    if (!answer.success)
        return refuse(answer.error);
    const QString order_id = alice_text(*answer.data, "brokerOrderId");
    return {true, order_id.isEmpty() ? change.now.order_id : order_id};
}

ApiResponse<QJsonObject> AliceBlueBroker::cancel_order(const BrokerCredentials& creds, const QString& order_id) {
    return ask_about_order(creds, "/v1/orders/cancel", QJsonObject{{"brokerOrderId", order_id}});
}

ApiResponse<QVector<BrokerOrderInfo>> AliceBlueBroker::get_orders(const BrokerCredentials& creds) {
    const auto book = rows(creds, "/v1/orders/book");
    if (!book.success)
        return {false, std::nullopt, book.error};
    QVector<BrokerOrderInfo> orders;
    for (const QJsonValue& row : *book.data) {
        const QJsonObject o = row.toObject();
        const ListingName name = alice_app_name(o);
        const QString type = alice_text(o, "orderType");
        const auto known_type = order_type_from_str(type);
        BrokerOrderInfo info;
        info.order_id = alice_text(o, "brokerOrderId");
        info.exchange_order_id = alice_text(o, "exchangeOrderId");
        info.symbol = name.symbol;
        info.exchange = name.exchange;
        info.side = alice_text(o, "transactionType").toLower();
        info.order_type = known_type ? QLatin1String(order_type_str(*known_type)) : type;
        info.product_type = alice_app_product(o, name.exchange);
        info.quantity = alice_num(o, "quantity");
        info.price = alice_num(o, "price");
        info.trigger_price = info.stop_price = alice_num(o, "slTriggerPrice");
        info.filled_qty = alice_num(o, "filledQuantity");
        info.avg_price = alice_num(o, "averageTradedPrice");
        info.status = alice_order_state(o);
        info.timestamp = alice_iso_time(alice_text(o, "orderTime"));
        info.message = alice_text(o, "rejectionReason");
        orders.append(info);
    }
    return {true, orders};
}

ApiResponse<QVector<BrokerFill>> AliceBlueBroker::get_fills(const BrokerCredentials& creds) {
    const auto book = rows(creds, "/v1/orders/trades");
    if (!book.success)
        return {false, std::nullopt, book.error};
    QVector<BrokerFill> fills;
    for (const QJsonValue& row : *book.data) {
        const QJsonObject t = row.toObject();
        const auto side = order_side_from_str(alice_text(t, "transactionType"));
        if (!side)
            continue;
        const ListingName name = alice_app_name(t);
        BrokerFill fill;
        fill.fill_id = alice_text(t, "exchangeTradeId");
        fill.order_id = alice_text(t, "brokerOrderId");
        fill.symbol = name.symbol;
        fill.exchange = name.exchange;
        fill.product_type = alice_app_product(t, name.exchange);
        fill.side = *side;
        fill.quantity = alice_num(t, "filledQuantity");
        fill.price = alice_num(t, "tradedPrice");
        fill.timestamp = alice_iso_time(alice_text(t, "fillTimestamp"));
        fills.append(fill);
    }
    return {true, fills};
}

// ── Portfolio ───────────────────────────────────────────────────────────────

ApiResponse<QVector<BrokerPosition>> AliceBlueBroker::get_positions(const BrokerCredentials& creds) {
    const auto list = rows(creds, "/v1/positions");
    if (!list.success)
        return {false, std::nullopt, list.error};
    QVector<QJsonObject> held;
    Tokens tokens;
    for (const QJsonValue& row : *list.data) {
        const QJsonObject o = row.toObject();
        if (alice_num(o, "netQuantity") == 0 && alice_num(o, "realizedPnl") == 0)
            continue;
        held.append(o);
        tokens[alice_text(o, "exchange").toUpper()].append(alice_text(o, "instrumentId"));
    }
    // It gives no last prices with them. Without one a position shows what was booked, and no price.
    const auto last = prices(creds, tokens);
    if (!last.success)
        LOG_WARN(kAliceTag, logf("No last prices for the positions", {{"broker", kAliceId}, {"error", last.error}}));

    QVector<BrokerPosition> positions;
    for (const QJsonObject& o : std::as_const(held)) {
        const QJsonObject price =
            last.data.value_or(QHash<QString, QJsonObject>())
                .value(alice_price_key(alice_text(o, "exchange").toUpper(), alice_text(o, "instrumentId")));
        const ListingName name = alice_app_name(o);
        BrokerPosition p;
        p.symbol = name.symbol;
        p.exchange = name.exchange;
        p.product_type = alice_app_product(o, name.exchange);
        p.quantity = alice_num(o, "netQuantity");
        p.side = p.quantity > 0 ? "LONG" : p.quantity < 0 ? "SHORT" : "";
        p.avg_price = alice_num(o, "netAveragePrice");
        p.ltp = alice_num(price, "ltp");
        p.pnl = alice_num(o, "realizedPnl");
        // A commodity is counted in lots, and a lot is worth so many times its price.
        const double worth = p.multiplier = std::max(1.0, alice_num(o, "multiplier"));
        const bool priced = p.quantity == 0 || p.ltp > 0;
        if (p.quantity != 0 && p.ltp > 0 && p.avg_price > 0) {
            p.pnl += (p.ltp - p.avg_price) * p.quantity * worth;
            p.pnl_pct = (p.ltp - p.avg_price) / p.avg_price * (p.quantity > 0 ? 100.0 : -100.0);
        }
        const double carried = alice_num(o, "overnightQuantity");
        const double before = price.isEmpty() ? alice_num(o, "previousDayClose") : alice_num(price, "close");
        if (priced && (carried == 0 || before > 0))
            p.day_pnl = worth * day_result(alice_num(o, "dayBuyQuantity") * alice_num(o, "dayBuyPrice"),
                                           alice_num(o, "daySellQuantity") * alice_num(o, "daySellPrice"), p.quantity,
                                           p.ltp, carried, before);
        positions.append(p);
    }
    return {true, positions};
}

ApiResponse<QVector<BrokerHolding>> AliceBlueBroker::get_holdings(const BrokerCredentials& creds) {
    QVector<BrokerHolding> holdings;
    for (const QString& product : {QStringLiteral("CNC"), QStringLiteral("MTF")}) {
        const auto list = rows(creds, "/v1/holdings/" + product);
        if (!list.success && product == QLatin1String("CNC"))
            return {false, std::nullopt, list.error};
        if (!list.success) // few accounts have the facility
            LOG_WARN(kAliceTag, logf("No MTF holdings", {{"broker", kAliceId}, {"error", list.error}}));
        for (const QJsonValue& row : list.data.value_or(QJsonArray())) {
            const QJsonObject o = row.toObject();
            const bool nse = !alice_text(o, "nseTradingSymbol").isEmpty();
            const ListingName name =
                app_name(alice_text(o, nse ? "nseTradingSymbol" : "bseTradingSymbol"), nse ? "NSE" : "BSE", kAliceId,
                         alice_text(o, nse ? "nseInstrumentId" : "bseInstrumentId").toLongLong());
            BrokerHolding h;
            h.symbol = name.symbol;
            h.exchange = name.exchange;
            // The total is not always filled in; pledged shares are counted apart. Whether today's sales are
            // still in it, its documentation leaves open.
            h.quantity = alice_num(o, "totalQuantity");
            if (h.quantity == 0)
                h.quantity = alice_num(o, "dpQuantity") + alice_num(o, "t1Quantity");
            if (h.quantity == 0)
                h.quantity = alice_num(o, "collateralQuantity");
            if (h.quantity == 0) // sold
                continue;
            h.avg_price = alice_num(o, "averageTradedPrice");
            h.ltp = alice_num(o, "ltp");
            h.prev_close = alice_num(o, "previousDayClose");
            h.invested_value = h.quantity * h.avg_price;
            h.current_value = h.quantity * h.ltp;
            if (h.ltp > 0 && h.invested_value > 0) { // shares that were given have no cost price
                h.pnl = h.current_value - h.invested_value;
                h.pnl_pct = h.pnl / h.invested_value * 100.0;
            }
            holdings.append(h);
        }
    }
    return {true, holdings};
}

ApiResponse<BrokerFunds> AliceBlueBroker::get_funds(const BrokerCredentials& creds) {
    const auto answer = ask(creds, kAliceLimits);
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    if (answer.data->isEmpty())
        return {false, std::nullopt, "Alice Blue gave no limits."};
    const QJsonObject o = answer.data->at(0).toObject();
    BrokerFunds funds;
    funds.used_margin = alice_num(o, "utilizedMargin");
    funds.collateral = alice_num(o, "collateralMargin");
    // "Maximum limit available for trading": zero as well where it is not filled in
    funds.available_balance = alice_num(o, "tradingLimit");
    if (funds.available_balance == 0)
        funds.available_balance = alice_num(o, "openingCashLimit") + alice_num(o, "intradayPayin") +
                                  alice_num(o, "adhocMargin") + funds.collateral - funds.used_margin -
                                  alice_num(o, "blockedForPayout");
    funds.total_balance = funds.available_balance + funds.used_margin;
    funds.raw_data = o;
    return {true, funds};
}

// ── Prices ──────────────────────────────────────────────────────────────────

ApiResponse<QHash<QString, QJsonObject>> AliceBlueBroker::prices(const BrokerCredentials& creds,
                                                                 const Tokens& tokens) const {
    QHash<QString, QJsonObject> found;
    QString error;
    // Each exchange by itself: one that it has no prices of must not cost the others theirs.
    const auto fetch = [&](const QString& exchange, const QStringList& wanted) {
        for (qsizetype at = 0; at < wanted.size(); at += kAliceTokensPerCall) {
            QJsonArray list;
            for (const QString& token : wanted.mid(at, kAliceTokensPerCall))
                list.append(QJsonObject{{"exchange", exchange}, {"token", token}});
            const auto answer = ask(creds, "/ChartAPIService/chart/get/multi/ohlc", list);
            if (!answer.success)
                error = answer.error;
            for (const QJsonValue& row : answer.data.value_or(QJsonArray())) {
                const QJsonObject o = row.toObject();
                if (alice_num(o, "ltp") > 0)
                    found.insert(alice_price_key(exchange, alice_text(o, "tk")), o);
            }
        }
    };
    for (auto it = tokens.cbegin(); it != tokens.cend(); ++it) {
        fetch(it.key(), it.value());
        const QString plain = it.key().section(QLatin1String("::"), 0, 0);
        if (plain == it.key())
            continue;
        // "::index" is how its history names an index; for its prices the documentation is silent.
        QStringList missing = it.value();
        missing.removeIf([&](const QString& token) { return found.contains(alice_price_key(plain, token)); });
        fetch(plain, missing);
    }
    if (found.isEmpty() && !error.isEmpty())
        return {false, std::nullopt, error};
    return {true, found};
}

ApiResponse<QVector<BrokerQuote>> AliceBlueBroker::get_quotes(const BrokerCredentials& creds,
                                                              const QVector<QString>& symbols) {
    const QVector<QuoteTarget> targets = quote_targets(symbols, kAliceId);
    Tokens tokens;
    for (const QuoteTarget& t : targets)
        tokens[alice_price_exchange(t.listing)].append(QString::number(t.listing.instrument_token));
    const auto found = prices(creds, tokens);
    if (!found.success)
        return {false, std::nullopt, found.error};
    QVector<BrokerQuote> quotes;
    for (const QuoteTarget& t : targets) {
        const QJsonObject o = found.data->value(
            alice_price_key(alice_price_exchange(t.listing), QString::number(t.listing.instrument_token)));
        if (o.isEmpty())
            continue;
        BrokerQuote quote;
        quote.ltp = alice_num(o, "ltp");
        quote.open = alice_num(o, "open");
        quote.high = alice_num(o, "high");
        quote.low = alice_num(o, "low");
        quote.close = alice_num(o, "close"); // of the previous session
        quote.volume = alice_num(o, "volume");
        quote.oi = qRound64(alice_num(o, "oi"));
        if (const double before = alice_num(o, "poi"); before > 0)
            quote.oi_change_pct = (alice_num(o, "oi") - before) / before * 100.0;
        quotes.append(t.named(quote));
    }
    return {true, quotes};
}

ApiResponse<QVector<BrokerCandle>> AliceBlueBroker::get_history(const BrokerCredentials& creds, const QString& symbol,
                                                                const QString& resolution, const QString& from_date,
                                                                const QString& to_date) {
    // Bars of a minute and of a day are all it has. An answer holds 8,191 of them at most, and one
    // over three calendar years leaves the middle one out without a word.
    static const QHash<QString, int> kShares{{"1", 28}, {"D", 365}};
    static const QHash<QString, int> kLongDays{{"1", 10}, {"D", 365}}; // commodities, currencies
    const auto listing = broker_listing(symbol, {}, kAliceId);
    if (!listing)
        return {false, std::nullopt, no_listing_reason(symbol, {}, kAliceId, kAliceName)};
    const bool shares = day_opens_at(listing->exchange) == day_opens_at(QStringLiteral("NSE"));

    const auto fetch = [&](const QString& size, const QDateTime& from, const QDateTime& to,
                           QVector<BrokerCandle>& bars) -> QString {
        const bool days = size == QLatin1String("D");
        // It finds no daily bars for a time within a day.
        const QDateTime until = days ? QDateTime(to.date().addDays(1), QTime(5, 30), ist_zone()) : to;
        const auto answer = ask(creds, "/ChartAPIService/api/chart/history",
                                QJsonObject{{"token", QString::number(listing->instrument_token)},
                                            {"exchange", alice_price_exchange(*listing)},
                                            {"resolution", size},
                                            {"from", QString::number(from.toMSecsSinceEpoch())},
                                            {"to", QString::number(until.toMSecsSinceEpoch())}});
        if (!answer.success)
            return alice_nothing_there(answer.error) ? QString() : answer.error;
        for (const QJsonValue& row : *answer.data) {
            const QJsonObject o = row.toObject();
            const QString time = alice_text(o, "time"); // of a bar's end: "2026-05-19 09:15:59"
            const QDate date = QDate::fromString(time.left(10), Qt::ISODate);
            const QTime minute = days ? QTime(0, 0) : QTime::fromString(time.mid(11, 5), QStringLiteral("HH:mm"));
            const QDateTime start(date, minute, ist_zone());
            if (!start.isValid() || !minute.isValid() || start > to)
                continue;
            bars.append({start.toMSecsSinceEpoch(), alice_num(o, "open"), alice_num(o, "high"), alice_num(o, "low"),
                         alice_num(o, "close"), alice_num(o, "volume")});
        }
        return {};
    };
    return fetch_bars({kAliceName, resolution, from_date, to_date, listing->exchange}, shares ? kShares : kLongDays,
                      fetch);
}

// ── Margin calculator ───────────────────────────────────────────────────────

ApiResponse<OrderMargin> AliceBlueBroker::get_order_margins(const BrokerCredentials& creds, const UnifiedOrder& order) {
    const auto listing = broker_listing(order.symbol, order.exchange, kAliceId);
    if (!listing)
        return {false, std::nullopt, no_listing_reason(order.symbol, order.exchange, kAliceId, kAliceName)};
    const QStringList products = alice_products(order.product_type, *listing);
    if (products.isEmpty())
        return {false, std::nullopt, alice_no_product(*listing)};
    const auto answer = ask_in_product(creds, "/v1/orders/checkMargin", alice_order_terms(*listing, order), products);
    if (!answer.success)
        return {false, std::nullopt, answer.error};
    OrderMargin margin;
    margin.symbol = order.symbol;
    margin.exchange = order.exchange;
    margin.side = alice_side(order.side);
    margin.quantity = order.quantity;
    margin.price = order.price;
    margin.total = alice_num(*answer.data, "currentOrderMargin");
    if (margin.total > 0)
        margin.leverage = order.price * order.quantity / margin.total;
    return {true, margin};
}

// ── Trigger orders ──────────────────────────────────────────────────────────

ApiResponse<QJsonObject> AliceBlueBroker::trigger_terms(const BrokerCredentials& creds, const Instrument& listing,
                                                        const GttOrder& order) const {
    if (order.type == GttOrderType::OCO || order.triggers.size() != 1)
        return {false, std::nullopt, "Alice Blue's API has no pairs of a stop and a target."};
    const GttTrigger& trigger = order.triggers.first();
    if (trigger.product == ProductType::Intraday)
        return {false, std::nullopt,
                "An intraday trigger order would still be waiting at Alice Blue the next day. Use a stop-loss order."};
    if (alice_products(trigger.product, listing).isEmpty())
        return {false, std::nullopt, alice_no_product(listing)};
    // It has to be told from which side the price will come.
    double last = order.last_price;
    if (!(last > 0)) {
        const QString token = QString::number(listing.instrument_token);
        const auto price = prices(creds, {{alice_price_exchange(listing), {token}}});
        last = alice_num(
            price.data.value_or(QHash<QString, QJsonObject>()).value(alice_price_key(listing.brexchange, token)),
            "ltp");
    }
    if (!(last > 0))
        return {false, std::nullopt, "There is no last price of " + listing.symbol + " to set the trigger order by."};
    const bool limit = trigger.limit_price > 0;
    return {true, QJsonObject{{"tradingSymbol", listing.brsymbol},
                              {"exchange", listing.brexchange},
                              {"instrumentId", QString::number(listing.instrument_token)},
                              {"transactionType", alice_side(trigger.side)},
                              {"orderType", limit ? "LIMIT" : "MARKET"},
                              {"orderComplexity", "REGULAR"},
                              {"validity", "GTT"},
                              {"quantity", qRound64(trigger.quantity)},
                              {"price", limit ? alice_price(trigger.limit_price, listing) : 0.0},
                              {"gttType", trigger.trigger_price > last ? "LTP_A_O" : "LTP_B_O"}, // above, below
                              {"gttValue", tick_price_text(trigger.trigger_price, listing.tick_size)}}};
}

GttPlaceResponse AliceBlueBroker::gtt_place(const BrokerCredentials& creds, const GttOrder& order) {
    const auto listing = broker_listing(order.symbol, order.exchange, kAliceId);
    if (!listing)
        return {false, {}, no_listing_reason(order.symbol, order.exchange, kAliceId, kAliceName)};
    const auto terms = trigger_terms(creds, *listing, order);
    if (!terms.success)
        return {false, {}, terms.error};
    const auto answer = ask_in_product(creds, "/v1/orders/gtt/execute", *terms.data,
                                       alice_products(order.triggers.first().product, *listing));
    if (!answer.success)
        return {false, {}, answer.error};
    const QString id = alice_text(*answer.data, "orderNo");
    if (id.isEmpty())
        return {false, {}, "Alice Blue gave no number for the trigger order: outcome unknown. Look in its app."};
    return {true, id, {}};
}

ApiResponse<QVector<GttOrder>> AliceBlueBroker::gtt_list(const BrokerCredentials& creds) {
    const auto list = rows(creds, "/v1/orders/gtt/orderbook");
    if (!list.success)
        return {false, std::nullopt, list.error};
    QVector<GttOrder> orders;
    for (const QJsonValue& row : *list.data) {
        const QJsonObject o = row.toObject();
        const ListingName name = app_name(alice_text(o, "tradingSymbol"), alice_text(o, "exchange"), kAliceId,
                                          alice_text(o, "token").toLongLong());
        GttTrigger trigger;
        trigger.trigger_price = alice_num(o, "gttValue");
        trigger.limit_price = alice_num(o, "price");
        trigger.quantity = alice_num(o, "qty");
        trigger.side = order_side_from_str(alice_text(o, "transType")).value_or(OrderSide::Buy);
        trigger.order_type = trigger.limit_price > 0 ? OrderType::Limit : OrderType::Market;
        trigger.product = product_from_broker_str(alice_app_product(o, name.exchange));
        GttOrder order;
        order.gtt_id = alice_text(o, "orderNo");
        order.symbol = name.symbol;
        order.exchange = name.exchange;
        order.status = QStringLiteral("active"); // it lists those that wait
        order.created_at = alice_iso_time(alice_text(o, "orderTime"));
        order.triggers = {trigger};
        orders.append(order);
    }
    return {true, orders};
}

ApiResponse<GttOrder> AliceBlueBroker::gtt_get(const BrokerCredentials& creds, const QString& gtt_id) {
    const auto list = gtt_list(creds); // it has no other way
    if (!list.success)
        return {false, std::nullopt, list.error};
    for (const GttOrder& order : *list.data) {
        if (order.gtt_id == gtt_id)
            return {true, order};
    }
    return {false, std::nullopt, "No trigger order " + gtt_id + " is waiting at Alice Blue."};
}

ApiResponse<GttOrder> AliceBlueBroker::gtt_modify(const BrokerCredentials& creds, const QString& gtt_id,
                                                  const GttOrder& updated) {
    const auto now = gtt_get(creds, gtt_id);
    if (!now.success || !now.data)
        return now;
    const auto listing = broker_listing(updated.symbol, updated.exchange, kAliceId);
    if (!listing)
        return {false, std::nullopt, no_listing_reason(updated.symbol, updated.exchange, kAliceId, kAliceName)};
    auto terms = trigger_terms(creds, *listing, updated);
    if (!terms.success || !terms.data)
        return {false, std::nullopt, terms.error};
    const GttTrigger& trigger = updated.triggers.first();
    if (now.data->symbol != listing->symbol || now.data->exchange != listing->exchange ||
        now.data->triggers.first().side != trigger.side)
        return {false, std::nullopt,
                "Alice Blue changes the prices and the quantity of a trigger order, nothing else."};
    terms.data->remove("transactionType");
    terms.data->insert("brokerOrderId", gtt_id);
    const auto answer =
        ask_in_product(creds, "/v1/orders/gtt/modify", *terms.data, alice_products(trigger.product, *listing));
    if (!answer.success)
        return {false, std::nullopt, answer.error};
    GttOrder order = updated;
    order.gtt_id = gtt_id;
    order.status = now.data->status;
    order.created_at = now.data->created_at;
    return {true, order};
}

ApiResponse<QJsonObject> AliceBlueBroker::gtt_cancel(const BrokerCredentials& creds, const QString& gtt_id) {
    return ask_about_order(creds, "/v1/orders/gtt/cancel", QJsonObject{{"brokerOrderId", gtt_id}});
}

} // namespace fincept::trading
