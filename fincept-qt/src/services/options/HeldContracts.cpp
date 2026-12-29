#include "services/options/HeldContracts.h"

#include "core/market/MarketSessions.h"
#include "datahub/DataHub.h"
#include "datahub/DataHubMetaTypes.h"
#include "services/options/OptionChainService.h"
#include "trading/AccountManager.h"
#include "trading/BrokerRegistry.h"
#include "trading/BrokerTopic.h"
#include "trading/PaperMarkService.h"
#include "trading/PaperTrading.h"
#include "trading/UnifiedTrading.h"
#include "trading/instruments/InstrumentNormalize.h"
#include "trading/instruments/InstrumentService.h"

#include <QTimeZone>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::services::options {

namespace {

constexpr int kHeldPriceMs = 500;

QDateTime held_session_close(const QDate& day) {
    const auto* mcx = core::market::venue_by_code(QStringLiteral("MCX"));
    return mcx ? core::market::day_schedule(*mcx, day).close_utc : QDateTime();
}

/// The time a price that came at `at` is from: that moment while its exchange trades, else the end of its last
/// session. Over a weekend an option has the time left it had on Friday when its price was made.
QDateTime held_price_time(const QString& venue_code, const QDateTime& at) {
    const auto* venue = core::market::venue_by_code(venue_code);
    if (!venue)
        return at;
    QDate day = core::market::trading_date(*venue, at);
    for (int i = 0; i < 21; ++i, day = day.addDays(-1)) {
        const auto session = core::market::day_schedule(*venue, day);
        if (!session.trading || at < session.open_utc)
            continue;
        return at < session.close_utc ? at : session.close_utc;
    }
    return at;
}

held::Row held_row(const QString& account, const QString& account_id, const QString& symbol, const QString& exchange,
                   const QString& currency) {
    held::Row row;
    row.account = account;
    row.account_id = account_id;
    row.symbol = symbol;
    row.exchange = exchange;
    row.currency = currency;
    return row;
}

/// The future an option on one is exercised into: the first that does not end before it.
QString held_future_symbol(const QString& broker_id, const trading::ContractParts& option, const QString& exchange) {
    const auto& instruments = trading::InstrumentService::instance();
    for (const QString& expiry : instruments.list_expiries(broker_id, option.underlying, exchange)) {
        if (trading::norm::expiry_date(expiry) < option.expiry)
            continue;
        const auto listed = instruments.find_options_for_underlying(broker_id, option.underlying, expiry, exchange);
        if (!listed.isEmpty() && listed.last().instrument_type == trading::InstrumentType::FUT) // futures come last
            return listed.last().canonical_topic_id();
    }
    return {};
}

} // namespace

HeldContracts::HeldContracts(QObject* parent) : QObject(parent) {
    price_timer_.setSingleShot(true);
    price_timer_.setInterval(kHeldPriceMs);
    connect(&price_timer_, &QTimer::timeout, this, &HeldContracts::prices_changed);
    auto& paper = trading::PaperMarkService::instance();
    connect(&paper, &trading::PaperMarkService::portfolio_changed, this, &HeldContracts::read_paper);
    connect(&paper, &trading::PaperMarkService::prices_marked, this, &HeldContracts::read_paper);
}

HeldContracts::~HeldContracts() {
    stop();
}

void HeldContracts::start(Kind kind) {
    stop();
    kind_ = kind;
    running_ = true;
    for (const trading::BrokerAccount& account : trading::AccountManager::instance().active_accounts()) {
        const auto* broker = trading::BrokerRegistry::instance().get(account.broker_id);
        if (!broker)
            continue;
        Source source;
        source.account_id = account.account_id;
        source.broker_id = account.broker_id;
        source.name = account.display_name;
        source.currency = broker->profile().currency;
        const bool brokers_paper = trading::UnifiedTrading::instance().uses_native_paper(account.account_id);
        if (brokers_paper == (kind == Kind::Paper))
            add_source(source);
        if (kind == Kind::Paper && !brokers_paper && !account.paper_portfolio_id.isEmpty()) {
            source.portfolio_id = account.paper_portfolio_id;
            sources_.append(source);
            read_paper(source.portfolio_id);
        }
    }
    rebuild();
}

void HeldContracts::stop() {
    if (!running_)
        return;
    running_ = false;
    price_timer_.stop();
    datahub::DataHub::instance().unsubscribe(this);
    sources_.clear();
    rows_.clear();
    contracts_.clear();
    underlying_topics_.clear();
    underlying_accounts_.clear();
    underlying_venues_.clear();
    quote_topics_.clear();
    quotes_.clear();
    told_.clear();
}

void HeldContracts::refresh() {
    auto& hub = datahub::DataHub::instance();
    for (const Source& s : std::as_const(sources_)) {
        if (!s.portfolio_id.isEmpty()) {
            read_paper(s.portfolio_id);
            continue;
        }
        for (const char* channel : {"positions", "holdings"})
            hub.request(trading::broker_topic(s.broker_id, s.account_id, QLatin1String(channel)), /*force=*/true);
    }
}

