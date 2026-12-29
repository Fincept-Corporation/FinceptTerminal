#include "services/trade_journal/TradeJournalService.h"

#include "core/events/EventBus.h"
#include "core/logging/Logger.h"
#include "storage/repositories/SentOrderRepository.h"
#include "storage/repositories/SettingsRepository.h"
#include "storage/repositories/TradeJournalRepository.h"
#include "trading/AccountManager.h"
#include "trading/BrokerRegistry.h"
#include "trading/OrderWatch.h"
#include "trading/PaperTrading.h"
#include "trading/charges/BrokeragePlans.h"
#include "trading/instruments/InstrumentService.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QPointer>
#include <QtConcurrent/QtConcurrent>

#include <algorithm>
#include <exception>
#include <iterator>
#include <utility>

namespace fincept::services {

namespace {

constexpr const char* kTjsTag = "TradeJournal";
constexpr int kTjsReviewMs = 30 * 60 * 1000;
constexpr int kTjsSignInDelayMs = 3'000;
constexpr int kTjsFillDelayMs = 4'000;   // the fills of one order come within seconds of each other
constexpr int kTjsRetryDelayMs = 20'000; // some brokers list an execution later than the order's state
constexpr int kTjsRetries = 3;
constexpr int kTjsAtOnce = 2;
constexpr int kTjsPaperDelayMs = 500;
constexpr qint64 kTjsDayMs = 86'400'000;
constexpr qint64 kTjsSendingMs =
    10LL * 60'000; // orders are kept when the broker has answered, not in the order of sending

QString tjs_read_at_key() {
    return QStringLiteral("trade_journal/read_at");
}
QString tjs_sizes_key() {
    return QStringLiteral("trade_journal/contract_sizes");
}

QString tjs_size_key(const QString& account_id, const QString& exchange, const QString& underlying) {
    return account_id + QLatin1Char('|') + exchange + QLatin1Char('|') + underlying;
}
QString tjs_size_key(const journal::Fill& fill) {
    return tjs_size_key(fill.account_id, fill.exchange, journal::underlying_of(fill.symbol));
}

/// Numbers by name, as they are kept in the settings.
QHash<QString, double> tjs_read_numbers(const QString& key) {
    QHash<QString, double> out;
    const auto stored = SettingsRepository::instance().get(key);
    const QJsonObject o = QJsonDocument::fromJson(stored.is_ok() ? stored.value().toUtf8() : QByteArray()).object();
    for (auto it = o.constBegin(); it != o.constEnd(); ++it)
        out.insert(it.key(), it.value().toDouble());
    return out;
}
Result<void> tjs_write_numbers(const QString& key, const QHash<QString, double>& numbers) {
    QJsonObject o;
    for (auto it = numbers.cbegin(); it != numbers.cend(); ++it)
        o.insert(it.key(), it.value());
    return SettingsRepository::instance().set(key, QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact)),
                                              QStringLiteral("trade_journal"));
}

/// The paper engine's rows of one portfolio, as read on the GUI thread.
struct TjsPaperRows {
    trading::PtPortfolio portfolio;
    QVector<trading::PtTrade> trades;
    QHash<QString, trading::PtOrder> orders;
};

QVector<TjsPaperRows> tjs_read_paper(QString& problem) {
    QVector<TjsPaperRows> out;
    try {
        for (const trading::PtPortfolio& portfolio : trading::pt_list_portfolios()) {
            TjsPaperRows rows{portfolio, trading::pt_get_trades(portfolio.id, -1), {}};
            if (rows.trades.isEmpty())
                continue;
            for (const trading::PtOrder& order : trading::pt_get_orders(portfolio.id))
                rows.orders.insert(order.id, order);
            out.append(rows);
        }
    } catch (const std::exception& e) {
        problem = QString::fromUtf8(e.what());
        LOG_ERROR(kTjsTag, "Paper trades could not be read: " + problem);
    }
    return out;
}

/// Brokerage plans the user entered, by broker. The settings are read on the GUI thread only.
using TjsPlans = QHash<QString, trading::charges::BrokeragePlan>;

TjsPlans tjs_plans(const QVector<journal::Fill>& fills) {
    TjsPlans out;
    QSet<QString> asked;
    for (const journal::Fill& fill : fills) {
        if (asked.contains(fill.broker_id))
            continue;
        asked.insert(fill.broker_id);
        if (const auto own = trading::charges::own_brokerage_plan(fill.broker_id))
            out.insert(fill.broker_id, *own);
    }
    return out;
}

