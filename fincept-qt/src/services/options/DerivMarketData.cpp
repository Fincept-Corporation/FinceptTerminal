#include "services/options/DerivMarketData.h"

#include "services/options/OptionModels.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimeZone>

#include <algorithm>
#include <cmath>

namespace fincept::services::options::market {

namespace {

constexpr double kSecondsPerYear = 365.0 * 86400.0;
constexpr double kMinSmileMid = 0.05;
constexpr double kDmdMinPriceShare = 1e-4; ///< the same for a foreign chain, as a share of the forward

double dmd_num(const QJsonValue& v) {
    if (v.isDouble()) {
        const double d = v.toDouble();
        return std::isfinite(d) ? d : kNoValue;
    }
    return kNoValue;
}

qint64 dmd_int(const QJsonValue& v) {
    const double d = dmd_num(v);
    return std::isfinite(d) && d > 0 ? static_cast<qint64>(std::llround(d)) : 0;
}

/// "2026-11-16T16:00:00" in `tz` ("America/New_York", "UTC") or "…Z" → UTC.
QDateTime dmd_time(const QString& text, const QString& tz) {
    if (text.isEmpty())
        return {};
    QDateTime dt = QDateTime::fromString(text, Qt::ISODate);
    if (!dt.isValid())
        return {};
    if (text.endsWith(QLatin1Char('Z')) || tz.isEmpty() || tz == QLatin1String("UTC"))
        return QDateTime(dt.date(), dt.time(), QTimeZone::UTC);
    const QTimeZone zone(tz.toUtf8());
    if (!zone.isValid())
        return QDateTime(dt.date(), dt.time(), QTimeZone::UTC);
    return QDateTime(dt.date(), dt.time(), zone).toUTC();
}

/// 16:00 New York on `d`, in UTC (the PM settlement of US listed options).
QDateTime dmd_expiry_close(const QDate& d) {
    static const QTimeZone ny("America/New_York");
    if (ny.isValid())
        return QDateTime(d, QTime(16, 0), ny).toUTC();
    return QDateTime(d, QTime(21, 0), QTimeZone::UTC); // EST without tz data
}

double dmd_median(QVector<double> v) {
    if (v.isEmpty())
        return kNoValue;
    std::sort(v.begin(), v.end());
    const int n = v.size();
    return n % 2 ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
}

bool dmd_smile_ok(const FreeChain& c, const FreeOptionQuote& q, double forward) {
    if (!std::isfinite(q.mid) || !std::isfinite(q.iv) || !(q.iv > 0))
        return false;
    if (c.basis != PriceBasis::Mid)
        return q.mid >= kDmdMinPriceShare * forward;
    return q.quoted() && q.mid >= (c.foreign() ? kDmdMinPriceShare * forward : kMinSmileMid) &&
           (q.ask - q.bid) <= q.mid;
}

double dmd_price(const FreeChain& c, const FreeOptionQuote& q) {
    if (c.basis == PriceBasis::Settlement)
        return q.settle;
    if (c.basis == PriceBasis::Last)
        return q.volume > 0 ? q.last : kNoValue;
    return q.quoted() ? 0.5 * (q.bid + q.ask) : kNoValue;
}

double dmd_years(const QDateTime& base, const FreeExpiry& x) {
    const qint64 secs = base.secsTo(x.last_trade.isValid() ? x.last_trade : dmd_expiry_close(x.date));
    return std::max(static_cast<double>(secs) / kSecondsPerYear, 1.0 / kSecondsPerYear * 60.0);
}

/// The rate put-call parity implies for one expiry: call minus put falls by the discount factor for
/// every unit of strike. The median over all pairs of near strikes, so that single odd prices do not
/// count. NaN with too few strikes, close to expiry (one tick would be a percent), or out of reason.
double dmd_parity_rate(const FreeChain& c, const FreeExpiry& x) {
    constexpr double kMinYears = 14.0 / 365.0;
    constexpr int kMinStrikes = 6, kMaxStrikes = 60;
    QVector<QPair<double, double>> points; // (strike, call - put)
    for (int i = x.begin; i + 1 < x.end; ++i) {
        const FreeOptionQuote& p = c.quotes[i];
        const FreeOptionQuote& q = c.quotes[i + 1];
        if (!p.is_call && q.is_call && p.strike == q.strike && std::isfinite(p.mid) && std::isfinite(q.mid))
            points.append({p.strike, q.mid - p.mid});
    }
    if (points.isEmpty() || x.years < kMinYears)
        return kNoValue;
    // The strike where call and put cost the same is the forward, near enough.
    const double center = std::min_element(points.cbegin(), points.cend(), [](const auto& a, const auto& b) {
                              return std::fabs(a.second) < std::fabs(b.second);
                          })->first;
    points.removeIf([center](const QPair<double, double>& p) {
        constexpr double kNear = 0.2;
        return std::fabs(p.first / center - 1.0) > kNear;
    });
    const int step = static_cast<int>(points.size()) / kMaxStrikes + 1;
    QVector<double> slopes;
    int used = 0;
    for (int i = 0; i < points.size(); i += step, ++used)
        for (int j = i + step; j < points.size(); j += step)
            if (points[j].first > points[i].first)
                slopes.append((points[j].second - points[i].second) / (points[j].first - points[i].first));
    const double discount = used >= kMinStrikes ? -dmd_median(slopes) : kNoValue;
    const double rate = discount > 0 ? -std::log(discount) / x.years : kNoValue;
    return rate > -0.03 && rate < 1.0 ? rate : kNoValue;
}

/// FreeExpiry::rate of a foreign chain: what parity implies, else the nearest expiry's that has one, else none.
void dmd_set_parity_rates(FreeChain& chain) {
    const int n = static_cast<int>(chain.expiries.size());
    QVector<double> found(n, kNoValue);
    for (int e = 0; e < n; ++e) {
        found[e] = dmd_parity_rate(chain, chain.expiries[e]);
        chain.expiries[e].rate_from_parity = std::isfinite(found[e]);
        chain.rates_known = chain.rates_known || std::isfinite(found[e]);
    }
    if (chain.basis != PriceBasis::Settlement) {
        // Prices of different moments: one rate for the whole chain, mostly from the long expiries, where
        // the same error in price is a smaller one in the rate.
        double sum = 0, weights = 0;
        for (int e = 0; e < n; ++e) {
            const double w = std::isfinite(found[e]) ? chain.expiries[e].years * chain.expiries[e].years : 0.0;
            sum += w > 0 ? w * found[e] : 0.0;
            weights += w;
        }
        for (double& r : found)
            r = weights > 0 ? sum / weights : kNoValue;
    }
    for (int e = 0; e < n; ++e) {
        chain.expiries[e].rate = 0.0;
        for (int d = 0; d < n; ++d) {
            const double before = e >= d ? found[e - d] : kNoValue, after = e + d < n ? found[e + d] : kNoValue;
            if (std::isfinite(before) || std::isfinite(after)) {
                chain.expiries[e].rate = std::isfinite(before) ? before : after;
                break;
            }
        }
    }
}

} // namespace

// ── Chain ────────────────────────────────────────────────────────────────────

FreeChain parse_free_chain(const QByteArray& json) {
    FreeChain c;
    QJsonParseError pe{};
    const QJsonDocument doc = QJsonDocument::fromJson(json, &pe);
    if (pe.error != QJsonParseError::NoError || !doc.isObject()) {
        c.status = QStringLiteral("parse_error");
        c.message = QStringLiteral("The option chain reply could not be read.");
        return c;
    }
    const QJsonObject o = doc.object();
    c.symbol = o.value(QStringLiteral("symbol")).toString();
    if (!o.value(QStringLiteral("ok")).toBool()) {
        c.status = o.value(QStringLiteral("status")).toString(QStringLiteral("feed_unavailable"));
        c.message = o.value(QStringLiteral("message")).toString();
        return c;
    }
    c.source = o.value(QStringLiteral("source")).toString();
    c.source_label = o.value(QStringLiteral("source_label")).toString();
    c.delayed = o.value(QStringLiteral("delayed")).toBool(true);
    c.fetched_at = dmd_time(o.value(QStringLiteral("fetched_at")).toString(), QStringLiteral("UTC"));
    const QJsonObject u = o.value(QStringLiteral("underlying")).toObject();
    c.spot = dmd_num(u.value(QStringLiteral("price")));
    c.bid = dmd_num(u.value(QStringLiteral("bid")));
    c.ask = dmd_num(u.value(QStringLiteral("ask")));
    c.prev_close = dmd_num(u.value(QStringLiteral("prev_close")));
    c.change = dmd_num(u.value(QStringLiteral("change")));
    c.change_pct = dmd_num(u.value(QStringLiteral("change_pct")));
    c.iv30_pct = dmd_num(u.value(QStringLiteral("iv30")));
    c.currency = u.value(QStringLiteral("currency")).toString(QStringLiteral("USD"));
    c.market_state = u.value(QStringLiteral("market_state")).toString();
    c.country = o.value(QStringLiteral("country")).toString();
    c.delay = o.value(QStringLiteral("delay")).toString();
    c.style = o.value(QStringLiteral("style")).toString();
    if (c.foreign()) {
        const double size = dmd_num(o.value(QStringLiteral("multiplier")));
        c.multiplier = size > 0 ? size : 0.0;
    }
    c.quote_time = dmd_time(u.value(QStringLiteral("quote_time")).toString(), u.value(QStringLiteral("quote_tz")).toString());

    const QJsonArray exps = o.value(QStringLiteral("expirations")).toArray();
    for (const QJsonValue& e : exps) {
        FreeExpiry fe;
        fe.date = QDate::fromString(e.toString(), Qt::ISODate);
        c.expiries.append(fe);
    }
    const QJsonArray cols = o.value(QStringLiteral("columns")).toArray();
    auto col = [&cols](const char* name) {
        for (int i = 0; i < cols.size(); ++i)
            if (cols[i].toString() == QLatin1String(name))
                return i;
        return -1;
    };
    const int ce = col("e"), ck = col("k"), cc = col("c"), cbid = col("bid"), cask = col("ask"), clast = col("last"),
              cvol = col("vol"), coi = col("oi"), civ = col("iv");
    const QJsonArray rows = o.value(QStringLiteral("rows")).toArray();
    const QJsonArray settle = o.value(QStringLiteral("settle")).toArray(); // in the order of the rows
    c.quotes.reserve(rows.size());
    if (ce < 0 || ck < 0 || cc < 0) {
        c.status = QStringLiteral("parse_error");
        c.message = QStringLiteral("The option chain reply has no contract columns.");
        return c;
    }
    int priced = 0, quoted = 0;
    for (int row = 0; row < rows.size(); ++row) {
        const QJsonArray r = rows.at(row).toArray();
        auto at = [&r](int i) { return i >= 0 && i < r.size() ? r.at(i) : QJsonValue(); };
        FreeOptionQuote q;
        q.expiry = at(ce).toInt(-1);
        q.strike = dmd_num(at(ck));
        if (q.expiry < 0 || q.expiry >= c.expiries.size() || !(q.strike > 0) || !c.expiries[q.expiry].date.isValid())
            continue;
        q.is_call = at(cc).toInt() == 1;
        q.bid = dmd_num(at(cbid));
        q.ask = dmd_num(at(cask));
        q.last = dmd_num(at(clast));
        q.volume = dmd_int(at(cvol));
        q.open_interest = dmd_int(at(coi));
        q.feed_iv = dmd_num(at(civ));
        q.settle = dmd_num(settle.at(row));
        priced += std::isfinite(q.settle) ? 1 : 0;
        quoted += q.quoted() ? 1 : 0;
        c.quotes.append(q);
    }
    if (c.foreign()) // one basis for the whole chain: prices of two kinds do not make a smile
        c.basis = 2LL * priced >= c.quotes.size() ? PriceBasis::Settlement
                  : quoted > 0                    ? PriceBasis::Mid
                                                  : PriceBasis::Last;
    std::sort(c.quotes.begin(), c.quotes.end(), [](const FreeOptionQuote& a, const FreeOptionQuote& b) {
        if (a.expiry != b.expiry)
            return a.expiry < b.expiry;
        if (a.strike != b.strike)
            return a.strike < b.strike;
        return !a.is_call && b.is_call; // put first
    });
    int i = 0;
    for (int e = 0; e < c.expiries.size(); ++e) {
        c.expiries[e].begin = i;
        while (i < c.quotes.size() && c.quotes[i].expiry == e)
            ++i;
        c.expiries[e].end = i;
    }
    // Expiries without a single contract are dropped (indexes re-mapped).
    QVector<FreeExpiry> kept;
    QVector<int> remap(c.expiries.size(), -1);
    for (int e = 0; e < c.expiries.size(); ++e) {
        if (c.expiries[e].end > c.expiries[e].begin) {
            remap[e] = kept.size();
            kept.append(c.expiries[e]);
        }
    }
    if (kept.size() != c.expiries.size()) {
        for (FreeOptionQuote& q : c.quotes)
            q.expiry = remap[q.expiry];
        c.expiries = kept;
    }
    for (const QJsonValue& n : o.value(QStringLiteral("notes")).toArray())
        c.notes.append(n.toString());
    c.fallback_reason = o.value(QStringLiteral("fallback_reason")).toString();
    const QJsonObject partial = o.value(QStringLiteral("partial")).toObject();
    c.partial_loaded = partial.value(QStringLiteral("loaded")).toInt();
    c.partial_total = partial.value(QStringLiteral("total")).toInt();
    if (c.quotes.isEmpty()) {
        c.status = QStringLiteral("no_options");
        c.message = QStringLiteral("No current option contracts were found for %1.").arg(c.symbol);
    }
    return c;
}

void analyse_chain(FreeChain& chain, const rates::ZeroCurve& rates, double fallback_rate) {
    if (!chain.ok())
        return;
    const QDateTime base = chain.quote_time.isValid()   ? chain.quote_time
                           : chain.fetched_at.isValid() ? chain.fetched_at
                                                        : QDateTime::currentDateTimeUtc();
    static const QTimeZone ny("America/New_York");
    const QTimeZone& zone = chain.time_zone.isValid() ? chain.time_zone : ny;
    const QDate base_date = zone.isValid() ? base.toTimeZone(zone).date() : base.date();
    const double S = chain.spot;
    const bool foreign = chain.foreign();
    const bool american = foreign && chain.style == QLatin1String("american");
    chain.rates_known = !foreign && !rates.empty();
    for (FreeExpiry& x : chain.expiries) {
        x.years = dmd_years(base, x);
        for (int i = x.begin; i < x.end; ++i)
            chain.quotes[i].mid = dmd_price(chain, chain.quotes[i]);
    }
    if (foreign)
        dmd_set_parity_rates(chain);
    const vol::SviFit* prev_fit = nullptr;
    const FreeExpiry* prev_exp = nullptr;

    for (int e = 0; e < chain.expiries.size(); ++e) {
        FreeExpiry& x = chain.expiries[e];
        x.days = static_cast<int>(base_date.daysTo(x.date));
        if (!foreign)
            x.rate = rates.empty() ? fallback_rate : rates.rate_at(x.years);
        const double T = x.years, r = x.rate;

        // The implied forward from put-call parity near the money: near spot, else where call and put cost the same.
        QVector<QPair<double, double>> parity; // (|K − S|, F_K)
        for (int i = x.begin; i + 1 < x.end; ++i) {
            const FreeOptionQuote& p = chain.quotes[i];
            const FreeOptionQuote& cq = chain.quotes[i + 1];
            if (!p.is_call && cq.is_call && p.strike == cq.strike && std::isfinite(p.mid) && std::isfinite(cq.mid))
                parity.append({std::isfinite(S) ? std::fabs(p.strike - S) : std::fabs(cq.mid - p.mid),
                               p.strike + std::exp(r * T) * (cq.mid - p.mid)});
        }
        std::sort(parity.begin(), parity.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        QVector<double> fks;
        for (int i = 0; i < parity.size() && i < 5; ++i)
            fks.append(parity[i].second);
        const double f_par = dmd_median(fks);
        const double f_rate = std::isfinite(S) && S > 0 ? S * std::exp(r * T) : kNoValue;
        if (std::isfinite(f_par) && f_par > 0 && (!std::isfinite(S) || std::fabs(f_par / S - 1.0) < 0.5)) {
            x.forward = f_par;
            x.forward_from_parity = true;
        } else {
            x.forward = f_rate;
        }
        const double spot_ref = (std::isfinite(S) && S > 0) ? S : x.forward;
        x.carry_q = (std::isfinite(x.forward) && x.forward > 0 && spot_ref > 0 && T > 0)
                        ? r - std::log(x.forward / spot_ref) / T
                        : 0.0;
        const double F = x.forward;
        if (!std::isfinite(F) || !(F > 0))
            continue;

        // Local IV and Greeks for every contract with a price.
        double best_gap = -1;
        for (int i = x.begin; i < x.end; ++i) {
            FreeOptionQuote& q = chain.quotes[i];
            double sigma = kNoValue;
            if (std::isfinite(q.mid) && q.mid > 0) {
                const models::VolSolve s =
                    american ? models::american_implied_vol(q.mid, models::AmericanModel::BaroneAdesiWhaley, q.is_call,
                                                            spot_ref, q.strike, T, r, x.carry_q)
                             : models::bsm_implied_vol(q.mid, q.is_call, spot_ref, q.strike, T, r, x.carry_q);
                if (s.status == models::SolveStatus::Ok && s.sigma > 1e-3 && s.sigma < 10.0)
                    sigma = s.sigma;
            }
            q.iv = sigma;
            const double greek_vol = std::isfinite(sigma) ? sigma : q.feed_iv;
            if (std::isfinite(greek_vol) && greek_vol > 0) {
                const models::Greeks g =
                    american ? models::baw_greeks(q.is_call, spot_ref, q.strike, T, r, x.carry_q, greek_vol)
                             : models::bsm_full(q.is_call, spot_ref, q.strike, T, r, x.carry_q, greek_vol);
                if (g.valid) {
                    q.delta = g.delta;
                    q.gamma = g.gamma;
                    q.theta = g.theta / 365.0;
                    q.vega = g.vega / 100.0;
                }
            }
            const double gap = std::fabs(q.strike - F);
            if (best_gap < 0 || gap < best_gap) {
                best_gap = gap;
                x.atm_strike = q.strike;
            }
            (q.is_call ? x.call_oi : x.put_oi) += static_cast<double>(q.open_interest);
            (q.is_call ? x.call_volume : x.put_volume) += static_cast<double>(q.volume);
        }

        // ATM straddle.
        double c_mid = kNoValue, p_mid = kNoValue;
        for (int i = x.begin; i < x.end; ++i) {
            const FreeOptionQuote& q = chain.quotes[i];
            if (q.strike == x.atm_strike && std::isfinite(q.mid))
                (q.is_call ? c_mid : p_mid) = q.mid;
        }
        if (std::isfinite(c_mid) && std::isfinite(p_mid))
            x.straddle = c_mid + p_mid;

        // Smile, statistics, SVI.
        const QVector<vol::SmileQuote> smile = smile_quotes(chain, e);
        x.smile_points = smile.size();
        std::vector<vol::SmileQuote> sv(smile.begin(), smile.end());
        x.smile = vol::smile_stats(sv, spot_ref, T);
        if (!smile.isEmpty()) {
            x.k_lo = smile.first().k;
            x.k_hi = smile.last().k;
        }
        std::vector<double> ks, ivs, wts;
        for (int i = x.begin; i < x.end; ++i) {
            const FreeOptionQuote& q = chain.quotes[i];
            const bool otm = q.is_call ? q.strike >= F : q.strike < F;
            if (!otm || !dmd_smile_ok(chain, q, F))
                continue;
            ks.push_back(std::log(q.strike / F));
            ivs.push_back(q.iv);
            wts.push_back(chain.basis == PriceBasis::Mid ? 1.0 / std::max((q.ask - q.bid) / q.mid, 0.02) : 1.0);
        }
        x.svi = vol::fit_svi(ks, ivs, wts, T);
        if (x.svi.ok) {
            x.butterfly = vol::butterfly_check(x.svi.params, x.k_lo, x.k_hi, 201);
            if (prev_fit && prev_exp) {
                const double lo = std::max(x.k_lo, prev_exp->k_lo), hi = std::min(x.k_hi, prev_exp->k_hi);
                if (hi > lo) {
                    x.calendar = vol::calendar_check(prev_fit->params, x.svi.params, lo, hi, 101);
                    x.calendar_checked = true;
                }
            }
            prev_fit = &x.svi;
            prev_exp = &x;
        }
        if (e > 0) {
            const FreeExpiry& p = chain.expiries[e - 1];
            if (p.smile.atm_iv > 0 && x.smile.atm_iv > 0)
                x.forward_vol = vol::forward_vol(p.smile.atm_iv, p.years, x.smile.atm_iv, x.years);
        }

        // Max pain: the strike where option writers pay out the least at expiry. Without any open
        // interest every strike pays nothing: there is no answer, not the lowest strike.
        const QVector<double> ks_list = x.call_oi + x.put_oi > 0 ? strikes(chain, e) : QVector<double>{};
        double best_pain = -1;
        for (double K : ks_list) {
            double pain = 0;
            for (int i = x.begin; i < x.end; ++i) {
                const FreeOptionQuote& q = chain.quotes[i];
                const double intrinsic = q.is_call ? std::max(K - q.strike, 0.0) : std::max(q.strike - K, 0.0);
                pain += intrinsic * static_cast<double>(q.open_interest);
            }
            if (best_pain < 0 || pain < best_pain) {
                best_pain = pain;
                x.max_pain = K;
            }
        }
    }

    if (foreign && !std::isfinite(chain.spot) && !chain.expiries.isEmpty()) {
        chain.spot = chain.expiries.first().forward;
        chain.spot_from_options = std::isfinite(chain.spot);
    }

    chain.surface_moneyness = surface_rows();
    chain.surface_iv = QVector<QVector<double>>(chain.surface_moneyness.size(), QVector<double>(chain.expiries.size()));
    for (int e = 0; e < chain.expiries.size(); ++e) {
        const SmileCurve smile(chain, e);
        for (int row = 0; row < chain.surface_moneyness.size(); ++row)
            chain.surface_iv[row][e] = smile.at(std::log(chain.surface_moneyness[row]));
    }
    chain.analysed = true;
}

QVector<double> surface_rows() {
    QVector<double> v;
    for (int i = 0; i <= 16; ++i)
        v.append(0.80 + 0.025 * i);
    return v;
}

QVector<vol::SmileQuote> smile_quotes(const FreeChain& chain, int e) {
    QVector<vol::SmileQuote> out;
    if (e < 0 || e >= chain.expiries.size())
        return out;
    const FreeExpiry& x = chain.expiries[e];
    const double F = x.forward;
    if (!std::isfinite(F) || !(F > 0) || !(x.years > 0))
        return out;
    for (int i = x.begin; i < x.end; ++i) {
        const FreeOptionQuote& q = chain.quotes[i];
        const bool otm = q.is_call ? q.strike >= F : q.strike < F;
        if (!otm || !dmd_smile_ok(chain, q, F))
            continue;
        vol::SmileQuote s;
        s.strike = q.strike;
        s.k = std::log(q.strike / F);
        s.iv = q.iv;
        s.is_call = q.is_call;
        const double st = q.iv * std::sqrt(x.years);
        const double d1 = (-s.k + 0.5 * st * st) / st;
        const double nd1 = 0.5 * std::erfc(-d1 / std::sqrt(2.0));
        s.fwd_delta = q.is_call ? nd1 : nd1 - 1.0;
        out.append(s);
    }
    std::sort(out.begin(), out.end(), [](const vol::SmileQuote& a, const vol::SmileQuote& b) { return a.k < b.k; });
    return out;
}

SmileCurve::SmileCurve(const FreeChain& chain, int e) {
    constexpr double kMargin = 0.02; // in k, past the outermost quoted strike
    if (e < 0 || e >= chain.expiries.size())
        return;
    const FreeExpiry& x = chain.expiries[e];
    if (x.smile_points < 2 || !(x.years > 0))
        return;
    years_ = x.years;
    fitted_ = x.svi.ok && x.svi.rmse_vol < kMaxFitErrorVol;
    if (fitted_) {
        svi_ = x.svi.params;
        lo_ = x.k_lo - kMargin;
        hi_ = x.k_hi + kMargin;
        return;
    }
    const QVector<vol::SmileQuote> quotes = smile_quotes(chain, e);
    for (const vol::SmileQuote& q : quotes) {
        if (!ks_.empty() && q.k == ks_.back())
            continue;
        ks_.push_back(q.k);
        ivs_.push_back(q.iv);
    }
    lo_ = x.k_lo;
    hi_ = x.k_hi;
}

double SmileCurve::at(double k) const {
    if (!(k >= lo_ && k <= hi_))
        return kNoValue;
    const double v = fitted_ ? vol::svi_vol(svi_, k, years_) : vol::interp_linear(ks_, ivs_, k, false);
    return std::isfinite(v) && v > 0 ? v : kNoValue;
}

double SmileCurve::nearest(double k) const {
    return lo_ <= hi_ ? at(std::clamp(k, lo_, hi_)) : kNoValue;
}

double SmileCurve::at_call_delta(double delta) const {
    const auto delta_at = [this](double k) { // falls with the strike
        const double sd = at(k) * std::sqrt(years_);
        return 0.5 * std::erfc((k / sd - 0.5 * sd) / std::sqrt(2.0));
    };
    double lo = lo_, hi = hi_;
    if (!(lo < hi) || !(delta_at(lo) >= delta) || !(delta_at(hi) <= delta))
        return kNoValue;
    for (int i = 0; i < 50; ++i) {
        const double mid = 0.5 * (lo + hi);
        (delta_at(mid) > delta ? lo : hi) = mid;
    }
    return at(0.5 * (lo + hi));
}

bool find_quote(const FreeChain& chain, int e, double strike, bool is_call, double* mid, double* iv) {
    if (e < 0 || e >= chain.expiries.size())
        return false;
    const FreeExpiry& x = chain.expiries[e];
    for (int i = x.begin; i < x.end; ++i) {
        const FreeOptionQuote& q = chain.quotes[i];
        if (q.is_call == is_call && std::fabs(q.strike - strike) < 1e-9) {
            if (mid)
                *mid = std::isfinite(q.mid) ? q.mid : 0.0;
            if (iv)
                *iv = std::isfinite(q.iv) ? q.iv : (std::isfinite(q.feed_iv) ? q.feed_iv : 0.0);
            return std::isfinite(q.mid) || std::isfinite(q.iv) || std::isfinite(q.feed_iv);
        }
    }
    return false;
}

QVector<double> strikes(const FreeChain& chain, int e) {
    QVector<double> out;
    if (e < 0 || e >= chain.expiries.size())
        return out;
    const FreeExpiry& x = chain.expiries[e];
    for (int i = x.begin; i < x.end; ++i) {
        const double k = chain.quotes[i].strike;
        if (out.isEmpty() || k != out.last())
            out.append(k);
    }
    return out;
}

// ── Curves ───────────────────────────────────────────────────────────────────

TreasuryCurve parse_treasury_curve(const QByteArray& json) {
    TreasuryCurve c;
    QJsonParseError pe{};
    const QJsonDocument doc = QJsonDocument::fromJson(json, &pe);
    if (pe.error != QJsonParseError::NoError || !doc.isObject()) {
        c.status = QStringLiteral("parse_error");
        c.message = QStringLiteral("The Treasury curve reply could not be read.");
        return c;
    }
    const QJsonObject o = doc.object();
    if (!o.value(QStringLiteral("ok")).toBool()) {
        c.status = o.value(QStringLiteral("status")).toString(QStringLiteral("feed_unavailable"));
        c.message = o.value(QStringLiteral("message")).toString();
        return c;
    }
    c.date = QDate::fromString(o.value(QStringLiteral("date")).toString(), Qt::ISODate);
    c.prev_date = QDate::fromString(o.value(QStringLiteral("prev_date")).toString(), Qt::ISODate);
    c.source_label = o.value(QStringLiteral("source_label")).toString();
    c.fetched_at = dmd_time(o.value(QStringLiteral("fetched_at")).toString(), QStringLiteral("UTC"));
    const QJsonArray t = o.value(QStringLiteral("tenors")).toArray();
    const QJsonArray y = o.value(QStringLiteral("yields")).toArray();
    const QJsonArray l = o.value(QStringLiteral("labels")).toArray();
    const QJsonArray p = o.value(QStringLiteral("prev_yields")).toArray();
    for (int i = 0; i < t.size() && i < y.size(); ++i) {
        const double ti = dmd_num(t[i]), yi = dmd_num(y[i]);
        if (!(ti > 0) || !std::isfinite(yi))
            continue;
        c.tenors.append(ti);
        c.yields.append(yi);
        c.labels.append(i < l.size() ? l[i].toString() : QString());
        c.prev_yields.append(i < p.size() ? dmd_num(p[i]) : kNoValue);
    }
    if (c.tenors.size() < 2) {
        c.status = QStringLiteral("parse_error");
        c.message = QStringLiteral("The Treasury curve reply has too few points.");
    }
    return c;
}

rates::ZeroCurve zero_curve(const TreasuryCurve& c) {
    if (!c.ok())
        return {};
    return rates::bootstrap_par_curve(std::vector<double>(c.tenors.begin(), c.tenors.end()),
                                      std::vector<double>(c.yields.begin(), c.yields.end()));
}

bool same_session_prices(const FuturesContract& a, const FuturesContract& b, double* price_a, double* price_b) {
    if (!a.date.isValid() || !b.date.isValid())
        return false;
    *price_a = a.last;
    *price_b = b.last;
    if (a.date < b.date && b.prev_date == a.date)
        *price_b = b.prev;
    else if (b.date < a.date && a.prev_date == b.date)
        *price_a = a.prev;
    else if (a.date != b.date)
        return false;
    return std::isfinite(*price_a) && std::isfinite(*price_b);
}

FuturesCurve parse_futures_curve(const QByteArray& json) {
    FuturesCurve c;
    QJsonParseError pe{};
    const QJsonDocument doc = QJsonDocument::fromJson(json, &pe);
    if (pe.error != QJsonParseError::NoError || !doc.isObject()) {
        c.status = QStringLiteral("parse_error");
        c.message = QStringLiteral("The futures curve reply could not be read.");
        return c;
    }
    const QJsonObject o = doc.object();
    c.root = o.value(QStringLiteral("root")).toString(o.value(QStringLiteral("symbol")).toString());
    if (!o.value(QStringLiteral("ok")).toBool()) {
        c.status = o.value(QStringLiteral("status")).toString(QStringLiteral("feed_unavailable"));
        c.message = o.value(QStringLiteral("message")).toString();
        return c;
    }
    c.name = o.value(QStringLiteral("name")).toString();
    c.unit = o.value(QStringLiteral("unit")).toString();
    c.source_label = o.value(QStringLiteral("source_label")).toString();
    c.fetched_at = dmd_time(o.value(QStringLiteral("fetched_at")).toString(), QStringLiteral("UTC"));
    c.continuous = dmd_num(o.value(QStringLiteral("continuous")).toObject().value(QStringLiteral("last")));
    for (const QJsonValue& v : o.value(QStringLiteral("contracts")).toArray()) {
        const QJsonObject r = v.toObject();
        FuturesContract fc;
        fc.symbol = r.value(QStringLiteral("symbol")).toString();
        fc.month = QDate::fromString(r.value(QStringLiteral("month")).toString() + QStringLiteral("-01"), Qt::ISODate);
        fc.last = dmd_num(r.value(QStringLiteral("last")));
        fc.prev = dmd_num(r.value(QStringLiteral("prev")));
        fc.volume = dmd_int(r.value(QStringLiteral("volume")));
        fc.date = QDate::fromString(r.value(QStringLiteral("date")).toString(), Qt::ISODate);
        fc.prev_date = QDate::fromString(r.value(QStringLiteral("prev_date")).toString(), Qt::ISODate);
        if (fc.month.isValid() && std::isfinite(fc.last))
            c.contracts.append(fc);
    }
    for (const QJsonValue& v : o.value(QStringLiteral("missing")).toArray())
        c.missing.append(v.toString());
    std::sort(c.contracts.begin(), c.contracts.end(),
              [](const FuturesContract& a, const FuturesContract& b) { return a.month < b.month; });
    if (c.contracts.isEmpty()) {
        c.status = QStringLiteral("feed_unavailable");
        c.message = QStringLiteral("No contract months could be priced for %1.").arg(c.root);
    }
    return c;
}

} // namespace fincept::services::options::market
