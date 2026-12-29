#pragma once
// Surface Analytics — capability matrix.
// Source of truth mapping every ChartType to: Databento support tier,
// dataset/schema/symbology lineage, and the set of input controls the surface needs.
//
// The control panel reads this to decide which sections to render. The data
// inspector reads it to display lineage. The screen reads it to dispatch the
// right DatabentoService method. No hardcoded knowledge anywhere else.

#include "SurfaceTypes.h"

#include <array>

namespace fincept::surface {

enum class SurfaceTier {
    LIVE,     // Direct Databento fetch
    COMPUTED, // Python-derived from a Databento input
    EQUITIES, // Equities OHLCV-driven
    DEMO,     // No Databento source — synthetic data
};

inline const char* tier_name(SurfaceTier t) {
    switch (t) {
        case SurfaceTier::LIVE:
            return "LIVE";
        case SurfaceTier::COMPUTED:
            return "COMPUTED";
        case SurfaceTier::EQUITIES:
            return "EQUITIES";
        case SurfaceTier::DEMO:
            return "DEMO";
    }
    return "UNKNOWN";
}

// View modes a surface can be rendered in. The capability declares which apply.
enum class ViewMode { Surface3D, Table, Line };

struct SurfaceCapability {
    ChartType type;
    SurfaceTier tier;
    const char* dataset;     // e.g. "OPRA.PILLAR" — empty for DEMO
    const char* schema;      // e.g. "cbbo-1m" — empty for DEMO
    const char* symbology;   // e.g. "parent" — what stype_in resolves to
    const char* description; // human-readable lineage line
    bool needs_underlying;
    bool needs_date_range;
    bool needs_strike_window;
    bool needs_expiry_filter;
    bool needs_correlation_basket;
    bool supports_3d;
    bool supports_table;
    bool supports_line;
};

// 35 entries — must remain in 1:1 correspondence with ChartType.
inline constexpr std::array<SurfaceCapability, 35> SURFACE_CAPABILITIES = {{
    // ── Equity Derivatives ─────────────────────────────────────────────────
    {ChartType::Volatility, SurfaceTier::COMPUTED, "OPRA.PILLAR", "definition+cbbo-1m", "parent",
     "Implied vol of the consolidated bid/ask mid at the session's close; forward from put-call parity", true, true,
     true, true, false, true, true, false},
    {ChartType::DeltaSurface, SurfaceTier::COMPUTED, "OPRA.PILLAR", "definition+cbbo-1m", "parent",
     "Black-Scholes call delta at the implied vol of the closing mid", true, true, true, true, false, true, true,
     false},
    {ChartType::GammaSurface, SurfaceTier::COMPUTED, "OPRA.PILLAR", "definition+cbbo-1m", "parent",
     "Black-Scholes gamma at the implied vol of the closing mid", true, true, true, true, false, true, true, false},
    {ChartType::VegaSurface, SurfaceTier::COMPUTED, "OPRA.PILLAR", "definition+cbbo-1m", "parent",
     "Black-Scholes vega at the implied vol of the closing mid", true, true, true, true, false, true, true, false},
    {ChartType::ThetaSurface, SurfaceTier::COMPUTED, "OPRA.PILLAR", "definition+cbbo-1m", "parent",
     "Black-Scholes theta at the implied vol of the closing mid", true, true, true, true, false, true, true, false},
    {ChartType::SkewSurface, SurfaceTier::COMPUTED, "OPRA.PILLAR", "definition+cbbo-1m", "parent",
     "Implied vol by call delta and expiry", true, true, true, true, false, true, true, false},
    {ChartType::LocalVolSurface, SurfaceTier::COMPUTED, "OPRA.PILLAR", "definition+cbbo-1m", "parent",
     "Dupire local vol from an SVI smile fitted to each expiry; empty where the quotes admit arbitrage", true, true,
     true, true, false, true, true, false},
    // ── Fixed Income ────────────────────────────────────────────────────────
    // YieldCurve / ForwardRate / FXForwardPoints / MonetaryPolicyPath are derived in
    // DatabentoService from CME continuous-futures daily settlements (fetched only on FETCH with a
    // Databento key; until then they show the DEMO sample like every other unfetched surface).
    {ChartType::YieldCurve, SurfaceTier::COMPUTED, "GLBX.MDP3", "ohlcv-1d", "continuous",
     "Approx. yields of CBOT Treasury futures (ZT/ZF/ZN/TN/ZB/UB): 6% notional bond at each settlement, "
     "CTD-like maturity - not a cash curve (typically within ~5-20 bp)",
     false, false, false, false, false, true, true, true},
    {ChartType::SwaptionVol, SurfaceTier::DEMO, "", "", "", "No Databento source — synthetic data", false, false, false,
     false, false, true, true, false},
    {ChartType::CapFloorVol, SurfaceTier::DEMO, "", "", "", "No Databento source — synthetic data", false, false, false,
     false, false, true, true, false},
    {ChartType::BondSpread, SurfaceTier::DEMO, "", "", "", "No Databento source — synthetic data", false, false, false,
     false, false, true, true, false},
    {ChartType::OISBasis, SurfaceTier::DEMO, "", "", "", "No Databento source — synthetic data", false, false, false,
     false, false, true, true, false},
    {ChartType::RealYield, SurfaceTier::DEMO, "", "", "", "No Databento source — synthetic data", false, false, false,
     false, false, true, true, false},
    {ChartType::ForwardRate, SurfaceTier::COMPUTED, "GLBX.MDP3", "ohlcv-1d", "continuous",
     "Average fed funds rate implied by CME 30-day fed funds futures (ZQ, 100 - price) over each forward "
     "window",
     false, false, false, false, false, true, true, false},
    // ── FX ──────────────────────────────────────────────────────────────────
    {ChartType::FXVol, SurfaceTier::DEMO, "", "", "", "No Databento source — synthetic data", false, false, false,
     false, false, true, true, false},
    {ChartType::FXForwardPoints, SurfaceTier::COMPUTED, "GLBX.MDP3", "ohlcv-1d", "continuous",
     "CME FX futures (6E/6B/6J/6A/6C/6S): deferred minus front contract settlement, in quote points "
     "(contracts counted in expiry order, not months)",
     false, false, false, false, false, true, true, true},
    {ChartType::CrossCurrencyBasis, SurfaceTier::DEMO, "", "", "", "No Databento source — synthetic data", false, false,
     false, false, false, true, true, false},
    // ── Credit (DEMO) ───────────────────────────────────────────────────────
    {ChartType::CDSSpread, SurfaceTier::DEMO, "", "", "", "No Databento source — synthetic data", false, false, false,
     false, false, true, true, false},
    {ChartType::CreditTransition, SurfaceTier::DEMO, "", "", "", "No Databento source — synthetic data", false, false,
     false, false, false, true, true, false},
    {ChartType::RecoveryRate, SurfaceTier::DEMO, "", "", "", "No Databento source — synthetic data", false, false,
     false, false, false, true, true, false},
    // ── Commodities ─────────────────────────────────────────────────────────
    {ChartType::CommodityForward, SurfaceTier::LIVE, "GLBX.MDP3", "ohlcv-1d", "parent",
     "CME futures: last trade of each contract on one day (not the settlement price)", true, true, false, false, false,
     true, true, true},
    {ChartType::CommodityVol, SurfaceTier::COMPUTED, "GLBX.MDP3", "ohlcv-1d", "parent",
     "Realised vol of each futures contract over the last 5 to 30 trading days (not an implied vol)", true, true, false,
     false, false, true, true, false},
    {ChartType::CrackSpread, SurfaceTier::COMPUTED, "GLBX.MDP3", "definition+ohlcv-1d", "parent",
     "Refining margins from CL, RB and HO futures of the same delivery month: 1:1 and 3-2-1", true, true, false, false,
     false, true, true, true},
    {ChartType::ContangoBackwardation, SurfaceTier::LIVE, "GLBX.MDP3", "ohlcv-1d", "parent",
     "Each contract against the front month, last trades of one day", true, true, false, false, false, true, true,
     true},
    // ── Risk & Portfolio ────────────────────────────────────────────────────
    {ChartType::Correlation, SurfaceTier::EQUITIES, "EQUS.MINI", "ohlcv-1d", "raw_symbol",
     "Pairwise correlation from equities daily returns", false, true, false, false, true, true, true, false},
    {ChartType::PCA, SurfaceTier::EQUITIES, "EQUS.MINI", "ohlcv-1d", "raw_symbol",
     "Principal components of basket returns", false, true, false, false, true, true, true, false},
    {ChartType::VaR, SurfaceTier::EQUITIES, "EQUS.MINI", "ohlcv-1d", "raw_symbol",
     "Value-at-Risk by confidence and horizon", false, true, false, false, true, true, true, false},
    {ChartType::StressTestPnL, SurfaceTier::EQUITIES, "EQUS.MINI", "ohlcv-1d", "raw_symbol",
     "Worst moves of each symbol within the date range: historical, not a shock scenario", false, true, false, false,
     true, true, true, false},
    {ChartType::FactorExposure, SurfaceTier::EQUITIES, "EQUS.MINI", "ohlcv-1d", "raw_symbol",
     "Factor loadings via OLS on basket returns", false, true, false, false, true, true, true, false},
    {ChartType::LiquidityHeatmap, SurfaceTier::COMPUTED, "OPRA.PILLAR", "definition+cbbo-1m", "parent",
     "Bid-ask spread in basis points of the mid by strike and expiry (smaller = more liquid)", true, true, true, true,
     false, true, true, false},
    {ChartType::Drawdown, SurfaceTier::EQUITIES, "EQUS.MINI", "ohlcv-1d", "raw_symbol",
     "Rolling drawdown across windows", false, true, false, false, true, true, true, false},
    {ChartType::BetaSurface, SurfaceTier::EQUITIES, "EQUS.MINI", "ohlcv-1d", "raw_symbol",
     "Rolling beta vs SPY across horizons", false, true, false, false, true, true, true, false},
    {ChartType::ImpliedDividend, SurfaceTier::COMPUTED, "OPRA.PILLAR", "definition+cbbo-1m", "parent",
     "Present value of the dividends to expiry by put-call parity, on the Treasury curve", true, true, true, true,
     false, true, true, false},
    // ── Macro ───────────────────────────────────────────────────────────────
    {ChartType::InflationExpectations, SurfaceTier::DEMO, "", "", "", "No Databento source — synthetic data", false,
     false, false, false, false, true, true, true},
    {ChartType::MonetaryPolicyPath, SurfaceTier::COMPUTED, "GLBX.MDP3", "ohlcv-1d", "continuous",
     "US policy-rate path by contract month implied by CME fed funds (ZQ) and 1M SOFR (SR1) futures - "
     "US only (no GLBX source for other central banks)",
     false, false, false, false, false, true, true, true},
}};

inline const SurfaceCapability& capability_for(ChartType t) {
    for (const auto& cap : SURFACE_CAPABILITIES) {
        if (cap.type == t)
            return cap;
    }
    // Cannot happen — every ChartType is in the table. Fall back to first entry.
    return SURFACE_CAPABILITIES[0];
}

/// The surfaces drawn from one listed option chain: the free delayed one, or Databento's.
inline bool is_option_chain_chart(ChartType t) {
    switch (t) {
        case ChartType::Volatility:
        case ChartType::DeltaSurface:
        case ChartType::GammaSurface:
        case ChartType::VegaSurface:
        case ChartType::ThetaSurface:
        case ChartType::SkewSurface:
        case ChartType::LocalVolSurface:
        case ChartType::LiquidityHeatmap:
        case ChartType::ImpliedDividend:
            return true;
        default:
            return false;
    }
}

inline bool is_live(ChartType t) {
    auto tier = capability_for(t).tier;
    return tier != SurfaceTier::DEMO;
}

} // namespace fincept::surface
