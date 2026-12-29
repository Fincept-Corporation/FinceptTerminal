#pragma once
#include "algo_engine/OrderSizing.h"
#include "algo_engine/fno/FnoAlgoTypes.h"
#include "services/algo_trading/AlgoTradingTypes.h"

#include <QComboBox>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QHash>
#include <QLabel>
#include <QLineEdit>

class QCheckBox;
class QDialogButtonBox;
class QFormLayout;
class QSpinBox;
class QTimeEdit;
class QTimer;

namespace fincept::screens {

class AlgoDeployDialog : public QDialog {
    Q_OBJECT
  public:
    explicit AlgoDeployDialog(const QString& strategy_id, const QString& strategy_name, QWidget* parent = nullptr);
    explicit AlgoDeployDialog(const fincept::services::algo::AlgoStrategy& strategy, QWidget* parent = nullptr);

    /// What was confirmed: one deployment per symbol that was entered, all with the same terms.
    QVector<fincept::services::algo::AlgoDeployment> deployments() const { return results_; }

    /// Starts them, asking first about each one that runs already. Returns how many were started.
    static int start_deployments(QWidget* parent, const QVector<fincept::services::algo::AlgoDeployment>& deployments,
                                 const fincept::services::algo::AlgoStrategy& strategy);

    // Prefill the symbol field (the builder's selected symbol isn't part of
    // AlgoStrategy, so it's pushed in after construction).
    void set_symbol(const QString& symbol);

    // Preselect the account and, when its broker lists it, the exchange.
    void set_market(const QString& account_id, const QString& exchange);

    // F&O context for option/future deployments (set by the StrategyBuilder before exec()).
    // `legs` are the strategy's leg rules: an F&O deployment trades THEM (each leg's
    // side and lots × lot size), so the dialog hides Entry Side / Quantity and the
    // LIVE confirmation lists the legs instead.
    void set_fno_context(const QString& instrument_type, const QString& underlying, const QString& expiry_rule,
                         const QVector<fincept::algo::fno::AlgoFnoLeg>& legs = {});

    // Seed the risk fields from the caller's risk panel BEFORE exec(), so the
    // numbers the user confirms in this dialog are the numbers that are actually
    // deployed. Callers must not overwrite the quantity afterwards — that
    // made the dialog lie about the size going live.
    void set_risk_defaults(double quantity, double max_order_value);

    /// A strategy as it was backtested: these symbols, each with `capital`, in the terminal's own
    /// paper account. `notes`: what the deployment will do differently.
    void set_tested(const QStringList& symbols, double capital, const QStringList& notes);

    /// Everything as an earlier deployment had it. Always in paper mode: going live is chosen anew.
    void set_terms_of(const fincept::services::algo::AlgoDeployment& earlier);

  protected:
    void changeEvent(QEvent* event) override;
    void showEvent(QShowEvent* event) override;

  private slots:
    void on_mode_changed(int index);
    void on_account_changed(int index);
    void on_ok();

  private:
    void build_ui();
    QWidget* build_size_row();
    QWidget* build_window_row();
    void populate_accounts();
    void populate_broker_fields(const QString& account_id);
    void retranslateUi();
    bool is_fno() const { return fno_instrument_type_ != QLatin1String("equity"); }
    bool is_live() const;
    QString account_id() const;
    // The built-in paper account is chosen: public prices, every exchange.
    bool on_public_prices() const;
    QString exchange_id() const;
    // The symbols as entered, upper case, each once ("AAPL, MSFT").
    QStringList symbols() const;
    // Yahoo's name of a symbol on the chosen exchange; empty when it has no public price.
    QString ticker_of(const QString& symbol) const;

    // One-line summary of the strategy's last backtest (or that there is none).
    QString backtest_summary_text() const;
    void refresh_backtest_note();
    // Risk limits as entered (more conservative extras; see algo_engine/RiskLimits.h).
    QJsonObject risk_limits_json() const;
    QString risk_limits_text() const;
    QString session_note_text() const;
    // Currency of the money limits (max order value, max daily loss, max drawdown):
    // the deployment's quote currency from the symbol / underlying, exchange and the
    // account's broker; empty when unknown (no unit shown, never a guessed one).
    QString deploy_currency() const;
    // Puts deploy_currency()'s unit on the money spin boxes (symbol, exchange, account changes).
    void refresh_money_units();