QVector<journal::FillCost> tjs_costs(const QVector<journal::Fill>& fills, const TjsPlans& plans, qint64 now_ms) {
    return journal::fill_costs(
        fills,
        [&plans](const journal::Fill& fill) -> std::optional<trading::charges::BrokeragePlan> {
            if (const auto it = plans.constFind(fill.broker_id); it != plans.cend())
                return *it;
            if (trading::charges::is_indian_exchange(fill.exchange))
                return trading::charges::indian_plan();
            return std::nullopt;
        },
        now_ms);
}

/// What the user reads of a broker's error.
QString tjs_error_text(QString error) {
    return error.remove(QStringLiteral("[TOKEN_EXPIRED]")).trimmed();
}

QStringList tjs_by_frequency(const QHash<QString, int>& counts) {
    QStringList out = counts.keys();
    std::sort(out.begin(), out.end(), [&counts](const QString& a, const QString& b) {
        const int x = counts.value(a);
        const int y = counts.value(b);
        return x != y ? x > y : a.compare(b, Qt::CaseInsensitive) < 0;
    });
    return out;
}

} // namespace

TradeJournalService& TradeJournalService::instance() {
    static TradeJournalService s;
    return s;
}

TradeJournalService::TradeJournalService() {
    review_timer_.setInterval(kTjsReviewMs);
    review_timer_.setTimerType(Qt::VeryCoarseTimer);
    connect(&review_timer_, &QTimer::timeout, this, [this]() { read_brokers(); });
    paper_timer_.setSingleShot(true);
    paper_timer_.setInterval(kTjsPaperDelayMs);
    connect(&paper_timer_, &QTimer::timeout, this, [this]() { emit book_changed(Ledger::Paper); });
}

void TradeJournalService::start() {
    if (started_)
        return;
    started_ = true;
    const auto read_at = tjs_read_numbers(tjs_read_at_key());
    for (auto it = read_at.cbegin(); it != read_at.cend(); ++it)
        watches_[it.key()].read_at_ms = static_cast<qint64>(it.value());

    auto& manager = trading::AccountManager::instance();
    connect(&manager, &trading::AccountManager::connection_state_changed, this,
            [this](const QString& account_id, trading::ConnectionState state) {
                if (state == trading::ConnectionState::Connected)
                    read_later(account_id, kTjsSignInDelayMs);
                emit recording_changed();
            });
    connect(&manager, &trading::AccountManager::account_removed, this, [this](const QString& account_id) {
        watches_.remove(account_id);
        due_.remove(account_id);
        emit recording_changed();
    });
    connect(&trading::OrderWatch::instance(), &trading::OrderWatch::order_changed, this,
            &TradeJournalService::on_order);
    // Published on whichever thread filled the order.
    EventBus::instance().subscribe(this, QStringLiteral("paper_trading.order_filled"), [this](const QVariantMap&) {
        QMetaObject::invokeMethod(this, [this]() { paper_timer_.start(); }, Qt::QueuedConnection);
    });
    review_timer_.start();
    read_brokers();
}

// ── Recording ────────────────────────────────────────────────────────────────

QVector<TradeJournalService::AccountState> TradeJournalService::accounts() const {
    QVector<AccountState> out;
    for (const trading::BrokerAccount& account : trading::AccountManager::instance().list_accounts()) {
        const Watch watch = watches_.value(account.account_id);
        const trading::IBroker* broker = trading::BrokerRegistry::instance().get(account.broker_id);
        out.append(
            {account.account_id, account.display_name, broker ? broker->profile().display_name : account.broker_id,
             account.state == trading::ConnectionState::Connected, watch.recording, watch.error, watch.read_at_ms});
    }
    return out;
}

void TradeJournalService::read_brokers(const QString& account_id) {
    for (const trading::BrokerAccount& account : trading::AccountManager::instance().list_accounts()) {
        if (account.state == trading::ConnectionState::Connected &&
            (account_id.isEmpty() || account.account_id == account_id))
            due_.insert(account.account_id);
    }
    read_due();
}

void TradeJournalService::on_order(const QString& account_id, const trading::OrderEvent& event) {
    const bool filled = event.filled_now > 0 || event.kind == trading::OrderEventKind::Filled;
    if (!filled)
        return;
    Watch& watch = watches_[account_id];
    if (watch.recording == Recording::NotOffered)
        return;
    watch.tries = 0;
    if (!event.order.order_id.isEmpty())
        watch.announced.insert(event.order.order_id,
                               event.order.filled_qty > 0 ? event.order.filled_qty : event.order.quantity);
    read_later(account_id, kTjsFillDelayMs);
}

