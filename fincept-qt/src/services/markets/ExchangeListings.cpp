#include "services/markets/ExchangeListings.h"

#include "core/config/AppPaths.h"
#include "core/instrument/VenueSymbols.h"
#include "core/logging/Logger.h"
#include "core/market/MarketProfile.h"
#include "core/market/MarketSessions.h"
#include "datahub/DataHub.h"
#include "datahub/TopicPolicy.h"
#include "python/PythonRunner.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFuture>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QSaveFile>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <chrono>
#include <iterator>
#include <utility>

namespace fincept::services {

namespace {

constexpr const char* kExlTag = "ExchangeListings";
constexpr const char* kExlTopic = "market:listings:";
constexpr std::chrono::hours kExlDay{24};
constexpr std::chrono::hours kExlDownAgain{1};     ///< the source does not answer, or only with its last list
constexpr std::chrono::hours kExlRefusedAgain{12}; ///< the exchange has no list for programs

/// What exchange_listings.py is asked for.
constexpr const char* kExlVenues[] = {"SSE",      "SZSE", "HKEX", "TSX", "TSXV",  "KRX",   "TWSE",
                                      "TPEX",     "HOSE", "SGX",  "MYX", "MOEX",  "ASX",   "LSE",
                                      "ISTANBUL", "BME",  "B3",   "IDX", "XETRA", "PARIS", "MILAN"};

QString exl_topic(const QString& venue) {
    return QLatin1String(kExlTopic) + venue;
}

bool exl_covered(const QString& venue) {
    return std::any_of(std::begin(kExlVenues), std::end(kExlVenues),
                       [&venue](const char* v) { return venue == QLatin1String(v); });
}

QString exl_path(const QString& venue) {
    return AppPaths::cache() + QStringLiteral("/listings/") + venue + QStringLiteral(".json");
}

struct ExlRead {
    ExchangeListingBookPtr book;
    QString error;
    bool refused = false;               ///< the exchange has no list for programs
    std::chrono::milliseconds again{0}; ///< when to ask again after an error; 0 = as the hub does
};

ExchangeListingBookPtr exl_read_saved(const QString& venue) {
    QFile file(exl_path(venue));
    return file.open(QIODevice::ReadOnly) ? ExchangeListingBook::read(file.readAll()) : nullptr;
}

ExlRead exl_read_answer(const QString& venue, const python::PythonResult& answer) {
    ExlRead r;
    const QByteArray json = python::extract_json(answer.output).toUtf8();
    r.book = ExchangeListingBook::read(json, &r.error);
    if (!r.book) {
        const QString status = QJsonDocument::fromJson(json).object().value(QLatin1String("status")).toString();
        r.refused = status == QLatin1String("not_available");
        if (r.refused)
            QFile::remove(exl_path(venue)); // nor is one from before to be used any longer
        if (!status.isEmpty())
            r.again = r.refused ? kExlRefusedAgain : kExlDownAgain;
        if (r.error.isEmpty())
            r.error = answer.error;
        return r;
    }
    QSaveFile file(exl_path(venue));
    if (!QDir().mkpath(QFileInfo(file.fileName()).path()) || !file.open(QIODevice::WriteOnly) ||
        file.write(json) != json.size() || !file.commit())
        LOG_WARN(kExlTag, QStringLiteral("%1: the list could not be saved").arg(venue));
    return r;
}

} // namespace

ExchangeListings& ExchangeListings::instance() {
    static ExchangeListings s;
    return s;
}

void ExchangeListings::ensure_registered_with_hub() {
    if (registered_)
        return;
    registered_ = true;
    qRegisterMetaType<ExchangeListingBookPtr>();
    auto& hub = fincept::datahub::DataHub::instance();
    hub.register_producer(this);
    fincept::datahub::TopicPolicy policy;
    policy.ttl_ms = 24 * 60 * 60 * 1000;
    policy.min_interval_ms = 10 * 60 * 1000;
    policy.refresh_timeout_ms = 6 * 60 * 1000; // PythonRunner's limit after waiting for a free process
    hub.set_policy_pattern(exl_topic(QStringLiteral("*")), policy);

    connect(&core::market::MarketProfileStore::instance(), &core::market::MarketProfileStore::profile_changed, this,
            &ExchangeListings::follow_home_venues);
    follow_home_venues();
}

void ExchangeListings::follow_home_venues() {
    auto& store = core::market::MarketProfileStore::instance();
    const QString country = store.home_country();
    QStringList venues; // none in the US and India
    for (const char* id : kExlVenues)
        if (const core::market::Venue* v = core::market::venue_by_code(QLatin1String(id)); v && v->country == country)
            venues.append(v->id);
    if (venues == home_venues_)
        return;
    auto& hub = fincept::datahub::DataHub::instance();
    hub.unsubscribe(this);
    home_venues_ = venues;
    {
        QMutexLocker lock(&mutex_);
        books_.clear();
        well_known_ = store.current().movers;
    }
    // The subscription makes the hub load a list and ask again every day.
    for (const QString& venue : std::as_const(venues))
        hub.subscribe<ExchangeListingBookPtr>(this, exl_topic(venue),
                                              [this](const ExchangeListingBookPtr& book) { keep(book); });
}

void ExchangeListings::keep(const ExchangeListingBookPtr& book) {
    if (!book || !home_venues_.contains(book->venue))
        return;
    QMutexLocker lock(&mutex_);
    books_.insert(book->venue, book);
}

// ── Producer ─────────────────────────────────────────────────────────────────

QStringList ExchangeListings::topic_patterns() const {
    return {exl_topic(QStringLiteral("*"))};
}

void ExchangeListings::refresh(const QStringList& topics) {
    for (const QString& topic : topics) {
        const QString venue = topic.mid(QLatin1String(kExlTopic).size());
        if (!exl_covered(venue)) {
            fincept::datahub::DataHub::instance().publish_error(topic, tr("There is no list for this exchange."),
                                                                kExlDay);
            continue;
        }
        if (busy_.contains(venue))
            continue;
        busy_.insert(venue);
        if (read_.contains(venue)) {
            fetch(venue);
        } else {
            read_.insert(venue);
            read_saved(venue);
        }
    }
}

void ExchangeListings::read_saved(const QString& venue) {
    (void)QtConcurrent::run([venue]() {
        return exl_read_saved(venue);
    }).then(this, [this, venue](const ExchangeListingBookPtr& saved) {
        const std::chrono::milliseconds age(saved ? saved->fetched_at.msecsTo(QDateTime::currentDateTimeUtc()) : 0);
        // Before its time: the clock was set back.
        if (saved && saved->fetched_at.isValid() && age.count() >= 0 && age < kExlDay) {
            busy_.remove(venue);
            fincept::datahub::DataHub::instance().publish(exl_topic(venue), QVariant::fromValue(saved), kExlDay - age);
            return;
        }
        keep(saved); // good enough until today's list is here
        fetch(venue);
    });
}

void ExchangeListings::fetch(const QString& venue) {
    QPointer<ExchangeListings> self = this;
    python::PythonRunner::instance().run(
        QStringLiteral("exchange_listings.py"), {QStringLiteral("list"), venue},
        [self, venue](const python::PythonResult& answer) {
            if (!self)
                return;
            // Up to 1.5 MB and 6,000 names to fold: not on the GUI thread.
            (void)QtConcurrent::run([venue, answer]() {
                return exl_read_answer(venue, answer);
            }).then(self.data(), [self, venue](const ExlRead& r) {
                self->busy_.remove(venue);
                auto& hub = fincept::datahub::DataHub::instance();
                if (!r.book) {
                    if (r.refused) {
                        LOG_INFO(kExlTag, QStringLiteral("%1: no list, the search asks the network only").arg(venue));
                        QMutexLocker lock(&self->mutex_);
                        self->books_.remove(venue);
                    } else {
                        LOG_WARN(kExlTag, QStringLiteral("%1: %2").arg(venue, r.error.left(200)));
                    }
                    hub.publish_error(
                        exl_topic(venue),
                        r.error.isEmpty() ? tr("The list of this exchange could not be loaded.") : r.error, r.again);
                    return;
                }
                LOG_INFO(kExlTag, QStringLiteral("%1: %2 securities").arg(venue).arg(r.book->rows().size()));
                hub.publish(exl_topic(venue), QVariant::fromValue(r.book), r.book->stale ? kExlDownAgain : kExlDay);
            });
        });
}

// ── Any thread ───────────────────────────────────────────────────────────────

std::optional<ExchangeListing> ExchangeListings::find(const QString& symbol) const {
    QMutexLocker lock(&mutex_);
    for (const ExchangeListingBookPtr& book : books_)
        if (const ExchangeListing* l = book->find(symbol))
            return *l;
    return std::nullopt;
}

core::market::Listing ExchangeListings::rules_for(const QString& symbol, const QString& exchange) const {
    std::optional<ExchangeListing> l = find(symbol);
    if (!l && !exchange.isEmpty())
        l = find(core::instrument::to_yahoo(symbol, exchange));
    core::market::Listing out;
    if (l)
        out = l->rules();
    else
        out.symbol = symbol;
    out.exchange = exchange;
    return out;
}

QVector<ListingHit> ExchangeListings::search(const QString& text, int limit) const {
    QVector<ExchangeListingBookPtr> books;
    QStringList well_known;
    {
        QMutexLocker lock(&mutex_);
        if (books_.isEmpty())
            return {};
        books = books_.values();
        well_known = well_known_;
    }
    return search_listings(books, text, limit, well_known);
}

} // namespace fincept::services
