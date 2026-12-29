// IBKRBroker — shares and options at Interactive Brokers, through the Client Portal Gateway
// (https://www.interactivebrokers.com/docs/web-api): a program of IBKR's that the user runs on this
// computer and signs in to with the browser, once a day.
//
// BrokerCredentials: access_token is the address of the gateway (there is no token: it answers
// everybody on this computer), user_id the number of the account. additional_data tells whether
// signing in found a paper account, {"environment": "live" | "paper"}.

#include "trading/brokers/ibkr/IBKRBroker.h"

#include "core/market/InstrumentCurrency.h"
#include "core/market/MarketSessions.h"
#include "trading/brokers/AnswerMemory.h"
#include "trading/brokers/BarSize.h"
#include "trading/brokers/BrokerClientOrderId.h"
#include "trading/brokers/BrokerHttp.h"
#include "trading/brokers/ClosingSources.h"
#include "trading/brokers/RequestPace.h"
#include "trading/brokers/TriggerLegs.h"
#include "trading/charges/ContractName.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDeadlineTimer>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocale>
#include <QMutex>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QSet>
#include <QThread>
#include <QTimeZone>
#include <QUrl>

#include <algorithm>
#include <cmath>
#include <map>

namespace fincept::trading {
namespace {

namespace ibk_mk = fincept::core::market;

// Marks the orders that were placed as trigger orders.
const QString kIbkTriggerRef = QStringLiteral("exit-");

QString ibk_tr(const char* text) {
    return QCoreApplication::translate("IBKRBroker", text);
}

// ── Numbers and texts ───────────────────────────────────────────────────────

QString ibk_text(const QJsonObject& row, const char* key) {
    return row.value(QLatin1String(key)).toVariant().toString().trimmed();
}

// Many figures come as text: "0.90000", "1,978.60 USD".
double ibk_number(const QJsonObject& row, const char* key) {
    const QJsonValue value = row.value(QLatin1String(key));
    return value.isDouble() ? value.toDouble()
                            : value.toString().remove(QLatin1Char(',')).section(QLatin1Char(' '), 0, 0).toDouble();
}

// A market data field, which may have a letter before it: C for the close of the day before while
// there was no trade yet, H while trading is halted ("C189.50").
double ibkr_snapshot_num(const QJsonValue& value) {
    if (value.isDouble())
        return value.toDouble();
    QString text = value.toString().trimmed();
    while (!text.isEmpty() && text.at(0).isLetter())
        text.remove(0, 1);
    return text.remove(QLatin1Char(',')).toDouble();
}

// A size or a volume, which may be shortened: "2.5K", "1.2M".
double ibkr_snapshot_volume(const QJsonValue& value) {
    if (value.isDouble())
        return value.toDouble();
    static const QHash<QChar, double> kUnits{{'K', 1e3}, {'M', 1e6}, {'B', 1e9}};
    QString text = value.toString().trimmed().remove(QLatin1Char(','));
    const double unit = text.isEmpty() ? 0 : kUnits.value(text.back().toUpper());
    if (unit > 0)
        text.chop(1);
    return text.toDouble() * (unit > 0 ? unit : 1);
}

QString ibk_escaped(const QString& text) {
    return QString::fromLatin1(QUrl::toPercentEncoding(text, ","));
}

QString ibk_utc(const QJsonObject& row, const char* key) {
    const qint64 ms = qint64(ibk_number(row, key));
    return ms > 0 ? QDateTime::fromMSecsSinceEpoch(ms, QTimeZone::UTC).toString(Qt::ISODateWithMs) : QString();
}

// ── The gateway ─────────────────────────────────────────────────────────────

struct IbkrGateway {
    // One request at a time. IBKR asks back about some orders, and whatever comes before the answer
    // cancels the order.
    QRecursiveMutex turn;
    QVector<QDeadlineTimer> bars; // the questions for bars of the last minute, till they are older
    QStringList accounts;         // the user can trade; empty = not asked yet
    QString selected;             // the one IBKR speaks of
    bool paper = false;
    QHash<QString, QString> currencies; // by account; empty = not asked yet
    bool orders_open = false;           // the list of orders has been asked for
    QSet<qint64> lines;                 // the instruments whose prices were asked for
    QSet<QString> searched;             // the tickers that were searched for