void TradeJournalService::read_later(const QString& account_id, int delay_ms) {
    due_.insert(account_id);
    QTimer::singleShot(delay_ms, this, &TradeJournalService::read_due);
}

void TradeJournalService::read_due() {
    const QSet<QString> due = due_;
    for (const QString& account_id : due) {
        if (reading_ >= kTjsAtOnce)
            return; // the next one when one of these is done
        due_.remove(account_id);
        read(account_id);
    }
}

void TradeJournalService::read(const QString& account_id) {
    auto& manager = trading::AccountManager::instance();
    const trading::BrokerAccount account = manager.get_account(account_id);
    trading::IBroker* broker = trading::BrokerRegistry::instance().get(account.broker_id);
    if (!broker || account.state != trading::ConnectionState::Connected)
        return;
    Watch& watch = watches_[account_id];
    if (watch.recording == Recording::NotOffered)
        return;
    if (watch.reading) {
        watch.again = true;
        return;
    }
    QString unreadable;
    const trading::BrokerCredentials credentials = manager.load_credentials(account_id, &unreadable);
    if (!unreadable.isEmpty()) {
        set_recording(account_id, Recording::Failed, unreadable);
        return;
    }
    watch.reading = true;
    ++reading_;
    const journal::FillOwner owner{account_id, account.display_name, account.broker_id,
                                   broker->is_paper_environment(credentials), broker->profile().currency};
    QPointer<TradeJournalService> self = this;
    (void)QtConcurrent::run([self, broker, credentials, owner]() {
        const auto answer = broker->get_fills(credentials); // the brokers live as long as the terminal
        QVector<journal::Fill> fills;
        if (answer.success && answer.data) {
            auto& lists = trading::InstrumentService::instance();
            if (lists.has_list(owner.broker_id))
                lists.load_from_db_worker(owner.broker_id);
            fills = journal::fills_of_broker(
                *answer.data, owner, [broker](const QString& word) { return broker->product_from_wire(word); },
                [&lists, &owner](const QString& symbol, const QString& exchange) -> double {
                    const auto listing = lists.find(symbol, exchange, owner.broker_id);
                    return listing ? listing->lot_size : 0;
                },
                QDateTime::currentMSecsSinceEpoch());
        }
        const bool success = answer.success;
        const QString error = answer.error;
        const QString account_id = owner.account_id;
        QMetaObject::invokeMethod(
            self,
            [self, account_id, success, error, fills]() {
                if (self)
                    self->on_read(account_id, success, error, fills);
            },
            Qt::QueuedConnection);
    });
}

void TradeJournalService::on_read(const QString& account_id, bool success, const QString& error,
                                  const QVector<journal::Fill>& listed) {
    --reading_;
    Watch& watch = watches_[account_id]; // not used after a signal: whoever hears it may add another
    watch.reading = false;
    if (std::exchange(watch.again, false))
        due_.insert(account_id);
    if (!success) {
        // IBroker::get_fills() of a broker that has none.
        const bool none = error.contains(QLatin1String("does not list executions"));
        if (!none)
            LOG_WARN(kTjsTag,
                     logf("Executions could not be read", {{"account", log_mask(account_id)}, {"error", error}}));
        set_recording(account_id, none ? Recording::NotOffered : Recording::Failed, tjs_error_text(error));
    } else if (const auto added = add_fills(listed); added.is_err()) {
        set_recording(account_id, Recording::Failed, QString::fromStdString(added.error()));
    } else {
        if (added.value() > 0)
            LOG_INFO(kTjsTag,
                     logf("Executions recorded", {{"account", log_mask(account_id)}, {"count", added.value()}}));
        look_for_announced(account_id, listed);
        watches_[account_id].read_at_ms = QDateTime::currentMSecsSinceEpoch();
        QHash<QString, double> times;
        for (auto it = watches_.cbegin(); it != watches_.cend(); ++it) {
            if (it->read_at_ms > 0)
                times.insert(it.key(), static_cast<double>(it->read_at_ms));
        }
        tjs_write_numbers(tjs_read_at_key(), times);
        set_recording(account_id, Recording::Works, {});
    }
    read_due();
}

