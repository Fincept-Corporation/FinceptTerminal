#pragma once
// src/screens/equity_research/EquityValuationTab.h
//
// Equity Research → Valuation. Intrinsic value four ways — FCFE at the cost of equity,
// FCFF at the WACC with a net-debt bridge, a dividend discount model and residual income
// (the last two for banks and insurers) — with bull / base / bear scenarios, the
// projection as a table and a chart, a configurable sensitivity grid, multiples against
// the company's own history (bands) and its peers, Altman / Piotroski / Beneish scores,
// and the cross-check multiples. On top: all of these estimates on one price axis
// (EquityFairValuePanel).
//
// Currency: statement-derived values are in the REPORTING currency; the price is in the
// QUOTE currency, often a minor unit (London pence). Every comparison converts the price
// to the reporting currency first (pence → pounds, then FX when the currencies differ),
// and both are shown.
//
// Share: every per-share value is per QUOTED share, the one the price is for. The accounts
// count ordinary shares; where a quoted share is another one (a receipt of several, a B share)
// the factor is measured from the balance sheet (services/equity/PerShareBasis.h).
//
// Split across:
//   EquityValuationTab.cpp      — layout, inputs, risk-free / CAPM / WACC, scores, multiples
//   EquityValuationTab_Dcf.cpp  — model run, results, scenarios, projection, sensitivity,
//                                 own-history and peer multiples
#include "screens/equity_research/EquityReportSource.h"
#include "services/equity/EquityResearchModels.h"
#include "services/equity/EquityValuationModels.h"
#include "services/equity/MultipleHistory.h"
#include "services/equity/ValuationLibrary.h"

#include <QDoubleSpinBox>
#include <QHash>
#include <QLabel>
#include <QPushButton>
#include <QSet>
#include <QStringList>
#include <QWidget>

#include <cmath>

class QCheckBox;
class QComboBox;
class QFrame;
class QTableWidget;
class QVBoxLayout;

namespace fincept::ui {
class BarChart;
class TimeSeriesChart;
} // namespace fincept::ui

namespace fincept::screens {

namespace er_ui {
class Segmented;
class StatusStrip;
} // namespace er_ui
namespace equity_fmt {
struct Listing;
} // namespace equity_fmt
class EquityFairValuePanel;
class EquitySavedValuations;

class EquityValuationTab : public QWidget, public er_ui::ReportSource {
    Q_OBJECT
  public:
    explicit EquityValuationTab(QWidget* parent = nullptr);

    /// Called by EquityResearchScreen when this tab is shown for `symbol`.
    void set_symbol(const QString& symbol);

    /// Fed by EquityResearchScreen whenever the info / statements of the current symbol land.
    void set_stock_info(const services::equity::StockInfo& info);
    void set_financials(const services::equity::FinancialsData& data);
    /// The same profile at a newer price (a poll every 30 s): whatever is compared with the
    /// price follows it; the inputs, the scores and the history stay as they are.
    void set_live_price(const services::equity::StockInfo& info);
    /// The value, every assumption behind it, the projection and the sensitivity grid.
    report::ReportPayload report_payload() const override;

  protected:
    void changeEvent(QEvent* e) override;
    /// Subscribes to the live US 10-year Treasury yield while visible.
    void showEvent(QShowEvent* e) override;
    void hideEvent(QHideEvent* e) override;

  private slots:
    void on_calculate_clicked();

  private:
    using Method = services::equity::valuation::Model;

    // ── EquityValuationTab.cpp: UI ───────────────────────────────────────────
    void build_ui();
    QWidget* build_dcf_section();
    QWidget* build_history_section();
    QWidget* build_scoring_section();
    QWidget* build_multiples_section();
    QFrame* make_box(const char* title_key, QVBoxLayout*& body);
    QLabel* add_key_label(QWidget* parent, const char* key);
    QDoubleSpinBox* make_spin(double min, double max, double value, const QString& suffix, int decimals);

