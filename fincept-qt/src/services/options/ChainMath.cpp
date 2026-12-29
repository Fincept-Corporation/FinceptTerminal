#include "services/options/ChainMath.h"

#include "services/options/OptionExpiry.h"
#include "services/options/OptionPricing.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace fincept::services::options::chain_math {

using fincept::trading::BrokerQuote;

namespace {

constexpr double kChainMinYears = 1.0 / (365.0 * 24.0 * 60.0); // the last minute: a shorter time is noise
constexpr double kChainMaxIv = 5.0;                            // 500 %: past this a solve is noise, not a volatility

} // namespace

double atm_strike(const QVector<OptionChainRow>& rows, double spot) {
    if (rows.isEmpty() || !(spot > 0))
        return 0;
    double best_strike = rows.first().strike;
    double best_diff = std::abs(best_strike - spot);
    for (const auto& r : rows) {
        const double d = std::abs(r.strike - spot);
        if (d < best_diff) {
            best_diff = d;
            best_strike = r.strike;
        }
    }
    return best_strike;
}

double put_call_ratio(const QVector<OptionChainRow>& rows, double& total_ce_oi, double& total_pe_oi) {
    total_ce_oi = 0;
    total_pe_oi = 0;
    for (const auto& r : rows) {
        total_ce_oi += double(r.ce_quote.oi);
        total_pe_oi += double(r.pe_quote.oi);
    }
    return total_ce_oi > 0 ? total_pe_oi / total_ce_oi : 0;
}

double max_pain(const QVector<OptionChainRow>& rows) {
    // For each candidate strike S, what expiring there would pay the holders:
    //   calls below S: (S - K) × OI, puts above S: (K - S) × OI.
    // Without any open interest (pre-open, or a provider that omits it) every candidate
    // pays 0 and the "minimum" would simply be the lowest strike: there is no answer.
    const bool any_oi =
        std::any_of(rows.cbegin(), rows.cend(), [](const auto& r) { return r.ce_quote.oi > 0 || r.pe_quote.oi > 0; });
    if (!any_oi)
        return 0;
    double best_strike = rows.first().strike;
    double best_pain = std::numeric_limits<double>::infinity();
    for (const auto& candidate : rows) {
        const double S = candidate.strike;
        double pain = 0;
        for (const auto& r : rows) {
            if (r.strike < S)
                pain += (S - r.strike) * double(r.ce_quote.oi);
            else if (r.strike > S)
                pain += (r.strike - S) * double(r.pe_quote.oi);
        }
        if (pain < best_pain) {
            best_pain = pain;
            best_strike = S;
        }
    }
    return best_strike;
}

double leg_price(const BrokerQuote& q) {
    if (q.bid > 0 && q.ask > 0)
        return 0.5 * (q.bid + q.ask);
    return q.ltp > 0 ? q.ltp : 0;
}

LegValue value_leg(double spot, double strike, double years, double rate, double dividend_yield, bool is_call,
                   double price) {
    LegValue out;
    if (!(years > 0) || !(price > 0) || !(spot > 0) || !(strike > 0))
        return out;
    const double t = std::max(years, kChainMinYears);
    const pricing::ImpliedVol iv = pricing::bsm_implied_vol(price, spot, strike, t, rate, dividend_yield, is_call);
    // An IV of exactly 0 (a price without time value) has degenerate Greeks (gamma = 0/0).
    if (iv.status != pricing::IvStatus::Ok || !(iv.sigma > 0) || iv.sigma > kChainMaxIv)
        return out;
    const pricing::BsmGreeks g = pricing::bsm_greeks(is_call, spot, strike, t, rate, iv.sigma, dividend_yield);
    out.iv = iv.sigma;
    out.greeks = {g.delta, g.gamma, g.theta, g.vega, g.rho, true};
    return out;
}

void price(OptionChain& chain, double years, double rate, double dividend_yield) {
    chain.rate = rate;
    chain.carry = dividend_yield;
    chain.atm_strike = atm_strike(chain.rows, chain.spot);
    chain.pcr = put_call_ratio(chain.rows, chain.total_ce_oi, chain.total_pe_oi);
    chain.max_pain = max_pain(chain.rows);
    for (auto& row : chain.rows) {
        row.is_atm = chain.atm_strike > 0 && std::abs(row.strike - chain.atm_strike) < 1e-6;
        const LegValue ce =
            value_leg(chain.spot, row.strike, years, rate, dividend_yield, true, leg_price(row.ce_quote));
        const LegValue pe =
            value_leg(chain.spot, row.strike, years, rate, dividend_yield, false, leg_price(row.pe_quote));
        row.ce_iv = ce.iv;
        row.ce_greeks = ce.greeks;
        row.pe_iv = pe.iv;
        row.pe_greeks = pe.greeks;
    }
}

double atm_iv(const OptionChain& chain) {
    for (const auto& row : chain.rows) {
        if (!row.is_atm)
            continue;
        if (row.ce_iv > 0 && row.pe_iv > 0)
            return 0.5 * (row.ce_iv + row.pe_iv);
        return row.ce_iv > 0 ? row.ce_iv : row.pe_iv;
    }
    return 0;
}

