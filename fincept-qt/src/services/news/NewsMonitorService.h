#pragma once
#include "services/news/NewsService.h"

#include <QMap>
#include <QObject>
#include <QString>
#include <QVector>

namespace fincept::services {

struct NewsMonitor {
    QString id;
    QString label;
    QStringList keywords;
    QString color;
    bool enabled = true;
};

const QStringList& monitor_colors();

class NewsMonitorService : public QObject {
    Q_OBJECT
  public:
    static NewsMonitorService& instance();

    QVector<NewsMonitor> get_monitors() const;
    void add_monitor(const QString& label, const QStringList& keywords, const QString& color = {});
    void update_monitor(const NewsMonitor& monitor);
    void delete_monitor(const QString& id);
    void toggle_monitor(const QString& id);

    /// Scan articles against all enabled monitors; returns monitor_id → matching articles.
    /// Words match as in NewsRuleMatch.h, so what the screen marks is what notifies.
    QMap<QString, QVector<NewsArticle>> scan_monitors(const QVector<NewsMonitor>& monitors,
                                                      const QVector<NewsArticle>& articles) const;

  signals:
    /// The monitors changed: edited here, or brought by the cloud sync.
    void monitors_changed();

  private:
    NewsMonitorService();

    QVector<NewsMonitor> monitors_;
    void load_from_db();
    void save_to_db(const NewsMonitor& m);
    void remove_from_db(const QString& id);
};

} // namespace fincept::services