    // ── Kept valuations (EquityValuationTab_Dcf.cpp) ─────────────────────────
    /// Everything the model on screen is made of.
    services::equity::valuation::Assumptions assumptions() const;
    services::equity::SavedValuation current_valuation() const;
    /// Put a kept valuation back into the model, with the balance-sheet figures it was made with.
    /// `factor`: today's shares per share of that day (NaN = not known).
    void load_valuation(const services::equity::SavedValuation& v, double factor);
    /// Back to the company's figures of today.
    void leave_loaded_valuation();
    /// The same when the statements turn out to be in another currency than the kept valuation.
    void check_loaded_currency();

    // ── EquityValuationTab.cpp: inputs ───────────────────────────────────────
    void pre_fill_inputs();
    /// The inputs that belong to one company, back to neutral values before the next one's.
    void reset_inputs();
    /// Marks `input` as set by the analyst when it changes other than through pre_fill_inputs().
    void track_edits(QDoubleSpinBox* input);
    void apply_base_source();
    void apply_method_visibility();
    void clear_results();
    void run_scoring_models();
    void run_multiples();
    void update_statements_note();
    /// The strip on top: loading, an old copy of the statements on show, or nothing.
    void update_status();
    /// Recompute what depends on the price.
    void reprice();
    /// The quote next to the currency of the statements the model is built from. The
    /// statements name their own (Petrobras files in dollars, its profile says reais); the
    /// profile's is used when they do not.
    equity_fmt::Listing listing() const;
    QString reporting_currency() const;
    QString quote_currency() const;
    /// The quote converted to the reporting currency (pence → pounds → FX); NaN without a rate.
    double price_in_reporting() const;
    /// Market cap in `currency` (major ISO code); NaN without a rate.
    double market_cap_in(const QString& currency) const;
    double market_cap_in_reporting() const { return market_cap_in(reporting_currency()); }
    /// What a quoted share is, when it is not one ordinary share; empty otherwise.
    QString share_basis_note() const;
    void set_badge(QLabel* badge, const QString& text, const char* tone);
    QString fmt_rep(double value) const;   ///< per-share value, reporting currency
    QString fmt_quote(double value) const; ///< per-share value, quote currency as quoted
    QString fmt_amount(double value) const; ///< compact amount, reporting currency

    // Risk-free / CAPM / WACC
    bool record_treasury_yield(double yield_pct, qint64 fetched_ms);
    void on_treasury_yield(double yield_pct, qint64 fetched_ms);
    void request_local_risk_free();
    void set_rf_value(double pct);
    /// Pre-fill the country premium: only what the risk-free rate in use does not hold already.
    void apply_country_premium();
    double cost_of_equity_pct() const;
    double wacc_pct() const;
    void apply_discount();
    void update_assumptions_note();

    // ── EquityValuationTab_Dcf.cpp ───────────────────────────────────────────
    services::equity::valuation::DcfInputs dcf_inputs() const;
    /// Per-share value of the current method for a set of inputs (reporting currency).
    /// Value per share with other rates than the ones in `a`.
    static double value_at(services::equity::valuation::Assumptions a, double growth, double discount, double terminal);
    void render_results();
    void render_projection(const services::equity::valuation::DcfResult& res);
    void render_scenarios();
    /// The estimates of this page for the picture on top.
    void feed_fair_value();
    void update_sensitivity();
    void render_history();
    void render_history_table();
    /// A fresh, configured multiples chart in place of the current one: a TimeSeriesChart
    /// cannot drop panes, so clear() kept every P/B pane of every earlier render.
    void reset_hist_chart();
    void request_peer_multiples();