void TradeJournalService::look_for_announced(const QString& account_id, const QVector<journal::Fill>& listed) {
    Watch& watch = watches_[account_id];
    QHash<QString, double> there;
    for (const journal::Fill& fill : listed)
        there[fill.order_id] += fill.quantity;
    watch.announced.removeIf(
        [&there](QHash<QString, double>::iterator it) { return there.value(it.key()) >= it.value() - 1e-9; });
    if (watch.announced.isEmpty())
        return;
    if (++watch.tries <= kTjsRetries) {
        read_later(account_id, kTjsRetryDelayMs);
        return;
    }
    LOG_WARN(kTjsTag, logf("Filled orders are missing from the broker's executions",
                           {{"account", log_mask(account_id)}, {"orders", watch.announced.size()}}));
    watch.announced.clear();
}

void TradeJournalService::set_recording(const QString& account_id, Recording recording, const QString& error) {
    Watch& watch = watches_[account_id];
    watch.recording = recording;
    watch.error = error;
    emit recording_changed();
}

// ── Storage ──────────────────────────────────────────────────────────────────

bool TradeJournalService::load() {
    if (loaded_)
        return true;
    auto& repo = TradeJournalRepository::instance();
    const auto notes = repo.notes();
    if (notes.is_err()) {
        storage_problem_ = QString::fromStdString(notes.error());
        return false;
    }
    fills_.clear();
    newest_id_ = 0;
    if (!load_new())
        return false;
    notes_ = notes.value();
    own_sizes_ = tjs_read_numbers(tjs_sizes_key());
    loaded_ = repo.available();
    return true;
}

bool TradeJournalService::load_new() {
    const auto rows = TradeJournalRepository::instance().fills(newest_id_);
    if (rows.is_err()) {
        storage_problem_ = QString::fromStdString(rows.error());
        return false;
    }
    storage_problem_.clear();
    for (const journal::Fill& fill : rows.value()) {
        newest_id_ = std::max(newest_id_, fill.id);
        fills_.append(fill);
    }
    if (!rows.value().isEmpty())
        std::stable_sort(fills_.begin(), fills_.end(),
                         [](const journal::Fill& a, const journal::Fill& b) { return a.time_ms < b.time_ms; });
    return true;
}

QVector<journal::Fill> TradeJournalService::of_account(const QString& account_id) const {
    QVector<journal::Fill> out;
    std::copy_if(fills_.cbegin(), fills_.cend(), std::back_inserter(out),
                 [&account_id](const journal::Fill& f) { return f.account_id == account_id; });
    return out;
}

journal::NewFills TradeJournalService::compare(const QString& account_id, const QVector<journal::Fill>& fills) {
    load();
    return journal::fills_to_add(of_account(account_id), fills);
}

void TradeJournalService::add_known_sizes(QVector<journal::Fill>& fills) const {
    QSet<QString> exchanges; // of those that lack it
    for (journal::Fill& fill : fills) {
        if (!own_sizes_.isEmpty())
            fill.multiplier = own_sizes_.value(tjs_size_key(fill), fill.multiplier);
        if (!(fill.multiplier > 0))
            exchanges.insert(fill.exchange);
    }
    if (exchanges.isEmpty())
        return;
    QHash<QString, double> sizes;
    for (const journal::Fill& fill : fills_) {
        if (fill.multiplier > 0 && exchanges.contains(fill.exchange) && fill.account_id == fills.first().account_id)
            sizes.insert(tjs_size_key(fill), fill.multiplier);
    }
    for (journal::Fill& fill : fills) {
        if (!(fill.multiplier > 0))
            fill.multiplier = sizes.value(tjs_size_key(fill), 0);
    }
}

Result<void> TradeJournalService::learn_sizes(const QVector<journal::Fill>& listed) {
    QHash<QString, double> sizes;
    for (const journal::Fill& fill : listed) {
        if (fill.multiplier > 0)
            sizes.insert(fill.key, fill.multiplier);
    }
    QMap<double, QVector<qint64>> learned;
    QVector<journal::Fill> touched;
    for (journal::Fill& fill : fills_) {
        if (fill.multiplier > 0 || fill.account_id != listed.first().account_id)
            continue;
        if (const double size = sizes.value(fill.key, 0); size > 0) {
            fill.multiplier = size;
            learned[size].append(fill.id);
            touched.append(fill);
        }
    }
    for (auto it = learned.cbegin(); it != learned.cend(); ++it) {
        if (const auto done = TradeJournalRepository::instance().set_multiplier(it.value(), it.key()); done.is_err())
            return done;
    }
    if (!touched.isEmpty())
        changed(touched);
    return Result<void>::ok();
}

