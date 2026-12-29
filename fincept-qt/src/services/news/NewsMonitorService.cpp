#include "services/news/NewsMonitorService.h"

#include "core/logging/Logger.h"
#include "services/cloud/CloudSyncEngine.h"
#include "services/news/NewsRuleMatch.h"
#include "storage/repositories/NewsMonitorRepository.h"
#include "ui/theme/ThemeTokens.h"

#include <QPair>
#include <QUuid>

#include <utility>

namespace fincept::services {

// Colours handed to new monitors in turn. A monitor's colour is stored with it,
// so it must not depend on the theme in effect when the monitor was created:
// these are the dark preset's categorical chart colours (fixed values, never
// the active theme's), drawn through ui::colors::legible() / tint() like any
// other identity colour.
const QStringList& monitor_colors() {
    static const QStringList colors = [] {
        QStringList out;
        for (const char* c : ui::THEME_OBSIDIAN.chart_palette)
            out << QString::fromLatin1(c);
        return out;
    }();
    return colors;
}

NewsMonitorService& NewsMonitorService::instance() {
    static NewsMonitorService s;
    return s;
}

NewsMonitorService::NewsMonitorService() {
    // Table now created by MigrationRunner v001 — no ensure_table() needed
    load_from_db();
    // A pull writes the table directly.
    connect(&cloud::CloudSyncEngine::instance(), &cloud::CloudSyncEngine::cloud_data_changed, this,
            [this](const QString& entity) {
                if (entity != QLatin1String("news_monitor"))
                    return;
                load_from_db();
                emit monitors_changed();
            });
}

void NewsMonitorService::load_from_db() {
    monitors_.clear();
    auto result = fincept::NewsMonitorRepository::instance().list_all();
    if (result.is_err())
        return;
    for (const auto& row : result.value()) {
        NewsMonitor m;
        m.id = row.id;
        m.label = row.label;
        m.keywords = row.keywords;
        m.color = row.color;
        m.enabled = row.enabled;
        monitors_.append(m);
    }
}

void NewsMonitorService::save_to_db(const NewsMonitor& m) {
    fincept::NewsMonitorRow row{m.id, m.label, m.keywords, m.color, m.enabled};
    fincept::NewsMonitorRepository::instance().upsert(row);
}

void NewsMonitorService::remove_from_db(const QString& id) {
    fincept::NewsMonitorRepository::instance().remove(id);
}

QVector<NewsMonitor> NewsMonitorService::get_monitors() const {
    return monitors_;
}

void NewsMonitorService::add_monitor(const QString& label, const QStringList& keywords, const QString& color) {
    NewsMonitor m;
    m.id = QUuid::createUuid().toString(QUuid::WithoutBraces).left(8);
    m.label = label;
    m.keywords = keywords;
    m.color = color.isEmpty() ? monitor_colors()[monitors_.size() % monitor_colors().size()] : color;
    m.enabled = true;
    monitors_.append(m);
    save_to_db(m);
    emit monitors_changed();
}

void NewsMonitorService::update_monitor(const NewsMonitor& monitor) {
    for (auto& m : monitors_) {
        if (m.id == monitor.id) {
            m = monitor;
            save_to_db(m);
            emit monitors_changed();
            return;
        }
    }
}

void NewsMonitorService::delete_monitor(const QString& id) {
    monitors_.erase(
        std::remove_if(monitors_.begin(), monitors_.end(), [&](const NewsMonitor& m) { return m.id == id; }),
        monitors_.end());
    remove_from_db(id);
    emit monitors_changed();
}

void NewsMonitorService::toggle_monitor(const QString& id) {
    for (auto& m : monitors_) {
        if (m.id == id) {
            m.enabled = !m.enabled;
            save_to_db(m);
            emit monitors_changed();
            return;
        }
    }
}

QMap<QString, QVector<NewsArticle>> NewsMonitorService::scan_monitors(const QVector<NewsMonitor>& monitors,
                                                                      const QVector<NewsArticle>& articles) const {
    QMap<QString, QVector<NewsArticle>> result;

    QVector<QPair<QString, news_rules::PhraseSet>> watched;
    for (const auto& mon : monitors) {
        const news_rules::PhraseSet words(mon.keywords);
        if (mon.enabled && !words.is_empty())
            watched.append({mon.id, words});
    }
    if (watched.isEmpty())
        return result;

    for (const auto& a : articles) {
        const auto text = news_rules::SearchText::of_article(a.headline, a.summary);
        for (const auto& w : std::as_const(watched))
            if (w.second.any_in(text))
                result[w.first].append(a);
    }
    return result;
}

} // namespace fincept::services
