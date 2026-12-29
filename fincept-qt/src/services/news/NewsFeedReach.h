// src/services/news/NewsFeedReach.h
//
// From when on all items of a feed are known. A feed lists its newest items only, a busy one nothing
// older than an hour: what it published before the terminal was started is missing, and the stored
// articles of earlier sessions do not fill that hole. The counts of two hours can be compared only
// where both hours were seen. Pure (Qt Core); unit-tested in tests/tst_news_signals.cpp.
#pragma once

#include <QVector>

#include <algorithm>

namespace fincept::services::news_feed {

class FeedReach {
  public:
    /// One answer of the feed: the times (unix seconds) of its dated items.
    void add(const QVector<qint64>& times) {
        if (times.isEmpty())
            return;
        const auto [oldest, newest] = std::minmax_element(times.cbegin(), times.cend());
        // A list that goes back to the one before it continues it; else items were missed in between.
        since_ = since_ > 0 && *oldest <= newest_ ? std::min(since_, *oldest) : *oldest;
        newest_ = std::max(newest_, *newest);
    }

    /// 0 = nothing is known yet.
    qint64 since() const { return since_; }

  private:
    qint64 since_ = 0;
    qint64 newest_ = 0;
};

} // namespace fincept::services::news_feed
