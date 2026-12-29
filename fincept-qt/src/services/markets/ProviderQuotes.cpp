#include "services/markets/ProviderQuotes.h"

#include "core/market/MarketSessions.h"

#include <QDate>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QLatin1String>
#include <QMap>
#include <QRegularExpression>
#include <QTimeZone>
#include <QUrl>
#include <QUrlQuery>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <utility>

namespace fincept::services::provider_quotes {

namespace {

namespace mk = core::market;

/// A US ticker, with its share class when it has one. Not a preferred share, a warrant or a unit
/// ("BAC-PL", "XYZ-WT"): every provider spells those in its own way.
const QRegularExpression& pvq_us_ticker() {
    static const QRegularExpression rx(QStringLiteral("^([A-Z]{1,5})(?:-([A-C]))?$"));
    return rx;
}

/// Coins whose ticker means the same thing everywhere.
bool pvq_known_coin(const QString& coin) {
    static const char* const kCoins[] = {"BTC", "ETH", "SOL", "XRP",  "ADA",  "DOGE",
                                         "LTC", "BCH", "DOT", "LINK", "AVAX", "BNB"};
    return std::any_of(std::begin(kCoins), std::end(kCoins),
                       [&coin](const char* c) { return coin == QLatin1String(c); });
}

/// A number, also one written as a string; NaN when there is none.
double pvq_num(const QJsonValue& v) {
    if (v.isDouble())
        return v.toDouble();
    bool ok = false;
    const double d = v.toString().toDouble(&ok);
    return ok && std::isfinite(d) ? d : kMarketDataAbsent;
}
double pvq_positive(const QJsonValue& v) {
    const double d = pvq_num(v);
    return d > 0 ? d : kMarketDataAbsent;
}
/// For QuoteData's older fields, where 0 means "not known".
double pvq_or_zero(const QJsonValue& v) {
    const double d = pvq_num(v);
    return d > 0 ? d : 0;
}

/// "2026-12-28T20:59:59.123456789+00:00" in epoch seconds; 0 when it is not a time.
qint64 pvq_iso_time(const QJsonValue& v) {
    static const QRegularExpression fraction(QStringLiteral("\\.\\d+"));
    const QDateTime t = QDateTime::fromString(v.toString().remove(fraction), Qt::ISODate);
    return t.isValid() ? t.toSecsSinceEpoch() : 0;
}

struct PvqBody {
    Outcome outcome = Outcome::Failed; ///< Found: `json` is there to be read
    QJsonDocument json;
    QString problem;
};

Outcome pvq_outcome(int status) {
    switch (status) {
        case 401:
            return Outcome::KeyRefused;
        case 402:
        case 403:
            return Outcome::NotInPlan;
        case 404:
            return Outcome::Nothing;
        case 429:
            return Outcome::Busy;
        default:
            return status >= 200 && status < 300 ? Outcome::Found : Outcome::Failed;
    }
}

PvqBody pvq_open(MarketSource source, const Answer& answer) {
    PvqBody b;
    b.problem = answer.error;
    b.outcome = pvq_outcome(answer.status);
    if (b.outcome != Outcome::Found) {
        // A wrong token can also come as "forbidden".
        if (b.outcome == Outcome::NotInPlan &&
            answer.error.contains(QLatin1String("invalid token"), Qt::CaseInsensitive))
            b.outcome = Outcome::KeyRefused;
        return b;
    }
    QJsonParseError e;
    b.json = QJsonDocument::fromJson(answer.body, &e);
    if (e.error != QJsonParseError::NoError) {
        b.outcome = Outcome::Failed;
        b.problem = e.errorString();
        return b;
    }
    // Twelve Data also answers "200 OK" with an error in the body.
    const QJsonObject o = b.json.object();
    if (source == MarketSource::TwelveData && o.value(QLatin1String("status")).toString() == QLatin1String("error")) {
        b.outcome = pvq_outcome(o.value(QLatin1String("code")).toInt());
        if (b.outcome == Outcome::Found)
            b.outcome = Outcome::Failed;
        b.problem = o.value(QLatin1String("message")).toString();
    }
    return b;
}

QString pvq_url(const QString& address, const QList<QPair<QString, QString>>& query = {}) {
    QUrl url(address);
    QUrlQuery q;
    q.setQueryItems(query);
    if (!query.isEmpty())
        url.setQuery(q);
    return url.toString(QUrl::FullyEncoded);
}

bool pvq_is_share(const QString& yahoo_symbol) {
    return pvq_us_ticker().match(yahoo_symbol).hasMatch();
}

// ── Price histories ──────────────────────────────────────────────────────────

bool pvq_within_a_day(const QString& interval) {
    return interval.endsWith(QLatin1Char('m')) || interval.endsWith(QLatin1Char('h'));
}

QString pvq_twelve_interval(const QString& interval) {
    static const QMap<QString, QString> map{
        {QStringLiteral("1m"), QStringLiteral("1min")},   {QStringLiteral("5m"), QStringLiteral("5min")},
        {QStringLiteral("15m"), QStringLiteral("15min")}, {QStringLiteral("30m"), QStringLiteral("30min")},
        {QStringLiteral("60m"), QStringLiteral("1h")},    {QStringLiteral("1h"), QStringLiteral("1h")},
        {QStringLiteral("1d"), QStringLiteral("1day")},   {QStringLiteral("1wk"), QStringLiteral("1week")},
        {QStringLiteral("1mo"), QStringLiteral("1month")}};
    return map.value(interval);
}

/// First day of `period`; invalid for "max", and `ok` false for a period this does not know.
QDate pvq_first_day(const BarsQuery& query, const QDateTime& now, bool* ok) {
    *ok = true;
    const mk::Venue* venue = mk::venue_for_symbol(query.symbol);
    const QDate today = venue ? mk::trading_date(*venue, now) : now.toUTC().date();
    const QString& p = query.period;
    if (p == QLatin1String("max"))
        return {};
    if (p == QLatin1String("ytd"))
        return QDate(today.year(), 1, 1);
    static const QRegularExpression rx(QStringLiteral("^(\\d+)(d|wk|mo|y)$"));
    const QRegularExpressionMatch m = rx.match(p);
    const int n = m.captured(1).toInt();
    if (!m.hasMatch() || n < 1) {
        *ok = false;
        return {};
    }
    const QString unit = m.captured(2);
    if (unit == QLatin1String("y"))
        return today.addYears(-n);
    if (unit == QLatin1String("mo"))
        return today.addMonths(-n);
    if (unit == QLatin1String("wk"))
        return today.addDays(-7LL * n);
    // Days are sessions: "1d" is the latest one that has begun.
    QDate day = today;
    int left = n;
    for (int guard = 0; venue && guard < 40; ++guard, day = day.addDays(-1)) {
        const QDateTime open = mk::session_open_utc(*venue, day);
        if (open.isValid() && open <= now && --left == 0)
            break;
    }
    return venue ? day : today.addDays(1 - n);
}

/// Midnight in New York, as Yahoo stamps the days of US shares; UTC for pairs and coins.
qint64 pvq_day_stamp(const QDate& day, bool share) {
    static const QTimeZone new_york("America/New_York");
    return day.startOfDay(share ? new_york : QTimeZone(QTimeZone::UTC)).toSecsSinceEpoch();
}

void pvq_set_price_close(HistoryPoint& bar, double traded) {
    const bool same = !(traded > 0) || std::abs(traded - bar.close) <= 1e-9 * traded;
    bar.price_close = same ? 0 : traded;
}

/// Days into weeks (from Monday) or months.
QVector<HistoryPoint> pvq_gathered(const QMap<QDate, HistoryPoint>& days, const QString& interval) {
    QMap<QDate, HistoryPoint> out;
    for (auto it = days.cbegin(); it != days.cend(); ++it) {
        QDate key = it.key();
        if (interval == QLatin1String("1wk"))
            key = key.addDays(1 - key.dayOfWeek());
        else if (interval == QLatin1String("1mo"))
            key = QDate(key.year(), key.month(), 1);
        const HistoryPoint& d = it.value();
        auto bar = out.find(key);
        if (bar == out.end()) {
            HistoryPoint first = d;
            first.timestamp = pvq_day_stamp(key, true);
            out.insert(key, first);
            continue;
        }
        bar->high = std::max(bar->high, d.high);
        bar->low = std::min(bar->low, d.low);
        bar->close = d.close;
        bar->price_close = d.price_close;
        bar->volume += d.volume;
    }
    return QVector<HistoryPoint>(out.cbegin(), out.cend());
}

BarsReply pvq_read_tiingo_bars(const Answer& answer, const BarsQuery& query) {
    BarsReply r;
    const PvqBody b = pvq_open(MarketSource::Tiingo, answer);
    r.outcome = b.outcome;
    r.problem = b.problem;
    if (b.outcome != Outcome::Found)
        return r;
    QMap<QDate, HistoryPoint> days;
    QMap<QDate, double> traded; // as printed on the day
    QMap<QDate, double> split;
    for (const QJsonValue& v : b.json.array()) {
        const QJsonObject o = v.toObject();
        const QDate day = QDate::fromString(o.value(QLatin1String("date")).toString().left(10), Qt::ISODate);
        HistoryPoint p;
        p.close = pvq_num(o.value(QLatin1String("adjClose")));
        const double close = pvq_num(o.value(QLatin1String("close")));
        if (!day.isValid() || !(p.close > 0) || !(close > 0))
            continue;
        p.timestamp = pvq_day_stamp(day, true);
        p.open = pvq_or_zero(o.value(QLatin1String("adjOpen")));
        p.high = pvq_or_zero(o.value(QLatin1String("adjHigh")));
        p.low = pvq_or_zero(o.value(QLatin1String("adjLow")));
        p.volume = static_cast<qint64>(pvq_or_zero(o.value(QLatin1String("adjVolume"))));
        days.insert(day, p);
        traded.insert(day, close);
        const double factor = pvq_num(o.value(QLatin1String("splitFactor")));
        split.insert(day, factor > 0 ? factor : 1.0);
    }
    // A split counts from its own day on: every close before it is divided by it.
    double later = 1.0;
    for (auto it = days.end(); it != days.begin();) {
        --it;
        pvq_set_price_close(it.value(), traded.value(it.key()) / later);
        later *= split.value(it.key());
    }
    r.bars = pvq_gathered(days, query.interval);
    if (r.bars.isEmpty())
        r.outcome = Outcome::Nothing;
    return r;
}

BarsReply pvq_read_twelve_bars(const QVector<Answer>& answers, const Listing& listing, const BarsQuery& query,
                               const QDateTime& now) {
    BarsReply r;
    const bool share = pvq_is_share(query.symbol);
    const bool within_a_day = pvq_within_a_day(query.interval);
    if (answers.size() != (within_a_day ? 1 : 2))
        return r;
    QMap<qint64, HistoryPoint> series[2]; // adjusted, as traded
    for (qsizetype i = 0; i < answers.size(); ++i) {
        const PvqBody b = pvq_open(MarketSource::TwelveData, answers[i]);
        r.outcome = b.outcome;
        r.problem = b.problem;
        if (b.outcome != Outcome::Found)
            return r; // one without the other would not say which prices these are
        const QJsonObject root = b.json.object();
        const QJsonObject meta = root.value(QLatin1String("meta")).toObject();
        const QString currency = meta.value(QLatin1String("currency")).toString();
        if (share && currency != listing.currency) {
            r.outcome = Outcome::Nothing; // another listing of the same ticker
            return r;
        }
        const QByteArray zone_id = meta.value(QLatin1String("exchange_timezone")).toString().toUtf8();
        const QTimeZone zone = zone_id.isEmpty() ? QTimeZone(QTimeZone::UTC) : QTimeZone(zone_id);
        for (const QJsonValue& v : root.value(QLatin1String("values")).toArray()) {
            const QJsonObject o = v.toObject();
            const QString at = o.value(QLatin1String("datetime")).toString();
            HistoryPoint p;
            p.close = pvq_num(o.value(QLatin1String("close")));
            if (!(p.close > 0))
                continue;
            if (within_a_day) {
                QDateTime t = QDateTime::fromString(at, QStringLiteral("yyyy-MM-dd HH:mm:ss"));
                t.setTimeZone(zone.isValid() ? zone : QTimeZone(QTimeZone::UTC));
                p.timestamp = t.isValid() ? t.toSecsSinceEpoch() : 0;
            } else {
                const QDate day = QDate::fromString(at.left(10), Qt::ISODate);
                p.timestamp = day.isValid() ? pvq_day_stamp(day, share) : 0;
            }
            if (p.timestamp <= 0)
                continue;
            p.open = pvq_or_zero(o.value(QLatin1String("open")));
            p.high = pvq_or_zero(o.value(QLatin1String("high")));
            p.low = pvq_or_zero(o.value(QLatin1String("low")));
            p.volume = static_cast<qint64>(pvq_or_zero(o.value(QLatin1String("volume"))));
            series[i].insert(p.timestamp, p);
        }
    }
    bool ok = false;
    const QDate first = pvq_first_day(query, now, &ok);
    const qint64 from = first.isValid() ? pvq_day_stamp(first, share) : 0;
    for (auto it = series[0].begin(); it != series[0].end(); ++it) {
        if (it.key() < from)
            continue;
        if (!within_a_day) {
            const auto traded = series[1].constFind(it.key());
            if (traded == series[1].cend())
                continue; // not known what it traded at
            pvq_set_price_close(it.value(), traded->close);
        }
        r.bars.append(it.value());
    }
    if (r.bars.isEmpty())
        r.outcome = Outcome::Nothing;
    return r;
}

} // namespace

Listing listing(MarketSource source, const QString& yahoo_symbol) {
    const QString dollar = QStringLiteral("USD");
    if (const QRegularExpressionMatch m = pvq_us_ticker().match(yahoo_symbol); m.hasMatch()) {
        const QString ticker = m.captured(1), share_class = m.captured(2);
        if (source == MarketSource::Broker)
            return {};
        const QChar joint = source == MarketSource::Tiingo ? QLatin1Char('-') : QLatin1Char('.');
        return {share_class.isEmpty() ? ticker : ticker + joint + share_class, dollar};
    }
    if (source != MarketSource::TwelveData)
        return {};
    static const QRegularExpression pair(QStringLiteral("^([A-Z]{3})?([A-Z]{3})=X$"));
    if (const QRegularExpressionMatch m = pair.match(yahoo_symbol); m.hasMatch()) {
        const QString base = m.captured(1).isEmpty() ? dollar : m.captured(1); // "JPY=X" is yen per dollar
        return {base + QLatin1Char('/') + m.captured(2), m.captured(2)};
    }
    static const QRegularExpression coin(QStringLiteral("^([A-Z]{2,5})-(USD|EUR|GBP)$"));
    if (const QRegularExpressionMatch m = coin.match(yahoo_symbol); m.hasMatch() && pvq_known_coin(m.captured(1)))
        return {m.captured(1) + QLatin1Char('/') + m.captured(2), m.captured(2)};
    return {};
}

QPair<QByteArray, QByteArray> auth_header(MarketSource source, const QString& key) {
    const QByteArray k = key.trimmed().toUtf8();
    // Anything else in a header would be refused, or worse, split it.
    if (k.isEmpty() || !std::all_of(k.cbegin(), k.cend(), [](char c) { return c > ' ' && c <= '~'; }))
        return {};
    switch (source) {
        case MarketSource::Finnhub:
            return {"X-Finnhub-Token", k};
        case MarketSource::TwelveData:
            return {"Authorization", "apikey " + k};
        case MarketSource::Tiingo:
            return {"Authorization", "Token " + k};
        case MarketSource::Massive:
            return {"Authorization", "Bearer " + k};
        case MarketSource::Broker:
            break;
    }
    return {};
}

QString quote_url(MarketSource source, const Listing& l, bool last_close) {
    switch (source) {
        case MarketSource::Finnhub:
            return pvq_url(QStringLiteral("https://finnhub.io/api/v1/quote"), {{QStringLiteral("symbol"), l.symbol}});
        case MarketSource::TwelveData: {
            QList<QPair<QString, QString>> query{{QStringLiteral("symbol"), l.symbol}};
            if (!l.symbol.contains(QLatin1Char('/')))
                query.append({QStringLiteral("country"), QStringLiteral("US")});
            return pvq_url(QStringLiteral("https://api.twelvedata.com/quote"), query);
        }
        case MarketSource::Tiingo:
            return pvq_url(QStringLiteral("https://api.tiingo.com/iex/") + l.symbol);
        case MarketSource::Massive:
            return last_close ? pvq_url(QStringLiteral("https://api.massive.com/v2/aggs/ticker/%1/prev").arg(l.symbol))
                              : pvq_url(QStringLiteral("https://api.massive.com/v2/snapshot/locale/us/markets/stocks/"
                                                       "tickers/%1")
                                            .arg(l.symbol));
        case MarketSource::Broker:
            break;
    }
    return {};
}

QuoteReply read_quote(MarketSource source, const Answer& answer, const QString& yahoo_symbol, const Listing& l,
                      bool last_close) {
    QuoteReply r;
    const PvqBody b = pvq_open(source, answer);
    r.outcome = b.outcome;
    r.problem = b.problem;
    if (b.outcome != Outcome::Found)
        return r;
    const auto nothing = [&r]() {
        r.outcome = Outcome::Nothing;
        return r;
    };

    QuoteData& q = r.quote;
    q.symbol = yahoo_symbol;
    q.currency = l.currency;
    q.source = QLatin1String(market_source_info(source).name);
    QJsonObject o = b.json.object();
    switch (source) {
        case MarketSource::Finnhub:
            // A symbol it does not know is answered with zeros.
            q.price = pvq_or_zero(o.value(QLatin1String("c")));
            q.open = pvq_positive(o.value(QLatin1String("o")));
            q.high = pvq_or_zero(o.value(QLatin1String("h")));
            q.low = pvq_or_zero(o.value(QLatin1String("l")));
            q.previous_close = pvq_positive(o.value(QLatin1String("pc")));
            q.market_time = static_cast<qint64>(pvq_or_zero(o.value(QLatin1String("t"))));
            q.exchange_delay_min = 0;
            break;
        case MarketSource::TwelveData: {
            if (pvq_is_share(yahoo_symbol) && o.value(QLatin1String("currency")).toString() != l.currency)
                return nothing(); // another listing of the same ticker
            q.name = o.value(QLatin1String("name")).toString();
            q.exchange_name = o.value(QLatin1String("exchange")).toString();
            q.price = pvq_or_zero(o.value(QLatin1String("close")));
            q.open = pvq_positive(o.value(QLatin1String("open")));
            q.high = pvq_or_zero(o.value(QLatin1String("high")));
            q.low = pvq_or_zero(o.value(QLatin1String("low")));
            q.previous_close = pvq_positive(o.value(QLatin1String("previous_close")));
            q.market_time = static_cast<qint64>(pvq_or_zero(o.value(QLatin1String("last_quote_at"))));
            const QJsonObject year = o.value(QLatin1String("fifty_two_week")).toObject();
            q.fifty_two_week_high = pvq_positive(year.value(QLatin1String("high")));
            q.fifty_two_week_low = pvq_positive(year.value(QLatin1String("low")));
            q.exchange_delay_min = 0;
            break;
        }
        case MarketSource::Tiingo:
            if (b.json.isArray())
                o = b.json.array().at(0).toObject(); // [] for a ticker it does not know
            q.price = pvq_or_zero(o.value(QLatin1String("tngoLast")));
            if (!(q.price > 0))
                q.price = pvq_or_zero(o.value(QLatin1String("last")));
            q.open = pvq_positive(o.value(QLatin1String("open")));
            q.high = pvq_or_zero(o.value(QLatin1String("high")));
            q.low = pvq_or_zero(o.value(QLatin1String("low")));
            q.previous_close = pvq_positive(o.value(QLatin1String("prevClose")));
            q.market_time = pvq_iso_time(o.value(QLatin1String("lastSaleTimestamp")));
            if (q.market_time <= 0)
                q.market_time = pvq_iso_time(o.value(QLatin1String("timestamp")));
            q.exchange_delay_min = 0;
            break; // its volume is one exchange's
        case MarketSource::Massive: {
            if (last_close) {
                const QJsonObject bar = o.value(QLatin1String("results")).toArray().at(0).toObject();
                q.price = pvq_or_zero(bar.value(QLatin1String("c")));
                q.open = pvq_positive(bar.value(QLatin1String("o")));
                q.high = pvq_or_zero(bar.value(QLatin1String("h")));
                q.low = pvq_or_zero(bar.value(QLatin1String("l")));
                q.volume = pvq_or_zero(bar.value(QLatin1String("v")));
                const mk::Venue* venue = mk::venue_for_symbol(yahoo_symbol);
                const qint64 ms = static_cast<qint64>(pvq_or_zero(bar.value(QLatin1String("t"))));
                if (!venue || ms <= 0)
                    return nothing(); // the close of an unknown day
                const QDate day = mk::trading_date(*venue, QDateTime::fromMSecsSinceEpoch(ms, QTimeZone::UTC));
                const QDateTime close = mk::session_close_utc(*venue, day);
                q.market_time = close.isValid() ? close.toSecsSinceEpoch() : ms / 1000;
                r.end_of_day = true;
                break;
            }
            const bool delayed = o.value(QLatin1String("status")).toString() == QLatin1String("DELAYED");
            o = o.value(QLatin1String("ticker")).toObject();
            const QJsonObject day = o.value(QLatin1String("day")).toObject();
            const QJsonObject trade = o.value(QLatin1String("lastTrade")).toObject();
            const QJsonObject minute = o.value(QLatin1String("min")).toObject();
            double ns = pvq_num(o.value(QLatin1String("updated")));
            if (q.price = pvq_or_zero(trade.value(QLatin1String("p"))); q.price > 0) {
                ns = pvq_num(trade.value(QLatin1String("t")));
            } else if (q.price = pvq_or_zero(minute.value(QLatin1String("c"))); q.price > 0) {
                ns = pvq_num(minute.value(QLatin1String("t"))) * 1e6; // milliseconds
            } else {
                q.price = pvq_or_zero(day.value(QLatin1String("c")));
            }
            q.market_time = ns > 0 ? static_cast<qint64>(ns / 1e9) : 0;
            q.open = pvq_positive(day.value(QLatin1String("o")));
            q.high = pvq_or_zero(day.value(QLatin1String("h")));
            q.low = pvq_or_zero(day.value(QLatin1String("l")));
            q.volume = pvq_or_zero(day.value(QLatin1String("v")));
            q.previous_close = pvq_positive(o.value(QLatin1String("prevDay")).toObject().value(QLatin1String("c")));
            q.exchange_delay_min = delayed ? 15 : -1; // the plan decides, and the answer does not say
            break;
        }
        case MarketSource::Broker:
            return nothing();
    }
    if (!(q.price > 0) || q.market_time <= 0)
        return nothing(); // a price of an unknown time could be any price
    return r;
}

QStringList bars_urls(MarketSource source, const Listing& l, const BarsQuery& query, const QDateTime& now) {
    bool known = false;
    const QDate first = pvq_first_day(query, now, &known);
    if (l.isEmpty() || !known)
        return {};
    if (source == MarketSource::Tiingo) {
        static const QStringList kIntervals{QStringLiteral("1d"), QStringLiteral("1wk"), QStringLiteral("1mo")};
        if (!kIntervals.contains(query.interval))
            return {};
        const QDate from = first.isValid() ? first : QDate(1970, 1, 1);
        return {pvq_url(QStringLiteral("https://api.tiingo.com/tiingo/daily/%1/prices").arg(l.symbol),
                        {{QStringLiteral("startDate"), from.toString(Qt::ISODate)}})};
    }
    if (source != MarketSource::TwelveData)
        return {};
    const QString interval = pvq_twelve_interval(query.interval);
    if (interval.isEmpty())
        return {};
    QStringList out;
    const QStringList adjustments = pvq_within_a_day(query.interval)
                                        ? QStringList{QStringLiteral("splits")}
                                        : QStringList{QStringLiteral("all"), QStringLiteral("splits")};
    for (const QString& adjust : adjustments) {
        QList<QPair<QString, QString>> q{{QStringLiteral("symbol"), l.symbol},
                                         {QStringLiteral("interval"), interval},
                                         {QStringLiteral("adjust"), adjust},
                                         {QStringLiteral("outputsize"), QStringLiteral("5000")}};
        if (first.isValid())
            q.append({QStringLiteral("start_date"), first.toString(Qt::ISODate)});
        if (!l.symbol.contains(QLatin1Char('/')))
            q.append({QStringLiteral("country"), QStringLiteral("US")});
        out << pvq_url(QStringLiteral("https://api.twelvedata.com/time_series"), q);
    }
    return out;
}

BarsReply read_bars(MarketSource source, const QVector<Answer>& answers, const Listing& l, const BarsQuery& query,
                    const QDateTime& now) {
    if (source == MarketSource::Tiingo && answers.size() == 1)
        return pvq_read_tiingo_bars(answers.first(), query);
    if (source == MarketSource::TwelveData)
        return pvq_read_twelve_bars(answers, l, query, now);
    return {};
}

} // namespace fincept::services::provider_quotes
