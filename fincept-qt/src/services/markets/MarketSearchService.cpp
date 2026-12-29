#include "services/markets/MarketSearchService.h"

#include "core/instrument/VenueSymbols.h"
#include "core/logging/Logger.h"
#include "core/market/MarketProfile.h"
#include "network/http/HttpClient.h"
#include "python/PythonRunner.h"
#include "services/markets/ExchangeListings.h"
#include "services/markets/HanSimplified.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QSet>
#include <QUrl>

#include <algorithm>
#include <memory>

namespace fincept::services {

namespace {

constexpr int kMinLimit = 1;
// GET /market/search validates `limit` as 1..50 and rejects anything larger
// (422), so a caller asking for more must get 50, not an error.
constexpr int kMaxLimit = 50;

/// Yahoo form of a listing, for responses from a backend that does not send `yf_symbol` yet. The
/// backend names the exchanges as TradingView does. Empty: there are no prices for that exchange, and
/// the bare code would be read as a US ticker.
QString yahoo_symbol_for_listing(const QString& symbol, const QString& exchange, const QString& type,
                                 const QString& country) {
    namespace ci = core::instrument;
    if (exchange.trimmed().isEmpty())
        return symbol.trimmed().toUpper();
    const QString kind = type.trimmed().toLower();
    const ci::AssetClass cls = kind == QLatin1String("stock")   ? ci::AssetClass::Equity
                               : kind == QLatin1String("etf")   ? ci::AssetClass::Etf
                               : kind == QLatin1String("index") ? ci::AssetClass::Index
                                                                : ci::AssetClass::Unknown;
    return ci::to_yahoo_tv(symbol, exchange, country, cls);
}

QList<MarketSearchService::Item> parse_items(const QJsonDocument& doc) {
    QJsonArray arr;
    if (doc.isArray()) {
        arr = doc.array();
    } else if (doc.isObject()) {
        const auto obj = doc.object();
        if (obj.contains("results"))
            arr = obj["results"].toArray();
        else if (obj.contains("data"))
            arr = obj["data"].toArray();
    }

    QList<MarketSearchService::Item> out;
    out.reserve(arr.size());
    for (const auto& v : arr) {
        const auto obj = v.toObject();
        const QString sym = obj["symbol"].toString();
        if (sym.isEmpty())
            continue;
        const QString exchange = obj["exchange"].toString();
        const QString country = obj["country"].toString();
        // The backend sends `yf_symbol` (null when the venue has no Yahoo mapping); an older
        // backend does not, so derive it from the exchange the row already carries.
        QString yf = obj["yf_symbol"].toString();
        if (yf.isEmpty())
            yf = yahoo_symbol_for_listing(sym, exchange, obj["type"].toString(), country);
        if (yf.isEmpty())
            continue; // nothing in the terminal could show a price for it
        // The backend calls both Korean markets KRX; the exchange's own list knows which one it is.
        if (yf.endsWith(QLatin1String(".KS")) && !ExchangeListings::instance().find(yf)) {
            const QString kosdaq = yf.chopped(3) + QLatin1String(".KQ");
            if (ExchangeListings::instance().find(kosdaq))
                yf = kosdaq;
        }
        out.push_back({sym, obj["name"].toString(), exchange, obj["type"].toString(), country, yf});
    }
    return out;
}

/// A hit known by its Yahoo symbol, with the exchange named as the backend does.
MarketSearchService::Item mss_item(const QString& symbol, const QString& name, const QString& type) {
    const core::instrument::YahooParts parts = core::instrument::from_yahoo(symbol);
    const core::instrument::VenueInfo* venue =
        parts.venue_from_suffix ? core::instrument::venue_info(parts.market) : nullptr;
    return {parts.code, name, venue ? venue->tv_codes.value(0) : QString(), type, parts.country, symbol};
}

/// Hits in the exchange lists of the user's country.
QList<MarketSearchService::Item> mss_listed_items(const QString& text, const QString& type, int limit) {
    QList<MarketSearchService::Item> out;
    for (const ListingHit& hit : ExchangeListings::instance().search(text, limit)) {
        const QString& kind = hit.listing.kind;
        const QString item_type = kind == QLatin1String("fund") || kind == QLatin1String("warrant") ? kind
                                  : kind == QLatin1String("receipt") ? QStringLiteral("dr")
                                                                     : QStringLiteral("stock");
        if (type.isEmpty() || type == item_type)
            out.push_back(mss_item(hit.listing.symbol, hit.name(), item_type));
    }
    return out;
}

/// `yfinance_data.py search`: {"results": [{symbol, name, type}]}.
QList<MarketSearchService::Item> mss_script_items(const QString& output) {
    QList<MarketSearchService::Item> out;
    const QJsonObject answer = QJsonDocument::fromJson(python::extract_json(output).toUtf8()).object();
    for (const QJsonValue& v : answer.value(QLatin1String("results")).toArray()) {
        const QJsonObject row = v.toObject();
        const QString symbol = row.value(QLatin1String("symbol")).toString();
        const QString type = row.value(QLatin1String("type")).toString().toLower();
        if (symbol.isEmpty() || type == QLatin1String("option"))
            continue;
        out.push_back(mss_item(symbol, row.value(QLatin1String("name")).toString(),
                               type == QLatin1String("equity") ? QStringLiteral("stock")
                               : type == QLatin1String("etf")  ? QStringLiteral("fund")
                                                               : type));
    }
    return out;
}

/// What the sources asked for one request have found so far.
struct MssAnswer {
    QList<MarketSearchService::Item> listed; // by the exchanges of the user's country
    QList<MarketSearchService::Item> script; // by the source of the Chinese prices
    QList<MarketSearchService::Item> backend;
    bool backend_leads = true; // the script knows codes and Chinese names better, the backend all others
    int open = 1;              // sources that have not answered
    qsizetype shown = 0;
    QString failure;

