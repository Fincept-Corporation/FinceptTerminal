// src/screens/surface_analytics/SurfaceAnalyticsScreen_Views.cpp
//
// View-mode renderers: update_chart (3D surface), update_metrics, the data
// inspector lineage panel, the line-view variant, plus the canned demo
// dataset loader.
//
// Part of the partial-class split of SurfaceAnalyticsScreen.cpp.

#include "Surface3DWidget.h"
#include "SurfaceAnalyticsScreen.h"
#include "SurfaceCapabilities.h"
#include "SurfaceControlPanel.h"
#include "SurfaceCsvImporter.h"
#include "SurfaceDataInspector.h"
#include "SurfaceDefaults.h"
#include "SurfaceLineWidget.h"
#include "SurfaceReadView.h"
#include "SurfaceReading.h"
#include "SurfaceScale.h"
#include "SurfaceTableWidget.h"
#include "core/logging/Logger.h"
#include "core/session/ScreenStateManager.h"
#include "datahub/DataHub.h"
#include "datahub/DataHubMetaTypes.h"
#include "services/markets/MarketDataService.h"
#include "services/options/DerivMarketData.h"
#include "ui/theme/Theme.h"

#include <QFileDialog>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QSplitter>
#include <QStackedWidget>
#include <QStringList>
#include <QVBoxLayout>
#include <QVariant>

#include <cmath>
#include <limits>
#include <string>

