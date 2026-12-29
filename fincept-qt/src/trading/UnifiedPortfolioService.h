#pragma once
// UnifiedPortfolioService — positions and holdings of all active accounts as one model for the
// Portfolio Monitor screen (rows and totals: trading/PortfolioMerge.h).
//
// Data flows in from each account's AccountDataStream (positions_updated /
// holdings_updated / quote_updated); actions flow out through UnifiedTrading
// (close_position / place_order) — this service adds only the merge layer.
//
// The LIVE view merges the accounts that trade live, the PAPER view every account's paper book, the
// built-in paper account included. Rows keep their currency; only the totals are converted.

#include "trading/PortfolioMerge.h"
#include "trading/TradingTypes.h"

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QVector>

class QTimer;

namespace fincept::trading {

class UnifiedPortfolioService : public QObject {
    Q_OBJECT
  public:
    /// Paper aggregates each account's paper portfolio (pt_* engine, CNC rows →
    /// holdings, MIS/NRML → positions); Live aggregates real broker REST data.
    /// The two are NEVER blended — set_mode() swaps the whole model.
    enum class Mode { Paper, Live };

    static UnifiedPortfolioService& instance();

    /// Enumerate the active accounts, ensure their streams run, connect signals.
    /// Idempotent — call on every screen show; new accounts get picked up.
    void activate();

    /// Counterpart of activate() for when the Portfolio Monitor is hidden (P3/D3):
    /// stops the summary throttle timer and disconnects this service from every
    /// account stream, so a hidden screen costs no per-tick patching, rebuilds or
    /// signal emission. NOT refcounted — idempotent, and the next activate()
    /// re-seeds from the streams' caches, re-wires and refreshes (so call it from
    /// hideEvent(), activate() from showEvent()). The streams themselves keep
    /// running: they are shared with other screens and algos.
    void deactivate();

    /// Force an immediate portfolio refetch on every tracked account.
    void refresh_all();

    void set_mode(Mode mode);
    Mode mode() const { return mode_; }

    // --- Merged model (main thread) ---
    QVector<AggRow> positions() const { return positions_; }
    QVector<AggRow> holdings() const { return holdings_; }
    PortfolioSummary summary() const { return summary_; }

    struct AccountInfo {
        QString account_id;
        QString label;
        QString broker_id;
        QString default_exchange;
        QString currency;
        QString paper_portfolio_id;
        bool live = false;
    };
    QVector<AccountInfo> accounts() const;

    // --- Actions (async on a worker thread; action_finished on main thread) ---
    /// `line` is what the user was shown: at most that much is closed.
    void exit_child(const AggRow& row, const AggChild& line, bool holding);
    /// Close every account's part of the row.
    void exit_row(const AggRow& row, bool holding);
    /// Square off every non-delivery position in every tracked account.
    void square_off_all_positions();
    void place_new_order(const QString& account_id, const UnifiedOrder& order);

    // --- Ingestion (stream signal handlers; public as the selftest seam) ---
    void ingest_positions(const QString& account_id, const QVector<BrokerPosition>& positions);
    void ingest_holdings(const QString& account_id, const QVector<BrokerHolding>& holdings);
    void ingest_quote(const QString& account_id, const QString& symbol, const BrokerQuote& quote);

    // --- Test seams (--selftest-portfolio-monitor; bypass account enumeration) ---
    void test_register_account(const QString& account_id, const QString& label, const QString& currency);
    void test_clear();

  signals:
    void positions_changed();                     // structural rebuild needed
    void holdings_changed();                      // structural rebuild needed
    void position_patched(const QString& symbol); // in-place LTP/P&L update
    void holding_patched(const QString& symbol);  // in-place LTP/P&L update
    void summary_changed();                       // debounced
    void accounts_changed();                      // live-count / set changed
    void action_finished(bool ok, const QString& message);

  private:
    explicit UnifiedPortfolioService(QObject* parent = nullptr);

    struct Acct {
        QString label;
        QString broker_id;
        QString default_exchange;
        QString currency; // of its cash
        QString paper_portfolio_id;
        bool trades_live = false; // its orders reach the broker (else its own paper book)
        bool live = false;        // connected
        bool wired = false; // stream signals connected
        // The stream object `wired` refers to. DataStreamManager::restart_stream()
        // replaces a stream on every credential change, leaving the connections on
        // the dead one — connect_stream() compares against this to re-wire.
        QPointer<QObject> wired_stream;
        QVector<BrokerPosition> positions;
        QVector<BrokerHolding> holdings;
    };

    void connect_stream(const QString& account_id);
    /// Does this account's data belong in the current view?
    bool in_view(const Acct& account) const;
    /// Ask every account's stream for the prices of its rows here.
    void subscribe_rows();
    void rebuild_positions();
    void rebuild_holdings();
    void rebuild_paper(); // reads pt_* fresh; fills BOTH positions_ and holdings_
    void rebuild_all();
    /// The simulator has marked or changed a book.
    void on_paper_book(const QString& portfolio_id);
    void schedule_summary();
    void recompute_summary();
    void emit_all_changed();

    QHash<QString, Acct> accts_; // account_id → state
    QHash<QString, double> prev_close_; // by the name a price is asked for
    QVector<AggRow> positions_;
    QVector<AggRow> holdings_;
    PortfolioSummary summary_;
    QTimer* summary_debounce_ = nullptr;
    Mode mode_ = Mode::Paper; // user-requested default: paper first
    bool shown_ = false;      // between activate() and deactivate()
};

/// Headless merge-math selftest (no GUI/broker/keys).
/// QT_QPA_PLATFORM=offscreen FinceptTerminal --selftest-portfolio-monitor
int run_portfolio_monitor_selftest();

} // namespace fincept::trading
