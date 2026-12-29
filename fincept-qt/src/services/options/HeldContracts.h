#pragma once
// HeldContracts — the options and futures the user really holds, and the shares under them, for the BOOK page of
// the Derivatives tab: live, from every broker account that is signed in, or on paper, from the paper portfolios
// (and the broker accounts that are paper accounts themselves). The two are never mixed.
//
// Everything comes from the DataHub (broker:<broker>:<account>:positions / :holdings / :quote:<symbol>) and, for
// the terminal's own paper portfolios, from PaperMarkService. Subscribed only between start() and stop(): the page
// calls them as it is shown and hidden. Main thread only.

#include "services/options/BookMath.h"
#include "services/options/HeldMapping.h"
#include "trading/TradingTypes.h"

#include <QHash>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVector>

namespace fincept::services::options {

class HeldContracts : public QObject {
    Q_OBJECT
  public:
    enum class Kind { Live, Paper };

    explicit HeldContracts(QObject* parent = nullptr);
    ~HeldContracts() override;

    void start(Kind kind);
    void stop();
    bool running() const { return running_; }
    /// Asks every account for its positions again.
    void refresh();

    /// Whether every account has answered, one way or the other.
    bool answered() const;
    /// Accounts that are read at all.
    int accounts() const { return static_cast<int>(sources_.size()); }
    /// What an account could not tell, one sentence each ("Zerodha: The account is not signed in …").
    QStringList problems() const;

    QVector<book::BookPosition> positions() const { return rows_; }
    /// The prices of what is held and of what it is on.
    book::MarketView market() const;

  signals:
    /// Something was bought or sold, or an account has answered.
    void positions_changed();
    /// New prices; at most twice a second.
    void prices_changed();

  private:
    struct Source {
        QString account_id;
        QString broker_id;
        QString name;
        QString currency;
        QString portfolio_id; ///< set: the terminal's paper portfolio behind the account, not the broker's own list
        QVector<held::Row> positions, holdings;
        bool has_positions = false;
        QString problem;
    };
    /// One held contract and what its price hangs on.
    struct Contract {
        QString key;
        QString price_topic, underlying_topic;
        QString account;
        QString venue; ///< whose hours its price follows
        QDateTime ends;
        double last = 0; ///< from the positions, until a quote arrives
        double rate = 0;
        bool future = false;    ///< it is one
        bool on_future = false; ///< an option on one
    };

    void add_source(Source source);
    void read_paper(const QString& portfolio_id);
    void rebuild();
    void price_soon();
    double price_of(const QString& topic) const;
    /// Where the price of `topic` is from in time: when it came, or the close of the last session.
    QDateTime time_of(const QString& topic, const QString& venue) const;

    Kind kind_ = Kind::Live;
    bool running_ = false;
    QVector<Source> sources_;
    QVector<book::BookPosition> rows_;
    QHash<QString, Contract> contracts_;          ///< by key
    QHash<QString, QString> underlying_topics_;   ///< book::underlying_key → the topic of its price
    QHash<QString, QString> underlying_accounts_; ///< … whose it is
    QHash<QString, QString> underlying_venues_;   ///< … and whose hours it follows
    QSet<QString> quote_topics_;
    QHash<QString, trading::BrokerQuote> quotes_; ///< by topic
    QString told_;                                ///< what positions_changed() was last emitted for
    QTimer price_timer_;
};

} // namespace fincept::services::options