    // ── DCF inputs ───────────────────────────────────────────────────────────
    er_ui::Segmented* method_seg_ = nullptr;
    QComboBox* base_source_ = nullptr;
    QDoubleSpinBox* fcf_input_ = nullptr;      // base cash flow (millions, reporting currency)
    QDoubleSpinBox* growth_input_ = nullptr;   // stage-1 growth %
    QDoubleSpinBox* terminal_input_ = nullptr; // terminal growth %
    QDoubleSpinBox* years_input_ = nullptr;
    QDoubleSpinBox* shares_input_ = nullptr;   // millions
    QCheckBox* fade_check_ = nullptr;
    QDoubleSpinBox* rf_input_ = nullptr;       // risk-free %
    QDoubleSpinBox* erp_input_ = nullptr;      // equity risk premium %
    QDoubleSpinBox* crp_input_ = nullptr;      // country risk premium %
    QDoubleSpinBox* beta_input_ = nullptr;
    QDoubleSpinBox* kd_input_ = nullptr;       // pre-tax cost of debt %
    QDoubleSpinBox* tax_input_ = nullptr;      // tax rate %
    QDoubleSpinBox* discount_input_ = nullptr; // the rate used (cost of equity or WACC) %
    QPushButton* capm_btn_ = nullptr;
    QPushButton* calc_btn_ = nullptr;
    QLabel* assumptions_lbl_ = nullptr;
    QLabel* rf_source_lbl_ = nullptr;
    QLabel* discount_key_ = nullptr;
    QLabel* base_key_ = nullptr;
    QList<QWidget*> fcff_only_;  ///< cost of debt / tax rows (FCFF)
    QList<QWidget*> dcf_only_;   ///< base / fade rows (not DDM / residual income)

    // ── Results ──────────────────────────────────────────────────────────────
    QLabel* intrinsic_val_ = nullptr;
    QLabel* intrinsic_quote_val_ = nullptr;
    QLabel* current_price_val_ = nullptr;
    QLabel* margin_val_ = nullptr;
    QLabel* bridge_val_ = nullptr;
    QLabel* terminal_share_val_ = nullptr;
    QLabel* implied_growth_val_ = nullptr;
    QLabel* verdict_badge_ = nullptr;
    QLabel* dcf_note_ = nullptr;
    QLabel* scenario_lbl_[3] = {nullptr, nullptr, nullptr};
    QTableWidget* proj_table_ = nullptr;
    ui::BarChart* proj_chart_ = nullptr;
    QTableWidget* sens_table_ = nullptr;
    QLabel* sens_title_ = nullptr;
    QComboBox* sens_cols_ = nullptr;  ///< columns: terminal growth / stage-1 growth
    QDoubleSpinBox* sens_step_rows_ = nullptr;
    QDoubleSpinBox* sens_step_cols_ = nullptr;
    QComboBox* sens_size_ = nullptr;

    // ── Own history / peers ──────────────────────────────────────────────────
    ui::TimeSeriesChart* hist_chart_ = nullptr;
    QTableWidget* hist_table_ = nullptr;
    QLabel* hist_note_ = nullptr;
    QPushButton* peers_btn_ = nullptr;

    // ── Scoring ──────────────────────────────────────────────────────────────
    QLabel* altman_val_ = nullptr;
    QLabel* altman_badge_ = nullptr;
    QLabel* altman2_val_ = nullptr;
    QLabel* altman2_badge_ = nullptr;
    QLabel* piotroski_val_ = nullptr;
    QLabel* piotroski_badge_ = nullptr;
    QLabel* beneish_val_ = nullptr;
    QLabel* beneish_badge_ = nullptr;
    QLabel* scoring_note_ = nullptr;
    QTableWidget* score_history_ = nullptr;  ///< Altman Z″ / Piotroski F / Beneish M per fiscal year
    QTableWidget* piotroski_grid_ = nullptr; ///< the nine Piotroski tests, pass / fail per year

    // ── Multiples ────────────────────────────────────────────────────────────
    QLabel* ev_ebitda_val_ = nullptr;
    QLabel* ev_revenue_val_ = nullptr;
    QLabel* price_sales_val_ = nullptr;
    QLabel* fcf_yield_val_ = nullptr;
    QLabel* graham_val_ = nullptr;
    QLabel* multiples_note_ = nullptr;