bool HeldContracts::answered() const {
    return std::all_of(sources_.cbegin(), sources_.cend(),
                       [](const Source& s) { return s.has_positions || !s.problem.isEmpty(); });
}

QStringList HeldContracts::problems() const {
    QStringList out;
    for (const Source& s : sources_) {
        if (!s.problem.isEmpty())
            out << s.name + QStringLiteral(": ") + s.problem;
        else if (!s.portfolio_id.isEmpty() &&
                 std::any_of(rows_.cbegin(), rows_.cend(), [&s](const auto& p) { return p.book == s.name; }) &&
                 trading::AccountManager::instance().connection_state(s.account_id) !=
                     trading::ConnectionState::Connected)
            out << tr("%1: not signed in to its broker, so its prices stand still and there are no Greeks").arg(s.name);
    }
    return out;
}

void HeldContracts::add_source(Source source) {
    const QString id = source.account_id;
    sources_.append(source);
    const auto update = [this, id](const std::function<void(Source&)>& change) {
        for (Source& s : sources_)
            if (s.account_id == id && s.portfolio_id.isEmpty())
                change(s);
        rebuild();
    };
    auto& hub = datahub::DataHub::instance();
    const QString positions = trading::broker_topic(source.broker_id, id, QStringLiteral("positions"));
    hub.subscribe<QVector<trading::BrokerPosition>>(
        this, positions, [update](const QVector<trading::BrokerPosition>& list) {
            update([&list](Source& s) {
                s.positions.clear();
                s.has_positions = true;
                s.problem.clear();
                for (const trading::BrokerPosition& p : list) {
                    held::Row row = held_row(s.name, s.account_id, p.symbol, p.exchange, s.currency);
                    row.product = p.product_type;
                    row.quantity = trading::signed_quantity(p);
                    row.multiplier = p.multiplier;
                    row.entry = p.avg_price;
                    row.last = p.ltp;
                    s.positions.append(row);
                }
            });
        });
    hub.subscribe_errors(this, positions, [update](const QString& error) {
        update([&error](Source& s) { s.problem = error; }); // what was known stays
    });
    hub.subscribe<QVector<trading::BrokerHolding>>(
        this, trading::broker_topic(source.broker_id, id, QStringLiteral("holdings")),
        [update](const QVector<trading::BrokerHolding>& list) {
            update([&list](Source& s) {
                s.holdings.clear();
                for (const trading::BrokerHolding& h : list) {
                    held::Row row = held_row(s.name, s.account_id, h.symbol, h.exchange, s.currency);
                    row.product = tr("holding");
                    row.quantity = h.quantity;
                    row.entry = h.avg_price;
                    row.last = h.ltp;
                    s.holdings.append(row);
                }
            });
        });
}

void HeldContracts::read_paper(const QString& portfolio_id) {
    if (!running_)
        return;
    bool mine = false;
    for (Source& s : sources_) {
        if (s.portfolio_id != portfolio_id)
            continue;
        mine = true;
        s.positions.clear();
        s.has_positions = true;
        for (const trading::PtPosition& p : trading::pt_get_positions(portfolio_id)) {
            held::Row row = held_row(s.name, s.account_id, p.symbol, p.exchange, s.currency);
            row.product = p.product;
            row.quantity = p.side == QLatin1String("short") ? -std::abs(p.quantity) : std::abs(p.quantity);
            row.entry = p.entry_price;
            row.last = p.current_price;
            s.positions.append(row);
        }
    }
    if (mine)
        rebuild();
}

