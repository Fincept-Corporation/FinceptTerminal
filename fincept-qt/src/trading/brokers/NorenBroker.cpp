#include "trading/brokers/NorenBroker.h"

#include "trading/brokers/BrokerClientOrderId.h"
#include "trading/brokers/BrokerHttp.h"
#include "trading/brokers/BrokerListing.h"
#include "trading/brokers/BrokerTokenUtil.h"
#include "trading/brokers/LongerBars.h"
#include "trading/brokers/LostAnswer.h"
#include "trading/brokers/MarketProtection.h"
#include "trading/brokers/NorenQuotes.h"
#include "trading/brokers/angelone/BrokerBars.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QUrl>
#include <QUrlQuery>

#include <algorithm>
#include <cmath>

namespace fincept::trading {
namespace {

QString noren_text(const QJsonObject& row, const char* key) {
    return row.value(QLatin1String(key)).toVariant().toString().trimmed();
}

double noren_num(const QJsonObject& row, const char* key) {
    return row.value(QLatin1String(key)).toVariant().toDouble();
}

double noren_first_num(const QJsonObject& row, std::initializer_list<const char*> keys) {
    for (const char* key : keys) {
        if (const double value = noren_num(row, key); value != 0)
            return value;
    }
    return 0;
}

// The rows of an answer: a list of them (now and then a list in a list), a single one without its
// list, or rows that are JSON texts themselves (daily bars).
QVector<QJsonObject> noren_rows(const QJsonValue& answer) {
    if (answer.isObject())
        return {answer.toObject()};
    if (answer.isString())
        return {QJsonDocument::fromJson(answer.toString().toUtf8()).object()};
    QVector<QJsonObject> rows;
    const QJsonArray items = answer.toArray();
    for (const QJsonValue& item : items)
        rows += noren_rows(item);
    return rows;
}

// `Error Occurred : 5 "no data"`, "No Data :  ": there is nothing in the book. Only as the whole
// message, since a refusal may well have the words in it.
bool noren_is_empty(const QString& error) {
    QString letters = error.toLower();
    letters.removeIf([](QChar c) { return !c.isLetter(); });
    return letters == QLatin1String("nodata") || letters == QLatin1String("erroroccurrednodata");
}

// "Rate_Limited: too many requests …", "Order Recieved 41 in a current minute exceeds Limit 40 for user"
bool noren_too_fast(const QString& error) {
    return error.contains(QLatin1String("limit"), Qt::CaseInsensitive);
}

// Its times are Indian ones, the date first or last. Before 2000: it had none.
QString noren_time(const QString& text) {
    for (const char* format : {"HH:mm:ss dd-MM-yyyy", "dd-MM-yyyy HH:mm:ss"}) {
        const QString time = ist_iso_time(text, QLatin1String(format));
        if (!time.isEmpty())
            return time.startsWith(QLatin1String("19")) ? QString() : time;
    }
    return {};
}

QString noren_product(ProductType product) {
    switch (product) {
        case ProductType::Intraday:
            return QStringLiteral("I");
        case ProductType::Delivery:
            return QStringLiteral("C");
        case ProductType::Margin:
            return QStringLiteral("M");
        case ProductType::MTF:
            return QStringLiteral("F");
        case ProductType::CoverOrder:
            return QStringLiteral("H");
        case ProductType::BracketOrder:
            return QStringLiteral("B");
    }
    return {};
}

QString noren_order_state(const QString& word, double filled) {
    static const QHash<QString, QString> kOwnWords{
        {"reject", "rejected"},
        {"new", "pending"},
        {"open pending", "pending"},
        {"order pending", "pending"},
        {"order ack", "pending"},
        {"amo open", "pending"},
        {"amo modified", "pending"},
        {"amo canceled", "cancelled"},
        {"replaced", "open"}, // its terms were
        {"after market order req received", "pending"},
    };
    const QString plain = word.toLower().replace(QLatin1Char('_'), QLatin1Char(' '));
    const QString state = kOwnWords.value(plain, order_state(plain));
    return state == QLatin1String("open") && filled > 0 ? QStringLiteral("partial") : state;
}

QDate noren_day_of(const BrokerCandle& bar) {
    return QDateTime::fromMSecsSinceEpoch(bar.timestamp, ist_zone()).date();
}

QDateTime noren_midnight(QDate day) {
    return QDateTime(day, QTime(0, 0), ist_zone());
}

// Its name begins with a capital in some answers.
QString noren_gtt_id(const QJsonObject& row) {
    const QString id = noren_text(row, "al_id");
    return id.isEmpty() ? noren_text(row, "Al_id") : id;
}

// One bar of either chart call at `time`. Its high and low can miss the open or the close (daily
// bars of BSE indices) or be 0, and its volume negative when the exchange starts counting anew.
BrokerCandle noren_bar(const QJsonObject& row, const QDateTime& time) {
    BrokerCandle bar;
    bar.timestamp = time.toMSecsSinceEpoch();
    bar.close = noren_num(row, "intc");
    const auto price = [&row, &bar](const char* key) {
        const double given = noren_num(row, key);
        return given > 0 ? given : bar.close;
    };
    bar.open = price("into");
    bar.high = std::max({price("inth"), bar.open, bar.close});
    bar.low = std::min({price("intl"), bar.open, bar.close});
    bar.volume = std::max(0.0, noren_num(row, "intv"));
    bar.oi = noren_num(row, "oi");
    return bar;
}

// Asked for several days at once, the platform puts the first minute of the next day into the last
// bar of each day. `minutes`, which it gets right, make those bars again.
void noren_mend_last_bars(QVector<BrokerCandle>& bars, const QVector<BrokerCandle>& minutes) {
    for (qsizetype i = 0; i + 1 < bars.size(); ++i) {
        BrokerCandle& last = bars[i];
        const QDate day = noren_day_of(last);
        if (day == noren_day_of(bars[i + 1]))
            continue;
        auto minute = std::lower_bound(minutes.cbegin(), minutes.cend(), last.timestamp,
                                       [](const BrokerCandle& m, int64_t time) { return m.timestamp < time; });
        if (minute == minutes.cend() || noren_day_of(*minute) != day)
            continue; // no minutes that far back
        BrokerCandle own = *minute;
        own.timestamp = last.timestamp;
        for (++minute; minute != minutes.cend() && noren_day_of(*minute) == day; ++minute) {
            own.high = std::max(own.high, minute->high);
            own.low = std::min(own.low, minute->low);
            own.close = minute->close;
            own.volume += minute->volume;
            own.oi = minute->oi;
        }
        last = own;
    }
}

} // namespace

// ── Requests ────────────────────────────────────────────────────────────────

ProductType NorenBroker::product_from_wire(const QString& wire_product) const {
    static const QHash<QString, ProductType> kOwn{
        {"F", ProductType::MTF},          {"H", ProductType::CoverOrder},    {"CO", ProductType::CoverOrder},
        {"B", ProductType::BracketOrder}, {"BO", ProductType::BracketOrder},
    };
    const auto own = kOwn.constFind(wire_product.trimmed().toUpper());
    return own == kOwn.cend() ? product_from_broker_str(wire_product) : *own;
}

QMap<QString, QString> NorenBroker::auth_headers(const BrokerCredentials& creds) const {
    if (!site_.session_in_header)
        return {{"Content-Type", "application/x-www-form-urlencoded"}};
    return {{"Content-Type", "text/plain"}, {"Authorization", "Bearer " + creds.access_token}};
}

// The platform cuts a request at every "&" before it reads the JSON, so the one in "M&M-EQ" must
// not be there in plain; percent signs would reach the exchange as they are.
QByteArray NorenBroker::request_text(const QJsonObject& fields) {
    return "jData=" + QJsonDocument(fields).toJson(QJsonDocument::Compact).replace('&', "\\u0026");
}

QString NorenBroker::sha256(const QString& text) {
    return QString::fromLatin1(QCryptographicHash::hash(text.toUtf8(), QCryptographicHash::Sha256).toHex());
}

QString NorenBroker::login_code(const QString& pasted, const QString& name) {
    const QString text = pasted.trimmed();
    if (!text.contains(name + QLatin1Char('=')))
        return text;
    const QString query = text.section(QLatin1Char('?'), -1).section(QLatin1Char('#'), 0, 0);
    return QUrlQuery(query).queryItemValue(name, QUrl::FullyDecoded);
}

QString NorenBroker::login_refusal(const BrokerHttpResponse& resp) const {
    QString why = noren_text(resp.json, "emsg").simplified();
    if (why.isEmpty())
        why = resp.error.isEmpty() ? our_name() + " gave no session" : resp.error;
    if (why.contains(QLatin1String("Invalid IP"), Qt::CaseInsensitive))
        why += ": " + our_name() + " answers only the internet address registered for the API key";
    return why.endsWith(QLatin1Char('.')) ? why : why + '.';
}

QString NorenBroker::trouble(const BrokerHttpResponse& resp) const {
    const QJsonDocument answer = QJsonDocument::fromJson(resp.raw_body.toUtf8());
    const QJsonObject said = answer.isArray() ? answer.array().at(0).toObject() : answer.object();
    const QString state = noren_text(said, "stat"); // "Ok", "Oi created", …
    const bool refused = state.compare(QLatin1String("Not_Ok"), Qt::CaseInsensitive) == 0;
    if (resp.success && !refused && state != QLatin1String("Invalid Oi")) // no such GTT order
        return {};
    QString why = noren_text(said, "emsg").simplified();
    if (why.contains(QLatin1String("Invalid IP"), Qt::CaseInsensitive))
        return why + ". " + our_name() + " answers only the internet address registered for the API key.";
    // Without a word 401 and 403 mean the session, unless a web page says that someone else refused.
    const bool wordless = why.isEmpty() && !resp.raw_body.contains(QLatin1Char('<'));
    if (noren_session_expired(why) || (wordless && (resp.status_code == 401 || resp.status_code == 403))) {
        return QStringLiteral("[TOKEN_EXPIRED] The %1 session has ended, sign in again.").arg(our_name()) +
               (why.isEmpty() ? QString() : " (" + why + ')');
    }
    if (why.isEmpty() && !resp.success)
        why = http_failure(resp);
    return why.isEmpty() ? our_name() + " refused this without a reason." : why;
}

ApiResponse<QJsonValue> NorenBroker::ask(const BrokerCredentials& creds, const QString& call, QJsonObject fields,
                                         bool chart) const {
    fields["uid"] = creds.user_id;
    QByteArray body = request_text(fields);
    QMap<QString, QString> headers = auth_headers(creds);
    if (chart || !site_.session_in_header) { // the two chart calls look for the session nowhere else
        body += "&jKey=" + creds.access_token.toUtf8();
        headers = {{"Content-Type", "application/x-www-form-urlencoded"}};
    }
    const auto resp =
        BrokerHttp::instance().post_raw(QLatin1String(base_url()) + QLatin1Char('/') + call, body, headers);
    if (const QString why = trouble(resp); !why.isEmpty())
        return {false, std::nullopt, why};
    if (chart && resp.raw_body.trimmed().isEmpty())
        return {true, QJsonArray()}; // no trading days in that time
    const QJsonDocument answer = QJsonDocument::fromJson(resp.raw_body.toUtf8());
    if (answer.isNull())
        return {false, std::nullopt, our_name() + " gave no readable answer: outcome unknown."};
    return {true, answer.isArray() ? QJsonValue(answer.array()) : QJsonValue(answer.object())};
}

ApiResponse<QVector<QJsonObject>> NorenBroker::book(const BrokerCredentials& creds, const QString& call,
                                                    QJsonObject fields) const {
    fields["actid"] = creds.user_id;
    const auto answer = ask(creds, call, fields);
    if (!answer.success && !noren_is_empty(answer.error))
        return {false, std::nullopt, answer.error};
    return {true, noren_rows(answer.data.value_or(QJsonArray()))};
}

// ── Orders ──────────────────────────────────────────────────────────────────

struct NorenBroker::Terms {
    QJsonObject fields;
    QString note;    // what the user should know about them
    QString problem; // why there is no such order
};

NorenBroker::Terms NorenBroker::terms_of(const BrokerCredentials& creds, const Instrument& listing,
                                         const UnifiedOrder& order) const {
    const auto refuse = [](const QString& why) { return Terms{{}, {}, why}; };
    if (listing.instrument_type == InstrumentType::INDEX)
        return refuse(listing.symbol +
                      " is an index and cannot be traded itself. Choose one of its futures or options.");
    if (order.product_type == ProductType::CoverOrder || order.product_type == ProductType::BracketOrder)
        return refuse(our_name() + " takes no bracket or cover orders from an API. Place a regular order instead.");
    if (order.product_type == ProductType::MTF && !site_.mtf)
        return refuse(our_name() + " takes no margin trading (MTF) orders from an API.");
    if (order.product_type == ProductType::Intraday && !site_.intraday_on_bfo &&
        listing.exchange == QLatin1String("BFO"))
        return refuse(our_name() + " takes no intraday orders for BSE derivatives. Choose Margin (NRML).");

    const bool stop = order.order_type == OrderType::StopLoss || order.order_type == OrderType::StopLossLimit;
    double limit = order.price;
    QString note;
    if (order.order_type == OrderType::Market || order.order_type == OrderType::StopLoss) {
        MarketProtection market = market_protection(listing, order.side, order.stop_price);
        if (!stop) {
            const auto quote = quote_of(creds, listing.brexchange, listing.instrument_token);
            if (!quote.success || !quote.data)
                return refuse(quote.error);
            market.reference = noren_num(*quote.data, "lp");
            market.lower_band = noren_num(*quote.data, "lc");
            market.upper_band = noren_num(*quote.data, "uc");
        }
        const auto protected_price = protected_limit(market);
        if (!protected_price)
            return refuse(our_name() + " takes no market orders from an API, and there is no price of " +
                          listing.symbol + " to make a limit order from. Place a limit order.");
        limit = *protected_price;
        note = protection_note(our_name(), tick_price_text(limit, listing.tick_size), stop);
    }

    QJsonObject fields{
        {"exch", listing.brexchange},
        {"tsym", listing.brsymbol},
        {"qty", QString::number(qRound64(order.quantity))},
        {"prc", tick_price_text(limit, listing.tick_size)},
        {"prd", noren_product(order.product_type)},
        {"trantype", order.side == OrderSide::Buy ? "B" : "S"},
        {"prctyp", stop ? "SL-LMT" : "LMT"},
    };
    if (stop) // with a plain limit it is refused
        fields["trgprc"] = tick_price_text(order.stop_price, listing.tick_size);
    return {fields, note, {}};
}

OrderPlaceResponse NorenBroker::place_order(const BrokerCredentials& creds, const UnifiedOrder& order) {
    const QString validity = order.validity.isEmpty() ? QStringLiteral("DAY") : order.validity.toUpper();
    if (validity != QLatin1String("DAY") && validity != QLatin1String("IOC"))
        return {false, {}, our_name() + " takes DAY and IOC orders, not " + validity + '.'};
    const auto listing = broker_listing(order.symbol, order.exchange, our_id());
    if (!listing)
        return {false, {}, no_listing_reason(order.symbol, order.exchange, our_id(), our_name())};
    const Terms terms = terms_of(creds, *listing, order);
    if (!terms.problem.isEmpty())
        return {false, {}, terms.problem};

    const QString remarks = client_order_ref_for(order, 20);
    QJsonObject fields = terms.fields;
    fields["actid"] = creds.user_id;
    fields["ret"] = validity;
    fields["dscqty"] = "0";
    fields["remarks"] = remarks;
    fields["ordersource"] = "API";
    if (order.amo) // any other value is refused
        fields["amo"] = "Yes";
    const auto answer = ask(creds, "PlaceOrder", fields);
    QString order_id = noren_text(answer.data.value_or(QJsonValue()).toObject(), "norenordno");
    // No answer says nothing about the order, and the platform takes a second one with the same
    // remarks as well: look whether the first is there.
    if (order_id.isEmpty() && (answer.success || answer_lost(answer.error)))
        order_id = order_with_remarks(creds, remarks);
    if (!order_id.isEmpty())
        return {true, order_id, {}, terms.note};
    if (answer.success)
        return {false, {}, our_name() + " gave no number for the order: outcome unknown. Look in the order book."};
    return {false, {}, answer.error};
}

QString NorenBroker::order_with_remarks(const BrokerCredentials& creds, const QString& remarks) const {
    const QVector<QJsonObject> orders = book(creds, "OrderBook").data.value_or(QVector<QJsonObject>());
    for (const QJsonObject& order : orders) {
        if (noren_text(order, "remarks") == remarks)
            return noren_text(order, "norenordno");
    }
    return {};
}

OrderPlaceResponse NorenBroker::change_order(const BrokerCredentials& creds, const OrderChange& change) {
    const auto refuse = [&change](const QString& why) { return OrderPlaceResponse{false, change.now.order_id, why}; };
    const auto listing = broker_listing(change.now.symbol, change.now.exchange, our_id());
    if (!listing)
        return refuse(no_listing_reason(change.now.symbol, change.now.exchange, our_id(), our_name()));
    const auto side = order_side_from_str(change.now.side);
    if (!side)
        return refuse("The order does not say whether it buys or sells. Cancel it and place a new one.");
    UnifiedOrder wanted;
    wanted.side = *side;
    wanted.order_type = change.type;
    wanted.quantity = change.quantity; // of the whole order, as the platform wants it
    wanted.price = change.price;
    wanted.stop_price = change.stop_price;
    wanted.product_type = product_from_wire(change.now.product_type);
    const Terms terms = terms_of(creds, *listing, wanted);
    if (!terms.problem.isEmpty())
        return refuse(terms.problem);

    QJsonObject fields = terms.fields;
    fields.remove("prd"); // these two stay what they are
    fields.remove("trantype");
    fields["norenordno"] = change.now.order_id;
    fields["ret"] = "DAY"; // an IOC order does not rest
    fields["ordersource"] = "API";
    const auto answer = ask(creds, "ModifyOrder", fields);
    if (!answer.success || !answer.data)
        return refuse(answer.error);
    const QString order_id = noren_text(answer.data->toObject(), "result");
    return {true, order_id.isEmpty() ? change.now.order_id : order_id, {}, terms.note};
}

ApiResponse<QJsonObject> NorenBroker::cancel_order(const BrokerCredentials& creds, const QString& order_id) {
    const auto answer = ask(creds, "CancelOrder", {{"norenordno", order_id}, {"ordersource", "API"}});
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    return {true, answer.data->toObject()};
}

ApiResponse<QVector<BrokerOrderInfo>> NorenBroker::get_orders(const BrokerCredentials& creds) {
    const auto rows = book(creds, "OrderBook");
    if (!rows.success || !rows.data)
        return {false, std::nullopt, rows.error};
    QVector<BrokerOrderInfo> orders;
    orders.reserve(rows.data->size());
    for (const QJsonObject& o : *rows.data) {
        const ListingName name =
            app_name(noren_text(o, "tsym"), noren_text(o, "exch"), our_id(), noren_text(o, "token").toLongLong());
        const QString type = noren_text(o, "prctyp");
        const auto known_type = order_type_from_str(type);
        BrokerOrderInfo info;
        info.order_id = noren_text(o, "norenordno");
        info.exchange_order_id = noren_text(o, "exchordid");
        info.symbol = name.symbol;
        info.exchange = name.exchange;
        info.side = noren_text(o, "trantype") == QLatin1String("B") ? "buy" : "sell";
        info.order_type = known_type ? QLatin1String(order_type_str(*known_type)) : type;
        info.product_type = product_to_broker_str(product_from_wire(noren_text(o, "prd")));
        info.quantity = noren_num(o, "qty");
        info.price = noren_num(o, "prc");
        info.trigger_price = info.stop_price = noren_num(o, "trgprc");
        info.filled_qty = noren_num(o, "fillshares");
        info.avg_price = noren_num(o, "avgprc");
        info.status = noren_order_state(noren_text(o, "status"), info.filled_qty);
        info.timestamp = noren_time(noren_text(o, "norentm"));
        info.message = noren_text(o, "rejreason");
        orders.append(info);
    }
    return {true, orders};
}

ApiResponse<QVector<BrokerFill>> NorenBroker::get_fills(const BrokerCredentials& creds) {
    const auto rows = book(creds, "TradeBook");
    if (!rows.success || !rows.data)
        return {false, std::nullopt, rows.error};
    QVector<BrokerFill> fills;
    for (const QJsonObject& o : *rows.data) {
        const auto side = order_side_from_str(noren_text(o, "trantype"));
        if (!side)
            continue;
        const ListingName name =
            app_name(noren_text(o, "tsym"), noren_text(o, "exch"), our_id(), noren_text(o, "token").toLongLong());
        BrokerFill fill;
        fill.fill_id = noren_text(o, "flid");
        fill.order_id = noren_text(o, "norenordno");
        fill.symbol = name.symbol;
        fill.exchange = name.exchange;
        fill.product_type = product_to_broker_str(product_from_wire(noren_text(o, "prd")));
        fill.side = *side;
        fill.quantity = noren_num(o, "flqty"); // "qty" is the order's
        fill.price = noren_num(o, "flprc");
        fill.timestamp = noren_time(noren_text(o, "fltm"));
        if (fill.timestamp.isEmpty()) // it can be "01-01-1980 00:00:00"
            fill.timestamp = noren_time(noren_text(o, "norentm"));
        fills.append(fill);
    }
    return {true, fills};
}

// ── Portfolio ───────────────────────────────────────────────────────────────

ApiResponse<QVector<BrokerPosition>> NorenBroker::get_positions(const BrokerCredentials& creds) {
    const auto rows = book(creds, "PositionBook");
    if (!rows.success || !rows.data)
        return {false, std::nullopt, rows.error};
    QVector<BrokerPosition> positions;
    for (const QJsonObject& o : *rows.data) {
        const auto factor = [&o](const char* key) {
            const double given = noren_num(o, key);
            return given > 0 ? given : 1.0;
        };
        const double per_point = factor("prcftr") * factor("mult"); // of one piece, as the platform counts it
        BrokerPosition p;
        p.quantity = noren_num(o, "netqty");
        if (o.contains("prcftr") || o.contains("mult"))
            p.multiplier = per_point;
        // What is open and what was closed today, counted from the previous close for what came in
        // from earlier days.
        p.day_pnl = noren_num(o, "urmtom") + noren_num(o, "rpnl");
        p.pnl = *p.day_pnl;
        if (const double paid = noren_num(o, "upldprc"); paid > 0) // in those earlier days
            p.pnl += per_point * (noren_num(o, "cfbuyqty") * (noren_num(o, "cfbuyavgprc") - paid) -
                                  noren_num(o, "cfsellqty") * (noren_num(o, "cfsellavgprc") - paid));
        if (p.quantity == 0 && *p.day_pnl == 0)
            continue;
        const ListingName name =
            app_name(noren_text(o, "tsym"), noren_text(o, "exch"), our_id(), noren_text(o, "token").toLongLong());
        p.symbol = name.symbol;
        p.exchange = name.exchange;
        p.product_type = product_to_broker_str(product_from_wire(noren_text(o, "prd")));
        p.avg_price = noren_first_num(o, {"netupldprc", "netavgprc", "totbuyavgprc"});
        p.ltp = noren_num(o, "lp");
        p.side = p.quantity > 0 ? "LONG" : p.quantity < 0 ? "SHORT" : "";
        if (p.quantity != 0 && p.avg_price > 0 && p.ltp > 0)
            p.pnl_pct = (p.ltp - p.avg_price) / p.avg_price * (p.quantity > 0 ? 100.0 : -100.0);
        positions.append(p);
    }
    return {true, positions};
}

ApiResponse<QVector<BrokerHolding>> NorenBroker::get_holdings(const BrokerCredentials& creds) {
    constexpr int kPrices = 50; // at most: they are asked for one by one
    const auto rows = book(creds, "Holdings", {{"prd", "C"}});
    if (!rows.success || !rows.data)
        return {false, std::nullopt, rows.error};
    QVector<BrokerHolding> holdings;
    int priced = 0;
    for (const QJsonObject& o : *rows.data) {
        const QJsonObject listing = o.value("exch_tsym").toArray().at(0).toObject(); // NSE's, then BSE's
        const qint64 token = noren_text(listing, "token").toLongLong();
        BrokerHolding h;
        // As of this morning. What was sold since ("usedqty") is in the position book: holdings "change on
        // settlement (T+1), not intraday, unlike Positions" (shoonya.com/api-documentation/holdings).
        h.quantity = noren_num(o, "btstqty") + noren_num(o, "holdqty") + noren_num(o, "brkcolqty") +
                     noren_num(o, "unplgdqty") + noren_num(o, "benqty") +
                     std::max(noren_num(o, "npoadqty"), noren_num(o, "dpqty"));
        if (listing.isEmpty() || h.quantity <= 0)
            continue;
        const ListingName name = app_name(noren_text(listing, "tsym"), noren_text(listing, "exch"), our_id(), token);
        h.symbol = name.symbol;
        h.exchange = name.exchange;
        h.avg_price = noren_num(o, "upldprc");
        h.invested_value = h.quantity * h.avg_price;
        if (priced < kPrices) {
            const auto quote = quote_of(creds, noren_text(listing, "exch"), token);
            // Without its price a holding is still one
            h.ltp = quote.success ? noren_num(*quote.data, "lp") : 0.0;
            h.prev_close = quote.success ? noren_num(*quote.data, "c") : 0.0;
            priced = noren_too_fast(quote.error) ? kPrices : priced + 1;
        }
        if (h.ltp > 0) {
            h.current_value = h.quantity * h.ltp;
            h.pnl = h.current_value - h.invested_value;
            h.pnl_pct = h.invested_value > 0 ? h.pnl / h.invested_value * 100.0 : 0.0;
        }
        holdings.append(h);
    }
    return {true, holdings};
}

ApiResponse<BrokerFunds> NorenBroker::get_funds(const BrokerCredentials& creds) {
    const auto answer = ask(creds, "Limits", {{"actid", creds.user_id}});
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    const QJsonObject o = answer.data->toObject();
    BrokerFunds funds;
    funds.used_margin = noren_num(o, "marginused");
    // "daycash" is what the broker lets one trade with on top
    funds.total_balance =
        noren_num(o, "cash") + noren_num(o, "payin") - noren_num(o, "payout") + noren_num(o, "daycash");
    funds.available_balance = funds.total_balance - funds.used_margin;
    funds.collateral = noren_first_num(o, {"collateral", "brkcollamt"}); // of pledged shares; the two overlap
    funds.raw_data = o;
    return {true, funds};
}

// ── Prices ──────────────────────────────────────────────────────────────────

// Measured at Shoonya, one answer in eleven is about another instrument, mostly the NIFTY index.
// Asking again helps, independently of the time before.
ApiResponse<QJsonObject> NorenBroker::quote_of(const BrokerCredentials& creds, const QString& exchange,
                                               qint64 token) const {
    constexpr int kTries = 4;
    const QString number = QString::number(token);
    for (int i = 0; i < kTries; ++i) {
        const auto answer = ask(creds, "GetQuotes", {{"exch", exchange}, {"token", number}});
        if (!answer.success || !answer.data)
            return {false, std::nullopt, answer.error};
        const QJsonObject quote = answer.data->toObject();
        if (noren_text(quote, "token") == number && noren_text(quote, "exch") == exchange)
            return {true, quote};
    }
    return {false, std::nullopt, our_name() + " answered with the prices of another instrument. Try again."};
}

ApiResponse<QVector<BrokerQuote>> NorenBroker::get_quotes(const BrokerCredentials& creds,
                                                          const QVector<QString>& symbols) {
    QVector<BrokerQuote> quotes;
    QString error;
    for (const QuoteTarget& target : quote_targets(symbols, our_id())) {
        const auto answer = quote_of(creds, target.listing.brexchange, target.listing.instrument_token);
        if (answer.success) {
            quotes.append(target.named(noren_quote(*answer.data)));
            continue;
        }
        error = answer.error;
        if (error.startsWith(QLatin1String("[TOKEN_EXPIRED]")))
            return {false, std::nullopt, error};
        if (noren_too_fast(error))
            break;
    }
    if (quotes.isEmpty() && !error.isEmpty())
        return {false, std::nullopt, error};
    return {true, quotes};
}

ApiResponse<MarketDepth> NorenBroker::get_market_depth(const BrokerCredentials& creds, const QString& symbol,
                                                       const QString& exchange) {
    const auto listing = broker_listing(symbol, exchange, our_id());
    if (!listing)
        return {false, std::nullopt, no_listing_reason(symbol, exchange, our_id(), our_name())};
    const auto answer = quote_of(creds, listing->brexchange, listing->instrument_token);
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    MarketDepth depth = noren_depth(*answer.data);
    depth.symbol = listing->symbol;
    depth.exchange = listing->exchange;
    return {true, depth};
}

QString NorenBroker::minute_bars(const BrokerCredentials& creds, const Instrument& listing, const QString& minutes,
                                 const BarRange& range, QVector<BrokerCandle>& bars) const {
    // Asked for more than some 1,500 bars at once it gives up ("504 Server Timeout")
    const int days = std::clamp(minutes.toInt() * 3, 5, 180);
    const auto fetch = [&](const QDateTime& from, const QDateTime& to) -> QString {
        const auto answer = ask(creds, "TPSeries",
                                {{"exch", listing.brexchange},
                                 {"token", QString::number(listing.instrument_token)},
                                 {"st", QString::number(from.toSecsSinceEpoch())},
                                 {"et", QString::number(to.toSecsSinceEpoch())},
                                 {"intrv", minutes}},
                                true);
        if (!answer.success || !answer.data)
            return noren_is_empty(answer.error) ? QString() : answer.error;
        const QVector<QJsonObject> rows = noren_rows(*answer.data);
        for (const QJsonObject& row : rows) {
            QDateTime time = QDateTime::fromString(noren_text(row, "time"), QStringLiteral("dd-MM-yyyy HH:mm:ss"));
            time.setTimeZone(ist_zone());
            if (time.isValid() && noren_num(row, "intc") > 0) // a minute without a trade can be all zeros
                bars.append(noren_bar(row, time));
        }
        return {};
    };
    return for_each_stretch(range, days, fetch);
}

QString NorenBroker::day_bars(const BrokerCredentials& creds, const Instrument& listing, const BarRange& range,
                              QVector<BrokerCandle>& bars) const {
    constexpr int kDays = 730; // of a longer time it leaves the oldest out without a word
    const QString name = site_.day_names.value(listing.symbol, listing.brsymbol);
    const auto fetch = [&](const QDateTime& from, const QDateTime& to) -> QString {
        const auto answer = ask(creds, "EODChartData",
                                {{"sym", listing.brexchange + QLatin1Char(':') + name},
                                 {"from", QString::number(from.toSecsSinceEpoch())},
                                 {"to", QString::number(to.toSecsSinceEpoch())}},
                                true);
        if (!answer.success || !answer.data)
            return noren_is_empty(answer.error) ? QString() : answer.error;
        const QVector<QJsonObject> rows = noren_rows(*answer.data);
        for (const QJsonObject& row : rows) { // "21-SEP-2022"
            const QDate day = QLocale::c().toDate(noren_text(row, "time"), QStringLiteral("dd-MMM-yyyy"));
            if (!day.isValid() || noren_num(row, "intc") <= 0)
                continue;
            bars.append(noren_bar(row, noren_midnight(day)));
            if (!row.contains("intv"))
                bars.last().volume = noren_num(row, "v");
        }
        return {};
    };
    const QString error = for_each_stretch(range, kDays, fetch);
    if (!error.isEmpty())
        return error;
    sort_bars(bars);

    // Today's bar comes with the evening; until then it is in the quote.
    const QDate today = QDateTime::currentDateTimeUtc().toTimeZone(ist_zone()).date();
    if (range.to.date() < today || (!bars.isEmpty() && noren_day_of(bars.last()) >= today))
        return {};
    const auto answer = quote_of(creds, listing.brexchange, listing.instrument_token);
    if (!answer.success || !answer.data)
        return bars.isEmpty() ? answer.error : QString();
    const BrokerQuote quote = noren_quote(*answer.data);
    const bool traded_today =
        QDateTime::fromMSecsSinceEpoch(quote.timestamp, ist_zone()).date() == today && quote.open > 0;
    if (traded_today)
        bars.append({noren_midnight(today).toMSecsSinceEpoch(), quote.open, quote.high, quote.low, quote.ltp,
                     quote.volume, static_cast<double>(quote.oi)});
    return {};
}

ApiResponse<QVector<BrokerCandle>> NorenBroker::get_history(const BrokerCredentials& creds, const QString& symbol,
                                                            const QString& resolution, const QString& from_date,
                                                            const QString& to_date) {
    const QString size = bar_size(resolution);
    const bool of_days = size == QLatin1String("D") || size == QLatin1String("W") || size == QLatin1String("M");
    if (!of_days && !site_.minutes.contains(size))
        return {false, std::nullopt, no_such_bars(our_name(), resolution)};
    const auto listing = broker_listing(symbol, {}, our_id());
    if (!listing)
        return {false, std::nullopt, no_listing_reason(symbol, {}, our_id(), our_name())};

    BarRange range = bar_range(from_date, to_date);
    QVector<BrokerCandle> bars;
    if (of_days) {
        if (range.from.isValid())
            range.from = noren_midnight(first_day_of_bar(range.from.date(), size));
        if (const QString error = day_bars(creds, *listing, range, bars); !error.isEmpty())
            return {false, std::nullopt, error};
        return {true, longer_bars(bars, size)};
    }

    if (const QString error = minute_bars(creds, *listing, size, range, bars); !error.isEmpty())
        return {false, std::nullopt, error};
    sort_bars(bars);
    if (size == QLatin1String("1") || bars.isEmpty())
        return {true, bars};
    // From the last bar of the first day to the first one of the last day
    const auto next_day = [](const BrokerCandle& a, const BrokerCandle& b) {
        return noren_day_of(a) != noren_day_of(b);
    };
    const auto first = std::adjacent_find(bars.cbegin(), bars.cend(), next_day);
    if (first != bars.cend()) {
        const QDate last_day = noren_day_of(bars.last());
        const BarRange ends{QDateTime::fromMSecsSinceEpoch(first->timestamp, ist_zone()), noren_midnight(last_day)};
        QVector<BrokerCandle> minutes;
        if (const QString error = minute_bars(creds, *listing, QStringLiteral("1"), ends, minutes); !error.isEmpty())
            return {false, std::nullopt, error};
        sort_bars(minutes);
        noren_mend_last_bars(bars, minutes);
    }
    return {true, bars};
}

// ── Margin calculator ───────────────────────────────────────────────────────

ApiResponse<BasketMargin> NorenBroker::get_basket_margins(const BrokerCredentials& creds,
                                                          const QVector<UnifiedOrder>& orders) {
    if (orders.isEmpty())
        return {false, std::nullopt, "There is no order to work out the margin of."};
    QJsonObject fields; // of the first order, with the others in a list
    QJsonArray others;
    for (const UnifiedOrder& order : orders) {
        const auto listing = broker_listing(order.symbol, order.exchange, our_id());
        if (!listing)
            return {false, std::nullopt, no_listing_reason(order.symbol, order.exchange, our_id(), our_name())};
        const Terms terms = terms_of(creds, *listing, order);
        if (!terms.problem.isEmpty())
            return {false, std::nullopt, terms.problem};
        if (fields.isEmpty())
            fields = terms.fields;
        else
            others.append(terms.fields);
    }
    fields["actid"] = creds.user_id;
    fields["basketlists"] = others;
    const auto answer = ask(creds, "GetBasketMargin", fields);
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    const QJsonObject o = answer.data->toObject();

    // The answer is the margin of the whole account with these orders in it.
    double before = noren_num(o, "marginusedprev");
    if (!o.contains("marginusedprev")) {
        const auto funds = get_funds(creds);
        if (!funds.success || !funds.data)
            return {false, std::nullopt, funds.error};
        before = funds.data->used_margin;
    }
    const double most = noren_num(o, "marginused");
    BasketMargin basket;
    basket.initial_margin = std::max(0.0, most - before);
    basket.final_margin =
        o.contains("marginusedtrade") ? std::max(0.0, noren_num(o, "marginusedtrade") - before) : basket.initial_margin;
    return {true, basket};
}

ApiResponse<OrderMargin> NorenBroker::get_order_margins(const BrokerCredentials& creds, const UnifiedOrder& order) {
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

// ── GTT ─────────────────────────────────────────────────────────────────────

struct NorenBroker::GttRequest {
    QJsonObject fields;
    QString problem; // why there is no such order
};

// The platform compares the last price with one value ("LTP_A_O": is it above?) or with two, "x"
// above and "y" below, and then sends the order that belongs to it.
NorenBroker::GttRequest NorenBroker::gtt_request(const BrokerCredentials& creds, const GttOrder& order,
                                                 const QString& remarks) const {
    const auto refuse = [](const QString& why) { return GttRequest{{}, why}; };
    const bool pair = order.type == GttOrderType::OCO;
    if (order.triggers.size() != (pair ? 2 : 1))
        return refuse("A GTT order has one trigger, a pair that cancels each other has two.");
    if (pair && !site_.gtt_pairs)
        return refuse(our_name() + "'s API has no pair of GTT orders that cancel each other.");
    const auto listing = broker_listing(order.symbol, order.exchange, our_id());
    if (!listing)
        return refuse(no_listing_reason(order.symbol, order.exchange, our_id(), our_name()));

    const auto leg_of = [&](const GttTrigger& trigger) {
        if (trigger.product != ProductType::Delivery && trigger.product != ProductType::Margin)
            return Terms{{}, {}, our_name() + " takes GTT orders for delivery (CNC) and Margin (NRML) only."};
        UnifiedOrder sent;
        sent.side = trigger.side;
        sent.quantity = trigger.quantity;
        sent.product_type = trigger.product;
        sent.price = trigger.limit_price;
        sent.stop_price = trigger.trigger_price;
        sent.order_type = trigger.limit_price > 0 ? OrderType::Limit : OrderType::StopLoss; // the latter for its limit
        Terms terms = terms_of(creds, *listing, sent);
        terms.fields["prctyp"] = "LMT";
        terms.fields.remove("trgprc");
        terms.fields["actid"] = creds.user_id;
        terms.fields["ret"] = "DAY";
        terms.fields["ordersource"] = "API";
        terms.fields["remarks"] = remarks;
        return terms;
    };

    if (pair) {
        const bool first_above = order.triggers[0].trigger_price > order.triggers[1].trigger_price;
        const GttTrigger& above = order.triggers[first_above ? 0 : 1];
        const GttTrigger& below = order.triggers[first_above ? 1 : 0];
        Terms legs[] = {leg_of(above), leg_of(below)};
        for (Terms& leg : legs) {
            if (!leg.problem.isEmpty())
                return refuse(leg.problem);
            leg.fields["uid"] = creds.user_id;
        }
        const auto value = [&listing](const char* name, const GttTrigger& trigger) {
            return QJsonObject{{"var_name", name}, {"d", tick_price_text(trigger.trigger_price, listing->tick_size)}};
        };
        return {QJsonObject{{"ai_t", "LMT_BOS_O"},
                            {"validity", "GTT"},
                            {"remarks", remarks},
                            {"exch", listing->brexchange},
                            {"tsym", listing->brsymbol},
                            {"oivariable", QJsonArray{value("x", above), value("y", below)}},
                            {"place_order_params", legs[0].fields},
                            {"place_order_params_leg2", legs[1].fields}},
                {}};
    }

    const GttTrigger& trigger = order.triggers.first();
    const Terms leg = leg_of(trigger);
    if (!leg.problem.isEmpty())
        return refuse(leg.problem);
    double last = order.last_price;
    if (last <= 0) {
        const auto quote = quote_of(creds, listing->brexchange, listing->instrument_token);
        if (!quote.success || !quote.data)
            return refuse(quote.error);
        last = noren_num(*quote.data, "lp");
    }
    if (last <= 0 || std::abs(trigger.trigger_price - last) < listing->tick_size / 2)
        return refuse("The trigger has to be above or below the last price of " + listing->symbol + '.');
    QJsonObject fields = leg.fields;
    fields["ai_t"] = trigger.trigger_price > last ? "LTP_A_O" : "LTP_B_O";
    fields["validity"] = "GTT";
    fields["d"] = tick_price_text(trigger.trigger_price, listing->tick_size);
    fields["dscqty"] = "0";
    return {fields, {}};
}

GttPlaceResponse NorenBroker::gtt_place(const BrokerCredentials& creds, const GttOrder& order) {
    const QString remarks = make_client_order_ref(20);
    const GttRequest request = gtt_request(creds, order, remarks);
    if (!request.problem.isEmpty())
        return {false, {}, request.problem};
    const auto answer = ask(creds, order.type == GttOrderType::OCO ? "PlaceOCOOrder" : "PlaceGTTOrder", request.fields);
    if (!answer.success && !answer_lost(answer.error))
        return {false, {}, answer.error};
    QString gtt_id = noren_gtt_id(noren_rows(answer.data.value_or(QJsonArray())).value(0));
    if (gtt_id.isEmpty()) { // the list knows whether it is there
        const auto rows = book(creds, "GetPendingGTTOrder").data.value_or(QVector<QJsonObject>());
        for (const QJsonObject& row : rows) {
            if (noren_text(row, "remarks") == remarks || noren_text(row, "Remarks") == remarks)
                gtt_id = noren_gtt_id(row);
        }
    }
    if (!gtt_id.isEmpty())
        return {true, gtt_id, {}};
    return {
        false, {}, answer.success ? our_name() + " gave no number for the GTT order: outcome unknown." : answer.error};
}

GttOrder NorenBroker::gtt_order(const QJsonObject& row) const {
    QJsonObject o; // "Al_id", "Qty" in some answers, "al_id", "qty" in others
    for (auto it = row.begin(); it != row.end(); ++it)
        o.insert(it.key().toLower(), it.value());
    const ListingName name =
        app_name(noren_text(o, "tsym"), noren_text(o, "exch"), our_id(), noren_text(o, "token").toLongLong());
    const auto leg_of = [&](QJsonObject terms, const QString& variable) {
        for (const char* key : {"trantype", "prctyp", "prd", "qty", "prc"}) { // or they are in the row itself
            if (!terms.contains(QLatin1String(key)))
                terms.insert(QLatin1String(key), o.value(QLatin1String(key)));
        }
        GttTrigger leg;
        leg.trigger_price = noren_num(o, "d");
        const QJsonArray values = o.value("oivariable").toArray();
        for (const QJsonValue& value : values) {
            if (value.toObject().value("var_name").toString() == variable)
                leg.trigger_price = noren_num(value.toObject(), "d");
        }
        leg.side = noren_text(terms, "trantype") == QLatin1String("B") ? OrderSide::Buy : OrderSide::Sell;
        leg.order_type = order_type_from_str(noren_text(terms, "prctyp")).value_or(OrderType::Limit);
        leg.limit_price = leg.order_type == OrderType::Market ? 0.0 : noren_num(terms, "prc");
        leg.quantity = noren_num(terms, "qty");
        leg.product = product_from_wire(noren_text(terms, "prd"));
        return leg;
    };
    GttOrder order;
    order.gtt_id = noren_text(o, "al_id");
    order.symbol = name.symbol;
    order.exchange = name.exchange;
    order.status = "active";
    order.created_at = noren_time(noren_text(o, "norentm"));
    order.triggers.append(leg_of(o.value("place_order_params").toObject(), "x"));
    if (o.contains("place_order_params_leg2")) {
        order.type = GttOrderType::OCO;
        order.triggers.append(leg_of(o.value("place_order_params_leg2").toObject(), "y"));
        // The stop first, then the target: for a sale the lower one
        if (order.triggers.first().side == OrderSide::Sell)
            std::swap(order.triggers[0], order.triggers[1]);
    }
    return order;
}

ApiResponse<QVector<GttOrder>> NorenBroker::gtt_list(const BrokerCredentials& creds) {
    const auto rows = book(creds, "GetPendingGTTOrder");
    if (!rows.success || !rows.data)
        return {false, std::nullopt, rows.error};
    QVector<GttOrder> orders;
    for (const QJsonObject& row : *rows.data)
        orders.append(gtt_order(row));
    return {true, orders};
}

ApiResponse<QJsonObject> NorenBroker::gtt_row(const BrokerCredentials& creds, const QString& gtt_id) const {
    const auto rows = book(creds, "GetPendingGTTOrder");
    if (!rows.success || !rows.data)
        return {false, std::nullopt, rows.error};
    for (const QJsonObject& row : *rows.data) {
        if (noren_gtt_id(row) == gtt_id)
            return {true, row};
    }
    return {false, std::nullopt, our_name() + " has no such GTT order waiting: it has fired or was cancelled."};
}

ApiResponse<GttOrder> NorenBroker::gtt_get(const BrokerCredentials& creds, const QString& gtt_id) {
    const auto row = gtt_row(creds, gtt_id);
    if (!row.success || !row.data)
        return {false, std::nullopt, row.error};
    return {true, gtt_order(*row.data)};
}

ApiResponse<GttOrder> NorenBroker::gtt_modify(const BrokerCredentials& creds, const QString& gtt_id,
                                              const GttOrder& updated) {
    if (!site_.gtt_pairs)
        return {false, std::nullopt, our_name() + "'s API cannot change a GTT order. Cancel it and place a new one."};
    const auto row = gtt_row(creds, gtt_id);
    if (!row.success || !row.data)
        return {false, std::nullopt, row.error};
    const GttOrder now = gtt_order(*row.data);
    GttRequest request = gtt_request(creds, updated, make_client_order_ref(20));
    if (!request.problem.isEmpty())
        return {false, std::nullopt, request.problem};
    // "LTP_A_O" or "LTP_A": up or down stays what it is
    const bool same_kind = noren_text(request.fields, "ai_t").left(5) == noren_text(*row.data, "ai_t").left(5);
    if (now.symbol != updated.symbol || now.exchange != updated.exchange || !same_kind)
        return {false, std::nullopt,
                "A GTT order keeps its instrument, and the side of the last price it waits on. Cancel it and place a "
                "new one."};
    request.fields["al_id"] = gtt_id;
    const auto answer =
        ask(creds, updated.type == GttOrderType::OCO ? "ModifyOCOOrder" : "ModifyGTTOrder", request.fields);
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    GttOrder order = updated;
    order.gtt_id = gtt_id;
    order.status = "active";
    order.created_at = now.created_at;
    return {true, order};
}

ApiResponse<QJsonObject> NorenBroker::gtt_cancel(const BrokerCredentials& creds, const QString& gtt_id) {
    bool pair = false;
    if (site_.gtt_pairs) { // they have a call of their own
        const auto row = gtt_row(creds, gtt_id);
        if (!row.success || !row.data)
            return {false, std::nullopt, row.error};
        pair = row.data->contains("place_order_params_leg2");
    }
    const auto answer = ask(creds, pair ? "CancelOCOOrder" : "CancelGTTOrder", {{"al_id", gtt_id}});
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    return {true, noren_rows(*answer.data).value(0)};
}

} // namespace fincept::trading
