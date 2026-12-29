#pragma once
// BarsFetchQueue: the order in which charts are asked for.
//
// The yfinance daemon works on one request at a time and answers it only when all of
// it is done. Quotes, sparklines and every price history of a refresh used to share one
// request, so the slowest chart held back all prices. Bars now go out in small requests,
// one at a time: a quote refresh waits for no more than the one that is running, and one
// slow symbol delays nobody else's answer.
//
// Not thread-safe (used on MarketDataService's thread). Qt Core only:
// tests/tst_bars_fetch_queue.cpp.

#include <QQueue>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include <optional>
#include <utility>

namespace fincept::services {

/// One price history to fetch. `topic` is its hub topic and identifies it.
struct BarsHistory {
    QString topic;
    QString symbol;
    QString period;
    QString interval;
};

/// One request to the daemon: a group of sparklines, or one history.
struct BarsRequest {
    QStringList sparklines; ///< symbols; empty when this is a history
    BarsHistory history;    ///< topic empty when these are sparklines
};

class BarsFetchQueue {
  public:
    /// Yahoo answers this many sparklines in one request.
    static constexpr int kSparklinesPerRequest = 20;
    /// A refresh asking for no more histories than this is a chart somebody just opened;
    /// one asking for more fills the columns of a table. The first goes ahead of the second.
    static constexpr int kFewHistories = 3;

    /// Queue what one refresh asks for. What is already waiting or being fetched is skipped:
    /// that answer serves this refresh too.
    void add(const QStringList& sparklines, const QVector<BarsHistory>& histories) {
        QStringList fresh;
        for (const QString& s : sparklines) {
            if (s.isEmpty() || pending_sparklines_.contains(s))
                continue;
            pending_sparklines_.insert(s);
            fresh.append(s);
        }
        for (qsizetype i = 0; i < fresh.size(); i += kSparklinesPerRequest)
            waiting_.enqueue(BarsRequest{fresh.mid(i, kSparklinesPerRequest), BarsHistory{}});

        QQueue<BarsRequest>& lane = histories.size() <= kFewHistories ? ahead_ : waiting_;
        for (const BarsHistory& h : histories) {
            if (h.topic.isEmpty() || pending_histories_.contains(h.topic))
                continue;
            pending_histories_.insert(h.topic);
            lane.enqueue(BarsRequest{QStringList{}, h});
        }
    }

    /// The next request, or nothing while one is out or nothing waits. The caller sends it
    /// and calls done() once it has ended, whether it was answered or failed.
    std::optional<BarsRequest> take() {
        if (out_ || (ahead_.isEmpty() && waiting_.isEmpty()))
            return std::nullopt;
        out_ = ahead_.isEmpty() ? waiting_.dequeue() : ahead_.dequeue();
        return out_;
    }

    /// The request take() handed out has ended: its topics may be asked for again.
    void done() {
        if (!out_)
            return;
        for (const QString& s : std::as_const(out_->sparklines))
            pending_sparklines_.remove(s);
        pending_histories_.remove(out_->history.topic);
        out_.reset();
    }

    /// Requests that have not been handed out yet.
    int waiting() const { return static_cast<int>(ahead_.size() + waiting_.size()); }

  private:
    QQueue<BarsRequest> ahead_;
    QQueue<BarsRequest> waiting_;
    std::optional<BarsRequest> out_;
    QSet<QString> pending_sparklines_; ///< waiting or out
    QSet<QString> pending_histories_;  ///< topics, waiting or out
};

} // namespace fincept::services
