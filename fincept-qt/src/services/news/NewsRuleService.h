#pragma once
// NewsRuleService — the user's news alerts, whether or not the News screen is open.
//
// Rules are the enabled keyword monitors (NewsMonitorService) and the saved searches
// whose alert is on (this service owns that list, news_saved_searches). While there is
// at least one rule it listens to `news:general` — what every News screen, dashboard
// tile and refresh publishes — and asks for a fetch only when nobody has fetched for
// ten minutes. Without a rule it does nothing.
//
// NewsRuleEngine decides what fires. One rule sends at most one notification per fetch
// (several matches are listed in it): a desktop notification, the bell and the user's
// channels, all under one switch, `notifications.news_monitors`, which is on by default.
//
// GUI thread; database reads run on workers.

#include "services/news/NewsRuleEngine.h"
#include "services/news/NewsService.h"
#include "storage/repositories/NewsAnalyticsRepository.h"

#include <QHash>
#include <QObject>
#include <QPair>
#include <QString>
#include <QVector>

class QTimer;

namespace fincept::services {

class NewsRuleService : public QObject {
    Q_OBJECT
  public:
    static NewsRuleService& instance();

    /// Load the rules and watch the news for them. Idempotent and cheap (deferred to the
    /// event loop); called at launch, and by the News screen.
    void start();

    /// Saved searches as last loaded or saved.
    QVector<fincept::NewsSavedSearchRow> saved_searches() const { return saved_; }
    /// Insert, or replace the one with the same id.
    void save_search(const fincept::NewsSavedSearchRow& row);
    void remove_search(const QString& id);

    /// The user's switch for monitors and saved alerts (Settings > Notifications).
    static bool notifications_on();
    static void turn_notifications_on();

  signals:
    void saved_searches_changed();

  private:
    NewsRuleService();
    Q_DISABLE_COPY(NewsRuleService)

    /// What the symbol index says about an alert's ticker.
    struct Ticker {
        QString name;           ///< company name; empty = not known
        bool looked_up = false; ///< false while the answer is pending
        bool known = false;     ///< the index carries this very symbol
    };

    void load_saved_searches();
    void rebuild_rules();
    news_rules::Rule rule_for(const fincept::NewsSavedSearchRow& row, const QJsonObject& alert,
                              QVector<QPair<QString, QString>>& named_tickers);
    void begin_watching();
    void stop_watching();
    void refresh_if_old();
    void on_news(const QVector<NewsArticle>& articles);
    void check_volume(const QVector<NewsArticle>& articles, qint64 now);
    void announce(const news_rules::RuleHit<NewsArticle>& hit);
    void announce(const news_rules::SpikeHit& spike);
    void notify(const QString& rule_id, const QString& title, const QString& message);
    void remember_notified();

    news_rules::RuleEngine<NewsArticle> engine_;
    QVector<fincept::NewsSavedSearchRow> saved_;
    QHash<QString, Ticker> tickers_;
    QTimer* timer_ = nullptr;
    bool started_ = false;
    bool at_launch_ = true; ///< until the rules of the last session have been loaded
    bool watching_ = false;
    int watch_round_ = 0; ///< a stop drops the answer of a begin still under way
};

} // namespace fincept::services
