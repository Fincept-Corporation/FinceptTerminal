// src/services/equity/CalendarReminderService.cpp
#include "services/equity/CalendarReminderService.h"

#include "core/logging/Logger.h"
#include "datahub/DataHub.h"
#include "services/news/NewsSymbolDirectory.h"
#include "services/notifications/NotificationService.h"
#include "storage/repositories/SettingsRepository.h"
#include "ui/formatting/DateFormat.h"
#include "ui/notifications/NotificationService.h"

#include <QDate>
#include <QDateTime>
#include <QJsonDocument>
#include <QMap>
#include <QTimer>

#include <algorithm>
#include <utility>

namespace fincept::services::equity {

namespace {

constexpr const char* kCalReminderTag = "CalendarReminder";
constexpr int kCalReminderTickMs = 60 * 1000;
constexpr int kCalReminderSettleMs = 90 * 1000;
constexpr int kCalReminderKeepDays = 40; ///< a told reminder is remembered this long after its event
constexpr int kCalReminderListed = 12;   ///< companies written out in one notification

QString cal_reminder_rule_key() {
    return QStringLiteral("calendar.reminders");
}

bool cal_reminder_setting(const QString& key) {
    const auto r = fincept::SettingsRepository::instance().get(key);
    return r.is_err() || r.value().isEmpty() || r.value() == QLatin1String("1");
}

/// Kinds whose day comes from calendar:company:<symbol>.
bool cal_reminder_of_company(const QString& kind) {
    return kind == QLatin1String("earnings") || kind == QLatin1String("ex_dividend") ||
           kind == QLatin1String("dividend");
}

QDate cal_reminder_day(const CompanyDates& d, const QString& kind) {
    return kind == QLatin1String("earnings")      ? d.earnings
           : kind == QLatin1String("ex_dividend") ? d.ex_dividend
                                                  : d.dividend_paid;
}

CalendarItem cal_reminder_item(const CalendarReminderRow& r) {
    CalendarItem i;
    i.kind = r.kind;
    i.key = r.event_key;
    i.day = QDate::fromString(r.event_date, Qt::ISODate);
    if (r.event_at > 0)
        i.at = QDateTime::fromSecsSinceEpoch(r.event_at);
    i.symbol = r.symbol;
    i.title = r.title;
    return i;
}

QString cal_reminder_told_key(const CalendarItem& i, bool standing) {
    return QStringList{i.kind, i.key, i.day.toString(Qt::ISODate), QString::number(standing)}.join(QLatin1Char('\n'));
}

CalendarReminderRow cal_reminder_row(const CalendarItem& i, int days_before, bool standing) {
    CalendarReminderRow r;
    r.kind = i.kind;
    r.event_key = i.key;
    r.symbol = i.symbol;
    r.title = i.title;
    r.event_date = i.day.toString(Qt::ISODate);
    r.event_at = i.at.isValid() ? i.at.toSecsSinceEpoch() : 0;
    r.days_before = days_before;
    r.standing = standing;
    r.created_at = QDateTime::currentSecsSinceEpoch();
    return r;
}

} // namespace

CalendarReminderService& CalendarReminderService::instance() {
    static CalendarReminderService s;
    return s;
}

void CalendarReminderService::start() {
    if (timer_)
        return;
    timer_ = new QTimer(this);
    timer_->setInterval(kCalReminderTickMs);
    timer_->setTimerType(Qt::VeryCoarseTimer);
    connect(timer_, &QTimer::timeout, this, &CalendarReminderService::look);
    connect(&NewsSymbolDirectory::instance(), &NewsSymbolDirectory::dictionary_changed, this,
            &CalendarReminderService::read_names);
    load();
    QTimer::singleShot(kCalReminderSettleMs, this, [this]() {
        settled_ = true;
        if (standing_.any() && !NewsSymbolDirectory::instance().loaded())
            NewsSymbolDirectory::instance().request_reload();
        read_names();
        look();
        timer_->start();
    });
}

void CalendarReminderService::load() {
    if (loaded_)
        return;
    loaded_ = true;
    auto& table = fincept::ResearchDeskRepository::instance();
    const QDate keep_from = QDate::currentDate().addDays(-kCalReminderKeepDays);
    if (const auto r = table.prune_reminders(keep_from.toString(Qt::ISODate)); r.is_err())
        LOG_WARN(kCalReminderTag, "Old reminders were not removed: " + QString::fromStdString(r.error()));
    if (const auto r = table.reminders(); r.is_ok())
        rows_ = r.value();
    else
        LOG_WARN(kCalReminderTag, "The reminders could not be read: " + QString::fromStdString(r.error()));
    if (const auto r = fincept::SettingsRepository::instance().get(cal_reminder_rule_key()); r.is_ok())
        standing_ = reminders::standing_from(QJsonDocument::fromJson(r.value().toUtf8()).object());
}

// ── What the user asks for ───────────────────────────────────────────────────

Result<void> CalendarReminderService::set_standing(const reminders::Standing& rule) {
    load();
    const auto r = fincept::SettingsRepository::instance().set(
        cal_reminder_rule_key(),
        QString::fromUtf8(QJsonDocument(reminders::to_json(rule)).toJson(QJsonDocument::Compact)),
        QStringLiteral("calendar"));
    if (r.is_err())
        return r;
    standing_ = rule;
    if (standing_.any() && !NewsSymbolDirectory::instance().loaded())
        NewsSymbolDirectory::instance().request_reload();
    settled_ = true;
    read_names();
    emit changed();
    return r;
}

int CalendarReminderService::index_of(const CalendarItem& event, bool standing) const {
    const QString day = event.day.toString(Qt::ISODate);
    for (int i = 0; i < rows_.size(); ++i) {
        const CalendarReminderRow& r = rows_.at(i);
        if (r.standing == standing && r.kind == event.kind && r.event_key == event.key && r.event_date == day)
            return i;
    }
    return -1;
}

std::optional<int> CalendarReminderService::reminder(const CalendarItem& event) const {
    const int at = index_of(event, false);
    return at < 0 ? std::nullopt : std::optional<int>(rows_.at(at).days_before);
}

Result<void> CalendarReminderService::store(CalendarReminderRow row) {
    const auto saved = fincept::ResearchDeskRepository::instance().save_reminder(row);
    if (saved.is_err())
        return saved;
    // Read back for the id the table gave it.
    if (const auto all = fincept::ResearchDeskRepository::instance().reminders(); all.is_ok())
        rows_ = all.value();
    return saved;
}

Result<void> CalendarReminderService::set_reminder(const CalendarItem& event, int days_before) {
    load();
    if (!event.day.isValid())
        return Result<void>::err(tr("This event has no day yet.").toStdString());
    const auto r = store(cal_reminder_row(event, std::clamp(days_before, 0, reminders::kMostDaysBefore), false));
    if (r.is_err())
        return r;
    told_.remove(cal_reminder_told_key(event, false));
    settled_ = true;
    follow_companies();
    emit changed();
    return r;
}

Result<void> CalendarReminderService::remove_reminder(const CalendarItem& event) {
    load();
    const int at = index_of(event, false);
    if (at < 0)
        return Result<void>::ok();
    const auto r = fincept::ResearchDeskRepository::instance().remove_reminder(rows_.at(at).id);
    if (r.is_err())
        return r;
    rows_.removeAt(at);
    follow_companies();
    emit changed();
    return r;
}

// ── The companies' days ──────────────────────────────────────────────────────

void CalendarReminderService::read_names() {
    const auto& dir = NewsSymbolDirectory::instance();
    if (!dir.loaded())
        return;
    QVector<QPair<QString, QStringList>> lists;
    const auto by_list = dir.watchlist_symbols();
    for (const auto& list : dir.watchlists())
        lists.append({list.first, by_list.value(list.first)});
    names_ = merge_names(dir.held_symbols(), lists);
    follow_companies();
}

void CalendarReminderService::follow_companies() {
    if (!settled_)
        return;
    QSet<QString> wanted;
    if (standing_.any())
        for (const MyName& n : std::as_const(names_))
            if (in_scope(n, standing_.scope))
                wanted.insert(n.symbol);
    for (const CalendarReminderRow& r : std::as_const(rows_))
        if (!r.standing && r.told_at == 0 && cal_reminder_of_company(r.kind))
            wanted.insert(r.symbol);
    auto& hub = fincept::datahub::DataHub::instance();
    for (const QString& s : followed_ - wanted) {
        hub.unsubscribe(this, company_dates_topic(s));
        dates_.remove(s);
    }
    const QSet<QString> added = wanted - followed_;
    followed_ = wanted;
    for (const QString& s : added)
        hub.subscribe<CompanyDates>(this, company_dates_topic(s), [this](const CompanyDates& d) { on_dates(d); });
}

void CalendarReminderService::on_dates(const CompanyDates& dates) {
    if (!followed_.contains(dates.symbol))
        return;
    dates_.insert(dates.symbol, dates);
    // The company has moved an event the user is waiting for: the reminder goes with it.
    const QDate today = QDate::currentDate();
    bool moved = false;
    for (int i = 0; i < rows_.size(); ++i) {
        const CalendarReminderRow old = rows_.at(i);
        if (old.standing || old.told_at != 0 || old.symbol != dates.symbol || !cal_reminder_of_company(old.kind))
            continue;
        const QDate now_on = cal_reminder_day(dates, old.kind), was_on = QDate::fromString(old.event_date, Qt::ISODate);
        if (!now_on.isValid() || now_on == was_on || was_on < today)
            continue; // passed: the next report is another event
        CalendarReminderRow row = old;
        row.event_date = now_on.toString(Qt::ISODate);
        auto& table = fincept::ResearchDeskRepository::instance();
        if (table.save_reminder(row).is_err() || table.remove_reminder(old.id).is_err())
            continue;
        LOG_INFO(kCalReminderTag,
                 QStringLiteral("%1 %2 moved from %3 to %4").arg(old.symbol, old.kind, old.event_date, row.event_date));
        moved = true;
        if (const auto all = table.reminders(); all.is_ok()) {
            rows_ = all.value();
            i = -1; // from the start of the list as it is now
        }
    }
    if (moved)
        emit changed();
}

// ── Telling ──────────────────────────────────────────────────────────────────

void CalendarReminderService::look() {
    const QDateTime now = QDateTime::currentDateTime();
    QVector<CalendarItem> due;
    QVector<int> told; // rows set by hand
    for (int i = 0; i < rows_.size(); ++i) {
        const CalendarReminderRow& r = rows_.at(i);
        const CalendarItem item = cal_reminder_item(r);
        if (r.standing || r.told_at != 0 || told_.contains(cal_reminder_told_key(item, false)) ||
            !reminders::is_due(item.day, item.at, r.days_before, now))
            continue;
        due.append(item);
        told.append(i);
    }
    QVector<CalendarItem> by_rule;
    if (standing_.any())
        for (const CalendarItem& item : reminders::due_by_rule(standing_, names_, dates_, now))
            if (index_of(item, true) < 0 && !told_.contains(cal_reminder_told_key(item, true)))
                by_rule.append(item);
    if (due.isEmpty() && by_rule.isEmpty())
        return;

    // Remembered here first: whatever the database answers, nothing is told twice.
    for (const CalendarItem& item : std::as_const(due))
        told_.insert(cal_reminder_told_key(item, false));
    for (const CalendarItem& item : std::as_const(by_rule))
        told_.insert(cal_reminder_told_key(item, true));
    const qint64 told_at = now.toSecsSinceEpoch();
    auto& table = fincept::ResearchDeskRepository::instance();
    const auto keep = [&table](const CalendarReminderRow& row) {
        if (const auto r = table.save_reminder(row); r.is_err())
            LOG_WARN(kCalReminderTag, "A told reminder was not stored: " + QString::fromStdString(r.error()));
    };
    for (const int i : std::as_const(told)) {
        rows_[i].told_at = told_at;
        keep(rows_.at(i));
    }
    for (const CalendarItem& item : std::as_const(by_rule)) {
        const bool earnings = item.kind == QLatin1String("earnings");
        auto row = cal_reminder_row(item, earnings ? standing_.earnings_days : standing_.ex_dividend_days, true);
        row.told_at = told_at;
        rows_.append(row);
        keep(row);
        const auto same = [&item](const CalendarItem& d) {
            return d.kind == item.kind && d.key == item.key && d.day == item.day;
        };
        if (std::none_of(due.cbegin(), due.cend(), same))
            due.append(item);
    }
    tell(due);
    emit changed();
}

void CalendarReminderService::tell(const QVector<CalendarItem>& events) {
    // Everything of one kind on one day in one notification: at the height of a reporting season
    // that can be a dozen companies.
    QMap<QPair<QDate, QString>, QVector<CalendarItem>> groups;
    for (const CalendarItem& e : events)
        groups[{e.day, e.kind}].append(e);
    const QDate today = QDate::currentDate();
    for (auto it = groups.cbegin(); it != groups.cend(); ++it) {
        const QVector<CalendarItem>& group = it.value();
        const QString when = QStringLiteral("%1 (%2)").arg(reminders::when_text(it.key().first, today),
                                                           ui::formatting::calendar_date(it.key().first));
        notifications::NotificationRequest req;
        if (group.size() == 1) {
            const CalendarItem& e = group.first();
            req.title = tr("%1, %2").arg(e.title, when);
            req.message = e.at.isValid()        ? tr("At %1.").arg(ui::formatting::date_time(e.at))
                          : e.details.isEmpty() ? calendar_kind_name(e.kind)
                                                : e.details;
        } else {
            req.title = tr("%1, %2: %3 events").arg(calendar_kind_name(it.key().second), when).arg(group.size());
            QStringList lines;
            for (const CalendarItem& e : group) {
                if (lines.size() == kCalReminderListed) {
                    lines << tr("and %1 more").arg(group.size() - kCalReminderListed);
                    break;
                }
                lines << e.title;
            }
            req.message = lines.join(QLatin1Char('\n'));
        }
        req.level = notifications::NotifLevel::Alert;
        req.trigger = notifications::NotifTrigger::PriceAlert; // the user's own market alerts share one switch
        notifications::NotificationService::instance().send(req);
        if (cal_reminder_setting(QStringLiteral("notifications.inapp")) &&
            cal_reminder_setting(QStringLiteral("notifications.price_alerts")))
            fincept::ui::ToastService::instance().post(
                fincept::ui::ToastService::Severity::Warning, req.title + QLatin1Char('\n') + req.message,
                QStringLiteral("calendar:%1:%2").arg(it.key().second, it.key().first.toString(Qt::ISODate)));
    }
}

} // namespace fincept::services::equity
