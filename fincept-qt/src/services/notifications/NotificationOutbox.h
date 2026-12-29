#pragma once
// NotificationOutbox — the notification history, and the deliveries still owed to the user's
// external channels. NotificationService is its only user in the app; it is a class of its
// own so that the retry and restart rules can be tested without the providers, the database
// or the network (tests/tst_notification_outbox.cpp).
//
//  - A record is stored BEFORE its first delivery attempt: a notification raised just before
//    the terminal closes, or crashes, is delivered when it starts again.
//  - An attempt that failed for a temporary reason is repeated after 15 s, 1, 5, 15 and 30
//    minutes, or later if the service asked for that (at most 1 h). After six attempts, or
//    after a refusal, the delivery is Failed and keeps the reason.
//  - resume() takes up deliveries left over from an earlier run, unless they are more than a
//    day old: those become Failed, saying so.
//  - A service that said "too many requests" gets nothing more until its wait is over.
//  - Delivery is at least once: a request that timed out may have arrived, and is repeated
//    with the same NotificationRequest::dedup_key.
//
// One thread only, the owner's (the GUI thread in the app); a provider's answer that arrives
// on another thread is moved over.

#include "core/result/Result.h"
#include "services/notifications/NotificationService.h"

#include <QDateTime>
#include <QHash>
#include <QObject>
#include <QSet>
#include <QString>
#include <QTimer>
#include <QVector>

#include <functional>

namespace fincept::notifications {

class NotificationOutbox : public QObject {
    Q_OBJECT
  public:
    static constexpr int kMaxRecords = 200;
    static constexpr int kMaxAttempts = 6;
    /// Longest wait taken from a service's own "retry after".
    static constexpr int kMaxRetryAfterS = 60 * 60;
    /// Leftovers older than this are not sent any more.
    static constexpr qint64 kMaxLeftoverAgeS = 24 * 60 * 60;
    /// A message sent later than this names the time it is from.
    static constexpr int kLateAfterS = 2 * 60;
    /// Longest text stored per record (the live one is not cut): more than nearly every
    /// channel accepts.
    static constexpr int kMaxStoredChars = 4000;

    /// The outside world.
    struct Environment {
        /// The channel with this id, or nullptr. Asked again for every attempt.
        std::function<INotificationProvider*(const QString& provider_id)> provider;
        /// The stored history as save() got it; ok("") when there is none yet.
        std::function<Result<QString>()> load;
        std::function<Result<void>(const QString& json)> save;
    };

    /// Everything that waits, so that tests need not.
    struct Timing {
        double retry_scale = 1.0;     ///< 1 = the waits documented above
        int resume_delay_ms = 10'000; ///< leftovers let the start of the terminal go first
        int save_delay_ms = 250;      ///< outcomes that arrive together are stored together
    };

    explicit NotificationOutbox(Environment env, QObject* parent = nullptr);

    void set_timing(const Timing& timing) { timing_ = timing; }

    /// Add `request` to the history with one pending delivery for each of `channels`, store
    /// it, and start the first attempts from the event loop. Returns the new record.
    NotificationRecord add(const NotificationRequest& request, const QVector<INotificationProvider*>& channels,
                           bool read);

    /// Take up the deliveries an earlier run could not finish. Idempotent.
    void resume();

    /// The application is quitting: store what is not stored yet and start nothing more.
    /// A delivery whose answer is still out stays pending and is taken up next time.
    void close();

    /// Newest first.
    const QVector<NotificationRecord>& history() const { return history_; }
    int unread_count() const;
    /// Both return true when something changed.
    bool mark_read(int id);
    bool mark_all_read();
    /// Drop every record without a pending delivery. True when something was dropped.
    bool clear();

    /// Seconds to wait after `attempts_done` failed attempts (1..kMaxAttempts-1).
    static qint64 retry_wait_s(int attempts_done, int retry_after_s);

    static QString to_json(const QVector<NotificationRecord>& records);
    /// Unreadable text gives an empty history, an unreadable record is left out.
    static QVector<NotificationRecord> from_json(const QString& json);

  signals:
    void delivery_changed(int record_id, const fincept::notifications::NotificationDelivery& delivery);

  private:
    NotificationRecord* find_record(int record_id);
    NotificationDelivery* find_delivery(int record_id, const QString& provider_id);
    bool load();
    void trim();
    void take_up_leftovers();
    void pump();
    void start_attempt(int record_id, const QString& provider_id);
    void finish_attempt(int record_id, const QString& provider_id, int attempt, const DeliveryOutcome& outcome);
    void give_up(int record_id, const QString& provider_id, const QString& reason);
    void save_now();
    void save_soon();

    Environment env_;
    Timing timing_;
    QVector<NotificationRecord> history_; ///< newest first
    int next_id_ = 1;
    /// Attempts whose answer is still out: "<record id>|<provider id>" -> attempt number.
    QHash<QString, int> running_;
    QHash<QString, int> running_per_provider_;
    /// Rate-limited services: nothing is sent before this time (UTC).
    QHash<QString, QDateTime> hold_until_;
    /// Records from an earlier run whose pending deliveries wait for resume().
    QSet<int> leftovers_;
    QTimer wake_;         ///< the next attempt that is due
    QTimer save_timer_;   ///< coalesces outcome writes
    bool loaded_ = false; ///< the stored history is part of history_; nothing is written before
    bool resumed_ = false;
    bool closed_ = false;
};

} // namespace fincept::notifications
