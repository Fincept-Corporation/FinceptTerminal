// SaxoBankBroker — Saxo Bank's OpenAPI (https://www.developer.saxo/openapi): shares and funds of
// some fifty exchanges, CFDs, currencies, futures and options.
//
// An instrument is a number, the Uic, together with an asset type: 211 is Apple, as "Stock" or as
// "CfdOnStock". instrument_token is "211:Stock", followed by ":<account key>" for what is held in
// another account of the user than the one orders go to.
//
// BrokerCredentials: api_key and api_secret belong to the user's own app at developer.saxo.
// access_token lives for 20 minutes and refresh_token for about twice as long; refresh_session()
// renews both. user_id is the number of the account orders go to. additional_data is JSON
// {"environment": "live" | "sim", "account_key": key of that account, "redirect_uri": the address
// the app is registered with}.

#include "trading/brokers/saxo/SaxoBankBroker.h"

#include "core/market/InstrumentCurrency.h"
#include "core/market/MarketSessions.h"
#include "trading/brokers/BrokerClientOrderId.h"
#include "trading/brokers/BrokerHttp.h"
#include "trading/brokers/BrokerTokenUtil.h"
#include "trading/brokers/TriggerLegs.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMutex>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QSet>
#include <QThread>
#include <QTimeZone>
#include <QUrl>
#include <QUrlQuery>

#include <algorithm>
#include <cmath>

