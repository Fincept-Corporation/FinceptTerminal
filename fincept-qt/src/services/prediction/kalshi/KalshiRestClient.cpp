#include "services/prediction/kalshi/KalshiRestClient.h"

#include "core/config/Brand.h"
#include "core/logging/Logger.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QThreadPool>
#include <QUrl>
#include <QUrlQuery>

#include <algorithm>

namespace fincept::services::prediction::kalshi_ns {

namespace pr = fincept::services::prediction;

static const QString kProdBase = QStringLiteral("https://api.elections.kalshi.com/trade-api/v2");
static const QString kDemoBase = QStringLiteral("https://demo-api.kalshi.co/trade-api/v2");
static constexpr const char* kExchangeId = "kalshi";

// ── Fixed-point helpers ─────────────────────────────────────────────────────
//
// Kalshi expresses contract counts in fixed-point strings (_fp suffix)
// with 2 decimal places (1.00 == 1 contract). Convert to double at the
// boundary.

static double fp_to_double(const QJsonValue& v) {
    if (v.isString())
        return v.toString().toDouble();
    if (v.isDouble())
        return v.toDouble();
    return 0.0;
}

static double str_or_num(const QJsonValue& v) {
    if (v.isString()) {
        QString s = v.toString();
        // Historical endpoints prefix prices with "$" (e.g. "$0.05") — strip it.
        if (s.startsWith('$'))
            s = s.mid(1);
        return s.toDouble();
    }
    return v.toDouble();
}

/// Whether the taker of a public trade sold YES, which is buying NO. `taker_side` is announced to go.
static bool kalshi_taker_sold(const QJsonObject& trade) {
    const QString side = trade.value("taker_outcome_side").toString(trade.value("taker_side").toString());
    return side.compare(QLatin1String("no"), Qt::CaseInsensitive) == 0;
}

// ── Market mapping ──────────────────────────────────────────────────────────

static pr::PredictionMarket parse_market(const QJsonObject& obj) {
    pr::PredictionMarket m;
    m.key.exchange_id = QString::fromLatin1(kExchangeId);
    m.key.market_id = obj.value("ticker").toString();
    m.key.event_id = obj.value("event_ticker").toString();
    m.key.asset_ids = {m.key.market_id + QStringLiteral(":yes"), m.key.market_id + QStringLiteral(":no")};

    // Kalshi has title + yes_sub_title / no_sub_title. We use title as the
    // question and fall back to the combined sub-titles if title is missing.
    m.question = obj.value("title").toString();
    if (m.question.isEmpty())
        m.question = obj.value("yes_sub_title").toString();
    m.description = obj.value("rules_primary").toString();
    m.category = obj.value("event_ticker").toString(); // Kalshi has no real category field
    m.image_url = QString();
    m.end_date_iso = obj.value("close_time").toString();

    m.volume = fp_to_double(obj.value("volume_fp"));
    m.open_interest = fp_to_double(obj.value("open_interest_fp"));
    m.liquidity = str_or_num(obj.value("liquidity_dollars"));

    // Kalshi v2 market statuses: initialized/unopened, open/active, paused,
    // closed, determined, settled/finalized. Real API returns "active" (not
    // "open") for live markets and "finalized" for /historical/markets rows —
    // compare case-insensitively since casing has varied across API versions.
    const QString status = obj.value("status").toString().toLower();
    m.active = (status == QStringLiteral("open") || status == QStringLiteral("active"));
    static const QStringList kEnded = {QStringLiteral("closed"),    QStringLiteral("settled"),
                                       QStringLiteral("finalized"), QStringLiteral("determined"),
                                       QStringLiteral("disputed"),  QStringLiteral("amended")};
    m.closed = kEnded.contains(status);

    pr::Outcome yes;
    yes.name = QStringLiteral("Yes");
    yes.asset_id = m.key.asset_ids[0];
    yes.price = str_or_num(obj.value("yes_bid_dollars"));
    pr::Outcome no;
    no.name = QStringLiteral("No");
    no.asset_id = m.key.asset_ids[1];
    no.price = str_or_num(obj.value("no_bid_dollars"));
    m.outcomes = {yes, no};

    m.extras.insert(QStringLiteral("status"), obj.value("status").toString());
    // Kalshi markets don't carry series_ticker directly; the event does. When
    // parse_market is called from parse_event the caller patches this in.
    // We still insert an empty placeholder so callers can unconditionally read.
    m.extras.insert(QStringLiteral("series_ticker"), QString());
    // Outcome prices above are each side's best BID (the dashboard reads them as
    // such); the raw quotes are also kept here so the detail view can derive the
    // midpoint / spread / display probability (ExchangePresentation).
    m.extras.insert(QStringLiteral("yes_bid_dollars"), yes.price);
    m.extras.insert(QStringLiteral("no_bid_dollars"), no.price);
    m.extras.insert(QStringLiteral("yes_ask_dollars"), str_or_num(obj.value("yes_ask_dollars")));
    m.extras.insert(QStringLiteral("no_ask_dollars"), str_or_num(obj.value("no_ask_dollars")));
    m.extras.insert(QStringLiteral("open_time"), obj.value("open_time").toString());
    m.extras.insert(QStringLiteral("fee_waiver_until"), obj.value("fee_waiver_expiration_time").toString());
    m.extras.insert(QStringLiteral("last_price_dollars"), str_or_num(obj.value("last_price_dollars")));
    m.extras.insert(QStringLiteral("volume_24h_fp"), fp_to_double(obj.value("volume_24h_fp")));
    m.extras.insert(QStringLiteral("can_close_early"), obj.value("can_close_early").toBool());
    m.extras.insert(QStringLiteral("market_type"), obj.value("market_type").toString());
    m.extras.insert(QStringLiteral("yes_sub_title"), obj.value("yes_sub_title").toString());
    m.extras.insert(QStringLiteral("no_sub_title"), obj.value("no_sub_title").toString());
    m.extras.insert(QStringLiteral("settlement_value_dollars"), str_or_num(obj.value("settlement_value_dollars")));
    m.extras.insert(QStringLiteral("settlement_timer_seconds"),
                    qint64(obj.value("settlement_timer_seconds").toDouble()));
    return m;
}

static pr::PredictionEvent parse_event(const QJsonObject& obj) {
    pr::PredictionEvent e;
    e.key.exchange_id = QString::fromLatin1(kExchangeId);
    e.key.event_id = obj.value("event_ticker").toString();
    e.title = obj.value("title").toString();
    if (e.title.isEmpty())
        e.title = obj.value("sub_title").toString();
    e.description = obj.value("sub_title").toString();
    e.category = obj.value("series_ticker").toString();
    // Kalshi doesn't give event-level volume; aggregate from markets below.
    e.volume = 0.0;

    // API returns "Active" (capitalised) — compare case-insensitively.
    const QString status = obj.value("status").toString().toLower();
    e.active = (status == QStringLiteral("active") || status == QStringLiteral("open"));
    e.closed = (status == QStringLiteral("closed") || status == QStringLiteral("settled"));

    const QString series = obj.value("series_ticker").toString();
    e.extras.insert(QStringLiteral("series_ticker"), series);
    if (const QJsonValue one = obj.value("mutually_exclusive"); one.isBool())
        e.extras.insert(QStringLiteral("mutually_exclusive"), one.toBool());
    // An event may have its own fees; without these the series' apply.
    e.extras.insert(QStringLiteral("fee_type_override"), obj.value("fee_type_override").toVariant());
    e.extras.insert(QStringLiteral("fee_multiplier_override"), obj.value("fee_multiplier_override").toVariant());
    const auto mk_arr = obj.value("markets").toArray();
    e.markets.reserve(mk_arr.size());
    for (const auto& v : mk_arr) {
        auto m = parse_market(v.toObject());
        // Event carries the series; propagate into each nested market so the
        // candlestick endpoint can look it up without heuristics.
        if (!series.isEmpty()) {
            m.extras.insert(QStringLiteral("series_ticker"), series);
        }
        e.volume += m.volume;
        e.markets.push_back(m);
    }
    // /events rows carry no "status" key at all, so both flags stayed false and
    // no event got a status dot. Derive them from the nested markets instead:
    // active if any market trades, closed once every market has closed.
    if (!obj.contains(QStringLiteral("status")) && !e.markets.isEmpty()) {
        bool any_active = false;
        bool all_closed = true;
        for (const auto& m : e.markets) {
            any_active = any_active || m.active;
            all_closed = all_closed && m.closed;
        }
        e.active = any_active;
        e.closed = all_closed;
    }
    return e;
}

// ── KalshiRestClient ────────────────────────────────────────────────────────

KalshiRestClient::KalshiRestClient(QObject* parent) : QObject(parent) {
    nam_ = new QNetworkAccessManager(this);
}

KalshiRestClient::~KalshiRestClient() = default;

void KalshiRestClient::set_demo_mode(bool demo) {
    demo_ = demo;
}

QString KalshiRestClient::base_url() const {
    return demo_ ? kDemoBase : kProdBase;
}

QString KalshiRestClient::absolute_url(const QString& path) const {
    if (path.startsWith(QStringLiteral("http")))
        return path;
    return base_url() + (path.startsWith('/') ? path : QStringLiteral("/") + path);
}

void KalshiRestClient::get_json(const QString& path, JsonCallback on_success, const QString& error_ctx) {
    QNetworkRequest req{QUrl(absolute_url(path))};
    req.setHeader(QNetworkRequest::UserAgentHeader, brand::user_agent());
    auto* reply = nam_->get(req);
    QPointer<KalshiRestClient> self = this;
    connect(reply, &QNetworkReply::finished, this, [self, reply, on_success, error_ctx]() {
        reply->deleteLater();
        if (!self)
            return;
        const auto data = reply->readAll();
        if (reply->error() != QNetworkReply::NoError) {
            const QString msg = QStringLiteral("%1: %2").arg(reply->errorString(), QString::fromUtf8(data.left(200)));
            emit self->request_error(error_ctx, msg);
            return;
        }
        // A large answer (the series list is several MB) took over 2 s to parse here, on the GUI
        // thread, and froze the window while Kalshi loaded. Parse big payloads on a pool thread
        // and deliver the document back on this object's thread; small ones stay inline.
        constexpr qsizetype kParseOffThreadBytes = 256LL * 1024;
        if (data.size() >= kParseOffThreadBytes) {
            QThreadPool::globalInstance()->start([self, data, on_success, error_ctx]() {
                QJsonParseError perr;
                const QJsonDocument doc = QJsonDocument::fromJson(data, &perr);
                const QString parse_error = doc.isNull() ? perr.errorString() : QString();
                if (!self)
                    return;
                QMetaObject::invokeMethod(
                    self.data(),
                    [self, doc, parse_error, on_success, error_ctx]() {
                        if (!self)
                            return;
                        if (doc.isNull()) {
                            emit self->request_error(error_ctx, QStringLiteral("JSON parse: ") + parse_error);
                            return;
                        }
                        on_success(doc);
                    },
                    Qt::QueuedConnection);
            });
            return;
        }
        QJsonParseError perr;
        auto doc = QJsonDocument::fromJson(data, &perr);
        if (doc.isNull()) {
            emit self->request_error(error_ctx, QStringLiteral("JSON parse: ") + perr.errorString());
            return;
        }
        on_success(doc);
    });
}

// ── fetch_markets ───────────────────────────────────────────────────────────

void KalshiRestClient::fetch_markets(const QString& status, const QString& event_ticker, const QString& series_ticker,
                                     const QString& tickers, int limit, const QString& cursor) {
    QUrlQuery q;
    if (!status.isEmpty())
        q.addQueryItem("status", status);
    if (!event_ticker.isEmpty())
        q.addQueryItem("event_ticker", event_ticker);
    if (!series_ticker.isEmpty())
        q.addQueryItem("series_ticker", series_ticker);
    if (!tickers.isEmpty())
        q.addQueryItem("tickers", tickers);
    // An unfiltered /markets page is all multivariate "combo" (KXMVE…) parlay
    // markets — zero volume, $0.00 / $1.00 — so the default list showed nothing
    // tradeable. Exclude them unless the caller asked for specific markets.
    if (event_ticker.isEmpty() && series_ticker.isEmpty() && tickers.isEmpty())
        q.addQueryItem("mve_filter", "exclude");
    q.addQueryItem("limit", QString::number(qBound(1, limit, 1000)));
    if (!cursor.isEmpty())
        q.addQueryItem("cursor", cursor);
    QUrl u(base_url() + QStringLiteral("/markets"));
    u.setQuery(q);

    const QString series_filter = series_ticker;
    QPointer<KalshiRestClient> self = this;
    get_json(
        u.toString(base_url().startsWith(QStringLiteral("https")) ? QUrl::FullyEncoded : QUrl::PrettyDecoded),
        [self, series_filter](const QJsonDocument& doc) {
            if (!self)
                return;
            const auto obj = doc.object();
            QVector<pr::PredictionMarket> markets;
            const auto arr = obj.value("markets").toArray();
            markets.reserve(arr.size());
            for (const auto& v : arr) {
                auto m = parse_market(v.toObject());
                // When the caller filtered by series_ticker the series is
                // unambiguous, so stamp it so candlestick lookups don't
                // need heuristic ticker parsing.
                if (!series_filter.isEmpty()) {
                    m.extras.insert(QStringLiteral("series_ticker"), series_filter);
                }
                markets.push_back(m);
            }
            emit self->markets_ready(markets, obj.value("cursor").toString());
        },
        QStringLiteral("Kalshi.fetch_markets"));
}

void KalshiRestClient::fetch_market(const QString& ticker) {
    QPointer<KalshiRestClient> self = this;
    get_json(
        QStringLiteral("/markets/") + ticker,
        [self](const QJsonDocument& doc) {
            if (!self)
                return;
            const auto m = parse_market(doc.object().value("market").toObject());
            emit self->market_detail_ready(m);
        },
        QStringLiteral("Kalshi.fetch_market"));
}

// ── fetch_markets_by_tickers (callback-style, hub producer) ────────────────

void KalshiRestClient::fetch_markets_by_tickers(const QStringList& tickers, MarketsCallback on_ok,
                                                ErrorCallback on_error) {
    if (tickers.isEmpty()) {
        if (on_ok)
            on_ok({});
        return;
    }
    QUrlQuery q;
    q.addQueryItem("tickers", tickers.join(QLatin1Char(',')));
    q.addQueryItem("limit", QString::number(qBound(1, static_cast<int>(tickers.size()), 1000)));
    QUrl u(base_url() + QStringLiteral("/markets"));
    u.setQuery(q);

    QNetworkRequest req{u};
    req.setHeader(QNetworkRequest::UserAgentHeader, brand::user_agent());
    // get_json() sets no timeout; a stalled socket would pin the hub topic until its refresh_timeout.
    req.setTransferTimeout(15000);
    auto* reply = nam_->get(req);
    connect(reply, &QNetworkReply::finished, this, [reply, on_ok = std::move(on_ok), on_error = std::move(on_error)]() {
        reply->deleteLater();
        const QByteArray data = reply->readAll();
        if (reply->error() != QNetworkReply::NoError) {
            const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            QString msg;
            if (status > 0) {
                // Kalshi error bodies: {"error":{"code":"…","message":"…"}}.
                const QJsonObject err = QJsonDocument::fromJson(data).object().value("error").toObject();
                const QString server = err.value("message").toString();
                msg = server.isEmpty() ? QStringLiteral("HTTP %1").arg(status)
                                       : QStringLiteral("HTTP %1: %2").arg(status).arg(server);
            } else {
                // Transport failure (DNS, refused, TLS, timeout): Qt's reason, without the URL noise.
                msg = reply->errorString();
            }
            if (on_error)
                on_error(msg);
            return;
        }
        QJsonParseError perr;
        const QJsonDocument doc = QJsonDocument::fromJson(data, &perr);
        if (doc.isNull()) {
            if (on_error)
                on_error(QStringLiteral("JSON parse: ") + perr.errorString());
            return;
        }
        const QJsonArray arr = doc.object().value("markets").toArray();
        QVector<pr::PredictionMarket> markets;
        markets.reserve(arr.size());
        for (const auto& v : arr) {
            const QJsonObject obj = v.toObject();
            auto m = parse_market(obj);
            m.extras.insert(QStringLiteral("previous_price_dollars"), str_or_num(obj.value("previous_price_dollars")));
            m.extras.insert(QStringLiteral("previous_yes_bid_dollars"),
                            str_or_num(obj.value("previous_yes_bid_dollars")));
            m.extras.insert(QStringLiteral("previous_yes_ask_dollars"),
                            str_or_num(obj.value("previous_yes_ask_dollars")));
            m.extras.insert(QStringLiteral("result"), obj.value("result").toString());
            markets.push_back(std::move(m));
        }
        if (on_ok)
            on_ok(markets);
    });
}

// ── fetch_open_series_markets (callback-style, search) ─────────────────────

void KalshiRestClient::fetch_open_series_markets(const QString& series_ticker, int limit, MarketsCallback on_ok,
                                                 ErrorCallback on_error) {
    QUrlQuery q;
    q.addQueryItem("status", "open");
    q.addQueryItem("series_ticker", series_ticker);
    q.addQueryItem("limit", QString::number(qBound(1, limit, 1000)));
    QUrl u(base_url() + QStringLiteral("/markets"));
    u.setQuery(q);

    QNetworkRequest req{u};
    req.setHeader(QNetworkRequest::UserAgentHeader, brand::user_agent());
    req.setTransferTimeout(15000);
    auto* reply = nam_->get(req);
    connect(reply, &QNetworkReply::finished, this,
            [reply, series_ticker, on_ok = std::move(on_ok), on_error = std::move(on_error)]() {
                reply->deleteLater();
                const QByteArray data = reply->readAll();
                if (reply->error() != QNetworkReply::NoError) {
                    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                    const QString msg = status > 0 ? QStringLiteral("HTTP %1").arg(status) : reply->errorString();
                    if (on_error)
                        on_error(msg);
                    return;
                }
                QJsonParseError perr;
                const QJsonDocument doc = QJsonDocument::fromJson(data, &perr);
                if (doc.isNull()) {
                    if (on_error)
                        on_error(QStringLiteral("JSON parse: ") + perr.errorString());
                    return;
                }
                const QJsonArray arr = doc.object().value("markets").toArray();
                QVector<pr::PredictionMarket> markets;
                markets.reserve(arr.size());
                for (const auto& v : arr) {
                    auto m = parse_market(v.toObject());
                    m.extras.insert(QStringLiteral("series_ticker"), series_ticker);
                    markets.push_back(std::move(m));
                }
                if (on_ok)
                    on_ok(markets);
            });
}

// ── fetch_events ────────────────────────────────────────────────────────────

void KalshiRestClient::fetch_events(const QString& status, const QString& series_ticker, bool with_nested_markets,
                                    int limit, const QString& cursor) {
    QUrlQuery q;
    if (!status.isEmpty())
        q.addQueryItem("status", status);
    if (!series_ticker.isEmpty())
        q.addQueryItem("series_ticker", series_ticker);
    q.addQueryItem("with_nested_markets", with_nested_markets ? "true" : "false");
    q.addQueryItem("limit", QString::number(qBound(1, limit, 1000)));
    if (!cursor.isEmpty())
        q.addQueryItem("cursor", cursor);
    QUrl u(base_url() + QStringLiteral("/events"));
    u.setQuery(q);

    QPointer<KalshiRestClient> self = this;
    get_json(
        u.toString(),
        [self](const QJsonDocument& doc) {
            if (!self)
                return;
            const auto obj = doc.object();
            QVector<pr::PredictionEvent> events;
            const auto arr = obj.value("events").toArray();
            events.reserve(arr.size());
            for (const auto& v : arr)
                events.push_back(parse_event(v.toObject()));
            emit self->events_ready(events, obj.value("cursor").toString());
        },
        QStringLiteral("Kalshi.fetch_events"));
}

void KalshiRestClient::fetch_event(const QString& event_ticker) {
    QPointer<KalshiRestClient> self = this;
    get_json(
        QStringLiteral("/events/") + event_ticker + QStringLiteral("?with_nested_markets=true"),
        [self](const QJsonDocument& doc) {
            if (!self)
                return;
            auto obj = doc.object();
            auto ev_obj = obj.value("event").toObject();
            // Depending on with_nested_markets, markets may live at the
            // top level or inside the event object. Normalise.
            if (!ev_obj.contains("markets")) {
                ev_obj.insert("markets", obj.value("markets"));
            }
            emit self->event_detail_ready(parse_event(ev_obj));
        },
        QStringLiteral("Kalshi.fetch_event"));
}

// ── fetch_series (used as tags) ─────────────────────────────────────────────

void KalshiRestClient::fetch_series(const QString& status) {
    QUrlQuery q;
    if (!status.isEmpty())
        q.addQueryItem("status", status);
    QUrl u(base_url() + QStringLiteral("/series"));
    u.setQuery(q);

    QPointer<KalshiRestClient> self = this;
    get_json(
        u.toString(),
        [self](const QJsonDocument& doc) {
            if (!self)
                return;
            const auto arr = doc.object().value("series").toArray();
            QStringList tickers;
            tickers.reserve(arr.size());
            QHash<QString, SeriesSearchEntry> index;
            index.reserve(arr.size());
            for (const auto& v : arr) {
                const auto o = v.toObject();
                const QString t = o.value("ticker").toString();
                if (t.isEmpty())
                    continue;
                tickers.push_back(t);
                // Text the free-text market search matches against (Kalshi has
                // no search endpoint): ticker, title, category and tags.
                SeriesSearchEntry entry;
                entry.title = o.value("title").toString().toLower();
                QStringList hay{t.toLower(), entry.title, o.value("category").toString().toLower()};
                for (const auto& tag : o.value("tags").toArray())
                    hay << tag.toString().toLower();
                entry.haystack = hay.join(QLatin1Char(' '));
                entry.updated = o.value("last_updated_ts").toString();
                index.insert(t.toUpper(), entry);
            }
            self->series_index_ = std::move(index);
            emit self->tags_ready(tickers);
        },
        QStringLiteral("Kalshi.fetch_series"));
}

// ── fetch_order_book ────────────────────────────────────────────────────────

static void fill_book_from_levels(pr::PredictionOrderBook& book, const QJsonArray& levels_bids,
                                  const QJsonArray& opposite_bids) {
    // `levels_bids` are this side's bids (best first). Convert directly.
    for (const auto& v : levels_bids) {
        const auto arr = v.toArray();
        if (arr.size() < 2)
            continue;
        book.bids.push_back({str_or_num(arr[0]), fp_to_double(arr[1])});
    }
    // Asks are synthesised from the opposite side's bids:
    // "a YES ask at $X is equivalent to a NO bid at $(1 - X)."
    for (const auto& v : opposite_bids) {
        const auto arr = v.toArray();
        if (arr.size() < 2)
            continue;
        const double opp_price = str_or_num(arr[0]);
        book.asks.push_back({1.0 - opp_price, fp_to_double(arr[1])});
    }
    // Asks naturally come out ascending after this inversion, because
    // Kalshi returns NO bids best-first (highest NO price), which maps
    // to the lowest YES ask first.
    //
    // ...if the API really returns best-first. Polymarket's CLOB returns worst-first
    // and the book widgets treat index 0 as the best level, so don't depend on the
    // wire order here either: normalise to bids high->low / asks low->high.
    std::stable_sort(book.bids.begin(), book.bids.end(),
                     [](const pr::OrderLevel& a, const pr::OrderLevel& b) { return a.price > b.price; });
    std::stable_sort(book.asks.begin(), book.asks.end(),
                     [](const pr::OrderLevel& a, const pr::OrderLevel& b) { return a.price < b.price; });
}

void KalshiRestClient::fetch_order_book(const QString& ticker, int depth) {
    QUrlQuery q;
    if (depth > 0)
        q.addQueryItem("depth", QString::number(depth));
    QUrl u(base_url() + QStringLiteral("/markets/") + ticker + QStringLiteral("/orderbook"));
    u.setQuery(q);

    const QString ticker_copy = ticker;
    QPointer<KalshiRestClient> self = this;
    get_json(
        u.toString(),
        [self, ticker_copy](const QJsonDocument& doc) {
            if (!self)
                return;
            const auto ob = doc.object().value("orderbook_fp").toObject();
            const auto yes_bids = ob.value("yes_dollars").toArray();
            const auto no_bids = ob.value("no_dollars").toArray();

            pr::PredictionOrderBook yes_book;
            yes_book.asset_id = ticker_copy + QStringLiteral(":yes");
            fill_book_from_levels(yes_book, yes_bids, no_bids);

            pr::PredictionOrderBook no_book;
            no_book.asset_id = ticker_copy + QStringLiteral(":no");
            fill_book_from_levels(no_book, no_bids, yes_bids);

            emit self->order_book_ready(yes_book, no_book, ticker_copy);
        },
        QStringLiteral("Kalshi.fetch_order_book"));
}

// ── fetch_candlesticks ──────────────────────────────────────────────────────

void KalshiRestClient::fetch_candlesticks(const QString& series_ticker, const QString& ticker, int period_interval_min,
                                          qint64 start_ts, qint64 end_ts) {
    QUrlQuery q;
    q.addQueryItem("period_interval", QString::number(period_interval_min));
    if (start_ts > 0)
        q.addQueryItem("start_ts", QString::number(start_ts));
    if (end_ts > 0)
        q.addQueryItem("end_ts", QString::number(end_ts));
    QUrl u(base_url() + QStringLiteral("/series/") + series_ticker + QStringLiteral("/markets/") + ticker +
           QStringLiteral("/candlesticks"));
    u.setQuery(q);

    const QString ticker_copy = ticker;
    QPointer<KalshiRestClient> self = this;
    get_json(
        u.toString(),
        [self, ticker_copy](const QJsonDocument& doc) {
            if (!self)
                return;
            pr::PriceHistory h;
            h.asset_id = ticker_copy + QStringLiteral(":yes");
            const auto arr = doc.object().value("candlesticks").toArray();
            h.points.reserve(arr.size());
            for (const auto& v : arr) {
                const auto o = v.toObject();
                const qint64 ts = qint64(o.value("end_period_ts").toDouble()) * 1000;
                const auto price = o.value("price").toObject();
                // Fall back to yes_bid close if no trades happened.
                QJsonValue close = price.value("close_dollars");
                if (close.isNull() || close.isUndefined()) {
                    close = o.value("yes_bid").toObject().value("close_dollars");
                }
                const double p = str_or_num(close);
                if (ts > 0 && p > 0)
                    h.points.push_back({ts, p});
            }
            emit self->price_history_ready(h, ticker_copy);
        },
        QStringLiteral("Kalshi.fetch_candlesticks"));
}

// ── fetch_market_trades ─────────────────────────────────────────────────────

void KalshiRestClient::fetch_market_trades(const QString& ticker, int limit, const QString& cursor) {
    QUrlQuery q;
    q.addQueryItem("ticker", ticker);
    q.addQueryItem("limit", QString::number(qBound(1, limit, 1000)));
    if (!cursor.isEmpty())
        q.addQueryItem("cursor", cursor);
    QUrl u(base_url() + QStringLiteral("/markets/trades"));
    u.setQuery(q);

    QPointer<KalshiRestClient> self = this;
    get_json(
        u.toString(),
        [self](const QJsonDocument& doc) {
            if (!self)
                return;
            QVector<pr::PredictionTrade> trades;
            const auto arr = doc.object().value("trades").toArray();
            trades.reserve(arr.size());
            for (const auto& v : arr) {
                const auto o = v.toObject();
                pr::PredictionTrade t;
                t.asset_id = o.value("ticker").toString() + QStringLiteral(":yes");
                t.side = kalshi_taker_sold(o) ? QStringLiteral("SELL") : QStringLiteral("BUY");
                t.outcome = QStringLiteral("Yes"); // price and side are both in YES terms
                t.price = str_or_num(o.value("yes_price_dollars"));
                t.size = fp_to_double(o.value("count_fp"));
                // Kalshi returns ISO 8601 `created_time`; there is no
                // epoch variant on trades.
                const QString iso = o.value("created_time").toString();
                t.ts_ms = QDateTime::fromString(iso, Qt::ISODate).toMSecsSinceEpoch();
                trades.push_back(t);
            }
            emit self->trades_ready(trades);
        },
        QStringLiteral("Kalshi.fetch_market_trades"));
}

// ── Shared trade parser (used by market + historical trades) ───────────────

static pr::PredictionTrade parse_trade(const QJsonObject& o) {
    pr::PredictionTrade t;
    t.asset_id = o.value("ticker").toString() + QStringLiteral(":yes");
    t.side = kalshi_taker_sold(o) ? QStringLiteral("SELL") : QStringLiteral("BUY");
    t.outcome = QStringLiteral("Yes"); // price and side are both in YES terms
    t.price = str_or_num(o.value("yes_price_dollars"));
    t.size = fp_to_double(o.value("count_fp"));
    const QString iso = o.value("created_time").toString();
    t.ts_ms = QDateTime::fromString(iso, Qt::ISODate).toMSecsSinceEpoch();
    return t;
}

// ── Candlestick parser (shared by per-market + historical + batch) ─────────

static pr::PriceHistory parse_candlestick_history(const QJsonArray& arr, const QString& asset_id) {
    pr::PriceHistory h;
    h.asset_id = asset_id;
    h.points.reserve(arr.size());
    for (const auto& v : arr) {
        const auto o = v.toObject();
        const qint64 ts = qint64(o.value("end_period_ts").toDouble()) * 1000;
        const auto price = o.value("price").toObject();
        QJsonValue close = price.value("close_dollars");
        if (close.isNull() || close.isUndefined()) {
            close = o.value("yes_bid").toObject().value("close_dollars");
        }
        const double p = str_or_num(close);
        if (ts > 0 && p > 0)
            h.points.push_back({ts, p});
    }
    return h;
}

// ── Exchange metadata ──────────────────────────────────────────────────────

void KalshiRestClient::fetch_exchange_status() {
    QPointer<KalshiRestClient> self = this;
    get_json(
        QStringLiteral("/exchange/status"),
        [self](const QJsonDocument& doc) {
            if (!self)
                return;
            emit self->exchange_status_ready(doc.object());
        },
        QStringLiteral("Kalshi.fetch_exchange_status"));
}

void KalshiRestClient::fetch_exchange_schedule() {
    QPointer<KalshiRestClient> self = this;
    get_json(
        QStringLiteral("/exchange/schedule"),
        [self](const QJsonDocument& doc) {
            if (!self)
                return;
            emit self->exchange_schedule_ready(doc.object());
        },
        QStringLiteral("Kalshi.fetch_exchange_schedule"));
}

// ── Series metadata ────────────────────────────────────────────────────────

void KalshiRestClient::fetch_series_detail(const QString& series_ticker) {
    QPointer<KalshiRestClient> self = this;
    get_json(
        QStringLiteral("/series/") + series_ticker,
        [self](const QJsonDocument& doc) {
            if (!self)
                return;
            // Response is wrapped as { "series": {...} }; unwrap if present.
            const auto obj = doc.object();
            const auto inner = obj.value("series").toObject();
            emit self->series_detail_ready(inner.isEmpty() ? obj : inner);
        },
        QStringLiteral("Kalshi.fetch_series_detail"));
}

void KalshiRestClient::fetch_series_fee_changes() {
    QPointer<KalshiRestClient> self = this;
    get_json(
        QStringLiteral("/series/fee_changes"),
        [self](const QJsonDocument& doc) {
            if (!self)
                return;
            // Response is { "fee_changes": [...] } — emit the array.
            emit self->series_fee_changes_ready(doc.object().value("fee_changes").toArray());
        },
        QStringLiteral("Kalshi.fetch_series_fee_changes"));
}

// ── Batch market candlesticks ──────────────────────────────────────────────

void KalshiRestClient::fetch_batch_candlesticks(const QStringList& tickers, int period_interval_min, qint64 start_ts,
                                                qint64 end_ts) {
    if (tickers.isEmpty()) {
        emit batch_candlesticks_ready({});
        return;
    }
    QUrlQuery q;
    q.addQueryItem("tickers", tickers.join(","));
    q.addQueryItem("period_interval", QString::number(period_interval_min));
    if (start_ts > 0)
        q.addQueryItem("start_ts", QString::number(start_ts));
    if (end_ts > 0)
        q.addQueryItem("end_ts", QString::number(end_ts));
    QUrl u(base_url() + QStringLiteral("/markets/candlesticks"));
    u.setQuery(q);

    QPointer<KalshiRestClient> self = this;
    get_json(
        u.toString(),
        [self](const QJsonDocument& doc) {
            if (!self)
                return;
            QHash<QString, pr::PriceHistory> out;
            // Response: { "candlesticks_by_ticker": [ { ticker, candlesticks: [...] } ] }
            const auto arr = doc.object().value("candlesticks_by_ticker").toArray();
            for (const auto& v : arr) {
                const auto o = v.toObject();
                const QString t = o.value("ticker").toString();
                if (t.isEmpty())
                    continue;
                out.insert(t, parse_candlestick_history(o.value("candlesticks").toArray(), t + QStringLiteral(":yes")));
            }
            emit self->batch_candlesticks_ready(out);
        },
        QStringLiteral("Kalshi.fetch_batch_candlesticks"));
}

// ── Historical (public slice) ──────────────────────────────────────────────

void KalshiRestClient::fetch_historical_markets(const QString& series_ticker, int limit, const QString& cursor) {
    QUrlQuery q;
    if (!series_ticker.isEmpty())
        q.addQueryItem("series_ticker", series_ticker);
    else
        q.addQueryItem("mve_filter", "exclude"); // same combo-market flood as /markets (accepted here too)
    q.addQueryItem("limit", QString::number(qBound(1, limit, 1000)));
    if (!cursor.isEmpty())
        q.addQueryItem("cursor", cursor);
    QUrl u(base_url() + QStringLiteral("/historical/markets"));
    u.setQuery(q);

    QPointer<KalshiRestClient> self = this;
    get_json(
        u.toString(),
        [self](const QJsonDocument& doc) {
            if (!self)
                return;
            const auto obj = doc.object();
            QVector<pr::PredictionMarket> markets;
            const auto arr = obj.value("markets").toArray();
            markets.reserve(arr.size());
            for (const auto& v : arr)
                markets.push_back(parse_market(v.toObject()));
            emit self->historical_markets_ready(markets, obj.value("cursor").toString());
        },
        QStringLiteral("Kalshi.fetch_historical_markets"));
}

void KalshiRestClient::fetch_historical_candlesticks(const QString& ticker, int period_interval_min, qint64 start_ts,
                                                     qint64 end_ts) {
    QUrlQuery q;
    q.addQueryItem("period_interval", QString::number(period_interval_min));
    if (start_ts > 0)
        q.addQueryItem("start_ts", QString::number(start_ts));
    if (end_ts > 0)
        q.addQueryItem("end_ts", QString::number(end_ts));
    QUrl u(base_url() + QStringLiteral("/historical/markets/") + ticker + QStringLiteral("/candlesticks"));
    u.setQuery(q);

    const QString ticker_copy = ticker;
    QPointer<KalshiRestClient> self = this;
    get_json(
        u.toString(),
        [self, ticker_copy](const QJsonDocument& doc) {
            if (!self)
                return;
            auto h = parse_candlestick_history(doc.object().value("candlesticks").toArray(),
                                               ticker_copy + QStringLiteral(":yes"));
            emit self->historical_candlesticks_ready(h, ticker_copy);
        },
        QStringLiteral("Kalshi.fetch_historical_candlesticks"));
}

void KalshiRestClient::fetch_historical_trades(const QString& ticker, int limit, const QString& cursor) {
    QUrlQuery q;
    if (!ticker.isEmpty())
        q.addQueryItem("ticker", ticker);
    q.addQueryItem("limit", QString::number(qBound(1, limit, 1000)));
    if (!cursor.isEmpty())
        q.addQueryItem("cursor", cursor);
    QUrl u(base_url() + QStringLiteral("/historical/trades"));
    u.setQuery(q);

    QPointer<KalshiRestClient> self = this;
    get_json(
        u.toString(),
        [self](const QJsonDocument& doc) {
            if (!self)
                return;
            const auto obj = doc.object();
            QVector<pr::PredictionTrade> trades;
            const auto arr = obj.value("trades").toArray();
            trades.reserve(arr.size());
            for (const auto& v : arr)
                trades.push_back(parse_trade(v.toObject()));
            emit self->historical_trades_ready(trades, obj.value("cursor").toString());
        },
        QStringLiteral("Kalshi.fetch_historical_trades"));
}

// ── Search / filter metadata ───────────────────────────────────────────────

void KalshiRestClient::fetch_search_tags_by_categories() {
    QPointer<KalshiRestClient> self = this;
    get_json(
        QStringLiteral("/search/tags_by_categories"),
        [self](const QJsonDocument& doc) {
            if (!self)
                return;
            emit self->search_tags_ready(doc.object());
        },
        QStringLiteral("Kalshi.fetch_search_tags_by_categories"));
}

void KalshiRestClient::fetch_search_filters_by_sport(const QString& sport) {
    QUrlQuery q;
    if (!sport.isEmpty())
        q.addQueryItem("sport", sport);
    QUrl u(base_url() + QStringLiteral("/search/filters_by_sport"));
    u.setQuery(q);

    QPointer<KalshiRestClient> self = this;
    get_json(
        u.toString(),
        [self](const QJsonDocument& doc) {
            if (!self)
                return;
            emit self->search_filters_ready(doc.object());
        },
        QStringLiteral("Kalshi.fetch_search_filters_by_sport"));
}

} // namespace fincept::services::prediction::kalshi_ns
