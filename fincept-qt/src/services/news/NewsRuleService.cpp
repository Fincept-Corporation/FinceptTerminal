#include "services/news/NewsRuleService.h"

#include "core/logging/Logger.h"
#include "datahub/DataHub.h"
#include "datahub/DataHubMetaTypes.h"
#include "services/instruments/InstrumentResolver.h"
#include "services/news/NewsMonitorService.h"
#include "services/news/NewsSymbolDirectory.h"
#include "services/news/NewsVolumeBaseline.h"
#include "services/notifications/NotificationService.h"
#include "storage/repositories/NewsArticleRepository.h"
#include "storage/repositories/SettingsRepository.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/notifications/NotificationService.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QTime>
#include <QTimer>
#include <QtConcurrent>

#include <algorithm>
#include <utility>

namespace fincept::services {

namespace {

constexpr const char* kNewsRulesTag = "NewsRules";
constexpr int kNewsRulesTickMs = 60 * 1000;
constexpr qint64 kNewsRulesRefreshMs = 10LL * 60 * 1000;
constexpr int kNewsRulesListed = 5; ///< headlines written out in one notification

QString news_rules_topic() {
    return QStringLiteral("news:general");
}

/// Not under "notifications.": that prefix is synced to the cloud, this is local state.
QString news_rules_state_key() {
    return QStringLiteral("news_rules.notified");
}

QString news_rules_switch_key() {
    return QStringLiteral("notifications.news_monitors");
}

bool news_rules_setting(const QString& key, bool def) {
    const auto r = fincept::SettingsRepository::instance().get(key);
    return r.is_ok() && !r.value().isEmpty() ? r.value() == QLatin1String("1") : def;
}

QString news_rules_shorten(const QString& text, int max_chars) {
    return text.size() <= max_chars ? text : text.left(max_chars - 1).trimmed() + QChar(0x2026);
}

} // namespace

NewsRuleService& NewsRuleService::instance() {
    static NewsRuleService s;
    return s;
}

NewsRuleService::NewsRuleService() : QObject(nullptr) {}

bool NewsRuleService::notifications_on() {
    return news_rules_setting(news_rules_switch_key(), true);
}

void NewsRuleService::turn_notifications_on() {
    auto r = fincept::SettingsRepository::instance().set(news_rules_switch_key(), QStringLiteral("1"),
                                                         QStringLiteral("notifications"));
    if (r.is_err())
        LOG_WARN(kNewsRulesTag, "Could not turn news notifications on: " + QString::fromStdString(r.error()));
}

void NewsRuleService::start() {
    if (started_)
        return;
    started_ = true;
    timer_ = new QTimer(this);
    timer_->setInterval(kNewsRulesTickMs);
    timer_->setTimerType(Qt::VeryCoarseTimer);
    connect(timer_, &QTimer::timeout, this, &NewsRuleService::refresh_if_old);
    // Deferred: callers include startup code that should not wait on SQLite.
    QTimer::singleShot(0, this, [this]() { load_saved_searches(); });
}

// ── Saved searches ───────────────────────────────────────────────────────────

void NewsRuleService::load_saved_searches() {
    QPointer<NewsRuleService> self = this;
    (void)QtConcurrent::run([self]() {
        auto r = fincept::NewsAnalyticsRepository::instance().list_saved_searches();
        QVector<fincept::NewsSavedSearchRow> rows;
        if (r.is_ok())
            rows = r.value();
        else
            LOG_WARN(kNewsRulesTag, "Loading saved news searches failed: " + QString::fromStdString(r.error()));
        if (!self)
            return;
        QMetaObject::invokeMethod(
            self,
            [self, rows]() {
                if (!self)
                    return;
                // One saved while the list was being read stays.
                const auto saved_meanwhile = self->saved_;
                self->saved_ = rows;
                for (const auto& row : saved_meanwhile)
                    if (std::none_of(rows.cbegin(), rows.cend(), [&row](const auto& x) { return x.id == row.id; }))
                        self->saved_.append(row);
                emit self->saved_searches_changed();
                connect(&NewsMonitorService::instance(), &NewsMonitorService::monitors_changed, self,
                        &NewsRuleService::rebuild_rules);
                connect(&NewsSymbolDirectory::instance(), &NewsSymbolDirectory::dictionary_changed, self,
                        &NewsRuleService::rebuild_rules);
                self->rebuild_rules();
                self->at_launch_ = false;
            },
            Qt::QueuedConnection);
    });
}

void NewsRuleService::save_search(const fincept::NewsSavedSearchRow& row) {
    const auto it = std::find_if(saved_.begin(), saved_.end(), [&row](const auto& x) { return x.id == row.id; });
    if (it != saved_.end())
        *it = row;
    else
        saved_.append(row);
    (void)QtConcurrent::run([row]() {
        auto r = fincept::NewsAnalyticsRepository::instance().save_saved_search(row);
        if (r.is_err())
            LOG_WARN(kNewsRulesTag, "Saving a news search failed: " + QString::fromStdString(r.error()));
    });
    emit saved_searches_changed();
    if (!at_launch_)
        rebuild_rules();
}

void NewsRuleService::remove_search(const QString& id) {
    saved_.erase(std::remove_if(saved_.begin(), saved_.end(), [&id](const auto& x) { return x.id == id; }),
                 saved_.end());
    (void)QtConcurrent::run([id]() { (void)fincept::NewsAnalyticsRepository::instance().remove_saved_search(id); });
    emit saved_searches_changed();
    if (!at_launch_)
        rebuild_rules();
}

// ── Rules ────────────────────────────────────────────────────────────────────

void NewsRuleService::rebuild_rules() {
    QVector<news_rules::Rule> rules;
    for (const NewsMonitor& m : NewsMonitorService::instance().get_monitors()) {
        news_rules::Rule r;
        r.id = m.id;
        r.label = m.label;
        r.phrases = news_rules::PhraseSet(m.keywords);
        if (m.enabled && !r.phrases.is_empty())
            rules.append(r);
    }
    QVector<QPair<QString, QString>> named_tickers;
    for (const auto& row : std::as_const(saved_)) {
        const QJsonObject alert = QJsonDocument::fromJson(row.alert_json.toUtf8()).object();
        if (alert.value(QLatin1String("enabled")).toBool())
            rules.append(rule_for(row, alert, named_tickers));
    }
    const bool any = !rules.isEmpty();
    engine_.set_rules(std::move(rules));
    NewsSymbolDirectory::instance().set_alert_symbols(named_tickers);
    if (any)
        begin_watching();
    else
        stop_watching();
}

news_rules::Rule NewsRuleService::rule_for(const fincept::NewsSavedSearchRow& row, const QJsonObject& alert,
                                           QVector<QPair<QString, QString>>& named_tickers) {
    news_rules::Rule rule = news_rules::saved_alert_rule(row.id, row.name, alert);
    if (rule.securities.isEmpty())
        return rule;
    // Articles are tagged with one listing per company ("Infosys" is INFY.NS), so an alert on
    // another listing of it (INFY in New York) is matched through the company's name.
    const QString symbol = rule.securities.first();
    QString name = alert.value(QLatin1String("symbol_name")).toString().trimmed();
    bool unknown_code = false; // a bare code the index does not have: possibly that of another market
    if (name.isEmpty()) {
        const auto it = tickers_.constFind(symbol);
        if (it == tickers_.constEnd()) {
            tickers_.insert(symbol, {});
            InstrumentResolver::instance().resolve_stored(symbol, {}, this, [this, symbol](const ResolveResult& r) {
                Ticker t;
                t.looked_up = true;
                t.known = r.exact && !r.matches.isEmpty();
                if (t.known)
                    t.name = r.matches.first().name;
                tickers_.insert(symbol, t);
                rebuild_rules();
            });
        } else {
            name = it->name;
            unknown_code = it->looked_up && !it->known;
        }
    }
    const auto directory = NewsSymbolDirectory::current();
    const QString tagged_as = !name.isEmpty() ? directory->symbol_for_name(name)
                              : unknown_code  ? directory->resolve(symbol)
                                              : QString();
    if (!tagged_as.isEmpty() && !rule.securities.contains(tagged_as))
        rule.securities.append(tagged_as);
    // An unknown code that stands for a listing the tagger has stays out of the tagger's
    // table: registered there, it would take that listing's place.
    if (!unknown_code || tagged_as.isEmpty() || tagged_as == symbol)
        named_tickers.append({symbol, name});
    return rule;
}

// ── Watching ─────────────────────────────────────────────────────────────────

void NewsRuleService::begin_watching() {
    if (watching_)
        return;
    watching_ = true;
    const int round = ++watch_round_;
    const bool at_launch = at_launch_;
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    if (const auto r = fincept::SettingsRepository::instance().get(news_rules_state_key()); r.is_ok())
        engine_.restore_notified(r.value().toUtf8(), now);
    // What an earlier session stored is not news to the user.
    QPointer<NewsRuleService> self = this;
    (void)QtConcurrent::run([self, round, at_launch, now]() {
        const auto stored = fincept::NewsArticleRepository::instance().recent_ids(now - news_rules::kWatchingMaxAgeSec -
                                                                                  news_rules::kGapSec);
        if (!self)
            return;
        const QHash<QString, qint64> ids = stored.is_ok() ? stored.value() : QHash<QString, qint64>();
        QMetaObject::invokeMethod(
            self,
            [self, round, at_launch, ids]() {
                if (!self || !self->watching_ || self->watch_round_ != round)
                    return;
                for (auto it = ids.cbegin(); it != ids.cend(); ++it)
                    self->engine_.mark_known(it.key(), it.value());
                auto& hub = datahub::DataHub::instance();
                const auto current = hub.peek_raw(news_rules_topic()).value<QVector<NewsArticle>>();
                // A rule made while the terminal runs hears of later news only.
                if (!at_launch)
                    for (const auto& a : current)
                        self->engine_.mark_known(a.id, a.sort_ts);
                // A pattern subscription does not keep the topic refreshed; for a plain one the
                // hub would fetch every five minutes.
                hub.subscribe_pattern(self, news_rules_topic(), [self](const QString&, const QVariant& v) {
                    if (self)
                        self->on_news(v.value<QVector<NewsArticle>>());
                });
                // The first tick also makes the first request, a minute from now: launch is busy
                // enough, and by then the tagger knows the alerts' tickers.
                self->timer_->start();
                if (at_launch)
                    self->on_news(current);
            },
            Qt::QueuedConnection);
    });
}

void NewsRuleService::stop_watching() {
    if (!watching_)
        return;
    watching_ = false;
    ++watch_round_;
    timer_->stop();
    datahub::DataHub::instance().unsubscribe_pattern(this, news_rules_topic());
}

void NewsRuleService::refresh_if_old() {
    if (!notifications_on() || NewsService::instance().fetch_running())
        return;
    auto& hub = datahub::DataHub::instance();
    const qint64 age = hub.age_ms(news_rules_topic());
    if (age < 0 || age >= kNewsRulesRefreshMs)
        hub.request(news_rules_topic()); // not forced: the hub's pacing and back-off apply
}

void NewsRuleService::on_news(const QVector<NewsArticle>& articles) {
    // Not a partial list (the complete one follows), nor the stored articles shown until the
    // first fetch of the session is in.
    const NewsService& news = NewsService::instance();
    if (articles.isEmpty() || news.fetch_running() || !news.has_current_list())
        return;
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    if (!notifications_on()) {
        engine_.pass_over(articles, now);
        return;
    }
    const auto hits = engine_.look(articles, now, QTime::currentTime().hour());
    for (const auto& hit : hits)
        announce(hit);
    if (!hits.isEmpty())
        remember_notified();
    if (engine_.wants_volume())
        check_volume(articles, now);
}

void NewsRuleService::check_volume(const QVector<NewsArticle>& articles, qint64 now) {
    QPointer<NewsRuleService> self = this;
    (void)QtConcurrent::run([self, articles, now]() {
        const auto z_scores = NewsVolumeBaselines::load(now).z_scores(articles, now);
        if (!self)
            return;
        QMetaObject::invokeMethod(
            self,
            [self, z_scores, now]() {
                if (!self || !self->watching_)
                    return;
                const auto spikes = self->engine_.look_at_volume(z_scores, now, QTime::currentTime().hour());
                for (const auto& spike : spikes)
                    self->announce(spike);
                if (!spikes.isEmpty())
                    self->remember_notified();
            },
            Qt::QueuedConnection);
    });
}

// ── Notifications ────────────────────────────────────────────────────────────

void NewsRuleService::announce(const news_rules::RuleHit<NewsArticle>& hit) {
    const bool monitor = hit.kind == news_rules::Rule::Kind::Monitor;
    const int count = static_cast<int>(hit.articles.size());
    if (count == 1) {
        const NewsArticle& a = hit.articles.first();
        const QString headline = news_rules_shorten(a.headline, 90);
        QString detail = a.source;
        if (monitor && !a.summary.isEmpty())
            detail = news_rules_shorten(a.summary, 160);
        else if (!monitor && a.sentiment_scored)
            detail = tr("%1 · tone %2").arg(a.source, ui::formatting::number(a.sentiment_score, 2));
        notify(hit.rule_id,
               monitor ? tr("WATCH \"%1\": %2").arg(hit.label, headline)
                       : tr("ALERT \"%1\": %2").arg(hit.label, headline),
               detail);
        return;
    }
    QStringList lines;
    for (int i = 0; i < std::min(count, kNewsRulesListed); ++i) {
        const NewsArticle& a = hit.articles.at(i);
        lines << tr("%1 (%2)").arg(news_rules_shorten(a.headline, 90), a.source);
    }
    if (count > kNewsRulesListed)
        lines << tr("and %1 more").arg(ui::formatting::number(count - kNewsRulesListed, 0));
    const QString n = ui::formatting::number(count, 0);
    notify(hit.rule_id,
           monitor ? tr("WATCH \"%1\": %2 new articles").arg(hit.label, n)
                   : tr("ALERT \"%1\": %2 new articles").arg(hit.label, n),
           lines.join(QLatin1Char('\n')));
}

void NewsRuleService::announce(const news_rules::SpikeHit& spike) {
    notify(
        spike.rule_id, tr("ALERT \"%1\": %2 news spike").arg(spike.label, spike.category),
        tr("Last-hour volume is %1 standard deviations above the baseline.").arg(ui::formatting::number(spike.z, 1)));
}

void NewsRuleService::notify(const QString& rule_id, const QString& title, const QString& message) {
    if (news_rules_setting(QStringLiteral("notifications.inapp"), true))
        fincept::ui::ToastService::instance().post(fincept::ui::ToastService::Severity::Warning,
                                                   title + QLatin1Char('\n') + message,
                                                   QStringLiteral("scan:news-rule:%1").arg(rule_id));
    notifications::NotificationRequest req;
    req.title = title;
    req.message = message;
    req.level = notifications::NotifLevel::Alert;
    req.trigger = notifications::NotifTrigger::NewsRule;
    notifications::NotificationService::instance().send(req);
    LOG_INFO(kNewsRulesTag, logf("News rule fired", {{"rule", rule_id}}));
}

void NewsRuleService::remember_notified() {
    auto r = fincept::SettingsRepository::instance().set(
        news_rules_state_key(), QString::fromUtf8(engine_.notified_json()), QStringLiteral("news"));
    if (r.is_err())
        LOG_WARN(kNewsRulesTag, "Could not record what was notified: " + QString::fromStdString(r.error()));
}

} // namespace fincept::services
