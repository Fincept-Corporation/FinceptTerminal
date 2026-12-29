#include "services/markets/MarketFallback.h"

#include "core/logging/Logger.h"
#include "core/market/MarketSessions.h"
#include "datahub/DataHub.h"
#include "datahub/DataHubMetaTypes.h"
#include "services/markets/QuoteFallbackRules.h"
#include "trading/TradingTypes.h"

#include <QCoreApplication>
#include <QMetaObject>
#include <QPointer>
#include <QThreadPool>

#include <algorithm>
#include <memory>
#include <utility>

namespace fincept::services {

namespace mfb_pq = provider_quotes;

namespace {

constexpr const char* kMktFallbackTag = "MarketFallback";

constexpr qint64 mfb_kUnknownMs = 6LL * 3600 * 1000;    // a symbol it does not know
constexpr qint64 mfb_kNotInPlanMs = 24LL * 3600 * 1000; // one the user's plan leaves out
constexpr qint64 mfb_kRestMs = 60'000;
constexpr qint64 mfb_kLongestRestMs = 3600'000;
constexpr int mfb_kFailuresToRest = 3;
constexpr qint64 mfb_kFeedAliveMs = 60'000;
/// What the small charts of a table leave of an allowance for prices.
constexpr int mfb_kSpare = 4;

QString mfb_key(MarketSource source, const QString& what) {
    return QLatin1String(market_source_info(source).key) + QLatin1Char('|') + what;
}

const char* mfb_outcome_name(mfb_pq::Outcome outcome) {
    switch (outcome) {
        case mfb_pq::Outcome::Found:
            return "answered";
        case mfb_pq::Outcome::Nothing:
            return "nothing";
        case mfb_pq::Outcome::KeyRefused:
            return "key refused";
        case mfb_pq::Outcome::NotInPlan:
            return "not in plan";
        case mfb_pq::Outcome::Busy:
            return "allowance used up";
        case mfb_pq::Outcome::Failed:
            return "failed";
    }
    return "";
}

} // namespace

MarketFallback::MarketFallback(Environment env, QObject* parent)
    : QObject(parent), env_(std::move(env)), tell_timer_(this) {
    tell_timer_.setSingleShot(true);
    connect(&tell_timer_, &QTimer::timeout, this, &MarketFallback::tell_waiting);
}

MarketFallback::~MarketFallback() = default;

QVector<MarketSource> MarketFallback::sources(bool with_bars) const {
    QVector<MarketSource> out;
    for (const MarketSourceChoice& c : market_source_choices(env_.setting())) {
        if (c.on && (!with_bars || market_source_info(c.id).has_bars))
            out.append(c.id);
    }
    return out;
}

// ── One symbol after the other through the sources ───────────────────────────

void MarketFallback::find_quotes(const QStringList& symbols, const QuoteAnswer& answer) {
    const QVector<MarketSource> order = sources(false);
    for (const QString& symbol : symbols) {
        if (const auto running = searches_.find(symbol); running != searches_.end()) {
            running->answers.append(answer);
            continue;
        }
        Search s;
        s.symbol = symbol;
        s.left = order;
        s.answers = {answer};
        s.number = s.step = ++steps_;
        searches_.insert(symbol, s);
        QTimer::singleShot(0, this, [this, symbol]() { next(symbol); });
        QTimer::singleShot(timing_.search_ms, this, [this, symbol, number = s.number]() {
            const auto it = searches_.constFind(symbol);
            if (it != searches_.cend() && it->number == number)
                finish(symbol, nullptr);
        });
    }
}

void MarketFallback::next(const QString& symbol) {
    for (;;) {
        const auto search = searches_.find(symbol);
        if (search == searches_.end())
            return;
        if (search->left.isEmpty()) {
            finish(symbol, nullptr);
            return;
        }
        const MarketSource source = search->left.takeFirst();
        search->step = ++steps_;
        if (source == MarketSource::Broker ? ask_broker(symbol, search->step)
                                           : ask_provider(symbol, search->step, source))
            return; // goes on with the answer
    }
}

void MarketFallback::finish(const QString& symbol, const QuoteData* quote) {
    const Search done = searches_.take(symbol);
    for (const QuoteAnswer& answer : done.answers)
        answer(symbol, quote);
}

// ── Brokers ──────────────────────────────────────────────────────────────────

bool MarketFallback::ask_broker(const QString& symbol, quint64 step) {
    if (const auto feed = feeds_.constFind(symbol); feed != feeds_.cend()) {
        // Followed already: what it said last is the price, unless it has gone quiet.
        const QuoteData last = env_.known(symbol);
        if (!(last.price > 0) || now().toMSecsSinceEpoch() - feed->told_ms > mfb_kFeedAliveMs)
            return false;
        finish(symbol, &last);
        return true;
    }
    const QVector<BrokerFeed> brokers = env_.brokers(symbol);
    if (brokers.isEmpty())
        return false;
    Feed feed;
    feed.from = brokers.first();
    feeds_.insert(symbol, feed);
    QTimer::singleShot(timing_.broker_ms, this, [this, symbol, step]() {
        const auto search = searches_.constFind(symbol);
        if (search == searches_.cend() || search->step != step)
            return; // it answered
        release(symbol);
        next(symbol);
    });
    const QString topic = feed.from.topic;
    datahub::DataHub::instance().subscribe(
        this, topic, [this, symbol, topic](const QVariant& v) { on_broker_quote(symbol, topic, v); });
    return true;
}

void MarketFallback::on_broker_quote(const QString& symbol, const QString& topic, const QVariant& value) {
    const auto feed = feeds_.find(symbol);
    if (feed == feeds_.end() || feed->from.topic != topic || !value.canConvert<trading::BrokerQuote>())
        return;
    const auto bq = value.value<trading::BrokerQuote>();
    const core::market::Venue* venue = core::market::venue_for_symbol(symbol);
    if (!(bq.ltp > 0) || bq.timestamp <= 0 || !venue)
        return;
    // A new subscriber first gets the topic's last value, which may be from this morning.
    if (QDateTime::currentMSecsSinceEpoch() - datahub::DataHub::instance().last_publish_ms(topic) > timing_.replay_ms)
        return;
    const auto known_or = [](double v, double none) { return v > 0 ? v : none; };
    QuoteData offer;
    offer.symbol = symbol;
    offer.source = feed->from.broker;
    offer.currency = feed->from.currency;
    offer.exchange_delay_min = 0;
    offer.price = bq.ltp;
    offer.open = known_or(bq.open, kMarketDataAbsent);
    offer.high = known_or(bq.high, 0);
    offer.low = known_or(bq.low, 0);
    offer.volume = known_or(bq.volume, 0);
    offer.previous_close = known_or(bq.close, kMarketDataAbsent);
    offer.market_time = fallback_rules::trade_time(*venue, static_cast<qint64>(bq.timestamp / 1000));

    const QuoteData have = env_.known(symbol);
    const bool searching = searches_.contains(symbol);
    QuoteData quote;
    switch (fallback_rules::judge(have, offer)) {
        case fallback_rules::Verdict::Take:
            quote = fallback_rules::completed(have, offer, now());
            break;
        case fallback_rules::Verdict::NotNewer:
            if (!searching || !fallback_rules::confirms(have, offer, now()))
                return; // the next one may be
            quote = have;
            quote.stale = false;
            quote.fetched_at = now().toSecsSinceEpoch();
            break;
        default:
            LOG_WARN_RL(kMktFallbackTag, QStringLiteral("odd|") + symbol, 10 * 60'000,
                        logf("Broker price not used, it does not fit the last one",
                             {{"symbol", symbol}, {"price", offer.price}, {"last", have.price}}));
            release(symbol);
            if (searching)
                next(symbol);
            return;
    }
    const qint64 ms = now().toMSecsSinceEpoch();
    if (searching || ms - feed->told_ms >= timing_.live_every_ms) {
        feed->told_ms = ms;
        feed->waiting = {};
        if (searching)
            finish(symbol, &quote);
        else
            emit live_quote(quote);
        return;
    }
    feed->waiting = quote;
    if (!tell_timer_.isActive())
        tell_timer_.start(timing_.live_every_ms);
}

void MarketFallback::tell_waiting() {
    QVector<QuoteData> due;
    for (Feed& feed : feeds_) {
        if (feed.waiting.price > 0) {
            due.append(std::exchange(feed.waiting, {}));
            feed.told_ms = now().toMSecsSinceEpoch();
        }
    }
    for (const QuoteData& q : std::as_const(due))
        emit live_quote(q);
}

void MarketFallback::release(const QString& symbol) {
    if (const auto feed = feeds_.constFind(symbol); feed != feeds_.cend()) {
        const QString topic = feed->from.topic;
        feeds_.erase(feed);
        datahub::DataHub::instance().unsubscribe(this, topic);
    }
}

// ── Data providers ───────────────────────────────────────────────────────────

MarketFallback::Provider* MarketFallback::askable(MarketSource source, const QString& what, int requests) {
    auto it = providers_.find(static_cast<int>(source));
    if (it == providers_.end()) {
        Provider fresh;
        fresh.budget = RequestBudget(market_source_info(source));
        it = providers_.insert(static_cast<int>(source), fresh);
    }
    const QString key = env_.key(source).trimmed();
    if (key != it->key) { // everything learnt belongs to the old one
        const QString prefix = mfb_key(source, {});
        unknown_until_.removeIf([&prefix](const auto& e) { return e.key().startsWith(prefix); });
        *it = {};
        it->key = key;
        it->budget = RequestBudget(market_source_info(source));
        emit states_changed();
    }
    const qint64 ms = now().toMSecsSinceEpoch();
    if (key.isEmpty() || it->refused || unknown_until_.value(mfb_key(source, what)) > ms ||
        it->budget.room(ms, requests) < requests)
        return nullptr;
    return &it.value();
}

bool MarketFallback::ask_provider(const QString& symbol, quint64 step, MarketSource source) {
    const mfb_pq::Listing listing = mfb_pq::listing(source, symbol);
    if (listing.isEmpty())
        return false;
    Provider* p = askable(source, symbol, 1);
    if (!p)
        return false;
    const auto header = mfb_pq::auth_header(source, p->key);
    if (header.first.isEmpty()) {
        note(source, mfb_pq::Outcome::KeyRefused, tr("The stored key contains characters that no key has"), symbol);
        return false;
    }
    p->budget.take(now().toMSecsSinceEpoch());
    const bool last_close = p->last_close;
    send(mfb_pq::quote_url(source, listing, last_close), header,
         [this, symbol, step, source, listing, last_close](const mfb_pq::Answer& a) {
             on_quote_answer(symbol, step, source, listing, last_close, a);
         });
    return true;
}

void MarketFallback::on_quote_answer(const QString& symbol, quint64 step, MarketSource source,
                                     const mfb_pq::Listing& listing, bool last_close, const mfb_pq::Answer& answer) {
    const mfb_pq::QuoteReply reply = mfb_pq::read_quote(source, answer, symbol, listing, last_close);
    const auto search = searches_.constFind(symbol);
    const bool waiting = search != searches_.cend() && search->step == step;
    if (reply.outcome == mfb_pq::Outcome::NotInPlan && source == MarketSource::Massive && !last_close) {
        // Its free plan has no snapshot, but the last close.
        providers_[static_cast<int>(source)].last_close = true;
        if (waiting && !ask_provider(symbol, step, source))
            next(symbol);
        return;
    }
    note(source, reply.outcome, reply.problem, symbol, answer.retry_after_s);
    if (!waiting)
        return;
    if (reply.outcome != mfb_pq::Outcome::Found) {
        next(symbol);
        return;
    }
    const QuoteData have = env_.known(symbol);
    const auto verdict = fallback_rules::judge(have, reply.quote);
    if (verdict == fallback_rules::Verdict::Take) {
        const QuoteData quote = fallback_rules::completed(have, reply.quote, now(), reply.end_of_day);
        finish(symbol, &quote);
        return;
    }
    if (verdict == fallback_rules::Verdict::NotNewer && fallback_rules::confirms(have, reply.quote, now())) {
        QuoteData quote = have;
        quote.stale = false;
        quote.fetched_at = now().toSecsSinceEpoch();
        finish(symbol, &quote);
        return;
    }
    if (verdict != fallback_rules::Verdict::NotNewer)
        LOG_WARN_RL(kMktFallbackTag, QStringLiteral("odd|") + mfb_key(source, symbol), 10 * 60'000,
                    logf("Price not used, it does not fit the last one",
                         {{"source", QLatin1String(market_source_info(source).key)},
                          {"symbol", symbol},
                          {"price", reply.quote.price},
                          {"last", have.price}}));
    next(symbol);
}

void MarketFallback::find_bars(const mfb_pq::BarsQuery& query, bool spare, const BarsAnswer& answer) {
    const auto search = std::make_shared<BarsSearch>();
    search->query = query;
    search->spare = spare;
    search->left = sources(true);
    search->answer = answer;
    QTimer::singleShot(0, this, [this, search]() { next_bars(search); });
}

void MarketFallback::next_bars(const std::shared_ptr<BarsSearch>& search) {
    const QString symbol = search->query.symbol;
    while (!search->left.isEmpty()) {
        const MarketSource source = search->left.takeFirst();
        const mfb_pq::Listing listing = mfb_pq::listing(source, symbol);
        const QStringList urls = mfb_pq::bars_urls(source, listing, search->query, now());
        const QString what = QStringLiteral("bars|") + symbol;
        const int needed = static_cast<int>(urls.size());
        Provider* p = needed > 0 ? askable(source, what, needed + (search->spare ? mfb_kSpare : 0)) : nullptr;
        const auto header = p ? mfb_pq::auth_header(source, p->key) : QPair<QByteArray, QByteArray>{};
        if (header.first.isEmpty())
            continue;
        for (int i = 0; i < needed; ++i)
            p->budget.take(now().toMSecsSinceEpoch());
        const auto answers = std::make_shared<QVector<mfb_pq::Answer>>(needed);
        const auto open = std::make_shared<int>(needed);
        for (int i = 0; i < needed; ++i) {
            send(urls.at(i), header, [this, search, source, listing, what, answers, open, i](const mfb_pq::Answer& a) {
                (*answers)[i] = a;
                if (--*open > 0)
                    return;
                // Decades of days take a while to read.
                const QPointer<MarketFallback> self(this);
                const QDateTime at = now();
                QThreadPool::globalInstance()->start([self, search, source, listing, what, answers, at]() {
                    const mfb_pq::BarsReply reply = mfb_pq::read_bars(source, *answers, listing, search->query, at);
                    int retry_after_s = 0;
                    for (const mfb_pq::Answer& one : std::as_const(*answers))
                        retry_after_s = std::max(retry_after_s, one.retry_after_s);
                    QMetaObject::invokeMethod(
                        QCoreApplication::instance(),
                        [self, search, source, what, reply, retry_after_s]() {
                            if (self)
                                self->on_bars_read(search, source, what, reply, retry_after_s);
                        },
                        Qt::QueuedConnection);
                });
            });
        }
        return;
    }
    search->answer({}, {});
}

void MarketFallback::on_bars_read(const std::shared_ptr<BarsSearch>& search, MarketSource source, const QString& what,
                                  const mfb_pq::BarsReply& reply, int retry_after_s) {
    note(source, reply.outcome, reply.problem, what, retry_after_s);
    if (reply.outcome == mfb_pq::Outcome::Found) {
        QuoteData last;
        last.price = reply.bars.last().as_traded().close;
        const QuoteData have = env_.known(search->query.symbol);
        const bool fits = fallback_rules::judge(have, last) != fallback_rules::Verdict::OtherInstrument;
        if (fits) {
            search->answer(reply.bars, QLatin1String(market_source_info(source).name));
            return;
        }
        LOG_WARN_RL(kMktFallbackTag, QStringLiteral("odd|") + mfb_key(source, what), 10 * 60'000,
                    logf("Price history not used, it does not fit the last price",
                         {{"source", QLatin1String(market_source_info(source).key)},
                          {"symbol", search->query.symbol},
                          {"close", last.price},
                          {"last", have.price}}));
    }
    next_bars(search);
}

void MarketFallback::send(const QString& url, const QPair<QByteArray, QByteArray>& header,
                          std::function<void(const mfb_pq::Answer&)> done) {
    if (out_ >= kAtOnce) {
        turn_.enqueue([this, url, header, done = std::move(done)]() { send(url, header, done); });
        return;
    }
    ++out_;
    const auto open = std::make_shared<bool>(true);
    const auto close = [this, open, done = std::move(done)](const mfb_pq::Answer& a) {
        if (!std::exchange(*open, false))
            return; // too late
        --out_;
        done(a);
        while (out_ < kAtOnce && !turn_.isEmpty())
            turn_.dequeue()();
    };
    QTimer::singleShot(timing_.request_ms, this, [close]() {
        mfb_pq::Answer none;
        none.error = MarketFallback::tr("It did not answer in time");
        close(none);
    });
    env_.get(url, header, [self = QPointer<MarketFallback>(this), close](const mfb_pq::Answer& a) {
        if (self)
            close(a);
    });
}

void MarketFallback::note(MarketSource source, mfb_pq::Outcome outcome, const QString& problem, const QString& what,
                          int retry_after_s) {
    Provider& p = providers_[static_cast<int>(source)];
    const qint64 ms = now().toMSecsSinceEpoch();
    qint64 rest_ms = 0;
    switch (outcome) {
        case mfb_pq::Outcome::Found:
            p.failures = 0;
            break;
        case mfb_pq::Outcome::Nothing:
            p.failures = 0;
            unknown_until_.insert(mfb_key(source, what), ms + mfb_kUnknownMs);
            break;
        case mfb_pq::Outcome::NotInPlan:
            unknown_until_.insert(mfb_key(source, what), ms + mfb_kNotInPlanMs);
            break;
        case mfb_pq::Outcome::KeyRefused:
            p.refused = true;
            break;
        case mfb_pq::Outcome::Busy: // of the minute, or of the day: longer each time
            rest_ms = std::min(mfb_kLongestRestMs, mfb_kRestMs << std::min(p.failures++, 6));
            rest_ms = std::max(rest_ms, std::min<qint64>(retry_after_s * 1000LL, 24 * mfb_kLongestRestMs));
            break;
        case mfb_pq::Outcome::Failed:
            if (++p.failures >= mfb_kFailuresToRest)
                rest_ms = mfb_kRestMs;
            break;
    }
    if (rest_ms > 0)
        p.budget.pause_until(ms + rest_ms);
    // A symbol it does not know says nothing about the provider.
    const mfb_pq::Outcome shown = outcome == mfb_pq::Outcome::Nothing ? mfb_pq::Outcome::Found : outcome;
    const bool changed = !p.state.asked_at.isValid() || p.state.outcome != shown;
    p.state.outcome = shown;
    p.state.problem = shown == mfb_pq::Outcome::Found ? QString() : log_scrub(problem.simplified()).left(200);
    p.state.asked_at = now();
    p.state.rests_until = rest_ms > 0 ? now().addMSecs(rest_ms) : QDateTime();
    if (!changed)
        return;
    const auto line = logf("Stand-in for Yahoo Finance", {{"source", QLatin1String(market_source_info(source).key)},
                                                          {"state", QLatin1String(mfb_outcome_name(shown))},
                                                          {"said", p.state.problem}});
    if (shown == mfb_pq::Outcome::Found)
        LOG_INFO(kMktFallbackTag, line);
    else
        LOG_WARN(kMktFallbackTag, line);
    emit states_changed();
}

QVector<MarketFallback::SourceState> MarketFallback::states() const {
    QVector<SourceState> out;
    for (const MarketSourceChoice& c : market_source_choices(env_.setting())) {
        const auto p = providers_.constFind(static_cast<int>(c.id));
        SourceState s = p == providers_.cend() ? SourceState{} : p->state;
        s.id = c.id;
        s.on = c.on;
        s.ready = c.id == MarketSource::Broker ? !feeds_.isEmpty() : !env_.key(c.id).trimmed().isEmpty();
        out.append(s);
    }
    return out;
}

} // namespace fincept::services
