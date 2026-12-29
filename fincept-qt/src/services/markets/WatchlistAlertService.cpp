#include "services/markets/WatchlistAlertService.h"

#include "core/logging/Logger.h"
#include "datahub/DataHub.h"
#include "datahub/DataHubMetaTypes.h"
#include "services/markets/MarketDataService.h"
#include "services/notifications/NotificationService.h"
#include "ui/formatting/DateFormat.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/notifications/NotificationService.h"

#include <QDateTime>
#include <QTimer>

#include <cmath>
#include <utility>

namespace fincept::services {

namespace {

constexpr int kWlAlertReloadMs = 30'000; // the alerts could not be read from the database

QDateTime wl_alert_parse_utc(const QString& iso) {
    if (iso.isEmpty())
        return {};
    QDateTime dt = QDateTime::fromString(iso, Qt::ISODate);
    if (!dt.isValid())
        dt = QDateTime::fromString(iso, QStringLiteral("yyyy-MM-dd HH:mm:ss"));
    if (dt.isValid() && dt.timeSpec() == Qt::LocalTime)
        dt.setTimeZone(QTimeZone::UTC);
    return dt;
}

QString wl_alert_price_text(const QString& symbol, const QuoteData& q, double v) {
    namespace fmt = fincept::ui::formatting;
    fmt::InstrumentFmt inst = fmt::instrument_for_symbol(symbol, q.currency);
    if (q.price_digits >= 0)
        inst.decimals = q.price_digits;
    return fmt::price(v, inst);
}

// The figure a kind needs that Yahoo does not supply for every symbol (an index
// has no volume, a new listing no 200-day average), when `q` came without it.
// Empty when it is there: a condition without an answer is then a matter of the
// moment, such as no trade yet today.
QString wl_alert_missing_figure(const WatchlistAlert& a, const QuoteData& q) {
    const QString& k = a.kind;
    const char* text = nullptr;
    if (k == QLatin1String("volume_spike")) {
        if (!(q.average_volume > 0))
            text =
                QT_TRANSLATE_NOOP("fincept::services::WatchlistAlertService",
                                  "Yahoo Finance sent no average volume for %1, so this alert is not being checked.");
    } else if (k == QLatin1String("high_52w")) {
        if (!(q.fifty_two_week_high > 0))
            text = QT_TRANSLATE_NOOP("fincept::services::WatchlistAlertService",
                                     "Yahoo Finance sent no 52-week high for %1, so this alert is not being checked.");
    } else if (k == QLatin1String("low_52w")) {
        if (!(q.fifty_two_week_low > 0))
            text = QT_TRANSLATE_NOOP("fincept::services::WatchlistAlertService",
                                     "Yahoo Finance sent no 52-week low for %1, so this alert is not being checked.");
    } else if (WatchlistAlertService::kind_is_ma_cross(k)) {
        if (!((a.ma_period == 200 ? q.two_hundred_day_average : q.fifty_day_average) > 0))
            text =
                QT_TRANSLATE_NOOP("fincept::services::WatchlistAlertService",
                                  "Yahoo Finance sent no moving average for %1, so this alert is not being checked.");
    }
    return text ? WatchlistAlertService::tr(text).arg(a.symbol) : QString();
}

} // namespace

WatchlistAlertService& WatchlistAlertService::instance() {
    static WatchlistAlertService s;
    return s;
}

WatchlistAlertService::WatchlistAlertService() : QObject(nullptr) {}

void WatchlistAlertService::start() {
    if (started_)
        return;
    started_ = true;
    // Deferred: callers include startup code that should not wait on SQLite.
    QTimer::singleShot(0, this, [this]() { reload(); });
}

bool WatchlistAlertService::available() const {
    return WatchlistRepository::instance().has_alerts_table();
}

QVector<WatchlistAlert> WatchlistAlertService::alerts_for(const QString& symbol) const {
    QVector<WatchlistAlert> out;
    for (const auto& a : alerts_) {
        if (a.symbol.compare(symbol, Qt::CaseInsensitive) == 0)
            out.append(a);
    }
    return out;
}

void WatchlistAlertService::reload() {
    auto r = WatchlistRepository::instance().list_alerts();
    if (r.is_err()) {
        // Until this works no alert is watched, so it is not left at one attempt.
        LOG_WARN_RL("WatchlistAlerts", QStringLiteral("load"), 10 * 60'000,
                    logf("Could not load alerts, trying again", {{"error", QString::fromStdString(r.error())}}));
        QTimer::singleShot(kWlAlertReloadMs, this, [this]() { reload(); });
        return;
    }
    alerts_ = r.value();
    // Keep what was seen of alerts that still exist (a cross needs it).
    QSet<qint64> ids;
    for (const auto& a : alerts_) {
        if (a.enabled)
            ids.insert(a.id);
    }
    for (auto it = watch_.begin(); it != watch_.end();) {
        if (ids.contains(it.key()))
            ++it;
        else
            it = watch_.erase(it);
    }
    resubscribe();
    emit alerts_changed();
}

void WatchlistAlertService::resubscribe() {
    QSet<QString> want;
    const QDateTime now = QDateTime::currentDateTimeUtc();
    for (const auto& a : alerts_) {
        if (!a.enabled)
            continue;
        want.insert(a.symbol.toUpper());
        if (!watch_.contains(a.id))
            watch_.insert(a.id, Watch{{}, now, {}});
    }
    auto& hub = datahub::DataHub::instance();
    const QSet<QString> gone = subscribed_ - want;
    for (const QString& sym : gone)
        unwatch(sym);
    QStringList fresh;
    for (const QString& sym : want) {
        if (subscribed_.contains(sym))
            continue;
        const QString topic = MarketDataService::quote_topic(sym);
        hub.subscribe(this, topic, [this, sym](const QVariant& v) {
            if (v.canConvert<QuoteData>())
                on_quote(sym, v.value<QuoteData>());
        });
        hub.subscribe_errors(this, topic, [this, sym](const QString& error) { on_no_quote(sym, error); });
        fresh << topic;
    }
    subscribed_ = want;
    if (!fresh.isEmpty())
        hub.request(fresh);
}

void WatchlistAlertService::unwatch(const QString& symbol) {
    if (!subscribed_.remove(symbol))
        return;
    auto& hub = datahub::DataHub::instance();
    hub.unsubscribe(this, MarketDataService::quote_topic(symbol));
    hub.unsubscribe_errors(this, MarketDataService::quote_topic(symbol));
}

Result<qint64> WatchlistAlertService::save(const WatchlistAlert& alert) {
    auto r = WatchlistRepository::instance().save_alert(alert);
    if (r.is_ok()) {
        watch_.remove(r.value()); // re-armed: judged afresh
        // Subscribing anew hands over the quote (or the error) the hub holds now. The
        // next one can be a weekend away when the market is closed.
        unwatch(alert.symbol.toUpper());
        reload();
    }
    return r;
}

Result<void> WatchlistAlertService::remove(qint64 id) {
    auto r = WatchlistRepository::instance().remove_alert(id);
    if (r.is_ok())
        reload();
    return r;
}

Result<void> WatchlistAlertService::set_enabled(qint64 id, bool enabled) {
    for (const auto& a : alerts_) {
        if (a.id != id)
            continue;
        WatchlistAlert copy = a;
        copy.enabled = enabled;
        auto r = save(copy);
        return r.is_ok() ? Result<void>::ok() : Result<void>::err(r.error());
    }
    return Result<void>::err("Unknown alert");
}

WatchlistAlertService::AlertCheck WatchlistAlertService::check_of(const WatchlistAlert& alert) const {
    AlertCheck c;
    c.alert_id = alert.id;
    c.symbol = alert.symbol;
    const auto it = watch_.constFind(alert.id);
    if (it != watch_.constEnd()) {
        c.checked_at = it->checked_at;
        c.problem = it->problem;
    }
    return c;
}

QVector<WatchlistAlertService::AlertCheck> WatchlistAlertService::unchecked() const {
    QVector<AlertCheck> out;
    for (const auto& a : alerts_) { // ordered by symbol
        if (!a.enabled)
            continue;
        const AlertCheck c = check_of(a);
        if (!c.problem.isEmpty())
            out.append(c);
    }
    return out;
}

QStringList WatchlistAlertService::kinds() {
    return {QStringLiteral("price_above"),    QStringLiteral("price_below"),    QStringLiteral("change_up"),
            QStringLiteral("change_down"),    QStringLiteral("volume_spike"),   QStringLiteral("high_52w"),
            QStringLiteral("low_52w"),        QStringLiteral("ma_cross_above"), QStringLiteral("ma_cross_below")};
}

QString WatchlistAlertService::kind_label(const QString& kind) {
    if (kind == QLatin1String("price_above"))
        return tr("Price rises to or above");
    if (kind == QLatin1String("price_below"))
        return tr("Price falls to or below");
    if (kind == QLatin1String("change_up"))
        return tr("Day change % at least +");
    if (kind == QLatin1String("change_down"))
        return tr("Day change % at most −");
    if (kind == QLatin1String("volume_spike"))
        return tr("Volume spike (x average)");
    if (kind == QLatin1String("high_52w"))
        return tr("New 52-week high");
    if (kind == QLatin1String("low_52w"))
        return tr("New 52-week low");
    if (kind == QLatin1String("ma_cross_above"))
        return tr("Crosses above moving average");
    if (kind == QLatin1String("ma_cross_below"))
        return tr("Crosses below moving average");
    return kind;
}

bool WatchlistAlertService::kind_has_threshold(const QString& kind) {
    return kind == QLatin1String("price_above") || kind == QLatin1String("price_below") ||
           kind == QLatin1String("change_up") || kind == QLatin1String("change_down") ||
           kind == QLatin1String("volume_spike");
}

QString WatchlistAlertService::threshold_label(const QString& kind) {
    if (kind == QLatin1String("price_above") || kind == QLatin1String("price_below"))
        return tr("Price");
    if (kind == QLatin1String("change_up") || kind == QLatin1String("change_down"))
        return tr("Percent");
    if (kind == QLatin1String("volume_spike"))
        return tr("Times the 3-month average");
    return {};
}

bool WatchlistAlertService::kind_is_ma_cross(const QString& kind) {
    return kind == QLatin1String("ma_cross_above") || kind == QLatin1String("ma_cross_below");
}

QString WatchlistAlertService::describe(const WatchlistAlert& a) {
    namespace fmt = fincept::ui::formatting;
    const QString& k = a.kind;
    if (k == QLatin1String("price_above"))
        return tr("Price at or above %1").arg(fmt::price(a.threshold, fmt::instrument_for_symbol(a.symbol)));
    if (k == QLatin1String("price_below"))
        return tr("Price at or below %1").arg(fmt::price(a.threshold, fmt::instrument_for_symbol(a.symbol)));
    if (k == QLatin1String("change_up"))
        return tr("Up %1 on the day").arg(fmt::pct(std::abs(a.threshold), 2, false));
    if (k == QLatin1String("change_down"))
        return tr("Down %1 on the day").arg(fmt::pct(std::abs(a.threshold), 2, false));
    if (k == QLatin1String("volume_spike"))
        return tr("Volume %1 the average").arg(fmt::ratio(a.threshold, 1));
    if (k == QLatin1String("high_52w"))
        return tr("New 52-week high");
    if (k == QLatin1String("low_52w"))
        return tr("New 52-week low");
    if (k == QLatin1String("ma_cross_above"))
        return tr("Crosses above the %1-day average").arg(a.ma_period == 200 ? 200 : 50);
    if (k == QLatin1String("ma_cross_below"))
        return tr("Crosses below the %1-day average").arg(a.ma_period == 200 ? 200 : 50);
    return k;
}

bool WatchlistAlertService::fired_today(const WatchlistAlert& a) {
    const QDateTime dt = wl_alert_parse_utc(a.last_triggered_at);
    return dt.isValid() && dt.toLocalTime().date() == QDate::currentDate();
}

std::optional<bool> WatchlistAlertService::condition(const WatchlistAlert& a, const QuoteData& q) {
    if (!(q.price > 0))
        return std::nullopt;
    const QString& k = a.kind;
    if (k == QLatin1String("price_above"))
        return q.price >= a.threshold;
    if (k == QLatin1String("price_below"))
        return q.price <= a.threshold;
    if (k == QLatin1String("change_up"))
        return q.change_pct >= std::abs(a.threshold);
    if (k == QLatin1String("change_down"))
        return q.change_pct <= -std::abs(a.threshold);
    if (k == QLatin1String("volume_spike")) {
        if (!(q.volume > 0) || !std::isfinite(q.average_volume) || !(q.average_volume > 0))
            return std::nullopt;
        return q.volume / q.average_volume >= a.threshold;
    }
    if (k == QLatin1String("high_52w")) {
        if (!std::isfinite(q.fifty_two_week_high) || !(q.high > 0))
            return std::nullopt;
        return q.high >= q.fifty_two_week_high;
    }
    if (k == QLatin1String("low_52w")) {
        if (!std::isfinite(q.fifty_two_week_low) || !(q.low > 0))
            return std::nullopt;
        return q.low <= q.fifty_two_week_low;
    }
    if (kind_is_ma_cross(k)) {
        const double ma = a.ma_period == 200 ? q.two_hundred_day_average : q.fifty_day_average;
        if (!std::isfinite(ma) || !(ma > 0))
            return std::nullopt;
        const bool above = q.price > ma;
        return k == QLatin1String("ma_cross_above") ? above : !above;
    }
    return std::nullopt;
}

void WatchlistAlertService::on_quote(const QString& symbol, const QuoteData& q) {
    if (q.stale) {
        // An old price kept on screen because Yahoo could not be asked. An alert must
        // neither go off on it nor take it for a look at the market.
        namespace fmt = fincept::ui::formatting;
        on_no_quote(symbol, q.fetched_at > 0
                                ? tr("Yahoo Finance could not be asked for a new price of %1; the last one is from %2.")
                                      .arg(symbol, fmt::date_time(q.fetched_at, fmt::DateStyle::Short))
                                : tr("Yahoo Finance could not be asked for a new price of %1.").arg(symbol));
        return;
    }
    const QDateTime now = QDateTime::currentDateTimeUtc();
    QVector<WatchlistAlert> fired;
    bool checks = false;
    for (auto& a : alerts_) {
        if (!a.enabled || a.symbol.compare(symbol, Qt::CaseInsensitive) != 0)
            continue;
        Watch& w = watch_[a.id];
        if (alert_rules::from_earlier_session(w.seen, q))
            continue;
        const auto met = condition(a, q);
        const QString problem = met ? QString() : wl_alert_missing_figure(a, q);
        if (w.problem != problem) {
            w.problem = problem;
            checks = true;
        }
        if (!met)
            continue;
        const bool goes_off = alert_rules::goes_off(alert_rules::kind_of(a.kind), a.repeat,
                                                    wl_alert_parse_utc(a.last_triggered_at), w.seen, *met, q, now);
        w.checked_at = now;
        w.seen = {true, *met, q.market_date};
        if (!goes_off)
            continue;
        a.last_triggered_at = now.toString(Qt::ISODate);
        ++a.trigger_count;
        if (!a.repeat)
            a.enabled = false;
        fired.append(a);
    }
    // Told after the loop: a slot may save or remove an alert, which reloads alerts_.
    for (const auto& a : std::as_const(fired)) {
        if (!a.enabled)
            watch_.remove(a.id);
        announce(a, q);
    }
    if (!fired.isEmpty()) {
        // A one-shot alert that fired may leave its symbol unwatched. Deferred:
        // this runs inside the hub's delivery for that very topic.
        QTimer::singleShot(0, this, [this]() { resubscribe(); });
        emit alerts_changed();
    }
    if (checks)
        emit checks_changed();
}

void WatchlistAlertService::on_no_quote(const QString& symbol, const QString& reason) {
    bool changed = false;
    for (const auto& a : std::as_const(alerts_)) {
        if (!a.enabled || a.symbol.compare(symbol, Qt::CaseInsensitive) != 0)
            continue;
        Watch& w = watch_[a.id];
        if (w.problem != reason) {
            w.problem = reason;
            changed = true;
        }
    }
    if (changed)
        emit checks_changed();
}

void WatchlistAlertService::announce(const WatchlistAlert& a, const QuoteData& q) {
    namespace fmt = fincept::ui::formatting;
    // Yesterday's move told this morning must not read as today's.
    const QDate earlier = alert_rules::past_session_day(q, QDateTime::currentDateTimeUtc());
    const QString price = wl_alert_price_text(a.symbol, q, q.price);
    const QString msg =
        earlier.isValid() ? tr("%1: %2 — last %3 (%4), as of %5")
                                .arg(a.symbol, describe(a), price, fmt::pct(q.change_pct), fmt::calendar_date(earlier))
                          : tr("%1: %2 — last %3 (%4)").arg(a.symbol, describe(a), price, fmt::pct(q.change_pct));
    const QString full = a.note.isEmpty() ? msg : msg + QStringLiteral("\n") + a.note;

    // Stored by the time send() returns, and only then is a one-shot alert written
    // off as fired: a crash in between repeats the message instead of losing it.
    notifications::NotificationRequest req;
    req.title = tr("Watchlist alert: %1").arg(a.symbol);
    req.message = full;
    req.level = notifications::NotifLevel::Alert;
    req.trigger = notifications::NotifTrigger::PriceAlert;
    notifications::NotificationService::instance().send(req);

    auto r = WatchlistRepository::instance().mark_alert_triggered(a.id, a.last_triggered_at, !a.repeat);
    if (r.is_err())
        LOG_WARN("WatchlistAlerts", "Could not record a fired alert: " + QString::fromStdString(r.error()));

    fincept::ui::ToastService::instance().post(fincept::ui::ToastService::Severity::Warning, full,
                                               QStringLiteral("scan:watchlist-alert:%1").arg(a.id));

    // Not the user's note (free text): the alert, its symbol and the trigger text.
    LOG_INFO("WatchlistAlerts", logf("Watchlist alert fired", {{"alert", a.id}, {"symbol", a.symbol}, {"trigger", msg}}));
    emit alert_fired(a.id, a.symbol, msg);
}

} // namespace fincept::services