namespace fincept::trading {
namespace {

namespace saxo_mk = fincept::core::market;

// The reference of orders placed as trigger orders starts with this: gtt_list() finds them by it.
const QString kSaxoTriggerRef = QStringLiteral("fingtt");

QString saxo_tr(const char* text) {
    return QCoreApplication::translate("SaxoBankBroker", text);
}

QJsonObject saxo_part(const QJsonObject& row, const char* key) {
    return row.value(QLatin1String(key)).toObject();
}

QString saxo_text(const QJsonObject& row, const char* key) {
    return row.value(QLatin1String(key)).toVariant().toString(); // order numbers come as text or as numbers
}

double saxo_number(const QJsonObject& row, const char* key) {
    return row.value(QLatin1String(key)).toDouble();
}

QStringList saxo_texts(const QJsonValue& list) {
    QStringList texts;
    for (const QJsonValue& text : list.toArray())
        texts.append(text.toString());
    return texts;
}

QString saxo_escaped(const QString& value) {
    return QString::fromLatin1(QUrl::toPercentEncoding(value));
}

// ── Session ─────────────────────────────────────────────────────────────────

QJsonObject saxo_settings(const BrokerCredentials& creds) {
    return QJsonDocument::fromJson(creds.additional_data.toUtf8()).object();
}

bool saxo_is_sim(const BrokerCredentials& creds) {
    return saxo_text(saxo_settings(creds), "environment") == QLatin1String("sim");
}

QString saxo_url(const BrokerCredentials& creds) {
    return saxo_is_sim(creds) ? QStringLiteral("https://gateway.saxobank.com/sim/openapi")
                              : QStringLiteral("https://gateway.saxobank.com/openapi");
}

/// Key of the account orders go to.
QString saxo_account(const BrokerCredentials& creds) {
    const QString key = saxo_text(saxo_settings(creds), "account_key");
    return key.isEmpty() ? creds.user_id : key;
}

QMap<QString, QString> saxo_headers(const BrokerCredentials& creds) {
    return {{"Authorization", "Bearer " + creds.access_token}, {"Accept", "application/json"}};
}

// ── Requests and answers ────────────────────────────────────────────────────

// {"ErrorCode", "Message"}, for bad fields with "ModelState", or the same inside "ErrorInfo"; of
// several orders each has its own. Empty when nothing went wrong.
QString saxo_reason(const QJsonObject& answer) {
    const QJsonObject info = answer.contains("ErrorInfo") ? saxo_part(answer, "ErrorInfo") : answer;
    QStringList text{saxo_text(info, "Message")};
    const QJsonObject fields = saxo_part(info, "ModelState");
    for (auto it = fields.constBegin(); it != fields.constEnd(); ++it)
        text.append(it.key() + ": " + saxo_texts(it.value()).join(' '));
    text.removeAll(QString());
    if (text.isEmpty() && info.contains("ErrorCode"))
        text.append(saxo_text(info, "ErrorCode"));
    if (!text.isEmpty())
        return text.join(' ');
    QString other;
    for (const QJsonValue& order : answer.value("Orders").toArray()) {
        const QString reason = saxo_reason(order.toObject());
        if (reason.isEmpty())
            continue;
        if (saxo_text(saxo_part(order.toObject(), "ErrorInfo"), "ErrorCode") != QLatin1String("OrderNotPlaced"))
            return reason;
        other = reason; // refused only because of the other one, which says why
    }
    return other;
}

QString saxo_error(const BrokerHttpResponse& resp) {
    if (resp.status_code == 401)
        return QStringLiteral("[TOKEN_EXPIRED] ") + saxo_tr("The session at Saxo has ended: sign in again.");
    const QString reason = saxo_reason(resp.json);
    if (!reason.isEmpty())
        return reason;
    if (resp.status_code == 403 && resp.raw_body.contains(QLatin1String("Access Denied")))
        return saxo_tr("Saxo's network refuses this internet address at the moment. Wait a few minutes, and try "
                       "without a VPN.");
    return resp.error.isEmpty() ? saxo_tr("Saxo's answer could not be read.") : resp.error;
}

BrokerHttpResponse saxo_get(const BrokerCredentials& creds, const QString& path) {
    return BrokerHttp::instance().get(saxo_url(creds) + path, saxo_headers(creds));
}

// Every row of a list, however many pages it comes in. An answer that is no list is an error: an
// empty list would say that nothing is there.
ApiResponse<QJsonArray> saxo_list(const BrokerCredentials& creds, const QString& path, const QString& fields,
                                  int* status = nullptr) {
    QUrlQuery query{fields};
    QJsonArray rows;
    for (int page = 0; page < 50; ++page) {
        const auto resp = saxo_get(creds, path + '?' + query.toString(QUrl::FullyEncoded));
        if (status)
            *status = resp.status_code;
        const QJsonValue data = resp.json.value("Data");
        const bool nothing = resp.status_code == 204 || resp.json.value("__count") == QJsonValue(0);
        if (!resp.success || (!data.isArray() && !nothing))
            return {false, std::nullopt, saxo_error(resp)};
        for (const QJsonValue& row : data.toArray())
            rows.append(row);
        // What to ask for next is taken from the link to the next page, not whom.
        const QUrlQuery next{QUrl(saxo_text(resp.json, "__next"))};
        if (next.isEmpty() || data.toArray().isEmpty())
            return {true, rows};
        const auto fields_of_next = next.queryItems(QUrl::FullyEncoded);
        for (const auto& [name, value] : fields_of_next) {
            query.removeAllQueryItems(name);
            query.addQueryItem(name, value);
        }
    }
    return {false, std::nullopt, saxo_tr("Saxo's list has no end.")};
}

// Saxo takes one order a second per session and refuses the next ones.
void saxo_take_turn(const BrokerCredentials& creds) {
    constexpr qint64 kPauseMs = 1050;
    static QMutex mutex;
    static QHash<QString, qint64> free_at; // by session, on this clock
    static QElapsedTimer clock;
    qint64 wait = 0;
    {
        QMutexLocker lock(&mutex);
        if (!clock.isValid())
            clock.start();
        const qint64 now = clock.elapsed();
        free_at.removeIf([now](const auto& it) { return it.value() <= now; });
        qint64& turn = free_at[creds.access_token];
        wait = std::max<qint64>(0, turn - now);
        turn = now + wait + kPauseMs;
    }
    QThread::msleep(static_cast<unsigned long>(wait));
}

// ── Times ───────────────────────────────────────────────────────────────────

QDateTime saxo_moment(const QString& text) {
    static const QRegularExpression kFiner(QStringLiteral("(\\.\\d{3})\\d+")); // Qt reads three decimals
    return QDateTime::fromString(QString(text).replace(kFiner, QStringLiteral("\\1")), Qt::ISODateWithMs);
}

/// The trading day `time` belongs to; on a day off the one before.
QDate saxo_session(const saxo_mk::Venue* venue, const QDateTime& time) {
    if (!venue)
        return time.toUTC().date();
    QDate day = saxo_mk::trading_date(*venue, time);
    for (int back = 0; back < 10 && !saxo_mk::is_trading_day(*venue, day); ++back)
        day = day.addDays(-1);
    return day;
}

// ── Instruments ─────────────────────────────────────────────────────────────

struct SaxoInstrument {
    qint64 uic = 0;
    QString type;
    QString account; // key of the one it is held in; empty = the one orders go to
};

std::optional<SaxoInstrument> saxo_from_token(const QString& token) {
    const QString type = token.section(':', 1, 1);
    const qint64 uic = token.section(':', 0, 0).toLongLong();
    if (uic <= 0)
        return std::nullopt;
    return SaxoInstrument{uic, type.isEmpty() ? QStringLiteral("Stock") : type, token.section(':', 2)};
}

QString saxo_token(qint64 uic, const QString& type) {
    return QString::number(uic) + ':' + type;
}

// What is owned is delivery, everything else is held on margin.
ProductType saxo_product(const QString& type) {
    static const QRegularExpression kOnMargin(QStringLiteral("^(Cfd|Fx)|Futures|Option$"));
    static const QRegularExpression kOutright(
        QStringLiteral("^(Stock|Et[cfn]|Fund|MutualFund|Bond|Rights|Warrant|Certificate|MiniFuture|InlineWarrant|"
                       "CompanyWarrant|CBBC|IpoOnStock|SrdOn)"));
    return kOnMargin.match(type).hasMatch()   ? ProductType::Margin
           : kOutright.match(type).hasMatch() ? ProductType::Delivery
                                              : product_from_broker_str(type);
}

// Shares and funds are bought outright, or as a CFD when it is to be on margin.
bool saxo_make_cfd(SaxoInstrument& in, ProductType product) {
    static const QSet<QString> kOutright{"Stock", "Etf", "Etc", "Etn", "Fund"};
    if (product != ProductType::Margin || !kOutright.contains(in.type))
        return false;
    in.type.prepend(QLatin1String("CfdOn"));
    return true;
}

// Saxo's symbols end with its code of the exchange ("AAPL:xnas"). Mostly that is the ISO one; its
// list of exchanges says where it is not (Madrid: "xmce").
class SaxoExchanges {
  public:
    void read(const BrokerCredentials& creds) {
        QMutexLocker lock(&mutex_); // whoever needs the names waits for them
        if (!iso_.isEmpty() || (last_try_.isValid() && !last_try_.hasExpired(60'000)))
            return;
        last_try_.start();
        const auto list = saxo_list(creds, "/ref/v1/exchanges", "$top=1000");
        for (const QJsonValue& row : list.data.value_or(QJsonArray()))
            iso_.insert(saxo_text(row.toObject(), "Mic").toUpper(), saxo_text(row.toObject(), "IsoMic").toUpper());
    }
    QString iso(const QString& code) {
        QMutexLocker lock(&mutex_);
        const QString known = iso_.value(code.toUpper());
        return known.isEmpty() ? code.toUpper() : known;
    }
    bool knows(const QString& code) {
        QMutexLocker lock(&mutex_);
        return iso_.contains(code.toUpper()) || saxo_mk::venue_by_code(code);
    }

  private:
    QMutex mutex_;
    QHash<QString, QString> iso_;
    QElapsedTimer last_try_;
};

SaxoExchanges& saxo_exchanges() {
    static SaxoExchanges exchanges;
    return exchanges;
}

/// The app's name of an exchange, from an ISO code or another name of it.
QString saxo_place(const QString& code) {
    static const QHash<QString, QString> kOwn{{"ARCX", "ARCA"}, {"ARCA", "ARCA"}, {"XASE", "AMEX"},  {"AMEX", "AMEX"},
                                              {"BATS", "BATS"}, {"FX", "FOREX"},  {"FOREX", "FOREX"}};
    if (kOwn.contains(code))
        return kOwn.value(code);
    const auto* venue = saxo_mk::venue_by_code(code);
    return !venue ? code : venue->calendar == QLatin1String("EURONEXT") ? venue->calendar : venue->id;
}

/// The same for a symbol of Saxo's. Currencies and index CFDs trade on none.
QString saxo_exchange(const QString& symbol, const QString& type, const QString& exchange_id, const QString& currency) {
    QString code = saxo_exchanges().iso(symbol.section(':', 1));
    if (code.isEmpty()) {
        if (type.startsWith(QLatin1String("Fx")))
            return QStringLiteral("FOREX");
        if (type.startsWith(QLatin1String("Cfd")) || exchange_id.isEmpty())
            return QStringLiteral("CFD");
        code = exchange_id.toUpper();
    }
    const QString place = saxo_place(code);
    const auto* venue = saxo_mk::venue_by_code(place);
    // The app takes results on an exchange to be in its currency, so a dollar fund in London has
    // to be somewhere else: "LSE_USD".
    const bool foreign = venue && !venue->currency.isEmpty() && !currency.isEmpty() &&
                         saxo_mk::major_currency(venue->currency) != saxo_mk::major_currency(currency);
    return foreign ? place + '_' + saxo_mk::major_currency(currency) : place;
}

/// The app's name of Saxo's symbol: "AAPL:xnas" → "AAPL", "BRKb:xnys" → "BRK.B".
QString saxo_name(const QString& symbol) {
    static const QRegularExpression kShareClass(QStringLiteral("^([A-Z0-9]+)([a-z])$"));
    const QString name = symbol.section(':', 0, 0);
    const auto match = kShareClass.match(name);
    return match.hasMatch() ? match.captured(1) + '.' + match.captured(2).toUpper() : name;
}

// What two spellings of a ticker have in common: "BRK.B" and "BRKb", "0700" and "00700".
QString saxo_key(const QString& ticker) {
    static const QRegularExpression kZeros(QStringLiteral("^0+(?=\\d+$)"));
    QString key = ticker.toUpper();
    key.removeIf([](QChar c) { return !c.isLetterOrNumber(); });
    return key.remove(kZeros);
}

// What a caller asks for: "NASDAQ:AAPL", "AAPL", "VOD.L", Saxo's own "AAPL:xnas", or with the number
// and the type typed in, "NASDAQ:AAPL:211" and "FOREX:EURUSD:21:FxSpot".
struct SaxoAsk {
    QString ticker;
    QString exchange;
    std::optional<SaxoInstrument> known;
};

SaxoAsk saxo_ask(const QString& name) {
    const QStringList parts = name.trimmed().split(':');
    if (parts.size() > 2)
        return {parts[1], parts[0].toUpper(), saxo_from_token(parts.mid(2).join(':'))};
    if (parts.size() == 2 && parts[1].size() == 4 && parts[1].front().isLower() && saxo_exchanges().knows(parts[1]))
        return {parts[0], saxo_place(saxo_exchanges().iso(parts[1])), std::nullopt};
    SaxoAsk ask{parts.last(), parts.size() == 2 ? parts.first().toUpper() : QString(), std::nullopt};
    const qsizetype dot = ask.ticker.lastIndexOf('.');
    const auto* venue = dot > 0 ? saxo_mk::venue_for_suffix(ask.ticker.mid(dot + 1)) : nullptr;
    if (venue && (ask.exchange.isEmpty() || saxo_mk::venue_by_code(ask.exchange) == venue)) {
        ask.ticker.truncate(dot);
        ask.exchange = venue->id;
    }
    return ask;
}

// The row of a search that `ask` means, or why there is none. The same ticker can be another
// company on another exchange, so in doubt the exchange has to be given.
ApiResponse<SaxoInstrument> saxo_pick(const SaxoAsk& ask, const QJsonArray& rows) {
    struct Match {
        SaxoInstrument instrument;
        QString exchange;
        bool primary = false;
    };
    QVector<Match> exact, near_matches, elsewhere;
    const QString place = saxo_place(ask.exchange.section('_', 0, 0));
    const QString currency = ask.exchange.section('_', 1);
    // A ticker without an exchange means the US listing, as everywhere in the app.
    const auto* market = saxo_mk::venue_by_code(place.isEmpty() ? QStringLiteral("US") : place);
    const QString key = saxo_key(ask.ticker);
    for (const QJsonValue& value : rows) {
        const QJsonObject row = value.toObject();
        const QString symbol = saxo_text(row, "Symbol");
        const QString type = saxo_text(row, "AssetType");
        const QString ticker = symbol.section(':', 0, 0);
        const bool index = type == QLatin1String("CfdOnIndex") && ticker.endsWith(QLatin1String(".I"));
        if (saxo_text(row, "SummaryType") == QLatin1String("ContractOptionRoot") ||
            (saxo_key(ticker) != key && !(index && saxo_key(ticker.chopped(2)) == key)))
            continue;
        const QString id = saxo_text(row, "ExchangeId").toUpper();
        const QString money = saxo_mk::major_currency(saxo_text(row, "CurrencyCode"));
        const qint64 uic = row.value("Identifier").toInteger();
        const Match match{
            {uic, type, {}}, saxo_exchange(symbol, type, id, money), uic == row.value("PrimaryListing").toInteger()};
        const QString where = match.exchange.section('_', 0, 0);
        const auto* venue = saxo_mk::venue_by_code(where);
        if (!place.isEmpty() && (id == ask.exchange || (where == place && (currency.isEmpty() || currency == money))))
            exact.append(match);
        else if ((market && venue && venue->calendar == market->calendar) ||
                 (!place.isEmpty() && !symbol.contains(':'))) // on no exchange at all
            near_matches.append(match);
        else
            elsewhere.append(match);
    }
    QStringList where;
    for (const Match& match : exact + near_matches + elsewhere)
        where.append(match.exchange);
    where.removeDuplicates();
    const QString list = where.join(QStringLiteral(", "));
    if (where.isEmpty())
        return {false, std::nullopt, saxo_tr("Saxo does not have %1.").arg(ask.ticker)};
    if (!place.isEmpty() && exact.isEmpty() && near_matches.isEmpty())
        return {false, std::nullopt, saxo_tr("Saxo has %1 on %2, not on %3.").arg(ask.ticker, list, ask.exchange)};
    QVector<Match> found = !exact.isEmpty() ? exact : !near_matches.isEmpty() ? near_matches : elsewhere;
    if (found.size() > 1 && std::count_if(found.cbegin(), found.cend(), [](const Match& m) { return m.primary; }) == 1)
        found.removeIf([](const Match& m) { return !m.primary; });
    if (found.size() > 1)
        return {false, std::nullopt, saxo_tr("Saxo has several %1 (%2): choose the exchange.").arg(ask.ticker, list)};
    return {true, found.first().instrument};
}

// The instrument behind a name. Saxo has no list of them to download, so each is looked up once.
// `no_answer`: Saxo could not be asked, as opposed to having no such instrument.
ApiResponse<SaxoInstrument> saxo_instrument(const BrokerCredentials& creds, const QString& name,
                                            bool* no_answer = nullptr) {
    struct Answer {
        ApiResponse<SaxoInstrument> found;
        QElapsedTimer age;
    };
    static QMutex mutex;
    static QHash<QString, Answer> answers;

    const QString asked = (saxo_is_sim(creds) ? "sim " : "live ") + name.trimmed();
    {
        QMutexLocker lock(&mutex);
        const auto it = answers.constFind(asked);
        // That there is none is asked again every hour.
        if (it != answers.cend() && (it->found.success || !it->age.hasExpired(3'600'000)))
            return it->found;
    }
    saxo_exchanges().read(creds);
    const SaxoAsk ask = saxo_ask(name);
    if (ask.known)
        return {true, *ask.known};
    if (saxo_key(ask.ticker).isEmpty())
        return {false, std::nullopt, saxo_tr("There is no symbol to look for.")};

    static const QRegularExpression kShareClass(QStringLiteral("^([A-Z0-9]+)[.-]([A-HJ-Z])$")); // ".I" is an index
    QString keyword = ask.ticker.toUpper().remove('/');                                         // "EUR/USD"
    if (const auto match = kShareClass.match(keyword); match.hasMatch())
        keyword = match.captured(1) + match.captured(2).toLower(); // "BRKb"
    if (saxo_place(ask.exchange) == QLatin1String("HKEX"))
        keyword = keyword.rightJustified(5, '0'); // "00700"
    const auto resp = saxo_get(creds, "/ref/v1/instruments?$top=1000&AssetTypes=Stock,Etf,Etc,Etn,Fund,FxSpot,"
                                      "CfdOnIndex,CfdOnFutures,ContractFutures&Keywords=" +
                                          saxo_escaped(keyword));
    const bool not_understood = resp.status_code == 400 || resp.status_code == 404;
    if (!not_understood && (!resp.success || !resp.json.value("Data").isArray())) {
        if (no_answer)
            *no_answer = true;
        return {false, std::nullopt, saxo_error(resp)};
    }
    auto found = saxo_pick(ask, resp.json.value("Data").toArray());
    if (!found.success && resp.json.contains("__next"))
        found.error = saxo_tr("Saxo finds too many instruments for %1. Enter it with its number (Uic): "
                              "EXCHANGE:SYMBOL:UIC.")
                          .arg(ask.ticker);
    QMutexLocker lock(&mutex);
    Answer& answer = answers[asked];
    answer.found = found;
    answer.age.start();
    return found;
}

// The same for a symbol and an exchange apart.
ApiResponse<SaxoInstrument> saxo_instrument_on(const BrokerCredentials& creds, const QString& symbol,
                                               const QString& exchange) {
    return saxo_instrument(creds, exchange.isEmpty() || symbol.contains(':') ? symbol : exchange + ':' + symbol);
}

/// What Saxo allows for an instrument: order types and how long they work, price steps.
ApiResponse<QJsonObject> saxo_rules(const BrokerCredentials& creds, const SaxoInstrument& in, int* status = nullptr) {
    static QMutex mutex;
    static QHash<QString, QPair<QDate, QJsonObject>> known;

    const QString key = (saxo_is_sim(creds) ? "sim " : "live ") + saxo_token(in.uic, in.type);
    const QDate today = QDateTime::currentDateTimeUtc().date();
    {
        QMutexLocker lock(&mutex);
        if (const auto it = known.constFind(key); it != known.cend() && it->first == today)
            return {true, it->second};
    }
    const auto resp = saxo_get(creds, QStringLiteral("/ref/v1/instruments/details/%1/%2?FieldGroups="
                                                     "SupportedOrderTypeSettings")
                                          .arg(in.uic)
                                          .arg(saxo_escaped(in.type)));
    if (status)
        *status = resp.status_code;
    if (!resp.success || resp.json.isEmpty())
        return {false, std::nullopt, saxo_error(resp)};
    QMutexLocker lock(&mutex);
    known.insert(key, {today, resp.json});
    return {true, resp.json};
}

/// `price` on the steps of the instrument; Saxo refuses any other.
double saxo_price(double price, const QJsonObject& rules, bool stop) {
    double step = 0;
    const QJsonObject scheme = saxo_part(rules, "TickSizeScheme");
    if (!scheme.isEmpty()) {
        step = saxo_number(scheme, "DefaultTickSize");
        double reaches = 0;
        for (const QJsonValue& value : scheme.value("Elements").toArray()) {
            const double high = saxo_number(value.toObject(), "HighPrice");
            if (price <= high + 1e-9 && (reaches == 0 || high < reaches)) {
                reaches = high;
                step = saxo_number(value.toObject(), "TickSize");
            }
        }
    }
    if (step <= 0)
        step = saxo_number(rules, stop ? "TickSizeStopOrder" : "TickSizeLimitOrder");
    if (step <= 0)
        step = saxo_number(rules, "TickSize");
    if (step <= 0 && rules.contains("Format")) {
        const QJsonObject format = saxo_part(rules, "Format");
        const QString kind = saxo_text(format, "Format");
        const int decimals = format.value("Decimals").toInt();
        step = kind.contains(QLatin1String("Fractions"))
                   ? std::pow(2.0, -decimals)
                   : std::pow(10.0, -decimals - (kind == QLatin1String("AllowDecimalPips") ? 1 : 0));
    }
    if (step > 0)
        price = std::max(1.0, std::round(price / step)) * step;
    return QString::number(price, 'f', 8).toDouble(); // three steps of 0.1 are not quite 0.3
}

// How much of an instrument the user's accounts hold, by account key.
ApiResponse<QMap<QString, double>> saxo_held(const BrokerCredentials& creds, const SaxoInstrument& in) {
    const auto rows = saxo_list(creds, "/port/v1/positions/me", "$top=1000&FieldGroups=PositionBase");
    if (!rows.data)
        return {false, std::nullopt, rows.error};
    QMap<QString, double> held;
    for (const QJsonValue& value : *rows.data) {
        const QJsonObject base = saxo_part(value.toObject(), "PositionBase");
        if (base.value("Uic").toInteger() == in.uic && saxo_text(base, "AssetType") == in.type)
            held[saxo_text(base, "AccountKey")] += saxo_number(base, "Amount");
    }
    return {true, held};
}

// ── Orders ──────────────────────────────────────────────────────────────────

QString saxo_side(OrderSide side) {
    return side == OrderSide::Buy ? QStringLiteral("Buy") : QStringLiteral("Sell");
}

QString saxo_order_word(OrderType type, const SaxoInstrument& in, const QStringList& offered) {
    switch (type) {
        case OrderType::Market:
            return QStringLiteral("Market");
        case OrderType::Limit:
            return QStringLiteral("Limit");
        case OrderType::StopLossLimit:
            return QStringLiteral("StopLimit");
        case OrderType::StopLoss:
            break;
    }
    // On an exchange the last trade sets a stop off, elsewhere the quote.
    if (offered.contains(QLatin1String("StopIfTraded")))
        return QStringLiteral("StopIfTraded");
    if (offered.contains(QLatin1String("Stop")) || in.type.startsWith(QLatin1String("Fx")))
        return QStringLiteral("Stop");
    return QStringLiteral("StopIfTraded");
}

std::optional<OrderType> saxo_order_type(const QString& word) {
    return word == QLatin1String("StopIfTraded") ? OrderType::StopLoss : order_type_from_str(word);
}

struct SaxoLeg {
    OrderSide side = OrderSide::Buy;
    QString type;
    double quantity = 0;
    double limit = 0;
    double trigger = 0;
    QString duration;
    bool by_hand = false; // made out by a person, not by a program
};

// The prices of an order: a stop order has its trigger in OrderPrice, a stop-limit order its limit
// there and the trigger in StopLimitPrice.
void saxo_put_prices(QJsonObject& form, const QString& type, double limit, double trigger, const QJsonObject& rules) {
    if (type == QLatin1String("Market"))
        return;
    const bool both = type == QLatin1String("StopLimit");
    form["OrderPrice"] =
        both || type == QLatin1String("Limit") ? saxo_price(limit, rules, false) : saxo_price(trigger, rules, true);
    if (both)
        form["StopLimitPrice"] = saxo_price(trigger, rules, true);
}

QJsonObject saxo_leg_form(const SaxoLeg& leg, const SaxoInstrument& in, const QString& account,
                          const QJsonObject& rules) {
    QJsonObject form{{"AccountKey", account},
                     {"Uic", in.uic},
                     {"AssetType", in.type},
                     {"BuySell", saxo_side(leg.side)},
                     {"Amount", leg.quantity},
                     {"OrderType", leg.type},
                     {"OrderDuration", QJsonObject{{"DurationType", leg.duration}}},
                     {"ManualOrder", leg.by_hand}};
    saxo_put_prices(form, leg.type, leg.limit, leg.trigger, rules);
    return form;
}

// How long an order works; empty, with the reason in `refusal`, when Saxo does not have it so.
QString saxo_duration(const UnifiedOrder& order, const QString& type, const QJsonObject& rules, QString& refusal) {
    static const QHash<QString, QString> kWords{
        {"", "DayOrder"},      {"DAY", "DayOrder"},          {"GTC", "GoodTillCancel"},
        {"FOK", "FillOrKill"}, {"IOC", "ImmediateOrCancel"}, {"OPG", "AtTheOpening"},
        {"CLS", "AtTheClose"},
    };
    const QString validity = order.validity.trimmed().toUpper();
    QString duration = kWords.value(validity);
    if (type == QLatin1String("Market") && duration == QLatin1String("GoodTillCancel"))
        duration = QStringLiteral("DayOrder"); // it fills at once, whatever its validity
    QStringList offered;
    for (const QJsonValue& value : rules.value("SupportedOrderTypeSettings").toArray()) {
        if (saxo_text(value.toObject(), "OrderType") == type)
            offered = saxo_texts(value.toObject().value("DurationTypes"));
    }
    if (duration.isEmpty() || (!offered.isEmpty() && !offered.contains(duration)))
        refusal = saxo_tr("Saxo takes no order of this kind for %1 with the validity %2.")
                      .arg(order.symbol, validity.isEmpty() ? QStringLiteral("DAY") : validity);
    return duration;
}

// Why the stop-loss and target of `order` cannot go with it; empty when they can.
QString saxo_exits_refusal(const UnifiedOrder& order, const SaxoInstrument& in, const QString& duration) {
    if (in.type.startsWith(QLatin1String("ContractFutures")) || in.type.startsWith(QLatin1String("FuturesStrategy")))
        return saxo_tr("Saxo attaches no stop-loss or target to an order for futures. Place it without them and "
                       "protect the position once it is filled.");
    if (duration != QLatin1String("DayOrder") && duration != QLatin1String("GoodTillCancel"))
        return saxo_tr("Saxo attaches a stop-loss or target only to orders with the validity DAY or GTC.");
    const bool buy = order.side == OrderSide::Buy;
    const double sign = buy ? 1.0 : -1.0;
    const bool limited = order.order_type == OrderType::Limit || order.order_type == OrderType::StopLossLimit;
    const double entry = limited ? order.price : order.order_type == OrderType::StopLoss ? order.stop_price : 0.0;
    if (order.stop_loss > 0 && order.take_profit > 0 && (order.take_profit - order.stop_loss) * sign <= 0)
        return buy ? saxo_tr("The target of a buy order must be above its stop-loss.")
                   : saxo_tr("The target of a sell order must be below its stop-loss.");
    if (entry > 0 && order.stop_loss > 0 && (entry - order.stop_loss) * sign <= 0)
        return buy ? saxo_tr("The stop-loss of a buy order must be below its price.")
                   : saxo_tr("The stop-loss of a sell order must be above its price.");
    if (entry > 0 && order.take_profit > 0 && (order.take_profit - entry) * sign <= 0)
        return buy ? saxo_tr("The target of a buy order must be above its price.")
                   : saxo_tr("The target of a sell order must be below its price.");
    return {};
}

// `order` as Saxo wants it; empty, with the reason in `refusal`, when it takes no such order.
QJsonObject saxo_order_form(const BrokerCredentials& creds, const UnifiedOrder& order, QString& refusal) {
    auto known = saxo_from_token(order.instrument_token);
    if (!known) {
        const auto found = saxo_instrument_on(creds, order.symbol, order.exchange);
        if (!found.data) {
            refusal = found.error;
            return {};
        }
        known = found.data;
    }
    SaxoInstrument in = *known;
    // The position will show as what it is, and its stop and target are found by its product.
    if (order.product_type == ProductType::Delivery && saxo_product(in.type) == ProductType::Margin) {
        refusal =
            saxo_tr("Saxo trades %1 on margin: choose the product \"CFD, FX, futures, options\".").arg(order.symbol);
        return {};
    }
    const bool as_cfd = saxo_make_cfd(in, order.product_type);

    // A market order needs none of the rules: without them Saxo itself refuses what does not fit.
    const bool exits = order.stop_loss > 0 || order.take_profit > 0;
    QJsonObject rules;
    if (as_cfd || exits || order.order_type != OrderType::Market) {
        int status = 0;
        const auto read = saxo_rules(creds, in, &status);
        if (as_cfd && !read.data)
            refusal = status == 404 || status == 400 ? saxo_tr("Saxo has no CFD on %1.").arg(order.symbol) : read.error;
        rules = read.data.value_or(QJsonObject());
    }
    if (!refusal.isEmpty())
        return {};

    const bool has_limit = order.order_type == OrderType::Limit || order.order_type == OrderType::StopLossLimit;
    const bool has_stop = order.order_type == OrderType::StopLoss || order.order_type == OrderType::StopLossLimit;
    const bool extended = order.amo && !in.type.startsWith(QLatin1String("Fx")); // FX trades around the clock
    const QStringList offered = saxo_texts(rules.value("SupportedOrderTypes"));
    const QString type = saxo_order_word(order.order_type, in, offered);
    if (order.quantity <= 0)
        refusal = saxo_tr("The order needs a quantity.");
    else if (has_limit && order.price <= 0)
        refusal = saxo_tr("The order needs a limit price.");
    else if (has_stop && order.stop_price <= 0)
        refusal = saxo_tr("The order needs a trigger price.");
    else if (!offered.isEmpty() && !offered.contains(type))
        refusal = saxo_tr("Saxo does not take this type of order for %1.").arg(order.symbol);
    else if (extended && order.order_type != OrderType::Limit)
        refusal = saxo_tr("Before and after regular hours Saxo takes only limit orders.");
    else if (extended && rules.contains("IsExtendedTradingHoursEnabled") &&
             !rules.value("IsExtendedTradingHoursEnabled").toBool())
        refusal = saxo_tr("Saxo does not trade %1 outside regular hours.").arg(order.symbol);
    else if (!exits &&
             (order.product_type == ProductType::BracketOrder || order.product_type == ProductType::CoverOrder))
        refusal = saxo_tr("A bracket order needs a stop-loss or a target.");
    const QString duration = refusal.isEmpty() ? saxo_duration(order, type, rules, refusal) : QString();
    if (refusal.isEmpty() && exits)
        refusal = saxo_exits_refusal(order, in, duration);

    const QString account = in.account.isEmpty() ? saxo_account(creds) : in.account;
    const bool option = in.type.endsWith(QLatin1String("Option")) && !in.type.startsWith(QLatin1String("Fx"));
    bool closes = false; // orders for options say whether they open or close a position
    if (refusal.isEmpty() && option) {
        const auto held = saxo_held(creds, in);
        const double here = held.data.value_or(QMap<QString, double>()).value(account);
        const double to_close = order.side == OrderSide::Buy ? -here : here;
        closes = to_close > 0;
        if (!held.data)
            refusal = held.error;
        else if (closes && order.quantity > to_close + 1e-9)
            refusal =
                saxo_tr("This would close %1 contracts and open others in one order. Close them first.").arg(to_close);
    }
    if (!refusal.isEmpty())
        return {};

    static const QSet<QString> kPeople{QString(), "ticket", "basket"};
    const bool by_hand = kPeople.contains(order_source_kind(order.source));
    QJsonObject form = saxo_leg_form(
        {order.side, type, order.quantity, order.price, order.stop_price, duration, by_hand}, in, account, rules);
    form["ExternalReference"] = client_order_ref_for(order, 50);
    if (extended)
        form["ExecuteAtTradingSession"] = "All";
    if (option)
        form["ToOpenClose"] = closes ? "ToClose" : "ToOpen";
    QJsonArray legs;
    const auto attach = [&](OrderType kind, double price) {
        const OrderSide side = order.side == OrderSide::Buy ? OrderSide::Sell : OrderSide::Buy;
        QJsonObject leg = saxo_leg_form({side, saxo_order_word(kind, in, offered), order.quantity, price, price,
                                         QStringLiteral("GoodTillCancel"), by_hand},
                                        in, account, rules);
        if (option)
            leg["ToOpenClose"] = "ToClose";
        legs.append(leg);
    };
    if (order.take_profit > 0)
        attach(OrderType::Limit, order.take_profit);
    if (order.stop_loss > 0)
        attach(OrderType::StopLoss, order.stop_loss);
    if (!legs.isEmpty())
        form["Orders"] = legs;
    return form;
}

ApiResponse<QJsonArray> saxo_open_orders(const BrokerCredentials& creds) {
    return saxo_list(creds, "/port/v1/orders/me", "$top=1000&Status=All&FieldGroups=DisplayAndFormat,ExchangeInfo");
}

// Saxo's log of what happened to orders, today and `days` before. A day is that of UTC: its midnight
// falls outside the hours of nearly every exchange.
ApiResponse<QJsonArray> saxo_order_log(const BrokerCredentials& creds, const QString& what, int days = 0,
                                       int* status = nullptr) {
    return saxo_list(creds, "/cs/v1/audit/orderactivities",
                     "$top=500&FieldGroups=DisplayAndFormat&FromDateTime=" +
                         QDateTime::currentDateTimeUtc().date().addDays(-days).toString(Qt::ISODate) + "T00:00:00Z&" +
                         what,
                     status);
}

// Takes orders of one account back. Returns why not, or nothing.
QString saxo_take_back(const BrokerCredentials& creds, const QString& account, const QStringList& ids) {
    const auto resp = BrokerHttp::instance().del(saxo_url(creds) + "/trade/v2/orders/" + ids.join(',') +
                                                     "?AccountKey=" + saxo_escaped(account),
                                                 saxo_headers(creds));
    return resp.success ? saxo_reason(resp.json) : saxo_error(resp);
}

// Some orders need a notice of Saxo's to be read and accepted first. That is for the user to do.
QString saxo_notices(const BrokerCredentials& creds, const QJsonObject& answer) {
    const QStringList tokens =
        saxo_texts(saxo_part(saxo_part(answer, "ErrorInfo"), "PreTradeDisclaimers").value("DisclaimerTokens"));
    if (tokens.isEmpty())
        return {};
    QStringList titles;
    const auto rows = saxo_list(creds, "/dm/v2/disclaimers", "DisclaimerTokens=" + saxo_escaped(tokens.join(',')));
    for (const QJsonValue& row : rows.data.value_or(QJsonArray()))
        titles.append(saxo_text(row.toObject(), "Title"));
    return saxo_tr("Before this order Saxo wants you to accept a notice (%1). Place such an order once in SaxoTraderGO "
                   "and accept it there; most notices are then settled for this app too.")
        .arg(titles.join(QStringLiteral("; ")));
}

// The number of the order Saxo has under a reference of ours.
QString saxo_find_order(const BrokerCredentials& creds, const QString& reference) {
    for (const bool open : {true, false}) {
        const auto rows = open ? saxo_open_orders(creds) : saxo_order_log(creds, "EntryType=Last");
        for (const QJsonValue& value : rows.data.value_or(QJsonArray())) {
            const QJsonObject row = value.toObject();
            if (saxo_text(row, "ExternalReference") == reference &&
                saxo_text(row, "SubStatus") != QLatin1String("Rejected"))
                return saxo_text(row, "OrderId");
        }
    }
    return {};
}

// Sends `form`: an order, with its exits in "Orders", or only two "Orders" that cancel each other.
OrderPlaceResponse saxo_send_order(const BrokerCredentials& creds, const QJsonObject& form, const QString& reference) {
    static const QSet<QString> kUndecided{"TradeNotCompleted", "OrderCommandPending", "OrderCommandTimeout"};
    auto headers = saxo_headers(creds);
    headers["x-request-id"] = reference; // the same order twice is refused (409)
    saxo_take_turn(creds);
    const auto resp = BrokerHttp::instance().post_json(saxo_url(creds) + "/trade/v2/orders", form, headers);

    const bool pair = !form.contains("Uic");
    const QJsonArray legs = resp.json.value("Orders").toArray();
    QStringList placed;
    bool refused = false;
    for (const QJsonValue& leg : legs) {
        if (leg.toObject().contains("ErrorInfo"))
            refused = true;
        else
            placed.append(saxo_text(leg.toObject(), "OrderId"));
    }
    if (!pair)
        placed = QStringList{saxo_text(resp.json, "OrderId")};
    placed.removeAll(QString());
    const QString reason = saxo_reason(resp.json);
    const bool undecided = kUndecided.contains(saxo_text(saxo_part(resp.json, "ErrorInfo"), "ErrorCode"));

    if (placed.isEmpty()) {
        // An order may be there although there is no answer to say so. It is looked for, never sent again.
        const bool unknown =
            resp.success ? reason.isEmpty() || undecided
                         : undecided || resp.status_code == 0 || resp.status_code == 409 || resp.status_code >= 500;
        if (!unknown) {
            const QString notices = saxo_notices(creds, resp.json);
            return {false, {}, notices.isEmpty() ? saxo_error(resp) : notices};
        }
        if (const QString id = saxo_find_order(creds, reference); !id.isEmpty())
            return {true, id};
        QString error = resp.success ? reason : saxo_error(resp);
        if (!error.contains(QLatin1String("outcome unknown")))
            error += ' ' + saxo_tr("Saxo gave no order number, outcome unknown: look at your orders before you try "
                                   "again.");
        return {false, {}, error.trimmed()};
    }
    if (undecided) {
        QString note = saxo_tr("The exchange has not confirmed the order yet: look at your orders before you do "
                               "anything else.");
        if (form.contains("Orders"))
            note += ' ' + saxo_tr("Its stop-loss and target may be missing.");
        return {true, placed.first(), {}, note};
    }
    if (!refused)
        return {true, placed.first(), {}, reason};

    // An entry without the stop it was to have, or half of a pair, is not what was ordered.
    const QString account = saxo_text(pair ? form.value("Orders").toArray().first().toObject() : form, "AccountKey");
    const QString why = saxo_reason(QJsonObject{{"Orders", legs}});
    saxo_take_turn(creds);
    if (saxo_take_back(creds, account, placed).isEmpty())
        return {false,
                {},
                saxo_tr("Saxo refused the stop-loss or target (%1), so the whole order was taken back. Check that no "
                        "part of it has filled.")
                    .arg(why)};
    return {true,
            placed.first(),
            {},
            saxo_tr("The order is placed, but Saxo refused its stop-loss or target (%1): protect the position "
                    "yourself.")
                .arg(why)};
}

// Saxo's word for an order's state in ours, and what the user should know about it. Open orders and
// the log have words of their own.
QString saxo_order_state(const QJsonObject& row, bool stop, QString& note) {
    const QString word = saxo_text(row, "Status");
    const QString sub = saxo_text(row, "SubStatus");
    const bool settled = sub.isEmpty() || sub == QLatin1String("Confirmed");
    if (word == QLatin1String("FinalFill") || word == QLatin1String("Filled"))
        return QStringLiteral("filled");
    if (word == QLatin1String("Cancelled") && settled)
        return QStringLiteral("cancelled");
    if (word == QLatin1String("Placed") && sub == QLatin1String("Rejected")) {
        note = saxo_tr("Refused by Saxo or the exchange.");
        return QStringLiteral("rejected");
    }
    const bool over_tonight = saxo_text(saxo_part(row, "Duration"), "DurationType") == QLatin1String("DayOrder");
    if (word == QLatin1String("Expired") || (word == QLatin1String("DoneForDay") && over_tonight))
        return QStringLiteral("expired");

    if (word == QLatin1String("DoneForDay"))
        note = saxo_tr("Rests until the next trading day.");
    else if (word.endsWith(QLatin1String("CancelPending")))
        note = saxo_tr("Is being cancelled.");
    else if (word.endsWith(QLatin1String("ChangePending")))
        note = saxo_tr("Is being changed.");
    else if (word == QLatin1String("NotWorking"))
        note = saxo_tr("Waits for the order it belongs to.");
    else if (word == QLatin1String("Parked"))
        note = saxo_tr("Parked: it does not work until it is activated at Saxo.");
    if (saxo_number(row, "FilledAmount") > 0)
        return QStringLiteral("partial");
    if (word.startsWith(QLatin1String("NotWorking")) || word == QLatin1String("Parked") ||
        word == QLatin1String("LockedPlacementPending") || !settled)
        return QStringLiteral("pending");
    return stop ? QStringLiteral("trigger_pending") : QStringLiteral("open");
}

// A row of the open orders or of the log.
BrokerOrderInfo saxo_order(const QJsonObject& row) {
    BrokerOrderInfo order;
    const QJsonObject format = saxo_part(row, "DisplayAndFormat");
    order.order_id = saxo_text(row, "OrderId");
    order.symbol = saxo_name(saxo_text(format, "Symbol"));
    order.product_type = saxo_text(row, "AssetType");
    order.exchange = saxo_exchange(saxo_text(format, "Symbol"), order.product_type,
                                   saxo_text(saxo_part(row, "Exchange"), "ExchangeId"), saxo_text(format, "Currency"));
    order.side = saxo_text(row, "BuySell").toLower();
    const QString word = saxo_text(row, row.contains("OpenOrderType") ? "OpenOrderType" : "OrderType");
    const auto type = saxo_order_type(word);
    const bool stop = word.contains(QLatin1String("Stop"));
    order.order_type = type ? QString::fromLatin1(order_type_str(*type)) : word; // "TrailingStopIfTraded"
    if (type == OrderType::StopLossLimit) {
        order.price = saxo_number(row, "Price");
        order.stop_price = saxo_number(row, "StopLimitPrice");
    } else if (type != OrderType::Market) {
        (stop ? order.stop_price : order.price) = saxo_number(row, "Price");
    }
    order.trigger_price = order.stop_price;
    order.quantity = saxo_number(row, "Amount");
    order.filled_qty = saxo_number(row, "FilledAmount");
    order.avg_price = saxo_number(row, "AveragePrice");
    order.status = saxo_order_state(row, stop, order.message);
    const QDateTime time = saxo_moment(saxo_text(row, row.contains("OrderTime") ? "OrderTime" : "ActivityTime"));
    if (time.isValid())
        order.timestamp = time.toUTC().toString(Qt::ISODateWithMs);
    return order;
}

// ── Trigger orders ──────────────────────────────────────────────────────────

/// The trigger orders this app has placed, by their reference, with those that ended in the last
/// week. `open` gets the rows of those that still work.
ApiResponse<QVector<GttOrder>> saxo_triggers(const BrokerCredentials& creds,
                                             QMap<QString, QVector<QJsonObject>>* open = nullptr) {
    saxo_exchanges().read(creds);
    const auto working = saxo_open_orders(creds);
    if (!working.data)
        return {false, std::nullopt, working.error};
    QMap<QString, QVector<QJsonObject>> groups;
    QSet<QString> seen;
    const auto collect = [&](const QJsonArray& rows) {
        for (const QJsonValue& value : rows) {
            const QJsonObject row = value.toObject();
            const QString reference = saxo_text(row, "ExternalReference");
            const QString id = saxo_text(row, "OrderId");
            if (!reference.startsWith(kSaxoTriggerRef) || seen.contains(id))
                continue;
            seen.insert(id);
            groups[reference].append(row);
        }
    };
    collect(*working.data);
    if (open)
        *open = groups;
    // One that has filled must not look like one that has vanished. (HTTP 403 and 404: this app may
    // not read the log.)
    int status = 0;
    const auto log = saxo_order_log(creds, "EntryType=Last", 7, &status);
    if (!log.data && status != 403 && status != 404)
        return {false, std::nullopt, log.error};
    collect(log.data.value_or(QJsonArray()));

    QVector<GttOrder> orders;
    for (auto it = groups.cbegin(); it != groups.cend(); ++it) {
        GttOrder order;
        order.gtt_id = it.key();
        QSet<QString> states;
        for (const QJsonObject& row : *it) {
            const BrokerOrderInfo leg = saxo_order(row);
            order.symbol = leg.symbol;
            order.exchange = leg.exchange;
            order.created_at = leg.timestamp;
            GttTrigger trigger;
            trigger.trigger_price = leg.stop_price > 0 ? leg.stop_price : leg.price;
            trigger.limit_price = leg.price;
            trigger.order_type = leg.price > 0 ? OrderType::Limit : OrderType::Market;
            trigger.quantity = leg.quantity;
            trigger.side = leg.side == QLatin1String("buy") ? OrderSide::Buy : OrderSide::Sell;
            order.triggers.append(trigger);
            states.insert(order_is_done(leg.status) ? leg.status : QStringLiteral("active"));
        }
        order.type = order.triggers.size() > 1 ? GttOrderType::OCO : GttOrderType::Single;
        order.status = states.contains("filled")    ? QStringLiteral("triggered")
                       : states.contains("active")  ? QStringLiteral("active")
                       : states.contains("expired") ? QStringLiteral("expired")
                                                    : QStringLiteral("cancelled");
        orders.append(order);
    }
    return {true, orders};
}

// ── Prices ──────────────────────────────────────────────────────────────────

ApiResponse<QJsonArray> saxo_prices(const BrokerCredentials& creds, const QString& type, const QStringList& uics,
                                    const QString& groups) {
    return saxo_list(creds, "/trade/v1/infoprices/list",
                     "Uics=" + uics.join(',') + "&AssetType=" + type + "&FieldGroups=" + groups);
}

BrokerQuote saxo_quote(const QJsonObject& row) {
    const QJsonObject live = saxo_part(row, "Quote");
    const QJsonObject range = saxo_part(row, "PriceInfo");
    const QJsonObject day = saxo_part(row, "PriceInfoDetails");
    BrokerQuote quote;
    quote.bid = saxo_number(live, "Bid");
    quote.ask = saxo_number(live, "Ask");
    quote.bid_size = saxo_number(live, "BidSize");
    quote.ask_size = saxo_number(live, "AskSize");
    quote.ltp = saxo_number(day, "LastTraded");
    // Currencies and index CFDs have quotes, but no trades to report.
    for (const char* other : {"Mid", "ReferencePrice"}) {
        if (quote.ltp <= 0)
            quote.ltp = saxo_number(live, other);
    }
    const QJsonObject late = saxo_part(saxo_part(row, "InstrumentPriceDetails"), "ExtendedTradingHoursPriceData");
    const QString state = saxo_text(live, "MarketState");
    if (saxo_number(late, "LastTradedPrice") > 0 &&
        (state == QLatin1String("PreMarket") || state == QLatin1String("PostMarket") ||
         state == QLatin1String("OvernightMarket"))) {
        quote.ltp = saxo_number(late, "LastTradedPrice");
        quote.bid = saxo_number(late, "Bid");
        quote.ask = saxo_number(late, "Ask");
        quote.bid_size = quote.ask_size = 0;
    }
    quote.open = saxo_number(day, "Open");
    quote.high = saxo_number(range, "High");
    quote.low = saxo_number(range, "Low");
    quote.volume = saxo_number(day, "Volume");
    quote.close = saxo_number(day, "LastClose");
    if (quote.close > 0 && quote.ltp > 0) {
        quote.change = quote.ltp - quote.close;
        quote.change_pct = quote.change / quote.close * 100.0;
    }
    // Without a paid feed the prices of an exchange come late.
    const QDateTime latest = QDateTime::currentDateTimeUtc().addSecs(-60LL * live.value("DelayedByMinutes").toInt());
    const QDateTime updated = saxo_moment(saxo_text(row, "LastUpdated"));
    const bool dated = updated.isValid() && updated.date().year() > 2000;
    quote.timestamp = (dated && updated < latest ? updated : latest).toMSecsSinceEpoch();
    return quote;
}

/// Yesterday's closes, which positions need for today's result; Saxo rolls them at an hour of its
/// own, so they are asked for again every ten minutes. By instrument token.
QHash<QString, double> saxo_last_closes(const BrokerCredentials& creds, const QSet<QString>& tokens) {
    static QMutex mutex;
    static QHash<QString, QPair<double, qint64>> known;

    const QString environment = saxo_is_sim(creds) ? "sim " : "live ";
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    QHash<QString, double> closes;
    QMap<QString, QStringList> missing;
    {
        QMutexLocker lock(&mutex);
        known.removeIf([now](const auto& it) { return now - it.value().second > 600'000; });
        for (const QString& token : tokens) {
            if (const auto it = known.constFind(environment + token); it != known.cend())
                closes.insert(token, it->first);
            else
                missing[token.section(':', 1, 1)].append(token.section(':', 0, 0));
        }
    }
    for (auto it = missing.cbegin(); it != missing.cend(); ++it) {
        const auto rows = saxo_prices(creds, it.key(), *it, "PriceInfoDetails");
        if (!rows.data)
            continue;
        for (const QJsonValue& value : *rows.data)
            closes.insert(saxo_token(value.toObject().value("Uic").toInteger(), it.key()),
                          saxo_number(saxo_part(value.toObject(), "PriceInfoDetails"), "LastClose"));
        QMutexLocker lock(&mutex);
        for (const QString& uic : *it) // 0 where Saxo gives none
            known.insert(environment + uic + ':' + it.key(), {closes.value(uic + ':' + it.key()), now});
    }
    return closes;
}

/// Minutes of one bar; 0 when Saxo has no such bars.
int saxo_horizon(const QString& resolution) {
    static const QSet<int> kMinutes{1, 2, 3, 5, 10, 15, 30, 60, 120, 180, 240, 300, 360, 480, 1440};
    static const QHash<QString, int> kUnits{{"", 1},       {"m", 1},        {"min", 1},    {"h", 60},
                                            {"hour", 60},  {"d", 1440},     {"day", 1440}, {"w", 10080},
                                            {"wk", 10080}, {"week", 10080}, {"mo", 43200}, {"month", 43200}};
    static const QRegularExpression kForm(QStringLiteral("^(\\d*)([A-Za-z]*)$"));
    const auto form = kForm.match(resolution.trimmed());
    if (!form.hasMatch() || resolution.trimmed().isEmpty())
        return 0;
    const int count = form.captured(1).isEmpty() ? 1 : form.captured(1).toInt();
    const int unit = kUnits.value(form.captured(2) == QLatin1String("M") ? "month" : form.captured(2).toLower());
    return unit >= 1440 ? (count == 1 ? unit : 0) : kMinutes.contains(count * unit) ? count * unit : 0;
}

// ── Signing in ──────────────────────────────────────────────────────────────

BrokerHttpResponse saxo_ask_token(bool sim, const QVector<QPair<QString, QString>>& fields) {
    QUrlQuery form;
    for (const auto& [name, value] : fields)
        form.addQueryItem(name, saxo_escaped(value));
    return BrokerHttp::instance().post_raw(
        sim ? "https://sim.logonvalidation.net/token" : "https://live.logonvalidation.net/token",
        form.toString(QUrl::FullyEncoded).toUtf8(),
        {{"Content-Type", "application/x-www-form-urlencoded"}, {"Accept", "application/json"}});
}

QString saxo_token_error(const BrokerHttpResponse& resp) {
    const QString text = saxo_text(resp.json, "error_description");
    return !text.isEmpty() ? text : resp.status_code == 403 ? saxo_error(resp) : resp.error;
}

QString saxo_with_expiry(const QString& settings, const QJsonObject& tokens) {
    const double seconds = saxo_number(tokens, "expires_in");
    return with_token_expiry(settings, rolling_expiry_epoch((seconds > 0 ? seconds : 1200.0) / 3600.0));
}

// The session that begins with `tokens`. An account that cannot be read is no session: orders would
// have nowhere to go.
TokenExchangeResponse saxo_begin_session(const QJsonObject& tokens, bool sim, const QString& redirect_uri) {
    BrokerCredentials creds;
    creds.access_token = saxo_text(tokens, "access_token");
    QJsonObject settings{{"environment", sim ? "sim" : "live"}, {"redirect_uri", redirect_uri}};
    const auto as_text = [&settings]() {
        return QString::fromUtf8(QJsonDocument(settings).toJson(QJsonDocument::Compact));
    };
    creds.additional_data = as_text();
    const auto client = saxo_get(creds, "/port/v1/clients/me");
    const QString key = saxo_text(client.json, "DefaultAccountKey");
    if (key.isEmpty())
        return {
            .success = false,
            .error =
                saxo_tr("Saxo accepted the sign-in, but your account could not be read: %1").arg(saxo_error(client))};
    settings["account_key"] = key;
    const QString account = saxo_text(client.json, "DefaultAccountId");
    return {.success = true,
            .access_token = creds.access_token,
            .refresh_token = saxo_text(tokens, "refresh_token"),
            .user_id = account.isEmpty() ? key : account,
            .additional_data = saxo_with_expiry(as_text(), tokens)};
}

} // namespace

QMap<QString, QString> SaxoBankBroker::auth_headers(const BrokerCredentials& creds) const {
    return saxo_headers(creds);
}

bool SaxoBankBroker::is_paper_environment(const BrokerCredentials& creds) const {
    return saxo_is_sim(creds);
}

ProductType SaxoBankBroker::product_from_wire(const QString& wire_product) const {
    return saxo_product(wire_product);
}

TokenExchangeResponse SaxoBankBroker::exchange_token(const QString& api_key, const QString& api_secret,
                                                     const QString& auth_code) {
    QString given = auth_code.trimmed();
    const bool only_sim = given.startsWith(QLatin1String("sim:::"));
    if (only_sim)
        given = given.mid(6);

    // A token from the developer portal: it lasts for a day and works in the simulation only.
    if (given.startsWith(QLatin1String("eyJ"))) {
        const QByteArray claims =
            QByteArray::fromBase64(given.section('.', 1, 1).toLatin1(), QByteArray::Base64UrlEncoding);
        const double ends = saxo_number(QJsonDocument::fromJson(claims).object(), "exp");
        const double left = ends > 0 ? ends - static_cast<double>(QDateTime::currentSecsSinceEpoch()) : 24 * 3600.0;
        if (left <= 0)
            return {.success = false, .error = saxo_tr("This token has expired: get a new one at developer.saxo.")};
        return saxo_begin_session({{"access_token", given}, {"expires_in", left}}, true, {});
    }
    if (given.isEmpty() || api_key.trimmed().isEmpty() || api_secret.trimmed().isEmpty())
        return {.success = false,
                .error =
                    saxo_tr("Sign in at Saxo first: open https://live.logonvalidation.net/authorize?response_type="
                            "code&client_id=APP_KEY&redirect_uri=REDIRECT_URL in your browser, with your app's key "
                            "and redirect address (sim.logonvalidation.net for the simulation), and paste the "
                            "address you land on here. For the simulation a 24-hour token from developer.saxo "
                            "will do.")};

    // The address the browser landed on has the code in it, and is the one the app is registered with.
    QString code = given;
    QStringList redirects{QStringLiteral("http://localhost")};
    if (given.contains(QLatin1Char('?'))) {
        const QUrl landed = QUrl::fromUserInput(given);
        code = QUrlQuery(landed).queryItemValue(QStringLiteral("code"), QUrl::FullyDecoded);
        if (code.isEmpty())
            return {.success = false, .error = saxo_tr("There is no sign-in code in this address.")};
        const QString address = landed.adjusted(QUrl::RemoveQuery | QUrl::RemoveFragment).toString();
        // Browsers add the slash to an address without a path.
        redirects =
            landed.path() == QLatin1String("/") ? QStringList{address.chopped(1), address} : QStringList{address};
    }

    // The keys belong to one of the two environments: what that one says counts.
    QString error;
    for (const bool sim : only_sim ? QVector<bool>{true} : QVector<bool>{false, true}) {
        for (const QString& redirect : std::as_const(redirects)) {
            const auto resp = saxo_ask_token(sim, {{"grant_type", "authorization_code"},
                                                   {"code", code},
                                                   {"redirect_uri", redirect},
                                                   {"client_id", api_key.trimmed()},
                                                   {"client_secret", api_secret.trimmed()}});
            if (resp.success && !saxo_text(resp.json, "access_token").isEmpty())
                return saxo_begin_session(resp.json, sim, redirect);
            const bool stranger = saxo_text(resp.json, "error").contains(QLatin1String("client"));
            if (error.isEmpty() || !stranger)
                error = saxo_token_error(resp);
            if (stranger || resp.status_code == 0)
                break;
        }
    }
    return {.success = false,
            .error =
                saxo_tr("Saxo refused the sign-in (%1). A code works once and for a short time only: sign in again "
                        "and paste the new address.")
                    .arg(error)};
}

// Both tokens are replaced every time.
TokenExchangeResponse SaxoBankBroker::refresh_session(const BrokerCredentials& creds) {
    if (creds.refresh_token.isEmpty())
        return {.success = false, .error = saxo_tr("This session at Saxo cannot be renewed: sign in again.")};
    const auto resp =
        saxo_ask_token(saxo_is_sim(creds), {{"grant_type", "refresh_token"},
                                            {"refresh_token", creds.refresh_token},
                                            {"redirect_uri", saxo_text(saxo_settings(creds), "redirect_uri")},
                                            {"client_id", creds.api_key},
                                            {"client_secret", creds.api_secret}});
    const QString access = saxo_text(resp.json, "access_token");
    if (!resp.success || access.isEmpty())
        return {.success = false, .error = saxo_token_error(resp)};
    const QString refresh = saxo_text(resp.json, "refresh_token");
    return {.success = true,
            .access_token = access,
            .refresh_token = refresh.isEmpty() ? creds.refresh_token : refresh,
            .user_id = creds.user_id,
            .additional_data = saxo_with_expiry(creds.additional_data, resp.json)};
}

// ── Orders ──────────────────────────────────────────────────────────────────

OrderPlaceResponse SaxoBankBroker::place_order(const BrokerCredentials& creds, const UnifiedOrder& order) {
    QString refusal;
    const QJsonObject form = saxo_order_form(creds, order, refusal);
    if (form.isEmpty())
        return {false, {}, refusal};
    OrderPlaceResponse placed = saxo_send_order(creds, form, saxo_text(form, "ExternalReference"));
    if (placed.success && order.stop_loss > 0 && form.contains("ExecuteAtTradingSession"))
        placed.note = (placed.note + ' ' + saxo_tr("The stop-loss works in regular hours only.")).trimmed();
    return placed;
}

OrderPlaceResponse SaxoBankBroker::change_order(const BrokerCredentials& creds, const OrderChange& change) {
    const auto rows = saxo_open_orders(creds);
    if (!rows.data)
        return {false, {}, rows.error};
    QJsonObject now;
    for (const QJsonValue& row : *rows.data) {
        if (saxo_text(row.toObject(), "OrderId") == change.now.order_id)
            now = row.toObject();
    }
    if (now.isEmpty())
        return {false, {}, saxo_tr("This order is not open any more.")};
    const QString word = saxo_text(now, "OpenOrderType");
    const auto was = saxo_order_type(word);
    if (!was)
        return {false, {}, saxo_tr("An order of the type %1 can only be changed at Saxo.").arg(word)};

    const SaxoInstrument in{now.value("Uic").toInteger(), saxo_text(now, "AssetType"), {}};
    const QJsonObject rules = saxo_rules(creds, in).data.value_or(QJsonObject());
    const QString type =
        change.type == *was ? word : saxo_order_word(change.type, in, saxo_texts(rules.value("SupportedOrderTypes")));
    QJsonObject form{{"AccountKey", now.value("AccountKey")},
                     {"OrderId", change.now.order_id},
                     {"AssetType", in.type},
                     {"Amount", change.quantity},
                     {"OrderType", type},
                     {"OrderDuration", now.value("Duration")}};
    saxo_put_prices(form, type, change.price, change.stop_price, rules);
    if (now.contains("ExecuteAtTradingSession"))
        form["ExecuteAtTradingSession"] = now.value("ExecuteAtTradingSession");
    // The stop-loss and target of an entry, and two orders that cancel each other, stay for the same quantity.
    const QString relation = saxo_text(now, "OrderRelation");
    if (change.quantity != saxo_number(now, "Amount") &&
        (relation == QLatin1String("IfDoneMaster") || relation == QLatin1String("Oco"))) {
        QJsonArray legs;
        for (const QJsonValue& value : now.value("RelatedOpenOrders").toArray()) {
            QJsonObject leg = value.toObject();
            leg["OrderType"] = leg.take("OpenOrderType");
            const QJsonValue duration = leg.take("Duration");
            leg["OrderDuration"] =
                duration.isObject() ? duration : QJsonValue(QJsonObject{{"DurationType", "GoodTillCancel"}});
            leg["AccountKey"] = now.value("AccountKey");
            leg["AssetType"] = in.type;
            leg["Amount"] = change.quantity;
            legs.append(leg);
        }
        if (!legs.isEmpty())
            form["Orders"] = legs;
    }

    auto headers = saxo_headers(creds);
    headers["x-request-id"] = make_client_order_ref(35);
    saxo_take_turn(creds);
    const auto resp = BrokerHttp::instance().patch_json(saxo_url(creds) + "/trade/v2/orders", form, headers);
    if (!resp.success || !saxo_reason(resp.json).isEmpty())
        return {false, {}, saxo_error(resp)};
    const QString id = saxo_text(resp.json, "OrderId");
    return {true, id.isEmpty() ? change.now.order_id : id};
}

ApiResponse<QJsonObject> SaxoBankBroker::cancel_order(const BrokerCredentials& creds, const QString& order_id) {
    const QString account = saxo_account(creds);
    QString error = saxo_take_back(creds, account, {order_id});
    if (!error.isEmpty() && !error.startsWith(QLatin1String("[TOKEN_EXPIRED]"))) {
        // It may be in another account of the user.
        const auto rows = saxo_open_orders(creds);
        for (const QJsonValue& value : rows.data.value_or(QJsonArray())) {
            const QString its = saxo_text(value.toObject(), "AccountKey");
            if (saxo_text(value.toObject(), "OrderId") == order_id && its != account)
                error = saxo_take_back(creds, its, {order_id});
        }
    }
    if (!error.isEmpty())
        return {false, std::nullopt, error};
    return {true, QJsonObject{{"order_id", order_id}}};
}

ApiResponse<CancelAllResult> SaxoBankBroker::cancel_all_orders(const BrokerCredentials& creds) {
    const auto before = saxo_open_orders(creds);
    if (!before.data)
        return {false, std::nullopt, before.error};
    // Exit orders go with the entry they belong to. Saxo works through a list of orders until one
    // fails, so what is left after that is taken one by one.
    QHash<QString, QString> problems;
    QJsonArray left = *before.data;
    for (int round = 0; round < 2 && !left.isEmpty(); ++round) {
        QMap<QString, QStringList> by_account;
        for (const QJsonValue& value : std::as_const(left)) {
            const QJsonObject row = value.toObject();
            if (round > 0 || !saxo_text(row, "OrderRelation").startsWith(QLatin1String("IfDoneSlave")))
                by_account[saxo_text(row, "AccountKey")].append(saxo_text(row, "OrderId"));
        }
        for (auto it = by_account.cbegin(); it != by_account.cend(); ++it) {
            if (round == 0) {
                saxo_take_back(creds, it.key(), *it);
                continue;
            }
            for (const QString& id : *it)
                problems.insert(id, saxo_take_back(creds, it.key(), {id}));
        }
        const auto after = saxo_open_orders(creds);
        if (!after.data)
            return {false, std::nullopt,
                    saxo_tr("Whether the orders are cancelled could not be read: %1").arg(after.error)};
        left = *after.data;
    }
    QSet<QString> open;
    for (const QJsonValue& row : std::as_const(left))
        open.insert(saxo_text(row.toObject(), "OrderId"));
    CancelAllResult result;
    for (const QJsonValue& row : *before.data) {
        const QString id = saxo_text(row.toObject(), "OrderId");
        ++result.total_attempted;
        if (open.contains(id))
            result.failed.append({id, problems.value(id)});
        else
            result.canceled_order_ids.append(id);
    }
    return {true, result};
}

ApiResponse<QVector<BrokerOrderInfo>> SaxoBankBroker::get_orders(const BrokerCredentials& creds) {
    saxo_exchanges().read(creds);
    const auto open = saxo_open_orders(creds);
    if (!open.data)
        return {false, std::nullopt, open.error};
    // What has filled or was cancelled is only in the log. An app without the right to read it (HTTP
    // 403, 404) still sees its open orders.
    int status = 0;
    const auto log = saxo_order_log(creds, "EntryType=Last", 0, &status);
    if (!log.data && status != 403 && status != 404)
        return {false, std::nullopt, log.error};

    QVector<BrokerOrderInfo> orders;
    QHash<QString, qsizetype> at;
    for (const QJsonValue& row : *open.data) {
        orders.append(saxo_order(row.toObject()));
        at.insert(orders.last().order_id, orders.size() - 1);
    }
    const QJsonArray logged = log.data.value_or(QJsonArray());
    for (const QJsonValue& row : logged) {
        BrokerOrderInfo seen = saxo_order(row.toObject());
        const auto known = at.constFind(seen.order_id);
        if (known == at.cend()) {
            orders.append(seen);
            continue;
        }
        BrokerOrderInfo& order = orders[*known];
        if (order_is_done(seen.status)) { // the list of open orders lags behind
            seen.timestamp = order.timestamp;
            order = seen;
        } else {
            order.avg_price = seen.avg_price;
        }
    }
    return {true, orders};
}

ApiResponse<QVector<BrokerFill>> SaxoBankBroker::get_fills(const BrokerCredentials& creds) {
    saxo_exchanges().read(creds);
    const auto log = saxo_order_log(creds, "EntryType=All&Status=Fill,FinalFill");
    if (!log.data)
        return {false, std::nullopt, log.error};
    QVector<BrokerFill> fills;
    for (const QJsonValue& value : *log.data) {
        const QJsonObject row = value.toObject();
        const double quantity = saxo_number(row, "FillAmount");
        if (quantity <= 0 || saxo_text(row, "SubStatus") == QLatin1String("Rejected"))
            continue;
        const BrokerOrderInfo order = saxo_order(row);
        BrokerFill fill;
        fill.fill_id = saxo_text(row, "LogId");
        fill.order_id = order.order_id;
        fill.symbol = order.symbol;
        fill.exchange = order.exchange;
        fill.product_type = order.product_type;
        fill.side = order.side == QLatin1String("sell") ? OrderSide::Sell : OrderSide::Buy;
        fill.quantity = quantity;
        fill.price = saxo_number(row, row.contains("ExecutionPrice") ? "ExecutionPrice" : "AveragePrice");
        fill.timestamp = order.timestamp;
        fills.append(fill);
    }
    return {true, fills};
}

// Saxo's own check of an order that is not placed yet.
ApiResponse<OrderMargin> SaxoBankBroker::get_order_margins(const BrokerCredentials& creds, const UnifiedOrder& order) {
    QString refusal;
    QJsonObject form = saxo_order_form(creds, order, refusal);
    if (form.isEmpty())
        return {false, std::nullopt, refusal};
    form.remove("ManualOrder"); // not a field of the check
    QJsonArray legs;
    const QJsonArray attached = form.take("Orders").toArray();
    for (const QJsonValue& value : attached) {
        QJsonObject leg = value.toObject();
        leg.remove("ManualOrder");
        legs.append(leg);
    }
    if (!legs.isEmpty())
        form["Orders"] = legs;
    form["FieldGroups"] = QJsonArray{"Costs", "MarginImpactBuySell"};
    const auto resp =
        BrokerHttp::instance().post_json(saxo_url(creds) + "/trade/v2/orders/precheck", form, saxo_headers(creds));
    if (!resp.success || !saxo_reason(resp.json).isEmpty())
        return {false, std::nullopt, saxo_error(resp)};

    const bool buy = order.side == OrderSide::Buy;
    const double initial =
        saxo_number(saxo_part(resp.json, "MarginImpactBuySell"), buy ? "InitialMarginBuy" : "InitialMarginSell");
    const bool on_margin = product_from_wire(saxo_text(form, "AssetType")) == ProductType::Margin;
    if (!resp.json.contains("EstimatedCashRequired") && initial <= 0)
        return {false, std::nullopt, saxo_tr("Saxo did not say what this order needs.")};
    OrderMargin margin;
    margin.symbol = order.symbol;
    margin.exchange = order.exchange;
    margin.side = buy ? "BUY" : "SELL";
    margin.quantity = order.quantity;
    margin.price = order.price;
    margin.cash = saxo_number(resp.json, "EstimatedCashRequired");
    margin.total = on_margin && initial > 0 ? initial : margin.cash;
    const double rate = saxo_number(resp.json, "InstrumentToAccountConversionRate");
    if (on_margin && margin.total > 0 && order.price > 0)
        margin.leverage = order.quantity * order.price * (rate > 0 ? rate : 1.0) / margin.total;
    return {true, margin};
}

// ── Portfolio ───────────────────────────────────────────────────────────────

// Money per 1.00 of price for one of `type`, in the currency its result of `pnl` is in. Options and
// futures are contracts for so and so many, bonds are priced in per cent: there the result tells,
// when it is more than a matter of rounding. 0 = not known.
double saxo_worth(const QString& type, const QString& currency, bool local, double amount, double moved, double pnl) {
    static const QRegularExpression kSeveral(QStringLiteral("Option|^(Contract)?Futures|Bond"));
    if (local && !type.contains(kSeveral))
        return saxo_mk::to_major_units(1.0, currency);
    return amount != 0 && moved != 0 && std::abs(pnl) >= 0.5 ? std::abs(pnl / (amount * moved)) : 0;
}

ApiResponse<QVector<BrokerPosition>> SaxoBankBroker::get_positions(const BrokerCredentials& creds) {
    saxo_exchanges().read(creds);
    const auto open = saxo_list(creds, "/port/v1/positions/me",
                                "$top=1000&FieldGroups=PositionBase,PositionView,DisplayAndFormat,ExchangeInfo");
    if (!open.data)
        return {false, std::nullopt, open.error};
    // Depending on the client's netting what was closed today stays in that list, or has its own.
    const auto closed = saxo_list(creds, "/port/v1/closedpositions/me",
                                  "$top=1000&FieldGroups=ClosedPosition,DisplayAndFormat,ExchangeInfo");

    // Every trade is a row of its own: they are added up by instrument and account.
    struct Sum {
        BrokerPosition position;
        double size[2] = {0, 0}; // bought, sold
        double paid[2] = {0, 0};
        std::optional<double> day = 0.0;
        double surest = -1; // the largest result so far that told the multiplier
    };
    struct Trade {
        QString key;
        QString token;
        double open = 0;
        double now = 0; // the closing price of a closed one
        double pnl = 0;
        bool today = false;
    };
    const QString home = saxo_account(creds);
    const QDateTime clock = QDateTime::currentDateTimeUtc();
    QMap<QString, Sum> sums;
    QVector<Trade> trades;

    const auto add = [&](const QJsonObject& row, const QJsonObject& base, const QJsonObject& result,
                         const char* price) -> Sum& {
        const QJsonObject format = saxo_part(row, "DisplayAndFormat");
        const QString currency = saxo_text(format, "Currency");
        const QString type = saxo_text(base, "AssetType");
        const QString token = saxo_token(base.value("Uic").toInteger(), type);
        const QString key = saxo_text(base, "AccountId") + ' ' + token;
        Sum& sum = sums[key];
        BrokerPosition& position = sum.position;
        position.symbol = saxo_name(saxo_text(format, "Symbol"));
        position.exchange = saxo_exchange(saxo_text(format, "Symbol"), type,
                                          saxo_text(saxo_part(row, "Exchange"), "ExchangeId"), currency);
        position.product_type = type;
        const QString account = saxo_text(base, "AccountKey");
        if (position.instrument_token.isEmpty() || !account.isEmpty())
            position.instrument_token = account.isEmpty() || account == home ? token : token + ':' + account;

        // The app reads a result in the currency of the exchange, and in the account's where it knows
        // none (currencies, CFDs, "LSE_USD").
        const auto* venue = saxo_mk::venue_by_code(position.exchange);
        const bool local = venue && !venue->currency.isEmpty();
        const char* own = result.contains("ProfitLossOnTrade") ? "ProfitLossOnTrade" : "ClosedProfitLoss";
        const char* converted = result.contains("ProfitLossOnTradeInBaseCurrency") ? "ProfitLossOnTradeInBaseCurrency"
                                                                                   : "ClosedProfitLossInBaseCurrency";
        const double pnl =
            local ? saxo_mk::to_major_units(saxo_number(result, own), currency) : saxo_number(result, converted);
        position.pnl += pnl;
        const double worth = saxo_worth(type, currency, local, saxo_number(base, "Amount"),
                                        saxo_number(result, price) - saxo_number(base, "OpenPrice"), pnl);
        if (worth > 0 && std::abs(pnl) > sum.surest) {
            position.multiplier = worth;
            sum.surest = std::abs(pnl);
        }
        const bool today =
            saxo_session(venue, saxo_moment(saxo_text(base, "ExecutionTimeOpen"))) == saxo_session(venue, clock);
        trades.append({key, token, saxo_number(base, "OpenPrice"), saxo_number(result, price), pnl, today});
        return sum;
    };
    for (const QJsonValue& value : *open.data) {
        const QJsonObject row = value.toObject();
        const QJsonObject base = saxo_part(row, "PositionBase");
        Sum& sum = add(row, base, saxo_part(row, "PositionView"), "CurrentPrice");
        sum.position.ltp = trades.last().now;
        const double amount = saxo_number(base, "Amount");
        const int side = amount > 0 ? 0 : 1;
        sum.size[side] += std::abs(amount);
        sum.paid[side] += std::abs(amount) * saxo_number(base, "OpenPrice");
    }
    const QJsonArray ended = closed.data.value_or(QJsonArray());
    for (const QJsonValue& value : ended) {
        const QJsonObject base = saxo_part(value.toObject(), "ClosedPosition");
        add(value.toObject(), base, base, "ClosingPrice");
    }

    // Today's result: all of what was opened today; of the rest its part since yesterday's close.
    QSet<QString> carried;
    for (const Trade& trade : std::as_const(trades)) {
        if (!trade.today)
            carried.insert(trade.token);
    }
    const auto closes = saxo_last_closes(creds, carried);
    for (const Trade& trade : std::as_const(trades)) {
        std::optional<double>& day = sums[trade.key].day;
        const double close = closes.value(trade.token);
        if (!day)
            continue;
        if (trade.today)
            *day += trade.pnl;
        else if (close > 0 && trade.now > 0 && trade.open > 0 && trade.now != trade.open)
            *day += trade.pnl * (trade.now - close) / (trade.now - trade.open);
        else
            day.reset(); // cannot be told
    }

    QVector<BrokerPosition> positions;
    for (const Sum& sum : std::as_const(sums)) {
        BrokerPosition position = sum.position;
        const double net = sum.size[0] - sum.size[1];
        const int side = net > 0 ? 0 : 1;
        if (std::abs(net) > 1e-9) {
            position.quantity = net;
            position.side = side == 0 ? "LONG" : "SHORT";
            position.avg_price = sum.paid[side] / sum.size[side];
            if (position.avg_price > 0 && position.ltp > 0)
                position.pnl_pct = (position.ltp / position.avg_price - 1.0) * (side == 0 ? 100.0 : -100.0);
        }
        if (closed.data)
            position.day_pnl = sum.day;
        positions.append(position);
    }
    return {true, positions};
}

// Shares held for long are positions as well, and counted there.
ApiResponse<QVector<BrokerHolding>> SaxoBankBroker::get_holdings(const BrokerCredentials& creds) {
    Q_UNUSED(creds);
    return {true, QVector<BrokerHolding>()};
}

ApiResponse<BrokerFunds> SaxoBankBroker::get_funds(const BrokerCredentials& creds) {
    const auto resp = saxo_get(creds, "/port/v1/balances/me");
    if (!resp.success || !resp.json.contains("TotalValue"))
        return {false, std::nullopt, saxo_error(resp)};
    const bool cash = resp.json.contains("CashAvailableForTrading");
    BrokerFunds funds;
    funds.total_balance = saxo_number(resp.json, "TotalValue");
    funds.available_balance = saxo_number(resp.json, cash ? "CashAvailableForTrading" : "MarginAvailableForTrading");
    funds.used_margin = std::abs(saxo_number(resp.json, "MarginUsedByCurrentPositions"));
    funds.collateral = saxo_number(resp.json, "OtherCollateral");
    funds.raw_data = resp.json; // "Currency" is what all of it is in
    return {true, funds};
}

// The stop and target of a position go on working when another order closes it, and would then open
// a new one: they are taken back as soon as the closing order is there.
OrderPlaceResponse SaxoBankBroker::close(const BrokerCredentials& creds, const BrokerPosition& position) {
    const auto in = saxo_from_token(position.instrument_token);
    if (!in)
        return {false, {}, saxo_tr("The position has no number of Saxo's: reload the positions.")};
    const QString account = in->account.isEmpty() ? saxo_account(creds) : in->account;
    const UnifiedOrder order = closing_order(position);
    const auto exits = [&]() {
        QStringList ids;
        const auto rows = saxo_open_orders(creds);
        for (const QJsonValue& value : rows.data.value_or(QJsonArray())) {
            const QJsonObject row = value.toObject();
            if (row.value("Uic").toInteger() == in->uic && saxo_text(row, "AssetType") == in->type &&
                saxo_text(row, "AccountKey") == account && saxo_text(row, "BuySell") == saxo_side(order.side) &&
                saxo_text(row, "OpenOrderType") != QLatin1String("Market") &&
                saxo_text(row, "Status").startsWith(QLatin1String("Working")))
                ids.append(saxo_text(row, "OrderId"));
        }
        return ids;
    };

    OrderPlaceResponse closed = place_order(creds, order);
    if (!closed.success && closed.error.contains(QLatin1String("outcome unknown")))
        return closed;
    const QStringList ids = exits();
    for (const QString& id : ids) // one of two that cancel each other may take the other with it
        saxo_take_back(creds, account, {id});
    if (ids.isEmpty())
        return closed;
    if (closed.success) {
        if (const QStringList left = exits(); !left.isEmpty())
            closed.note = saxo_tr("Its exit order %1 could not be cancelled. Cancel it: it could open a new position.")
                              .arg(left.join(QStringLiteral(", ")));
        return closed;
    }
    // Refused because of them ("sell orders already exist").
    closed = place_order(creds, order);
    if (!closed.success)
        closed.error += ' ' + saxo_tr("Its exit orders were cancelled for this, so the position may be open without a "
                                      "stop: close it again or place a new one.");
    return closed;
}

// ── Trigger orders: exits that wait at Saxo until they are cancelled ────────

GttPlaceResponse SaxoBankBroker::gtt_place(const BrokerCredentials& creds, const GttOrder& order) {
    if (order.triggers.isEmpty() || order.triggers.size() > 2)
        return {false, {}, saxo_tr("A trigger order needs one or two prices.")};
    const GttTrigger& first = order.triggers.first();
    const GttTrigger& last = order.triggers.last();
    const auto found = saxo_instrument_on(creds, order.symbol, order.exchange);
    if (!found.data)
        return {false, {}, found.error};
    SaxoInstrument in = *found.data;
    saxo_make_cfd(in, first.product);
    const auto rules = saxo_rules(creds, in);
    if (!rules.data)
        return {false, {}, rules.error};
    // It has to go where the position is.
    const auto held = saxo_held(creds, in);
    if (!held.data)
        return {false, {}, held.error};
    QString account = saxo_account(creds);
    if (held.data->value(account) == 0) {
        for (auto it = held.data->cbegin(); it != held.data->cend(); ++it) {
            if (*it != 0)
                account = it.key();
        }
    }

    double price = order.last_price;
    if (order.triggers.size() == 2) {
        if (first.side != last.side || first.quantity != last.quantity || first.trigger_price == last.trigger_price)
            return {false, {}, saxo_tr("The stop and the target must be two exits for the same quantity.")};
        price = (first.trigger_price + last.trigger_price) / 2.0;
    } else if (price <= 0) {
        const QString name =
            order.exchange.isEmpty() || order.symbol.contains(':') ? order.symbol : order.exchange + ':' + order.symbol;
        price = get_quotes(creds, {name}).data.value_or(QVector<BrokerQuote>()).value(0).ltp;
        if (price <= 0)
            return {false, {}, saxo_tr("There is no price to tell which side of it the trigger is on.")};
    }

    const QString reference = kSaxoTriggerRef + make_client_order_ref(35);
    const QStringList offered = saxo_texts(rules.data->value("SupportedOrderTypes"));
    QJsonArray legs;
    for (const GttTrigger& leg : order.triggers) {
        const bool stop = trigger_is_stop(leg, price);
        const bool limited = trigger_wants_limit(leg) && offered.contains(QLatin1String("StopLimit"));
        const OrderType type = !stop ? OrderType::Limit : limited ? OrderType::StopLossLimit : OrderType::StopLoss;
        QJsonObject form = saxo_leg_form({leg.side, saxo_order_word(type, in, offered), leg.quantity,
                                          stop ? leg.limit_price : trigger_target_price(leg), leg.trigger_price,
                                          QStringLiteral("GoodTillCancel"), false},
                                         in, account, *rules.data);
        form["ExternalReference"] = reference;
        legs.append(form);
    }
    const auto placed =
        saxo_send_order(creds, legs.size() == 1 ? legs.first().toObject() : QJsonObject{{"Orders", legs}}, reference);
    return {placed.success, placed.success ? reference : QString(), placed.error};
}

ApiResponse<GttOrder> SaxoBankBroker::gtt_get(const BrokerCredentials& creds, const QString& gtt_id) {
    const auto all = saxo_triggers(creds);
    if (!all.data)
        return {false, std::nullopt, all.error};
    for (const GttOrder& order : *all.data) {
        if (order.gtt_id == gtt_id)
            return {true, order};
    }
    return {false, std::nullopt, saxo_tr("Saxo does not have this trigger order any more.")};
}

ApiResponse<QVector<GttOrder>> SaxoBankBroker::gtt_list(const BrokerCredentials& creds) {
    return saxo_triggers(creds);
}

ApiResponse<GttOrder> SaxoBankBroker::gtt_modify(const BrokerCredentials& creds, const QString& gtt_id,
                                                 const GttOrder& updated) {
    QMap<QString, QVector<QJsonObject>> open;
    const auto all = saxo_triggers(creds, &open);
    if (!all.data)
        return {false, std::nullopt, all.error};
    const QVector<QJsonObject> rows = open.value(gtt_id);
    if (rows.isEmpty())
        return {false, std::nullopt, saxo_tr("This order is not open any more.")};
    if (rows.size() != updated.triggers.size())
        return {false, std::nullopt,
                saxo_tr("Saxo cannot add or take away a price: cancel the order and place a new one.")};
    GttOrder changed_order = updated;
    changed_order.gtt_id = gtt_id;
    changed_order.status = QStringLiteral("active");
    int changes = 0;
    for (const QJsonObject& row : rows) {
        const BrokerOrderInfo now = saxo_order(row);
        const bool is_stop = now.stop_price > 0;
        GttTrigger leg = updated.triggers.first();
        if (rows.size() == 2 && trigger_is_stop(leg, updated.triggers.last().trigger_price) != is_stop)
            leg = updated.triggers.last();
        const OrderChange change{
            .now = now,
            .type = order_type_from_str(now.order_type).value_or(OrderType::Limit),
            .quantity = leg.quantity > 0 ? leg.quantity : now.quantity,
            .price = is_stop ? leg.limit_price : trigger_target_price(leg),
            .stop_price = is_stop ? leg.trigger_price : 0.0,
        };
        const OrderPlaceResponse changed = change_order(creds, change);
        if (!changed.success)
            return {false, std::nullopt,
                    changes == 0 ? changed.error
                                 : saxo_tr("One price was changed, the other was not: %1").arg(changed.error)};
        ++changes;
    }
    return {true, changed_order};
}

ApiResponse<QJsonObject> SaxoBankBroker::gtt_cancel(const BrokerCredentials& creds, const QString& gtt_id) {
    QString error;
    // The second look tells whether one order of a pair has taken the other with it.
    for (int look = 0; look < 2; ++look) {
        QMap<QString, QVector<QJsonObject>> open;
        const auto all = saxo_triggers(creds, &open);
        if (!all.data)
            return {false, std::nullopt, all.error};
        const QVector<QJsonObject> rows = open.value(gtt_id);
        if (look > 0 && !rows.isEmpty())
            break;
        for (const GttOrder& order : *all.data) {
            if (order.gtt_id == gtt_id && order.status == QLatin1String("triggered"))
                return {false, std::nullopt, saxo_tr("It has been triggered already.")};
        }
        QStringList ids;
        for (const QJsonObject& row : rows)
            ids.append(saxo_text(row, "OrderId"));
        if (!ids.isEmpty())
            error = saxo_take_back(creds, saxo_text(rows.first(), "AccountKey"), ids);
        if (ids.isEmpty() || error.isEmpty())
            return {true, QJsonObject{{"gtt_id", gtt_id}}};
    }
    return {false, std::nullopt, error};
}

// ── Market data ─────────────────────────────────────────────────────────────

ApiResponse<QVector<BrokerQuote>> SaxoBankBroker::get_quotes(const BrokerCredentials& creds,
                                                             const QVector<QString>& symbols) {
    QString error;
    QMap<QString, QStringList> uics;   // by asset type, which Saxo takes one at a time
    QHash<QString, QStringList> asked; // token → the caller's names
    for (const QString& symbol : symbols) {
        bool no_answer = false;
        const auto in = saxo_instrument(creds, symbol, &no_answer);
        if (!in.data) {
            error = in.error;
            if (no_answer)
                break; // the next one would fare no better
            continue;
        }
        const QString token = saxo_token(in.data->uic, in.data->type);
        if (!asked.contains(token))
            uics[in.data->type].append(QString::number(in.data->uic));
        asked[token].append(symbol);
    }
    QVector<BrokerQuote> quotes;
    for (auto it = uics.cbegin(); it != uics.cend(); ++it) {
        for (qsizetype at = 0; at < it->size(); at += 100) {
            const auto rows = saxo_prices(creds, it.key(), it->mid(at, 100),
                                          "Quote,PriceInfo,PriceInfoDetails,InstrumentPriceDetails");
            if (!rows.data)
                error = rows.error;
            const QJsonArray priced = rows.data.value_or(QJsonArray());
            for (const QJsonValue& value : priced) {
                const QJsonObject row = value.toObject();
                BrokerQuote quote = saxo_quote(row);
                if (quote.ltp <= 0) {
                    if (saxo_text(saxo_part(row, "Quote"), "PriceTypeAsk") == QLatin1String("NoAccess"))
                        error = saxo_tr("Saxo gives other apps no prices of this exchange until you allow it: in "
                                        "SaxoTraderGO under My Profile, Other, Open API Access.");
                    continue;
                }
                for (const QString& symbol : asked.value(saxo_token(row.value("Uic").toInteger(), it.key()))) {
                    quote.symbol = symbol;
                    quotes.append(quote);
                }
            }
        }
    }
    if (quotes.isEmpty() && !error.isEmpty())
        return {false, std::nullopt, error};
    return {true, quotes};
}

ApiResponse<MarketDepth> SaxoBankBroker::get_market_depth(const BrokerCredentials& creds, const QString& symbol,
                                                          const QString& exchange) {
    const auto in = saxo_instrument_on(creds, symbol, exchange);
    if (!in.data)
        return {false, std::nullopt, in.error};
    const auto rows =
        saxo_prices(creds, in.data->type, {QString::number(in.data->uic)}, "Quote,PriceInfoDetails,MarketDepth");
    if (!rows.data)
        return {false, std::nullopt, rows.error};
    const QJsonObject row = rows.data->first().toObject();
    const QJsonObject book = saxo_part(row, "MarketDepth");
    const BrokerQuote quote = saxo_quote(row);
    const auto levels = [&book](const QString& side, double best, double best_size) {
        const QJsonArray prices = book.value(side).toArray();
        const QJsonArray sizes = book.value(side + "Size").toArray();
        const QJsonArray counts = book.value(side + "Orders").toArray();
        QVector<DepthLevel> out;
        for (qsizetype i = 0; i < prices.size(); ++i)
            out.append({prices.at(i).toDouble(), static_cast<int>(sizes.at(i).toDouble()),
                        static_cast<int>(counts.at(i).toDouble())});
        if (out.isEmpty() && best > 0)
            out.append({best, static_cast<int>(best_size), 0});
        return out;
    };
    MarketDepth depth;
    depth.symbol = symbol;
    depth.exchange = exchange;
    depth.bids = levels("Bid", quote.bid, quote.bid_size);
    depth.asks = levels("Ask", quote.ask, quote.ask_size);
    depth.ltp = quote.ltp;
    depth.volume = quote.volume;
    depth.top_of_book_only = depth.bids.size() <= 1 && depth.asks.size() <= 1;
    if (depth.bids.isEmpty() && depth.asks.isEmpty())
        return {false, std::nullopt, saxo_tr("Saxo gives no bid or offer for %1 at the moment.").arg(symbol)};
    return {true, depth};
}

ApiResponse<QVector<BrokerCandle>> SaxoBankBroker::get_history(const BrokerCredentials& creds, const QString& symbol,
                                                               const QString& resolution, const QString& from_date,
                                                               const QString& to_date) {
    const int horizon = saxo_horizon(resolution);
    if (horizon == 0)
        return {false, std::nullopt, saxo_tr("Saxo has no bars of %1.").arg(resolution)};
    const auto in = saxo_instrument(creds, symbol);
    if (!in.data)
        return {false, std::nullopt, in.error};

    const QDateTime now = QDateTime::currentDateTimeUtc();
    const QDate first = QDate::fromString(from_date.left(10), Qt::ISODate);
    const QDate last = QDate::fromString(to_date.left(10), Qt::ISODate);
    const QDateTime from = first.isValid() ? QDateTime(first, QTime(0, 0), QTimeZone::utc())
                                           : now.addDays(horizon < 60     ? -10
                                                         : horizon < 1440 ? -60
                                                                          : -400);
    QDateTime end = last.isValid() ? QDateTime(last, QTime(23, 59, 59), QTimeZone::utc()) : now;
    if (end > now)
        end = now;

    // 1,200 bars at a time, from the end backwards.
    constexpr int kPage = 1200;
    QMap<qint64, BrokerCandle> bars;
    while (end >= from) {
        const auto resp =
            saxo_get(creds, QStringLiteral("/chart/v3/charts?Uic=%1&AssetType=%2&Horizon=%3&Count=%4&Mode=UpTo&Time=%5")
                                .arg(in.data->uic)
                                .arg(saxo_escaped(in.data->type))
                                .arg(horizon)
                                .arg(kPage)
                                .arg(saxo_escaped(end.toUTC().toString(Qt::ISODate))));
        if (!resp.success || !resp.json.value("Data").isArray())
            return {false, std::nullopt, saxo_error(resp)};
        const QJsonArray rows = resp.json.value("Data").toArray();
        QDateTime oldest = end;
        for (const QJsonValue& value : rows) {
            const QJsonObject row = value.toObject();
            const QDateTime time = saxo_moment(saxo_text(row, "Time"));
            if (!time.isValid())
                continue;
            oldest = std::min(oldest, time);
            if (time < from)
                continue;
            // Currencies have a bid and an ask, the rest what was traded.
            const auto price = [&row](const QString& name) {
                return row.contains(name)
                           ? row.value(name).toDouble()
                           : (row.value(name + "Bid").toDouble() + row.value(name + "Ask").toDouble()) / 2.0;
            };
            const qint64 start = time.toMSecsSinceEpoch();
            bars.insert(
                start, {start, price("Open"), price("High"), price("Low"), price("Close"), saxo_number(row, "Volume")});
        }
        if (rows.size() < kPage || oldest >= end)
            break;
        end = oldest.addSecs(-1);
    }
    return {true, bars.values()};
}

} // namespace fincept::trading
