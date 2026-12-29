#include "services/screener/ScreenWatchService.h"

#include "core/logging/Logger.h"
#include "services/notifications/NotificationService.h"
#include "storage/repositories/SettingsRepository.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/notifications/NotificationService.h"

#include <QTimeZone>
#include <QTimer>

#include <algorithm>
#include <utility>

namespace fincept::services {

namespace {

constexpr const char* kScreenWatchTag = "ScreenWatch";
constexpr int kScreenWatchTickMs = 60 * 1000;
constexpr int kScreenWatchPage = 250;  // the source's largest page
constexpr int kScreenWatchListed = 10; ///< companies written out in one notification
constexpr int kScreenWatchRetryMin = 15;
constexpr int kScreenWatchRetryMaxMin = 4 * 60;

bool screen_watch_setting(const QString& key) {
    const auto r = fincept::SettingsRepository::instance().get(key);
    return r.is_err() || r.value().isEmpty() || r.value() == QLatin1String("1");
}

} // namespace

ScreenWatchService& ScreenWatchService::instance() {
    static ScreenWatchService s;
    return s;
}

QString ScreenWatchService::definition_of(ScreenerQuery q) {
    q.count = kScreenWatchPage;
    q.offset = 0;
    // The order of the matches does not make another screen.
    q.sort_field.clear();
    q.sort_asc = false;
    return q.cache_key();
}

std::optional<SavedScreen> ScreenWatchService::saved(const QString& name) {
    const auto list = ScreenerService::instance().saved_screens();
    if (list.is_ok())
        for (const SavedScreen& s : list.value())
            if (key(s.name) == key(name))
                return s;
    return std::nullopt;
}

void ScreenWatchService::start() {
    if (timer_)
        return;
    timer_ = new QTimer(this);
    timer_->setInterval(kScreenWatchTickMs); // the first look is a minute after launch
    timer_->setTimerType(Qt::VeryCoarseTimer);
    connect(timer_, &QTimer::timeout, this, &ScreenWatchService::look_for_work);
    auto& screens = ScreenerService::instance();
    connect(&screens, &ScreenerService::results_ready, this, &ScreenWatchService::on_page);
    connect(&screens, &ScreenerService::run_failed, this, &ScreenWatchService::on_failed);
    connect(&screens, &ScreenerService::saved_screens_changed, this, &ScreenWatchService::follow_saved_screens);
    QTimer::singleShot(0, this, [this]() {
        const auto rows = ResearchDeskRepository::instance().screen_watches();
        if (rows.is_err()) {
            LOG_WARN(kScreenWatchTag, "Watched screens could not be read: " + QString::fromStdString(rows.error()));
            return;
        }
        for (const ScreenWatchRow& row : rows.value())
            if (!rows_.contains(key(row.name)))
                rows_.insert(key(row.name), row);
        for (const ScreenWatchRow& row : std::as_const(rows_))
            emit changed(row.name);
        timer_->start();
    });
}

// ── What the Screener shows ──────────────────────────────────────────────────

QDateTime ScreenWatchService::next_for(const ScreenWatchRow& row, const QDateTime& now) const {
    const auto schedule = screen_watch::schedule_of(row.mode, row.every_hours);
    if (schedule.mode == screen_watch::Mode::Off)
        return {};
    if (const auto it = retry_.constFind(key(row.name)); it != retry_.constEnd())
        return it->at;
    const auto screen = saved(row.name);
    if (!screen)
        return {};
    const QDateTime last =
        row.last_run_at > 0 ? QDateTime::fromSecsSinceEpoch(row.last_run_at, QTimeZone::UTC) : QDateTime();
    return screen_watch::next_run(
        schedule, screen_watch::venues_of(screen->query.predefined_id, screen->query.criteria), last, now);
}

std::optional<ScreenWatchService::Status> ScreenWatchService::status(const QString& name) const {
    const auto it = rows_.constFind(key(name));
    if (it == rows_.constEnd())
        return std::nullopt;
    Status s;
    s.schedule = screen_watch::schedule_of(it->mode, it->every_hours);
    s.matches_at = it->matches_at;
    s.seen_at = it->seen_at;
    s.error = it->last_error;
    const auto matches = screen_watch::from_json(it->matches_json);
    s.matches = static_cast<int>(matches.size());
    if (it->matches_at > 0)
        s.since_seen = screen_watch::compare(screen_watch::from_json(it->seen_json), matches);
    s.next = next_for(*it, QDateTime::currentDateTimeUtc());
    s.running = run_ && key(run_->name) == key(name);
    return s;
}

Result<void> ScreenWatchService::set_schedule(const QString& name, const screen_watch::Schedule& schedule) {
    const auto screen = saved(name);
    if (!screen)
        return Result<void>::err(tr("There is no saved screen named \"%1\".").arg(name).toStdString());
    ScreenWatchRow row = rows_.value(key(name));
    row.name = screen->name;
    row.mode = screen_watch::mode_key(schedule.mode);
    row.every_hours = schedule.hours;
    const auto r = ResearchDeskRepository::instance().save_screen_watch(row);
    if (r.is_err())
        return r;
    rows_.insert(key(name), row);
    retry_.remove(key(name));
    if (schedule.mode == screen_watch::Mode::Off && run_ && key(run_->name) == key(name))
        run_.reset();
    look_for_work();
    emit changed(row.name);
    return Result<void>::ok();
}

void ScreenWatchService::mark_seen(const QString& name) {
    const auto it = rows_.find(key(name));
    if (it == rows_.end() || it->matches_at == 0)
        return;
    it->seen_json = it->matches_json;
    it->seen_at = it->matches_at;
    store(*it);
    emit changed(it->name);
}

void ScreenWatchService::store(const ScreenWatchRow& row) {
    const auto r = ResearchDeskRepository::instance().save_screen_watch(row);
    if (r.is_err())
        LOG_WARN(kScreenWatchTag, "The state of a watched screen was not saved: " + QString::fromStdString(r.error()));
}

void ScreenWatchService::follow_saved_screens() {
    const auto list = ScreenerService::instance().saved_screens();
    if (list.is_err())
        return; // not "there are none"
    QHash<QString, QString> definitions;
    for (const SavedScreen& s : list.value())
        definitions.insert(key(s.name), definition_of(s.query));
    QStringList gone, edited;
    for (auto it = rows_.cbegin(); it != rows_.cend(); ++it) {
        if (!definitions.contains(it.key()))
            gone << it.key();
        else if (!it->query_key.isEmpty() && it->query_key != definitions.value(it.key()))
            edited << it.key();
    }
    for (const QString& k : std::as_const(gone)) {
        const QString name = rows_.take(k).name;
        retry_.remove(k);
        if (run_ && key(run_->name) == k)
            run_.reset();
        (void)ResearchDeskRepository::instance().remove_screen_watch(name);
        emit changed(name);
    }
    // Saved with other criteria: what the old ones matched says nothing about it.
    for (const QString& k : std::as_const(edited)) {
        ScreenWatchRow row;
        row.name = rows_.value(k).name;
        row.mode = rows_.value(k).mode;
        row.every_hours = rows_.value(k).every_hours;
        rows_.insert(k, row);
        retry_.remove(k);
        if (run_ && key(run_->name) == k)
            run_.reset();
        store(row);
        emit changed(row.name);
    }
}

// ── Runs ─────────────────────────────────────────────────────────────────────

void ScreenWatchService::look_for_work() {
    if (run_)
        return;
    const QDateTime now = QDateTime::currentDateTimeUtc();
    const ScreenWatchRow* due = nullptr;
    for (const ScreenWatchRow& row : std::as_const(rows_)) {
        const QDateTime at = next_for(row, now);
        if (at.isValid() && at <= now && (!due || row.last_run_at < due->last_run_at))
            due = &row;
    }
    if (!due)
        return;
    if (const auto screen = saved(due->name))
        begin(*due, *screen);
}

void ScreenWatchService::begin(const ScreenWatchRow& row, const SavedScreen& screen) {
    Run run;
    run.name = row.name;
    run.query = screen.query;
    run.query.count = kScreenWatchPage;
    run.query.offset = 0;
    run.definition = definition_of(screen.query);
    run.since = QDateTime::currentDateTimeUtc();
    run_ = run;
    run_->page_key = ScreenerService::instance().run(run.query, /*force=*/true, run.since);
    emit changed(row.name);
}

void ScreenWatchService::on_page(const ScreenerResult& r) {
    if (!run_ || r.key != run_->page_key)
        return;
    if (r.stale)
        return give_up(tr("Yahoo Finance did not answer."), true);
    if (r.total > kMaxMatches)
        return give_up(tr("%1 companies match: too many to say what is new. Up to %2 can be watched; add a filter.")
                           .arg(ui::formatting::number(r.total, 0), ui::formatting::number(kMaxMatches, 0)),
                       false);
    if (!r.complete)
        return give_up(
            tr("Not every match could be checked, so nothing was compared: %1").arg(r.warnings.join(QLatin1Char(' '))),
            false);
    for (const ScreenerRow& row : r.rows)
        run_->matches.append({row.symbol, row.name});
    if (run_->matches.size() < r.total) {
        if (r.rows.isEmpty())
            return give_up(tr("Yahoo Finance sent only %1 of %2 matches.")
                               .arg(ui::formatting::number(static_cast<double>(run_->matches.size()), 0),
                                    ui::formatting::number(r.total, 0)),
                           true);
        run_->query.offset += static_cast<int>(r.rows.size());
        run_->page_key = ScreenerService::instance().run(run_->query, /*force=*/true, run_->since);
        return;
    }
    finish();
}

void ScreenWatchService::on_failed(const QString& page_key, const QString& error) {
    if (run_ && page_key == run_->page_key)
        give_up(error, true);
}

void ScreenWatchService::finish() {
    const Run run = *std::exchange(run_, std::nullopt);
    const auto it = rows_.find(key(run.name));
    if (it == rows_.end())
        return;
    ScreenWatchRow& row = *it;
    // The first run is what later ones are compared with.
    const bool comparable = row.matches_at > 0 && row.query_key == run.definition;
    const auto change = comparable ? screen_watch::compare(screen_watch::from_json(row.matches_json), run.matches)
                                   : screen_watch::Change();
    // Told before it is written off: a crash in between repeats the message instead of losing it.
    if (change.any())
        announce(row.name, change, run.matches.size());
    row.query_key = run.definition;
    row.matches_json = screen_watch::to_json(run.matches);
    row.matches_at = row.last_run_at = QDateTime::currentSecsSinceEpoch();
    row.last_error.clear();
    if (!comparable) {
        row.seen_json = row.matches_json;
        row.seen_at = row.matches_at;
    }
    retry_.remove(it.key());
    store(row);
    LOG_INFO(kScreenWatchTag,
             logf("Watched screen run",
                  {{"matches", run.matches.size()}, {"new", change.added.size()}, {"dropped", change.dropped.size()}}));
    emit changed(row.name);
}

void ScreenWatchService::give_up(const QString& reason, bool again) {
    const Run run = *std::exchange(run_, std::nullopt);
    const auto it = rows_.find(key(run.name));
    if (it == rows_.end())
        return;
    it->last_error = reason;
    const QDateTime now = QDateTime::currentDateTimeUtc();
    if (again) {
        Retry& retry = retry_[it.key()];
        const int minutes = std::min(kScreenWatchRetryMin << std::min(retry.failures, 8), kScreenWatchRetryMaxMin);
        ++retry.failures;
        retry.at = now.addSecs(minutes * 60LL);
    } else {
        retry_.remove(it.key());
        it->last_run_at = now.toSecsSinceEpoch();
        it->query_key = run.definition; // other criteria are tried at once: follow_saved_screens()
    }
    store(*it);
    LOG_WARN(kScreenWatchTag, "A watched screen was not compared: " + reason.left(300));
    emit changed(it->name);
}

// ── Notifications ────────────────────────────────────────────────────────────

void ScreenWatchService::announce(const QString& name, const screen_watch::Change& change, qsizetype matches) {
    namespace fmt = ui::formatting;
    const auto list = [](const screen_watch::Matches& companies) {
        QStringList out;
        for (const screen_watch::Match& m : companies.first(std::min<qsizetype>(companies.size(), kScreenWatchListed)))
            out << (m.name.isEmpty() || m.name == m.symbol ? m.symbol : tr("%1 (%2)").arg(m.symbol, m.name));
        if (companies.size() > kScreenWatchListed)
            out << tr("and %1 more").arg(fmt::number(static_cast<double>(companies.size() - kScreenWatchListed), 0));
        return out.join(QStringLiteral(", "));
    };
    const auto count = [](qsizetype n) { return fmt::number(static_cast<double>(n), 0); };
    QStringList what, lines;
    if (!change.added.isEmpty()) {
        what << tr("%1 new").arg(count(change.added.size()));
        lines << tr("New: %1").arg(list(change.added));
    }
    if (!change.dropped.isEmpty()) {
        what << tr("%1 dropped out").arg(count(change.dropped.size()));
        lines << tr("Dropped out: %1").arg(list(change.dropped));
    }
    lines << tr("Matches now: %1").arg(count(matches));

    notifications::NotificationRequest req;
    req.title = tr("Screen \"%1\": %2").arg(name, what.join(QStringLiteral(", ")));
    req.message = lines.join(QLatin1Char('\n'));
    req.level = notifications::NotifLevel::Alert;
    req.trigger = notifications::NotifTrigger::PriceAlert; // the user's own market alerts share one switch
    notifications::NotificationService::instance().send(req);
    if (screen_watch_setting(QStringLiteral("notifications.inapp")) &&
        screen_watch_setting(QStringLiteral("notifications.price_alerts")))
        fincept::ui::ToastService::instance().post(fincept::ui::ToastService::Severity::Warning,
                                                   req.title + QLatin1Char('\n') + req.message,
                                                   QStringLiteral("scan:screen:%1").arg(name));
}

} // namespace fincept::services