int quoted_legs(const OptionChain& chain) {
    const auto quoted = [](const BrokerQuote& q) { return q.ltp > 0 || q.bid > 0 || q.ask > 0 || q.oi > 0; };
    int n = 0;
    for (const auto& row : chain.rows)
        n += int(quoted(row.ce_quote)) + int(quoted(row.pe_quote));
    return n;
}

bool symbol_names(const QString& symbol, const QString& underlying) {
    QString s = symbol.trimmed();
    s = s.mid(s.indexOf(QLatin1Char(':')) + 1); // past an exchange prefix
    QString name = underlying.trimmed();
    if (name.startsWith(QLatin1Char('^'))) // an index as Yahoo writes it
        name = name.mid(1);
    return !name.isEmpty() && s.size() > name.size() && s.startsWith(name, Qt::CaseInsensitive) &&
           !s.at(name.size()).isLetter();
}

const OptionChainRow* leg_row(const OptionChain& chain, const StrategyLeg& leg) {
    using fincept::trading::InstrumentType;
    const bool call = leg.type == InstrumentType::CE;
    if ((!call && leg.type != InstrumentType::PE) || leg.symbol.isEmpty())
        return nullptr;
    for (const auto& row : chain.rows) {
        if ((call ? row.ce_symbol : row.pe_symbol) == leg.symbol)
            return &row;
    }
    // Another spelling of the same contract: a strategy saved with another broker.
    if (!same_expiry(leg.expiry, chain.expiry) || !symbol_names(leg.symbol, chain.underlying))
        return nullptr;
    for (const auto& row : chain.rows) {
        if (std::abs(row.strike - leg.strike) < 1e-6)
            return (call ? row.ce_token : row.pe_token) != 0 ? &row : nullptr;
    }
    return nullptr;
}

BrokerQuote merge_tick(const BrokerQuote& held, const BrokerQuote& tick) {
    BrokerQuote q = held;
    const auto take = [](double& to, double from) {
        if (from > 0)
            to = from;
    };
    take(q.ltp, tick.ltp);
    take(q.open, tick.open);
    take(q.high, tick.high);
    take(q.low, tick.low);
    take(q.close, tick.close);
    take(q.volume, tick.volume);
    if (tick.bid > 0 || tick.ask > 0) {
        q.bid = tick.bid;
        q.ask = tick.ask;
        q.bid_size = tick.bid_size;
        q.ask_size = tick.ask_size;
    } else if (q.bid > 0 && q.ask > 0 && (q.ltp < q.bid || q.ltp > q.ask)) {
        // A trade outside the quotes held: they are older than it, and their middle would
        // keep valuing the leg at a price the market has left.
        q.bid = q.ask = q.bid_size = q.ask_size = 0;
    }
    if (tick.change != 0 || tick.change_pct != 0) {
        q.change = tick.change;
        q.change_pct = tick.change_pct;
    } else if (held.ltp > 0 && q.ltp > 0 && (held.change != 0 || held.change_pct != 0)) {
        const double previous_close = held.ltp - held.change;
        if (previous_close > 0) {
            q.change = q.ltp - previous_close;
            q.change_pct = 100.0 * q.change / previous_close;
        }
    }
    if (tick.oi > 0)
        q.oi = tick.oi;
    if (tick.timestamp > 0)
        q.timestamp = tick.timestamp;
    return q;
}

double oi_change_pct(qint64 oi, double base) {
    return oi > 0 && base > 0 ? 100.0 * (double(oi) - base) / base : 0;
}

QHash<qint64, double> oi_bases(const OptionChain& chain, const QHash<qint64, qint64>& stored) {
    QHash<qint64, double> bases;
    const auto add = [&](qint64 token, const BrokerQuote& q) {
        if (token == 0)
            return;
        if (q.oi_change_pct != 0 && q.oi_change_pct > -100.0 && q.oi > 0)
            bases.insert(token, double(q.oi) / (1.0 + q.oi_change_pct / 100.0));
        else if (const qint64 prev = stored.value(token, 0); prev > 0)
            bases.insert(token, double(prev));
    };
    for (const auto& row : chain.rows) {
        add(row.ce_token, row.ce_quote);
        add(row.pe_token, row.pe_quote);
    }
    return bases;
}

void apply_oi_bases(OptionChain& chain, const QHash<qint64, double>& bases) {
    for (auto& row : chain.rows) {
        row.ce_quote.oi_change_pct = oi_change_pct(row.ce_quote.oi, bases.value(row.ce_token, 0));
        row.pe_quote.oi_change_pct = oi_change_pct(row.pe_quote.oi, bases.value(row.pe_token, 0));
    }
}

bool on_tick(double price, double tick) {
    return !(tick > 0.0) || std::fabs(price / tick - std::round(price / tick)) < 1e-6;
}

} // namespace fincept::services::options::chain_math
