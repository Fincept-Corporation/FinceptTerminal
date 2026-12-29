#pragma once
// StreamFeedState — are prices really arriving from an exchange's stream process?
//
// The stream script says so itself, every 5 s and at once when it changes (the "feed"
// line of scripts/exchange/ws_stream.py, rules in feed_health.py). This adds what only
// the terminal can see: the reports stop coming (the process hangs), or they come late
// (the terminal is behind). Qt Core only; no clock of its own.

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QLatin1String>
#include <QString>
#include <QStringList>
#include <QVariant>

#include <algorithm>

namespace fincept::trading {

class StreamFeedState {
  public:
    static constexpr int kCheckMs = 2000;         // interval of on_check() while a stream is up
    static constexpr int kLostAfterMs = 16000;    // three reports missed: not live
    static constexpr int kRestartAfterMs = 60000; // the process hangs: start a new one
    static constexpr qint64 kMaxLagMs = 10000;    // older than this when read: not live

    /// A new stream process: nothing is known yet.
    void reset() { *this = StreamFeedState(); }

    /// A "feed" line, read at `now_ms`. True when what is shown to the user changes.
    bool on_report(const QJsonObject& msg, qint64 now_ms) {
        const StreamFeedState before = *this;
        known_ = true;
        missed_checks_ = 0;
        const qint64 sent_ms = msg.value(QLatin1String("time_ms")).toVariant().toLongLong();
        lag_ms_ = sent_ms > 0 ? std::max<qint64>(0, now_ms - sent_ms) : 0;
        reported_live_ = msg.value(QLatin1String("live")).toBool();
        reported_code_ = msg.value(QLatin1String("code")).toString();
        detail_ = msg.value(QLatin1String("detail")).toString();
        silent_s_ = std::max(0, msg.value(QLatin1String("silent_s")).toInt());
        stale_.clear();
        for (const QJsonValue& v : msg.value(QLatin1String("stale")).toArray())
            stale_ << v.toString();
        return before.live() != live() || before.code() != code() || before.stale_ != stale_;
    }

    /// kCheckMs went by. Checks are counted, not clock time: after the computer slept
    /// the first report is seconds away, not overdue by hours. True when live() changes.
    bool on_check() {
        const bool before = live();
        ++missed_checks_;
        return before != live();
    }

    /// False for a stream that sends no reports (a broker bridge): its own connected
    /// flag is all there is.
    bool known() const { return known_; }
    bool live() const { return !known_ || (reported_live_ && !lost() && !late()); }
    bool lost() const { return known_ && missed_checks_ * kCheckMs >= kLostAfterMs; }
    bool hung() const { return known_ && missed_checks_ * kCheckMs >= kRestartAfterMs; }
    bool late() const { return known_ && lag_ms_ >= kMaxLagMs; }

    /// live · starting · failing · silent · no_answer · no_market (feed_health.py), plus
    /// lost (no reports) and late.
    QString code() const {
        if (!known_)
            return QStringLiteral("live");
        if (lost())
            return QStringLiteral("lost");
        if (reported_live_ && late())
            return QStringLiteral("late");
        return reported_code_;
    }
    /// The library's own words for the last failure (tooltip / log, not a sentence).
    QString detail() const { return detail_; }
    /// Seconds without a price when the last report was made.
    int silent_s() const { return silent_s_; }
    /// How far behind the stream the terminal was at the last report.
    qint64 lag_ms() const { return lag_ms_; }
    /// Channels of the pair on screen that do not update: orderbook, trades, ohlcv.
    QStringList stale_channels() const { return stale_; }

  private:
    bool known_ = false;
    bool reported_live_ = false;
    int missed_checks_ = 0;
    int silent_s_ = 0;
    qint64 lag_ms_ = 0;
    QString reported_code_;
    QString detail_;
    QStringList stale_;
};

/// A streamed price may fill a PAPER order while it is at most this old; an older one is
/// asked for again first. (A LIVE order is priced by the exchange, never from here.)
inline constexpr qint64 kPaperPriceMaxAgeMs = 10000;

/// Age of a price received at `received_ms` over a stream that is `lag_ms` behind; -1 when
/// there is none, or when the clock was set back since and the age is unknown.
inline qint64 stream_price_age_ms(qint64 received_ms, qint64 now_ms, qint64 lag_ms) {
    if (received_ms <= 0 || now_ms < received_ms)
        return -1;
    return now_ms - received_ms + std::max<qint64>(0, lag_ms);
}

inline bool stream_price_fills_paper(qint64 age_ms) {
    return age_ms >= 0 && age_ms <= kPaperPriceMaxAgeMs;
}

/// A print replayed when a subscription starts is the last trade, not the price now.
/// Exchanges without a trade time (0) and a clock that is behind count as current.
inline bool stream_trade_is_current(qint64 trade_ms, qint64 now_ms) {
    return trade_ms <= 0 || now_ms - trade_ms <= kPaperPriceMaxAgeMs;
}

} // namespace fincept::trading
