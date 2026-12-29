#pragma once
// DerivMarketData — the Derivatives tab's free market data as plain values, the
// parsers of scripts/derivatives/deriv_market.py replies, and the chain analysis
// (time to expiry, implied forward, local IV and Greeks from the mid price, smile
// statistics, SVI fits, arbitrage flags, open-interest figures, surface grid).
//
// Qt Core only, no widgets, no network: parse_* and analyse_chain are pure
// functions meant to run on a worker thread (a 30,000-contract SPX chain takes tens
// of milliseconds). FreeOptionChainService / CurveDataService call them; the unit
// tests feed them the recorded fixtures in tests/data/derivatives/.
//
// Method notes (shown in the UI):
//   * time to expiry: from the feed's quote time to 16:00 New York time on the
//     expiry date, ACT/365;
//   * forward: implied from put-call parity (median of the five strikes nearest
//     spot with both a call and a put quoted), else spot grown at the risk-free rate;
//   * implied volatility and Greeks: Black-Scholes-Merton on that forward from the
//     bid/ask mid, computed locally for every quoted contract (European
//     approximation of American contracts; the smile uses out-of-the-money options,
//     where early exercise is worth next to nothing);
//   * smile: out-of-the-money quotes (puts below the forward, calls above) with a
//     mid of at least 0.05 and a bid/ask spread no wider than the mid.
//
// A chain of another exchange (exchange_options.py: FreeChain::country set) differs in this:
//   * the contracts end when trading ends there (exchange::set_clock);
//   * settlement prices, where the exchange publishes them, are the prices: one moment for
//     every strike, traded or not. Without them bid/ask mids, else the trades of that day;
//   * American contracts are priced with Barone-Adesi-Whaley;
//   * the interest rate is the one put-call parity implies: the Treasury curve says nothing
//     about lira or yuan. No parity, no discounting.

#include "services/options/RatesMath.h"
#include "services/options/VolSurface.h"

#include <QByteArray>
#include <QDate>
#include <QDateTime>
#include <QString>
#include <QStringList>
#include <QTimeZone>
#include <QVector>

#include <limits>
#include <vector>