    // ── Size of an entry ──
    fincept::algo::OrderSizing sizing() const;
    double stop_pct() const;
    QString sizing_text() const;
    void refresh_size_row();
    // What the chosen size comes to at the last price.
    void refresh_size_note();
    // ── Do the symbols have a price? ──
    void ask_for_prices();
    void refresh_price_note();
    void refresh_book_check();
    // Notes come and go while it is open: tall enough for what is shown now.
    void grow_to_fit();

    QString strategy_id_;
    QString strategy_name_;
    QJsonObject last_backtest_; // strategy's persisted last-backtest summary
    QJsonObject cost_model_;    // strategy's cost model (copied into the deployment)
    QString backtested_side_ = QStringLiteral("BUY");
    QStringList tested_notes_; // shown under the backtest's figures
    double stop_loss_ = 0;     // percent, of the strategy
    double trailing_stop_ = 0;
    double usual_amount_ = 0; // what the money fields propose in the present currency
    double usual_capital_ = 0;

    QString fno_instrument_type_ = "equity";
    QString fno_underlying_;
    QString fno_expiry_rule_;
    QVector<fincept::algo::fno::AlgoFnoLeg> fno_legs_;

    // Last public prices by ticker; NaN = asked, and there is none.
    QHash<QString, double> prices_;
    int price_seq_ = 0;
    bool prices_pending_ = false;
    QTimer* price_timer_ = nullptr;

    QFormLayout* left_form_ = nullptr;
    QLineEdit* symbol_edit_ = nullptr;
    QComboBox* mode_combo_ = nullptr;
    QComboBox* side_combo_ = nullptr;
    QComboBox* account_combo_ = nullptr;
    QCheckBox* book_check_ = nullptr;
    QComboBox* exchange_combo_ = nullptr;
    QComboBox* product_type_combo_ = nullptr;
    QComboBox* timeframe_combo_ = nullptr;
    QComboBox* size_combo_ = nullptr;
    QDoubleSpinBox* quantity_spin_ = nullptr;
    QDoubleSpinBox* amount_spin_ = nullptr;
    QDoubleSpinBox* percent_spin_ = nullptr;
    QLabel* of_label_ = nullptr;
    QDoubleSpinBox* capital_spin_ = nullptr;
    QDoubleSpinBox* max_order_spin_ = nullptr;
    QDoubleSpinBox* max_loss_spin_ = nullptr;
    QDoubleSpinBox* max_dd_spin_ = nullptr;
    QSpinBox* max_trades_spin_ = nullptr;
    QCheckBox* window_check_ = nullptr;
    QTimeEdit* window_start_ = nullptr;
    QTimeEdit* window_end_ = nullptr;
    QLabel* session_note_ = nullptr;
    QCheckBox* flatten_check_ = nullptr;
    QLabel* max_dd_label_ = nullptr;
    QLabel* max_trades_label_ = nullptr;
    QLabel* window_label_ = nullptr;
    QLabel* backtest_note_ = nullptr;
    QLabel* side_note_ = nullptr;
    QLabel* price_note_ = nullptr;
    QLabel* size_note_ = nullptr;

    QLabel* title_label_ = nullptr;
    // Persistent red banner shown only while Mode == Live. Real money is the
    // one state that must never be inferred from a dropdown alone.
    QLabel* live_warning_ = nullptr;
    QLabel* symbol_label_ = nullptr;
    QLabel* mode_label_ = nullptr;
    QLabel* side_label_ = nullptr;
    QLabel* account_label_ = nullptr;
    QLabel* exchange_label_ = nullptr;
    QLabel* product_type_label_ = nullptr;
    QLabel* timeframe_label_ = nullptr;
    QLabel* quantity_label_ = nullptr;
    QWidget* size_row_ = nullptr;
    QLabel* max_order_label_ = nullptr;
    QLabel* max_loss_label_ = nullptr;
    QDialogButtonBox* buttons_ = nullptr;

    QVector<fincept::services::algo::AlgoDeployment> results_;
};

} // namespace fincept::screens
