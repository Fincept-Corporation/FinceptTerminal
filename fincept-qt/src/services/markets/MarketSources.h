#pragma once
// MarketSources — who is asked for prices when Yahoo Finance has none, and in which order.
//
// A connected broker needs nothing but the user's login. The others are data providers the user has
// a key for (Settings › Credentials). Left out on purpose: providers whose usual plan only has the
// last close (Alpha Vantage), which is no substitute for a quote.
//
// Qt Core only: tests/tst_market_fallback_rules.cpp.

#include "services/markets/MarketDataTypes.h"

#include <QCoreApplication>
#include <QLatin1String>
#include <QQueue>
#include <QString>
#include <QStringList>
#include <QVector>

#include <algorithm>
#include <iterator>

namespace fincept::services {

enum class MarketSource { Broker, Finnhub, TwelveData, Tiingo, Massive };

struct MarketSourceInfo {
    MarketSource id;
    const char* key;        ///< its name in the setting
    const char* name;       ///< a proper name, not translated; empty for the broker, which has its own
    const char* credential; ///< the key's name in SecureStorage; null when none is needed
    /// What we ask for at most, within the smallest plan's limits, so that the user's own use of the
    /// key is not cut off. 0 = no limit of that kind.
    int per_minute;
    int per_hour;
    int per_day;
    bool has_bars; ///< price histories too
};

/// In the order they are asked unless the user changes it: a live feed first, then by how many
/// symbols the free plan keeps current.
inline constexpr MarketSourceInfo kMarketSources[] = {
    {MarketSource::Broker, "broker", "", nullptr, 0, 0, 0, false},
    {MarketSource::Finnhub, "finnhub", "Finnhub", "FINNHUB_API_KEY", 50, 0, 0, false},
    {MarketSource::TwelveData, "twelve_data", "Twelve Data", "TWELVE_DATA_API_KEY", 7, 0, 700, true},
    {MarketSource::Tiingo, "tiingo", "Tiingo", "TIINGO_API_KEY", 0, 40, 800, true},
    {MarketSource::Massive, "massive", "Massive (Polygon)", "POLYGON_API_KEY", 4, 0, 0, false},
};

inline const MarketSourceInfo& market_source_info(MarketSource id) {
    const auto* it = std::find_if(std::begin(kMarketSources), std::end(kMarketSources),
                                  [id](const MarketSourceInfo& s) { return s.id == id; });
    return it == std::end(kMarketSources) ? kMarketSources[0] : *it;
}

/// The setting: names in the order they are asked, a "-" before one that is switched off,
/// "broker,finnhub,-tiingo".
inline constexpr char kMarketSourcesSetting[] = "market/fallback_sources";

struct MarketSourceChoice {
    MarketSource id = MarketSource::Broker;
    bool on = true;

    bool operator==(const MarketSourceChoice& o) const { return id == o.id && on == o.on; }
};

/// Every source once: as the setting has them, then the ones it does not know (added by a newer
/// version), in the usual order and switched on.
inline QVector<MarketSourceChoice> market_source_choices(const QString& setting) {
    QVector<MarketSourceChoice> out;
    const auto known = [&out](MarketSource id) {
        return std::any_of(out.cbegin(), out.cend(), [id](const MarketSourceChoice& c) { return c.id == id; });
    };
    for (const QString& part : setting.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        QString key = part.trimmed().toLower();
        const bool off = key.startsWith(QLatin1Char('-'));
        if (off)
            key.remove(0, 1);
        for (const MarketSourceInfo& s : kMarketSources) {
            if (key == QLatin1String(s.key) && !known(s.id))
                out.append({s.id, !off});
        }
    }
    for (const MarketSourceInfo& s : kMarketSources) {
        if (!known(s.id))
            out.append({s.id, true});
    }
    return out;
}

inline QString market_source_setting(const QVector<MarketSourceChoice>& choices) {
    QStringList parts;
    for (const MarketSourceChoice& c : choices)
        parts << (c.on ? QString() : QStringLiteral("-")) + QLatin1String(market_source_info(c.id).key);
    return parts.join(QLatin1Char(','));
}

/// Who a price is from, by name.
inline QString quote_source_name(const QuoteData& q) {
    return q.source.isEmpty() ? QStringLiteral("Yahoo Finance") : q.source;
}

/// "Finnhub, real time", "Yahoo Finance, delayed by 15 min", or the name alone when the source does
/// not say how far it runs behind.
inline QString quote_source_text(const QuoteData& q) {
    const QString name = quote_source_name(q);
    if (q.exchange_delay_min < 0)
        return name;
    if (q.exchange_delay_min == 0)
        return QCoreApplication::translate("MarketSources", "%1, real time").arg(name);
    return QCoreApplication::translate("MarketSources", "%1, delayed by %2 min").arg(name).arg(q.exchange_delay_min);
}

/// Counts the requests to one provider and says when the next one may go out.
class RequestBudget {
  public:
    RequestBudget() = default;
    explicit RequestBudget(const MarketSourceInfo& source)
        : per_minute_(source.per_minute), per_hour_(source.per_hour), per_day_(source.per_day) {}

    /// 0 when a request may go out at `now_ms`, else the time at which one may.
    qint64 blocked_until(qint64 now_ms) const {
        qint64 until = now_ms < paused_until_ ? paused_until_ : 0;
        const auto limit = [&](int most, qint64 span_ms) {
            if (most <= 0 || sent_.size() < most)
                return;
            const qint64 oldest = sent_.at(sent_.size() - most);
            if (oldest + span_ms > now_ms)
                until = std::max(until, oldest + span_ms);
        };
        limit(per_minute_, 60'000);
        limit(per_hour_, 3'600'000);
        limit(per_day_, 86'400'000);
        return until;
    }

    /// How many requests may go out at once now, `most` at the most.
    int room(qint64 now_ms, int most) const {
        RequestBudget copy = *this;
        int n = 0;
        while (n < most && copy.take(now_ms))
            ++n;
        return n;
    }

    /// Counts a request, when one may go out.
    bool take(qint64 now_ms) {
        if (blocked_until(now_ms) > 0)
            return false;
        while (!sent_.isEmpty() && sent_.head() + 86'400'000 <= now_ms)
            sent_.dequeue();
        sent_.enqueue(now_ms);
        return true;
    }

    /// The provider said that its allowance is used up.
    void pause_until(qint64 ms) { paused_until_ = std::max(paused_until_, ms); }
    /// Another key has another allowance.
    void reset() {
        sent_.clear();
        paused_until_ = 0;
    }

  private:
    int per_minute_ = 0;
    int per_hour_ = 0;
    int per_day_ = 0;
    QQueue<qint64> sent_; ///< of the last day, oldest first
    qint64 paused_until_ = 0;
};

} // namespace fincept::services
