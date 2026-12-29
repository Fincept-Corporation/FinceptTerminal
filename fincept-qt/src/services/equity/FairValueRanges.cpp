#include "services/equity/FairValueRanges.h"

#include "services/analytics/SeriesStats.h"
#include "services/equity/EquityValuationModels.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <utility>

namespace fincept::services::equity {

namespace {

constexpr double kFvrAxisCap = 2.6; ///< times the larger of price and middle estimate
constexpr double kFvrFarApart = 1.5;

using FvrKind = FairValueRow::Kind;
using FvrReason = FairValueGap::Reason;

bool fvr_ok(double v) {
    return std::isfinite(v) && v > 0;
}

/// The multiples that can be used: a loss has none.
QVector<double> fvr_usable(const QVector<double>& v) {
    QVector<double> out;
    std::copy_if(v.cbegin(), v.cend(), std::back_inserter(out), fvr_ok);
    std::sort(out.begin(), out.end());
    return out;
}

/// The range of the prices at these multiples. `implied`: the price at one. `sorted`: lowest first.
template <typename Implied>
FairValueRow fvr_row(FvrKind kind, double own, const QVector<double>& sorted, Implied implied) {
    FairValueRow r;
    r.kind = kind;
    r.n = static_cast<int>(sorted.size());
    r.own = own;
    r.multiple = analytics::quantile_sorted(sorted, 0.5);
    r.low = implied(sorted.first());
    r.high = implied(sorted.last());
    r.mid = implied(r.multiple);
    if (sorted.size() >= 4) {
        r.box_low = implied(analytics::quantile_sorted(sorted, 0.25));
        r.box_high = implied(analytics::quantile_sorted(sorted, 0.75));
    }
    return r;
}

} // namespace

FairValueRanges fair_value_ranges(const FairValueInputs& in) {
    FairValueRanges out;
    const StockInfo& s = in.info;
    const double price = s.current_price;
    if (!fvr_ok(price))
        return out;
    out.price = price;

    const auto leave_out = [&out](FvrKind kind, FvrReason reason, int n = 0) {
        out.left_out.append({kind, reason, n});
    };

    // The model, carried over by its distance to the price in the currency of the accounts.
    if (!std::isfinite(in.model_base)) {
        leave_out(FvrKind::Model, FvrReason::NotOnFile);
    } else if (in.model_base <= 0) {
        leave_out(FvrKind::Model, FvrReason::NoValue);
    } else if (!fvr_ok(in.price_in_accounts)) {
        leave_out(FvrKind::Model, FvrReason::NoRate);
    } else {
        const auto quoted = [&](double v) { return price * std::max(0.0, v) / in.price_in_accounts; };
        FairValueRow r;
        r.kind = FvrKind::Model;
        r.mid = quoted(in.model_base);
        r.n = 1;
        if (std::isfinite(in.model_low) && std::isfinite(in.model_high)) {
            r.low = quoted(std::min({in.model_low, in.model_base, in.model_high}));
            r.high = quoted(std::max({in.model_low, in.model_base, in.model_high}));
            r.n = 3;
        }
        out.rows.append(r);
    }

    // Why the company has no such multiple itself. The source leaves the multiple of a loss out or gives
    // it with a minus, and the margin or the book value says the same.
    const auto reason = [](bool negative, FvrReason r) { return negative ? r : FvrReason::NotOnFile; };
    const FvrReason no_earnings = reason(s.pe_ratio < 0 || s.profit_margins < 0, FvrReason::Loss);
    const FvrReason no_forward = reason(s.forward_pe < 0, FvrReason::LossExpected);
    const FvrReason no_ebitda = reason(s.ev_to_ebitda < 0 || s.ebitda_margins < 0, FvrReason::NoEbitda);
    const FvrReason no_book = reason(s.price_to_book < 0 || s.book_value < 0, FvrReason::NoBook);
    const auto scaled = [](double at, double now) { return [at, now](double m) { return at * m / now; }; };
    const double cap = s.market_cap;
    const double ev = s.enterprise_value;

    // Peers: their multiples against the company's own. That is the profile's, which moves with the
    // price shown (LiveQuoteOverlay.h); its entry in the peer group is of an earlier price, and the
    // two together would give an estimate that drifts with every quote.
    QVector<const PeerData*> others;
    for (const PeerData& p : in.peers) {
        if (p.symbol.compare(s.symbol, Qt::CaseInsensitive) != 0)
            others.append(&p);
    }
    const auto add_peers = [&](FvrKind kind, double PeerData::*field, double own, FvrReason without, auto implied) {
        QVector<double> theirs;
        for (const PeerData* p : std::as_const(others))
            theirs.append(p->*field);
        theirs = fvr_usable(theirs);
        const int n = static_cast<int>(theirs.size());
        if (!fvr_ok(own))
            leave_out(kind, without);
        else if (others.isEmpty())
            leave_out(kind, FvrReason::NoPeers);
        else if (n < kFairValueMinPeers)
            leave_out(kind, FvrReason::FewPeers, n);
        else if (const FairValueRow r = fvr_row(kind, own, theirs, implied); fvr_ok(r.mid))
            out.rows.append(r);
        else // only the enterprise value ends here: not known, or less than the debt
            leave_out(kind, std::isfinite(r.mid) ? FvrReason::AllDebt : FvrReason::NotOnFile);
    };
    add_peers(FvrKind::PeerEarnings, &PeerData::pe_ratio, s.pe_ratio, no_earnings, scaled(price, s.pe_ratio));
    add_peers(FvrKind::PeerForward, &PeerData::forward_pe, s.forward_pe, no_forward, scaled(price, s.forward_pe));
    // Debt stays as it is: the change of the enterprise value falls on the shares alone.
    add_peers(FvrKind::PeerEbitda, &PeerData::ev_to_ebitda, s.ev_to_ebitda, no_ebitda,
              [&](double m) { return valuation::price_at_ev_multiple(price, cap, ev, s.ev_to_ebitda, m); });
    add_peers(FvrKind::PeerBook, &PeerData::price_to_book, s.price_to_book, no_book, scaled(price, s.price_to_book));

    // Its own past, against the multiple of the last close: a company that has no such multiple today
    // (a loss) has no estimate from it, whatever it had before.
    const multiples::Multiples now = in.history.isEmpty() ? multiples::Multiples() : in.history.last();
    const double close = in.last_close;
    const double moved = close / price;
    const double cap_then = cap * moved; // market value at the last close
    const double ev_then = ev + cap_then - cap;
    const auto add_past = [&](FvrKind kind, double multiples::Multiples::*field, FvrReason without, auto implied) {
        QVector<double> past;
        for (const multiples::Multiples& m : in.history)
            past.append(m.*field);
        past = fvr_usable(past);
        const int n = static_cast<int>(past.size());
        const double own = now.*field;
        if (in.history.isEmpty())
            leave_out(kind, FvrReason::NoPast);
        else if (!(moved > 0.7 && moved < 1.4))
            leave_out(kind, FvrReason::OldClose);
        else if (!fvr_ok(own))
            leave_out(kind, without);
        else if (n < kFairValueMinWeeks)
            leave_out(kind, FvrReason::ShortPast, n);
        else if (const FairValueRow r = fvr_row(kind, own, past, implied); fvr_ok(r.mid))
            out.rows.append(r);
        else
            leave_out(kind, std::isfinite(r.mid) ? FvrReason::AllDebt : FvrReason::NotOnFile);
    };
    add_past(FvrKind::OwnEarnings, &multiples::Multiples::pe, no_earnings, scaled(close, now.pe));
    add_past(FvrKind::OwnEbitda, &multiples::Multiples::ev_ebitda, no_ebitda,
             [&](double m) { return valuation::price_at_ev_multiple(close, cap_then, ev_then, now.ev_ebitda, m); });
    add_past(FvrKind::OwnBook, &multiples::Multiples::pb, no_book, scaled(close, now.pb));

    if (fvr_ok(s.target_mean)) {
        FairValueRow r;
        r.kind = FvrKind::Targets;
        r.mid = s.target_mean;
        r.n = s.analyst_count;
        if (fvr_ok(s.target_low) && fvr_ok(s.target_high)) {
            r.low = std::min(s.target_low, s.target_mean);
            r.high = std::max(s.target_high, s.target_mean);
        }
        out.rows.append(r);
    } else {
        leave_out(FvrKind::Targets, FvrReason::NotOnFile);
    }
    if (fvr_ok(s.week52_low) && s.week52_high > s.week52_low) {
        FairValueRow r;
        r.kind = FvrKind::YearRange;
        r.low = s.week52_low;
        r.high = s.week52_high;
        r.n = in.year_days;
        out.rows.append(r);
    } else {
        leave_out(FvrKind::YearRange, FvrReason::NotOnFile);
    }

    QVector<double> middles;
    double lowest = price;
    double highest = price;
    for (FairValueRow& r : out.rows) {
        if (std::isfinite(r.mid)) {
            r.gap = r.mid / price - 1;
            middles.append(r.mid);
        }
        for (const double v : {r.low, r.mid, r.high}) {
            if (std::isfinite(v)) {
                lowest = std::min(lowest, v);
                highest = std::max(highest, v);
            }
        }
    }
    const double cap_at = kFvrAxisCap * std::max(price, middles.isEmpty() ? 0.0 : analytics::median(middles));
    out.axis_high = std::min(highest, cap_at);
    const double pad = 0.04 * (out.axis_high - std::min(lowest, out.axis_high));
    out.axis_low = std::max(0.0, lowest - pad);
    if (highest <= cap_at)
        out.axis_high += pad;
    return out;
}

int days_in_last_year(const QVector<Candle>& daily) {
    int days = 0;
    qint64 last = -1;
    for (auto it = daily.crbegin(); it != daily.crend(); ++it) {
        if (it->timestamp <= daily.last().timestamp - 365 * 86400LL)
            break;
        const qint64 day = it->timestamp / 86400;
        if (day != last && fvr_ok(it->close))
            ++days;
        last = day;
    }
    return days;
}

QVector<FairValueFact> fair_value_facts(const FairValueRanges& r) {
    using Kind = FairValueFact::Kind;
    QVector<FairValueFact> out;
    QVector<double> middles;
    int lowest = -1;
    int highest = -1;
    FairValueFact inside;
    inside.kind = Kind::Inside;
    inside.weight = 80;
    for (int i = 0; i < r.rows.size(); ++i) {
        const FairValueRow& row = r.rows.at(i);
        if (!row.is_estimate() || !std::isfinite(row.mid))
            continue;
        middles.append(row.mid);
        if (lowest < 0 || row.mid < r.rows.at(lowest).mid)
            lowest = i;
        if (highest < 0 || row.mid > r.rows.at(highest).mid)
            highest = i;
        if (std::isfinite(row.low) && std::isfinite(row.high)) {
            ++inside.m;
            inside.over += row.low > r.price ? 1 : 0;
            inside.under += row.high < r.price ? 1 : 0;
        }
        if (row.kind == FvrKind::Model && std::isfinite(row.low) && row.high > row.low) {
            FairValueFact f;
            f.kind = Kind::Swing;
            f.weight = 60;
            f.a = row.low / row.mid - 1;
            f.b = row.high / row.mid - 1;
            out.append(f);
        }
    }
    if (middles.size() >= 3) {
        FairValueFact f;
        f.kind = Kind::Middle;
        f.weight = 100;
        f.a = analytics::median(middles);
        f.b = f.a / r.price - 1;
        f.n = static_cast<int>(middles.size());
        out.append(f);
        f = FairValueFact();
        f.a = r.rows.at(lowest).mid;
        f.b = r.rows.at(highest).mid;
        f.kind = f.b > kFvrFarApart * f.a ? Kind::Apart : Kind::Close;
        f.weight = 70;
        f.n = lowest;
        f.m = highest;
        out.append(f);
    }
    if (inside.m >= 3) {
        inside.n = inside.m - inside.over - inside.under;
        out.append(inside);
    }
    std::stable_sort(out.begin(), out.end(),
                     [](const FairValueFact& x, const FairValueFact& y) { return x.weight > y.weight; });
    return out;
}

} // namespace fincept::services::equity
