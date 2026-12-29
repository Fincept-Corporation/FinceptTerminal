#include "trading/brokers/motilal/MotilalBroker.h"

#include "core/logging/Logger.h"
#include "trading/brokers/BrokerClientOrderId.h"
#include "trading/brokers/BrokerHttp.h"
#include "trading/brokers/BrokerListing.h"
#include "trading/brokers/BrokerTokenUtil.h"
#include "trading/brokers/LostAnswer.h"
#include "trading/brokers/MarketProtection.h"
#include "trading/brokers/TotpEntry.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QUrl>

#include <algorithm>
#include <cmath>

namespace fincept::trading {
namespace {

constexpr const char* kMotilalTag = "MotilalBroker";
const QString kMotilalId = QStringLiteral("motilal");
const QString kMotilalName = QStringLiteral("Motilal Oswal");
const QString kMotilalExpired = QStringLiteral("[TOKEN_EXPIRED] ");

QString motilal_text(const QJsonObject& row, const char* key) {
    return row.value(QLatin1String(key)).toVariant().toString().trimmed();
}

double motilal_num(const QJsonObject& row, const char* key) {
    return row.value(QLatin1String(key)).toVariant().toDouble();
}

bool motilal_says(const QJsonObject& row, const char* key, const char* word) {
    return motilal_text(row, key).compare(QLatin1String(word), Qt::CaseInsensitive) == 0;
}

// Of "API key:::client code", "password:::API secret key" and "auth token:::access token"
QString motilal_part(const QString& packed, int index) {
    return packed.section(QStringLiteral(":::"), index, index).trimmed();
}

// Why it did not do what it was asked
QString motilal_refusal(const BrokerHttpResponse& resp) {
    static const QSet<QString> kNoSession{"MO8001", "MO8002", "MO8003", "MO1011", "MO1097", "MO1100", "MO2007"};
    static const QRegularExpression kSessionGone(QStringLiteral("invalid session|session not found|unrecognized token"),
                                                 QRegularExpression::CaseInsensitiveOption);
    const QString code = motilal_text(resp.json, "errorcode");
    const QString said = motilal_text(resp.json, "message").simplified();
    if (resp.status_code == 401 || kNoSession.contains(code) || kSessionGone.match(said).hasMatch())
        return kMotilalExpired + "The Motilal Oswal session has ended, sign in again." +
               (said.isEmpty() ? QString() : " (" + said + ')');
    if (code == QLatin1String("MO2035"))
        return said + ". Motilal Oswal answers only the internet address registered for the API key: enter yours at "
                      "invest.motilaloswal.com/moapi, My APIs.";
    if (!said.isEmpty())
        return said;
    return resp.success ? QStringLiteral("Motilal Oswal gave no readable answer: outcome unknown.")
                        : http_failure(resp);
}

// The first of these times that is one: "14-Feb-2023 10:52:50" and "10/01/2022" are, "0" is not.
QString motilal_time(const QJsonObject& row, std::initializer_list<const char*> keys) {
    for (const char* key : keys) {
        for (const char* format : {"dd-MMM-yyyy HH:mm:ss", "dd/MM/yyyy HH:mm:ss", "dd/MM/yyyy"}) {
            const QString time = ist_iso_time(motilal_text(row, key), QLatin1String(format));
            if (!time.isEmpty())
                return time;
        }
    }
    return {};
}

ListingName motilal_app_name(const QJsonObject& row) {
    return app_name(motilal_text(row, "symbol"), motilal_text(row, "exchange"), kMotilalId,
                    motilal_text(row, "symboltoken").toLongLong());
}

// "BTST" is a share bought yesterday, "SELLFROMDP" one that lies with the depository.
QString motilal_product(const QJsonObject& row, const char* key) {
    static const QHash<QString, QString> kProducts{{"VALUEPLUS", "MIS"},  {"DELIVERY", "CNC"}, {"BTST", "CNC"},
                                                   {"SELLFROMDP", "CNC"}, {"NORMAL", "NRML"},  {"MTF", "MTF"}};
    const QString word = motilal_text(row, key).toUpper();
    return kProducts.value(word, word);
}

const char* motilal_product_word(ProductType product) {
    switch (product) {
        case ProductType::Intraday:
            return "VALUEPLUS";
        case ProductType::Delivery:
            return "DELIVERY";
        case ProductType::MTF:
            return "MTF";
        default:
            return "NORMAL";
    }
}

QString motilal_order_type(const QJsonObject& row) {
    const QString word = motilal_text(row, "ordertype");
    const auto type = order_type_from_str(word);
    if (type == OrderType::StopLoss && motilal_num(row, "price") > 0) // it has one word for both kinds
        return QLatin1String(order_type_str(OrderType::StopLossLimit));
    return type ? QLatin1String(order_type_str(*type)) : word;
}

QString motilal_order_state(const QJsonObject& row) {
    static const QHash<QString, QString> kWords{
        {"traded", "filled"},     {"partial", "partial"}, {"cancel", "cancelled"},
        {"rejected", "rejected"}, {"error", "rejected"},  {"sent", "pending"},
    };
    const QString state = kWords.value(motilal_text(row, "orderstatus").toLower(), QStringLiteral("open"));
    if (state != QLatin1String("open")) // "Confirm" is at the exchange
        return state;
    if (motilal_num(row, "totalqtytraded") > 0)
        return QStringLiteral("partial");
    return motilal_says(row, "ordertype", "STOPLOSS") ? QStringLiteral("trigger_pending") : state;
}

// Prices in the list of trades are whole numbers; `precision` says where the point goes, if it is
// there: it is left out, or 0, for prices in paise.
double motilal_trade_price(const QJsonObject& trade) {
    const int places = motilal_text(trade, "precision").toInt();
    return motilal_num(trade, "tradeprice") / std::pow(10.0, places > 0 ? places : 2);
}

// Why there is no such order; empty when there is.
QString motilal_order_problem(const Instrument& listing, ProductType product) {
    static const QSet<QString> kDerivatives{"NFO", "BFO", "MCX"};
    const bool shares = listing.exchange == QLatin1String("NSE") || listing.exchange == QLatin1String("BSE");
    if (listing.instrument_type == InstrumentType::INDEX)
        return listing.symbol + " is an index and cannot be traded itself. Choose one of its futures or options.";
    if (!shares && !kDerivatives.contains(listing.exchange)) // orders in contracts, positions in dollars
        return "Currency contracts are not traded here: Motilal Oswal counts them differently in orders and in "
               "positions. Use its own app for them.";
    if (product == ProductType::CoverOrder || product == ProductType::BracketOrder)
        return "Motilal Oswal's API takes no bracket or cover orders. Place a regular order.";
    if (!shares && (product == ProductType::Delivery || product == ProductType::MTF))
        return "Delivery (CNC) and MTF are for shares. Choose Margin (NRML) or Intraday (MIS).";
    return {};
}

} // namespace

// ── Requests ────────────────────────────────────────────────────────────────

QMap<QString, QString> MotilalBroker::auth_headers(const BrokerCredentials& creds) const {
    const QString version = QCoreApplication::applicationVersion();
    QMap<QString, QString> headers{
        {"User-Agent", "MOSL/V.1.1.0"}, // its interface's name, not ours
        {"ApiKey", motilal_part(creds.api_key, 0)},
        {"vendorinfo", motilal_part(creds.api_key, 1).toUpper()},
        {"SourceId", "WEB"},
        {"ClientLocalIp", "127.0.0.1"},
        {"ClientPublicIp", "127.0.0.1"},
        {"MacAddress", "00:00:00:00:00:00"},
        {"osname", "Windows 10"},
        {"osversion", "10.0.19041"},
        {"devicemodel", "PC"},
        {"manufacturer", "PC"},
        {"productname", "Fincept Terminal"},
        {"productversion", version.isEmpty() ? QStringLiteral("1.0") : version},
        {"browsername", "Chrome"},
        {"browserversion", "120.0"},
    };
    const auto add = [&headers](const char* name, const QString& value) {
        if (!value.isEmpty())
            headers.insert(QLatin1String(name), value);
    };
    add("apisecretkey", motilal_part(creds.api_secret, 1));
    add("Authorization", motilal_part(creds.access_token, 0));
    add("accesstoken", motilal_part(creds.access_token, 1));
    return headers;
}

ApiResponse<QJsonObject> MotilalBroker::ask(const BrokerCredentials& creds, const QString& call,
                                            const QJsonObject& body) const {
    const auto resp =
        BrokerHttp::instance().post_json(QLatin1String(base_url()) + "/rest/" + call, body, auth_headers(creds));
    if (resp.success && motilal_says(resp.json, "status", "SUCCESS"))
        return {true, resp.json};
    // With what it said, when it was Motilal Oswal that refused
    return {false, resp.json.isEmpty() ? std::nullopt : std::optional(resp.json), motilal_refusal(resp)};
}

ApiResponse<QVector<QJsonObject>> MotilalBroker::book(const BrokerCredentials& creds, const QString& call) const {
    static const QSet<QString> kNothing{"MO1013", "MO1014", "MO1015", "MO1016"}; // "Order Not Found", …
    const auto answer = ask(creds, call);
    const QJsonObject said = answer.data.value_or(QJsonObject());
    if (!answer.success && !kNothing.contains(motilal_text(said, "errorcode")))
        return {false, std::nullopt, answer.error};
    QVector<QJsonObject> rows;
    const QJsonArray given = said.value("data").toArray();
    for (const QJsonValue& row : given)
        rows.append(row.toObject());
    return {true, rows};
}

// ── Session ─────────────────────────────────────────────────────────────────

TokenExchangeResponse MotilalBroker::exchange_token(const QString& api_key, const QString& api_secret,
                                                    const QString& auth_code) {
    const auto refuse = [](QString why) {
        why.remove(kMotilalExpired); // there is no session yet to end
        LOG_ERROR(kMotilalTag, logf("Broker sign-in failed", {{"broker", kMotilalId}, {"error", why}}));
        return TokenExchangeResponse{.success = false, .error = why};
    };
    const QString client = motilal_part(api_key, 1).toUpper();
    if (motilal_part(api_key, 0).isEmpty() || client.isEmpty())
        return refuse("Enter the API key from invest.motilaloswal.com/moapi and your client code together, as "
                      "API key:::client code.");
    BrokerCredentials keys;
    keys.api_key = api_key;
    keys.api_secret = api_secret;

    // Signed in on its page one ends at an address with the token in it (also with the ":::" of empty boxes).
    static const QRegularExpression kInAddress(QStringLiteral("authtoken=([^&#:\\s]+)"),
                                               QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch address = kInAddress.match(auth_code);
    QJsonObject extra;
    if (address.hasMatch()) {
        keys.access_token = QUrl::fromPercentEncoding(address.captured(1).toUtf8());
    } else {
        const QString second = motilal_part(auth_code, 0).toUpper();
        const TotpEntry totp = totp_entry(motilal_part(auth_code, 1));
        if (motilal_part(api_secret, 0).isEmpty() || second.isEmpty())
            return refuse("Enter your password, and your PAN or your birth date as DD/MM/YYYY.");
        if (totp.code.isEmpty())
            return refuse("Enter the six digits your TOTP app shows now, or the TOTP secret key from the dashboard of "
                          "invest.motilaloswal.com/moapi.");
        const QByteArray password = (motilal_part(api_secret, 0) + motilal_part(api_key, 0)).toUtf8();
        const auto login = ask(
            keys, "login/v7/authdirectapi",
            {{"userid", client},
             {"password", QString::fromLatin1(QCryptographicHash::hash(password, QCryptographicHash::Sha256).toHex())},
             {"2FA", second},
             {"totp", totp.code}});
        if (!login.success)
            return refuse(login.error);
        keys.access_token = motilal_text(*login.data, "AuthToken");
        if (keys.access_token.isEmpty())
            return refuse("Motilal Oswal gave no session.");
        if (motilal_says(*login.data, "isAuthTokenVerified", "FALSE"))
            return refuse("Motilal Oswal wants a code it sends by SMS for this sign-in. Set up a TOTP app in the "
                          "dashboard of invest.motilaloswal.com/moapi and sign in with that.");
        if (totp.from_secret)
            extra["login"] = auth_code;
    }
    // Newer API keys come with a secret key, and their calls want a second token made with it.
    if (!motilal_part(api_secret, 1).isEmpty()) {
        const auto access = ask(keys, "login/v1/getaccesstoken");
        const QString token = motilal_text(access.data.value_or(QJsonObject()), "accesstoken");
        if (token.isEmpty())
            return refuse(access.success ? "Motilal Oswal gave no access token." : access.error);
        keys.access_token += ":::" + token;
    }
    LOG_INFO(kMotilalTag, logf("Broker sign-in succeeded", {{"broker", kMotilalId}}));
    return {.success = true,
            .access_token = keys.access_token,
            .user_id = client,
            .additional_data = with_token_expiry(QString::fromUtf8(QJsonDocument(extra).toJson(QJsonDocument::Compact)),
                                                 next_ist_flush_epoch(6, 0))};
}

TokenExchangeResponse MotilalBroker::refresh_session(const BrokerCredentials& creds) {
    const QString login = motilal_text(QJsonDocument::fromJson(creds.additional_data.toUtf8()).object(), "login");
    if (login.isEmpty())
        return {.success = false, .error = "Motilal Oswal's sessions end every morning. Sign in with a new TOTP code."};
    return exchange_token(creds.api_key, creds.api_secret, login);
}

// ── Orders ──────────────────────────────────────────────────────────────────

MotilalBroker::Terms MotilalBroker::terms_of(const BrokerCredentials& creds, const Instrument& listing,
                                             const UnifiedOrder& order) {
    // Orders go out in lots; the books and this app count pieces.
    const int lot = std::max(1, listing.lot_size);
    const qint64 lots = qRound64(order.quantity / lot);
    if (lots <= 0 || std::abs(static_cast<double>(lots) * lot - order.quantity) > 1e-6)
        return {.problem = QStringLiteral("%1 trades in lots of %2, and %3 is not a whole number of them.")
                               .arg(listing.symbol)
                               .arg(lot)
                               .arg(order.quantity)};

    const bool stop = order.order_type == OrderType::StopLoss || order.order_type == OrderType::StopLossLimit;
    const auto on_tick = [&listing](double price) { return tick_price_text(price, listing.tick_size).toDouble(); };
    Terms terms;
    terms.type = stop ? QStringLiteral("STOPLOSS") : QStringLiteral("LIMIT");
    terms.lots = lots;
    terms.limit = on_tick(order.price);
    terms.trigger = stop ? on_tick(order.stop_price) : 0.0;
    if (order.order_type == OrderType::Limit || order.order_type == OrderType::StopLossLimit)
        return terms;

    double reference = order.stop_price;
    if (!stop) {
        const auto quotes = get_quotes(creds, {listing.canonical_topic_id()});
        if (!quotes.success)
            return {.problem = quotes.error};
        reference = quotes.data->isEmpty() ? 0.0 : quotes.data->first().ltp;
    }
    const auto limit = protected_limit(market_protection(listing, order.side, reference));
    if (!limit)
        return {.problem = "Motilal Oswal takes no market orders from an API, and there is no price of " +
                           listing.symbol + " to make a limit order from. Place a limit order."};
    terms.limit = *limit;
    terms.note = protection_note(kMotilalName, tick_price_text(*limit, listing.tick_size), stop);
    return terms;
}

OrderPlaceResponse MotilalBroker::place_order(const BrokerCredentials& creds, const UnifiedOrder& order) {
    const auto listing = broker_listing(order.symbol, order.exchange, kMotilalId);
    if (!listing)
        return {false, {}, no_listing_reason(order.symbol, order.exchange, kMotilalId, kMotilalName)};
    if (const QString problem = motilal_order_problem(*listing, order.product_type); !problem.isEmpty())
        return {false, {}, problem};
    static const QSet<QString> kValidities{"DAY", "IOC", "GTC"}; // it says itself where the last is taken
    const QString validity = order.validity.isEmpty() ? QStringLiteral("DAY") : order.validity.toUpper();
    if (!kValidities.contains(validity))
        return {false, {}, "Motilal Oswal takes DAY, IOC and GTC orders, not " + validity + '.'};
    const Terms terms = terms_of(creds, *listing, order);
    if (!terms.problem.isEmpty())
        return {false, {}, terms.problem};

    const QString tag = client_order_ref_for(order, 10);
    const auto answer = ask(creds, "trans/v2/placeorder",
                            {{"exchange", listing->brexchange},
                             {"symboltoken", listing->instrument_token},
                             {"buyorsell", order.side == OrderSide::Buy ? "BUY" : "SELL"},
                             {"ordertype", terms.type},
                             {"producttype", motilal_product_word(order.product_type)},
                             {"orderduration", validity},
                             {"price", terms.limit},
                             {"triggerprice", terms.trigger},
                             {"quantityinlot", terms.lots},
                             {"disclosedquantity", 0},
                             {"amoorder", order.amo ? "Y" : "N"},
                             {"tag", tag}});
    QString number = answer.success ? motilal_text(*answer.data, "uniqueorderid") : QString();
    // No answer, or none with a number, says nothing about the order: look whether it is there.
    if (number.isEmpty() && (answer.success || answer_lost(answer.error)))
        number = motilal_text(order_row(creds, tag).data.value_or(QJsonObject()), "uniqueorderid");
    if (!number.isEmpty())
        return {true, number, {}, terms.note};
    if (answer.success)
        return {false, {}, "Motilal Oswal gave no number for the order: outcome unknown. Look in the order book."};
    return {false, {}, answer.error};
}

ApiResponse<QJsonObject> MotilalBroker::order_row(const BrokerCredentials& creds, const QString& order) const {
    const auto rows = book(creds, "book/v5/getorderbook");
    if (!rows.success)
        return {false, std::nullopt, rows.error};
    for (const QJsonObject& row : *rows.data) {
        if (!order.isEmpty() && (motilal_text(row, "uniqueorderid") == order || motilal_text(row, "tag") == order))
            return {true, row};
    }
    return {false, std::nullopt, "Motilal Oswal's order book has no order " + order + '.'};
}

OrderPlaceResponse MotilalBroker::change_order(const BrokerCredentials& creds, const OrderChange& change) {
    const auto refuse = [&change](const QString& why) { return OrderPlaceResponse{false, change.now.order_id, why}; };
    const auto listing = broker_listing(change.now.symbol, change.now.exchange, kMotilalId);
    if (!listing)
        return refuse(no_listing_reason(change.now.symbol, change.now.exchange, kMotilalId, kMotilalName));
    const auto side = order_side_from_str(change.now.side);
    if (!side)
        return refuse("The order does not say whether it buys or sells. Cancel it and place a new one.");
    const auto found = order_row(creds, change.now.order_id);
    if (!found.success)
        return refuse(found.error);
    const QJsonObject row = *found.data;
    if (motilal_num(row, "totalqtytraded") > 0)
        return refuse("Part of this order has filled, and Motilal Oswal does not say whether a new quantity counts "
                      "that part. Cancel it and place a new one for the rest.");

    UnifiedOrder wanted;
    wanted.side = *side;
    wanted.order_type = change.type;
    wanted.quantity = change.quantity;
    wanted.price = change.price;
    wanted.stop_price = change.stop_price;
    const Terms terms = terms_of(creds, *listing, wanted);
    if (!terms.problem.isEmpty())
        return refuse(terms.problem);
    // It wants to hear when the order last changed; for one that never did, its book has a 0 there.
    QString stamp;
    for (const char* key : {"lastmodifiedtime", "recordinserttime", "entrydatetime"}) {
        if (stamp.isEmpty() && motilal_text(row, key) != QLatin1String("0"))
            stamp = motilal_text(row, key);
    }
    const QString duration = motilal_text(row, "orderduration").toUpper();
    const auto answer =
        ask(creds, "trans/v5/modifyorder",
            {{"uniqueorderid", motilal_text(row, "uniqueorderid")},
             {"newordertype", terms.type},
             {"neworderduration", duration},
             {"newprice", terms.limit},
             {"newtriggerprice", terms.trigger},
             {"newquantityinlot", terms.lots},
             {"newdisclosedquantity", motilal_num(row, "disclosedqty")},
             {"newgoodtilldate", duration == QLatin1String("GTD") ? motilal_text(row, "goodtilldate") : QString()},
             {"lastmodifiedtime", stamp},
             {"qtytradedtoday", 0}});
    if (!answer.success)
        return refuse(answer.error);
    return {true, change.now.order_id, {}, terms.note};
}

ApiResponse<QJsonObject> MotilalBroker::cancel_order(const BrokerCredentials& creds, const QString& order_id) {
    const auto answer = ask(creds, "trans/v2/cancelorder", {{"uniqueorderid", order_id}});
    return answer.success ? answer : ApiResponse<QJsonObject>{false, std::nullopt, answer.error};
}

ApiResponse<QVector<BrokerOrderInfo>> MotilalBroker::get_orders(const BrokerCredentials& creds) {
    const auto rows = book(creds, "book/v5/getorderbook");
    if (!rows.success || !rows.data)
        return {false, std::nullopt, rows.error};
    // Average prices are whole numbers here, and nothing says where their point goes. The trades do.
    QHash<QString, double> bought_at; // quantity x price
    QHash<QString, double> traded;
    if (std::any_of(rows.data->cbegin(), rows.data->cend(),
                    [](const QJsonObject& row) { return motilal_num(row, "totalqtytraded") > 0; })) {
        const auto trades = book(creds, "book/v4/gettradebook").data.value_or(QVector<QJsonObject>());
        for (const QJsonObject& trade : trades) {
            const QString order = motilal_text(trade, "uniqueorderid");
            traded[order] += motilal_num(trade, "tradeqty");
            bought_at[order] += motilal_num(trade, "tradeqty") * motilal_trade_price(trade);
        }
    }

    QVector<BrokerOrderInfo> orders;
    for (const QJsonObject& o : *rows.data) {
        const ListingName name = motilal_app_name(o);
        BrokerOrderInfo info;
        info.order_id = motilal_text(o, "uniqueorderid");
        info.exchange_order_id = motilal_text(o, "orderid");
        info.symbol = name.symbol;
        info.exchange = name.exchange;
        info.side = motilal_text(o, "buyorsell").toLower();
        info.order_type = motilal_order_type(o);
        info.product_type = motilal_product(o, "producttype");
        info.quantity = motilal_num(o, "orderqty");
        info.price = motilal_num(o, "price");
        info.trigger_price = info.stop_price = motilal_num(o, "triggerprice");
        info.status = motilal_order_state(o);
        if (info.status != QLatin1String("rejected"))
            info.filled_qty = motilal_num(o, "totalqtytraded");
        if (info.filled_qty > 0 && traded.value(info.order_id) > 0)
            info.avg_price = bought_at.value(info.order_id) / traded.value(info.order_id);
        info.timestamp = motilal_time(o, {"entrydatetime", "recordinserttime", "lastmodifiedtime"});
        info.message = motilal_text(o, "error");
        orders.append(info);
    }
    return {true, orders};
}

ApiResponse<QVector<BrokerFill>> MotilalBroker::get_fills(const BrokerCredentials& creds) {
    const auto rows = book(creds, "book/v4/gettradebook");
    if (!rows.success)
        return {false, std::nullopt, rows.error};
    QVector<BrokerFill> fills;
    for (const QJsonObject& o : *rows.data) {
        const auto side = order_side_from_str(motilal_text(o, "buyorsell"));
        if (!side)
            continue;
        const ListingName name = motilal_app_name(o);
        BrokerFill fill;
        fill.fill_id = motilal_text(o, "tradeno");
        fill.order_id = motilal_text(o, "uniqueorderid");
        fill.symbol = name.symbol;
        fill.exchange = name.exchange;
        fill.product_type = motilal_product(o, "producttype");
        fill.side = *side;
        fill.quantity = motilal_num(o, "tradeqty");
        fill.price = motilal_trade_price(o);
        fill.timestamp = motilal_time(o, {"tradetime"});
        fills.append(fill);
    }
    return {true, fills};
}

// ── Portfolio ───────────────────────────────────────────────────────────────

ApiResponse<QVector<BrokerPosition>> MotilalBroker::get_positions(const BrokerCredentials& creds) {
    const auto rows = book(creds, "book/v4/getposition");
    if (!rows.success)
        return {false, std::nullopt, rows.error};
    QVector<BrokerPosition> positions;
    for (const QJsonObject& o : *rows.data) {
        // What came in from yesterday counts at yesterday's close in one pair of results, and at the
        // price that was paid for it in the other.
        const double today = motilal_num(o, "marktomarket") + motilal_num(o, "bookedprofitloss");
        const bool both = o.contains("actualmarktomarket");
        BrokerPosition p;
        p.quantity = motilal_num(o, "buyquantity") - motilal_num(o, "sellquantity");
        p.pnl = both ? motilal_num(o, "actualmarktomarket") + motilal_num(o, "actualbookedprofitloss") : today;
        p.day_pnl = today;
        if (p.quantity == 0 && p.pnl == 0 && today == 0)
            continue;
        const ListingName name = motilal_app_name(o);
        p.symbol = name.symbol;
        p.exchange = name.exchange;
        p.product_type = motilal_product(o, "productname");
        p.multiplier = p.exchange == QLatin1String("MCX") ? 0.0 : 1.0; // of commodities it does not say it
        p.ltp = motilal_num(o, "LTP");
        p.side = p.quantity > 0 ? "LONG" : p.quantity < 0 ? "SHORT" : "";
        const bool sold = p.quantity < 0;
        const double opened = motilal_num(o, sold ? "daysellquantity" : "daybuyquantity") +
                              motilal_num(o, sold ? "cfsellquantity" : "cfbuyquantity");
        if (opened > 0)
            p.avg_price = (motilal_num(o, sold ? "daysellamount" : "daybuyamount") +
                           motilal_num(o, sold ? "cfsellamount" : "cfbuyamount")) /
                          opened;
        if (p.quantity != 0 && p.ltp > 0 && p.avg_price > 0)
            p.pnl_pct = (p.ltp - p.avg_price) / p.avg_price * (sold ? -100.0 : 100.0);
        positions.append(p);
    }
    return {true, positions};
}

ApiResponse<QVector<BrokerHolding>> MotilalBroker::get_holdings(const BrokerCredentials& creds) {
    const auto rows = book(creds, "report/v3/getdpholding");
    if (!rows.success)
        return {false, std::nullopt, rows.error};
    QVector<BrokerHolding> holdings;
    QVector<QString> names;
    for (const QJsonObject& o : *rows.data) {
        BrokerHolding h;
        // The "Total Quantity", as of this morning: sales are only counted apart until the next day ("blockedquantity",
        // against "executed or pending orders": invest.motilaloswal.com/moapi).
        h.quantity = motilal_num(o, "dpquantity");
        if (!(h.quantity > 0))
            continue;
        // By its number at one of the two exchanges; its name is "RELAXO EQ".
        ListingName name = app_name({}, "NSE", kMotilalId, motilal_text(o, "nsesymboltoken").toLongLong());
        if (name.symbol.isEmpty())
            name = app_name({}, "BSE", kMotilalId, motilal_text(o, "bsescripcode").toLongLong());
        h.symbol = name.symbol.isEmpty() ? motilal_text(o, "scripname") : name.symbol;
        h.exchange = name.exchange;
        h.avg_price = motilal_num(o, "buyavgprice");
        h.invested_value = h.quantity * h.avg_price;
        holdings.append(h);
        names.append(h.exchange + ':' + h.symbol);
    }
    const auto quotes = get_quotes(creds, names); // it says nothing about what they are worth
    if (!quotes.success)
        LOG_WARN(kMotilalTag,
                 logf("No last prices for the holdings", {{"broker", kMotilalId}, {"error", quotes.error}}));
    QHash<QString, BrokerQuote> prices;
    for (const BrokerQuote& quote : quotes.data.value_or(QVector<BrokerQuote>()))
        prices.insert(quote.symbol, quote);
    for (qsizetype i = 0; i < holdings.size(); ++i) {
        BrokerHolding& h = holdings[i];
        const BrokerQuote quote = prices.value(names.at(i));
        h.ltp = quote.ltp;
        h.prev_close = quote.close;
        h.current_value = h.quantity * h.ltp;
        if (h.ltp > 0 && h.avg_price > 0) {
            h.pnl = h.current_value - h.invested_value;
            h.pnl_pct = h.pnl / h.invested_value * 100.0;
        }
    }
    return {true, holdings};
}

ApiResponse<BrokerFunds> MotilalBroker::get_funds(const BrokerCredentials& creds) {
    const auto rows = book(creds, "report/v3/getreportmargindetail");
    if (!rows.success)
        return {false, std::nullopt, rows.error};
    // A statement of numbered lines: 100 = 200 (cash 201, shares 220, …) - 300 (used) + 400 (result) - 500
    QHash<int, double> lines;
    for (const QJsonObject& row : *rows.data)
        lines.insert(motilal_text(row, "srno").toInt(), motilal_num(row, "amount"));
    if (!lines.contains(100) && !lines.contains(102))
        return {false, std::nullopt, "Motilal Oswal's answer has no balance in it."};
    BrokerFunds funds;
    funds.available_balance = lines.contains(100) ? lines.value(100) : lines.value(102);
    funds.used_margin = lines.value(300);
    funds.total_balance = funds.available_balance + funds.used_margin;
    funds.collateral = lines.value(220);
    return {true, funds};
}

// ── Prices ──────────────────────────────────────────────────────────────────

ApiResponse<QVector<BrokerQuote>> MotilalBroker::get_quotes(const BrokerCredentials& creds,
                                                            const QVector<QString>& symbols) {
    QVector<BrokerQuote> quotes;
    QString error;
    for (const QuoteTarget& target : quote_targets(symbols, kMotilalId)) {
        // One instrument a call. Indices have a call of their own: another name for the exchange,
        // prices in rupees instead of paise, and a list for an answer.
        const bool index = target.listing.instrument_type == InstrumentType::INDEX;
        const qint64 token = target.listing.instrument_token;
        const auto answer =
            index ? ask(creds, "report/v3/getindexltpdata",
                        {{"exchangename", target.listing.brexchange}, {"scripcode", QString::number(token)}})
                  : ask(creds, "report/v3/getltpdata", {{"exchange", target.listing.brexchange}, {"scripcode", token}});
        if (!answer.success || !answer.data) {
            error = answer.error;
            if (!answer.data || error.startsWith(kMotilalExpired)) // the next one would fare no better
                break;
            continue;
        }
        const QJsonValue data = answer.data->value("data");
        const QJsonObject o = data.isArray() ? data.toArray().at(0).toObject() : data.toObject();
        const auto price = [&o, index](const char* key) { return motilal_num(o, key) / (index ? 1.0 : 100.0); };
        BrokerQuote quote;
        quote.ltp = price("ltp");
        if (!(quote.ltp > 0) || motilal_text(o, "scripcode").toLongLong() != token)
            continue;
        quote.open = price("open");
        quote.high = price("high");
        quote.low = price("low");
        quote.close = price("close"); // of the previous session
        quote.bid = price("bid");
        quote.ask = price("ask");
        quote.volume = motilal_num(o, "volume");
        quotes.append(target.named(quote));
    }
    if (quotes.isEmpty() && !error.isEmpty())
        return {false, std::nullopt, error};
    return {true, quotes};
}

ApiResponse<MarketDepth> MotilalBroker::get_market_depth(const BrokerCredentials& creds, const QString& symbol,
                                                         const QString& exchange) {
    const auto listing = broker_listing(symbol, exchange, kMotilalId);
    if (!listing)
        return {false, std::nullopt, no_listing_reason(symbol, exchange, kMotilalId, kMotilalName)};
    if (listing->instrument_type == InstrumentType::INDEX)
        return {false, std::nullopt, listing->symbol + " is an index: nobody bids for it."};
    const auto answer = ask(creds, "report/v3/getmarketdepth",
                            {{"exchange", listing->brexchange}, {"scripcode", listing->instrument_token}});
    if (!answer.success)
        return {false, std::nullopt, answer.error};
    const QJsonObject data = answer.data->value("data").toObject();
    const auto side = [&data](const char* name, bool highest_first) {
        QVector<DepthLevel> levels;
        const QJsonArray rows = data.value(QLatin1String(name)).toArray();
        for (const QJsonValue& row : rows) {
            const QJsonObject o = row.toObject();
            const DepthLevel level{motilal_num(o, "price") / 100.0, qRound(motilal_num(o, "quantity")),
                                   qRound(motilal_num(o, "numberoforders"))};
            if (level.price > 0)
                levels.append(level);
        }
        std::stable_sort(levels.begin(), levels.end(), [highest_first](const DepthLevel& a, const DepthLevel& b) {
            return highest_first ? a.price > b.price : a.price < b.price;
        });
        return levels;
    };
    MarketDepth depth;
    depth.symbol = listing->symbol;
    depth.exchange = listing->exchange;
    depth.bids = side("buy", true);
    depth.asks = side("sell", false);
    return {true, depth};
}

// It has the last closing day of a whole exchange and nothing before that: one bar is no history.
ApiResponse<QVector<BrokerCandle>> MotilalBroker::get_history(const BrokerCredentials&, const QString&, const QString&,
                                                              const QString&, const QString&) {
    return {false, std::nullopt, "Motilal Oswal's API has no price history."};
}

} // namespace fincept::trading