namespace fincept::services::options::market {

constexpr double kNoValue = std::numeric_limits<double>::quiet_NaN();

/// What FreeOptionQuote::mid is.
enum class PriceBasis {
    Mid,        ///< between bid and ask
    Settlement, ///< the exchange's settlement price
    Last,       ///< the last trade of the session; contracts without one have no price
};

struct FreeOptionQuote {
    int expiry = 0; ///< index into FreeChain::expiries
    double strike = 0;
    bool is_call = true;
    double bid = kNoValue; ///< NaN = no bid
    double ask = kNoValue;
    double last = kNoValue;
    double settle = kNoValue; ///< settlement price, from exchanges that publish it
    qint64 volume = 0;
    qint64 open_interest = 0;
    double feed_iv = kNoValue; ///< the source's own IV (decimal), when it gives one
    // Computed by analyse_chain():
    double mid = kNoValue;   ///< the price it is valued at: FreeChain::basis
    double iv = kNoValue;    ///< local IV from the mid (decimal)
    double delta = kNoValue; ///< per share
    double gamma = kNoValue;
    double theta = kNoValue; ///< per calendar day
    double vega = kNoValue;  ///< per vol point
    bool quoted() const { return bid > 0 && ask > 0 && ask >= bid; }
};

struct FreeExpiry {
    QDate date;
    QDateTime last_trade; ///< UTC; invalid = 16:00 New York on `date`
    double years = 0; ///< time to expiry from the quote time
    int days = 0;     ///< calendar days from the quote date
    int begin = 0;    ///< quotes [begin, end) belong to this expiry (sorted by strike, put before call)
    int end = 0;
    double rate = 0;          ///< continuous risk-free rate used
    bool rate_from_parity = false;
    double forward = kNoValue;
    double carry_q = 0;       ///< implied dividend / borrow yield r − ln(F/S)/T
    bool forward_from_parity = false;
    double atm_strike = 0;
    vol::SmileStats smile;
    double straddle = kNoValue; ///< ATM straddle mid (the market's expected move)
    vol::SviFit svi;
    double k_lo = 0, k_hi = 0;  ///< log-moneyness range of the smile points
    vol::ArbitrageCheck butterfly;
    vol::ArbitrageCheck calendar; ///< against the previous expiry with a fit
    bool calendar_checked = false;
    double forward_vol = kNoValue; ///< ATM forward vol from the previous expiry (−1: calendar arbitrage)
    double call_oi = 0, put_oi = 0, call_volume = 0, put_volume = 0;
    double max_pain = kNoValue;
    int smile_points = 0;
};

struct FreeChain {
    QString status = QStringLiteral("ok"); ///< ok | no_options | feed_unavailable | bad_symbol | bad_request | parse_error
    QString message;
    QString symbol;
    QString source;       ///< cboe | yahoo
    QString source_label; ///< "Cboe delayed quotes"
    bool delayed = true;
    QDateTime fetched_at;  ///< UTC
    QDateTime quote_time;  ///< UTC; invalid when the feed gave none
    double spot = kNoValue, bid = kNoValue, ask = kNoValue, prev_close = kNoValue;
    double change = kNoValue, change_pct = kNoValue, iv30_pct = kNoValue;
    QString currency = QStringLiteral("USD");
    QString market_state;
    // Of an exchange outside the US and India only; empty or default for the US feeds:
    QString country;         ///< ISO-2 of the exchange
    QString delay;           ///< "end of day of 2026-12-24", "15 min"
    QTimeZone time_zone;     ///< invalid = New York
    QString style;           ///< "european" | "american"
    double multiplier = 100; ///< units per contract; 0 = the exchange's data does not say
    PriceBasis basis = PriceBasis::Mid;
    bool spot_from_options = false; ///< the source had no price of the underlying: `spot` is the nearest forward
    QVector<FreeExpiry> expiries;
    QVector<FreeOptionQuote> quotes;
    QStringList notes;
    QString fallback_reason;
    int partial_loaded = 0, partial_total = 0;
    bool analysed = false;
    bool rates_known = false; ///< analysed with a Treasury curve or the rates parity implies, not with an assumed one
    // Surface grid (analyse_chain): rows = moneyness K/F, columns = expiries; NaN = no data.
    QVector<double> surface_moneyness;
    QVector<QVector<double>> surface_iv;

    bool ok() const { return status == QLatin1String("ok"); }
    bool foreign() const { return !country.isEmpty(); }
    /// Exercised at expiry only: as the exchange says, else the US index options that are (OEX is not).
    bool european() const {
        if (!style.isEmpty())
            return style == QLatin1String("european");
        static const QStringList kIndices = {QStringLiteral("SPX"), QStringLiteral("XSP"), QStringLiteral("NDX"),
                                             QStringLiteral("XND"), QStringLiteral("RUT"), QStringLiteral("MRUT"),
                                             QStringLiteral("VIX"), QStringLiteral("DJX"), QStringLiteral("XEO")};
        return !foreign() && kIndices.contains(symbol.startsWith(QLatin1Char('^')) ? symbol.mid(1) : symbol);
    }
    /// For money figures: 1 (per unit) when the size is not known.
    double contract_size() const { return multiplier > 0 ? multiplier : 1.0; }
    /// The quotes of expiry `e`.
    int count(int e) const { return (e >= 0 && e < expiries.size()) ? expiries[e].end - expiries[e].begin : 0; }
};

/// Parse a `deriv_market.py chain` or `exchange_options.py chain` reply. Never throws; a reply with "ok": false keeps
/// its status / message, malformed JSON gives status "parse_error".
FreeChain parse_free_chain(const QByteArray& json);

/// Everything derived from the quotes (see the method notes above). `rates` may be
/// empty: a flat `fallback_rate` (continuous decimal) is used then.
void analyse_chain(FreeChain& chain, const rates::ZeroCurve& rates, double fallback_rate);

/// Moneyness rows of the surface grid: 0.80 … 1.20 in steps of 0.025.
QVector<double> surface_rows();

/// Smile of one expiry (out-of-the-money quotes that pass the filters), by k.
QVector<vol::SmileQuote> smile_quotes(const FreeChain& chain, int expiry);

/// A smile that SVI misses by more than this (root mean square, 0.01 = 1 vol point) is read from the quotes instead:
/// a liquid chain fits within a fifth of a point.
constexpr double kMaxFitErrorVol = 0.01;

/// Implied volatility (decimal) of one expiry as a curve over k = ln(K/F): SVI where it fits well, else linear
/// between the market's quotes. NaN outside the quoted strikes.
class SmileCurve {
  public:
    SmileCurve(const FreeChain& chain, int expiry);
    double at(double k) const;
    /// The same, with the last quote's volatility for a strike beyond it.
    double nearest(double k) const;
    /// Where the delta of the call on the forward, N(d1), is `delta`: 0.75 for the 25-delta put. NaN when no
    /// quote reaches that far.
    double at_call_delta(double delta) const;

