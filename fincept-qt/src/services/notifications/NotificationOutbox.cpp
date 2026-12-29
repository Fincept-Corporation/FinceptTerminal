#include "services/notifications/NotificationOutbox.h"

#include "core/logging/Logger.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLatin1String>
#include <QMetaObject>
#include <QPointer>
#include <QThread>

#include <algorithm>
#include <iterator>
#include <utility>

namespace fincept::notifications {

namespace {

constexpr const char* kOutboxTag = "NotificationService";

/// Waits between the attempts, in seconds.
constexpr int kOutboxWaitsS[] = {15, 60, 5 * 60, 15 * 60, 30 * 60};
static_assert(std::size(kOutboxWaitsS) == NotificationOutbox::kMaxAttempts - 1);

/// While something waits, the clock is looked at least this often: a QTimer may not count
/// the time a laptop slept.
constexpr qint64 kOutboxMaxSleepMs = 60'000;

struct OutboxName {
    int value;
    const char* name;
};
constexpr OutboxName kOutboxLevels[] = {
    {static_cast<int>(NotifLevel::Info), "info"},
    {static_cast<int>(NotifLevel::Warning), "warning"},
    {static_cast<int>(NotifLevel::Alert), "alert"},
    {static_cast<int>(NotifLevel::Critical), "critical"},
};
constexpr OutboxName kOutboxTriggers[] = {
    {static_cast<int>(NotifTrigger::Manual), "manual"},
    {static_cast<int>(NotifTrigger::PriceAlert), "price_alert"},
    {static_cast<int>(NotifTrigger::OrderFill), "order_fill"},
    {static_cast<int>(NotifTrigger::NewsAlert), "news_alert"},
    {static_cast<int>(NotifTrigger::WorkflowNode), "workflow"},
    {static_cast<int>(NotifTrigger::NewsRule), "news_rule"},
};
constexpr OutboxName kOutboxStates[] = {
    {static_cast<int>(DeliveryState::Pending), "pending"},
    {static_cast<int>(DeliveryState::Delivered), "delivered"},
    {static_cast<int>(DeliveryState::Failed), "failed"},
};

/// Names, not numbers: the stored history must survive a reordered enum.
template <typename Enum, size_t N>
QString outbox_name(const OutboxName (&names)[N], Enum value) {
    for (const OutboxName& n : names) {
        if (n.value == static_cast<int>(value))
            return QString::fromLatin1(n.name);
    }
    return {};
}

template <typename Enum, size_t N>
Enum outbox_value(const OutboxName (&names)[N], const QString& name, Enum fallback) {
    for (const OutboxName& n : names) {
        if (name == QLatin1String(n.name))
            return static_cast<Enum>(n.value);
    }
    return fallback;
}

QString outbox_time(const QDateTime& t) {
    return t.isValid() ? t.toUTC().toString(Qt::ISODateWithMs) : QString();
}

/// Local time, as the live records carry it.
QDateTime outbox_parse_time(const QJsonValue& v) {
    const QDateTime t = QDateTime::fromString(v.toString(), Qt::ISODateWithMs);
    return t.isValid() ? t.toLocalTime() : QDateTime();
}

QString outbox_key(int record_id, const QString& provider_id) {
    return QString::number(record_id) + QLatin1Char('|') + provider_id;
}

bool outbox_has_pending(const NotificationRecord& record) {
    return std::any_of(record.deliveries.cbegin(), record.deliveries.cend(),
                       [](const NotificationDelivery& d) { return d.state == DeliveryState::Pending; });
}

} // namespace

NotificationOutbox::NotificationOutbox(Environment env, QObject* parent)
    : QObject(parent), env_(std::move(env)), wake_(this), save_timer_(this) {
    wake_.setSingleShot(true);
    save_timer_.setSingleShot(true);
    connect(&wake_, &QTimer::timeout, this, &NotificationOutbox::pump);
    connect(&save_timer_, &QTimer::timeout, this, &NotificationOutbox::save_now);
    load();
}

// ── History ───────────────────────────────────────────────────────────────────

NotificationRecord NotificationOutbox::add(const NotificationRequest& request,
                                           const QVector<INotificationProvider*>& channels, bool read) {
    NotificationRecord record;
    record.id = next_id_++;
    record.request = request;
    record.read = read;
    for (const INotificationProvider* channel : channels) {
        NotificationDelivery d;
        d.provider_id = channel->provider_id();
        d.provider_name = channel->display_name();
        record.deliveries.append(d);
    }
    history_.prepend(record);
    trim();
    save_now();
    if (!record.deliveries.isEmpty() && !closed_)
        wake_.start(0);
    return record;
}

int NotificationOutbox::unread_count() const {
    return static_cast<int>(
        std::count_if(history_.cbegin(), history_.cend(), [](const NotificationRecord& r) { return !r.read; }));
}

bool NotificationOutbox::mark_read(int id) {
    for (NotificationRecord& r : history_) {
        if (r.id != id || r.read)
            continue;
        r.read = true;
        save_soon();
        return true;
    }
    return false;
}

bool NotificationOutbox::mark_all_read() {
    bool changed = false;
    for (NotificationRecord& r : history_) {
        changed = changed || !r.read;
        r.read = true;
    }
    if (changed)
        save_soon();
    return changed;
}

bool NotificationOutbox::clear() {
    const qsizetype before = history_.size();
    history_.removeIf([](const NotificationRecord& r) { return !outbox_has_pending(r); });
    if (history_.size() == before)
        return false;
    save_now();
    return true;
}

void NotificationOutbox::trim() {
    while (history_.size() > kMaxRecords) {
        // The oldest goes first, but not while one of its deliveries can still be made.
        qsizetype victim = history_.size() - 1;
        for (qsizetype i = victim; i > 0; --i) {
            if (!outbox_has_pending(history_.at(i))) {
                victim = i;
                break;
            }
        }
        history_.removeAt(victim);
    }
}

NotificationRecord* NotificationOutbox::find_record(int record_id) {
    const auto it = std::find_if(history_.begin(), history_.end(),
                                 [record_id](const NotificationRecord& r) { return r.id == record_id; });
    return it == history_.end() ? nullptr : &*it;
}

NotificationDelivery* NotificationOutbox::find_delivery(int record_id, const QString& provider_id) {
    NotificationRecord* record = find_record(record_id);
    if (!record)
        return nullptr;
    const auto it =
        std::find_if(record->deliveries.begin(), record->deliveries.end(),
                     [&provider_id](const NotificationDelivery& d) { return d.provider_id == provider_id; });
    return it == record->deliveries.end() ? nullptr : &*it;
}

// ── Storage ───────────────────────────────────────────────────────────────────

/// False while the stored history cannot be read (database not open or busy). Nothing is
/// written then: a write would replace what could not be read.
bool NotificationOutbox::load() {
    if (loaded_)
        return true;
    const Result<QString> stored = env_.load();
    if (stored.is_err())
        return false;
    loaded_ = true;
    for (NotificationRecord& r : from_json(stored.value())) {
        r.id = next_id_++; // ids are for this run only
        if (outbox_has_pending(r))
            leftovers_.insert(r.id);
        history_.append(r); // older than everything raised in this run
    }
    trim();
    if (resumed_)
        take_up_leftovers();
    return true;
}

void NotificationOutbox::save_now() {
    save_timer_.stop();
    if (!load())
        return;
    const Result<void> saved = env_.save(to_json(history_));
    const bool failing = saved.is_err();
    LOG_TRANSITION(kOutboxTag, QStringLiteral("history_save"), failing, failing ? LogLevel::Warn : LogLevel::Info,
                   failing ? logf("Notification history could not be stored; it is lost when the terminal closes",
                                  {{"error", QString::fromStdString(saved.error())}})
                           : QStringLiteral("Notification history is stored again"));
}

void NotificationOutbox::save_soon() {
    if (!closed_ && !save_timer_.isActive())
        save_timer_.start(timing_.save_delay_ms);
}

void NotificationOutbox::close() {
    if (closed_)
        return;
    closed_ = true;
    wake_.stop();
    if (save_timer_.isActive())
        save_now();
}

// ── Delivery ──────────────────────────────────────────────────────────────────

qint64 NotificationOutbox::retry_wait_s(int attempts_done, int retry_after_s) {
    const int step = std::clamp(attempts_done, 1, kMaxAttempts - 1) - 1;
    return std::max(kOutboxWaitsS[step], std::clamp(retry_after_s, 0, kMaxRetryAfterS));
}

void NotificationOutbox::resume() {
    if (resumed_ || closed_)
        return;
    resumed_ = true;
    if (load())
        take_up_leftovers();
}

void NotificationOutbox::take_up_leftovers() {
    if (leftovers_.isEmpty())
        return;
    const QSet<int> ids = std::exchange(leftovers_, {});
    const QDateTime now = QDateTime::currentDateTime();
    const QDateTime soon = now.addMSecs(timing_.resume_delay_ms);
    struct Expired {
        int record_id;
        QString provider_id;
    };
    QVector<Expired> expired;
    int waiting = 0;
    for (NotificationRecord& r : history_) {
        if (!ids.contains(r.id))
            continue;
        const bool too_old = !r.received_at.isValid() || r.received_at.secsTo(now) > kMaxLeftoverAgeS;
        for (NotificationDelivery& d : r.deliveries) {
            if (d.state != DeliveryState::Pending)
                continue;
            if (too_old) {
                expired.append({r.id, d.provider_id});
                continue;
            }
            // If its last attempt was still out when the terminal closed, nobody knows how
            // it ended: it gets one more.
            d.attempts = std::min(d.attempts, kMaxAttempts - 1);
            if (!d.next_attempt_at.isValid() || d.next_attempt_at < soon ||
                d.next_attempt_at > now.addSecs(kMaxRetryAfterS))
                d.next_attempt_at = soon;
            ++waiting;
        }
    }
    if (waiting > 0 || !expired.isEmpty())
        LOG_INFO(kOutboxTag, logf("Notifications not delivered in an earlier run",
                                  {{"to_send", waiting}, {"too_old", expired.size()}}));
    for (const Expired& e : std::as_const(expired))
        give_up(e.record_id, e.provider_id, tr("The terminal was closed before this could be sent"));
    if (waiting > 0)
        wake_.start(0);
}

void NotificationOutbox::pump() {
    if (closed_)
        return;
    struct Due {
        int record_id;
        QString provider_id;
    };
    QVector<Due> due;
    QHash<QString, int> starting;
    const QDateTime now = QDateTime::currentDateTime();
    // No wait is longer than this; a time further away means that the clock was set back.
    const QDateTime latest = now.addSecs(kMaxRetryAfterS);
    const auto due_at = [&now, &latest](const QDateTime& t) { return t.isValid() && t <= latest ? t : now; };
    qint64 sleep_ms = -1;

    // Oldest first, the order in which they were raised.
    for (qsizetype i = history_.size() - 1; i >= 0; --i) {
        const NotificationRecord& r = history_.at(i);
        if (leftovers_.contains(r.id))
            continue;
        for (const NotificationDelivery& d : r.deliveries) {
            if (d.state != DeliveryState::Pending || running_.contains(outbox_key(r.id, d.provider_id)))
                continue;
            const QDateTime at = std::max(due_at(d.next_attempt_at), due_at(hold_until_.value(d.provider_id)));
            if (at > now) {
                const qint64 left = now.msecsTo(at);
                sleep_ms = sleep_ms < 0 ? left : std::min(sleep_ms, left);
                continue;
            }
            const INotificationProvider* p = env_.provider(d.provider_id);
            const int room = p ? std::max(1, p->max_parallel()) : 1;
            int& started = starting[d.provider_id];
            if (running_per_provider_.value(d.provider_id) + started >= room)
                continue; // the next answer from this service comes back here
            ++started;
            due.append({r.id, d.provider_id});
        }
    }
    if (sleep_ms >= 0)
        wake_.start(static_cast<int>(std::clamp<qint64>(sleep_ms, 1, kOutboxMaxSleepMs)));

    // Last: an attempt may be answered, and a slot may change the history, before it returns.
    for (const Due& d : std::as_const(due))
        start_attempt(d.record_id, d.provider_id);
}

void NotificationOutbox::start_attempt(int record_id, const QString& provider_id) {
    const NotificationRecord* record = find_record(record_id);
    NotificationDelivery* d = find_delivery(record_id, provider_id);
    if (closed_ || !record || !d || d->state != DeliveryState::Pending)
        return;

    INotificationProvider* provider = env_.provider(provider_id);
    if (!provider || !provider->is_enabled()) {
        give_up(record_id, provider_id, tr("The channel was switched off before this could be sent"));
        return;
    }
    // Its stored credentials may have been unreadable at the time they were loaded.
    if (!provider->is_configured())
        provider->load_config();

    NotificationRequest request = record->request;
    if (record->received_at.secsTo(QDateTime::currentDateTime()) > kLateAfterS) {
        // Many channels show no time of their own, and an old price alert must not read
        // like a new one.
        const QDateTime raised = request.timestamp.isValid() ? request.timestamp : record->received_at;
        request.message +=
            QLatin1Char('\n') +
            tr("Sent late. This is from %1.").arg(raised.toLocalTime().toString(QStringLiteral("yyyy-MM-dd hh:mm")));
    }

    const int attempt = ++d->attempts;
    d->next_attempt_at = {};
    running_.insert(outbox_key(record_id, provider_id), attempt);
    ++running_per_provider_[provider_id];
    const NotificationDelivery copy = *d;
    save_soon();
    emit delivery_changed(record_id, copy);

    provider->send(request, [self = QPointer<NotificationOutbox>(this), record_id, provider_id,
                             attempt](const DeliveryOutcome& outcome) {
        if (!self)
            return;
        if (QThread::currentThread() != self->thread()) {
            QMetaObject::invokeMethod(
                self.data(),
                [self, record_id, provider_id, attempt, outcome]() {
                    if (self)
                        self->finish_attempt(record_id, provider_id, attempt, outcome);
                },
                Qt::QueuedConnection);
            return;
        }
        self->finish_attempt(record_id, provider_id, attempt, outcome);
    });
}

void NotificationOutbox::finish_attempt(int record_id, const QString& provider_id, int attempt,
                                        const DeliveryOutcome& outcome) {
    const auto running = running_.constFind(outbox_key(record_id, provider_id));
    if (closed_ || running == running_.cend() || running.value() != attempt)
        return; // answered twice, or after close(): the delivery stays as it was stored
    running_.erase(running);
    --running_per_provider_[provider_id];

    const QDateTime now = QDateTime::currentDateTime();
    const auto wait_ms = [this](qint64 seconds) {
        return static_cast<qint64>(static_cast<double>(seconds) * 1000.0 * timing_.retry_scale);
    };
    if (outcome.temporary && outcome.retry_after_s > 0) {
        const QDateTime until = now.addMSecs(wait_ms(std::min(outcome.retry_after_s, kMaxRetryAfterS)));
        QDateTime& hold = hold_until_[provider_id];
        if (!hold.isValid() || hold < until)
            hold = until;
    }

    // Null when the record was dropped meanwhile (a very long burst): nothing left to note.
    if (NotificationDelivery* d = find_delivery(record_id, provider_id)) {
        d->at = now;
        const QString reason = outcome.reason.isEmpty() ? tr("No reason given") : outcome.reason;
        if (outcome.delivered) {
            d->state = DeliveryState::Delivered;
            d->reason.clear();
            LOG_DEBUG(kOutboxTag, logf("Notification delivered", {{"channel", provider_id}, {"attempt", attempt}}));
        } else if (outcome.temporary && attempt < kMaxAttempts) {
            const qint64 wait_s = retry_wait_s(attempt, outcome.retry_after_s);
            d->reason = reason;
            d->next_attempt_at = now.addMSecs(wait_ms(wait_s));
            LOG_WARN_RL(
                kOutboxTag, QStringLiteral("retry|") + provider_id, 60'000,
                logf("Notification not delivered yet",
                     {{"channel", provider_id}, {"attempt", attempt}, {"retry_in_s", wait_s}, {"error", reason}}));
        } else {
            d->state = DeliveryState::Failed;
            d->reason = reason;
            LOG_WARN(kOutboxTag, logf("Notification not delivered",
                                      {{"channel", provider_id}, {"attempt", attempt}, {"error", reason}}));
        }
        const NotificationDelivery copy = *d;
        save_soon();
        emit delivery_changed(record_id, copy);
    }
    if (!closed_)
        wake_.start(0); // this service has room again, or the next attempt has a time now
}

/// Settle a pending delivery as Failed without another attempt.
void NotificationOutbox::give_up(int record_id, const QString& provider_id, const QString& reason) {
    NotificationDelivery* d = find_delivery(record_id, provider_id);
    if (!d || d->state != DeliveryState::Pending)
        return;
    d->state = DeliveryState::Failed;
    d->next_attempt_at = {};
    d->at = QDateTime::currentDateTime();
    d->reason = reason;
    LOG_WARN(kOutboxTag, logf("Notification not delivered", {{"channel", provider_id}, {"error", reason}}));
    const NotificationDelivery copy = *d;
    save_soon();
    emit delivery_changed(record_id, copy);
}

// ── JSON ──────────────────────────────────────────────────────────────────────

QString NotificationOutbox::to_json(const QVector<NotificationRecord>& records) {
    QJsonArray list;
    for (const NotificationRecord& r : records) {
        QJsonObject o;
        o[QLatin1String("title")] = r.request.title;
        o[QLatin1String("message")] = r.request.message.size() > kMaxStoredChars
                                          ? r.request.message.left(kMaxStoredChars) + QChar(0x2026)
                                          : r.request.message;
        o[QLatin1String("level")] = outbox_name(kOutboxLevels, r.request.level);
        o[QLatin1String("trigger")] = outbox_name(kOutboxTriggers, r.request.trigger);
        o[QLatin1String("raised_at")] = outbox_time(r.request.timestamp);
        o[QLatin1String("dedup_key")] = r.request.dedup_key;
        o[QLatin1String("received_at")] = outbox_time(r.received_at);
        o[QLatin1String("read")] = r.read;
        QJsonArray deliveries;
        for (const NotificationDelivery& d : r.deliveries) {
            QJsonObject x;
            x[QLatin1String("channel")] = d.provider_id;
            x[QLatin1String("name")] = d.provider_name;
            x[QLatin1String("state")] = outbox_name(kOutboxStates, d.state);
            x[QLatin1String("attempts")] = d.attempts;
            if (!d.reason.isEmpty())
                x[QLatin1String("reason")] = d.reason;
            if (d.at.isValid())
                x[QLatin1String("at")] = outbox_time(d.at);
            if (d.next_attempt_at.isValid())
                x[QLatin1String("next_attempt_at")] = outbox_time(d.next_attempt_at);
            deliveries.append(x);
        }
        if (!deliveries.isEmpty())
            o[QLatin1String("deliveries")] = deliveries;
        list.append(o);
    }
    return QString::fromUtf8(
        QJsonDocument(QJsonObject{{QStringLiteral("records"), list}}).toJson(QJsonDocument::Compact));
}

QVector<NotificationRecord> NotificationOutbox::from_json(const QString& json) {
    QVector<NotificationRecord> out;
    if (json.isEmpty())
        return out;
    const QJsonDocument doc = QJsonDocument::fromJson(json.toUtf8());
    if (!doc.isObject()) {
        LOG_WARN(kOutboxTag, "The stored notification history is unreadable; starting an empty one");
        return out;
    }
    const QJsonArray list = doc.object().value(QLatin1String("records")).toArray();
    for (const QJsonValue& v : list) {
        const QJsonObject o = v.toObject();
        NotificationRecord r;
        r.request.title = o.value(QLatin1String("title")).toString();
        r.request.message = o.value(QLatin1String("message")).toString();
        r.received_at = outbox_parse_time(o.value(QLatin1String("received_at")));
        if (!r.received_at.isValid() || (r.request.title.isEmpty() && r.request.message.isEmpty()))
            continue;
        r.request.level = outbox_value(kOutboxLevels, o.value(QLatin1String("level")).toString(), NotifLevel::Info);
        r.request.trigger =
            outbox_value(kOutboxTriggers, o.value(QLatin1String("trigger")).toString(), NotifTrigger::Manual);
        r.request.timestamp = outbox_parse_time(o.value(QLatin1String("raised_at")));
        r.request.dedup_key = o.value(QLatin1String("dedup_key")).toString();
        r.read = o.value(QLatin1String("read")).toBool();
        const QJsonArray deliveries = o.value(QLatin1String("deliveries")).toArray();
        for (const QJsonValue& dv : deliveries) {
            const QJsonObject x = dv.toObject();
            NotificationDelivery d;
            d.provider_id = x.value(QLatin1String("channel")).toString();
            if (d.provider_id.isEmpty())
                continue;
            d.provider_name = x.value(QLatin1String("name")).toString();
            d.state = outbox_value(kOutboxStates, x.value(QLatin1String("state")).toString(), DeliveryState::Failed);
            d.attempts = std::max(0, x.value(QLatin1String("attempts")).toInt());
            d.reason = x.value(QLatin1String("reason")).toString();
            d.at = outbox_parse_time(x.value(QLatin1String("at")));
            d.next_attempt_at = outbox_parse_time(x.value(QLatin1String("next_attempt_at")));
            r.deliveries.append(d);
        }
        out.append(r);
        if (out.size() == kMaxRecords)
            break;
    }
    return out;
}

} // namespace fincept::notifications
