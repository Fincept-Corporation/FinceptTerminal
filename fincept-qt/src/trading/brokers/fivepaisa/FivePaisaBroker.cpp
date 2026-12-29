#include "trading/brokers/fivepaisa/FivePaisaBroker.h"

#include "core/logging/Logger.h"
#include "trading/brokers/BrokerClientOrderId.h"
#include "trading/brokers/BrokerHttp.h"
#include "trading/brokers/BrokerListing.h"
#include "trading/brokers/BrokerTokenUtil.h"
#include "trading/brokers/LostAnswer.h"
#include "trading/brokers/MarketProtection.h"
#include "trading/brokers/TotpEntry.h"
#include "trading/brokers/angelone/BrokerBars.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QUrl>

#include <algorithm>

namespace fincept::trading {
namespace {

constexpr const char* kFpTag = "FivePaisaBroker";
const QString kFpId = QStringLiteral("fivepaisa");
const QString kFpName = QStringLiteral("5paisa");
const QString kFpSignedOut = QStringLiteral("[TOKEN_EXPIRED] The 5paisa session has ended, sign in again.");

QString fp_text(const QJsonObject& row, const char* key) {
    return row.value(QLatin1String(key)).toVariant().toString().trimmed();
}

double fp_num(const QJsonObject& row, const char* key) {
    return row.value(QLatin1String(key)).toVariant().toDouble();
}

// `key`, or what the same field is called in another version of the answer
double fp_either(const QJsonObject& row, const char* key, const char* other) {
    return fp_num(row, row.contains(QLatin1String(key)) ? key : other);
}

bool fp_yes(const QJsonObject& row, const char* key) {
    return fp_text(row, key) == QLatin1String("Y");
}

// Of "app key:::user id:::client code" and "e-mail:::PIN:::TOTP"
QString fp_part(const QString& packed, int index) {
    return packed.section(QStringLiteral(":::"), index, index).trimmed();
}

// "NC": the exchange and the segment by which it knows shares of NSE; empty for what it has not.
QString fp_market(const QString& exchange) {
    static const QHash<QString, QString> kMarkets{
        {"NSE", "NC"}, {"NSE_INDEX", "NC"}, {"NFO", "ND"}, {"CDS", "NU"}, {"MCX", "MD"},
        {"BSE", "BC"}, {"BSE_INDEX", "BC"}, {"BFO", "BD"}, {"BCD", "BU"},
    };
    return kMarkets.value(exchange);
}

// Our name for the exchange and segment of a row
QString fp_exchange(const QJsonObject& row) {
    static const QHash<QString, QString> kNames{{"NC", "NSE"}, {"ND", "NFO"}, {"NU", "CDS"}, {"MD", "MCX"},
                                                {"BC", "BSE"}, {"BD", "BFO"}, {"BU", "BCD"}};
    const QString market = fp_text(row, "Exch") + fp_text(row, "ExchType");
    return kNames.value(market, market);
}

bool fp_is_shares(const QString& exchange) {
    return exchange == QLatin1String("NSE") || exchange == QLatin1String("BSE");
}

ListingName fp_app_name(const QJsonObject& row) {
    return app_name(fp_text(row, "ScripName"), fp_exchange(row), kFpId, fp_text(row, "ScripCode").toLongLong());
}

// `kind`: what a row says about its order, "D" for delivery, …
QString fp_product(const QJsonObject& row, const char* kind) {
    const QString word = fp_text(row, kind);
    if (word == QLatin1String("I"))
        return QStringLiteral("MIS");
    if (word == QLatin1String("S"))
        return QStringLiteral("BO");
    if (word == QLatin1String("C"))
        return QStringLiteral("CO");
    if (fp_yes(row, "MtfFlag"))
        return QStringLiteral("MTF");
    return fp_is_shares(fp_exchange(row)) ? QStringLiteral("CNC") : QStringLiteral("NRML");
}

// "/Date(1660803823000+0530)/": milliseconds since 1970; what follows changes nothing about them.
qint64 fp_ms(const QJsonObject& row, const char* key) {
    static const QRegularExpression kDate(QStringLiteral("\\((\\d+)"));
    return kDate.match(fp_text(row, key)).captured(1).toLongLong();
}

QString fp_time(const QJsonObject& row, const char* key) {
    const qint64 ms = fp_ms(row, key);
    return ms > 0 ? QDateTime::fromMSecsSinceEpoch(ms, ist_zone()).toString(Qt::ISODate) : QString();
}

// The number of an order that stop orders lose on their way ("BrokerOrderId changes"), so those of
// ours go by the reference they were sent with.
bool fp_is_ours(const QString& reference) {
    static const QRegularExpression kOurs(QStringLiteral("^fin[0-9a-f]{17}$"));
    return kOurs.match(reference).hasMatch();
}

QString fp_order_id(const QJsonObject& row) {
    const QString reference = fp_text(row, "RemoteOrderID");
    return fp_is_ours(reference) ? reference : fp_text(row, "BrokerOrderId");
}

bool fp_is_stop(OrderType type) {
    return type == OrderType::StopLoss || type == OrderType::StopLossLimit;
}

bool fp_is_stop(const QJsonObject& row) {
    return fp_yes(row, "WithSL") || fp_num(row, "SLTriggerRate") > 0;
}

QString fp_order_type(const QJsonObject& row) {
    const bool market = fp_yes(row, "AtMarket");
    if (fp_is_stop(row))
        return QLatin1String(order_type_str(market ? OrderType::StopLoss : OrderType::StopLossLimit));
    return QLatin1String(order_type_str(market ? OrderType::Market : OrderType::Limit));
}

QString fp_order_state(const QJsonObject& row) {
    const QString word = fp_text(row, "OrderStatus").toLower();
    if (word == QLatin1String("fully executed"))
        return QStringLiteral("filled");
    if (word.contains(QLatin1String("reject")))
        return QStringLiteral("rejected");
    if (word.contains(QLatin1String("cancel")))
        return QStringLiteral("cancelled");
    if (word == QLatin1String("xmitted") || word.startsWith(QLatin1String("ah "))) // not at the exchange yet
        return QStringLiteral("pending");
    if (fp_num(row, "TradedQty") > 0)
        return QStringLiteral("partial");
    if (fp_is_stop(row) && !fp_yes(row, "SLTriggered"))
        return QStringLiteral("trigger_pending");
    return QStringLiteral("open"); // "Pending", "Modified"
}

// Why 5paisa has no such order; empty when it has.
QString fp_order_problem(const Instrument& listing, ProductType product) {
    if (listing.instrument_type == InstrumentType::INDEX)
        return listing.symbol + " is an index and cannot be traded itself. Choose one of its futures or options.";
    if (fp_market(listing.exchange).isEmpty())
        return "5paisa's API does not trade on " + listing.exchange + '.';
    if (product == ProductType::CoverOrder || product == ProductType::BracketOrder)
        return "5paisa's API takes no bracket or cover orders. Place a regular order.";
    const bool shares = fp_is_shares(listing.exchange);
    if (shares && product == ProductType::Margin)
        return "Margin (NRML) is for futures and options. Choose Delivery (CNC), Intraday (MIS) or MTF for shares.";
    if (!shares && (product == ProductType::Delivery || product == ProductType::MTF))
        return "Delivery (CNC) and MTF are for shares. Choose Margin (NRML) or Intraday (MIS).";
    return {};
}

} // namespace

// ── Requests ────────────────────────────────────────────────────────────────

ProductType FivePaisaBroker::product_from_wire(const QString& wire_product) const {
    if (wire_product == QLatin1String("CO"))
        return ProductType::CoverOrder;
    return wire_product == QLatin1String("BO") ? ProductType::BracketOrder : product_from_broker_str(wire_product);
}

QMap<QString, QString> FivePaisaBroker::auth_headers(const BrokerCredentials& creds) const {
    QMap<QString, QString> headers{{"5Paisa-API-Uid", "ka7SFqAU6SC"}}; // the same for everybody, from its own library
    if (!creds.access_token.isEmpty())
        headers.insert("Authorization", "bearer " + creds.access_token);
    return headers;
}

ApiResponse<QJsonObject> FivePaisaBroker::ask(const BrokerCredentials& creds, const QString& call,
                                              QJsonObject body) const {
    const bool signing_in = creds.access_token.isEmpty(); // those two calls want the key with a capital
    if (!signing_in)
        body["ClientCode"] = fp_part(creds.api_key, 2);
    const auto resp = BrokerHttp::instance().post_json(
        QLatin1String(base_url()) + "/VendorsAPI/Service1.svc/" + call,
        {{"head", QJsonObject{{signing_in ? "Key" : "key", fp_part(creds.api_key, 0)}}}, {"body", body}},
        auth_headers(creds));

    // Whether it did what it was asked is in the body. The head says "Success" to refused orders too.
    const QJsonObject said = resp.json.value("body").toObject();
    const QJsonObject head = resp.json.value("head").toObject();
    const int status = said.value("Status").toVariant().toInt(); // 9: "Invalid Session", "Authentication Fails"
    if (resp.status_code == 401 || status == 9 || resp.raw_body.trimmed().remove('"') == QLatin1String("Invalid Token"))
        return {false, std::nullopt, kFpSignedOut};
    if (resp.success && !said.isEmpty() && status == 0)
        return {true, said};
    QString why = fp_text(said, "Message");
    if (why.isEmpty() && !resp.json.isEmpty())
        why = fp_text(head, "statusDescription");
    if (why.isEmpty())
        why = resp.success ? "5paisa gave no readable answer: outcome unknown." : http_failure(resp);
    return {false, std::nullopt, why};
}

ApiResponse<QVector<QJsonObject>> FivePaisaBroker::book(const BrokerCredentials& creds, const QString& call,
                                                        const char* list) const {
    const auto answer = ask(creds, call);
    // "No Order found for this Client.", "No Trade found for this Client.", "No record found"
    static const QRegularExpression kNothing(QStringLiteral("^No \\w+ found"),
                                             QRegularExpression::CaseInsensitiveOption);
    if (!answer.success && !kNothing.match(answer.error).hasMatch())
        return {false, std::nullopt, answer.error};
    QVector<QJsonObject> rows;
    const QJsonArray given = answer.data.value_or(QJsonObject()).value(QLatin1String(list)).toArray();
    for (const QJsonValue& row : given)
        rows.append(row.toObject());
    return {true, rows};
}

// ── Session ─────────────────────────────────────────────────────────────────

TokenExchangeResponse FivePaisaBroker::exchange_token(const QString& api_key, const QString& api_secret,
                                                      const QString& auth_code) {
    const auto refuse = [](const QString& why) {
        LOG_ERROR(kFpTag, logf("Broker sign-in failed", {{"broker", kFpId}, {"error", why}}));
        return TokenExchangeResponse{.success = false, .error = why};
    };
    if (fp_part(api_key, 0).isEmpty() || fp_part(api_key, 1).isEmpty() || api_secret.trimmed().isEmpty())
        return refuse("Enter the app key, the user id and the encryption key from xstream.5paisa.com/dashboard.");
    BrokerCredentials keys;
    keys.api_key = api_key;

    // Also with the ":::" of the empty boxes after it
    static const QRegularExpression kInAddress(QStringLiteral("RequestToken=([^&#:\\s]+)"),
                                               QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch address = kInAddress.match(auth_code);
    QString request_token = address.hasMatch() ? QUrl::fromPercentEncoding(address.captured(1).toUtf8()) : QString();
    QJsonObject extra;
    if (request_token.isEmpty() && !auth_code.contains(QLatin1String(":::"))) {
        request_token = auth_code.trimmed();
    } else if (request_token.isEmpty()) {
        const QString user = fp_part(auth_code, 0);
        const TotpEntry totp = totp_entry(fp_part(auth_code, 2));
        if (totp.code.isEmpty())
            return refuse("Enter the six digits your TOTP app shows now, or the secret it was set up with.");
        const auto login = ask(keys, "TOTPLogin",
                               {{"Email_ID", user.isEmpty() ? fp_part(api_key, 2) : user},
                                {"TOTP", totp.code},
                                {"PIN", fp_part(auth_code, 1)}});
        if (!login.success)
            return refuse(login.error);
        request_token = fp_text(*login.data, "RequestToken");
        if (request_token.isEmpty())
            return refuse("5paisa did not accept this sign-in and gave no reason.");
        if (totp.from_secret)
            extra["login"] = auth_code;
    }
    if (request_token.isEmpty())
        return refuse("Enter your PIN and the TOTP code.");

    const auto session =
        ask(keys, "GetAccessToken",
            {{"RequestToken", request_token}, {"EncryKey", api_secret.trimmed()}, {"UserId", fp_part(api_key, 1)}});
    const QString token = fp_text(session.data.value_or(QJsonObject()), "AccessToken");
    if (token.isEmpty())
        return refuse(session.success ? "5paisa gave no session. " + fp_text(*session.data, "Message") : session.error);
    // The other calls name the account by the client code of the key.
    const QString client = fp_text(*session.data, "ClientCode");
    if (!client.isEmpty() && client != fp_part(api_key, 2)) // for the user, not for the log
        return {.success = false,
                .error = "This sign-in belongs to the client code " + client + ". Enter that one with the app key."};
    LOG_INFO(kFpTag, logf("Broker sign-in succeeded", {{"broker", kFpId}}));
    return {.success = true,
            .access_token = token,
            .user_id = client.isEmpty() ? fp_part(api_key, 2) : client,
            .additional_data = with_token_expiry(QString::fromUtf8(QJsonDocument(extra).toJson(QJsonDocument::Compact)),
                                                 next_ist_flush_epoch(23, 59))};
}

TokenExchangeResponse FivePaisaBroker::refresh_session(const BrokerCredentials& creds) {
    const QString login = fp_text(QJsonDocument::fromJson(creds.additional_data.toUtf8()).object(), "login");
    if (login.isEmpty())
        return {.success = false, .error = "5paisa's sessions end every day. Sign in with a new TOTP code."};
    return exchange_token(creds.api_key, creds.api_secret, login);
}

// ── Orders ──────────────────────────────────────────────────────────────────

FivePaisaBroker::Prices FivePaisaBroker::prices_of(const BrokerCredentials& creds, const Instrument& listing,
                                                   const UnifiedOrder& order) {
    const bool stop = fp_is_stop(order.order_type);
    const auto on_tick = [&listing](double price) { return tick_price_text(price, listing.tick_size).toDouble(); };
    Prices prices;
    prices.limit = on_tick(order.price);
    prices.trigger = stop ? on_tick(order.stop_price) : 0.0;
    if (order.order_type == OrderType::Limit || order.order_type == OrderType::StopLossLimit)
        return prices;

    double reference = order.stop_price;
    if (!stop) {
        const auto quotes = get_quotes(creds, {listing.exchange + ':' + listing.symbol});
        if (!quotes.success)
            return {.problem = quotes.error};
        reference = quotes.data->isEmpty() ? 0.0 : quotes.data->first().ltp;
    }
    const auto limit = protected_limit(market_protection(listing, order.side, reference));
    if (!limit)
        return {.problem = "5paisa takes no market orders from an API, and there is no price of " + listing.symbol +
                           " to make a limit order from. Place a limit order."};
    prices.limit = *limit;
    prices.note = protection_note(kFpName, tick_price_text(*limit, listing.tick_size), stop);
    return prices;
}

OrderPlaceResponse FivePaisaBroker::place_order(const BrokerCredentials& creds, const UnifiedOrder& order) {
    const auto listing = broker_listing(order.symbol, order.exchange, kFpId);
    if (!listing)
        return {false, {}, no_listing_reason(order.symbol, order.exchange, kFpId, kFpName)};
    if (const QString problem = fp_order_problem(*listing, order.product_type); !problem.isEmpty())
        return {false, {}, problem};
    static const QHash<QString, QString> kValidities{{"DAY", "0"}, {"GTC", "2"}, {"IOC", "3"}, {"EOS", "4"}};
    const QString validity = order.validity.isEmpty() ? QStringLiteral("DAY") : order.validity.toUpper();
    const bool commodities_only = validity == QLatin1String("GTC") || validity == QLatin1String("EOS");
    if (!kValidities.contains(validity) || (commodities_only && listing->exchange != QLatin1String("MCX")))
        return {false, {}, "5paisa takes DAY and IOC orders on " + listing->exchange + ", not " + validity + '.'};
    const Prices prices = prices_of(creds, *listing, order);
    if (!prices.problem.isEmpty())
        return {false, {}, prices.problem};

    const QString market = fp_market(listing->exchange);
    const QString reference = client_order_ref_for(order, 20);
    const auto answer = ask(creds, "V1/PlaceOrderRequest",
                            {{"Exchange", market.left(1)},
                             {"ExchangeType", market.right(1)},
                             {"ScripCode", QString::number(listing->instrument_token)},
                             {"ScripData", ""},
                             {"OrderType", order.side == OrderSide::Buy ? "B" : "S"},
                             {"Qty", qRound64(order.quantity)}, // lots at MCX, pieces elsewhere, as in its list
                             {"Price", prices.limit},
                             {"StopLossPrice", prices.trigger},
                             {"DisQty", 0},
                             {"IsIntraday", order.product_type == ProductType::Intraday},
                             {"isMTF", order.product_type == ProductType::MTF},
                             {"iOrderValidity", kValidities.value(validity)},
                             {"AHPlaced", order.amo ? "Y" : "N"},
                             {"RemoteOrderID", reference}});
    QString number = fp_text(answer.data.value_or(QJsonObject()), "BrokerOrderID");
    if (number == QLatin1String("0"))
        number.clear();
    // No answer, or none with a number, says nothing about the order: look whether it is there.
    if (number.isEmpty() && (answer.success || answer_lost(answer.error)))
        number = fp_text(order_row(creds, reference).data.value_or(QJsonObject()), "BrokerOrderId");
    if (!number.isEmpty())
        return {true, fp_is_ours(reference) ? reference : number, {}, prices.note};
    if (answer.success)
        return {false, {}, "5paisa gave no number for the order: outcome unknown. Look in the order book."};
    return {false, {}, answer.error};
}

ApiResponse<QJsonObject> FivePaisaBroker::order_row(const BrokerCredentials& creds, const QString& order_id) const {
    const auto rows = book(creds, "V4/OrderBook", "OrderBookDetail");
    if (!rows.success)
        return {false, std::nullopt, rows.error};
    for (const QJsonObject& row : *rows.data) {
        if (!order_id.isEmpty() &&
            (fp_text(row, "RemoteOrderID") == order_id || fp_text(row, "BrokerOrderId") == order_id))
            return {true, row};
    }
    return {false, std::nullopt, "5paisa's order book has no order " + order_id + '.'};
}

OrderPlaceResponse FivePaisaBroker::change_order(const BrokerCredentials& creds, const OrderChange& change) {
    const auto refuse = [&change](const QString& why) { return OrderPlaceResponse{false, change.now.order_id, why}; };
    const auto listing = broker_listing(change.now.symbol, change.now.exchange, kFpId);
    if (!listing)
        return refuse(no_listing_reason(change.now.symbol, change.now.exchange, kFpId, kFpName));
    const auto side = order_side_from_str(change.now.side);
    if (!side)
        return refuse("The order does not say whether it buys or sells. Cancel it and place a new one.");
    // Its API knows an order by the exchange's number alone.
    const auto row = order_row(creds, change.now.order_id);
    if (!row.success)
        return refuse(row.error);
    const QString at_exchange = fp_text(*row.data, "ExchOrderID");
    if (at_exchange.isEmpty() || at_exchange == QLatin1String("0"))
        return refuse("The exchange has not confirmed this order yet: 5paisa cannot change it before.");
    if (fp_is_stop(change.type) != fp_is_stop(*row.data))
        return refuse("5paisa's API does not turn a stop order into another one. Cancel it and place a new one.");

    UnifiedOrder wanted;
    wanted.side = *side;
    wanted.order_type = change.type;
    wanted.price = change.price;
    wanted.stop_price = change.stop_price;
    const Prices prices = prices_of(creds, *listing, wanted);
    if (!prices.problem.isEmpty())
        return refuse(prices.problem);
    const auto answer = ask(creds, "V1/ModifyOrderRequest",
                            {{"ExchOrderID", at_exchange},
                             {"Price", prices.limit},
                             {"Qty", qRound64(change.quantity)}, // of the whole order
                             {"StopLossPrice", prices.trigger}});
    if (!answer.success)
        return refuse(answer.error);
    return {true, change.now.order_id, {}, prices.note};
}

ApiResponse<QJsonObject> FivePaisaBroker::cancel_order(const BrokerCredentials& creds, const QString& order_id) {
    const auto row = order_row(creds, order_id);
    if (!row.success)
        return {false, std::nullopt, row.error};
    const QString at_exchange = fp_text(*row.data, "ExchOrderID");
    if (at_exchange.isEmpty() || at_exchange == QLatin1String("0"))
        return {
            false, std::nullopt,
            "The exchange has not confirmed this order yet, and 5paisa's API cannot cancel it before. Try again in a "
            "moment, or cancel it in 5paisa's app."};
    return ask(creds, "V1/CancelOrderRequest", {{"ExchOrderID", at_exchange}});
}

ApiResponse<QVector<BrokerOrderInfo>> FivePaisaBroker::get_orders(const BrokerCredentials& creds) {
    const auto rows = book(creds, "V4/OrderBook", "OrderBookDetail");
    if (!rows.success)
        return {false, std::nullopt, rows.error};
    QVector<BrokerOrderInfo> orders;
    for (const QJsonObject& o : *rows.data) {
        const ListingName name = fp_app_name(o);
        BrokerOrderInfo info;
        info.order_id = fp_order_id(o);
        info.exchange_order_id = fp_text(o, "ExchOrderID");
        info.symbol = name.symbol;
        info.exchange = name.exchange;
        info.side = fp_text(o, "BuySell") == QLatin1String("B") ? "buy" : "sell";
        info.order_type = fp_order_type(o);
        info.product_type = fp_product(o, "DelvIntra");
        info.quantity = fp_num(o, "Qty");
        info.price = fp_num(o, "Rate");
        info.trigger_price = info.stop_price = fp_num(o, "SLTriggerRate");
        info.filled_qty = fp_num(o, "TradedQty");
        info.avg_price = info.filled_qty > 0 ? fp_num(o, "AveragePrice") : 0.0;
        info.status = fp_order_state(o);
        info.timestamp = fp_time(o, "BrokerOrderTime");
        info.message = fp_text(o, "Reason");
        orders.append(info);
    }
    return {true, orders};
}

ApiResponse<QVector<BrokerFill>> FivePaisaBroker::get_fills(const BrokerCredentials& creds) {
    const auto rows = book(creds, "V1/TradeBook", "TradeBookDetail");
    if (!rows.success || !rows.data)
        return {false, std::nullopt, rows.error};
    if (rows.data->isEmpty())
        return {true, QVector<BrokerFill>()};
    // A trade names its order by the exchange's number.
    const auto orders = book(creds, "V4/OrderBook", "OrderBookDetail");
    if (!orders.success)
        return {false, std::nullopt, orders.error};
    QHash<QString, QString> ids;
    for (const QJsonObject& order : *orders.data)
        ids.insert(fp_text(order, "ExchOrderID"), fp_order_id(order));

    QVector<BrokerFill> fills;
    for (const QJsonObject& o : *rows.data) {
        const auto side = order_side_from_str(fp_text(o, "BuySell"));
        if (!side)
            continue;
        const ListingName name = fp_app_name(o);
        const QString at_exchange = fp_text(o, "ExchOrderID");
        BrokerFill fill;
        fill.fill_id = fp_text(o, "ExchangeTradeID");
        fill.order_id = ids.value(at_exchange, at_exchange);
        fill.symbol = name.symbol;
        fill.exchange = name.exchange;
        fill.product_type = fp_product(o, "DelvIntra");
        fill.side = *side;
        fill.quantity = fp_num(o, "Qty"); // "OrgQty" is the order's
        fill.price = fp_num(o, "Rate");
        fill.timestamp = fp_time(o, "ExchangeTradeTime");
        fills.append(fill);
    }
    return {true, fills};
}

// ── Portfolio ───────────────────────────────────────────────────────────────

ApiResponse<QVector<BrokerPosition>> FivePaisaBroker::get_positions(const BrokerCredentials& creds) {
    const auto rows = book(creds, "V3/NetPositionNetWise", "NetPositionDetail");
    if (!rows.success)
        return {false, std::nullopt, rows.error};
    QVector<BrokerPosition> positions;
    for (const QJsonObject& o : *rows.data) {
        BrokerPosition p;
        p.quantity = fp_num(o, "NetQty");
        p.pnl = fp_num(o, "MTOM") + fp_num(o, "BookedPL"); // of what is open, and of what was closed today
        if (p.quantity == 0 && p.pnl == 0)
            continue;
        const ListingName name = fp_app_name(o);
        p.symbol = name.symbol;
        p.exchange = name.exchange;
        p.product_type = fp_product(o, "OrderFor");
        p.ltp = fp_num(o, "LTP");
        p.multiplier = fp_num(o, "Multiplier"); // MCX: of a lot
        p.side = p.quantity > 0 ? "LONG" : p.quantity < 0 ? "SHORT" : "";

        // What came in from yesterday, at the price that was paid for it, and what was traded today
        const double carried = fp_num(o, "BodQty");
        const double bought = fp_num(o, "BuyQty");
        const double sold = fp_num(o, "SellQty");
        const double bought_value = bought * fp_num(o, "BuyAvgRate");
        const double sold_value = sold * fp_num(o, "SellAvgRate");
        const double opened = p.quantity >= 0 ? bought : sold;
        const double brought_in = p.quantity >= 0 ? std::max(0.0, carried) : std::max(0.0, -carried);
        if (opened + brought_in > 0)
            p.avg_price = ((p.quantity >= 0 ? bought_value : sold_value) + brought_in * fp_num(o, "BODPositionPrice")) /
                          (opened + brought_in);
        const double close = fp_num(o, "PreviousClose");
        if ((p.quantity == 0 || p.ltp > 0) && (carried == 0 || close > 0))
            p.day_pnl =
                std::max(1.0, p.multiplier) * day_result(bought_value, sold_value, p.quantity, p.ltp, carried, close);
        if (p.quantity != 0 && p.ltp > 0 && p.avg_price > 0)
            p.pnl_pct = (p.ltp - p.avg_price) / p.avg_price * (p.quantity > 0 ? 100.0 : -100.0);
        positions.append(p);
    }
    return {true, positions};
}

ApiResponse<QVector<BrokerHolding>> FivePaisaBroker::get_holdings(const BrokerCredentials& creds) {
    const auto rows = book(creds, "V3/Holding", "Data");
    if (!rows.success)
        return {false, std::nullopt, rows.error};
    QVector<BrokerHolding> holdings;
    for (const QJsonObject& o : *rows.data) {
        const bool on_bse = fp_text(o, "Exch") == QLatin1String("B");
        const ListingName name = app_name(fp_text(o, "Symbol"), on_bse ? "BSE" : "NSE", kFpId,
                                          fp_text(o, on_bse ? "BseCode" : "NseCode").toLongLong());
        BrokerHolding h;
        h.symbol = name.symbol;
        h.exchange = name.exchange;
        // The "Total Holding Quantity", with what was bought yesterday (xstream.5paisa.com/dev-docs). Whether what
        // was sold today is still in it, its documentation does not say.
        h.quantity = fp_num(o, "Quantity");
        if (!(h.quantity > 0))
            continue;
        h.avg_price = fp_num(o, "AvgRate");
        h.ltp = fp_num(o, "CurrentPrice");
        h.invested_value = h.quantity * h.avg_price;
        h.current_value = h.quantity * h.ltp;
        if (h.ltp > 0 && h.avg_price > 0) {
            h.pnl = h.current_value - h.invested_value;
            h.pnl_pct = h.pnl / h.invested_value * 100.0;
        }
        holdings.append(h);
    }
    return {true, holdings};
}

ApiResponse<BrokerFunds> FivePaisaBroker::get_funds(const BrokerCredentials& creds) {
    const auto answer = ask(creds, "V4/Margin");
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    const QJsonObject o = answer.data->value("EquityMargin").toArray().at(0).toObject();
    if (o.isEmpty())
        return {false, std::nullopt, "5paisa's answer has no balance in it."};
    BrokerFunds funds;
    funds.available_balance = fp_num(o, "NetAvailableMargin"); // the collateral is in it
    funds.collateral = fp_num(o, "CollateralValueAfterHairCut") + fp_num(o, "MFCollateralValueAfterHaircut");
    funds.used_margin = fp_either(o, "MarginBlockedForOpenPositionAndPendingOrders", "MarginUtilized");
    funds.total_balance = funds.available_balance + funds.used_margin;
    funds.raw_data = o;
    return {true, funds};
}

// ── Prices ──────────────────────────────────────────────────────────────────

ApiResponse<QVector<BrokerQuote>> FivePaisaBroker::get_quotes(const BrokerCredentials& creds,
                                                              const QVector<QString>& symbols) {
    constexpr qsizetype kAtOnce = 50; // to a hundred and more it answers with nothing
    const QVector<QuoteTarget> targets = quote_targets(symbols, kFpId);
    const auto key_of = [](const QString& market, const QString& code) { return market + QLatin1Char('|') + code; };
    QVector<BrokerQuote> quotes;
    for (qsizetype at = 0; at < targets.size(); at += kAtOnce) {
        const QVector<QuoteTarget> batch = targets.mid(at, kAtOnce);
        QJsonArray wanted;
        for (const QuoteTarget& target : batch) {
            const QString market = fp_market(target.listing.exchange);
            wanted.append(QJsonObject{{"Exchange", market.left(1)},
                                      {"ExchangeType", market.right(1)},
                                      {"ScripCode", QString::number(target.listing.instrument_token)},
                                      {"ScripData", ""}});
        }
        const auto answer = ask(creds, "MarketSnapshot", {{"Data", wanted}});
        if (!answer.success) {
            if (quotes.isEmpty())
                return {false, std::nullopt, answer.error};
            break;
        }
        // The documentation shows these fields as MarketFeed calls them.
        QHash<QString, QJsonObject> given;
        const QJsonArray rows = answer.data->value("Data").toArray();
        for (const QJsonValue& row : rows) {
            const QJsonObject o = row.toObject();
            const QString market = o.contains("Exchange") ? fp_text(o, "Exchange") + fp_text(o, "ExchangeType")
                                                          : fp_text(o, "Exch") + fp_text(o, "ExchType");
            given.insert(key_of(market, fp_text(o, o.contains("ScripCode") ? "ScripCode" : "Token")), o);
        }
        for (const QuoteTarget& target : batch) {
            const QJsonObject o = given.value(
                key_of(fp_market(target.listing.exchange), QString::number(target.listing.instrument_token)));
            BrokerQuote quote;
            quote.ltp = fp_either(o, "LastTradedPrice", "LastRate");
            if (!(quote.ltp > 0))
                continue;
            quote.open = fp_num(o, "Open");
            quote.high = fp_num(o, "High");
            quote.low = fp_num(o, "Low");
            quote.close = fp_num(o, "PClose");
            quote.volume = fp_either(o, "Volume", "TotalQty");
            quote.oi = qRound64(fp_num(o, "OpenInterest"));
            quote.timestamp = fp_ms(o, o.contains("LastTradeTime") ? "LastTradeTime" : "TickDt");
            quotes.append(target.named(quote));
        }
    }
    return {true, quotes};
}

ApiResponse<MarketDepth> FivePaisaBroker::get_market_depth(const BrokerCredentials& creds, const QString& symbol,
                                                           const QString& exchange) {
    const auto listing = broker_listing(symbol, exchange, kFpId);
    if (!listing)
        return {false, std::nullopt, no_listing_reason(symbol, exchange, kFpId, kFpName)};
    const QString market = fp_market(listing->exchange);
    const auto answer = ask(creds, "V2/MarketDepth",
                            {{"Exchange", market.left(1)},
                             {"ExchangeType", market.right(1)},
                             {"ScripCode", QString::number(listing->instrument_token)},
                             {"ScripData", ""}});
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    MarketDepth depth;
    depth.symbol = listing->symbol;
    depth.exchange = listing->exchange;
    const QJsonArray rows = answer.data->value("MarketDepthData").toArray();
    for (const QJsonValue& row : rows) {
        const QJsonObject o = row.toObject();
        const DepthLevel level{fp_num(o, "Price"), qRound(fp_num(o, "Quantity")), qRound(fp_num(o, "NumberOfOrders"))};
        if (level.price > 0) // 66 is 'B', 83 'S'
            (qRound(fp_num(o, "BbBuySellFlag")) == 66 ? depth.bids : depth.asks).append(level);
    }
    std::sort(depth.bids.begin(), depth.bids.end(), [](const auto& a, const auto& b) { return a.price > b.price; });
    std::sort(depth.asks.begin(), depth.asks.end(), [](const auto& a, const auto& b) { return a.price < b.price; });
    return {true, depth};
}

ApiResponse<QVector<BrokerCandle>> FivePaisaBroker::get_history(const BrokerCredentials& creds, const QString& symbol,
                                                                const QString& resolution, const QString& from_date,
                                                                const QString& to_date) {
    // What it has, and the days one question goes out for; it takes six months at most below a day.
    static const QHash<QString, int> kSizes{{"1", 60},   {"5", 180},  {"10", 180}, {"15", 180},
                                            {"30", 180}, {"60", 180}, {"D", 3650}};
    const auto listing = broker_listing(symbol, {}, kFpId);
    if (!listing)
        return {false, std::nullopt, no_listing_reason(symbol, {}, kFpId, kFpName)};
    const QString market = fp_market(listing->exchange);
    const auto fetch = [&](const QString& size, const QDateTime& from, const QDateTime& to,
                           QVector<BrokerCandle>& bars) -> QString {
        const bool days = size == QLatin1String("D");
        const QString url =
            QStringLiteral("%1/V2/historical/%2/%3/%4/%5?from=%6&end=%7")
                .arg(QLatin1String(base_url()), market.left(1), market.right(1),
                     QString::number(listing->instrument_token), days ? QStringLiteral("1d") : size + QLatin1Char('m'),
                     from.date().toString(Qt::ISODate), to.date().toString(Qt::ISODate));
        const auto resp = BrokerHttp::instance().get(url, auth_headers(creds));
        if (resp.status_code == 401)
            return kFpSignedOut;
        if (!resp.success || fp_text(resp.json, "status") != QLatin1String("success")) {
            const QString why = fp_text(resp.json.value("head").toObject(), "Status_description");
            return !why.isEmpty() ? why : resp.success ? QStringLiteral("5paisa gave no bars.") : resp.error;
        }
        const QJsonArray rows = resp.json.value("data").toObject().value("candles").toArray();
        for (const QJsonValue& row : rows) { // [time, open, high, low, close, volume], the time on India's clock
            const QJsonArray f = row.toArray();
            QDateTime time = QDateTime::fromString(f.at(0).toString().left(19), Qt::ISODate);
            time.setTimeZone(ist_zone());
            // Asked for days without trading it answers with the latest bar it has.
            if (!time.isValid() || time.date() < from.date() || time.date() > to.date())
                continue;
            if (days) // the one of today carries the time of the opening
                time = QDateTime(time.date(), QTime(0, 0), ist_zone());
            const BrokerCandle bar{time.toMSecsSinceEpoch(), f.at(1).toDouble(), f.at(2).toDouble(),
                                   f.at(3).toDouble(),       f.at(4).toDouble(), f.at(5).toDouble()};
            const bool holiday = days && bar.volume == 0 && bar.high == bar.low;
            if (bar.close > 0 && !holiday)
                bars.append(bar);
        }
        return {};
    };
    return fetch_bars({kFpName, resolution, from_date, to_date, listing->exchange}, kSizes, fetch);
}

// ── Margin calculator ───────────────────────────────────────────────────────

ApiResponse<BasketMargin> FivePaisaBroker::get_basket_margins(const BrokerCredentials& creds,
                                                              const QVector<UnifiedOrder>& orders) {
    QJsonArray wanted;
    for (const UnifiedOrder& order : orders) {
        const auto listing = broker_listing(order.symbol, order.exchange, kFpId);
        if (!listing)
            return {false, std::nullopt, no_listing_reason(order.symbol, order.exchange, kFpId, kFpName)};
        if (const QString problem = fp_order_problem(*listing, order.product_type); !problem.isEmpty())
            return {false, std::nullopt, problem};
        const QString market = fp_market(listing->exchange);
        wanted.append(QJsonObject{{"Exch", market.left(1)},
                                  {"ExchType", market.right(1)},
                                  {"ScripCode", QString::number(listing->instrument_token)},
                                  {"ScripData", ""},
                                  {"PlaceModifyCancel", "P"},
                                  {"OrderType", order.side == OrderSide::Buy ? "B" : "S"},
                                  {"Price", tick_price_text(order.price, listing->tick_size).toDouble()},
                                  {"Qty", qRound64(order.quantity)},
                                  {"IsIntraday", order.product_type == ProductType::Intraday}});
    }
    if (wanted.isEmpty())
        return {false, std::nullopt, "There is no order to work out the margin of."};
    const auto answer = ask(creds, "MultiOrderMargin", {{"CoverPositions", "N"}, {"Orders", wanted}});
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    if (!answer.data->contains("TotalMarginRequired"))
        return {false, std::nullopt, "5paisa gave no margin."};
    BasketMargin basket;
    basket.initial_margin = basket.final_margin = fp_num(*answer.data, "TotalMarginRequired");
    return {true, basket};
}

ApiResponse<OrderMargin> FivePaisaBroker::get_order_margins(const BrokerCredentials& creds, const UnifiedOrder& order) {
    const auto basket = get_basket_margins(creds, {order});
    if (!basket.success || !basket.data)
        return {false, std::nullopt, basket.error};
    OrderMargin margin;
    margin.symbol = order.symbol;
    margin.exchange = order.exchange;
    margin.side = order.side == OrderSide::Buy ? "BUY" : "SELL";
    margin.quantity = order.quantity;
    margin.price = order.price;
    margin.total = basket.data->initial_margin;
    if (margin.total > 0)
        margin.leverage = order.price * order.quantity / margin.total;
    return {true, margin};
}

} // namespace fincept::trading