  private:
    vol::SviParams svi_;
    bool fitted_ = false;
    double years_ = 0;
    double lo_ = 0, hi_ = -1; // nothing quoted: an empty range
    std::vector<double> ks_, ivs_;
};

/// Mid and IV of a contract (false when not listed / not quoted).
bool find_quote(const FreeChain& chain, int expiry, double strike, bool is_call, double* mid, double* iv);

/// Strikes listed for an expiry, ascending, unique.
QVector<double> strikes(const FreeChain& chain, int expiry);

struct TreasuryCurve {
    QString status = QStringLiteral("ok");
    QString message;
    QDate date;
    QDate prev_date;
    QString source_label;
    QDateTime fetched_at;
    QVector<double> tenors;    ///< years
    QStringList labels;        ///< "1 Mo", "10 Yr" ...
    QVector<double> yields;    ///< percent (par, bond-equivalent)
    QVector<double> prev_yields; ///< NaN when absent
    bool ok() const { return status == QLatin1String("ok") && tenors.size() >= 2; }
};

TreasuryCurve parse_treasury_curve(const QByteArray& json);
/// Bootstrapped zero curve of a Treasury par curve.
rates::ZeroCurve zero_curve(const TreasuryCurve& c);

struct FuturesContract {
    QString symbol;
    QDate month; ///< first day of the contract month
    double last = kNoValue;
    double prev = kNoValue;
    qint64 volume = 0;
    QDate date;      ///< of `last`: a month without a trade today still shows an earlier session
    QDate prev_date; ///< of `prev`
    // From exchange_options.py only:
    bool settled = false;     ///< `last` is the settlement price
    double traded = kNoValue; ///< the last trade of that day
    double change = kNoValue; ///< as the exchange gives it
    qint64 open_interest = 0;
    QDate expiry;
};

struct FuturesCurve {
    QString status = QStringLiteral("ok");
    QString message;
    QString root, name, unit, source_label;
    QString currency, delay; ///< from exchange_options.py only, like `multiplier`
    double multiplier = 0;   ///< 0 = not known
    QDateTime fetched_at;
    double continuous = kNoValue; ///< front continuous contract (ROOT=F)
    QVector<FuturesContract> contracts;
    QStringList missing;
    bool ok() const { return status == QLatin1String("ok") && !contracts.isEmpty(); }
    bool foreign() const { return !delay.isEmpty(); }
};

FuturesCurve parse_futures_curve(const QByteArray& json);

/// Prices of two contract months from one session: the last ones, or, when one month has not traded since,
/// its last price and the other's close of that day. A spread across two days is mostly the market's move
/// in between. False without a common session.
bool same_session_prices(const FuturesContract& a, const FuturesContract& b, double* price_a, double* price_b);

} // namespace fincept::services::options::market
