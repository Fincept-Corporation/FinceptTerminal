#pragma once
// MarketFallback — prices and charts from elsewhere while Yahoo Finance has none.
//
// Asked by MarketDataService for the symbols Yahoo failed on, was throttled for, or does not know.
// It goes through the sources the user has switched on, in the user's order (MarketSources.h), until
// one has a price that may stand in (QuoteFallbackRules.h):
//
//   a connected broker  whose instrument list knows the listing. Its live feed is then followed for
//                       as long as Yahoo is out: live_quote(), at most every two seconds.
//   data providers      the user has a key for, one request per symbol, within an allowance below
//                       the smallest plan's (ProviderQuotes.h has the requests and answers).
//
// What a source said is remembered: a refused key is not tried again until it is changed, a symbol a
// provider does not know is not asked for again for hours, and a provider whose allowance is used up
// gets a rest. states() tells the user interface.
//
// GUI thread only. Nothing here blocks. Tested without network by tests/tst_market_fallback.cpp.

#include "services/markets/MarketDataTypes.h"
#include "services/markets/MarketSources.h"
#include "services/markets/ProviderQuotes.h"

#include <QByteArray>
#include <QDateTime>
#include <QHash>
#include <QObject>
#include <QPair>
#include <QQueue>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVector>

#include <functional>
#include <memory>

namespace fincept::services {

class MarketFallback : public QObject {
    Q_OBJECT
  public:
    /// A broker that can quote a symbol now: the hub topic that brings its price, and its name.
    struct BrokerFeed {
        QString topic;
        QString broker;
        QString currency;
    };

    /// The outside world.
    struct Environment {
        std::function<QString()> setting;         ///< the value of kMarketSourcesSetting
        std::function<QString(MarketSource)> key; ///< the user's key, empty when there is none
        /// One GET with this one header; `done` is called once, on the GUI thread.
        std::function<void(const QString& url, const QPair<QByteArray, QByteArray>& header,
                           std::function<void(const provider_quotes::Answer&)> done)>
            get;
        std::function<QVector<BrokerFeed>(const QString& symbol)> brokers;
        std::function<QuoteData(const QString& symbol)> known; ///< the last quote there is; price 0 = none
        std::function<QDateTime()> now;
    };

    /// Durations in ms, so that tests need not wait.
    struct Timing {
        int broker_ms = 5'000;  ///< for a broker's first price
        int replay_ms = 60'000; ///< age at which a price the hub kept from earlier is no answer
        int request_ms = 8'000; ///< for a provider's answer
        int search_ms = 30'000; ///< for one symbol, all sources together
        int live_every_ms = 2'000;
    };

    explicit MarketFallback(Environment env, QObject* parent = nullptr);
    ~MarketFallback() override;

    void set_timing(const Timing& timing) { timing_ = timing; }

    /// Look for a price of each symbol. `answer` is called once per symbol, always from the event
    /// loop: with a quote that is better than the known one, or with null when nobody had any.
    using QuoteAnswer = std::function<void(const QString& symbol, const QuoteData* quote)>;
    void find_quotes(const QStringList& symbols, const QuoteAnswer& answer);

    /// Look for a price history. `spare`: only from what the allowance has to spare (the small charts
    /// of a table must not use up what prices need). `answer` is called once, from the event loop:
    /// with the bars and the name of their source, or with none.
    using BarsAnswer = std::function<void(const QVector<HistoryPoint>& bars, const QString& source)>;
    void find_bars(const provider_quotes::BarsQuery& query, bool spare, const BarsAnswer& answer);

    /// Symbols whose price comes from a broker's feed now.
    QStringList fed_by_broker() const { return feeds_.keys(); }
    /// Yahoo has the symbol again, or nobody looks at it any more.
    void release(const QString& symbol);

    /// How it stands with one source.
    struct SourceState {
        MarketSource id = MarketSource::Broker;
        bool on = true;
        bool ready = false; ///< a key is stored; for the broker: one of them feeds a price now
        /// What it said last; meaningless while `asked_at` is invalid.
        provider_quotes::Outcome outcome = provider_quotes::Outcome::Found;
        QString problem; ///< its own words, when it refused
        QDateTime asked_at;
        QDateTime rests_until; ///< its allowance is used up until then
    };
    /// In the order they are asked.
    QVector<SourceState> states() const;

  signals:
    /// A followed broker feed has a new price.
    void live_quote(const fincept::services::QuoteData& quote);
    void states_changed();

  private:
    struct Provider {
        RequestBudget budget;
        QString key;             ///< the one the rest was learnt with
        bool refused = false;    ///< that key
        bool last_close = false; ///< the plan has no snapshot: Massive's last closes instead
        int failures = 0;        ///< in a row
        SourceState state;
    };
    struct Search {
        QString symbol;
        QVector<MarketSource> left;
        QVector<QuoteAnswer> answers;
        quint64 number = 0; ///< of the search
        quint64 step = 0;   ///< which attempt an answer or a timeout belongs to
    };
    struct Feed {
        BrokerFeed from;
        qint64 told_ms = 0;
        QuoteData waiting; ///< arrived too soon after the last one told; price 0 = none
    };
    struct BarsSearch {
        provider_quotes::BarsQuery query;
        bool spare = false;
        QVector<MarketSource> left;
        BarsAnswer answer;
    };

    void next(const QString& symbol);
    void finish(const QString& symbol, const QuoteData* quote);
    /// True when the source was asked: its answer, or a timeout, goes on with the search.
    bool ask_broker(const QString& symbol, quint64 step);
    bool ask_provider(const QString& symbol, quint64 step, MarketSource source);
    void on_quote_answer(const QString& symbol, quint64 step, MarketSource source,
                         const provider_quotes::Listing& listing, bool last_close,
                         const provider_quotes::Answer& answer);
    void on_broker_quote(const QString& symbol, const QString& topic, const QVariant& value);
    void tell_waiting();
    void next_bars(const std::shared_ptr<BarsSearch>& search);
    void on_bars_read(const std::shared_ptr<BarsSearch>& search, MarketSource source, const QString& what,
                      const provider_quotes::BarsReply& reply, int retry_after_s);

    /// The provider's record, when `requests` may go out for `what` now (a symbol, or "bars|" and a
    /// symbol); null otherwise.
    Provider* askable(MarketSource source, const QString& what, int requests);
    /// Remember what a provider answered about `what`.
    void note(MarketSource source, provider_quotes::Outcome outcome, const QString& problem, const QString& what,
              int retry_after_s = 0);
    QVector<MarketSource> sources(bool with_bars) const;
    QDateTime now() const { return env_.now(); }

    Environment env_;
    Timing timing_;
    QHash<int, Provider> providers_; ///< by MarketSource
    /// "<source>|<symbol>" or "<source>|bars|<symbol>": not known there; ask again after this time (epoch ms).
    QHash<QString, qint64> unknown_until_;
    QHash<QString, Search> searches_;
    QHash<QString, Feed> feeds_;
    QTimer tell_timer_;
    /// At most this many requests are out at once, all providers together; the rest waits its turn.
    static constexpr int kAtOnce = 3;
    int out_ = 0;
    QQueue<std::function<void()>> turn_;
    void send(const QString& url, const QPair<QByteArray, QByteArray>& header,
              std::function<void(const provider_quotes::Answer&)> done);
    quint64 steps_ = 0;
};

} // namespace fincept::services
