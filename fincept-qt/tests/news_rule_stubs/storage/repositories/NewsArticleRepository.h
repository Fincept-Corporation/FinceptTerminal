#pragma once
// TEST STUB for tst_news_rule_service: the articles an earlier session stored.

#include "core/result/Result.h"

#include <QHash>
#include <QString>

namespace fincept {

class NewsArticleRepository {
  public:
    static NewsArticleRepository& instance() {
        static NewsArticleRepository r;
        return r;
    }
    Result<QHash<QString, qint64>> recent_ids(qint64) const { return Result<QHash<QString, qint64>>::ok(stored); }

    QHash<QString, qint64> stored;
};

} // namespace fincept