Result<int> TradeJournalService::add_fills(const QVector<journal::Fill>& fills) {
    if (fills.isEmpty())
        return Result<int>::ok(0);
    if (!load())
        return Result<int>::err(storage_problem_.toStdString());
    if (const auto learned = learn_sizes(fills); learned.is_err())
        return Result<int>::err(learned.error());
    journal::NewFills found = compare(fills.first().account_id, fills);
    if (found.fresh.isEmpty())
        return Result<int>::ok(0);
    add_known_sizes(found.fresh);
    if (const auto written = TradeJournalRepository::instance().add_fills(found.fresh); written.is_err())
        return Result<int>::err(written.error());
    if (!loaded_ ? !load() : !load_new())
        return Result<int>::err(storage_problem_.toStdString());
    changed(found.fresh);
    return Result<int>::ok(static_cast<int>(found.fresh.size()));
}

Result<void> TradeJournalService::remove_fills(const QVector<journal::Fill>& fills) {
    QVector<qint64> ids;
    QSet<qint64> gone;
    for (const journal::Fill& fill : fills) {
        if (fill.id > 0 && fill.source != journal::kFromBroker) {
            ids.append(fill.id);
            gone.insert(fill.id);
        }
    }
    if (const auto done = TradeJournalRepository::instance().remove_fills(ids); done.is_err())
        return done;
    fills_.removeIf([&gone](const journal::Fill& f) { return gone.contains(f.id); });
    changed(fills);
    return Result<void>::ok();
}

QVector<TradeJournalService::Import> TradeJournalService::imports() const {
    QHash<QString, Import> found;
    for (const journal::Fill& fill : fills_) {
        if (!fill.source.startsWith(journal::kFromFile))
            continue;
        Import& import = found[fill.source];
        import.source = fill.source;
        import.account_name = fill.account_name;
        import.at_ms = fill.source.mid(journal::kFromFile.size()).toLongLong();
        ++import.fills;
    }
    QVector<Import> out(found.cbegin(), found.cend());
    std::sort(out.begin(), out.end(), [](const Import& a, const Import& b) { return a.at_ms > b.at_ms; });
    return out;
}

Result<void> TradeJournalService::remove_import(const QString& source) {
    QVector<journal::Fill> of_it;
    std::copy_if(fills_.cbegin(), fills_.cend(), std::back_inserter(of_it),
                 [&source](const journal::Fill& f) { return f.source == source; });
    return remove_fills(of_it);
}

Result<void> TradeJournalService::set_contract_size(const QString& account_id, const QString& exchange,
                                                    const QString& underlying, double value) {
    QVector<qint64> ids;
    QVector<journal::Fill> touched;
    for (journal::Fill& fill : fills_) {
        if (fill.account_id == account_id && fill.exchange == exchange && fill.symbol.startsWith(underlying) &&
            journal::underlying_of(fill.symbol) == underlying) {
            ids.append(fill.id);
            touched.append(fill);
        }
    }
    own_sizes_.insert(tjs_size_key(account_id, exchange, underlying), value);
    if (const auto kept = tjs_write_numbers(tjs_sizes_key(), own_sizes_); kept.is_err())
        return kept;
    if (const auto done = TradeJournalRepository::instance().set_multiplier(ids, value); done.is_err())
        return done;
    const QSet<qint64> all(ids.cbegin(), ids.cend());
    for (journal::Fill& fill : fills_) {
        if (all.contains(fill.id))
            fill.multiplier = value;
    }
    changed(touched);
    return Result<void>::ok();
}

void TradeJournalService::changed(const QVector<journal::Fill>& fills) {
    const auto paper = [](const journal::Fill& f) { return f.paper; };
    if (!std::all_of(fills.cbegin(), fills.cend(), paper))
        emit book_changed(Ledger::Live);
    if (std::any_of(fills.cbegin(), fills.cend(), paper))
        emit book_changed(Ledger::Paper);
    QSet<QString> accounts;
    for (const journal::Fill& fill : fills)
        accounts.insert(fill.account_id);
    for (const QString& account_id : std::as_const(accounts))
        emit fills_changed(account_id);
}

void TradeJournalService::brokerage_changed() {
    load();
    changed(fills_);
}

