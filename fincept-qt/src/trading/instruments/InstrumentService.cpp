#include "trading/instruments/InstrumentService.h"

#include "core/logging/Logger.h"
#include "storage/sqlite/Database.h"
#include "trading/instruments/InstrumentListAge.h"
#include "trading/instruments/InstrumentNormalize.h"
#include "trading/instruments/InstrumentRepository.h"
#include "trading/instruments/InstrumentSources.h"
#include "trading/instruments/SymbolResolver.h"

#include <QCoreApplication>
#include <QDate>
#include <QMetaObject>
#include <QMutexLocker>
#include <QPointer>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QThread>
#include <QtConcurrent/QtConcurrent>

#include <algorithm>
#include <iterator>
#include <tuple>
#include <utility>

namespace fincept::trading {

namespace {

constexpr const char* kInstrumentServiceTag = "InstrumentService";
constexpr int kRetryDownloadAfterSecs = 15 * 60;
constexpr int kSuspectListDays = 3;
constexpr int kIstOffsetSecs = 5 * 3600 + 30 * 60; // every broker with a list is an Indian one

/// Every instrument row of one broker, read on the CALLING thread's own connection
/// (Database::connection(): the main connection on the GUI thread, a per-thread
/// clone with the app's PRAGMAs on a worker), forward-only so 100k+ rows are not
/// cached twice. Call it off the GUI thread.
QVector<Instrument> inst_load_broker_rows(const QString& broker_id) {
    QVector<Instrument> all;
    QSqlDatabase conn = fincept::Database::instance().connection();
    if (!conn.isOpen()) {
        LOG_ERROR(kInstrumentServiceTag, logf("No database connection for the instruments", {{"broker", broker_id}}));
        return all;
    }
    QSqlQuery q(conn);
    q.setForwardOnly(true);
    // The columns map_row_static() reads by index.
    const bool ok = q.prepare("SELECT instrument_token, exchange_token, symbol, brsymbol, name, "
                              "exchange, brexchange, expiry, strike, lot_size, instrument_type, "
                              "tick_size, broker_id, broker_token, freeze_quantity FROM instruments "
                              "WHERE broker_id = ?");
    q.addBindValue(broker_id);
    if (!ok || !q.exec()) {
        LOG_ERROR(kInstrumentServiceTag,
                  logf("Reading the instruments failed", {{"broker", broker_id}, {"error", q.lastError().text()}}));
        return all;
    }
    while (q.next())
        all.append(InstrumentRepository::map_row_static(q));
    return all;
}

/// A list without most of a segment that the last one had is a download gone wrong (a file the
/// broker was still writing), not a change in the market.
bool inst_lost_a_segment(const std::vector<Instrument>& before, const QVector<Instrument>& now) {
    QHash<QString, qsizetype> expected;
    for (const Instrument& inst : before)
        ++expected[inst.exchange];
    for (qsizetype& count : expected)
        count /= 2;
    for (const Instrument& inst : now)
        --expected[inst.exchange];
    return std::any_of(expected.cbegin(), expected.cend(), [](qsizetype missing) { return missing > 0; });
}

/// Names are stored upper-case; callers may pass "reliance" / "nse".
const Instrument* inst_named(const InstrumentsByName& names, const QString& name, const QString& exchange) {
    return names.value({name.toUpper(), exchange.toUpper()}, nullptr);
}

bool inst_is_contract(const Instrument& inst) {
    return inst.instrument_type == InstrumentType::CE || inst.instrument_type == InstrumentType::PE ||
           inst.instrument_type == InstrumentType::FUT;
}

} // namespace

InstrumentService& InstrumentService::instance() {
    static InstrumentService inst;
    register_instrument_sources();
    return inst;
}

bool InstrumentService::has_list(const QString& broker_id) const {
    return SymbolResolver::instance().find(broker_id) != nullptr;
}

// ── Loading ───────────────────────────────────────────────────────────────────

void InstrumentService::refresh(const QString& broker_id, const BrokerCredentials& creds) {
    if (!has_list(broker_id))
        return;
    load_from_db_async(broker_id);
    if (instrument_list_outdated(InstrumentRepository::instance().last_updated(broker_id),
                                 QDateTime::currentDateTimeUtc()))
        start_download(broker_id, creds);
}

void InstrumentService::keep_current(const QString& broker_id, const BrokerCredentials& creds) {
    {
        QMutexLocker lock(&mutex_);
        const QDateTime tried = tried_at_.value(broker_id);
        if (tried.isValid() && tried.secsTo(QDateTime::currentDateTimeUtc()) < kRetryDownloadAfterSecs)
            return;
    }
    refresh(broker_id, creds);
}

void InstrumentService::start_download(const QString& broker_id, const BrokerCredentials& creds) {
    {
        QMutexLocker lock(&mutex_);
        if (refreshing_.contains(broker_id))
            return;
        refreshing_.insert(broker_id);
        tried_at_.insert(broker_id, QDateTime::currentDateTimeUtc());
    }
    LOG_INFO(kInstrumentServiceTag, logf("Downloading today's instrument list", {{"broker", broker_id}}));
    QPointer<InstrumentService> self = this;
    (void)QtConcurrent::run([self, broker_id, creds]() {
        if (!self)
            return;
        CachePtr snapshot;
        const QString error = self->download_list(broker_id, creds, snapshot);
        QMetaObject::invokeMethod(
            self,
            [self, broker_id, error, snapshot]() {
                if (!self)
                    return;
                if (snapshot) {
                    const int count = static_cast<int>(snapshot->rows.size());
                    self->install_cache(broker_id, snapshot, true);
                    LOG_INFO(kInstrumentServiceTag,
                             logf("Instrument list renewed", {{"broker", broker_id}, {"count", count}}));
                    emit self->refresh_done(broker_id, count);
                } else if (InstrumentRepository::instance().last_updated(broker_id).isValid()) {
                    LOG_WARN(kInstrumentServiceTag, logf("Instrument list not renewed; the last one stays in use",
                                                         {{"broker", broker_id}, {"error", error}}));
                } else {
                    LOG_ERROR(kInstrumentServiceTag,
                              logf("No instrument list", {{"broker", broker_id}, {"error", error}}));
                    emit self->refresh_failed(broker_id, error);
                }
            },
            Qt::QueuedConnection);

        if (snapshot) {
            const auto saved = InstrumentRepository::instance().replace_all(broker_id, snapshot->rows);
            if (saved.is_err())
                LOG_ERROR(kInstrumentServiceTag,
                          logf("Instrument list not saved; it is used in this session only",
                               {{"broker", broker_id}, {"error", QString::fromStdString(saved.error())}}));
        }
        QMutexLocker lock(&self->mutex_);
        self->refreshing_.remove(broker_id);
    });
}

QString InstrumentService::download_list(const QString& broker_id, const BrokerCredentials& creds, CachePtr& snapshot) {
    const InstrumentSource* const source = SymbolResolver::instance().find(broker_id);
    QByteArray payload = source->download(creds);
    if (payload.isEmpty())
        return tr("The broker's instrument list could not be downloaded.");

    QVector<Instrument> rows = source->parse(payload);
    payload.clear();
    rows.removeIf([today = QDateTime::currentDateTimeUtc().addSecs(kIstOffsetSecs).date(),
                   expired = QHash<QString, bool>()](const Instrument& inst) mutable {
        if (inst.symbol.isEmpty() || inst.symbol.contains(QLatin1Char(':'))) // "NSE:X" would not find it
            return true;
        if (inst.symbol.contains(QLatin1String("NSETEST"))) // the exchange's own test contracts
            return true;
        if (inst.expiry.isEmpty())
            return false;
        const auto known = expired.constFind(inst.expiry); // a few hundred dates on 150,000 rows
        if (known != expired.cend())
            return *known;
        return *expired.insert(inst.expiry, norm::expiry_date(inst.expiry) < today); // Dhan keeps them for years
    });
    if (rows.isEmpty())
        return tr("The broker's instrument list could not be read.");

    const CachePtr before = cache_for(broker_id);
    if (before && inst_lost_a_segment(before->rows, rows) &&
        InstrumentRepository::instance().last_updated(broker_id).daysTo(QDateTime::currentDateTimeUtc()) <
            kSuspectListDays)
        return tr("The broker's new instrument list is incomplete.");

    snapshot = build_cache_snapshot(std::move(rows));
    return {};
}

void InstrumentService::load_from_db_async(const QString& broker_id, std::function<void(int)> callback) {
    if (is_loaded(broker_id)) {
        if (callback)
            callback(cached_count(broker_id));
        return;
    }
    {
        QMutexLocker lock(&mutex_);
        const bool under_way = loading_.contains(broker_id);
        LoadCallbacks& waiting = loading_[broker_id];
        if (callback)
            waiting.push_back(std::move(callback));
        if (under_way)
            return;
    }

    QPointer<InstrumentService> self = this;
    (void)QtConcurrent::run([self, broker_id]() {
        // Everything heavy happens here on the worker; the UI thread only swaps the pointer in.
        QVector<Instrument> rows = inst_load_broker_rows(broker_id);
        CachePtr snapshot = rows.isEmpty() ? CachePtr() : build_cache_snapshot(std::move(rows));
        if (!self)
            return;
        QMetaObject::invokeMethod(
            self,
            [self, broker_id, snapshot = std::move(snapshot)]() mutable {
                if (!self)
                    return;
                const bool stored = snapshot != nullptr;
                if (stored)
                    self->install_cache(broker_id, std::move(snapshot), false);
                LoadCallbacks waiting;
                {
                    QMutexLocker lock(&self->mutex_);
                    waiting = self->loading_.take(broker_id);
                }
                const int count = self->cached_count(broker_id);
                // An empty store is the usual case for most of the ~17 brokers warmed at start: it is
                // written once per broker, and the start-up burst is folded into one line + a count.
                if (stored)
                    LOG_INFO(kInstrumentServiceTag,
                             logf("Instruments loaded from DB", {{"broker", broker_id}, {"count", count}}));
                if (Logger::instance().transition(kInstrumentServiceTag, QStringLiteral("db_empty|") + broker_id,
                                                  stored ? 0 : 1) &&
                    !stored)
                    LOG_INFO_RL(kInstrumentServiceTag, QStringLiteral("db_empty"), 10000,
                                logf("No instruments stored for a broker yet; they download when it is connected",
                                     {{"broker", broker_id}}));
                for (const auto& done : waiting)
                    done(count);
            },
            Qt::QueuedConnection);
    });
}

void InstrumentService::load_from_db_worker(const QString& broker_id) {
    if (is_loaded(broker_id))
        return;
    QVector<Instrument> rows = inst_load_broker_rows(broker_id);
    if (!rows.isEmpty())
        install_cache(broker_id, build_cache_snapshot(std::move(rows)), false);
}

// ── Lookups ───────────────────────────────────────────────────────────────────

std::optional<Instrument> InstrumentService::find(const QString& symbol, const QString& exchange,
                                                  const QString& broker_id) const {
    const CachePtr c = cache_for(broker_id);
    const Instrument* const inst = c ? inst_named(c->by_symbol, symbol, exchange) : nullptr;
    return inst ? std::optional<Instrument>(*inst) : std::nullopt;
}

std::optional<Instrument> InstrumentService::find_in_any_list(const QString& symbol, const QString& exchange) const {
    QList<CachePtr> lists;
    {
        QMutexLocker lock(&mutex_);
        lists = caches_.values();
    }
    const Instrument* found = nullptr;
    for (const CachePtr& list : std::as_const(lists)) {
        const Instrument* inst = inst_named(list->by_symbol, symbol, exchange);
        if (inst && (!found || inst->freeze_quantity > found->freeze_quantity))
            found = inst;
    }
    return found ? std::optional<Instrument>(*found) : std::nullopt;
}

std::optional<qint64> InstrumentService::instrument_token(const QString& symbol, const QString& exchange,
                                                          const QString& broker_id) const {
    const CachePtr c = cache_for(broker_id);
    const Instrument* const inst = c ? inst_named(c->by_symbol, symbol, exchange) : nullptr;
    return inst ? std::optional<qint64>(inst->instrument_token) : std::nullopt;
}

std::optional<QString> InstrumentService::to_brsymbol(const QString& symbol, const QString& exchange,
                                                      const QString& broker_id) const {
    const CachePtr c = cache_for(broker_id);
    const Instrument* const inst = c ? inst_named(c->by_symbol, symbol, exchange) : nullptr;
    return inst ? std::optional<QString>(inst->brsymbol) : std::nullopt;
}

std::optional<QString> InstrumentService::from_brsymbol(const QString& brsymbol, const QString& brexchange,
                                                        const QString& broker_id) const {
    const CachePtr c = cache_for(broker_id);
    const Instrument* const inst = c ? inst_named(c->by_brsymbol, brsymbol, brexchange) : nullptr;
    return inst ? std::optional<QString>(inst->symbol) : std::nullopt;
}

std::optional<Instrument> InstrumentService::resolve(const QString& symbol, const QString& broker_id,
                                                     const QString& exchange_hint) const {
    const CachePtr c = cache_for(broker_id);
    if (!c)
        return std::nullopt;
    const InstrumentQuery q = parse_instrument_query(symbol, exchange_hint);
    if (const Instrument* inst = resolve_listing(c->by_symbol, c->by_brsymbol, q))
        return *inst;
    // The hint came from the screen, not from the string: a wrong one ("NSE" left over
    // from the previous symbol) must not hide a contract that exists.
    if (!exchange_hint.isEmpty() && !symbol.contains(QLatin1Char(':'))) {
        if (const Instrument* inst = resolve_listing(c->by_symbol, c->by_brsymbol, parse_instrument_query(symbol)))
            return *inst;
    }
    return std::nullopt;
}

std::optional<Instrument> InstrumentService::find_by_token(qint64 instrument_token, const QString& exchange,
                                                           const QString& broker_id) const {
    const CachePtr c = cache_for(broker_id);
    if (!c)
        return std::nullopt;
    const Instrument* best = nullptr;
    int best_rank = kNoListing;
    const QString wanted = exchange.toUpper();
    auto it = std::lower_bound(c->rows.cbegin(), c->rows.cend(), instrument_token,
                               [](const Instrument& inst, qint64 token) { return inst.instrument_token < token; });
    for (; it != c->rows.cend() && it->instrument_token == instrument_token; ++it) {
        if (const int rank = instrument_listing_rank(*it, wanted); rank < best_rank) {
            best_rank = rank;
            best = &*it;
        }
    }
    return best ? std::optional<Instrument>(*best) : std::nullopt;
}

QVector<Instrument> InstrumentService::search(const QString& query, const QString& exchange, const QString& broker_id,
                                              int limit) const {
    return search_all(query, exchange, QStringList{broker_id}, limit);
}

QVector<Instrument> InstrumentService::search_all(const QString& query, const QString& exchange,
                                                  const QStringList& broker_ids, int limit) const {
    const QString q = query.trimmed();
    if (q.isEmpty() || limit <= 0)
        return {};
    const QString exch = exchange.trimmed();

    // Prefer the in-memory cache — it is the hot path, fast (no per-keystroke
    // SQL), and stays correct even when the on-disk catalog is empty (e.g. a
    // failed/partial persist). Fall back to the SQLite repository only for
    // brokers whose cache isn't loaded in this session.
    //
    // Broker order: explicit list (first = highest priority) else all cached.
    // Snapshots are taken under the lock; the search itself runs without it.
    QStringList order = broker_ids;
    order.removeAll(QString());
    QVector<CachePtr> snapshots;
    {
        QMutexLocker lock(&mutex_);
        if (order.isEmpty())
            for (auto it = caches_.cbegin(); it != caches_.cend(); ++it)
                order << it.key();
        snapshots.reserve(order.size());
        for (const QString& bid : order)
            snapshots.append(caches_.value(bid));
    }

    QVector<Instrument> out;
    QStringList db_fallback;
    for (qsizetype i = 0; i < order.size(); ++i) {
        if (!snapshots[i]) {
            db_fallback << order[i]; // not in memory this session — try the DB below
            continue;
        }
        // Each broker contributes its best hits in rank order, only as many as
        // still fit — the result is the first `limit` of the per-broker ranked
        // lists concatenated, exactly as when every hit was collected and sorted.
        search_cache(*snapshots[i], q, exch, limit - static_cast<int>(out.size()), out);
        if (out.size() >= limit)
            break;
    }

    if (out.size() < limit && !db_fallback.isEmpty())
        out += InstrumentRepository::instance().search_all(q, exchange, db_fallback, limit - out.size());

    if (out.size() > limit)
        out.resize(limit);
    return out;
}

// ── F&O / Options chain helpers ─────────────────────────────────────────────

QStringList InstrumentService::list_underlyings(const QString& broker_id, const QString& exchange) const {
    const CachePtr c = cache_for(broker_id);
    if (!c)
        return {};
    QSet<QString> names;
    for (const Instrument& inst : c->rows) {
        if (inst.exchange == exchange && inst_is_contract(inst) && !inst.name.isEmpty())
            names.insert(inst.name);
    }
    QStringList out(names.cbegin(), names.cend());
    out.sort();
    return out;
}

QStringList InstrumentService::list_expiries(const QString& broker_id, const QString& underlying,
                                             const QString& exchange) const {
    const CachePtr c = cache_for(broker_id);
    if (!c)
        return {};
    QSet<QString> expiries;
    for (const Instrument& inst : c->rows) {
        if (inst.exchange == exchange && inst.name == underlying && inst_is_contract(inst))
            expiries.insert(inst.expiry);
    }
    QMap<QDate, QString> by_date; // as text, "01-DEC-25" comes before "01-NOV-25"
    for (const QString& expiry : std::as_const(expiries)) {
        if (const QDate date = norm::expiry_date(expiry); date.isValid())
            by_date.insert(date, expiry);
    }
    return by_date.values();
}

QVector<Instrument> InstrumentService::find_options_for_underlying(const QString& broker_id, const QString& underlying,
                                                                   const QString& expiry,
                                                                   const QString& exchange) const {
    const CachePtr c = cache_for(broker_id);
    if (!c)
        return {};
    QVector<Instrument> options; // CE/PE
    QVector<Instrument> futures; // FUT (appended last)
    for (const Instrument& inst : c->rows) {
        if (inst.exchange != exchange || inst.name != underlying || inst.expiry != expiry || !inst_is_contract(inst))
            continue;
        (inst.instrument_type == InstrumentType::FUT ? futures : options).append(inst);
    }
    std::sort(options.begin(), options.end(), [](const Instrument& a, const Instrument& b) {
        // Same strike: CE before PE for stable iteration
        return std::tie(a.strike, a.instrument_type) < std::tie(b.strike, b.instrument_type);
    });
    options.append(futures);
    return options;
}

int InstrumentService::cached_count(const QString& broker_id) const {
    const CachePtr c = cache_for(broker_id);
    return c ? static_cast<int>(c->rows.size()) : 0;
}

bool InstrumentService::is_loaded(const QString& broker_id) const {
    QMutexLocker lock(&mutex_);
    return caches_.contains(broker_id);
}

// ── Private ───────────────────────────────────────────────────────────────────

// ── Search index ────────────────────────────────────────────────────────────
// search_all() ranking:
//   a hit is any instrument whose symbol, brsymbol or name contains the query
//   (case-insensitive); hits are ordered
//     1. symbol starts with the query (case-insensitive) before every other hit,
//     2. then EQ → INDEX → FUT → everything else,
//     3. then by symbol (QString operator<).
// Ties on all three (one ticker listed on two exchanges, say) come out in the
// order of the rows, by token.
//
// The index makes that cheap per keystroke: prefix hits are one binary-searched
// range per rank bucket (stopping after the first `k`), and the substring scan
// for the remainder runs only when the prefix hits don't fill the request,
// walking the buckets in result order and stopping at `k`, with a folded
// character-set mask rejecting most rows before any string comparison.
namespace instrument_search_detail {

int type_rank(InstrumentType t) {
    switch (t) {
        case InstrumentType::EQ:
            return 0;
        case InstrumentType::INDEX:
            return 1;
        case InstrumentType::FUT:
            return 2;
        default:
            return 3;
    }
}

// One bit per case-folded ASCII character in `s`. Folds the way QString's
// case-insensitive comparisons do, so a non-ASCII character that folds to ASCII
// (KELVIN SIGN → 'k') still sets its bit: a row whose mask lacks any bit of the
// query's mask cannot contain the query.
quint64 folded_ascii_mask(const QString& s) {
    quint64 m = 0;
    for (const QChar c : s) {
        const char16_t f = c.toCaseFolded().unicode();
        if (f < 128)
            m |= quint64(1) << (f & 63);
    }
    return m;
}

// Plain upper-case ASCII: for such a symbol a case-insensitive prefix match
// with an ASCII query is exactly a case-sensitive prefix match with the query
// upper-cased, i.e. a contiguous range of the sorted bucket.
bool is_plain_upper_ascii(const QString& s) {
    for (const QChar c : s) {
        const char16_t u = c.unicode();
        if (u >= 128 || (u >= u'a' && u <= u'z'))
            return false;
    }
    return true;
}

bool exchange_matches(const Instrument& inst, const QString& exch) {
    return exch.isEmpty() || inst.exchange.compare(exch, Qt::CaseInsensitive) == 0;
}

bool is_search_hit(const Instrument& inst, const QString& q) {
    return inst.symbol.contains(q, Qt::CaseInsensitive) || inst.brsymbol.contains(q, Qt::CaseInsensitive) ||
           inst.name.contains(q, Qt::CaseInsensitive);
}

} // namespace instrument_search_detail

InstrumentService::CachePtr InstrumentService::build_cache_snapshot(QVector<Instrument> instruments) {
    using namespace instrument_search_detail;
    auto cache = std::make_shared<Cache>();
    std::vector<Instrument>& rows = cache->rows;
    rows.assign(std::make_move_iterator(instruments.begin()), std::make_move_iterator(instruments.end()));
    instruments.clear();

    // The same rule as the table's: one row per token and exchange, the first one.
    const auto key = [](const Instrument& inst) { return std::tie(inst.instrument_token, inst.exchange); };
    std::stable_sort(rows.begin(), rows.end(),
                     [&key](const Instrument& a, const Instrument& b) { return key(a) < key(b); });
    rows.erase(std::unique(rows.begin(), rows.end(),
                           [&key](const Instrument& a, const Instrument& b) { return key(a) == key(b); }),
               rows.end());
    rows.shrink_to_fit();

    // These repeat on thousands of rows: share one copy of each text.
    QSet<QString> texts;
    const auto share = [&texts](QString& text) { text = *texts.insert(text); };
    for (Instrument& inst : rows) {
        share(inst.name);
        share(inst.exchange);
        share(inst.brexchange);
        share(inst.expiry);
        share(inst.broker_id);
    }

    // Of several rows with one name: a share before a bond, the EQ series before another
    // (Flattrade keeps a share's old one in its list), else the latest listing, which has the
    // highest number (ICICI keeps delisted shares, some under a ticker that is in use again).
    const auto replaces = [](const Instrument& inst, const Instrument& listed) {
        const auto rank = [](const Instrument& i) {
            return 2 * type_rank(i.instrument_type) + (i.brsymbol.endsWith(QLatin1String("-EQ")) ? 0 : 1);
        };
        return rank(inst) <= rank(listed);
    };
    for (const Instrument& inst : rows) {
        // Upper-case keys: every lookup upper-cases its query, and some lists are not
        // ("Nifty 50", Kotak's "nse_fo").
        const Instrument*& listed = cache->by_symbol[{inst.symbol.toUpper(), inst.exchange}];
        if (!listed || replaces(inst, *listed))
            listed = &inst;

        const QPair<QString, QString> native(inst.brsymbol.toUpper(), inst.brexchange.toUpper());
        const auto it = cache->by_brsymbol.find(native);
        if (it == cache->by_brsymbol.end())
            cache->by_brsymbol.insert(native, &inst);
        else if (inst_is_contract(inst))
            it.value() = nullptr; // ICICI, for one, calls every NIFTY contract "NIFTY"
        else if (it.value() && replaces(inst, *it.value()))
            it.value() = &inst;
    }

    cache->search_masks.reserve(rows.size());
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const Instrument& inst = rows[i];
        cache->search_masks.push_back(folded_ascii_mask(inst.symbol) | folded_ascii_mask(inst.brsymbol) |
                                      folded_ascii_mask(inst.name));
        const auto bucket = static_cast<std::size_t>(type_rank(inst.instrument_type));
        cache->search_buckets[bucket].push_back(static_cast<int>(i));
        if (!is_plain_upper_ascii(inst.symbol))
            cache->search_irregular[bucket].push_back(static_cast<int>(i));
    }
    for (std::vector<int>& bucket : cache->search_buckets) {
        std::sort(bucket.begin(), bucket.end(), [&rows](int a, int b) {
            const int c = rows[a].symbol.compare(rows[b].symbol);
            return c != 0 ? c < 0 : a < b;
        });
    }
    return cache;
}

