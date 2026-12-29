#pragma once
// OptionChainTypes — F&O data model.
//
// Shared between OptionChainService (producer), FnoScreen (consumer), and
// the strategy builder. All structs are POD-ish (no signals/slots) and are
// registered with Qt's metatype system in DataHubMetaTypes.cpp so they can
// flow through DataHub topics.

#include "trading/TradingTypes.h"
#include "trading/instruments/InstrumentTypes.h"

#include <QDateTime>
#include <QMetaType>
#include <QString>
#include <QVector>

#include <cmath>

namespace fincept::services::options {

// ── Underlying classification ──────────────────────────────────────────────

enum class UnderlyingKind { Index, Stock, Currency, Commodity, Unknown };

inline const char* underlying_kind_str(UnderlyingKind k) {
    switch (k) {
        case UnderlyingKind::Index:
            return "INDEX";
        case UnderlyingKind::Stock:
            return "STOCK";
        case UnderlyingKind::Currency:
            return "CURRENCY";
        case UnderlyingKind::Commodity:
            return "COMMODITY";
        default:
            return "UNKNOWN";
    }
}

// Strike label shared by every F&O view. Whole strikes >= 100 print without decimals
// ("24000"); strikes below 100 keep two ("45.00"); and a FRACTIONAL strike keeps two
// as well. Stock options trade on 2.5 / 0.5 steps, and the old `'f', strike < 100 ? 2 : 0`
// printed 1272.5 as "1273" — the wrong strike on the chain, in the Builder and on the
// OI charts.
inline QString format_strike(double strike) {
    const bool whole = std::abs(strike - std::round(strike)) < 1e-9;
    return QString::number(strike, 'f', (whole && strike >= 100) ? 0 : 2);
}

// ── Greeks ────────────────────────────────────────────────────────────────
//
// Computed in-process from the leg's own price (chain_math::price: implied volatility,
// then BSM Greeks), for every source alike. All values are per-share (not per-lot); the
// strategy analytics layer multiplies by lot_size × lots when aggregating.

struct OptionGreeks {
    double delta = 0; // dV/dS                       — [-1, 1]
    double gamma = 0; // d²V/dS²                     — typically [0, 0.01]
    double theta = 0; // dV/dt (per day, NOT per yr) — typically negative for longs
    double vega = 0;  // dV/dσ (per 1.00 σ — divide by 100 for per-1%-vol)
    double rho = 0;   // dV/dr (per 1.00 r — divide by 100 for per-1%-rate)
    bool valid = false;
};

// ── Single chain row (one strike, both CE and PE) ─────────────────────────

struct OptionChainRow {
    double strike = 0;
    int lot_size = 0;
    bool is_atm = false; // |strike - spot| minimum across chain

    // Per-leg instrument identity (resolved from InstrumentRepository)
    qint64 ce_token = 0;
    qint64 pe_token = 0;
    QString ce_symbol; // normalised, e.g. "NIFTY24MAY24200CE"
    QString pe_symbol;

    // Live snapshots from broker quotes / WS ticks
    fincept::trading::BrokerQuote ce_quote;
    fincept::trading::BrokerQuote pe_quote;

    // Computed locally
    double ce_iv = 0; // implied vol, decimal (0.142 = 14.2%)
    double pe_iv = 0;
    OptionGreeks ce_greeks;
    OptionGreeks pe_greeks;
};

// ── Full chain snapshot for one (underlying, expiry) ───────────────────────

struct OptionChain {
    QString broker_id;
    QString underlying; // "NIFTY", "BANKNIFTY", "RELIANCE", …
    QString expiry;     // "DD-MMM-YY" matching Instrument.expiry
    QString exchange;   // segment that lists the contracts: "NFO", "BFO"; empty for US listed options
    UnderlyingKind kind = UnderlyingKind::Unknown;

    double spot = 0;            // underlying LTP
    double spot_change = 0;     // underlying day change (absolute, ₹)
    double spot_change_pct = 0; // underlying day change (%)
    double atm_strike = 0;      // strike closest to spot
    double pcr = 0;             // sum(PE oi) / sum(CE oi)
    double max_pain = 0;        // strike minimising total writer pain
    double total_ce_oi = 0;
    double total_pe_oi = 0;

    QVector<OptionChainRow> rows; // sorted by strike asc
    qint64 timestamp_ms = 0;      // when the quotes are from (not when they were published)

