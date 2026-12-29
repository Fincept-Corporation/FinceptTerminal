// src/services/equity/NewsTone.h
//
// Which of a company's headlines have a tone, and the tone of all of them together. The model reads
// English only: a headline in another language is not neutral, it is not scored, and counts in no
// average. Pure (Qt Core); unit-tested in tests/tst_news_tone.cpp.
#pragma once

#include "services/equity/EquityResearchModels.h"
#include "services/news/NewsLanguage.h"

#include <QString>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <limits>

namespace fincept::services::equity {

/// The language of the text, with the language of the edition it came from (`a.language`, may be
/// empty) as a hint, and whether its tone can be scored.
inline void read_language(NewsArticle& a) {
    a.language = news_lang::detect((a.title + QLatin1Char(' ') + a.description).left(600), a.language).code;
    a.scored = news_lang::sentiment_supported(a.language);
}

struct NewsTone {
    int bullish = 0;
    int bearish = 0;
    int neutral = 0;
    int not_scored = 0;                                           ///< in a language the model does not read
    double mean = std::numeric_limits<double>::quiet_NaN();       ///< of the scored ones, -1..1
    double by_recency = std::numeric_limits<double>::quiet_NaN(); ///< the same, recent headlines counting more
    double confidence = 0.0;                                      ///< share of the scored ones that are not neutral

    int scored() const { return bullish + bearish + neutral; }
};

/// A headline's weight halves every so many days, so that this week's news is not outvoted by a
/// fortnight-old story. One without a date counts as one half-life old.
constexpr double kNewsHalfLifeDays = 3.0;

inline NewsTone news_tone(const QVector<NewsArticle>& articles, qint64 now_secs) {
    NewsTone t;
    double sum = 0.0, weights = 0.0, weighted = 0.0;
    for (const NewsArticle& a : articles) {
        if (!a.scored) {
            ++t.not_scored;
            continue;
        }
        ++(a.sentiment == QLatin1String("BULLISH")   ? t.bullish
           : a.sentiment == QLatin1String("BEARISH") ? t.bearish
                                                     : t.neutral);
        const qint64 ts = news_timestamp(a.published_date);
        const double age_days =
            ts > 0 ? static_cast<double>(std::max<qint64>(0, now_secs - ts)) / 86400.0 : kNewsHalfLifeDays;
        const double w = std::pow(0.5, age_days / kNewsHalfLifeDays);
        sum += a.sentiment_score;
        weights += w;
        weighted += w * a.sentiment_score;
    }
    if (const int n = t.scored(); n > 0) {
        t.mean = sum / n;
        t.by_recency = weights > 0.0 ? weighted / weights : t.mean;
        t.confidence = static_cast<double>(t.bullish + t.bearish) / n;
    }
    return t;
}

} // namespace fincept::services::equity
