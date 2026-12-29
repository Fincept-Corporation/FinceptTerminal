#include "services/news/NewsVolumeBaseline.h"

#include "storage/repositories/NewsAnalyticsRepository.h"

#include <QSet>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::services {

NewsVolumeBaselines NewsVolumeBaselines::load(qint64 now) {
    // Observed hours (an "all" row exists for every hour a fetch saw), excluding the
    // hour being judged. A category without a row in an observed hour had no articles
    // then: zero.
    auto& repo = fincept::NewsAnalyticsRepository::instance();
    const qint64 hour_now = now - (now % 3600);
    const qint64 since = hour_now - 7LL * 86400;
    QSet<qint64> observed;
    if (auto all = repo.load_volume(since, QStringLiteral("all")); all.is_ok())
        for (const auto& r : all.value())
            if (r.hour_ts < hour_now - 3600)
                observed.insert(r.hour_ts);
    QHash<QString, QHash<qint64, int>> per_category;
    if (auto cat = repo.load_volume(since, QStringLiteral("cat")); cat.is_ok())
        for (const auto& r : cat.value())
            per_category[r.key][r.hour_ts] = r.count;

    NewsVolumeBaselines out;
    out.observed_hours = static_cast<int>(observed.size());
    for (auto it = per_category.cbegin(); it != per_category.cend(); ++it) {
        QVector<int> counts;
        counts.reserve(observed.size());
        for (const qint64 h : std::as_const(observed))
            counts.append(it.value().value(h, 0));
        out.by_category.insert(it.key(), news_analytics::baseline_of(counts));
    }
    return out;
}

QVector<QPair<QString, double>> NewsVolumeBaselines::z_scores(const QVector<NewsArticle>& articles, qint64 now) const {
    QHash<QString, int> last_hour;
    for (const auto& a : articles)
        if (!a.undated && a.sort_ts >= now - 3600) // an undated item's time is only when we first saw it
            ++last_hour[a.category];
    QVector<QPair<QString, double>> out;
    for (auto it = last_hour.cbegin(); it != last_hour.cend(); ++it) {
        const double z = news_analytics::zscore(it.value(), by_category.value(it.key()), kMinHours, 0.5);
        if (!std::isnan(z))
            out.append({it.key(), z});
    }
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
    return out;
}

} // namespace fincept::services