void HeldContracts::rebuild() {
    QVector<book::BookPosition> rows;
    QHash<QString, Contract> contracts;
    QHash<QString, QString> underlying_topics, underlying_accounts, underlying_venues;
    auto& chains = OptionChainService::instance();
    for (const Source& s : std::as_const(sources_)) {
        const auto topic = [&s](const QString& symbol) {
            return trading::broker_topic(s.broker_id, s.account_id, QStringLiteral("quote"), symbol);
        };
        QSet<QString> held_on; // underlyings of this account's contracts
        for (held::Row row : s.positions) {
            const auto parts = trading::contract_parts(row.symbol);
            if (!parts || row.quantity == 0)
                continue;
            const bool us = parts->us_option;
            if (us)
                row.currency = QStringLiteral("USD");
            const book::BookPosition p = held::book_position(row, parts);
            rows.append(p);
            held_on.insert(p.underlying);
            Contract c;
            c.key = p.legs.first().contract;
            c.account = s.name;
            c.venue = held::venue_code(row.exchange, us);
            c.price_topic = topic(held::contract_key(row));
            c.last = row.last;
            c.future = !parts->is_option();
            c.on_future = !c.future && held::on_a_future(row.exchange);
            c.ends = held::contract_end(*parts, row.exchange, held_session_close);
            c.rate = chains.risk_free_rate_for(us ? QStringLiteral("databento") : s.broker_id);
            QString underlying;
            if (c.on_future)
                underlying = held_future_symbol(s.broker_id, *parts, row.exchange);
            else if (!held::on_a_future(row.exchange)) // a commodity has no spot price here, only futures
                underlying =
                    us ? parts->underlying : OptionChainService::underlying_symbol(s.broker_id, parts->underlying);
            if (!underlying.isEmpty()) {
                c.underlying_topic = topic(underlying);
                const QString key = book::underlying_key(p.underlying);
                if (!c.on_future && !underlying_topics.contains(key)) {
                    underlying_topics.insert(key, c.underlying_topic);
                    underlying_accounts.insert(key, s.name);
                    underlying_venues.insert(key, c.venue);
                }
            }
            contracts.insert(c.key, c);
        }
        // Shares count where they hedge a contract of the same account.
        for (const auto* list : {&s.positions, &s.holdings})
            for (const held::Row& row : *list)
                if (row.quantity != 0 && held_on.contains(row.symbol) && !trading::contract_parts(row.symbol))
                    rows.append(held::book_position(row, std::nullopt));
    }

    QSet<QString> topics(underlying_topics.cbegin(), underlying_topics.cend());
    for (const Contract& c : std::as_const(contracts)) {
        topics.insert(c.price_topic);
        if (!c.underlying_topic.isEmpty())
            topics.insert(c.underlying_topic);
    }
    auto& hub = datahub::DataHub::instance();
    for (const QString& gone : quote_topics_ - topics) {
        hub.unsubscribe(this, gone);
        quotes_.remove(gone);
    }
    const QSet<QString> fresh = topics - quote_topics_;
    quote_topics_ = topics;
    rows_ = rows;
    contracts_ = contracts;
    underlying_topics_ = underlying_topics;
    underlying_accounts_ = underlying_accounts;
    underlying_venues_ = underlying_venues;
    for (const QString& topic : fresh)
        hub.subscribe<trading::BrokerQuote>(this, topic, [this, topic](const trading::BrokerQuote& quote) {
            if (quote.ltp > 0 && quote_topics_.contains(topic)) {
                quotes_.insert(topic, quote);
                price_soon();
            }
        });
    // A broker's list comes every few seconds: the same one again is no news.
    QString now = problems().join(QLatin1Char('\n')) + QString::number(answered());
    for (const book::BookPosition& p : rows_)
        now += QStringLiteral("\n%1 %2 %3 %4")
                   .arg(p.id)
                   .arg(p.legs.first().quantity)
                   .arg(p.legs.first().entry_price)
                   .arg(p.multiplier);
    if (now == told_) {
        price_soon();
        return;
    }
    told_ = now;
    emit positions_changed();
}

void HeldContracts::price_soon() {
    if (!price_timer_.isActive())
        price_timer_.start();
}

double HeldContracts::price_of(const QString& topic) const {
    const auto quote = quotes_.constFind(topic);
    return quote == quotes_.constEnd() ? market::kNoValue : quote->ltp;
}

QDateTime HeldContracts::time_of(const QString& topic, const QString& venue) const {
    const QDateTime now = QDateTime::currentDateTimeUtc();
    const qint64 ms = quotes_.value(topic).timestamp;
    const QDateTime at = ms > 0 ? QDateTime::fromMSecsSinceEpoch(ms, QTimeZone::UTC) : now;
    return held_price_time(venue, at < now ? at : now);
}

book::MarketView HeldContracts::market() const {
    book::MarketView view;
    for (const Contract& c : contracts_) {
        const double quoted = price_of(c.price_topic);
        const double price = std::isfinite(quoted) ? quoted : c.last;
        if (c.future) {
            if (price > 0) {
                view.futures.insert(c.key, price);
                view.futures_as_of.insert(c.key, time_of(c.price_topic, c.venue));
            }
            continue;
        }
        book::ContractQuote q;
        q.price = price > 0 ? price : market::kNoValue;
        q.as_of = time_of(c.price_topic, c.venue);
        q.underlying = c.underlying_topic.isEmpty() ? market::kNoValue : price_of(c.underlying_topic);
        q.rate = c.rate;
        q.carry = c.on_future ? c.rate : 0.0;
        q.ends = c.ends;
        q.source = c.account;
        view.contracts.insert(c.key, q);
    }
    for (auto it = underlying_topics_.cbegin(); it != underlying_topics_.cend(); ++it) {
        book::UnderlyingQuote q;
        q.spot = price_of(it.value());
        q.as_of = time_of(it.value(), underlying_venues_.value(it.key()));
        q.source = underlying_accounts_.value(it.key());
        view.underlyings.insert(it.key(), q);
    }
    return view;
}

} // namespace fincept::services::options
