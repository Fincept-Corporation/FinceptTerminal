#pragma once
// TEST STUB for tst_news_rule_service: the z-scores are the ones the test sets.

#include "services/news/NewsService.h"

#include <QPair>
#include <QString>
#include <QVector>

namespace fincept::services {

struct NewsVolumeBaselines {
    static QVector<QPair<QString, double>>& scores() {
        static QVector<QPair<QString, double>> s;
        return s;
    }
    static NewsVolumeBaselines load(qint64) { return {}; }
    QVector<QPair<QString, double>> z_scores(const QVector<NewsArticle>&, qint64) const { return scores(); }
};

} // namespace fincept::services