    er_ui::StatusStrip* status_ = nullptr;
    EquitySavedValuations* saved_ = nullptr;
    EquityFairValuePanel* fair_ = nullptr;
    QWidget* loaded_bar_ = nullptr; ///< which kept valuation the model shows
    QLabel* loaded_lbl_ = nullptr;
    QPushButton* loaded_btn_ = nullptr;
    /// The kept valuation in the model; id 0 = none, the model shows today's figures.
    services::equity::SavedValuation loaded_;
    double erp_before_load_ = 0.0; ///< the analyst's own settings, which hold for every company
    bool fade_before_load_ = false;

    // ── State ────────────────────────────────────────────────────────────────
    QString current_symbol_;
    QString prefilled_for_;
    services::equity::StockInfo last_info_;
    services::equity::FinancialsData last_financials_;
    QVector<services::equity::Candle> daily_;
    QVector<services::equity::EarningsEvent> reports_; ///< when the company reported
    QVector<services::equity::PeerData> peers_;
    /// Peer medians are on their way (fetched by default for every symbol: the
    /// PEER MEDIAN column is never left blank behind a button).
    bool peers_pending_ = false;
    /// set_symbol() ran while the tab was hidden: the peer fetch starts on the next show.
    bool peers_auto_on_show_ = false;
    bool financials_loaded_ = false;
    bool financials_failed_ = false;
    Method method_ = Method::Fcfe;
    QStringList prefill_notes_;
    double base_ttm_ = 0, base_fy_ = 0, base_avg3_ = 0, base_avg5_ = 0; ///< FCFE bases (absolute)
    double fcff_ttm_ = 0, fcff_fy_ = 0, fcff_avg3_ = 0, fcff_avg5_ = 0; ///< FCFF bases
    double net_debt_ = std::nan(""), minority_ = 0;                     ///< net debt NaN = no balance sheet on file
    /// Per quoted share, reporting currency. NaN = cannot be computed; dps_ 0 = no dividend paid.
    double dps_ = 0, bvps_ = 0;
    double roe_ = 0, payout_ = 0;
    double gross_debt_ = std::nan(""); ///< weighs the WACC; net debt is the bridge to equity
    QString statements_;               ///< "statements to 27 Sep 2026"
    /// Quoted shares per ordinary share (PerShareBasis.h); NaN = a share count is missing.
    double quoted_per_ordinary_ = std::nan("");

    /// Inputs the analyst changed for this symbol: a second pre-fill leaves them alone.
    QSet<const QObject*> edited_;
    bool filling_ = false;
    /// The inputs came from an old copy of the statements, or without any: fill them again
    /// when the current ones arrive.
    bool refill_ = false;
    bool reprice_on_show_ = false; ///< a price arrived while the tab was hidden
    /// The multiples history / Altman Z wait for an exchange rate: run them when it lands.
    bool history_needs_rate_ = false, altman_needs_rate_ = false;

    /// The company's own multiples over the price history on file.
    struct HistStats {
        double mean = std::nan(""), sd = std::nan(""), min = std::nan(""), max = std::nan(""), last = std::nan("");
    };
    HistStats hist_pe_, hist_pb_, hist_ev_;
    QVector<services::equity::multiples::Multiples> past_multiples_; ///< behind them: one a week, the last day last
    double past_close_ = std::nan("");                               ///< close of that last day, as quoted
    double scenario_value_[3] = {std::nan(""), std::nan(""), std::nan("")}; ///< bear, base, bull; reporting currency
    int hist_periods_ = 0;                                                  ///< periods behind them
    int hist_dated_ = 0; ///< of these, with the company's report day on file

    enum class RfSource { Fallback, Market, Local, Reference, User, Saved };
    RfSource rf_source_ = RfSource::Fallback;
    QString rf_label_;
    double rf_shown_pct_ = 0.0;
    double discount_shown_pct_ = 0.0; ///< as the model set it; another value is the analyst's
    qint64 rf_fetched_ms_ = 0;
    double live_rf_pct_ = 0.0; ///< newest US 10Y yield seen (%), 0 = none yet
    qint64 live_rf_ms_ = 0;
    bool hub_active_ = false;
    bool discount_overridden_ = false;

    QHash<QLabel*, const char*> i18n_labels_;
};

} // namespace fincept::screens
