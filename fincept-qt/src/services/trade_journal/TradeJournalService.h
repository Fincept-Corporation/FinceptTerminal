#pragma once
// TradeJournalService — records what the user's brokers executed, keeps the notes on it, and hands the
// Trade Journal the trades made of both.
//
// RECORDING. Brokers list only the day's executions. From start() on the journal reads them when an
// account signs in, a few seconds after one of its orders was filled (OrderWatch), and every half hour
// for what was traded in the broker's own app. A fill is recorded once, however often it is listed. A
// broker whose API has no such list is asked once a session. Days on which the terminal was not signed
// in stay empty until the broker's trade history is imported.
//
// TWO BOOKS that are never mixed: Live, and Paper (the terminal's paper trading, read from its own
// tables, and the paper accounts of brokers that have them).
//
// GUI thread; the broker calls and the arithmetic run on workers.

#include "core/result/Result.h"
#include "services/trade_journal/JournalExecution.h"
#include "services/trade_journal/JournalFills.h"
#include "services/trade_journal/JournalKeys.h"
#include "services/trade_journal/JournalTrades.h"

#include <QHash>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVector>

#include <array>
#include <memory>

namespace fincept::trading {
struct OrderEvent;
}

namespace fincept::services {

class TradeJournalService : public QObject {
    Q_OBJECT
  public:
    static TradeJournalService& instance();

    /// Once at launch, when the accounts are loaded.
    void start();

    // ── Recording ──

    enum class Recording {
        NotYet, ///< not asked since the terminal was started
        Works,
        NotOffered, ///< the broker's API has no list of executions
        Failed,
    };
    struct AccountState {
        QString account_id;
        QString name;
        QString broker_name;
        bool signed_in = false;
        Recording recording = Recording::NotYet;
        QString error;         ///< Recording::Failed
        qint64 read_at_ms = 0; ///< the last time the list was read, also before this launch; 0 = never
    };
    /// Every account at a broker.
    QVector<AccountState> accounts() const;
    /// Read this account now; without one, all that are signed in.
    void read_brokers(const QString& account_id = {});

    // ── Books ──

    enum class Ledger { Live, Paper };
    struct Book {
        QVector<journal::Fill> fills;
        QVector<journal::FillCost> costs; ///< of `fills`
        QVector<journal::Slippage> slips; ///< of `fills`
        QVector<journal::Trade> trades;   ///< with their notes and their slippage
        QString problem;                  ///< why it could not be read; empty = it was
    };
    using BookPtr = std::shared_ptr<const Book>;
    /// As it was last made; null before the first book_ready().
    BookPtr book(Ledger ledger) const { return books_[index(ledger)]; }
    /// Make it anew; book_ready() follows.
    void request(Ledger ledger);

    /// One account's recorded executions, the newest first, with what they cost.
    struct AccountFills {
        QVector<journal::Fill> fills;
        QVector<journal::FillCost> costs; ///< of `fills`
    };
    /// Those from `since_ms` on (trading::broker_day_start() for today's). It does not wait for a book;
    /// fills_changed() tells when to ask again.
    AccountFills fills_since(const QString& account_id, qint64 since_ms);

    // ── What the user adds ──

    Result<void> save_note(const journal::Trade& trade, const journal::Note& note);
    /// Setups and tags used so far, the most frequent first.
    QStringList setups() const;
    QStringList tags() const;

    /// Which of these (one account's, with keys) the journal does not have.
    journal::NewFills compare(const QString& account_id, const QVector<journal::Fill>& fills);
    /// Records those it does not have, and says how many they were.
    Result<int> add_fills(const QVector<journal::Fill>& fills);
    /// What a broker reported stays: only what came from a file or by hand is removed.
    Result<void> remove_fills(const QVector<journal::Fill>& fills);

    struct Import {
        QString source; ///< of its fills
        QString account_name;
        qint64 at_ms = 0;
        int fills = 0;
    };
    QVector<Import> imports() const; ///< the latest first
    Result<void> remove_import(const QString& source);

    /// What a point of price is worth for one unit of the contracts on `underlying`, for every fill
    /// there is and will be of this account, whatever the broker's list says.
    Result<void> set_contract_size(const QString& account_id, const QString& exchange, const QString& underlying,
                                   double value);
    /// The user entered what a broker takes (trading/charges/BrokeragePlans.h): costs change.
    void brokerage_changed();

  signals:
    void book_ready(fincept::services::TradeJournalService::Ledger ledger);
    /// Something in it changed: request() it to see.
    void book_changed(fincept::services::TradeJournalService::Ledger ledger);
    /// The executions of this account, or what they cost.
    void fills_changed(const QString& account_id);
    void recording_changed();

  private:
    struct Watch {
        Recording recording = Recording::NotYet;
        QString error;
        qint64 read_at_ms = 0;
        bool reading = false;
        bool again = false;               ///< asked for while it was being read
        int tries = 0;                    ///< looks since the last fill was announced
        QHash<QString, double> announced; ///< order → quantity its book says was filled, not yet listed
    };

    TradeJournalService();
    Q_DISABLE_COPY(TradeJournalService)
    static constexpr size_t index(Ledger ledger) { return ledger == Ledger::Live ? 0 : 1; }

    bool load();
    /// Rows newer than the ones in memory.
    bool load_new();
    void on_order(const QString& account_id, const trading::OrderEvent& event);
    void read_later(const QString& account_id, int delay_ms);
    void read_due();
    void read(const QString& account_id);
    void on_read(const QString& account_id, bool success, const QString& error, const QVector<journal::Fill>& fills);
    void set_recording(const QString& account_id, Recording recording, const QString& error);
    /// An order book is often ahead of the list of executions: look again for what is not in it yet.
    void look_for_announced(const QString& account_id, const QVector<journal::Fill>& listed);
    /// Gives new fills the contract size the user entered, and those without one the size of the
    /// account's other fills of these contracts.
    void add_known_sizes(QVector<journal::Fill>& fills) const;
    /// The same the other way: a recorded fill was listed again, now with its size.
    Result<void> learn_sizes(const QVector<journal::Fill>& listed);
    QVector<journal::Fill> of_account(const QString& account_id) const;
    void changed(const QVector<journal::Fill>& fills);

    bool started_ = false;
    QTimer review_timer_;
    QHash<QString, Watch> watches_;
    QSet<QString> due_;
    int reading_ = 0;

    bool loaded_ = false;
    QString storage_problem_;
    QVector<journal::Fill> fills_; ///< everything recorded, in the order of time
    qint64 newest_id_ = 0;
    journal::Notes notes_;
    QHash<QString, double> own_sizes_; ///< entered by the user, see tjs_size_key()
    journal::SentOrders sent_;
    qint64 sent_until_ms_ = 0; ///< of the newest in `sent_`

    std::array<BookPtr, 2> books_;
    std::array<int, 2> asked_{};
    QTimer paper_timer_; ///< several paper fills at once are one change
};

} // namespace fincept::services
