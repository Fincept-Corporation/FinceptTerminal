#pragma once
// SurfaceAnalyticsScreen — 35 financial surface visualizations
// Equity derivatives, fixed income, FX, credit, commodities, risk, macro

#include "SurfaceCapabilities.h"
#include "SurfaceDemoData.h"
#include "SurfaceTypes.h"
#include "core/symbol/IGroupLinked.h"
#include "screens/common/ISectionLinked.h"
#include "screens/common/IStatefulScreen.h"
#include "services/databento/DatabentoService.h"

#include <QEvent>
#include <QHash>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QSet>
#include <QSplitter>
#include <QStackedWidget>
#include <QString>
#include <QVBoxLayout>
#include <QWidget>

#include <memory>

namespace fincept::services::options::market {
struct FreeChain;
}

namespace fincept::ui {
class EmptyState;
}

namespace fincept::surface {

class Surface3DWidget;
class SurfaceTableWidget;
class SurfaceLineWidget;
class SurfaceControlPanel;
class SurfaceDataInspector;
class SurfaceReadView;

class SurfaceAnalyticsScreen : public QWidget,
                               public fincept::screens::IStatefulScreen,
                               public fincept::IGroupLinked,
                               public fincept::screens::ISectionLinked {
    Q_OBJECT
    Q_INTERFACES(fincept::IGroupLinked)
  public:
    explicit SurfaceAnalyticsScreen(QWidget* parent = nullptr);

    void restore_state(const QVariantMap& state) override;
    QVariantMap save_state() const override;
    QString state_key() const override { return "surface_analytics"; }
    int state_version() const override { return 1; }

    /// ISectionLinked — a category: equity_deriv fixed_income fx credit commodities risk macro (also
    /// "category:<id>"); a surface: "surface:<id>" (vol delta gamma vega theta skew local_vol
    /// yield_curve … policy_path, see the table in SurfaceAnalyticsScreen.cpp; "<category>/<id>" too).
    /// The category / surface buttons' click path. focus = underlying symbol, applied as a linked
    /// symbol (no Databento FETCH; an option surface loads its free delayed chain as on a click).
    bool open_section(const QString& section, const QString& focus) override;

    // IGroupLinked — subscribe-only. Equity group changes are forwarded to
    // the SurfaceControlPanel which becomes the new symbol of record; demo data
    // and chart re-render via on_control_symbol_changed.
    void set_group(fincept::SymbolGroup g) override { link_group_ = g; }
    fincept::SymbolGroup group() const override { return link_group_; }
    void on_group_symbol_changed(const fincept::SymbolRef& ref) override;
    fincept::SymbolRef current_symbol() const override;

  private slots:
    void on_category_clicked(int index);
    void on_surface_clicked(int cat, int surf_index);
    void on_view_3d();
    void on_view_table();
    void on_view_line();
    void on_view_read();
    void on_import_csv();
    void on_refresh();
    void on_controls_changed();
    void on_control_symbol_changed(const QString& sym);
    void on_fetch_requested();
    // Databento data slots
    void on_vol_surface_received(const fincept::DatabentoVolSurfaceResult& r);
    void on_ohlcv_received(const fincept::DatabentoOhlcvResult& r);
    void on_futures_received(const fincept::DatabentoFuturesResult& r);
    void on_surface_received(const fincept::DatabentoSurfaceResult& r);
    void on_db_fetch_started(const QString& desc);
    void on_db_fetch_failed(const QString& err);
    void on_db_raw_response(const QString& cmd, const QString& raw_stdout);

  protected:
    void showEvent(QShowEvent* e) override;
    void hideEvent(QHideEvent* e) override;
    void changeEvent(QEvent* e) override;

  private:
    enum class ViewMode { Surface3D = 0, Table = 1, Line = 2, Read = 3 };

    void setup_ui();
    /// Re-apply tr() lookups to the fixed-label toolbar buttons.
    void retranslateUi();
    QWidget* build_category_bar();
    QWidget* build_surface_bar();
    void refresh_surface_bar();
    void load_demo_data();
    void update_chart();
    void update_metrics();
    void update_inspector_lineage();
    void dispatch_csv(const QString& path);
    void apply_view_mode_buttons();
    void update_line_view();
    /// READ: hands the surface on screen to the page that says what it means.
    void update_read_view();
    void refresh_provider_status();
    /// Fill the control panel's dataset picker from Databento's dataset listing
    /// (needs the API key; one Python call per session, then served from the cache).
    void load_dataset_list();
    void load_dataset_range_for_active_capability();
    /// Derive Correlation / PCA / VaR / Drawdown / Beta from an OHLCV response (see the
    /// definition) and mark exactly those surfaces as real data.
    void apply_risk_surfaces(const fincept::DatabentoOhlcvResult& r);

    /// Mark `type`'s z-grid as holding genuine (fetched or imported) data and
    /// refresh the tier badge. Called only from a provider/CSV path that
    /// actually wrote the grid.
    void mark_chart_real(ChartType type);
    /// Re-apply the control panel's DEMO badge for whatever surface is on
    /// screen. Every surface starts synthetic; the badge is per-surface, not
    /// per-screen, so switching from a fetched surface to an un-fetched one has
    /// to put DEMO back.
    void sync_synthetic_badge();

    // ── Free delayed option chain (class B: public Cboe quotes, Yahoo fallback) ──
    // The option surfaces (is_option_chain_chart: volatility, Greeks, skew, local
    // volatility, liquidity, implied dividend) open on the underlying's delayed listed
    // chain instead of the synthetic sample: FreeOptionChainService (cached in memory
    // and on disk, "as of" = the quote time) through the app-wide AutoLoadGate, visible
    // screen only, cancelled on hide. The banner says DELAYED with the source and time.
    // Databento (FETCH) is the paid source: the consolidated market at a session's close.
    /// Next turn: maybe_load_free_chain() (after the surface / symbol settles).
    void schedule_free_chain();
    void maybe_load_free_chain();
    /// `user_run` (REFRESH) bypasses the gate and the 5-minute memory copy.
    void start_free_chain(bool user_run);
    /// The user's own market has no option chains here: say so, and offer the US ones. False when
    /// that does not apply (they asked for US options, the surface needs none, it is on screen).
    bool show_not_covered_page();
    /// Draws every option surface from an analysed chain, whichever source it is from.
    void apply_option_chain(const std::shared_ptr<const fincept::services::options::market::FreeChain>& chain);
    void release_free_gate();
    /// The strip above the chart: DELAYED (free chain) / CLOSING QUOTES (Databento chain) /
    /// loading / SAMPLE (+ why and where real data comes from) / hidden (other fetched or
    /// CSV data on screen).
    void update_source_banner();
    /// True when the option surface on screen is still sample data because the free
    /// delayed feed has no chain for the current underlying (free_failed_symbol_).
    bool free_failure_applies() const;
    /// The designed page in place of the chart for that case ("No listed options for
    /// X", BACK TO the last underlying whose chain loaded, RETRY). True when shown.
    bool show_free_failure_page();

    QString current_symbol_or_default() const;
    float spot_for(const QString& sym) const;
    /// True when `sym` has a REAL quote (subscribed cache or hub) - i.e. spot_for()
    /// is not returning its 100.0 placeholder, which must never reach a data provider.
    bool has_live_spot(const QString& sym) const;
    /// (Re)subscribe to the current symbol's `market:quote:<sym>` while visible so
    /// spot_cache_ holds a live price. Nothing else ever populated it, so spot_for()
    /// returned the 100.0 placeholder for any symbol no other screen happened to be
    /// subscribed to.
    void resubscribe_spot();
    const std::vector<std::vector<float>>* active_z_grid() const;

    // Control bar widgets (kept for dynamic rebuild)
    QWidget* category_bar_ = nullptr;
    QWidget* surface_bar_ = nullptr;
    QPushButton* btn_3d_ = nullptr;
    QPushButton* btn_table_ = nullptr;
    QPushButton* btn_line_ = nullptr;
    QPushButton* btn_read_ = nullptr;
    QPushButton* import_btn_ = nullptr;  // fixed-label, cached for retranslateUi
    QPushButton* refresh_btn_ = nullptr; // fixed-label, cached for retranslateUi

    // Main panels
    SurfaceControlPanel* control_panel_ = nullptr;
    SurfaceDataInspector* data_inspector_ = nullptr;
    Surface3DWidget* surface_3d_ = nullptr;
    SurfaceTableWidget* surface_table_ = nullptr;
    SurfaceLineWidget* surface_line_ = nullptr;
    SurfaceReadView* read_view_ = nullptr;
    QStackedWidget* view_stack_ = nullptr;
    /// Page 3 of view_stack_: no free delayed chain for the underlying (show_free_failure_page).
    fincept::ui::EmptyState* chain_state_ = nullptr;
    /// Underlying its primary button opens (BACK TO / OPEN); empty = the button retries.
    QString chain_state_back_;
    /// The user asked for US options although their own market has none here (saved with the state).
    bool us_options_ok_ = false;
    bool home_options_asked_ = false; ///< the list of the home exchange's options is on its way
    QString home_options_why_;        ///< why the home exchange's options cannot be had, once it is known
    /// Always-visible banner directly above the chart, shown whenever the
    /// surface on screen is SurfaceDemoData's random output. The control
    /// panel's DEMO badge lives inside the ASSET group box, which
    /// apply_capability_visibility() *hides* for the 12 surfaces that need no
    /// underlying — precisely the always-synthetic ones. Those users saw
    /// fabricated curves with no marking at all.
    QLabel* demo_banner_ = nullptr;

    // State
    int active_category_ = 0;
    ChartType active_chart_ = ChartType::Volatility;
    ViewMode view_mode_ = ViewMode::Surface3D;

    // ---- Data for all 35 surfaces ----
    VolatilitySurfaceData vol_data_;
    GreeksSurfaceData delta_data_, gamma_data_, vega_data_, theta_data_;
    SkewSurfaceData skew_data_;
    LocalVolData local_vol_data_;
    YieldCurveData yield_data_;
    SwaptionVolData swaption_data_;
    CapFloorVolData capfloor_data_;
    BondSpreadData bond_spread_data_;
    OISBasisData ois_data_;
    RealYieldData real_yield_data_;
    ForwardRateData fwd_rate_data_;
    FXVolData fx_vol_data_;
    FXForwardPointsData fx_fwd_data_;
    CrossCurrencyBasisData xccy_data_;
    CDSSpreadData cds_data_;
    CreditTransitionData credit_trans_data_;
    RecoveryRateData recovery_data_;
    CommodityForwardData cmdty_fwd_data_;
    CommodityVolData cmdty_vol_data_;
    CrackSpreadData crack_data_;
    ContangoData contango_data_;
    CorrelationMatrixData corr_data_;
    PCAData pca_data_;
    VaRData var_data_;
    StressTestData stress_data_;
    FactorExposureData factor_data_;
    LiquidityData liquidity_data_;
    DrawdownData drawdown_data_;
    BetaData beta_data_;
    ImpliedDividendData impl_div_data_;
    InflationExpData inflation_data_;
    MonetaryPolicyData monetary_data_;

    /// ChartTypes (as int) whose z-grid currently holds real fetched/imported
    /// data rather than SurfaceDemoData's random output. Everything not in here
    /// is synthetic and must be badged DEMO. Cleared by load_demo_data().
    QSet<int> real_data_charts_;
    /// The subset of real_data_charts_ drawn from option_chain_ (the free delayed chain or
    /// Databento's: FreeChain::source).
    QSet<int> chain_charts_;
    /// The subset worked out from the basket's daily closes, and those closes as returns.
    QSet<int> history_charts_;
    QStringList history_names_;
    QVector<QVector<double>> history_returns_;
    std::shared_ptr<const fincept::services::options::market::FreeChain> option_chain_;
    quint64 free_req_ = 0;          ///< FreeOptionChainService request in flight (0 = none)
    quint64 free_ticket_ = 0;       ///< AutoLoadGate ticket of the automatic load (0 = none)
    bool free_queued_ = false;      ///< waiting for a gate slot
    bool free_scheduled_ = false;
    QString free_loading_symbol_;   ///< symbol being loaded ("" = none)
    QString free_failed_symbol_;    ///< not retried automatically this session (REFRESH retries)
    QString free_failed_message_;
    QString free_failed_status_;    ///< no_options / bad_symbol / feed_unavailable / thin
    QString free_good_symbol_;      ///< last underlying whose delayed chain loaded (BACK TO)

    // Symbol group link — SymbolGroup::None when unlinked.
    fincept::SymbolGroup link_group_ = fincept::SymbolGroup::None;

    // Spot cache, populated from DataHub::peek("market:quote:<sym>") on demand.
    // Falls back to a constant if the hub has no quote for the symbol.
    QHash<QString, float> spot_cache_;
    QString spot_symbol_; // symbol whose quote topic is currently subscribed ("" = none)
    /// True while on_group_symbol_changed() is applying a symbol it received, so the
    /// resulting on_control_symbol_changed() does not publish it straight back.
    bool applying_group_symbol_ = false;

    // Category accent colors (R,G,B)
    static constexpr int CAT_COLORS[][3] = {
        {51, 153, 255},  // EQUITY DERIV — blue
        {102, 217, 140}, // FIXED INCOME — green
        {255, 191, 51},  // FX           — gold
        {230, 89, 89},   // CREDIT       — red
        {191, 140, 255}, // COMMODITIES  — purple
        {255, 140, 38},  // RISK         — orange
        {89, 217, 242},  // MACRO        — cyan
    };
};

} // namespace fincept::surface