namespace fincept::surface {

namespace {
/// "M3", "+25M". Appended, not "M" + std::to_string(n): GCC 12 mistakes that for an overflow.
std::string sav_label(const char* before, int n, const char* after = "") {
    std::string label(before);
    label += std::to_string(n);
    label += after;
    return label;
}
} // namespace

using namespace fincept::ui;

void SurfaceAnalyticsScreen::refresh_surface_bar() {
    auto* main_layout = qobject_cast<QVBoxLayout*>(layout());
    if (!main_layout)
        return;
    int idx = main_layout->indexOf(surface_bar_);
    if (idx < 0)
        return;
    main_layout->removeWidget(surface_bar_);
    surface_bar_->deleteLater();
    surface_bar_ = build_surface_bar();
    main_layout->insertWidget(idx, surface_bar_);
}

// ── Data loading ─────────────────────────────────────────────────────────────
void SurfaceAnalyticsScreen::load_demo_data() {
    // This overwrites EVERY surface with random sample data, so every prior
    // fetch/import is discarded and every surface is synthetic again. The badge
    // is driven off `real_data_charts_` rather than a single screen-wide flag,
    // because a fetch only ever replaces one or two grids — the rest stay fake
    // and must keep saying DEMO when the user clicks over to them.
    real_data_charts_.clear();
    chain_charts_.clear();
    history_charts_.clear();
    option_chain_.reset();
    sync_synthetic_badge();
    QString qsym = current_symbol_or_default();
    std::string sym = qsym.toStdString();
    float spot = spot_for(qsym);

    // Build a basket vector<string> from the control-panel state for risk surfaces.
    std::vector<std::string> basket;
    if (control_panel_) {
        for (const QString& s : control_panel_->state().basket)
            basket.push_back(s.toStdString());
    }
    if (basket.empty()) {
        for (auto* s : defaults::RISK_BASKET)
            basket.emplace_back(s);
    }

    vol_data_ = generate_vol_surface(sym.c_str(), spot);
    delta_data_ = generate_delta_surface(sym.c_str(), spot);
    gamma_data_ = generate_gamma_surface(sym.c_str(), spot);
    vega_data_ = generate_vega_surface(sym.c_str(), spot);
    theta_data_ = generate_theta_surface(sym.c_str(), spot);
    skew_data_ = generate_skew_surface(sym.c_str());
    local_vol_data_ = generate_local_vol(sym.c_str(), spot);

    yield_data_ = generate_yield_curve();
    swaption_data_ = generate_swaption_vol();
    capfloor_data_ = generate_capfloor_vol();
    bond_spread_data_ = generate_bond_spread();
    ois_data_ = generate_ois_basis();
    real_yield_data_ = generate_real_yield();
    fwd_rate_data_ = generate_forward_rate();

    fx_vol_data_ = generate_fx_vol();
    fx_fwd_data_ = generate_fx_forward_points();
    xccy_data_ = generate_xccy_basis();

    cds_data_ = generate_cds_spread();
    credit_trans_data_ = generate_credit_transition();
    recovery_data_ = generate_recovery_rate();

    cmdty_fwd_data_ = generate_commodity_forward();
    cmdty_vol_data_ = generate_commodity_vol();
    crack_data_ = generate_crack_spread();
    contango_data_ = generate_contango();

    corr_data_ = generate_correlation(basket);
    pca_data_ = generate_pca(basket);
    var_data_ = generate_var();
    stress_data_ = generate_stress_test();
    factor_data_ = generate_factor_exposure(basket);
    liquidity_data_ = generate_liquidity(sym.c_str(), spot);
    drawdown_data_ = generate_drawdown(basket);
    beta_data_ = generate_beta(basket);
    impl_div_data_ = generate_implied_dividend(sym.c_str(), spot);

    inflation_data_ = generate_inflation_expectations();
    monetary_data_ = generate_monetary_policy();
}

// ── Chart routing ─────────────────────────────────────────────────────────────
void SurfaceAnalyticsScreen::update_chart() {
    // An option surface whose underlying has no free delayed chain: the designed page
    // ("No listed options for X", BACK TO …) instead of a sample surface.
    if (show_not_covered_page() || show_free_failure_page())
        return;
    auto minmax =[](const std::vector<std::vector<float>>& z, float& mn, float& mx) {
        // Seeded with +/-infinity, not +/-9999: a grid whose values all sit above 9999
        // (index-futures prices, NQ ~20,000) never lowered a 9999 minimum, so the
        // surface was scaled from a floor that isn't in the data. Non-finite cells are
        // skipped; an empty / all-NaN grid falls back to a unit range.
        mn = std::numeric_limits<float>::infinity();
        mx = -std::numeric_limits<float>::infinity();
        for (const auto& row : z)
            for (float v : row) {
                if (!std::isfinite(v))
                    continue;
                mn = std::min(mn, v);
                mx = std::max(mx, v);
            }
        if (mn > mx) {
            mn = 0.0f;
            mx = 1.0f;
        }
    };

    auto fmt_strikes = [](const std::vector<float>& s) { return surface_strike_labels(s, "$"); };
    auto fmt_percent = [](const std::vector<float>& s) {
        std::vector<std::string> v;
        for (float f : s)
            v.push_back(QString::number(double(f), 'g', 4).toStdString() + "%");
        return v;
    };
    auto fmt_dtes = [](const std::vector<int>& s) {
        std::vector<std::string> v;
        for (int i : s) {
            char b[16];
            std::snprintf(b, 16, "%dD", i);
            v.push_back(b);
        }
        return v;
    };
    auto fmt_months = [](const std::vector<int>& s) {
        std::vector<std::string> v;
        for (int i : s) {
            char b[16];
            std::snprintf(b, 16, "%dM", i);
            v.push_back(b);
        }
        return v;
    };

    auto fmt_contracts = [](const std::vector<int>& months) {
        std::vector<std::string> v;
        for (int m : months)
            v.push_back(sav_label("M", m));
        return v;
    };
    // Fetched futures name their delivery months; the sample counts them.
    const auto crack_months = crack_data_.month_labels.size() == crack_data_.contract_months.size()
                                  ? crack_data_.month_labels
                                  : fmt_contracts(crack_data_.contract_months);
    std::vector<int> vol_contracts;
    for (float contract : cmdty_vol_data_.strikes)
        vol_contracts.push_back((int)contract);

    float mn, mx;

    // ── Capability-driven view-mode coercion ───────────────────────────────
    // A surface declares which views it supports. If the active view_mode_ is
    // not supported, fall back to the first one that is.
    const auto& cap = capability_for(active_chart_);
    ViewMode mode = view_mode_;
    if (mode == ViewMode::Surface3D && !cap.supports_3d)
        mode = cap.supports_table ? ViewMode::Table : ViewMode::Line;
    if (mode == ViewMode::Line && !cap.supports_line)
        mode = cap.supports_table ? ViewMode::Table : ViewMode::Surface3D;
    if (mode == ViewMode::Table && !cap.supports_table)
        mode = cap.supports_3d ? ViewMode::Surface3D : ViewMode::Line;

    surface_3d_->set_supported(cap.supports_3d);

    if (mode == ViewMode::Line) {
        view_stack_->setCurrentIndex(2);
        update_line_view();
        return;
    }

    if (mode == ViewMode::Table) {
        view_stack_->setCurrentIndex(1);

        switch (active_chart_) {
            case ChartType::Volatility:
                surface_table_->show_vol(vol_data_);
                return;
            case ChartType::DeltaSurface:
                surface_table_->show_greeks(delta_data_);
                return;
            case ChartType::GammaSurface:
                surface_table_->show_greeks(gamma_data_);
                return;
            case ChartType::VegaSurface:
                surface_table_->show_greeks(vega_data_);
                return;
            case ChartType::ThetaSurface:
                surface_table_->show_greeks(theta_data_);
                return;
            case ChartType::Correlation:
                surface_table_->show_correlation(corr_data_);
                return;
            case ChartType::YieldCurve:
                surface_table_->show_yield(yield_data_);
                return;
            case ChartType::PCA:
                surface_table_->show_pca(pca_data_);
                return;
            default:
                break;
        }

        // Generic table fallback
        std::vector<std::string> r_labels, c_labels;
        const std::vector<std::vector<float>>* zptr = nullptr;
        bool div = false;

        switch (active_chart_) {
            case ChartType::LocalVolSurface:
                r_labels = fmt_dtes(local_vol_data_.expirations);
                c_labels = fmt_strikes(local_vol_data_.strikes);
                zptr = &local_vol_data_.z;
                break;
            case ChartType::LiquidityHeatmap:
                r_labels = fmt_dtes(liquidity_data_.expirations);
                c_labels = fmt_strikes(liquidity_data_.strikes);
                zptr = &liquidity_data_.z;
                break;
            case ChartType::ImpliedDividend:
                r_labels = fmt_dtes(impl_div_data_.expirations);
                c_labels = fmt_strikes(impl_div_data_.strikes);
                zptr = &impl_div_data_.z;
                break;
            case ChartType::CommodityVol:
                r_labels = fmt_dtes(cmdty_vol_data_.expirations);
                c_labels = fmt_contracts(vol_contracts);
                zptr = &cmdty_vol_data_.z;
                break;
            case ChartType::CrackSpread:
                r_labels = crack_data_.spread_types;
                c_labels = crack_months;
                zptr = &crack_data_.z;
                div = true;
                break;
            case ChartType::CapFloorVol:
                r_labels = fmt_months(capfloor_data_.maturities);
                c_labels = fmt_percent(capfloor_data_.strikes);
                zptr = &capfloor_data_.z;
                break;
            case ChartType::OISBasis:
                c_labels = fmt_months(ois_data_.tenors);
                zptr = &ois_data_.z;
                div = true;
                break;
            case ChartType::RealYield:
                c_labels = fmt_months(real_yield_data_.maturities);
                zptr = &real_yield_data_.z;
                div = true;
                break;
            case ChartType::FXVol:
                r_labels = fmt_dtes(fx_vol_data_.tenors);
                for (float d : fx_vol_data_.deltas)
                    c_labels.push_back(std::to_string((int)d) + "D");
                zptr = &fx_vol_data_.z;
                break;
            case ChartType::CrossCurrencyBasis:
                r_labels = xccy_data_.pairs;
                c_labels = fmt_months(xccy_data_.tenors);
                zptr = &xccy_data_.z;
                div = true;
                break;
            case ChartType::RecoveryRate:
                r_labels = recovery_data_.sectors;
                c_labels = recovery_data_.seniorities;
                zptr = &recovery_data_.z;
                break;
            case ChartType::VaR:
                r_labels = fmt_percent(var_data_.confidence_levels);
                c_labels = fmt_dtes(var_data_.horizons);
                zptr = &var_data_.z;
                break;
            case ChartType::InflationExpectations:
                for (int h : inflation_data_.horizons)
                    c_labels.push_back(std::to_string(h) + "Y");
                zptr = &inflation_data_.z;
                break;
            case ChartType::SkewSurface:
                for (int e : skew_data_.expirations)
                    r_labels.push_back(std::to_string(e) + "D");
                for (float d : skew_data_.deltas)
                    c_labels.push_back(std::to_string((int)d) + "D");
                zptr = &skew_data_.z;
                break;
            case ChartType::SwaptionVol:
                for (int e : swaption_data_.option_expiries)
                    r_labels.push_back(std::to_string(e) + "M");
                for (int t : swaption_data_.swap_tenors)
                    c_labels.push_back(std::to_string(t) + "M");
                zptr = &swaption_data_.z;
                break;
            case ChartType::BondSpread:
                r_labels = bond_spread_data_.ratings;
                for (int m : bond_spread_data_.maturities)
                    c_labels.push_back(std::to_string(m) + "M");
                zptr = &bond_spread_data_.z;
                break;
            case ChartType::CDSSpread:
                r_labels = cds_data_.entities;
                for (int t : cds_data_.tenors)
                    c_labels.push_back(std::to_string(t) + "M");
                zptr = &cds_data_.z;
                break;
            case ChartType::CreditTransition:
                r_labels = credit_trans_data_.ratings;
                c_labels = credit_trans_data_.to_ratings;
                zptr = &credit_trans_data_.z;
                break;
            case ChartType::StressTestPnL:
                r_labels = stress_data_.scenarios;
                c_labels = stress_data_.portfolios;
                zptr = &stress_data_.z;
                div = true;
                break;
            case ChartType::FactorExposure:
                r_labels = factor_data_.assets;
                c_labels = factor_data_.factors;
                zptr = &factor_data_.z;
                div = true;
                break;
            case ChartType::Drawdown:
                r_labels = drawdown_data_.assets;
                for (int w : drawdown_data_.windows)
                    c_labels.push_back(std::to_string(w) + "D");
                zptr = &drawdown_data_.z;
                break;
            case ChartType::BetaSurface:
                r_labels = beta_data_.assets;
                for (int h : beta_data_.horizons)
                    c_labels.push_back(std::to_string(h) + "D");
                zptr = &beta_data_.z;
                div = true;
                break;
            case ChartType::CommodityForward:
                r_labels = cmdty_fwd_data_.commodities;
                for (int m : cmdty_fwd_data_.contract_months)
                    c_labels.push_back(sav_label("M", m));
                zptr = &cmdty_fwd_data_.z;
                break;
            case ChartType::ContangoBackwardation:
                r_labels = contango_data_.commodities;
                for (int m : contango_data_.contract_months)
                    c_labels.push_back(sav_label("M", m));
                zptr = &contango_data_.z;
                div = true;
                break;
            case ChartType::MonetaryPolicyPath:
                r_labels = monetary_data_.central_banks;
                if (!monetary_data_.step_labels.empty()) {
                    c_labels = monetary_data_.step_labels; // fetched: contract months
                } else {
                    for (int m : monetary_data_.meetings_ahead)
                        c_labels.push_back(sav_label("Mtg", m));
                }
                zptr = &monetary_data_.z;
                break;
            case ChartType::ForwardRate:
                for (int st : fwd_rate_data_.start_tenors)
                    r_labels.push_back(sav_label("+", st, "M"));
                for (int w : fwd_rate_data_.forward_periods)
                    c_labels.push_back(std::to_string(w) + "M");
                zptr = &fwd_rate_data_.z;
                break;
            case ChartType::FXForwardPoints:
                r_labels = fx_fwd_data_.pairs;
                if (!fx_fwd_data_.tenor_labels.empty()) {
                    c_labels = fx_fwd_data_.tenor_labels; // fetched: deferred contracts
                } else {
                    for (int t : fx_fwd_data_.tenors)
                        c_labels.push_back(std::to_string(t) + "M");
                }
                zptr = &fx_fwd_data_.z;
                div = true;
                break;
            default:
                break;
        }

        // Also when there is nothing to show: the table must not keep the surface before.
        static const std::vector<std::vector<float>> kNothing;
        const auto& z = zptr ? *zptr : kNothing;
        minmax(z, mn, mx);
        surface_table_->show_generic_matrix(r_labels, c_labels, z, mn, mx, div);
        return;
    }

    // ── 3D mode ───────────────────────────────────────────────────────────────
    view_stack_->setCurrentIndex(mode == ViewMode::Read ? view_stack_->indexOf(read_view_) : 0);

    switch (active_chart_) {
        case ChartType::Volatility: {
            minmax(vol_data_.z, mn, mx);
            auto sl = fmt_strikes(vol_data_.strikes), dl = fmt_dtes(vol_data_.expirations);
            surface_3d_->set_surface(vol_data_.z, "STRIKE", "IV %", "DTE", mn, mx, false, &sl, &dl);
            break;
        }
        case ChartType::DeltaSurface: {
            minmax(delta_data_.z, mn, mx);
            auto sl = fmt_strikes(delta_data_.strikes), dl = fmt_dtes(delta_data_.expirations);
            surface_3d_->set_surface(delta_data_.z, "STRIKE", "DELTA", "DTE", mn, mx, false, &sl, &dl);
            break;
        }
        case ChartType::GammaSurface: {
            minmax(gamma_data_.z, mn, mx);
            auto sl = fmt_strikes(gamma_data_.strikes), dl = fmt_dtes(gamma_data_.expirations);
            surface_3d_->set_surface(gamma_data_.z, "STRIKE", "GAMMA", "DTE", mn, mx, false, &sl, &dl);
            break;
        }
        case ChartType::VegaSurface: {
            minmax(vega_data_.z, mn, mx);
            auto sl = fmt_strikes(vega_data_.strikes), dl = fmt_dtes(vega_data_.expirations);
            surface_3d_->set_surface(vega_data_.z, "STRIKE", "VEGA", "DTE", mn, mx, false, &sl, &dl);
            break;
        }
        case ChartType::ThetaSurface: {
            minmax(theta_data_.z, mn, mx);
            auto sl = fmt_strikes(theta_data_.strikes), dl = fmt_dtes(theta_data_.expirations);
            surface_3d_->set_surface(theta_data_.z, "STRIKE", "THETA", "DTE", mn, mx, true, &sl, &dl);
            break;
        }
        case ChartType::SkewSurface: {
            minmax(skew_data_.z, mn, mx);
            std::vector<std::string> dl, sl;
            for (float d : skew_data_.deltas) {
                char b[16];
                std::snprintf(b, 16, "%dD", (int)d);
                dl.push_back(b);
            }
            for (int e : skew_data_.expirations) {
                char b[16];
                std::snprintf(b, 16, "%dD", e);
                sl.push_back(b);
            }
            surface_3d_->set_surface(skew_data_.z, "CALL DELTA", "IV %", "DTE", mn, mx, false, &dl, &sl);
            break;
        }
        case ChartType::LocalVolSurface: {
            minmax(local_vol_data_.z, mn, mx);
            auto sl = fmt_strikes(local_vol_data_.strikes), dl = fmt_dtes(local_vol_data_.expirations);
            surface_3d_->set_surface(local_vol_data_.z, "STRIKE", "LV %", "DTE", mn, mx, false, &sl, &dl);
            break;
        }
        case ChartType::YieldCurve: {
            minmax(yield_data_.z, mn, mx);
            std::vector<std::string> ml;
            for (int m : yield_data_.maturities) {
                char b[16];
                std::snprintf(b, 16, "%dM", m);
                ml.push_back(b);
            }
            // Fetched data labels its rows with settlement dates; the sample has none.
            const bool dated = yield_data_.time_labels.size() == yield_data_.z.size();
            surface_3d_->set_surface(yield_data_.z, "MATURITY", "YIELD %", dated ? "DATE" : "TIME", mn, mx, false,
                                     &ml, dated ? &yield_data_.time_labels : nullptr);
            break;
        }
        case ChartType::SwaptionVol: {
            minmax(swaption_data_.z, mn, mx);
            auto tl = fmt_months(swaption_data_.swap_tenors), el = fmt_months(swaption_data_.option_expiries);
            surface_3d_->set_surface(swaption_data_.z, "TENOR", "VOL bp", "EXPIRY", mn, mx, false, &tl, &el);
            break;
        }
        case ChartType::CapFloorVol: {
            minmax(capfloor_data_.z, mn, mx);
            auto tl = fmt_months(capfloor_data_.maturities);
            auto sl = fmt_percent(capfloor_data_.strikes);
            surface_3d_->set_surface(capfloor_data_.z, "STRIKE", "VOL bp", "MATURITY", mn, mx, false, &sl, &tl);
            break;
        }
        case ChartType::BondSpread: {
            minmax(bond_spread_data_.z, mn, mx);
            auto ml = fmt_months(bond_spread_data_.maturities);
            surface_3d_->set_surface(bond_spread_data_.z, "MATURITY", "SPREAD bp", "RATING", mn, mx, false, &ml,
                                     &bond_spread_data_.ratings);
            break;
        }
        case ChartType::OISBasis: {
            minmax(ois_data_.z, mn, mx);
            auto tl = fmt_months(ois_data_.tenors);
            surface_3d_->set_surface(ois_data_.z, "TENOR", "BASIS bp", "TIME", mn, mx, true, &tl, nullptr);
            break;
        }
        case ChartType::RealYield: {
            minmax(real_yield_data_.z, mn, mx);
            auto ml = fmt_months(real_yield_data_.maturities);
            surface_3d_->set_surface(real_yield_data_.z, "MATURITY", "REAL YLD %", "TIME", mn, mx, true, &ml, nullptr);
            break;
        }
        case ChartType::ForwardRate: {
            minmax(fwd_rate_data_.z, mn, mx);
            auto tl = fmt_months(fwd_rate_data_.start_tenors);
            auto fl = fmt_months(fwd_rate_data_.forward_periods);
            surface_3d_->set_surface(fwd_rate_data_.z, "FWD PERIOD", "FWD RATE %", "START TENOR", mn, mx, false, &fl,
                                     &tl);
            break;
        }
        case ChartType::FXVol: {
            minmax(fx_vol_data_.z, mn, mx);
            std::vector<std::string> dl, tl;
            for (float d : fx_vol_data_.deltas) {
                char b[16];
                std::snprintf(b, 16, "%dD", (int)d);
                dl.push_back(b);
            }
            for (int t : fx_vol_data_.tenors) {
                char b[16];
                std::snprintf(b, 16, "%dD", t);
                tl.push_back(b);
            }
            surface_3d_->set_surface(fx_vol_data_.z, "DELTA", "VOL %", "TENOR", mn, mx, false, &dl, &tl);
            break;
        }
        case ChartType::FXForwardPoints: {
            minmax(fx_fwd_data_.z, mn, mx);
            // Fetched futures data counts deferred contracts (C+1 ...), not months.
            const bool contracts = fx_fwd_data_.tenor_labels.size() == fx_fwd_data_.tenors.size() &&
                                   !fx_fwd_data_.tenor_labels.empty();
            auto tl = contracts ? fx_fwd_data_.tenor_labels : fmt_months(fx_fwd_data_.tenors);
            surface_3d_->set_surface(fx_fwd_data_.z, contracts ? "CONTRACT" : "TENOR", "FWD PTS", "PAIR", mn, mx, true,
                                     &tl, &fx_fwd_data_.pairs);
            break;
        }
        case ChartType::CrossCurrencyBasis: {
            minmax(xccy_data_.z, mn, mx);
            auto tl = fmt_months(xccy_data_.tenors);
            surface_3d_->set_surface(xccy_data_.z, "TENOR", "BASIS bp", "PAIR", mn, mx, true, &tl, &xccy_data_.pairs);
            break;
        }
        case ChartType::CDSSpread: {
            minmax(cds_data_.z, mn, mx);
            auto tl = fmt_months(cds_data_.tenors);
            surface_3d_->set_surface(cds_data_.z, "TENOR", "SPREAD bp", "ENTITY", mn, mx, false, &tl,
                                     &cds_data_.entities);
            break;
        }
        case ChartType::CreditTransition: {
            minmax(credit_trans_data_.z, mn, mx);
            surface_3d_->set_surface(credit_trans_data_.z, "TO RATING", "PROB %", "FROM RATING", mn, mx, false,
                                     &credit_trans_data_.to_ratings, &credit_trans_data_.ratings);
            break;
        }
        case ChartType::RecoveryRate: {
            minmax(recovery_data_.z, mn, mx);
            surface_3d_->set_surface(recovery_data_.z, "SENIORITY", "RECOVERY %", "SECTOR", mn, mx, false,
                                     &recovery_data_.seniorities, &recovery_data_.sectors);
            break;
        }
        case ChartType::CommodityForward: {
            minmax(cmdty_fwd_data_.z, mn, mx);
            std::vector<std::string> ml;
            for (int m : cmdty_fwd_data_.contract_months) {
                char b[8];
                std::snprintf(b, 8, "M%d", m);
                ml.push_back(b);
            }
            surface_3d_->set_surface(cmdty_fwd_data_.z, "CONTRACT", "PRICE", "COMMODITY", mn, mx, false, &ml,
                                     &cmdty_fwd_data_.commodities);
            break;
        }
        case ChartType::CommodityVol: {
            minmax(cmdty_vol_data_.z, mn, mx);
            auto cl = fmt_contracts(vol_contracts);
            auto wl = fmt_dtes(cmdty_vol_data_.expirations);
            surface_3d_->set_surface(cmdty_vol_data_.z, "CONTRACT", "REALISED VOL %", "TRADING DAYS", mn, mx, false,
                                     &cl, &wl);
            break;
        }
        case ChartType::CrackSpread: {
            minmax(crack_data_.z, mn, mx);
            surface_3d_->set_surface(crack_data_.z, "CONTRACT", "SPREAD $/bbl", "PRODUCT", mn, mx, true, &crack_months,
                                     &crack_data_.spread_types);
            break;
        }
        case ChartType::ContangoBackwardation: {
            minmax(contango_data_.z, mn, mx);
            std::vector<std::string> ml;
            for (int m : contango_data_.contract_months) {
                char b[8];
                std::snprintf(b, 8, "M%d", m);
                ml.push_back(b);
            }
            surface_3d_->set_surface(contango_data_.z, "CONTRACT", "ROLL %", "COMMODITY", mn, mx, true, &ml,
                                     &contango_data_.commodities);
            break;
        }
        case ChartType::Correlation: {
            // CorrelationMatrixData::z is [time_slice][n*n] — one FLATTENED n×n
            // matrix per observation window (see generate_correlation, and the
            // table view's show_correlation which already reads it that way).
            // Indexing it as z[row][col] pulled the first n entries of the first
            // n *time slices*, i.e. row 0 of the matrix sampled at n different
            // times, and rendered that as a correlation matrix. Take the most
            // recent slice and unflatten it, matching the table view exactly.
            const int n = (int)corr_data_.assets.size();
            if (n <= 0 || corr_data_.z.empty())
                break;
            const auto& last = corr_data_.z.back();
            if ((int)last.size() < n * n)
                break;
            std::vector<std::vector<float>> slice(n, std::vector<float>(n));
            for (int r = 0; r < n; r++)
                for (int c = 0; c < n; c++)
                    slice[r][c] = last[r * n + c];
            surface_3d_->set_surface(slice, "ASSET", "CORR", "ASSET", -1.f, 1.f, true, &corr_data_.assets,
                                     &corr_data_.assets);
            break;
        }
        case ChartType::PCA: {
            minmax(pca_data_.z, mn, mx);
            surface_3d_->set_surface(pca_data_.z, "PC", "LOADING", "ASSET", mn, mx, true, &pca_data_.factors,
                                     &pca_data_.assets);
            break;
        }
        case ChartType::VaR: {
            minmax(var_data_.z, mn, mx);
            const auto hl = fmt_dtes(var_data_.horizons), cl = fmt_percent(var_data_.confidence_levels);
            surface_3d_->set_surface(var_data_.z, "HORIZON", "VaR %", "CONFIDENCE", mn, mx, false, &hl, &cl);
            break;
        }
        case ChartType::StressTestPnL: {
            minmax(stress_data_.z, mn, mx);
            surface_3d_->set_surface(stress_data_.z, "PORTFOLIO", "P&L %", "SCENARIO", mn, mx, true,
                                     &stress_data_.portfolios, &stress_data_.scenarios);
            break;
        }
        case ChartType::FactorExposure: {
            minmax(factor_data_.z, mn, mx);
            surface_3d_->set_surface(factor_data_.z, "FACTOR", "EXPOSURE", "ASSET", mn, mx, true, &factor_data_.factors,
                                     &factor_data_.assets);
            break;
        }
        case ChartType::LiquidityHeatmap: {
            minmax(liquidity_data_.z, mn, mx);
            auto sl = fmt_strikes(liquidity_data_.strikes), dl = fmt_dtes(liquidity_data_.expirations);
            surface_3d_->set_surface(liquidity_data_.z, "STRIKE", "BID-ASK bp", "DTE", mn, mx, false, &sl, &dl);
            break;
        }
        case ChartType::Drawdown: {
            minmax(drawdown_data_.z, mn, mx);
            std::vector<std::string> wl;
            for (int w : drawdown_data_.windows) {
                char b[8];
                std::snprintf(b, 8, "%dD", w);
                wl.push_back(b);
            }
            surface_3d_->set_surface(drawdown_data_.z, "WINDOW", "DRAWDOWN %", "ASSET", mn, mx, false, &wl,
                                     &drawdown_data_.assets);
            break;
        }
        case ChartType::BetaSurface: {
            minmax(beta_data_.z, mn, mx);
            std::vector<std::string> hl2;
            for (int h : beta_data_.horizons) {
                char b[8];
                std::snprintf(b, 8, "%dD", h);
                hl2.push_back(b);
            }
            surface_3d_->set_surface(beta_data_.z, "HORIZON", "BETA", "ASSET", mn, mx, true, &hl2, &beta_data_.assets);
            break;
        }
        case ChartType::ImpliedDividend: {
            minmax(impl_div_data_.z, mn, mx);
            auto sl = fmt_strikes(impl_div_data_.strikes), dl = fmt_dtes(impl_div_data_.expirations);
            surface_3d_->set_surface(impl_div_data_.z, "STRIKE", "DIVIDENDS $", "DTE", mn, mx, false, &sl, &dl);
            break;
        }
        case ChartType::InflationExpectations: {
            minmax(inflation_data_.z, mn, mx);
            std::vector<std::string> hl;
            for (int h : inflation_data_.horizons) {
                char b[8];
                std::snprintf(b, 8, "%dY", h);
                hl.push_back(b);
            }
            surface_3d_->set_surface(inflation_data_.z, "HORIZON", "BREAKEVEN %", "TIME", mn, mx, false, &hl, nullptr);
            break;
        }
        case ChartType::MonetaryPolicyPath: {
            minmax(monetary_data_.z, mn, mx);
            // Fetched futures data steps by contract month ("Oct 26"); the sample steps by meeting.
            const bool monthly = monetary_data_.step_labels.size() == monetary_data_.meetings_ahead.size() &&
                                 !monetary_data_.step_labels.empty();
            std::vector<std::string> ml;
            if (monthly) {
                ml = monetary_data_.step_labels;
            } else {
                for (int m : monetary_data_.meetings_ahead) {
                    char b[8];
                    std::snprintf(b, 8, "Mtg%d", m);
                    ml.push_back(b);
                }
            }
            surface_3d_->set_surface(monetary_data_.z, monthly ? "MONTH" : "MEETING", "RATE %",
                                     monthly ? "SERIES" : "CENTRAL BANK", mn, mx, false, &ml,
                                     &monetary_data_.central_banks);
            break;
        }
        default:
            surface_3d_->clear();
            break;
    }
    if (mode == ViewMode::Read)
        update_read_view();
}

void SurfaceAnalyticsScreen::update_read_view() {
    const int active = static_cast<int>(active_chart_);
    SurfaceOrigin from;
    from.real = real_data_charts_.contains(active);
    from.chain = option_chain_ && chain_charts_.contains(active);
    from.history = history_charts_.contains(active);
    const QJsonArray curve = active_chart_ == ChartType::YieldCurve ? yield_curve_rows(yield_data_) : QJsonArray();
    switch (reading_for(active_chart_, from, curve)) {
        case SurfaceReading::Sample: {
            const bool source = capability_for(active_chart_).tier != SurfaceTier::DEMO;
            read_view_->show_sample(
                is_option_chain_chart(active_chart_)
                    ? tr("Real data: the delayed option chain loads by itself; REFRESH tries again.")
                : !source ? tr("This surface has no live source: IMPORT CSV reads your own numbers.")
                : DatabentoService::instance().has_api_key()
                    ? tr("Real data: FETCH loads this surface from Databento.")
                    : tr("Real data: add a Databento API key in Settings > Credentials."));
            break;
        }
        case SurfaceReading::Curve:
            read_view_->show_curve(curve, true); // dated rows come from the futures only
            break;
        case SurfaceReading::Odds:
            read_view_->show_odds(*option_chain_);
            break;
        case SurfaceReading::Basket: {
            SurfaceBasketInput in;
            in.names = history_names_;
            in.returns = history_returns_;
            in.benchmark = static_cast<int>(history_names_.indexOf(QStringLiteral("SPY")));
            if (history_charts_.contains(static_cast<int>(ChartType::PCA)))
                in.components =
                    QVector<double>(pca_data_.variance_explained.begin(), pca_data_.variance_explained.end());
            read_view_->show_basket(in);
            break;
        }
        case SurfaceReading::Grid:
            read_view_->show_grid(surface_grid_input(
                surface_3d_->grid(), surface_3d_->x_label(), surface_3d_->y_label(), surface_3d_->z_label(),
                surface_3d_->diverging(), surface_3d_->col_labels(), surface_3d_->row_labels()));
            break;
    }
}

// ── Metrics routing — now hands the active surface's z grid to the control panel
// which computes summary stats locally (count/min/max/mean/median/std/skew/kurt).
void SurfaceAnalyticsScreen::update_metrics() {
    if (!control_panel_)
        return;
    if (const auto* z = active_z_grid())
        control_panel_->update_metrics(*z);
    else
        control_panel_->update_metrics({});
    // The panel's "Spot:" readout had no writer at all — it always showed a
    // dash. Fill it from the same resolver the fetch path uses.
    // Show only a REAL quote - the 100.0 placeholder is not a price, and this label
    // sits next to the FETCH button as the "spot" a fetch will use.
    const QString sym = current_symbol_or_default();
    control_panel_->set_spot(has_live_spot(sym) ? double(spot_for(sym)) : 0.0);
}

const std::vector<std::vector<float>>* SurfaceAnalyticsScreen::active_z_grid() const {
    switch (active_chart_) {
        case ChartType::Volatility:
            return &vol_data_.z;
        case ChartType::DeltaSurface:
            return &delta_data_.z;
        case ChartType::GammaSurface:
            return &gamma_data_.z;
        case ChartType::VegaSurface:
            return &vega_data_.z;
        case ChartType::ThetaSurface:
            return &theta_data_.z;
        case ChartType::SkewSurface:
            return &skew_data_.z;
        case ChartType::LocalVolSurface:
            return &local_vol_data_.z;
        case ChartType::YieldCurve:
            return &yield_data_.z;
        case ChartType::SwaptionVol:
            return &swaption_data_.z;
        case ChartType::CapFloorVol:
            return &capfloor_data_.z;
        case ChartType::BondSpread:
            return &bond_spread_data_.z;
        case ChartType::OISBasis:
            return &ois_data_.z;
        case ChartType::RealYield:
            return &real_yield_data_.z;
        case ChartType::ForwardRate:
            return &fwd_rate_data_.z;
        case ChartType::FXVol:
            return &fx_vol_data_.z;
        case ChartType::FXForwardPoints:
            return &fx_fwd_data_.z;
        case ChartType::CrossCurrencyBasis:
            return &xccy_data_.z;
        case ChartType::CDSSpread:
            return &cds_data_.z;
        case ChartType::CreditTransition:
            return &credit_trans_data_.z;
        case ChartType::RecoveryRate:
            return &recovery_data_.z;
        case ChartType::CommodityForward:
            return &cmdty_fwd_data_.z;
        case ChartType::CommodityVol:
            return &cmdty_vol_data_.z;
        case ChartType::CrackSpread:
            return &crack_data_.z;
        case ChartType::ContangoBackwardation:
            return &contango_data_.z;
        case ChartType::Correlation:
            return &corr_data_.z;
        case ChartType::PCA:
            return &pca_data_.z;
        case ChartType::VaR:
            return &var_data_.z;
        case ChartType::StressTestPnL:
            return &stress_data_.z;
        case ChartType::FactorExposure:
            return &factor_data_.z;
        case ChartType::LiquidityHeatmap:
            return &liquidity_data_.z;
        case ChartType::Drawdown:
            return &drawdown_data_.z;
        case ChartType::BetaSurface:
            return &beta_data_.z;
        case ChartType::ImpliedDividend:
            return &impl_div_data_.z;
        case ChartType::InflationExpectations:
            return &inflation_data_.z;
        case ChartType::MonetaryPolicyPath:
            return &monetary_data_.z;
    }
    return nullptr;
}

void SurfaceAnalyticsScreen::update_inspector_lineage() {
    if (!data_inspector_)
        return;
    if (option_chain_ && chain_charts_.contains(static_cast<int>(active_chart_))) {
        // An option chain on screen: its own source, symbol and quote time.
        qint64 cells = 0;
        if (const auto* z = active_z_grid())
            for (const auto& row : *z)
                cells += (qint64)row.size();
        const QDateTime at =
            option_chain_->quote_time.isValid() ? option_chain_->quote_time : option_chain_->fetched_at;
        data_inspector_->set_lineage(
            option_chain_->source_label.isEmpty() ? tr("Delayed public quotes") : option_chain_->source_label,
            tr("listed option chain"), tr("underlying"), option_chain_->symbol,
            tr("quotes as of %1").arg(at.toLocalTime().toString("yyyy-MM-dd HH:mm")), cells, 0.0);
        return;
    }
    const auto& cap = capability_for(active_chart_);
    QString date_range;
    if (control_panel_) {
        const auto& s = control_panel_->state();
        if (s.start_date.isValid() && s.end_date.isValid())
            date_range =
                QString("%1 → %2").arg(s.start_date.toString("yyyy-MM-dd")).arg(s.end_date.toString("yyyy-MM-dd"));
    }
    QString sym = current_symbol_or_default();
    if (cap.tier == SurfaceTier::EQUITIES && control_panel_)
        sym = control_panel_->state().basket.join(",");
    qint64 count = 0;
    if (const auto* z = active_z_grid())
        for (const auto& row : *z)
            count += (qint64)row.size();
    data_inspector_->set_lineage(QString::fromUtf8(cap.dataset), QString::fromUtf8(cap.schema),
                                 QString::fromUtf8(cap.symbology), sym, date_range, count, 0.0);

    // Fire-and-forget cost lookup. Skip for DEMO (no dataset) and for
    // capabilities whose schema is a composite ("definition+cbbo-1m") since
    // metadata.get_cost takes a single schema. Use the first listed.
    if (cap.tier == SurfaceTier::DEMO || !control_panel_)
        return;
    // The rates/FX curves query a fixed set of continuous futures symbols, not the panel's symbol,
    // so a cost quote built from the panel state would price the wrong request.
    if (QString::fromUtf8(cap.symbology) == QLatin1String("continuous"))
        return;
    auto& svc = DatabentoService::instance();
    if (!svc.has_api_key())
        return;
    const auto& s = control_panel_->state();
    if (!s.start_date.isValid() || !s.end_date.isValid())
        return;
    QString schema = QString::fromUtf8(cap.schema);
    int plus = schema.indexOf('+');
    if (plus >= 0)
        schema = schema.left(plus);
    DbCostQuery q;
    q.dataset = QString::fromUtf8(cap.dataset);
    q.schema = schema;
    q.start = s.start_date;
    q.end = s.end_date;
    q.stype_in = QString::fromUtf8(cap.symbology);
    if (cap.tier == SurfaceTier::EQUITIES)
        q.symbols = s.basket.isEmpty() ? QStringList{s.symbol} : s.basket;
    else if (QString::fromUtf8(cap.symbology) == "parent")
        q.symbols = QStringList{s.symbol + ".OPT"};
    else
        q.symbols = QStringList{s.symbol};

    QPointer<SurfaceAnalyticsScreen> self = this;
    QString ds = q.dataset;
    QString sch = QString::fromUtf8(cap.schema);
    QString symb = QString::fromUtf8(cap.symbology);
    QString sym_text = sym;
    QString dr = date_range;
    qint64 row_ct = count;
    svc.get_cost(q, [self, ds, sch, symb, sym_text, dr, row_ct](DbCostResult r) {
        if (!self || !self->data_inspector_)
            return;
        if (!r.success)
            return;
        self->data_inspector_->set_lineage(ds, sch, symb, sym_text, dr, row_ct > 0 ? row_ct : r.record_count,
                                           r.cost_usd);
    });
}

void SurfaceAnalyticsScreen::update_line_view() {
    if (!surface_line_)
        return;
    auto fmt_months_str = [](const std::vector<int>& v) {
        QStringList out;
        for (int i : v)
            out << QString("%1M").arg(i);
        return out;
    };

    switch (active_chart_) {
        case ChartType::YieldCurve: {
            // Show the latest column of the yield matrix as a single curve
            if (yield_data_.z.empty() || yield_data_.maturities.empty())
                break;
            std::vector<float> xs, ys;
            for (size_t i = 0; i < yield_data_.maturities.size(); ++i) {
                xs.push_back((float)yield_data_.maturities[i]);
                ys.push_back(yield_data_.z[0].size() > i ? yield_data_.z[0][i] : std::nanf(""));
            }
            // Fetched data: row 0 is the newest settlement date — name it.
            const QString title = yield_data_.time_labels.empty()
                                      ? QStringLiteral("YIELD CURVE")
                                      : QStringLiteral("YIELD CURVE  %1")
                                            .arg(QString::fromStdString(yield_data_.time_labels.front()));
            surface_line_->set_curve(title, xs, ys, fmt_months_str(yield_data_.maturities), "Maturity (months)",
                                     "Yield %");
            return;
        }
        case ChartType::ContangoBackwardation: {
            std::vector<SurfaceLineWidget::Series> series;
            for (size_t i = 0; i < contango_data_.commodities.size() && i < contango_data_.z.size(); ++i) {
                SurfaceLineWidget::Series s;
                s.name = QString::fromStdString(contango_data_.commodities[i]);
                for (size_t k = 0; k < contango_data_.contract_months.size(); ++k)
                    s.x_values.push_back((float)contango_data_.contract_months[k]);
                s.y_values.assign(contango_data_.z[i].begin(), contango_data_.z[i].end());
                s.slot = static_cast<int>(i); // categorical chart colour, resolved at paint time
                series.push_back(s);
            }
            surface_line_->set_series("CONTANGO / BACKWARDATION", series, "Contract month", "Roll %");
            return;
        }
        case ChartType::CommodityForward: {
            std::vector<SurfaceLineWidget::Series> series;
            for (size_t i = 0; i < cmdty_fwd_data_.commodities.size() && i < cmdty_fwd_data_.z.size(); ++i) {
                SurfaceLineWidget::Series s;
                s.name = QString::fromStdString(cmdty_fwd_data_.commodities[i]);
                for (size_t k = 0; k < cmdty_fwd_data_.contract_months.size(); ++k)
                    s.x_values.push_back((float)cmdty_fwd_data_.contract_months[k]);
                s.y_values.assign(cmdty_fwd_data_.z[i].begin(), cmdty_fwd_data_.z[i].end());
                s.slot = static_cast<int>(i); // categorical chart colour, resolved at paint time
                series.push_back(s);
            }
            surface_line_->set_series("FUTURES TERM STRUCTURE", series, "Contract month", "Price");
            return;
        }
        case ChartType::CrackSpread: {
            std::vector<SurfaceLineWidget::Series> series;
            for (size_t i = 0; i < crack_data_.spread_types.size() && i < crack_data_.z.size(); ++i) {
                SurfaceLineWidget::Series s;
                s.name = QString::fromStdString(crack_data_.spread_types[i]);
                for (size_t k = 0; k < crack_data_.contract_months.size(); ++k)
                    s.x_values.push_back((float)crack_data_.contract_months[k]);
                s.y_values.assign(crack_data_.z[i].begin(), crack_data_.z[i].end());
                s.slot = static_cast<int>(i); // categorical chart colour, resolved at paint time
                series.push_back(s);
            }
            surface_line_->set_series("CRACK / CRUSH SPREAD", series, "Contract month", "Spread $/bbl");
            return;
        }
        case ChartType::FXForwardPoints: {
            std::vector<SurfaceLineWidget::Series> series;
            for (size_t i = 0; i < fx_fwd_data_.pairs.size() && i < fx_fwd_data_.z.size(); ++i) {
                SurfaceLineWidget::Series s;
                s.name = QString::fromStdString(fx_fwd_data_.pairs[i]);
                for (size_t k = 0; k < fx_fwd_data_.tenors.size(); ++k)
                    s.x_values.push_back((float)fx_fwd_data_.tenors[k]);
                s.y_values.assign(fx_fwd_data_.z[i].begin(), fx_fwd_data_.z[i].end());
                s.slot = static_cast<int>(i); // categorical chart colour, resolved at paint time
                series.push_back(s);
            }
            surface_line_->set_series("FX FORWARD POINTS", series,
                                      fx_fwd_data_.tenor_labels.empty() ? "Tenor (months)"
                                                                        : "Deferred contract (C+n, expiry order)",
                                      "Fwd points");
            return;
        }
        case ChartType::InflationExpectations: {
            if (inflation_data_.z.empty() || inflation_data_.horizons.empty())
                break;
            std::vector<float> xs, ys;
            for (size_t i = 0; i < inflation_data_.horizons.size(); ++i) {
                xs.push_back((float)inflation_data_.horizons[i]);
                ys.push_back(inflation_data_.z[0].size() > i ? inflation_data_.z[0][i] : std::nanf(""));
            }
            QStringList xl;
            for (int h : inflation_data_.horizons)
                xl << QString("%1Y").arg(h);
            surface_line_->set_curve("INFLATION EXPECTATIONS", xs, ys, xl, "Horizon (years)", "Breakeven %",
                                     QColor());
            return;
        }
        case ChartType::MonetaryPolicyPath: {
            std::vector<SurfaceLineWidget::Series> series;
            for (size_t i = 0; i < monetary_data_.central_banks.size() && i < monetary_data_.z.size(); ++i) {
                SurfaceLineWidget::Series s;
                s.name = QString::fromStdString(monetary_data_.central_banks[i]);
                for (size_t k = 0; k < monetary_data_.meetings_ahead.size(); ++k)
                    s.x_values.push_back((float)monetary_data_.meetings_ahead[k]);
                s.y_values.assign(monetary_data_.z[i].begin(), monetary_data_.z[i].end());
                s.slot = static_cast<int>(i); // categorical chart colour, resolved at paint time
                series.push_back(s);
            }
            surface_line_->set_series("RATE PATH", series,
                                      monetary_data_.step_labels.empty() ? "Meetings ahead"
                                                                         : "Contract months ahead (0 = current month)",
                                      "Rate %");
            return;
        }
        default:
            break;
    }
    // Fallback — clear if the current chart has no line representation.
    surface_line_->clear();
}

} // namespace fincept::surface
