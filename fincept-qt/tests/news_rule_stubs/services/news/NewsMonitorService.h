#pragma once
// TEST STUB for tst_news_rule_service: keyword monitors without their table.

#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>

namespace fincept::services {

struct NewsMonitor {
    QString id;
    QString label;
    QStringList keywords;
    QString color;
    bool enabled = true;
};

class NewsMonitorService : public QObject {
    Q_OBJECT
  public:
    static NewsMonitorService& instance() {
        static NewsMonitorService s;
        return s;
    }
    QVector<NewsMonitor> get_monitors() const { return monitors_; }
    void set_monitors(const QVector<NewsMonitor>& monitors) {
        monitors_ = monitors;
        emit monitors_changed();
    }

  signals:
    void monitors_changed();

  private:
    QVector<NewsMonitor> monitors_;
};

} // namespace fincept::services
