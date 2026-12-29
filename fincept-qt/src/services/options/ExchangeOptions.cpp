#include "services/options/ExchangeOptions.h"

#include "core/market/MarketSessions.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStringList>
#include <QTimeZone>

#include <algorithm>
#include <cmath>

namespace fincept::services::options::exchange {

namespace {

double exo_num(const QJsonObject& o, const char* key) {
    const QJsonValue v = o.value(QLatin1String(key));
    return v.isDouble() ? v.toDouble() : market::kNoValue;
}

/// A size: 0 when the source has none.
double exo_size(const QJsonObject& o, const char* key) {
    const double v = exo_num(o, key);
    return v > 0 ? v : 0.0;
}

QString exo_text(const QJsonObject& o, const char* key) {
    return o.value(QLatin1String(key)).toString();
}

QDate exo_date(const QJsonObject& o, const char* key) {
    return QDate::fromString(exo_text(o, key).left(10), Qt::ISODate);
}

/// The object of a reply; status, message and country go into `list`. Empty when it is no "ok" reply.
template <class List>
QJsonObject exo_open(const QByteArray& json, List& list) {
    const QJsonDocument doc = QJsonDocument::fromJson(json);
    if (!doc.isObject()) {
        list.status = QStringLiteral("parse_error");
        return {};
    }
    const QJsonObject o = doc.object();
    list.country = exo_text(o, "country");
    if (!o.value(QLatin1String("ok")).toBool()) {
        list.status = o.value(QLatin1String("status")).toString(QStringLiteral("feed_unavailable"));
        list.message = exo_text(o, "message");
        return {};
    }
    return o;
}

/// Index options that end before the stock market closes: on the day's settlement auction (DAX) or
/// average (EURO STOXX 50), Frankfurt time.
struct ExoEarlyEnd {
    const char* symbol;
    int hour;
};
constexpr ExoEarlyEnd kExoEarlyEnds[] = {{"^GDAXI", 13}, {"^STOXX50E", 12}};

} // namespace

UnderlyingList parse_underlyings(const QByteArray& json) {
    UnderlyingList list;
    const QJsonObject o = exo_open(json, list);
    for (const QJsonValue& v : o.value(QLatin1String("rows")).toArray()) {
        const QJsonObject r = v.toObject();
        Underlying u;
        u.symbol = exo_text(r, "symbol");
        u.name = exo_text(r, "name");
        u.kind = exo_text(r, "kind");
        u.root = exo_text(r, "root");
        u.currency = exo_text(r, "currency");
        u.multiplier = exo_size(r, "multiplier");
        u.style = exo_text(r, "style");
        u.source = exo_text(r, "source");
        u.delay = exo_text(r, "delay");
        if (!u.symbol.isEmpty())
            list.rows.append(u);
    }
    return list;
}

FuturesList parse_futures(const QByteArray& json) {
    FuturesList list;
    const QJsonObject o = exo_open(json, list);
    list.source = exo_text(o, "source");
    list.fetched_at = QDateTime::fromString(exo_text(o, "fetched_at"), Qt::ISODate).toUTC();
    for (const QJsonValue& v : o.value(QLatin1String("rows")).toArray()) {
        const QJsonObject r = v.toObject();
        FutureRow f;
        f.root = exo_text(r, "root");
        f.name = exo_text(r, "name");
        f.contract = exo_text(r, "contract");
        f.expiry = exo_date(r, "expiry");
        f.last = exo_num(r, "last");
        f.settle = exo_num(r, "settle");
        f.change = exo_num(r, "change");
        f.volume = static_cast<qint64>(exo_size(r, "volume"));
        f.open_interest = static_cast<qint64>(exo_size(r, "open_interest"));
        f.currency = exo_text(r, "currency");
        f.multiplier = exo_size(r, "multiplier");
        f.as_of = exo_date(r, "as_of");
        f.delay = exo_text(r, "delay");
        if (!f.root.isEmpty() && (std::isfinite(f.settle) || std::isfinite(f.last)))
            list.rows.append(f);
    }
    return list;
}

QString default_underlying(const UnderlyingList& list) {
    for (const Underlying& u : list.rows)
        if (u.kind == QLatin1String("index"))
            return u.symbol;
    return list.rows.isEmpty() ? QString() : list.rows.first().symbol;
}

QVector<QPair<QString, QString>> futures_roots(const FuturesList& list) {
    QVector<QPair<QString, QString>> out;
    for (const FutureRow& r : list.rows) {
        const bool known = std::any_of(out.cbegin(), out.cend(), [&r](const auto& p) { return p.first == r.root; });
        if (!known)
            out.append({r.root, r.name});
    }
    return out;
}

market::FuturesCurve futures_curve(const FuturesList& list, const QString& root) {
    market::FuturesCurve c;
    c.source_label = list.source;
    c.fetched_at = list.fetched_at;
    for (const FutureRow& r : list.rows) {
        if (r.root.compare(root, Qt::CaseInsensitive) != 0)
            continue;
        c.root = list.country + QLatin1Char(':') + r.root;
        c.name = r.name;
        c.currency = r.currency;
        c.multiplier = r.multiplier;
        c.delay = r.delay;
        market::FuturesContract k;
        k.symbol = r.root + QLatin1Char(' ') + r.contract;
        k.month = QDate::fromString(r.contract.left(7) + QStringLiteral("-01"), Qt::ISODate);
        k.settled = std::isfinite(r.settle);
        k.last = k.settled ? r.settle : r.last;
        k.traded = r.last;
        k.change = r.change;
        k.volume = r.volume;
        k.open_interest = r.open_interest;
        k.date = r.as_of;
        k.expiry = r.expiry;
        if (k.month.isValid())
            c.contracts.append(k);
    }
    std::sort(c.contracts.begin(), c.contracts.end(),
              [](const market::FuturesContract& a, const market::FuturesContract& b) { return a.month < b.month; });
    if (c.contracts.isEmpty())
        c.status = QStringLiteral("feed_unavailable");
    return c;
}

bool is_served(const QString& country) {
    static const QStringList kServed =
        QStringLiteral("CN ID BR GB HK CA DE FR IT ES KR TR TW VN AU SG MY RU").split(QLatin1Char(' '));
    return kServed.contains(country);
}

QString listing_country(const QString& symbol, const QString& home) {
    const QString s = symbol.trimmed();
    const core::market::Venue* venue = s.isEmpty() ? nullptr : core::market::venue_for_symbol(s);
    if (!venue || venue->kind == core::market::VenueKind::Fx)
        return home;
    return is_served(venue->country) ? venue->country : QString();
}

void set_clock(market::FreeChain& chain) {
    const auto& venues = core::market::all_venues(); // a country's main one comes first
    const auto venue = std::find_if(venues.cbegin(), venues.cend(), [&chain](const core::market::Venue& v) {
        return v.kind == core::market::VenueKind::Equity && v.country == chain.country;
    });
    if (venue == venues.cend())
        return;
    chain.time_zone = core::market::venue_timezone(*venue);
    QTime end = QTime(0, 0).addSecs(60 * venue->close_min);
    for (const ExoEarlyEnd& e : kExoEarlyEnds)
        if (chain.symbol == QLatin1String(e.symbol))
            end = QTime(e.hour, 0);
    for (market::FreeExpiry& x : chain.expiries)
        x.last_trade = QDateTime(x.date, end, chain.time_zone).toUTC();
}

QString quote_clock(const market::FreeChain& chain) {
    if (!chain.quote_time.isValid() || !chain.time_zone.isValid())
        return {};
    QString city = QString::fromUtf8(chain.time_zone.id()).section(QLatin1Char('/'), -1);
    city.replace(QLatin1Char('_'), QLatin1Char(' '));
    return chain.quote_time.toTimeZone(chain.time_zone).toString(QStringLiteral("d MMM HH:mm")) + QLatin1Char(' ') +
           city;
}

} // namespace fincept::services::options::exchange
