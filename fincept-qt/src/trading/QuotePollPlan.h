#pragma once
// QuotePollPlan — which prices to ask a broker for by REST, and when.
//
// The live feed delivers most prices. What is left for REST: brokers without a feed, a feed that is
// down, and the symbols a feed leaves out (an index it does not carry, more symbols than the plan
// allows). Those used to be asked for every five minutes, whatever the reason.
//
// Header-only, Qt Core only; time is passed in. Covered by tests/tst_quote_poll_plan.cpp.

#include <QHash>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include <algorithm>

namespace fincept::trading {

class QuotePollPlan {
  public:
    static constexpr qint64 kFastMs = 3'000;     // the symbol on screen, an algo's symbol
    static constexpr qint64 kUsualMs = 10'000;   // the rest of the watchlist
    static constexpr qint64 kClosedMs = 300'000; // its market is closed
    static constexpr qint64 kFedMs = 300'000;    // the live feed delivers it, but has been quiet
    static constexpr qint64 kFedClosedMs = 1'800'000;
    static constexpr qint64 kLongestPauseMs = 60'000;

    struct Want {
        QString symbol;
        bool fast = false;
        bool market_open = true;
    };

    /// A broker that counts every quoted symbol against a small allowance: ask for no more
    /// than this many a minute. 0 = no such limit.
    void set_symbols_per_minute(int limit) { per_minute_ = limit; }

    /// What to ask for now, the most urgent first. Empty = nothing is due yet.
    QStringList due(const QVector<Want>& wanted, bool feed_up, qint64 now_ms) const {
        if (now_ms < resume_ms_)
            return {};
        struct Late {
            double by; // times its waiting time
            QString symbol;
        };
        QVector<Late> fast, usual;
        for (const Want& w : wanted) {
            const auto last = last_ms_.constFind(w.symbol);
            const double by = last == last_ms_.constEnd() ? 1e9 : double(now_ms - *last) / double(wait_ms(w, feed_up));
            if (by >= 1.0)
                (w.fast ? fast : usual).append({by, w.symbol});
        }
        // In turns: with a small allowance a long watchlist must not hold up the screen.
        for (QVector<Late>* late : {&fast, &usual})
            std::stable_sort(late->begin(), late->end(), [](const Late& a, const Late& b) { return a.by > b.by; });
        QStringList out;
        const qsizetype limit = per_minute_ > 0 ? std::max(1, per_minute_ / 4) : wanted.size();
        for (qsizetype i = 0; i < std::max(fast.size(), usual.size()); ++i) {
            for (const QVector<Late>* late : {&fast, &usual}) {
                if (i < late->size() && out.size() < limit)
                    out.append(late->at(i).symbol);
            }
        }
        return out;
    }

    /// A price arrived, from the live feed or from a poll.
    void note_quote(const QString& symbol, bool from_feed, qint64 now_ms) {
        last_ms_.insert(symbol, now_ms);
        if (from_feed)
            fed_.insert(symbol);
    }

    /// The broker answered a poll for `symbols` after `took_ms`. A broker that needs seconds, or
    /// refuses (`ok` false: a rate limit, an outage), is asked less often.
    void note_poll(const QStringList& symbols, bool ok, qint64 took_ms, qint64 now_ms) {
        for (const QString& s : symbols)
            last_ms_.insert(s, now_ms);
        refused_ = ok ? 0 : std::min(refused_ + 1, 5);
        qint64 pause = ok ? 2 * took_ms : kFastMs << refused_; // 6, 12, 24, 48, 96 s
        if (per_minute_ > 0)
            pause = std::max<qint64>(pause, symbols.size() * 60'000 / per_minute_);
        resume_ms_ = now_ms + std::min(pause, kLongestPauseMs);
    }

    /// The live feed went down, or a new one knows nothing yet: everything is due.
    void restart() {
        last_ms_.clear();
        fed_.clear();
    }

    /// Forget symbols nobody asks for any more.
    void keep_only(const QSet<QString>& symbols) {
        last_ms_.removeIf([&symbols](const auto& it) { return !symbols.contains(it.key()); });
        fed_.intersect(symbols);
    }

  private:
    qint64 wait_ms(const Want& w, bool feed_up) const {
        if (feed_up && fed_.contains(w.symbol))
            return w.market_open ? kFedMs : kFedClosedMs;
        if (!w.market_open)
            return kClosedMs;
        return w.fast ? kFastMs : kUsualMs;
    }

    QHash<QString, qint64> last_ms_; // symbol → last price or last time it was asked for
    QSet<QString> fed_;              // the live feed has delivered these since it came up
    qint64 resume_ms_ = 0;
    int refused_ = 0; // polls refused in a row
    int per_minute_ = 0;
};

} // namespace fincept::trading