    QList<MarketSearchService::Item> merged() const {
        QList<MarketSearchService::Item> out = listed;
        QSet<QString> known;
        for (const auto& item : listed)
            known.insert(item.yf_symbol);
        for (const auto* more : {backend_leads ? &backend : &script, backend_leads ? &script : &backend}) {
            const qsizetype before = out.size();
            for (const auto& item : *more)
                if (!known.contains(item.yf_symbol))
                    out.push_back(item);
            for (qsizetype i = before; i < out.size(); ++i)
                known.insert(out.at(i).yf_symbol);
        }
        return out;
    }
};

void mss_deliver(MarketSearchService& service, const QString& request_id, const QString& query, MssAnswer& answer) {
    const QList<MarketSearchService::Item> all = answer.merged();
    if (all.isEmpty() && answer.open == 0 && !answer.failure.isEmpty()) {
        emit service.search_failed(request_id, query, answer.failure);
    } else if (all.size() > answer.shown || (all.isEmpty() && answer.open == 0)) {
        answer.shown = all.size();
        emit service.results_ready(request_id, query, all);
    }
}

} // namespace

MarketSearchService& MarketSearchService::instance() {
    static MarketSearchService s;
    return s;
}

MarketSearchService::MarketSearchService() = default;

void MarketSearchService::search(const QString& query, const QString& type, int limit, const QString& request_id) {
    const QString q = query.trimmed();
    if (q.isEmpty()) {
        emit results_ready(request_id, query, {});
        return;
    }
    const int clamped = std::clamp(limit, kMinLimit, kMaxLimit);

    // Percent-encode the query so symbols like "S&P" / "AT&T" / spaces don't
    // break the query string (the raw '&' would be read as a param separator).
    QString url = QString("/market/search?q=%1&limit=%2")
                      .arg(QString::fromUtf8(QUrl::toPercentEncoding(q)), QString::number(clamped));
    if (!type.isEmpty())
        url += "&type=" + QString::fromUtf8(QUrl::toPercentEncoding(type));

    QPointer<MarketSearchService> self = this;
    const auto answer = std::make_shared<MssAnswer>();
    answer->listed = mss_listed_items(q, type, clamped);
    const QString home = core::market::home_market().country;
    if (type.isEmpty() && (home == QLatin1String("CN") || home == QLatin1String("HK"))) {
        ++answer->open;
        answer->backend_leads =
            std::any_of(q.cbegin(), q.cend(), [](QChar c) { return c.script() == QChar::Script_Latin; });
        python::PythonRunner::instance().run(
            QStringLiteral("yfinance_data.py"),
            {QStringLiteral("search"), han_simplified(q), QString::number(std::min(clamped, 20))},
            [self, request_id, query, answer](const python::PythonResult& result) {
                if (!self)
                    return;
                --answer->open;
                if (result.success)
                    answer->script = mss_script_items(result.output);
                else
                    LOG_WARN("MarketSearch", "Chinese search failed: " + result.error.left(200));
                mss_deliver(*self, request_id, query, *answer);
            });
    }
    mss_deliver(*this, request_id, query, *answer);
    HttpClient::instance().get(
        url,
        [self, request_id, query, answer](Result<QJsonDocument> result) {
            if (!self)
                return;
            --answer->open;
            if (result.is_ok()) {
                answer->backend = parse_items(result.value());
            } else {
                answer->failure = QString::fromStdString(result.error());
                LOG_WARN("MarketSearch", "search failed: " + answer->failure);
            }
            mss_deliver(*self, request_id, query, *answer);
        },
        this);
}

} // namespace fincept::services