// ── Notes ────────────────────────────────────────────────────────────────────

Result<void> TradeJournalService::save_note(const journal::Trade& trade, const journal::Note& note) {
    if (!load())
        return Result<void>::err(storage_problem_.toStdString());
    const QString key = trade.note_key.isEmpty() ? trade.key : trade.note_key;
    if (const auto saved = TradeJournalRepository::instance().save_note(trade.account_id, key, note); saved.is_err())
        return saved;
    if (note.is_empty())
        notes_.remove({trade.account_id, key});
    else
        notes_.insert({trade.account_id, key}, note);
    emit book_changed(trade.paper ? Ledger::Paper : Ledger::Live);
    return Result<void>::ok();
}

QStringList TradeJournalService::setups() const {
    QHash<QString, int> counts;
    for (const journal::Note& note : notes_) {
        if (!note.setup.isEmpty())
            ++counts[note.setup];
    }
    return tjs_by_frequency(counts);
}

QStringList TradeJournalService::tags() const {
    QHash<QString, int> counts;
    for (const journal::Note& note : notes_) {
        for (const QString& tag : note.tags)
            ++counts[tag];
    }
    return tjs_by_frequency(counts);
}

// ── Books ────────────────────────────────────────────────────────────────────

TradeJournalService::AccountFills TradeJournalService::fills_since(const QString& account_id, qint64 since_ms) {
    load();
    // What an order costs depends on its whole day: one cap for all of its fills, and another tax when
    // the shares were sold again.
    const auto from = std::lower_bound(fills_.cbegin(), fills_.cend(), since_ms - kTjsDayMs,
                                       [](const journal::Fill& f, qint64 time_ms) { return f.time_ms < time_ms; });
    QVector<journal::Fill> days;
    std::copy_if(from, fills_.cend(), std::back_inserter(days),
                 [&account_id](const journal::Fill& f) { return f.account_id == account_id; });
    const auto costs = tjs_costs(days, tjs_plans(days), QDateTime::currentMSecsSinceEpoch());
    AccountFills out;
    for (qsizetype i = days.size() - 1; i >= 0 && days[i].time_ms >= since_ms; --i) {
        out.fills.append(days[i]);
        out.costs.append(costs[i]);
    }
    return out;
}

void TradeJournalService::request(Ledger ledger) {
    load();
    const bool paper = ledger == Ledger::Paper;
    QString problem = storage_problem_;
    const QVector<TjsPaperRows> engine = paper ? tjs_read_paper(problem) : QVector<TjsPaperRows>{};
    QVector<journal::Fill> recorded;
    std::copy_if(fills_.cbegin(), fills_.cend(), std::back_inserter(recorded),
                 [paper](const journal::Fill& f) { return f.paper == paper; });
    if (const auto orders = SentOrderRepository::instance().since(sent_until_ms_ - kTjsSendingMs); orders.is_ok()) {
        for (const SentOrder& order : orders.value()) {
            sent_.insert({order.account_id, order.order_id},
                         {order.sent_ms, order.arrival, order.limit_price, order.stop_price});
            sent_until_ms_ = std::max(sent_until_ms_, order.sent_ms);
        }
    }

    const int number = ++asked_[index(ledger)];
    QPointer<TradeJournalService> self = this;
    (void)QtConcurrent::run([self, ledger, number, problem, engine, recorded, plans = tjs_plans(recorded), sent = sent_,
                             notes = notes_]() {
        const auto book = std::make_shared<Book>();
        book->problem = problem;
        book->fills = recorded;
        for (const TjsPaperRows& rows : engine)
            book->fills += journal::fills_of_paper(
                rows.trades, rows.orders, rows.portfolio,
                {QStringLiteral("paper:") + rows.portfolio.id, rows.portfolio.name, {}, true, rows.portfolio.currency});
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        book->costs = tjs_costs(book->fills, plans, now);
        book->slips = journal::slippages(book->fills, sent);
        book->trades = journal::build_trades(book->fills, book->costs, now);
        journal::attach_slippage(book->trades, book->fills, book->slips);
        journal::attach_notes(book->trades, book->fills, notes);
        QMetaObject::invokeMethod(
            self,
            [self, ledger, number, book]() {
                if (!self || self->asked_[index(ledger)] != number) // a newer one is on its way
                    return;
                self->books_[index(ledger)] = book;
                emit self->book_ready(ledger);
            },
            Qt::QueuedConnection);
    });
}

} // namespace fincept::services