void InstrumentService::install_cache(const QString& broker_id, CachePtr cache, bool downloaded) {
    {
        QMutexLocker lock(&mutex_);
        CachePtr& current = caches_[broker_id];
        if (!current || downloaded)
            current.swap(cache);
    }
    // `cache` is what is not needed any more now. Freeing 100k rows takes a while: never on
    // the UI thread, never under mutex_ (a reader still holding it frees it when done).
    const auto* app = QCoreApplication::instance();
    if (cache && app && QThread::currentThread() == app->thread())
        (void)QtConcurrent::run([unused = std::move(cache)]() mutable { unused.reset(); });
    emit cache_ready(broker_id);
}

InstrumentService::CachePtr InstrumentService::cache_for(const QString& broker_id) const {
    QMutexLocker lock(&mutex_);
    return caches_.value(broker_id);
}

void InstrumentService::search_cache(const Cache& cache, const QString& q, const QString& exch, int k,
                                     QVector<Instrument>& out) {
    using namespace instrument_search_detail;
    if (k <= 0 || q.isEmpty())
        return;
    const std::vector<Instrument>& rows = cache.rows;
    const auto by_symbol_then_index = [&rows](int a, int b) {
        const int c = rows[a].symbol.compare(rows[b].symbol);
        return c != 0 ? c < 0 : a < b;
    };

    bool ascii_query = true;
    for (const QChar c : q) {
        if (c.unicode() >= 128) {
            ascii_query = false;
            break;
        }
    }

    if (!ascii_query) {
        // Rare (a non-ASCII query): the original full scan + sort, kept verbatim
        // in behaviour so exotic case-folding stays exactly as it was.
        std::vector<int> hits;
        for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
            if (exchange_matches(rows[i], exch) && is_search_hit(rows[i], q))
                hits.push_back(i);
        }
        std::sort(hits.begin(), hits.end(), [&rows, &q, &by_symbol_then_index](int a, int b) {
            const bool ap = rows[a].symbol.startsWith(q, Qt::CaseInsensitive);
            const bool bp = rows[b].symbol.startsWith(q, Qt::CaseInsensitive);
            if (ap != bp)
                return ap;
            const int ar = type_rank(rows[a].instrument_type), br = type_rank(rows[b].instrument_type);
            if (ar != br)
                return ar < br;
            return by_symbol_then_index(a, b);
        });
        for (std::size_t i = 0; i < hits.size() && static_cast<int>(i) < k; ++i)
            out.append(rows[hits[i]]);
        return;
    }

    const QString q_upper = q.toUpper(); // ASCII query → plain ASCII upper-casing
    int taken = 0;

    // Phase 1 — symbol-prefix hits, rank by rank, each rank in symbol order.
    for (std::size_t b = 0; b < cache.search_buckets.size() && taken < k; ++b) {
        const std::vector<int>& bucket = cache.search_buckets[b];
        std::vector<int> picked;
        auto it = std::lower_bound(bucket.begin(), bucket.end(), q_upper,
                                   [&rows](int idx, const QString& key) { return rows[idx].symbol < key; });
        for (; it != bucket.end() && static_cast<int>(picked.size()) < k - taken; ++it) {
            const Instrument& inst = rows[*it];
            if (!inst.symbol.startsWith(q_upper))
                break; // past the prefix range
            if (exchange_matches(inst, exch))
                picked.push_back(*it);
        }
        // Symbols with lower-case / non-ASCII characters can match
        // case-insensitively without starting with q_upper verbatim.
        bool merged = false;
        for (const int idx : cache.search_irregular[b]) {
            const Instrument& inst = rows[idx];
            if (!inst.symbol.startsWith(q_upper) && inst.symbol.startsWith(q, Qt::CaseInsensitive) &&
                exchange_matches(inst, exch)) {
                picked.push_back(idx);
                merged = true;
            }
        }
        if (merged)
            std::sort(picked.begin(), picked.end(), by_symbol_then_index);
        for (const int idx : picked) {
            if (taken >= k)
                break;
            out.append(rows[idx]);
            ++taken;
        }
    }

    // Phase 2 — every other hit (substring of symbol / brsymbol / name), only
    // when the prefix hits did not fill the request; result order again.
    const quint64 q_mask = folded_ascii_mask(q);
    for (std::size_t b = 0; b < cache.search_buckets.size() && taken < k; ++b) {
        for (const int idx : cache.search_buckets[b]) {
            if ((cache.search_masks[static_cast<std::size_t>(idx)] & q_mask) != q_mask)
                continue;
            const Instrument& inst = rows[idx];
            if (!exchange_matches(inst, exch) || inst.symbol.startsWith(q, Qt::CaseInsensitive) ||
                !is_search_hit(inst, q))
                continue;
            out.append(inst);
            if (++taken >= k)
                break;
        }
    }
}

} // namespace fincept::trading
