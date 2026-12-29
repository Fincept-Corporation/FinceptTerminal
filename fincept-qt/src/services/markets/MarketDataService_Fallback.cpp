// MarketDataService_Fallback.cpp — MarketDataService's stand-ins for Yahoo Finance: what
// MarketFallback needs from the rest of the app, and what becomes of the prices it finds.

#include "core/logging/Logger.h"
#include "datahub/DataHub.h"
#include "datahub/DataHubMetaTypes.h"
#include "network/http/HttpClient.h"
#include "services/markets/MarketDataService.h"
#include "services/markets/MarketFallback.h"
#include "services/markets/MarketSources.h"
#include "services/portfolio/PortfolioBrokerQuotes.h"
#include "storage/repositories/SettingsRepository.h"
#include "storage/secure/SecureStorage.h"
#include "trading/AccountManager.h"
#include "trading/BrokerInterface.h"
#include "trading/BrokerRegistry.h"
#include "trading/BrokerTopic.h"
#include "trading/instruments/InstrumentService.h"

#include <QDateTime>
#include <QElapsedTimer>
#include <QHash>
#include <QTimer>

namespace fincept::services {

namespace {

/// A price a stand-in gave less than this ago is not asked for again (seconds) …
constexpr qint64 mdsf_kFreshS = 45;
/// … and one that could not be renewed for this long is shown as a saved one.
constexpr qint64 mdsf_kSavedAfterS = 3 * 60;
/// Yahoo is asked again this often for the symbols a broker feeds meanwhile: their topics are
/// never out of date, so the hub does not ask.
constexpr int mdsf_kYahooAgainMs = 60'000;
constexpr qint64 mdsf_kKeyAgeMs = 5'000;

/// The user's key for a provider. One refresh asks for dozens of symbols, so secure storage is read
/// once every few seconds and not for each.
QString mdsf_key(MarketSource source) {
    const char* name = market_source_info(source).credential;
    if (!name)
        return {};
    struct Read {
        QString key;
        QElapsedTimer age;
    };
    static QHash<int, Read> reads;
    Read& r = reads[static_cast<int>(source)];
    if (r.age.isValid() && r.age.elapsed() < mdsf_kKeyAgeMs)
        return r.key;
    r.age.start();
    const SecretRead stored = SecureStorage::instance().read(QLatin1String(name));
    if (!stored.failed()) // unreadable now is not "no key"
        r.key = stored.found() ? stored.value.trimmed() : QString();
    return r.key;
}

void mdsf_get(const QString& url, const QPair<QByteArray, QByteArray>& header,
              std::function<void(const provider_quotes::Answer&)> done) {
    HttpClient::instance().get_raw(url,
                                   [done = std::move(done)](Result<QByteArray> r) {
                                       provider_quotes::Answer a;
                                       a.status = HttpClient::response_status();
                                       if (r.is_ok()) {
                                           a.body = r.value();
                                       } else {
                                           a.status = HttpClient::status_from_error(r.error());
                                           a.error = HttpClient::message_from_error(r.error());
                                           a.retry_after_s =
                                               std::max(0, HttpClient::error_header("Retry-After").toInt());
                                       }
                                       done(a);
                                   },
                                   nullptr, {{header.first, header.second}});
}

/// The signed-in accounts whose broker may stand in, with that broker's profile. Only Indian brokers:
/// elsewhere there is no instrument list to tell whether a broker means the same share by a ticker.
/// Left out is a broker that counts every quote against the allowance its orders need.
QVector<QPair<trading::BrokerAccount, trading::BrokerProfile>> mdsf_accounts() {
    QVector<QPair<trading::BrokerAccount, trading::BrokerProfile>> out;
    const auto& instruments = trading::InstrumentService::instance();
    for (const trading::BrokerAccount& account : trading::AccountManager::instance().active_accounts()) {
        if (account.state != trading::ConnectionState::Connected || !instruments.is_loaded(account.broker_id))
            continue;
        const auto* broker = trading::BrokerRegistry::instance().get(account.broker_id);
        if (!broker)
            continue;
        const trading::BrokerProfile profile = broker->profile();
        if (profile.region == QLatin1String("IN") && profile.quotes_per_minute <= 0)
            out.append({account, profile});
    }
    return out;
}

/// Those that can say what `symbol` costs.
QVector<MarketFallback::BrokerFeed> mdsf_brokers(const QString& symbol) {
    QVector<MarketFallback::BrokerFeed> out;
    const QString listing = portfolio::broker_listing(symbol);
    if (listing.isEmpty())
        return out;
    for (const auto& [account, profile] : mdsf_accounts()) {
        if (trading::InstrumentService::instance().resolve(listing, account.broker_id))
            out.append({trading::broker_topic(account.broker_id, account.account_id, QStringLiteral("quote"), listing),
                        profile.display_name, profile.currency});
    }
    return out;
}

const QString& mdsf_quote_prefix() {
    static const QString prefix = MarketDataService::quote_topic({});
    return prefix;
}

} // namespace

QuoteData MarketDataService::last_quote(const QString& symbol) {
    const QVariant v = datahub::DataHub::instance().peek_raw(quote_topic(symbol));
    return v.canConvert<QuoteData>() ? v.value<QuoteData>() : QuoteData{};
}

QString MarketDataService::series_source(const QString& topic) const {
    return series_source_.value(topic, QStringLiteral("Yahoo Finance"));
}

QStringList MarketDataService::stand_in_brokers() {
    QStringList names;
    for (const auto& [account, profile] : mdsf_accounts()) {
        if (!names.contains(profile.display_name))
            names << profile.display_name;
    }
    return names;
}

MarketFallback& MarketDataService::fallback() {
    if (fallback_)
        return *fallback_;
    MarketFallback::Environment env;
    env.setting = []() {
        const auto r = SettingsRepository::instance().get(QLatin1String(kMarketSourcesSetting));
        return r.is_ok() ? r.value() : QString();
    };
    env.key = &mdsf_key;
    env.get = &mdsf_get;
    env.brokers = &mdsf_brokers;
    env.known = &MarketDataService::last_quote;
    env.now = []() { return QDateTime::currentDateTimeUtc(); };
    fallback_ = new MarketFallback(std::move(env), this);

    connect(fallback_, &MarketFallback::live_quote, this, [this](const QuoteData& q) { publish_quote_to_hub(q); });
    connect(&datahub::DataHub::instance(), &datahub::DataHub::topic_idle, this, [this](const QString& topic) {
        if (topic.startsWith(mdsf_quote_prefix()))
            fallback_->release(topic.mid(mdsf_quote_prefix().size()));
    });
    yahoo_again_timer_ = new QTimer(this);
    yahoo_again_timer_->setInterval(mdsf_kYahooAgainMs);
    connect(yahoo_again_timer_, &QTimer::timeout, this, [this]() {
        const QStringList fed = fallback_->fed_by_broker();
        if (fed.isEmpty())
            yahoo_again_timer_->stop();
        else
            refresh_quotes(fed);
    });
    return *fallback_;
}

bool MarketDataService::publish_yahoo_quote(const QuoteData& q) {
    const QuoteData have = last_quote(q.symbol);
    const bool stand_in = !have.source.isEmpty() && have.price > 0;
    if (q.stale) {
        if (!stand_in || have.market_time <= q.market_time)
            publish_quote_to_hub(q);
        return false;
    }
    // Back to Yahoo, but not from a broker's live price to one a quarter of an hour old.
    if (stand_in && q.exchange_delay_min > 0 && have.market_time > q.market_time && fallback_ &&
        fallback_->fed_by_broker().contains(q.symbol)) {
        publish_quote_to_hub(have);
        return true;
    }
    if (fallback_)
        fallback_->release(q.symbol);
    publish_quote_to_hub(q);
    return true;
}

void MarketDataService::look_elsewhere(const QStringList& symbols, const NobodyHas& nobody,
                                       const std::function<void()>& settled) {
    const auto now_s = []() { return QDateTime::currentSecsSinceEpoch(); };
    QStringList ask;
    for (const QString& s : symbols) {
        const QuoteData have = last_quote(s);
        if (have.source.isEmpty() || have.stale || now_s() - have.fetched_at >= mdsf_kFreshS) {
            ask << s;
            continue;
        }
        publish_quote_to_hub(have); // found while Yahoo was still thinking
        if (settled)
            QTimer::singleShot(0, this, settled);
    }
    if (ask.isEmpty())
        return;
    fallback().find_quotes(ask, [this, nobody, settled, now_s](const QString& symbol, const QuoteData* quote) {
        if (quote) {
            publish_quote_to_hub(*quote);
            cache_quote(*quote);
        } else if (QuoteData have = last_quote(symbol); !have.source.isEmpty() && have.price > 0) {
            // Still the best there is, until it gets old.
            have.stale = have.stale || now_s() - have.fetched_at >= mdsf_kSavedAfterS;
            publish_quote_to_hub(have);
        } else {
            nobody(symbol);
        }
        // Asked for once: nobody would end the broker's feed.
        if (!datahub::DataHub::instance().has_subscribers(quote_topic(symbol)))
            fallback_->release(symbol);
        if (!fallback_->fed_by_broker().isEmpty() && !yahoo_again_timer_->isActive())
            yahoo_again_timer_->start();
        if (settled)
            settled();
    });
}

void MarketDataService::look_elsewhere_for_bars(const BarsHistory& request, qint64 after,
                                                const std::function<void()>& nobody) {
    fallback().find_bars({request.symbol, request.period, request.interval}, /*spare=*/false,
                         [this, request, after, nobody](const QVector<HistoryPoint>& bars, const QString& source) {
                             if (bars.isEmpty() || bars.last().timestamp < after) {
                                 nobody();
                                 return;
                             }
                             series_source_.insert(request.topic, source);
                             publish_history_to_hub(request.symbol, request.period, request.interval, bars,
                                                    /*saved=*/false);
                         });
}

void MarketDataService::look_elsewhere_for_sparkline(const QString& symbol, const std::function<void()>& nobody) {
    // The span and step of Yahoo's own (get_batch_sparklines).
    fallback().find_bars({symbol, QStringLiteral("5d"), QStringLiteral("1h")}, /*spare=*/true,
                         [this, symbol, nobody](const QVector<HistoryPoint>& bars, const QString& /*source*/) {
                             if (bars.isEmpty()) {
                                 nobody();
                                 return;
                             }
                             QVector<double> closes;
                             closes.reserve(bars.size());
                             for (const HistoryPoint& b : bars)
                                 closes.append(b.as_traded().close);
                             publish_sparkline_to_hub(symbol, closes, /*saved=*/false);
                         });
}

} // namespace fincept::services
