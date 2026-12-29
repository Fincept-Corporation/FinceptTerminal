#pragma once
// TEST STUB for tst_news_rule_service: the article fields the rules read, and a news service
// that is in the state the test says.

#include <QString>
#include <QStringList>
#include <QVector>

namespace fincept::services {

struct NewsArticle {
    QString id;
    QString headline;
    QString summary;
    QString source;
    QString category;
    QString region;
    QString lang;
    QStringList tickers;
    qint64 sort_ts = 0;
    bool sentiment_scored = false;
    double sentiment_score = 0.0;
    bool undated = false;
};

class NewsService {
  public:
    static NewsService& instance() {
        static NewsService s;
        return s;
    }
    bool fetch_running() const { return running; }
    bool has_current_list() const { return current_list; }

    bool running = false;
    bool current_list = false;
};

} // namespace fincept::services
