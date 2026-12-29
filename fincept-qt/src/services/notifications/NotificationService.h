#pragma once
#include "services/notifications/providers/DeliveryOutcome.h"

#include <QDateTime>
#include <QObject>
#include <QString>
#include <QVector>

#include <functional>
#include <memory>
#include <vector>

namespace fincept::notifications {

// ── Enumerations ──────────────────────────────────────────────────────────────

enum class NotifLevel { Info, Warning, Alert, Critical };
// NewsAlert = headlines the terminal picked by itself (breaking, flash, volume spikes),
// off until the user turns news alerts on. NewsRule = a monitor or saved news alert the
// user created: creating it is the opt-in, so it follows its own switch, which is on.
enum class NotifTrigger { Manual, PriceAlert, OrderFill, NewsAlert, WorkflowNode, NewsRule };

// ── Data structures ───────────────────────────────────────────────────────────

struct NotificationRequest {
    QString title;
    QString message;
    NotifLevel level = NotifLevel::Info;
    NotifTrigger trigger = NotifTrigger::Manual;
    QDateTime timestamp{QDateTime::currentDateTime()};
    /// The same for every attempt to deliver this notification, so that a service which
    /// supports it drops the duplicate of a repeated request. Senders leave it empty:
    /// NotificationService fills it in.
    QString dedup_key;
};

enum class DeliveryState {
    Pending,   ///< not delivered yet: being sent, or waiting for the next attempt
    Delivered, ///< the service accepted it
    Failed,    ///< given up; `reason` says why
};

/// What became of one notification on one external channel.
struct NotificationDelivery {
    QString provider_id;   ///< "slack"
    QString provider_name; ///< "Slack", as it was called when the notification was raised
    DeliveryState state = DeliveryState::Pending;
    int attempts = 0;          ///< attempts started so far
    QString reason;            ///< why the last attempt failed (plain, scrubbed); empty otherwise
    QDateTime at;              ///< when the last attempt ended; invalid before that
    QDateTime next_attempt_at; ///< Pending only: when it is tried again; invalid = being sent now
};

struct NotificationRecord {
    int id{0}; ///< valid for this run of the terminal only
    NotificationRequest request;
    bool read{false};
    QDateTime received_at{QDateTime::currentDateTime()};
    /// One entry per external channel that was switched on when it was raised.
    QVector<NotificationDelivery> deliveries;
};

// ── Provider interface ────────────────────────────────────────────────────────

/// Abstract base for every external notification channel.
/// Each provider is responsible for reading/writing its own credentials
/// from SettingsRepository under category "notif_<provider_id>".
class INotificationProvider {
  public:
    virtual ~INotificationProvider() = default;

    /// Unique machine-readable identifier, e.g. "telegram".
    virtual QString provider_id() const = 0;

    /// Human-readable name shown in UI, e.g. "Telegram".
    virtual QString display_name() const = 0;

    /// Icon/emoji character used in settings UI header.
    virtual QString icon() const = 0;

    /// Returns true when the minimum required credentials are present.
    virtual bool is_configured() const = 0;

    /// True when the user has enabled this provider in Settings.
    virtual bool is_enabled() const = 0;

    /// Make one attempt to deliver req and answer cb exactly once, on the GUI thread
    /// (possibly before send() returns). Never repeats a request by itself: an outcome
    /// marked temporary is tried again by NotificationOutbox.
    virtual void send(const NotificationRequest& req, DeliveryCallback cb) = 0;

    /// How many notifications may be on their way at the same time.
    virtual int max_parallel() const { return 4; }

    /// Reload credentials from SettingsRepository.
    virtual void load_config() = 0;

    /// Persist current credential state to SettingsRepository.
    virtual void save_config() = 0;
};

// ── Service ───────────────────────────────────────────────────────────────────

class NotificationOutbox;

/// Central notification dispatcher: keeps the history (it survives a restart), delivers to
/// every channel the user switched on, repeats an attempt that failed for a temporary
/// reason, and tells UI layers what happened. The history and the retry rules live in
/// NotificationOutbox.
///
/// Threads: the object lives on the GUI thread. send() and send_to() may be called from any
/// thread (they hop over); everything else, and every signal, is GUI thread only.
class NotificationService : public QObject {
    Q_OBJECT
  public:
    static NotificationService& instance();

    /// Take up deliveries an earlier run could not finish. Call once at startup, after the
    /// database is open; without it send() works as usual and the leftovers just wait.
    void start();

    /// Add to the history and deliver to every enabled provider, unless the user switched
    /// this trigger off. On the GUI thread the notification is in the database when this
    /// returns, so it is not lost if the terminal closes before a channel accepted it.
    void send(const NotificationRequest& req);

    /// One attempt at a single named provider, not recorded in the history — for the
    /// Settings "Test Send" button and workflow nodes, which show the answer themselves.
    void send_to(const QString& provider_id, const NotificationRequest& req,
                 std::function<void(bool ok, QString error)> cb);

    // ── History ───────────────────────────────────────────────────────────────
    /// Newest first, at most NotificationOutbox::kMaxRecords, including earlier runs.
    /// Each record carries the state of its deliveries (NotificationRecord::deliveries).
    const QVector<NotificationRecord>& history() const;
    int unread_count() const;
    void mark_read(int id);
    void mark_all_read();
    /// Forget the history, here and in the database. Records that still have a delivery
    /// pending stay until it is settled.
    void clear_history();

    // ── Provider access (for settings page) ──────────────────────────────────
    QVector<INotificationProvider*> providers() const;
    INotificationProvider* provider(const QString& id) const;

    /// Call after settings are saved to reload all provider configs.
    void reload_all_configs();

  signals:
    void notification_received(const fincept::notifications::NotificationRecord& record);
    void unread_count_changed(int count);
    /// A delivery of record `record_id` moved on: an attempt started, was accepted, failed
    /// for now (Pending with next_attempt_at) or was given up. history() already has it.
    void delivery_changed(int record_id, const fincept::notifications::NotificationDelivery& delivery);
    /// Records left the history through clear_history().
    void history_cleared();

  private:
    explicit NotificationService();
    ~NotificationService() override;
    void register_providers();

    std::vector<std::unique_ptr<INotificationProvider>> providers_;
    std::unique_ptr<NotificationOutbox> outbox_;
};

} // namespace fincept::notifications