    // What IV and Greeks were computed with (decimal, per year). Whoever values the contracts at these
    // volatilities needs the same, or gets other prices. No rate: 0, not priced.
    double rate = 0;
    double carry = 0; // dividend yield

    // Whether any leg's open-interest change is known: reported by the broker, or measured
    // from the previous session's close stored in this terminal. False: 0 means "not known".
    bool oi_change_known = false;
    QString note;         // what is missing from this snapshot, for the user ("" = nothing)
    QString source_label; // of a free delayed chain: whose quotes these are ("Yahoo Finance (delayed)")
};

// ── Volatility by expiry ───────────────────────────────────────────────────

/// The at-the-money volatility of an underlying's expiries, nearest first (`option:term:*`).
struct VolatilityTerm {
    struct Point {
        QDate expiry;
        double days = 0;   // left until trading in it ends
        double strike = 0; // the one nearest to the spot
        double atm_iv = 0; // decimal: the mean of its call and its put
    };
    double spot = 0;
    qint64 timestamp_ms = 0; // when the quotes are from
    QVector<Point> points;
};

// ── Strategy builder data model ────────────────────────────────────────────

struct StrategyLeg {
    qint64 instrument_token = 0;
    QString symbol; // normalised
    fincept::trading::InstrumentType type = fincept::trading::InstrumentType::UNKNOWN;
    double strike = 0;
    QString expiry;
    int lot_size = 0;
    int lots = 0;           // signed: + buy, - sell
    double entry_price = 0; // user-edited or live LTP
    double iv_at_entry = 0;
    bool is_active = true; // toggle off without deletion
};

struct Strategy {
    QString name; // "Custom" or template name
    QString underlying;
    QString expiry; // primary expiry (legs may differ — calendars)
    QVector<StrategyLeg> legs;
    QDateTime created;
    QDateTime modified;
    QString notes;
};

// One point on the payoff curve at a given underlying spot price.
struct PayoffPoint {
    double spot = 0;
    double pnl_target = 0; // P/L on chosen target date (pre-expiry, BSM)
    double pnl_expiry = 0; // P/L at expiry (intrinsic only, piecewise linear)
};

// One row from `oi_snapshots` — minute-aligned per-token OI/LTP/Vol/IV
// snapshot. Owned by OISnapshotter; consumed by OI Analytics charts via
// `oi:history:<broker>:<token>:<window>`.
struct OISample {
    qint64 ts_minute = 0; // unix epoch SECONDS, floored to its minute
    qint64 oi = 0;
    double ltp = 0;
    qint64 vol = 0;
    double iv = 0; // decimal (0.142 = 14.2%); 0 when not yet computed
};

// Aggregated analytics for a Strategy at the current market state. NaN = cannot be computed.
struct StrategyAnalytics {
    OptionGreeks combined;         // sum of leg greeks × signed lots × lot_size
    double max_profit = 0;         // bounded value (use std::numeric_limits<double>::infinity for unlimited)
    double max_loss = 0;           // negative or zero
    QVector<double> breakevens;    // sorted asc
    double pop = 0;                // probability of profit (BSM-derived)
    double premium_paid = 0;       // net debit (positive = paid, negative = received)
    double margin_required = 0;    // from IBroker::get_basket_margins
    bool margin_estimated = false; // true when margin came from heuristic, not broker
};

} // namespace fincept::services::options

// ── Qt metatype registrations (for DataHub QVariant fan-out) ──────────────
Q_DECLARE_METATYPE(fincept::services::options::OptionGreeks)
Q_DECLARE_METATYPE(fincept::services::options::OptionChainRow)
Q_DECLARE_METATYPE(fincept::services::options::OptionChain)
Q_DECLARE_METATYPE(fincept::services::options::VolatilityTerm)
Q_DECLARE_METATYPE(fincept::services::options::StrategyLeg)
Q_DECLARE_METATYPE(fincept::services::options::Strategy)
Q_DECLARE_METATYPE(fincept::services::options::PayoffPoint)
Q_DECLARE_METATYPE(fincept::services::options::StrategyAnalytics)
Q_DECLARE_METATYPE(fincept::services::options::OISample)
Q_DECLARE_METATYPE(QVector<fincept::services::options::OptionChainRow>)
Q_DECLARE_METATYPE(QVector<fincept::services::options::PayoffPoint>)
Q_DECLARE_METATYPE(QVector<fincept::services::options::StrategyLeg>)
Q_DECLARE_METATYPE(QVector<fincept::services::options::OISample>)