    QMutex lists; // one question for a list at a time; taken before `turn`, never while holding it
};

// "https://localhost:5000", from what the user has typed.
QString ibk_address(const BrokerCredentials& creds) {
    QString text = (creds.access_token.isEmpty() ? creds.api_secret : creds.access_token).trimmed();
    while (text.endsWith(QLatin1Char('/')))
        text.chop(1);
    if (text.endsWith(QLatin1String("/v1/api")))
        text.chop(7);
    if (text.isEmpty())
        text = QStringLiteral("localhost:5000");
    return text.contains(QLatin1String("://")) ? text : "https://" + text;
}

QString ibk_account(const BrokerCredentials& creds) {
    return creds.user_id.isEmpty() ? creds.api_key.trimmed() : creds.user_id;
}

IbkrGateway& ibk_gateway(const BrokerCredentials& creds) {
    static QMutex mutex;
    static std::map<QString, IbkrGateway> gateways;
    QMutexLocker lock(&mutex);
    return gateways[ibk_address(creds)];
}

// What AnswerMemory keeps an account's answers under.
QString ibk_owner(const BrokerCredentials& creds) {
    return ibk_address(creds) + ' ' + ibk_account(creds);
}

AnswerMemory& ibk_memory() {
    static AnswerMemory memory;
    return memory;
}

struct IbkrAnswer {
    QJsonDocument json{};
    QString error{}; // empty = it went well
    int status = 0;  // HTTP; 0 = no answer came; -1 = it was not even asked
};

IbkrAnswer ibk_send(const BrokerCredentials& creds, const char* method, const QString& path,
                    const QJsonObject& body = {}) {
    IbkrGateway& gateway = ibk_gateway(creds);
    QMutexLocker turn(&gateway.turn);
    wait_for_turn(ibk_address(creds), IBKRBroker::pace.request);
    const QString verb = QString::fromLatin1(method);
    const bool post = verb == QLatin1String("POST");
    const auto resp = BrokerHttp::instance().send(
        verb, ibk_address(creds) + "/v1/api" + path,
        post ? QJsonDocument(body).toJson(QJsonDocument::Compact) : QByteArray(),
        post ? QStringLiteral("application/json") : QString(), {{"User-Agent", "FinceptTerminal"}});
    IbkrAnswer answer{QJsonDocument::fromJson(resp.raw_body.toUtf8()), {}, resp.status_code};
    const QString said = ibk_text(answer.json.object(), "error"); // may come with HTTP 200
    if (resp.status_code == 401 || said.contains(QLatin1String("not authenticated"), Qt::CaseInsensitive)) {
        answer.error = QStringLiteral("[TOKEN_EXPIRED] ") +
                       ibk_tr("You are not signed in to IBKR's gateway. Open %1 in your browser and sign in.")
                           .arg(ibk_address(creds));
        gateway.orders_open = false;
        gateway.lines.clear();
        gateway.searched.clear();
        gateway.currencies.clear();
    } else if (!said.isEmpty()) {
        answer.error = said;
    } else if (!resp.success) {
        answer.error = resp.error.isEmpty() ? ibk_tr("IBKR's answer could not be read.") : resp.error;
    }
    if (!answer.error.isEmpty())
        gateway.accounts.clear(); // perhaps it is another session by now
    return answer;
}

// Why an answer is of no use.
QString ibk_unread(const IbkrAnswer& answer) {
    return answer.error.isEmpty() ? ibk_tr("IBKR's answer could not be read.") : answer.error;
}

// What IBKR wants to have seen before anything under /iserver: the question which accounts there
// are, and that this one is meant. Returns why that did not work.
QString ibk_ready(const BrokerCredentials& creds, IbkrGateway& gateway) {
    if (gateway.accounts.isEmpty()) {
        const auto answer = ibk_send(creds, "GET", QStringLiteral("/iserver/accounts"));
        if (!answer.error.isEmpty())
            return answer.error;
        const QJsonObject list = answer.json.object();
        for (const QJsonValue& account : list.value("accounts").toArray())
            gateway.accounts.append(account.toString());
        gateway.selected = ibk_text(list, "selectedAccount");
        gateway.paper = list.value("isPaper").toBool();
    }
    if (gateway.accounts.isEmpty())
        return ibk_tr("IBKR has not opened the trading session yet. Try again in a moment.");
    const QString account = ibk_account(creds);
    if (!gateway.accounts.contains(account)) {
        gateway.accounts.clear();
        return ibk_tr("The gateway is signed in for another account. Sign in there with the user name of this one.");
    }
    if (gateway.accounts.size() > 1 && gateway.selected != account) {
        const auto answer = ibk_send(creds, "POST", QStringLiteral("/iserver/account"), {{"acctId", account}});
        if (!answer.error.isEmpty())
            return answer.error;
        gateway.selected = account;
    }
    return {};
}

// The same for everything under /portfolio.
QString ibk_portfolio_ready(const BrokerCredentials& creds, IbkrGateway& gateway) {
    if (!gateway.currencies.isEmpty())
        return {};
    wait_for_turn(ibk_address(creds) + "/portfolio/accounts", IBKRBroker::pace.list);
    const auto answer = ibk_send(creds, "GET", QStringLiteral("/portfolio/accounts"));
    for (const QJsonValue& value : answer.json.array())
        gateway.currencies.insert(ibk_text(value.toObject(), "id"), ibk_text(value.toObject(), "currency"));
    return answer.error;
}

IbkrAnswer ibk_ask(const BrokerCredentials& creds, const char* method, const QString& path,
                   const QJsonObject& body = {}) {
    IbkrGateway& gateway = ibk_gateway(creds);
    QMutexLocker turn(&gateway.turn);
    const QString refusal = path.startsWith(QLatin1String("/iserver/"))    ? ibk_ready(creds, gateway)
                            : path.startsWith(QLatin1String("/portfolio")) ? ibk_portfolio_ready(creds, gateway)
                                                                           : QString();
    if (!refusal.isEmpty())
        return {{}, refusal, -1};
    return ibk_send(creds, method, path, body);
}

// A list that IBKR gives out once in five seconds. What was read before the last order is out of date.
IbkrAnswer ibk_list(const BrokerCredentials& creds, const QString& path) {
    IbkrGateway& gateway = ibk_gateway(creds);
    QMutexLocker one(&gateway.lists); // who comes second gets what the first has read
    const QString owner = ibk_owner(creds);
    if (const auto known = ibk_memory().recall(owner, path, IBKRBroker::pace.list))
        return {*known, {}, 200};
    for (;;) {
        wait_for_turn(ibk_address(creds) + path, IBKRBroker::pace.list);
        const int sent = ibk_memory().orders_sent(owner);
        const IbkrAnswer answer = ibk_ask(creds, "GET", path);
        const QJsonObject page = answer.json.object();
        if (page.contains("orders")) {
            // The first question of a session only has the orders fetched, and is answered with none.
            QMutexLocker turn(&gateway.turn);
            const bool only_opened = !gateway.orders_open && !page.value("snapshot").toBool(true) &&
                                     page.value("orders").toArray().isEmpty();
            gateway.orders_open = true;
            if (only_opened)
                continue;
        }
        if (answer.error.isEmpty())
            ibk_memory().keep(owner, path, answer.json, sent, true);
        return answer;
    }
}

// ── Instruments ─────────────────────────────────────────────────────────────

struct IbkrContract {
    qint64 conid = 0;
    QString symbol{}; // the app's names
    QString exchange{};
    QString type{}; // "STK", "OPT", "FUT", …
    QString currency{};
    QString ticker{};      // IBKR's name of the share, or of what an option is for
    double multiplier = 0; // money per 1.00 of price for one of it; 0 = not known
};

// The app's name of an exchange, from IBKR's. It takes what is on an exchange to be in the currency
// of that, so a dollar fund in London is somewhere else: "LSE_USD".
QString ibk_place(const QString& code, const QString& currency = {}) {
    static const QHash<QString, QString> kNames{
        {"PINK", "OTC"},          {"TSE", "TSX"},        {"VENTURE", "TSXV"}, {"AEQLIT", "CBOE_CA"},
        {"AEQNEO", "CBOE_CA"},    {"MEXI", "BMV"},       {"LSEETF", "LSE"},   {"LSEIOB1", "LSE"},
        {"IBIS", "XETRA"},        {"IBIS2", "XETRA"},    {"FWB", "FRA"},      {"FWB2", "FRA"},
        {"SWB", "STU"},           {"SWB2", "STU"},       {"SBF", "PARIS"},    {"AEB", "AMSTERDAM"},
        {"ENEXT.BE", "BRUSSELS"}, {"BVL", "LISBON"},     {"BM", "BME"},       {"BVME", "MILAN"},
        {"BVME.ETF", "MILAN"},    {"EBS", "SIX"},        {"VSE", "VIE"},      {"SFB", "STOCKHOLM"},
        {"OSE", "OSLO"},          {"CPH", "COPENHAGEN"}, {"HEX", "HELSINKI"}, {"WSE", "WARSAW"},
        {"TSEJ", "TSE"},          {"SEHK", "HKEX"},      {"SEHKNTL", "SSE"},  {"SEHKSZSE", "SZSE"}};
    const QString whole = code.trimmed().toUpper();
    const QString place = kNames.value(whole, whole.section(QLatin1Char('.'), 0, 0)); // "NASDAQ.NMS"
    const auto* venue = ibk_mk::venue_by_code(place);
    const QString money = ibk_mk::major_currency(currency);
    const bool foreign =
        venue && !venue->currency.isEmpty() && !money.isEmpty() && ibk_mk::major_currency(venue->currency) != money;
    return foreign ? place + '_' + money : place;
}

// What a caller asks for: "NASDAQ:AAPL", "AAPL", "VOD.L", or with IBKR's number typed in,
// "NASDAQ:AAPL:265598".
struct IbkrAsk {
    QString ticker{}; // as IBKR writes it
    const ibk_mk::Venue* venue = nullptr;
    bool us = true;
    QString currency{}; // only when one is asked for: "LSE_USD"
    QString place{};
};

IbkrAsk ibk_parsed(const QString& name) {
    const QStringList parts = name.split(QLatin1Char(':'));
    IbkrAsk ask;
    ask.ticker = parts.value(parts.size() > 1 ? 1 : 0).trimmed().toUpper();
    ask.place = parts.size() > 1 ? parts.first().trimmed().toUpper() : QString();
    const qsizetype dot = ask.ticker.lastIndexOf(QLatin1Char('.'));
    if (const auto* venue = dot > 0 ? ibk_mk::venue_for_suffix(ask.ticker.mid(dot + 1)) : nullptr;
        venue && (ask.place.isEmpty() || ibk_mk::venue_by_code(ask.place) == venue)) {
        ask.ticker.truncate(dot);
        ask.place = venue->id;
    }
    if (ask.place != QLatin1String("CBOE_CA")) {
        ask.currency = ask.place.section(QLatin1Char('_'), 1);
        ask.place = ask.place.section(QLatin1Char('_'), 0, 0);
    }
    // A ticker without an exchange means the US listing, as everywhere in the app.
    ask.venue = ibk_mk::venue_by_code(ask.place);
    ask.us = ask.place.isEmpty() || ask.place == QLatin1String("SMART") ||
             (ask.venue && ask.venue->calendar == QLatin1String("US"));
    if (ask.us) { // a class of shares is "BRK B" there
        static const QRegularExpression kClass(QStringLiteral("[./-](?=[A-Z]$)"));
        ask.ticker.replace(kClass, QStringLiteral(" "));
    } else if (ask.venue && ask.venue->id == QLatin1String("HKEX")) {
        while (ask.ticker.startsWith(QLatin1Char('0')))
            ask.ticker.remove(0, 1);
    } else {
        ask.ticker.replace(QLatin1Char('-'), QLatin1Char('.'));
    }
    return ask;
}

// The app's name of a share.
QString ibk_app_name(QString ticker, const QString& place) {
    if (place == QLatin1String("HKEX"))
        return ticker.rightJustified(4, QLatin1Char('0'));
    return ticker.replace(QLatin1Char(' '), QLatin1Char('.'));
}

// An option's name as OCC writes it, without the blanks; nothing when `text` has none in it.
QString ibk_occ_name(const QString& text) {
    static const QRegularExpression kName(QStringLiteral("([A-Z]{1,6}\\d?)\\s*(\\d{6}[CP]\\d{8})"));
    const auto match = kName.match(text);
    return match.hasMatch() ? match.captured(1) + match.captured(2) : QString();
}

// What is known of IBKR's instruments. Their numbers never change their meaning.
struct IbkrNames {
    QMutex mutex;
    QHash<qint64, IbkrContract> contracts;
    QHash<QString, qint64> numbers; // by the name that was asked for
    struct Miss {
        QString why{};
        qint64 at_s = 0;
    };
    QHash<QString, Miss> misses;
};

IbkrNames& ibk_names() {
    static IbkrNames names;
    return names;
}

// How a name is looked up here: in capitals, an option without blanks.
QString ibk_key(const QString& name) {
    const QString key = name.simplified().toUpper();
    const auto contract = contract_parts(key.section(QLatin1Char(':'), -1));
    return contract && contract->us_option ? QString(key).remove(QLatin1Char(' ')) : key;
}

void ibk_remember(const IbkrContract& contract, const QString& asked = {}) {
    IbkrNames& names = ibk_names();
    QMutexLocker lock(&names.mutex);
    names.contracts.insert(contract.conid, contract);
    if (!asked.isEmpty())
        names.numbers.insert(asked, contract.conid);
    // Under the app's own name too. A bare ticker means the US share, whatever this one is.
    names.numbers.insert(ibk_key(contract.exchange + ':' + contract.symbol), contract.conid);
    if (contract.type != QLatin1String("STK"))
        names.numbers.insert(ibk_key(contract.symbol), contract.conid);
}

// The instruments behind IBKR's numbers. `told` is what a list says of them itself.
QHash<qint64, IbkrContract> ibk_contracts(const BrokerCredentials& creds, const QVector<qint64>& conids,
                                          const QHash<qint64, QString>& told = {}) {
    QHash<qint64, IbkrContract> found;
    QStringList unknown;
    {
        IbkrNames& names = ibk_names();
        QMutexLocker lock(&names.mutex);
        for (const qint64 conid : conids) {
            if (const auto it = names.contracts.constFind(conid); it != names.contracts.cend())
                found.insert(conid, *it);
            else if (conid > 0 && !unknown.contains(QString::number(conid)))
                unknown.append(QString::number(conid));
        }
    }
    constexpr qsizetype kBatch = 50;
    for (qsizetype at = 0; at < unknown.size(); at += kBatch) {
        const auto answer = ibk_ask(creds, "GET", "/trsrv/secdef?conids=" + unknown.mid(at, kBatch).join(','));
        for (const QJsonValue& value : answer.json.object().value("secdef").toArray()) {
            const QJsonObject row = value.toObject();
            IbkrContract contract;
            contract.conid = ibk_text(row, "conid").toLongLong();
            contract.type = ibk_text(row, "assetClass");
            contract.currency = ibk_text(row, "currency");
            contract.ticker = ibk_text(row, "ticker");
            contract.exchange = ibk_place(ibk_text(row, "listingExchange"), contract.currency);
            contract.multiplier = ibk_number(row, "multiplier");
            bool sure = true;
            if (contract.type == QLatin1String("STK")) {
                contract.symbol = ibk_app_name(contract.ticker, contract.exchange);
                contract.multiplier = 1;
            } else {
                QString local = ibk_occ_name(told.value(contract.conid));
                if (local.isEmpty()) {
                    const auto more =
                        ibk_ask(creds, "GET", QStringLiteral("/iserver/contract/%1/info").arg(contract.conid));
                    local = ibk_text(more.json.object(), "local_symbol").simplified();
                    sure = !local.isEmpty();
                }
                if (const QString occ = ibk_occ_name(local); !occ.isEmpty()) {
                    contract.symbol = occ;
                    contract.exchange = QStringLiteral("US"); // options trade on all of them
                } else {
                    contract.symbol = !local.isEmpty() ? local : ibk_text(row, "fullName");
                }
            }
            if (sure)
                ibk_remember(contract);
            found.insert(contract.conid, contract);
        }
    }
    return found;
}

// The share that `ask` means, from the companies IBKR has under that ticker. The same one can be
// another company on another exchange, so in doubt the exchange has to be given. `sure`: IBKR has
// answered, and will say the same again.
ApiResponse<IbkrContract> ibk_pick(const BrokerCredentials& creds, const IbkrAsk& ask, const QJsonArray& companies,
                                   bool& sure) {
    QMap<qint64, IbkrContract> found;
    QStringList places;
    for (const QJsonValue& company : companies) {
        for (const QJsonValue& value : company.toObject().value("contracts").toArray()) {
            const QJsonObject row = value.toObject();
            IbkrContract contract;
            contract.conid = ibk_text(row, "conid").toLongLong();
            contract.exchange = ibk_place(ibk_text(row, "exchange"));
            contract.symbol = ibk_app_name(ask.ticker, contract.exchange);
            contract.type = QStringLiteral("STK");
            contract.ticker = ask.ticker;
            contract.multiplier = 1;
            places.append(contract.exchange);
            contract.currency = QStringLiteral("USD");
            const auto* venue = ibk_mk::venue_by_code(contract.exchange);
            const bool there = contract.exchange == ask.place || (venue && venue == ask.venue);
            if (contract.conid > 0 && (ask.us ? row.value("isUS").toBool() : there))
                found.insert(contract.conid, contract);
        }
    }
    places.removeDuplicates();
    const QString list = places.join(QStringLiteral(", "));
    if (found.isEmpty() && places.isEmpty())
        return {false, std::nullopt, ibk_tr("IBKR does not have a share %1.").arg(ask.ticker)};
    if (found.isEmpty())
        return {false, std::nullopt,
                ibk_tr("IBKR has %1 on %2, not on %3.")
                    .arg(ask.ticker, list, ask.us ? ibk_tr("a US exchange") : ask.place)};
    if (!ask.us) { // in which currency? London has the same fund in pounds and in dollars
        const auto details = ibk_contracts(creds, found.keys());
        sure = details.size() == found.size();
        if (!sure)
            return {false, std::nullopt, ibk_tr("IBKR's answer could not be read.")};
        const QString money =
            !ask.currency.isEmpty() || !ask.venue ? ask.currency : ibk_mk::major_currency(ask.venue->currency);
        if (found.size() > 1 || !ask.currency.isEmpty())
            found.removeIf([&](const auto& it) { return details.value(it.key()).currency != money; });
        for (auto& contract : found)
            contract = details.value(contract.conid);
    }
    if (found.size() != 1)
        return {false, std::nullopt,
                ibk_tr("IBKR has several %1 (%2). Enter the one you mean with its number: EXCHANGE:SYMBOL:CONID.")
                    .arg(ask.ticker, list)};
    return {true, found.first()};
}

// An option is found in three steps, each of which IBKR wants to have seen: the share, the strikes
// of the month, the contract.
ApiResponse<IbkrContract> ibk_option(const BrokerCredentials& creds, const QString& name, const ContractParts& parts,
                                     bool& sure) {
    // Some have a name of their own in front of the date.
    static const QHash<QString, QString> kShares{{"SPXW", "SPX"}, {"NDXP", "NDX"},   {"RUTW", "RUT"},
                                                 {"VIXW", "VIX"}, {"BRKB", "BRK B"}, {"BFB", "BF B"}};
    const QString ticker = kShares.value(parts.underlying, parts.underlying);
    const QString month = QLocale::c().toString(parts.expiry, QStringLiteral("MMMyy")).toUpper();
    sure = false;
    const auto search = ibk_ask(creds, "GET", "/iserver/secdef/search?symbol=" + ibk_escaped(ticker));
    if (!search.error.isEmpty())
        return {false, std::nullopt, search.error};
    QString share;
    for (const QJsonValue& value : search.json.array()) {
        const QJsonObject row = value.toObject();
        for (const QJsonValue& section : row.value("sections").toArray()) {
            if (share.isEmpty() && ibk_text(row, "symbol") == ticker &&
                section.toObject().value("secType") == QLatin1String("OPT") &&
                ibk_text(section.toObject(), "months").split(QLatin1Char(';')).contains(month))
                share = ibk_text(row, "conid");
        }
    }
    const QString none = ibk_tr("IBKR does not have the option %1.").arg(name);
    sure = share.isEmpty();
    if (sure)
        return {false, std::nullopt, none};
    const QString query = QStringLiteral("?conid=%1&sectype=OPT&month=%2").arg(share, month);
    if (const auto strikes = ibk_ask(creds, "GET", "/iserver/secdef/strikes" + query); !strikes.error.isEmpty())
        return {false, std::nullopt, strikes.error};
    const auto answer = ibk_ask(
        creds, "GET",
        "/iserver/secdef/info" + query +
            QStringLiteral("&strike=%1&right=%2")
                .arg(QString::number(parts.strike, 'g', 12), parts.kind == ContractParts::Kind::Call ? "C" : "P"));
    if (!answer.error.isEmpty())
        return {false, std::nullopt, answer.error};
    sure = true;
    const QString expiry = parts.expiry.toString(QStringLiteral("yyyyMMdd"));
    const QString eve = parts.expiry.addDays(-1).toString(QStringLiteral("yyyyMMdd"));
    IbkrContract contract;
    for (const QJsonValue& value : answer.json.array()) {
        const QJsonObject row = value.toObject();
        // The monthly SPX options and the weekly ones, SPXW, can end on the same day. The monthly ones
        // are settled in the morning, and IBKR names the day before, the last one to trade them.
        const bool morning = ibk_text(row, "desc2").contains(QLatin1String("(AM)"));
        if (ibk_text(row, "maturityDate") != (morning ? eve : expiry) ||
            ibk_text(row, "tradingClass") != parts.underlying)
            continue;
        contract = {ibk_text(row, "conid").toLongLong(), name,   QStringLiteral("US"),         QStringLiteral("OPT"),
                    ibk_text(row, "currency"),           ticker, ibk_number(row, "multiplier")};
    }
    if (contract.conid <= 0)
        return {false, std::nullopt, none};
    return {true, contract};
}

// The instruments behind names, by the name. IBKR trades by its own numbers only, and has no list of
// them to download, so each is looked up once.
QHash<QString, ApiResponse<IbkrContract>> ibk_find(const BrokerCredentials& creds, const QStringList& asked) {
    constexpr qint64 kAskAgain = 3'600; // that there is none, in seconds
    IbkrNames& names = ibk_names();
    QHash<QString, ApiResponse<IbkrContract>> found;
    QVector<QPair<QString, qint64>> typed; // with their number
    QMap<QString, IbkrAsk> shares;
    QStringList options;
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    {
        QMutexLocker lock(&names.mutex);
        for (const QString& name : asked) {
            const QString key = ibk_key(name);
            const qint64 conid = names.numbers.value(key, key.section(QLatin1Char(':'), 2).toLongLong());
            const auto miss = names.misses.constFind(key);
            if (names.contracts.contains(conid))
                found.insert(name, {true, names.contracts.value(conid)});
            else if (conid > 0)
                typed.append({name, conid});
            else if (miss != names.misses.cend() && now - miss->at_s < kAskAgain)
                found.insert(name, {false, std::nullopt, miss->why});
            else if (const auto parts = contract_parts(key.section(QLatin1Char(':'), -1)); parts && parts->us_option)
                options.append(name);
            else
                shares.insert(name, ibk_parsed(key));
        }
    }
    const auto keep = [&](const QString& name, const ApiResponse<IbkrContract>& answer, bool sure) {
        found.insert(name, answer);
        if (answer.data) {
            ibk_remember(*answer.data, ibk_key(name));
        } else if (sure) {
            QMutexLocker lock(&names.mutex);
            names.misses.insert(ibk_key(name), {answer.error, now});
        }
    };

    QVector<qint64> conids;
    for (const auto& [name, conid] : std::as_const(typed))
        conids.append(conid);
    const auto details = ibk_contracts(creds, conids);
    for (const auto& [name, conid] : std::as_const(typed)) {
        // Known by its number at least, if IBKR says no more about it now.
        const IbkrContract bare{conid, name.section(QLatin1Char(':'), 1, 1), name.section(QLatin1Char(':'), 0, 0)};
        found.insert(name, {true, details.value(conid, bare)});
    }

    QStringList tickers;
    for (const IbkrAsk& ask : std::as_const(shares))
        tickers.append(ask.ticker);
    tickers.removeDuplicates();
    tickers.removeAll(QString());
    constexpr qsizetype kBatch = 50;
    for (qsizetype at = 0; at < tickers.size(); at += kBatch) {
        const QStringList part = tickers.mid(at, kBatch);
        const auto answer = ibk_ask(creds, "GET", "/trsrv/stocks?symbols=" + ibk_escaped(part.join(',')));
        for (auto it = shares.cbegin(); it != shares.cend(); ++it) {
            if (!part.contains(it->ticker))
                continue;
            if (!answer.error.isEmpty()) {
                found.insert(it.key(), {false, std::nullopt, answer.error});
                continue;
            }
            bool sure = true;
            const auto share = ibk_pick(creds, *it, answer.json.object().value(it->ticker).toArray(), sure);
            keep(it.key(), share, sure);
        }
    }
    for (const QString& name : std::as_const(options)) {
        const QString key = ibk_key(name).section(QLatin1Char(':'), -1);
        bool sure = false;
        const auto option = ibk_option(creds, key, *contract_parts(key), sure);
        keep(name, option, sure);
    }
    return found;
}

// Has the user typed the number of another instrument behind the name?
bool ibk_misnamed(const QString& symbol, const IbkrContract& contract) {
    const QStringList typed = symbol.split(QLatin1Char(':'));
    return typed.size() > 2 && ibk_key(typed.at(1)) != contract.symbol &&
           ibk_parsed(ibk_key(typed.at(0) + ':' + typed.at(1))).ticker != contract.ticker;
}

// The one instrument of an order: by its number when that is known.
ApiResponse<IbkrContract> ibk_meant(const BrokerCredentials& creds, const QString& symbol, const QString& exchange,
                                    const QString& token) {
    QString name = exchange.isEmpty() || symbol.contains(QLatin1Char(':')) ? symbol : exchange + ':' + symbol;
    if (token.toLongLong() > 0)
        name = exchange + ':' + symbol.section(QLatin1Char(':'), -1) + ':' + token;
    return ibk_find(creds, {name}).value(name, {false, std::nullopt, ibk_tr("There is no symbol to look for.")});
}

// ── Prices ──────────────────────────────────────────────────────────────────

// By IBKR's field numbers. The first question about an instrument only opens its line, for the
// fields it names; the prices come with one of the next.
ApiResponse<QHash<qint64, QJsonObject>> ibk_lines(const BrokerCredentials& creds,
                                                  const QVector<IbkrContract>& contracts) {
    // Last, high, low, bid and ask with their sizes, volume, open, close of the day before, open
    // interest, result of the day of the position, and what kind of data there is.
    static const QString kFields = QStringLiteral("31,70,71,84,85,86,88,87,7762,7295,7741,7638,7920,6509");
    constexpr qsizetype kBatch = 50;
    constexpr int kLooks = 4;
    IbkrGateway& gateway = ibk_gateway(creds);
    QHash<qint64, QJsonObject> lines;
    for (qsizetype at = 0; at < contracts.size(); at += kBatch) {
        const QVector<IbkrContract> part = contracts.mid(at, kBatch);
        QStringList numbers;
        bool opening = false;
        {
            QMutexLocker turn(&gateway.turn);
            for (const IbkrContract& contract : part) {
                numbers.append(QString::number(contract.conid));
                opening = opening || !gateway.lines.contains(contract.conid);
                // For anything but a share, IBKR wants to have been asked for the ticker first.
                if (contract.type != QLatin1String("STK") && !contract.ticker.isEmpty() &&
                    !gateway.searched.contains(contract.ticker) &&
                    ibk_ask(creds, "GET", "/iserver/secdef/search?symbol=" + ibk_escaped(contract.ticker))
                        .error.isEmpty())
                    gateway.searched.insert(contract.ticker);
            }
        }
        const QString path =
            QStringLiteral("/iserver/marketdata/snapshot?conids=%1&fields=%2").arg(numbers.join(','), kFields);
        for (int look = 0; look < kLooks; ++look) {
            if (look > 0)
                QThread::msleep(static_cast<unsigned long>(IBKRBroker::pace.settle));
            const auto answer = ibk_ask(creds, "GET", path);
            if (!answer.error.isEmpty())
                return {false, std::nullopt, answer.error};
            qsizetype priced = 0;
            for (const QJsonValue& value : answer.json.array()) {
                const QJsonObject row = value.toObject();
                lines.insert(ibk_text(row, "conid").toLongLong(), row);
                priced += row.contains("31") ? 1 : 0;
            }
            if (!opening || priced >= numbers.size())
                break;
        }
        QMutexLocker turn(&gateway.turn);
        for (const IbkrContract& contract : part)
            gateway.lines.insert(contract.conid);
    }
    return {true, lines};
}

// Why there are no prices in `line`.
QString ibk_no_price(const QJsonObject& line, const QString& symbol) {
    const QString kind = ibk_text(line, "6509");
    return kind.startsWith(QLatin1Char('O'))
               ? ibk_tr("IBKR gives out prices only after you have accepted its Market Data API agreement: at its "
                        "website, under Settings, Market Data Subscriptions.")
           : kind.startsWith(QLatin1Char('N'))
               ? ibk_tr("Your IBKR user has no market data subscription for %1.").arg(symbol)
               : ibk_tr("IBKR has no price of %1 yet.").arg(symbol);
}

BrokerQuote ibk_quote(const QJsonObject& line, const IbkrContract& contract) {
    BrokerQuote quote;
    quote.exchange = contract.exchange;
    quote.ltp = ibkr_snapshot_num(line.value("31"));
    quote.high = ibkr_snapshot_num(line.value("70"));
    quote.low = ibkr_snapshot_num(line.value("71"));
    quote.open = ibkr_snapshot_num(line.value("7295"));
    quote.close = ibkr_snapshot_num(line.value("7741"));
    quote.volume = ibkr_snapshot_volume(line.value(QLatin1String(line.contains("7762") ? "7762" : "87")));
    quote.bid = ibkr_snapshot_num(line.value("84"));
    quote.ask = ibkr_snapshot_num(line.value("86"));
    quote.bid_size = ibkr_snapshot_volume(line.value("88"));
    quote.ask_size = ibkr_snapshot_volume(line.value("85"));
    if (contract.type == QLatin1String("OPT")) // of a share it is that of all its options
        quote.oi = qint64(ibkr_snapshot_volume(line.value("7638")));
    if (quote.ltp > 0 && quote.close > 0) {
        quote.change = quote.ltp - quote.close;
        quote.change_pct = quote.change / quote.close * 100.0;
    }
    quote.timestamp = int64_t(ibk_number(line, "_updated"));
    return quote;
}

// ── Orders ──────────────────────────────────────────────────────────────────

bool ibk_has_limit(OrderType type) {
    return type == OrderType::Limit || type == OrderType::StopLossLimit;
}

bool ibk_has_stop(OrderType type) {
    return type == OrderType::StopLoss || type == OrderType::StopLossLimit;
}

OrderSide ibk_other(OrderSide side) {
    return side == OrderSide::Buy ? OrderSide::Sell : OrderSide::Buy;
}

struct IbkrOrder {
    BrokerOrderInfo info{};
    qint64 conid = 0;
    QString reference{}; // what we called it
};

// All that IBKR says of one order of the running session.
ApiResponse<QJsonObject> ibk_state(const BrokerCredentials& creds, const QString& id) {
    const auto answer = ibk_ask(creds, "GET", "/iserver/account/order/status/" + id);
    if (!answer.error.isEmpty() || !answer.json.object().contains("order_status"))
        return {false, std::nullopt, ibk_unread(answer)};
    return {true, answer.json.object()};
}

// What the list of orders does not say: both prices of a stop with a limit, and whether an order
// that is not working can still come to life. Asked for again only when something has changed.
void ibk_complete(const BrokerCredentials& creds, IbkrOrder& order, const QString& description) {
    static QMutex mutex;
    static QHash<QString, QJsonObject> known;
    const bool inactive = order.info.status == QLatin1String("inactive");
    const bool two_prices = order.info.order_type == QLatin1String(order_type_str(OrderType::StopLossLimit)) &&
                            !order_is_done(order.info.status);
    if (!inactive && !two_prices)
        return;
    const QString key = QStringLiteral("%1 %2 %3 %4")
                            .arg(ibk_memory().orders_sent(ibk_owner(creds)))
                            .arg(order.info.order_id, order.info.status, description);
    QJsonObject state;
    {
        QMutexLocker lock(&mutex);
        state = known.value(key);
    }
    if (state.isEmpty()) {
        state = ibk_state(creds, order.info.order_id).data.value_or(QJsonObject());
        if (!state.isEmpty()) {
            QMutexLocker lock(&mutex);
            if (known.size() > 500)
                known.clear();
            known.insert(key, state);
        }
    }
    if (two_prices && ibk_number(state, "stop_price") > 0) {
        order.info.price = ibk_number(state, "limit_price");
        order.info.trigger_price = order.info.stop_price = ibk_number(state, "stop_price");
    }
    if (inactive) {
        order.info.status = state.value("cannot_cancel_order").toBool() ? "rejected" : "pending";
        if (order.info.message.isEmpty())
            order.info.message = ibk_text(state, "order_status_description");
    }
}

const QString kIbkOrders = QStringLiteral("/iserver/account/orders");

QVector<IbkrOrder> ibk_orders_in(const BrokerCredentials& creds, const QJsonDocument& list) {
    static const QHash<QString, QString> kStates{{"pendingsubmit", "pending"},
                                                 {"presubmitted", "pending"},
                                                 {"filled", "filled"},
                                                 {"cancelled", "cancelled"},
                                                 {"inactive", "inactive"}};
    const QString account = ibk_account(creds);
    QVector<QJsonObject> rows;
    QVector<qint64> conids;
    for (const QJsonValue& value : list.object().value("orders").toArray()) {
        const QJsonObject row = value.toObject();
        if (ibk_text(row, "acct") != account && ibk_text(row, "account") != account)
            continue;
        rows.append(row);
        conids.append(ibk_text(row, "conid").toLongLong());
    }
    const auto contracts = ibk_contracts(creds, conids);

    QVector<IbkrOrder> orders;
    for (qsizetype i = 0; i < rows.size(); ++i) {
        const QJsonObject& row = rows.at(i);
        IbkrOrder order;
        order.conid = conids.at(i);
        order.reference = ibk_text(row, "order_ref");
        const auto contract = contracts.constFind(order.conid);
        BrokerOrderInfo& info = order.info;
        info.order_id = ibk_text(row, "orderId");
        info.symbol = contract != contracts.cend() ? contract->symbol : ibk_app_name(ibk_text(row, "ticker"), {});
        info.exchange = contract != contracts.cend() ? contract->exchange : ibk_place(ibk_text(row, "listingExchange"));
        info.side = ibk_text(row, "side").startsWith(QLatin1Char('B'), Qt::CaseInsensitive) ? "buy" : "sell";
        const QString type = ibk_text(row, "orderType");
        const auto known = order_type_from_str(type);
        info.order_type = known ? QString::fromLatin1(order_type_str(*known)) : type.toUpper();
        info.quantity = ibk_number(row, "totalSize");
        info.filled_qty = ibk_number(row, "filledQuantity");
        info.avg_price = ibk_number(row, "avgPrice");
        const bool stop = known && ibk_has_stop(*known);
        (known == OrderType::StopLoss ? info.stop_price : info.price) = ibk_number(row, "price");
        info.trigger_price = info.stop_price;
        info.status = kStates.value(ibk_text(row, "status").toLower(), QStringLiteral("open"));
        if (stop && info.filled_qty <= 0 &&
            (info.status == QLatin1String("pending") || info.status == QLatin1String("open")))
            info.status = QStringLiteral("trigger_pending");
        else if (info.filled_qty > 0 && info.status == QLatin1String("open"))
            info.status = QStringLiteral("partial");
        info.message = ibk_text(row, "order_cancellation_by_system_reason");
        if (info.message.isEmpty() && ibk_text(row, "status").contains(QLatin1String("Cancel"), Qt::CaseInsensitive) &&
            !order_is_done(info.status))
            info.message = ibk_tr("Its cancellation has been asked for. Until that is confirmed it can still fill.");
        info.timestamp = ibk_utc(row, "lastExecutionTime_r");
        ibk_complete(creds, order, ibk_text(row, "orderDesc"));
        orders.append(order);
    }
    return orders;
}

// The orders of the account: those that wait, and those that ended in the running session.
ApiResponse<QVector<IbkrOrder>> ibk_book(const BrokerCredentials& creds) {
    const auto answer = ibk_list(creds, kIbkOrders);
    if (!answer.error.isEmpty() || !answer.json.object().value("orders").isArray())
        return {false, std::nullopt, ibk_unread(answer)};
    return {true, ibk_orders_in(creds, answer.json)};
}

// Type and prices, as an order and the change of one need them.
void ibk_add_terms(QJsonObject& ticket, OrderType type, double price, double stop) {
    static const QHash<OrderType, QString> kTypes{{OrderType::Market, "MKT"},
                                                  {OrderType::Limit, "LMT"},
                                                  {OrderType::StopLoss, "STP"},
                                                  {OrderType::StopLossLimit, "STOP_LIMIT"}};
    ticket["orderType"] = kTypes.value(type);
    if (type != OrderType::Market)
        ticket["price"] = type == OrderType::StopLoss ? stop : price;
    if (type == OrderType::StopLossLimit)
        ticket["auxPrice"] = stop;
}

QJsonObject ibk_ticket(const BrokerCredentials& creds, qint64 conid, OrderSide side, double quantity, OrderType type,
                       double price, double stop, const QString& tif) {
    QJsonObject ticket{{"acctId", ibk_account(creds)},
                       {"conid", conid},
                       {"side", side == OrderSide::Buy ? "BUY" : "SELL"},
                       {"quantity", quantity},
                       {"tif", tif}};
    ibk_add_terms(ticket, type, price, stop);
    return ticket;
}

// The order, followed by its stop-loss and target.
QJsonArray ibk_tickets(const BrokerCredentials& creds, const UnifiedOrder& order, qint64 conid,
                       const QString& reference) {
    const QString validity = order.validity.trimmed().toUpper();
    const bool at_close = validity == QLatin1String("CLS"); // a type of order there
    QJsonObject entry = ibk_ticket(creds, conid, order.side, order.quantity, order.order_type, order.price,
                                   order.stop_price, validity.isEmpty() || at_close ? "DAY" : validity);
    entry["cOID"] = reference;
    if (at_close)
        entry["orderType"] = order.order_type == OrderType::Market ? "MOC" : "LOC";
    if (order.amo)
        entry["outsideRTH"] = true;
    QJsonArray tickets{entry};
    // They start to work as the entry fills, and the first to fill cancels the other.
    for (const auto& [type, level] :
         {std::pair(OrderType::StopLoss, order.stop_loss), std::pair(OrderType::Limit, order.take_profit)}) {
        if (level <= 0)
            continue;
        QJsonObject exit = ibk_ticket(creds, conid, ibk_other(order.side), order.quantity, type, level, level, "GTC");
        exit["parentId"] = reference;
        tickets.append(exit);
    }
    return tickets;
}

// Why IBKR would not take the order, or not as what it is meant; nothing when it will do.
QString ibk_refusal(const UnifiedOrder& order, const IbkrContract& contract) {
    static const QSet<QString> kTypes{"STK", "OPT", "WAR"};
    const QString validity = order.validity.trimmed().toUpper();
    const bool stays = validity.isEmpty() || validity == QLatin1String("DAY") || validity == QLatin1String("GTC");
    if (!kTypes.contains(contract.type))
        return contract.type.isEmpty()
                   ? ibk_tr("IBKR does not say what %1 is, so it cannot be traded here.").arg(order.symbol)
                   : ibk_tr("Only shares and options can be traded at IBKR from here. Use IBKR's own programs for %1.")
                         .arg(order.symbol);
    if (order.quantity < 1 || order.quantity != std::floor(order.quantity))
        return contract.type == QLatin1String("STK") ? ibk_tr("IBKR's gateway takes orders for whole shares only.")
                                                     : ibk_tr("IBKR trades whole contracts only.");
    if (!stays && validity != QLatin1String("IOC") && validity != QLatin1String("OPG") &&
        validity != QLatin1String("CLS"))
        return ibk_tr("IBKR takes orders with the validity DAY, GTC, IOC, OPG or CLS.");
    if (!stays && ibk_has_stop(order.order_type))
        return ibk_tr("IBKR takes only market and limit orders with the validity %1.").arg(validity);
    if (order.amo && (!stays || !ibk_has_limit(order.order_type)))
        return ibk_tr("Outside regular hours IBKR takes only limit orders and stops with a limit, valid for the day "
                      "or until they are cancelled.");
    if (!stays && (order.stop_loss > 0 || order.take_profit > 0))
        return ibk_tr("IBKR takes a stop-loss and a target only with an order that is valid for the day or until it is "
                      "cancelled.");
    if ((ibk_has_limit(order.order_type) && order.price <= 0) ||
        (ibk_has_stop(order.order_type) && order.stop_price <= 0))
        return ibk_tr("The order needs a price.");
    return {};
}

// IBKR asks back about many orders. These questions, by its numbers for them, only repeat what the
// user has just decided: that the price or the size is far from the usual or there is no market
// data, and what market orders and stop orders do.
bool ibk_harmless(const QJsonObject& question, const QString& text) {
    static const QSet<QString> kNumbers{"o163",   "o354",   "o382",   "o383",   "o451",
                                        "o10138", "o10151", "o10152", "o10153", "o10331"};
    const QJsonArray numbers = question.value("messageIds").toArray();
    const bool about_stops = text.contains(QLatin1String("submit a stop order")); // came as "o0" once
    return !numbers.isEmpty() && std::all_of(numbers.begin(), numbers.end(), [&](const QJsonValue& number) {
        return kNumbers.contains(number.toString()) || (about_stops && number.toString() == QLatin1String("o0"));
    });
}

// The words of a question, or of a refusal.
QString ibk_words(const QJsonObject& row) {
    static const QRegularExpression kTags(QStringLiteral("<[^>]*>"));
    QStringList words{ibk_text(row, "message"), ibk_text(row, "text")};
    for (const QJsonValue& part : row.value("message").toArray())
        words.append(part.toString());
    return words.join(QLatin1Char(' ')).replace(kTags, QStringLiteral(" ")).simplified();
}

struct IbkrSent {
    QStringList ids{}; // of what IBKR has taken, in the order it was sent
    QString status{};  // of the first
    QString note{};    // what IBKR had to say to it
    QString error{};
    bool unknown = false; // some of it may have been taken
};

// Sends an order, or a change of one, and answers IBKR's questions. Nothing is sent twice.
IbkrSent ibk_submit(const BrokerCredentials& creds, const QString& path, const QJsonObject& body) {
    IbkrSent sent;
    {
        QMutexLocker turn(&ibk_gateway(creds).turn);
        QStringList notes, questions;
        IbkrAnswer answer = ibk_ask(creds, "POST", path, body);
        for (int rounds = 0; rounds < 12; ++rounds) {
            if (!answer.error.isEmpty()) {
                sent.error = answer.error;
                sent.unknown = answer.status == 0 || answer.status >= 500;
                break;
            }
            const QJsonArray rows = answer.json.isArray() ? answer.json.array() : QJsonArray{answer.json.object()};
            for (const QJsonValue& value : rows) {
                const QJsonObject row = value.toObject();
                if (const qint64 id = ibk_text(row, "order_id").toLongLong(); id > 0) {
                    if (sent.ids.isEmpty())
                        sent.status = ibk_text(row, "order_status");
                    sent.ids.append(QString::number(id));
                    continue;
                }
                const QString question = ibk_text(row, "id");
                const QString words = ibk_words(row);
                if (!question.isEmpty() && ibk_harmless(row, words)) {
                    questions.append(question);
                    notes.append(words);
                    continue;
                }
                if (!question.isEmpty())
                    ibk_ask(creds, "POST", "/iserver/reply/" + question, {{"confirmed", false}});
                sent.error = words.isEmpty() ? ibk_tr("IBKR's answer could not be read.")
                             : question.isEmpty()
                                 ? words
                                 : ibk_tr("IBKR asks: %1 The order was not sent. Place it in IBKR's own programs if "
                                          "you want to answer yes.")
                                       .arg(words);
                sent.unknown = words.isEmpty();
                break;
            }
            if (!sent.error.isEmpty() || questions.isEmpty())
                break;
            answer = ibk_ask(creds, "POST", "/iserver/reply/" + questions.takeFirst(), {{"confirmed", true}});
        }
        if (sent.ids.isEmpty() && sent.error.isEmpty()) {
            sent.error = ibk_tr("IBKR's answer could not be read.");
            sent.unknown = true;
        }
        notes.removeDuplicates();
        if (!sent.ids.isEmpty() && !notes.isEmpty())
            sent.note = ibk_tr("IBKR points out: %1").arg(notes.join(QLatin1Char(' ')));
    }
    ibk_memory().order_sent(ibk_owner(creds));
    return sent;
}

QString ibk_unsure() {
    return ' ' + ibk_tr("It may have been done, outcome unknown: look at your orders before you try again.");
}

// Sends new orders that belong together. `reference` is what the names of those that have one begin
// with: by it they are found when an answer was lost.
IbkrSent ibk_place_orders(const BrokerCredentials& creds, QJsonArray tickets, const QString& reference) {
    const QString path = "/iserver/account/" + ibk_account(creds) + "/orders";
    IbkrSent sent = ibk_submit(creds, path, {{"orders", tickets}});
    if (sent.ids.isEmpty() && sent.error.startsWith(QLatin1String("Unknown order type"), Qt::CaseInsensitive)) {
        // IBKR's documents have two names for a stop with a limit, and it did not know the first.
        bool renamed = false;
        for (qsizetype i = 0; i < tickets.size(); ++i) {
            QJsonObject ticket = tickets.at(i).toObject();
            if (ticket.value("orderType") != QLatin1String("STOP_LIMIT"))
                continue;
            ticket["orderType"] = QStringLiteral("STP LMT");
            tickets.replace(i, ticket);
            renamed = true;
        }
        if (renamed)
            sent = ibk_submit(creds, path, {{"orders", tickets}});
    }
    if (!sent.unknown)
        return sent;
    QStringList found;
    for (const IbkrOrder& order : ibk_book(creds).data.value_or(QVector<IbkrOrder>())) {
        if (order.reference.startsWith(reference))
            found.append(order.info.order_id);
    }
    if (found.size() >= sent.ids.size())
        sent.ids = found;
    if (sent.ids.isEmpty())
        sent.error += ibk_unsure();
    return sent;
}

// What IBKR gave back for an order as the app wants to know it.
OrderPlaceResponse ibk_placed(const BrokerCredentials& creds, const IbkrSent& sent, qsizetype count) {
    if (sent.ids.isEmpty())
        return {false, {}, sent.error};
    OrderPlaceResponse placed{true, sent.ids.first(), {}, sent.note};
    if (sent.status.compare(QLatin1String("Inactive"), Qt::CaseInsensitive) == 0) {
        const QJsonObject state = ibk_state(creds, placed.order_id).data.value_or(QJsonObject());
        const QString why = ibk_text(state, "order_status_description");
        if (state.value("cannot_cancel_order").toBool())
            return {false, {}, ibk_tr("IBKR has refused the order. %1").arg(why).trimmed()};
        placed.note = ibk_tr("IBKR has the order, but it is not working yet: look at it in the list of orders. %1")
                          .arg(why)
                          .trimmed();
    } else if (sent.status.compare(QLatin1String("PendingSubmit"), Qt::CaseInsensitive) == 0 && placed.note.isEmpty()) {
        placed.note = ibk_tr("IBKR has not confirmed the order yet. If it stays so, IBKR wants an answer that can only "
                             "be given in its own programs.");
    }
    if (sent.ids.size() < count)
        placed.note = ibk_tr("IBKR has confirmed the order, but not its stop-loss and target: look at your orders "
                             "whether they are there. %1")
                          .arg(sent.error)
                          .trimmed();
    return placed;
}

// Changes a resting order. IBKR wants all of it again, also what stays.
IbkrSent ibk_change(const BrokerCredentials& creds, const QString& id, OrderType type, double quantity, double price,
                    double stop) {
    const auto now = ibk_state(creds, id);
    if (!now.data)
        return {.error = now.error};
    const qint64 conid = ibk_text(*now.data, "conid").toLongLong();
    const QString tif = ibk_text(*now.data, "tif").toUpper();
    if (conid <= 0 || tif.isEmpty())
        return {.error = ibk_tr("IBKR does not say enough about this order to change it: cancel it and place a new "
                                "one.")};
    if (now.data->value("order_not_editable").toBool())
        return {.error = ibk_tr("IBKR does not let this order be changed any more.")};
    const bool buy = ibk_text(*now.data, "side").startsWith(QLatin1Char('B'));
    QJsonObject ticket =
        ibk_ticket(creds, conid, buy ? OrderSide::Buy : OrderSide::Sell, quantity, type, price, stop, tif);
    if (now.data->value("outside_rth").toBool())
        ticket["outsideRTH"] = true;
    IbkrSent sent = ibk_submit(creds, "/iserver/account/" + ibk_account(creds) + "/order/" + id, ticket);
    if (sent.unknown)
        sent.error += ibk_unsure();
    return sent;
}

QString ibk_cancel(const BrokerCredentials& creds, const QString& id) {
    const auto answer = ibk_ask(creds, "DELETE", "/iserver/account/" + ibk_account(creds) + "/order/" + id);
    ibk_memory().order_sent(ibk_owner(creds));
    return answer.json.object().contains("order_id") && answer.error.isEmpty() ? QString() : ibk_unread(answer);
}

// IBKR's word for the state of an order, in small letters: "submitted", "pendingcancel", "cancelled", …
QString ibk_state_word(const BrokerCredentials& creds, const QString& id) {
    return ibk_text(ibk_state(creds, id).data.value_or(QJsonObject()), "order_status").toLower();
}

// ── Positions ───────────────────────────────────────────────────────────────

ApiResponse<QJsonArray> ibk_rows(const BrokerCredentials& creds) {
    const auto answer = ibk_ask(creds, "GET", "/portfolio2/" + ibk_account(creds) + "/positions");
    if (!answer.error.isEmpty() || !answer.json.isArray())
        return {false, std::nullopt, ibk_unread(answer)};
    return {true, answer.json.array()};
}

// What is held of an instrument; negative = sold short.
ApiResponse<double> ibk_held(const BrokerCredentials& creds, qint64 conid) {
    const auto rows = ibk_rows(creds);
    if (!rows.data)
        return {false, std::nullopt, rows.error};
    double held = 0;
    for (const QJsonValue& row : *rows.data) {
        if (ibk_text(row.toObject(), "conid").toLongLong() == conid)
            held += ibk_number(row.toObject(), "position");
    }
    return {true, held};
}

// How much an order on `side` can close. An entry that has just filled may take a moment to become
// a position.
ApiResponse<double> ibk_closable(const BrokerCredentials& creds, qint64 conid, OrderSide side, double quantity) {
    for (int look = 0;; ++look) {
        const auto held = ibk_held(creds, conid);
        if (!held.data)
            return held;
        const double closable = side == OrderSide::Sell ? *held.data : -*held.data;
        if (closable >= quantity || look == 3)
            return {true, closable};
        QThread::msleep(static_cast<unsigned long>(IBKRBroker::pace.settle));
    }
}

// ── Trigger orders ──────────────────────────────────────────────────────────

struct IbkrLeg {
    OrderType type = OrderType::Limit;
    double price = 0;
    double stop = 0;
};

IbkrLeg ibk_leg(const GttTrigger& leg, bool stop) {
    if (!stop)
        return {OrderType::Limit, trigger_target_price(leg), 0};
    return {trigger_wants_limit(leg) ? OrderType::StopLossLimit : OrderType::StopLoss, leg.limit_price,
            leg.trigger_price};
}

// The orders of a trigger order, "exit-…-1" and "exit-…-2", by the name they share.
QMap<QString, QVector<IbkrOrder>> ibk_trigger_orders(const QVector<IbkrOrder>& book) {
    QMap<QString, QVector<IbkrOrder>> orders;
    for (const IbkrOrder& order : book) {
        if (order.reference.startsWith(kIbkTriggerRef))
            orders[order.reference.section(QLatin1Char('-'), 0, 1)].append(order);
    }
    return orders;
}

GttOrder ibk_trigger_order(const QString& id, const QVector<IbkrOrder>& legs) {
    static const QHash<QString, QString> kStates{
        {"filled", "triggered"}, {"cancelled", "cancelled"}, {"expired", "expired"}, {"rejected", "rejected"}};
    GttOrder gtt;
    gtt.gtt_id = id;
    for (const IbkrOrder& order : legs) {
        const BrokerOrderInfo& leg = order.info;
        const bool stop = leg.stop_price > 0;
        gtt.symbol = leg.symbol;
        gtt.exchange = leg.exchange;
        gtt.updated_at = leg.timestamp;
        gtt.triggers.append({stop ? leg.stop_price : leg.price, leg.price, leg.quantity,
                             order_side_from_str(leg.side).value_or(OrderSide::Sell),
                             stop && leg.price <= 0 ? OrderType::Market : OrderType::Limit, ProductType::Margin});
        // The two end together, one filled and the other cancelled.
        const QString state = kStates.value(leg.status, QStringLiteral("active"));
        if (gtt.status.isEmpty() || state == QLatin1String("triggered") ||
            (state == QLatin1String("active") && gtt.status != QLatin1String("triggered")))
            gtt.status = state;
    }
    gtt.type = gtt.triggers.size() == 2 ? GttOrderType::OCO : GttOrderType::Single;
    return gtt;
}

} // namespace

QMap<QString, QString> IBKRBroker::auth_headers(const BrokerCredentials&) const {
    return {{"User-Agent", "FinceptTerminal"}}; // IBKR wants to have one
}

bool IBKRBroker::is_paper_environment(const BrokerCredentials& creds) const {
    const QJsonObject stored = QJsonDocument::fromJson(creds.additional_data.toUtf8()).object();
    return stored.value("environment") == QLatin1String("paper"); // as IBKR said at sign-in, never by the number
}

// ── Signing in ──────────────────────────────────────────────────────────────

TokenExchangeResponse IBKRBroker::exchange_token(const QString& api_key, const QString& api_secret, const QString&) {
    BrokerCredentials creds;
    creds.api_key = creds.user_id = api_key.trimmed().toUpper();
    creds.api_secret = api_secret;
    const QString address = ibk_address(creds);
    if (creds.user_id.isEmpty())
        return {.success = false, .error = ibk_tr("Enter the number of your account, such as U1234567.")};

    IbkrAnswer answer = ibk_send(creds, "POST", QStringLiteral("/iserver/auth/status"));
    if (answer.status == 0)
        return {.success = false,
                .error = ibk_tr("IBKR's Client Portal Gateway does not answer at %1 (%2). Start it on this computer, "
                                "open that address in your browser and sign in there.")
                             .arg(address, answer.error)};
    // The user is signed in, but the session to trade in was not opened yet, or has ended for want of
    // use. One that is open elsewhere is left alone: a user has only one.
    if (answer.error.isEmpty() && !answer.json.object().value("authenticated").toBool() &&
        !answer.json.object().value("competing").toBool()) {
        answer = ibk_send(creds, "POST", QStringLiteral("/iserver/auth/ssodh/init"),
                          {{"publish", true}, {"compete", false}});
        QThread::msleep(static_cast<unsigned long>(pace.session));
    }
    if (!answer.error.isEmpty())
        return {.success = false, .error = answer.error.remove(QStringLiteral("[TOKEN_EXPIRED] "))};
    const QJsonObject session = answer.json.object();
    if (!session.value("authenticated").toBool())
        return {.success = false,
                .error = session.value("competing").toBool()
                             ? ibk_tr("Your IBKR user is trading in another program (TWS, IBKR Mobile, the website), "
                                      "and IBKR allows one at a time. Sign out there, or sign in to the gateway with "
                                      "a second user name.")
                             : ibk_tr("You are not signed in to IBKR's gateway. Open %1 in your browser and sign in.")
                                   .arg(address)};

    IbkrGateway& gateway = ibk_gateway(creds);
    QMutexLocker turn(&gateway.turn);
    gateway.accounts.clear();
    if (QString error = ibk_ready(creds, gateway); !error.isEmpty())
        return {.success = false, .error = error.remove(QStringLiteral("[TOKEN_EXPIRED] "))};
    return {.success = true,
            .access_token = address,
            .user_id = creds.user_id,
            .additional_data = gateway.paper ? QStringLiteral("{\"environment\":\"paper\"}")
                                             : QStringLiteral("{\"environment\":\"live\"}")};
}

SessionCheck IBKRBroker::validate_session(const BrokerCredentials& creds) {
    const IbkrAnswer answer = ibk_send(creds, "POST", QStringLiteral("/iserver/auth/status"));
    if (answer.error.startsWith(QLatin1String("[TOKEN_EXPIRED]")))
        return {SessionCheck::Status::Expired, 0, answer.error};
    if (!answer.error.isEmpty() || !answer.json.object().contains("authenticated"))
        return {SessionCheck::Status::Inconclusive, 0, answer.error};
    return answer.json.object().value("authenticated").toBool()
               ? SessionCheck{SessionCheck::Status::Valid, 0, {}}
               : SessionCheck{SessionCheck::Status::Expired, 0, ibk_tr("IBKR's trading session has ended.")};
}

// While the user is signed in to the gateway, a new session needs nothing from him.
TokenExchangeResponse IBKRBroker::refresh_session(const BrokerCredentials& creds) {
    return exchange_token(ibk_account(creds), ibk_address(creds), {});
}

// ── Orders ──────────────────────────────────────────────────────────────────

OrderPlaceResponse IBKRBroker::place_order(const BrokerCredentials& creds, const UnifiedOrder& order) {
    const auto contract = ibk_meant(creds, order.symbol, order.exchange, order.instrument_token);
    if (!contract.data)
        return {false, {}, contract.error};
    if (const QString refusal = ibk_refusal(order, *contract.data); !refusal.isEmpty())
        return {false, {}, refusal};
    if (order.instrument_token.isEmpty() && ibk_misnamed(order.symbol, *contract.data))
        return {false, {}, ibk_tr("The number in %1 is that of %2.").arg(order.symbol, contract.data->symbol)};
    const bool closer = order_only_closes(order);
    if (closer || order.stop_loss > 0 || order.take_profit > 0) {
        const auto closable = ibk_closable(creds, contract.data->conid, order.side, closer ? order.quantity : 0);
        if (!closable.data)
            return {false,
                    {},
                    ibk_tr("Your positions could not be read, and this order depends on them: %1").arg(closable.error)};
        if (closer && *closable.data < order.quantity)
            return {
                false, {}, ibk_tr("There is no position in %1 of this size for the order to close.").arg(order.symbol)};
        if (!closer && *closable.data > 0)
            return {false,
                    {},
                    ibk_tr("This order closes a position, so there is nothing for its stop-loss and target "
                           "to protect.")};
    }
    const QString reference = client_order_ref_for(order, 60);
    const QJsonArray tickets = ibk_tickets(creds, order, contract.data->conid, reference);
    return ibk_placed(creds, ibk_place_orders(creds, tickets, reference), tickets.size());
}

ApiResponse<OrderMargin> IBKRBroker::get_order_margins(const BrokerCredentials& creds, const UnifiedOrder& order) {
    const auto contract = ibk_meant(creds, order.symbol, order.exchange, order.instrument_token);
    if (!contract.data)
        return {false, std::nullopt, contract.error};
    if (const QString refusal = ibk_refusal(order, *contract.data); !refusal.isEmpty())
        return {false, std::nullopt, refusal};
    ibk_lines(creds, {*contract.data}); // IBKR wants its price to have been asked for
    const auto answer =
        ibk_ask(creds, "POST", "/iserver/account/" + ibk_account(creds) + "/orders/whatif",
                {{"orders", ibk_tickets(creds, order, contract.data->conid, make_client_order_ref(40))}});
    const QJsonObject preview = answer.json.object();
    if (!answer.error.isEmpty() || !preview.value("initial").isObject())
        return {false, std::nullopt, ibk_unread(answer)};
    OrderMargin margin;
    margin.symbol = order.symbol;
    margin.exchange = order.exchange;
    margin.side = order.side == OrderSide::Buy ? "BUY" : "SELL";
    margin.quantity = order.quantity;
    margin.price = order.price;
    margin.total = std::max(0.0, ibk_number(preview.value("initial").toObject(), "change"));
    return {true, margin};
}

OrderPlaceResponse IBKRBroker::change_order(const BrokerCredentials& creds, const OrderChange& change) {
    if (!order_type_from_str(change.now.order_type))
        return {false, {}, ibk_tr("This kind of order can only be changed in IBKR's own programs.")};
    if (change.quantity < 1 || change.quantity != std::floor(change.quantity))
        return {false, {}, ibk_tr("IBKR's gateway takes orders for whole shares only.")};
    if ((ibk_has_limit(change.type) && change.price <= 0) || (ibk_has_stop(change.type) && change.stop_price <= 0))
        return {false, {}, ibk_tr("The order needs a price.")};
    const IbkrSent sent =
        ibk_change(creds, change.now.order_id, change.type, change.quantity, change.price, change.stop_price);
    return ibk_placed(creds, sent, 1);
}

ApiResponse<QJsonObject> IBKRBroker::cancel_order(const BrokerCredentials& creds, const QString& order_id) {
    if (const QString error = ibk_cancel(creds, order_id); !error.isEmpty())
        return {false, std::nullopt, error};
    return {true, QJsonObject{{"order_id", order_id}}};
}

ApiResponse<CancelAllResult> IBKRBroker::cancel_all_orders(const BrokerCredentials& creds) {
    // What was waiting when the orders were last read: afterwards the list does not tell when one was
    // cancelled.
    QSet<QString> waiting;
    if (const auto known = ibk_memory().recall(ibk_owner(creds), kIbkOrders, 600'000)) {
        for (const IbkrOrder& order : ibk_orders_in(creds, *known)) {
            if (!order_is_done(order.info.status))
                waiting.insert(order.info.order_id);
        }
    }
    ibk_cancel(creds, QStringLiteral("-1")); // every order of the account at once
    const auto book = ibk_book(creds);
    if (!book.data)
        return {
            false, std::nullopt,
            ibk_tr("IBKR was told to cancel all orders, but the list of them could not be read: %1").arg(book.error)};
    CancelAllResult result;
    for (const IbkrOrder& order : *book.data) {
        const QString& id = order.info.order_id;
        const bool gone = order.info.status == QLatin1String("cancelled") && waiting.contains(id);
        if (!gone && order_is_done(order.info.status))
            continue;
        ++result.total_attempted;
        const QString error = gone ? QString() : ibk_cancel(creds, id);
        if (error.isEmpty() || ibk_state_word(creds, id).contains(QLatin1String("cancel")))
            result.canceled_order_ids.append(id);
        else
            result.failed.append({id, error});
    }
    return {true, result};
}

ApiResponse<QVector<BrokerOrderInfo>> IBKRBroker::get_orders(const BrokerCredentials& creds) {
    const auto book = ibk_book(creds);
    if (!book.data)
        return {false, std::nullopt, book.error};
    QVector<BrokerOrderInfo> orders;
    for (const IbkrOrder& order : *book.data)
        orders.append(order.info);
    return {true, orders};
}

ApiResponse<QVector<BrokerFill>> IBKRBroker::get_fills(const BrokerCredentials& creds) {
    const auto answer = ibk_list(creds, QStringLiteral("/iserver/account/trades"));
    if (!answer.error.isEmpty() || !answer.json.isArray())
        return {false, std::nullopt, ibk_unread(answer)};
    QVector<qint64> conids;
    for (const QJsonValue& row : answer.json.array())
        conids.append(ibk_text(row.toObject(), "conid").toLongLong());
    const auto contracts = ibk_contracts(creds, conids);
    QVector<BrokerFill> fills;
    for (const QJsonValue& value : answer.json.array()) {
        const QJsonObject row = value.toObject();
        const QString side = ibk_text(row, "side"); // others: an option was exercised, or has lapsed
        if (ibk_text(row, "account") != ibk_account(creds) ||
            (side != QLatin1String("B") && side != QLatin1String("S")))
            continue;
        const IbkrContract contract = contracts.value(ibk_text(row, "conid").toLongLong());
        BrokerFill fill;
        fill.fill_id = ibk_text(row, "execution_id");
        fill.order_id = ibk_text(row, "order_id");
        fill.symbol = contract.conid > 0 ? contract.symbol : ibk_text(row, "symbol");
        fill.exchange = contract.conid > 0 ? contract.exchange : ibk_place(ibk_text(row, "listing_exchange"));
        fill.side = side == QLatin1String("B") ? OrderSide::Buy : OrderSide::Sell;
        fill.quantity = ibk_number(row, "size");
        fill.price = ibk_number(row, "price");
        fill.timestamp = ibk_utc(row, "trade_time_r");
        fills.append(fill);
    }
    return {true, fills};
}

// ── Positions and money ─────────────────────────────────────────────────────

ApiResponse<QVector<BrokerPosition>> IBKRBroker::get_positions(const BrokerCredentials& creds) {
    const auto rows = ibk_rows(creds);
    if (!rows.data)
        return {false, std::nullopt, rows.error};
    QVector<qint64> conids;
    QHash<qint64, QString> told;
    for (const QJsonValue& row : *rows.data) {
        conids.append(ibk_text(row.toObject(), "conid").toLongLong());
        told.insert(conids.last(), ibk_text(row.toObject(), "description"));
    }
    const auto contracts = ibk_contracts(creds, conids, told);
    const auto lines = ibk_lines(creds, contracts.values()).data.value_or(QHash<qint64, QJsonObject>());
    QString base;
    {
        IbkrGateway& gateway = ibk_gateway(creds);
        QMutexLocker turn(&gateway.turn);
        base = gateway.currencies.value(ibk_account(creds));
    }

    QVector<BrokerPosition> positions;
    for (const QJsonValue& value : *rows.data) {
        const QJsonObject row = value.toObject();
        const qint64 conid = ibk_text(row, "conid").toLongLong();
        const double quantity = ibk_number(row, "position");
        const double booked = ibk_number(row, "realizedPnl"); // today
        if (quantity == 0 && booked == 0)
            continue;
        const IbkrContract contract = contracts.value(conid);
        const QJsonObject line = lines.value(conid);
        const double price = ibk_number(row, "marketPrice");
        BrokerPosition position;
        position.symbol = contract.symbol.isEmpty() ? ibk_text(row, "description") : contract.symbol;
        position.exchange = contract.exchange;
        position.instrument_token = QString::number(conid);
        position.quantity = quantity;
        position.side = quantity > 0 ? "LONG" : quantity < 0 ? "SHORT" : "";
        // The value has the 100 shares of an option contract in it, the prices have not.
        const double value_of_one = price > 0 && quantity != 0 ? ibk_number(row, "marketValue") / quantity / price : 0;
        position.multiplier = contract.multiplier > 0 ? contract.multiplier : value_of_one;
        position.avg_price = quantity != 0 ? ibk_number(row, "avgPrice") : 0;
        position.ltp = price;
        position.pnl = quantity != 0 ? ibk_number(row, "unrealizedPnl") : booked;
        // London shares are quoted in pence, and IBKR keeps the account's books in pounds. The app
        // goes by the price as it is quoted.
        const double quoted = ibkr_snapshot_num(line.value("31"));
        if (price > 0 && quoted / price > 50 && quoted / price < 200) {
            position.ltp *= 100;
            position.avg_price *= 100;
            position.multiplier /= 100;
        }
        if (position.avg_price > 0 && position.ltp > 0)
            position.pnl_pct = (position.ltp / position.avg_price - 1.0) * (quantity > 0 ? 100.0 : -100.0);
        // In which currency IBKR gives it for a foreign share, it does not say.
        if (line.contains("7920") && !base.isEmpty() && ibk_text(row, "currency") == base)
            position.day_pnl = ibkr_snapshot_num(line.value("7920"));
        positions.append(position);
    }
    return {true, positions};
}

// Shares held for long are positions as well, and counted there.
ApiResponse<QVector<BrokerHolding>> IBKRBroker::get_holdings(const BrokerCredentials&) {
    return {true, QVector<BrokerHolding>()};
}

ApiResponse<BrokerFunds> IBKRBroker::get_funds(const BrokerCredentials& creds) {
    const auto answer = ibk_ask(creds, "GET", "/portfolio/" + ibk_account(creds) + "/summary");
    const QJsonObject summary = answer.json.object();
    if (!answer.error.isEmpty() || !summary.contains("netliquidation"))
        return {false, std::nullopt, ibk_unread(answer)};
    const auto amount = [&summary](const char* key) {
        return ibk_number(summary.value(QLatin1String(key)).toObject(), "amount");
    };
    BrokerFunds funds;
    funds.total_balance = amount("netliquidation");
    funds.available_balance = amount("availablefunds"); // what margin can be taken from
    funds.used_margin = amount("initmarginreq");
    funds.collateral = amount("grosspositionvalue");
    funds.raw_data = summary;
    funds.raw_data["currency"] = ibk_text(summary.value("netliquidation").toObject(), "currency");
    return {true, funds};
}

OrderPlaceResponse IBKRBroker::close(const BrokerCredentials& creds, const BrokerPosition& position) {
    const auto contract = ibk_meant(creds, position.symbol, position.exchange, position.instrument_token);
    if (!contract.data)
        return {false, {}, contract.error};
    UnifiedOrder order = closing_order(position);
    order.quantity = std::floor(std::abs(position.quantity) + 1e-9);
    if (const QString refusal = ibk_refusal(order, *contract.data); !refusal.isEmpty())
        return {false, {}, refusal};
    const auto held = ibk_held(creds, contract.data->conid);
    if (!held.data)
        return {false, {}, held.error};
    const double closable = order.side == OrderSide::Sell ? *held.data : -*held.data;
    if (closable < order.quantity)
        return {false,
                {},
                ibk_tr("There is no position in %1 of this size any more: it may just have been closed.")
                    .arg(position.symbol)};

    // Orders that rest to close it go on working when it is closed, and would then open a new one.
    const auto book = ibk_book(creds);
    if (!book.data)
        return {false,
                {},
                ibk_tr("The orders that may be waiting to close this position could not be read: %1").arg(book.error)};
    QStringList resting;
    double taken = 0;
    for (const IbkrOrder& other : *book.data) {
        if (other.conid != contract.data->conid || order_is_done(other.info.status) ||
            order_side_from_str(other.info.side) != order.side)
            continue;
        resting.append(other.info.order_id);
        taken = std::max(taken, other.info.quantity - other.info.filled_qty);
    }
    const bool whole = order.quantity >= std::floor(closable + 1e-9);
    if (!whole && taken + order.quantity > closable)
        return {
            false,
            {},
            ibk_tr("Orders for %1 of %2 are waiting to close this position already. Cancel them first, or close all "
                   "of it.")
                .arg(taken)
                .arg(position.symbol)};
    QStringList left;
    for (const QString& id : whole ? resting : QStringList()) {
        ibk_cancel(creds, id); // one of two that cancel each other may have taken the other with it
        QString state = ibk_state_word(creds, id);
        for (int look = 0; look < 8 && state != QLatin1String("cancelled") && state != QLatin1String("filled");
             ++look) {
            QThread::msleep(static_cast<unsigned long>(pace.settle)); // cancelling takes a moment
            state = ibk_state_word(creds, id);
        }
        if (state != QLatin1String("cancelled") && state != QLatin1String("filled"))
            left.append(id);
    }
    const QString bare = ' ' + ibk_tr("Its exit orders were cancelled for this, so the position may be open without a "
                                      "stop: close it again or place a new one.");
    if (whole && !resting.isEmpty()) { // one of them may have filled at the last moment
        const auto now = ibk_held(creds, contract.data->conid);
        if (!now.data)
            return {false, {}, now.error + bare};
        order.quantity = std::floor((order.side == OrderSide::Sell ? *now.data : -*now.data) + 1e-9);
        if (order.quantity < 1)
            return {true, {}, {}, ibk_tr("One of its exit orders has just closed the position.")};
    }

    const QString reference = make_client_order_ref(40);
    OrderPlaceResponse closed = ibk_placed(
        creds, ibk_place_orders(creds, ibk_tickets(creds, order, contract.data->conid, reference), reference), 1);
    if (closed.success && !left.isEmpty())
        closed.note = ibk_tr("Its exit order %1 could not be cancelled. Cancel it: it could open a new position.")
                          .arg(left.join(QStringLiteral(", ")));
    else if (closed.success && std::abs(position.quantity) - order.quantity > 1e-9)
        closed.note = ibk_tr("%1 of a share is left: IBKR's gateway takes no orders for that.")
                          .arg(std::abs(position.quantity) - order.quantity);
    if (!closed.success && whole && !resting.isEmpty())
        closed.error += bare;
    return closed;
}

// ── Trigger orders: exits that wait at IBKR until they are cancelled ────────

GttPlaceResponse IBKRBroker::gtt_place(const BrokerCredentials& creds, const GttOrder& order) {
    if (order.triggers.isEmpty() || order.triggers.size() > 2)
        return {false, {}, ibk_tr("A trigger order needs one or two prices.")};
    const GttTrigger& first = order.triggers.first();
    const GttTrigger& last = order.triggers.last();
    const bool pair = order.triggers.size() == 2;
    if (pair &&
        (first.side != last.side || first.quantity != last.quantity || first.trigger_price == last.trigger_price))
        return {false, {}, ibk_tr("The stop and the target must be two exits for the same quantity.")};
    const auto contract = ibk_meant(creds, order.symbol, order.exchange, {});
    if (!contract.data)
        return {false, {}, contract.error};
    UnifiedOrder meant;
    meant.symbol = order.symbol;
    meant.quantity = first.quantity;
    if (const QString refusal = ibk_refusal(meant, *contract.data); !refusal.isEmpty())
        return {false, {}, refusal};
    double price = pair ? (first.trigger_price + last.trigger_price) / 2.0 : order.last_price;
    if (price <= 0)
        price = ibkr_snapshot_num(ibk_lines(creds, {*contract.data})
                                      .data.value_or(QHash<qint64, QJsonObject>())
                                      .value(contract.data->conid)
                                      .value("31"));
    if (price <= 0)
        return {false, {}, ibk_tr("There is no price to tell which side of it the trigger is on.")};
    const auto closable = ibk_closable(creds, contract.data->conid, first.side, first.quantity);
    if (!closable.data)
        return {false, {}, closable.error};
    if (*closable.data < first.quantity)
        return {false, {}, ibk_tr("There is no position in %1 of this size for the order to close.").arg(order.symbol)};

    const QString id = kIbkTriggerRef + make_client_order_ref(30);
    QJsonArray tickets;
    for (const GttTrigger& trigger : order.triggers) {
        const IbkrLeg leg = ibk_leg(trigger, trigger_is_stop(trigger, price));
        QJsonObject ticket = ibk_ticket(creds, contract.data->conid, trigger.side, trigger.quantity, leg.type,
                                        leg.price, leg.stop, "GTC");
        ticket["cOID"] = QStringLiteral("%1-%2").arg(id).arg(tickets.size() + 1);
        if (pair)
            ticket["isSingleGroup"] = true; // the first to fill cancels the other
        tickets.append(ticket);
    }
    const IbkrSent sent = ibk_place_orders(creds, tickets, id);
    if (sent.ids.isEmpty())
        return {false, {}, sent.error};
    if (sent.ids.size() == tickets.size())
        return {true, id, {}};
    for (const QString& half : sent.ids)
        ibk_cancel(creds, half);
    return {
        false,
        {},
        ibk_tr("IBKR has taken only one of the two orders, and it was cancelled again. %1").arg(sent.error).trimmed()};
}

ApiResponse<GttOrder> IBKRBroker::gtt_get(const BrokerCredentials& creds, const QString& gtt_id) {
    const auto all = gtt_list(creds);
    if (!all.data)
        return {false, std::nullopt, all.error};
    for (const GttOrder& order : *all.data) {
        if (order.gtt_id == gtt_id)
            return {true, order};
    }
    return {false, std::nullopt, ibk_tr("IBKR does not list this trigger order any more.")};
}

ApiResponse<QVector<GttOrder>> IBKRBroker::gtt_list(const BrokerCredentials& creds) {
    const auto book = ibk_book(creds);
    if (!book.data)
        return {false, std::nullopt, book.error};
    const auto orders = ibk_trigger_orders(*book.data);
    QVector<GttOrder> list;
    for (auto it = orders.cbegin(); it != orders.cend(); ++it) {
        list.append(ibk_trigger_order(it.key(), it.value()));
        if (list.last().status != QLatin1String("triggered"))
            continue;
        for (const IbkrOrder& leg : it.value()) { // IBKR cancels the other one itself; this is to be sure
            if (!order_is_done(leg.info.status) && leg.info.filled_qty <= 0)
                ibk_cancel(creds, leg.info.order_id);
        }
    }
    return {true, list};
}

ApiResponse<GttOrder> IBKRBroker::gtt_modify(const BrokerCredentials& creds, const QString& gtt_id,
                                             const GttOrder& updated) {
    const auto book = ibk_book(creds);
    if (!book.data)
        return {false, std::nullopt, book.error};
    QVector<IbkrOrder> legs = ibk_trigger_orders(*book.data).value(gtt_id);
    legs.removeIf([](const IbkrOrder& leg) { return order_is_done(leg.info.status); });
    if (legs.isEmpty())
        return {false, std::nullopt, ibk_tr("IBKR does not list this trigger order any more.")};
    if (legs.size() != updated.triggers.size())
        return {false, std::nullopt,
                ibk_tr("A trigger order keeps its number of prices: cancel it and place a new one.")};
    std::sort(legs.begin(), legs.end(), // the stop first
              [](const IbkrOrder& a, const IbkrOrder& b) { return a.info.stop_price > 0 && b.info.stop_price <= 0; });
    QVector<GttTrigger> wanted = updated.triggers;
    if (wanted.size() == 2) {
        const double middle = (wanted.first().trigger_price + wanted.last().trigger_price) / 2.0;
        if (!trigger_is_stop(wanted.first(), middle))
            wanted.swapItemsAt(0, 1);
    }
    for (qsizetype i = 0; i < legs.size(); ++i) {
        const IbkrLeg leg = ibk_leg(wanted.at(i), legs.at(i).info.stop_price > 0);
        const IbkrSent sent =
            ibk_change(creds, legs.at(i).info.order_id, leg.type, wanted.at(i).quantity, leg.price, leg.stop);
        if (sent.ids.isEmpty())
            return {false, std::nullopt,
                    i == 0 ? sent.error : ibk_tr("The stop was changed, the target was not: %1").arg(sent.error)};
    }
    GttOrder now = updated;
    now.gtt_id = gtt_id;
    now.status = QStringLiteral("active");
    return {true, now};
}

ApiResponse<QJsonObject> IBKRBroker::gtt_cancel(const BrokerCredentials& creds, const QString& gtt_id) {
    const auto book = ibk_book(creds);
    if (!book.data)
        return {false, std::nullopt, book.error};
    const QVector<IbkrOrder> legs = ibk_trigger_orders(*book.data).value(gtt_id);
    if (legs.isEmpty())
        return {false, std::nullopt, ibk_tr("IBKR does not list this trigger order any more.")};
    QStringList refused;
    for (const IbkrOrder& leg : legs) {
        if (order_is_done(leg.info.status))
            continue;
        const QString error = ibk_cancel(creds, leg.info.order_id); // the first may take the second with it
        if (!error.isEmpty() && !ibk_state_word(creds, leg.info.order_id).contains(QLatin1String("cancel")))
            refused.append(error);
    }
    if (!refused.isEmpty())
        return {false, std::nullopt, refused.join(QLatin1Char(' '))};
    return {true, QJsonObject{{"gtt_id", gtt_id}}};
}

// ── Market data ─────────────────────────────────────────────────────────────

ApiResponse<QVector<BrokerQuote>> IBKRBroker::get_quotes(const BrokerCredentials& creds,
                                                         const QVector<QString>& symbols) {
    if (symbols.isEmpty())
        return {true, QVector<BrokerQuote>()};
    const auto found = ibk_find(creds, QStringList(symbols.begin(), symbols.end()));
    QMap<qint64, IbkrContract> contracts;
    QString why;
    for (const QString& symbol : symbols) {
        const auto contract = found.value(symbol);
        if (contract.data)
            contracts.insert(contract.data->conid, *contract.data);
        else if (why.isEmpty())
            why = contract.error;
    }
    if (contracts.isEmpty())
        return {false, std::nullopt, why};
    const auto lines = ibk_lines(creds, contracts.values());
    if (!lines.data)
        return {false, std::nullopt, lines.error};
    const auto& line_of = *lines.data;
    QVector<BrokerQuote> quotes;
    for (const QString& symbol : symbols) {
        const auto contract = found.value(symbol);
        if (!contract.data)
            continue;
        const QJsonObject line = line_of.value(contract.data->conid);
        BrokerQuote quote = ibk_quote(line, *contract.data);
        quote.symbol = symbol;
        if (quote.ltp > 0)
            quotes.append(quote);
        else
            why = ibk_no_price(line, symbol);
    }
    if (quotes.isEmpty())
        return {false, std::nullopt, why};
    return {true, quotes};
}

ApiResponse<MarketDepth> IBKRBroker::get_market_depth(const BrokerCredentials& creds, const QString& symbol,
                                                      const QString& exchange) {
    const auto contract = ibk_meant(creds, symbol, exchange, {});
    if (!contract.data)
        return {false, std::nullopt, contract.error};
    const auto lines = ibk_lines(creds, {*contract.data});
    if (!lines.data)
        return {false, std::nullopt, lines.error};
    const QJsonObject line = lines.data->value(contract.data->conid);
    const BrokerQuote quote = ibk_quote(line, *contract.data);
    if (quote.bid <= 0 && quote.ask <= 0 && quote.ltp <= 0)
        return {false, std::nullopt, ibk_no_price(line, contract.data->symbol)};
    MarketDepth depth;
    depth.symbol = contract.data->symbol;
    depth.exchange = exchange;
    depth.ltp = quote.ltp;
    depth.volume = quote.volume;
    depth.oi = double(quote.oi);
    depth.top_of_book_only = true; // no more than the best bid and ask are to be had here
    if (quote.bid > 0)
        depth.bids.append(DepthLevel{quote.bid, int(quote.bid_size), 0});
    if (quote.ask > 0)
        depth.asks.append(DepthLevel{quote.ask, int(quote.ask_size), 0});
    return {true, depth};
}

ApiResponse<QVector<BrokerCandle>> IBKRBroker::get_history(const BrokerCredentials& creds, const QString& symbol,
                                                           const QString& resolution, const QString& from_date,
                                                           const QString& to_date) {
    // How much of each bar one answer may hold: 1000 bars at most.
    struct Step {
        QString bar{};
        QString period{};
        int days = 0;
    };
    static const QHash<int, Step> kSteps{
        {1, {"1min", "1d", 1}},     {2, {"2min", "1d", 1}},          {3, {"3min", "6d", 6}},
        {5, {"5min", "6d", 6}},     {10, {"10min", "1w", 7}},        {15, {"15min", "1w", 7}},
        {30, {"30min", "1m", 30}},  {60, {"1h", "1m", 30}},          {120, {"2h", "3m", 91}},
        {180, {"3h", "3m", 91}},    {240, {"4h", "6m", 182}},        {480, {"8h", "1y", 365}},
        {1440, {"1d", "3y", 1095}}, {kBarWeek, {"1w", "15y", 5478}}, {kBarMonth, {"1m", "15y", 5478}}};
    constexpr int kMostPages = 100;
    constexpr qsizetype kPagesAMinute = 45; // IBKR takes 50
    const int minutes = bar_minutes(resolution);
    const auto step = kSteps.constFind(minutes);
    if (step == kSteps.cend())
        return {false, std::nullopt, ibk_tr("IBKR has no bars of this size.")};
    const auto contract = ibk_meant(creds, symbol, {}, {});
    if (!contract.data)
        return {false, std::nullopt, contract.error};

    // The days are those of the exchange.
    const auto* venue = ibk_mk::venue_by_code(contract.data->exchange.section(QLatin1Char('_'), 0, 0));
    const QTimeZone zone = venue ? ibk_mk::venue_timezone(*venue) : QTimeZone("America/New_York");
    const QDateTime now = QDateTime::currentDateTimeUtc();
    const QDate last = QDate::fromString(to_date.left(10), Qt::ISODate);
    QDateTime end = last.isValid() ? QDateTime(last.addDays(1), QTime(0, 0), zone).toUTC() : now;
    const int64_t until = end.toMSecsSinceEpoch();
    const QDate first = QDate::fromString(from_date.left(10), Qt::ISODate);
    const QDateTime from =
        first.isValid() ? QDateTime(first, QTime(0, 0), zone).toUTC() : std::min(end, now).addDays(-step->days);
    end = std::min(end, now);
    if (from.daysTo(end) / step->days > kMostPages)
        return {
            false, std::nullopt,
            ibk_tr("IBKR gives out bars of this size only a little at a time. Choose a shorter time or longer bars.")};

    IbkrGateway& gateway = ibk_gateway(creds);
    QMap<int64_t, BrokerCandle> bars; // by their start
    for (int page = 0; page < kMostPages; ++page) {
        for (bool allowed = false; !allowed;) {
            {
                QMutexLocker turn(&gateway.turn);
                gateway.bars.removeIf([](const QDeadlineTimer& question) { return question.hasExpired(); });
                allowed = gateway.bars.size() < kPagesAMinute;
                if (allowed)
                    gateway.bars.append(QDeadlineTimer(60'000));
            }
            if (!allowed)
                QThread::msleep(500);
        }
        QString path =
            QStringLiteral("/iserver/marketdata/history?conid=%1&period=%2&bar=%3&outsideRth=false&source=Last")
                .arg(contract.data->conid)
                .arg(step->period, step->bar);
        if (now.msecsTo(end) < -60'000) // without a time it is up to now
            path += "&direction=-1&startTime=" + end.toString(QStringLiteral("yyyyMMdd-HH:mm:ss"));
        const auto answer = ibk_ask(creds, "GET", path);
        const QJsonObject data = answer.json.object();
        if (!answer.error.isEmpty()) {
            // Before the first trade of a share there is nothing, which IBKR calls an error.
            if (page > 0 && answer.status == 500)
                break;
            return {false, std::nullopt, answer.error};
        }
        const double seconds = ibk_number(data, "barLength");
        if (minutes <= 1440 && seconds > 0 && seconds != minutes * 60.0)
            return {false, std::nullopt, ibk_tr("IBKR has answered with bars of another size.")};
        const double lot = std::max(1.0, ibk_number(data, "volumeFactor"));
        const int64_t oldest = bars.isEmpty() ? INT64_MAX : bars.firstKey();
        for (const QJsonValue& value : data.value("data").toArray()) {
            const QJsonObject row = value.toObject();
            const int64_t start = int64_t(ibk_number(row, "t"));
            if (start > 0 && start < oldest)
                bars.insert(start, {start, ibk_number(row, "o"), ibk_number(row, "h"), ibk_number(row, "l"),
                                    ibk_number(row, "c"), ibk_number(row, "v") * lot});
        }
        if (bars.isEmpty() || bars.firstKey() >= oldest || bars.firstKey() <= from.toMSecsSinceEpoch())
            break;
        end = QDateTime::fromMSecsSinceEpoch(bars.firstKey() - 1'000, QTimeZone::UTC);
    }
    QVector<BrokerCandle> candles;
    for (const BrokerCandle& bar : std::as_const(bars)) {
        if (bar.timestamp >= from.toMSecsSinceEpoch() && bar.timestamp < until)
            candles.append(bar);
    }
    return {true, candles};
}

} // namespace fincept::trading
