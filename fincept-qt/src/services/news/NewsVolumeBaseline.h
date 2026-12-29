#pragma once
// NewsVolumeBaseline — how many articles a normal hour brings per category, from the
// stored hourly history (news_volume_hourly, last 7 days), and how far the last hour
// is from that. The News screen's volume indicators and the volume alerts judge by
// the same numbers.

#include "services/news/NewsAnalytics.h"
#include "services/news/NewsService.h"

#include <QHash>
#include <QPair>
#include <QString>
#include <QVector>

namespace fincept::services {

struct NewsVolumeBaselines {
    /// With fewer recorded hours than this a category is not judged.
    static constexpr int kMinHours = 24;

    QHash<QString, news_analytics::Baseline> by_category;
    int observed_hours = 0; ///< hours of the last 7 days in which a fetch recorded volume

    /// Read the history. Worker thread (SQLite).
    static NewsVolumeBaselines load(qint64 now);

    /// Every judged category with the z-score of its article count in the hour before
    /// `now`, highest first. `articles` must be the complete list: a list still being
    /// fetched counts too few.
    QVector<QPair<QString, double>> z_scores(const QVector<NewsArticle>& articles, qint64 now) const;
};

} // namespace fincept::services
