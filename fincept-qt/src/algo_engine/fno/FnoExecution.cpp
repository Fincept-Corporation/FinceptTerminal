// src/algo_engine/fno/FnoExecution.cpp
#include "algo_engine/fno/FnoExecution.h"

#include "algo_engine/AlgoLegJson.h"
#include "algo_engine/AlgoProduct.h"
#include "algo_engine/fno/FnoLegResolver.h"
#include "trading/TradeSizing.h"

#include <QJsonObject>

#include <algorithm>
#include <numeric>
#include <utility>

namespace fincept::algo::fno {

// ---------------------------------------------------------------------------
// resolve_expiry
// ---------------------------------------------------------------------------

// Parse "DD-MMM-YY" (uppercase month, e.g. "26-JUN-25") to a QDate.
//
// Two issues to handle:
//   1. Qt6's QDate::fromString("dd-MMM-yy") uses the C locale which expects
//      title-case month abbreviations ("Jun" not "JUN").
//   2. Qt6 interprets "yy" as 1900+yy (so "25" → 1925, not 2025). We fix
//      this by parsing the 4-digit year explicitly after converting "YY" to
//      "20YY" for years 00-99.
//
// Approach: convert "DD-MMM-YY" → "DD-MMM-20YY" and parse with "dd-MMM-yyyy".
QDate expiry_date(const QString& s) {
    // Expected format: "DD-MMM-YY" (length 9, e.g. "26-JUN-25").
    if (s.length() >= 9 && s[2] == QChar('-') && s[6] == QChar('-')) {
        const QString day = s.left(2);
        const QString month = s.mid(3, 3); // e.g. "JUN"
        const QString yy = s.mid(7, 2);    // e.g. "25"

        // Title-case the month (Qt C-locale fromString expects "Jun" not "JUN").
        const QString month_tc = month.left(1).toUpper() + month.mid(1).toLower();

        // Expand 2-digit year to 4-digit (20xx) — all NSE/BSE options expire well within 2099.
        const QString four_digit = QStringLiteral("20") + yy;

        const QString normalised = day + QChar('-') + month_tc + QChar('-') + four_digit;
        const QDate d = QDate::fromString(normalised, QStringLiteral("dd-MMM-yyyy"));
        if (d.isValid())
            return d;
    }
    // Fallback for other formats (yyyy-MM-dd, already title-cased, etc.).
    QDate d = QDate::fromString(s, QStringLiteral("dd-MMM-yy"));
    // Fix Qt "yy" → 1900+yy issue in fallback path.
    if (d.isValid() && d.year() < 2000)
        d = d.addYears(100);
    return d;
}

QString resolve_expiry(const QString& mode, const QString& value, const QStringList& available_expiries,
                       const QDate& today) {
    if (available_expiries.isEmpty())
        return QString();

    // ABSOLUTE: return the value directly (it is an explicit "DD-MMM-YY" string).
    // We still validate it parses — if it doesn't we return it as-is (best-effort).
    if (mode == QLatin1String("ABSOLUTE")) {
        return value;
    }

    // Build a sorted list of (date, original-string) for future expiries only.
    using DateStr = std::pair<QDate, QString>;
    QVector<DateStr> future;
    future.reserve(available_expiries.size());
    for (const QString& e : available_expiries) {
        const QDate d = expiry_date(e);
        if (d.isValid() && d >= today)
            future.append({d, e});
    }
    if (future.isEmpty())
        return QString();

    std::sort(future.begin(), future.end(), [](const DateStr& a, const DateStr& b) { return a.first < b.first; });

    if (mode == QLatin1String("WEEKLY")) {
        // Nearest future expiry.
        return future.first().second;
    }

    if (mode == QLatin1String("NEAREST_DTE")) {
        const int min_dte = value.toInt();
        for (const auto& [date, str] : future) {
            const int dte = static_cast<int>(today.daysTo(date));
            if (dte >= min_dte)
                return str;
        }
        // Nothing meets the DTE; return the farthest-out expiry as best-effort.
        return future.last().second;
    }

    if (mode == QLatin1String("MONTHLY")) {
        // Group future expiries by (year, month). Pick the earliest such group
        // and return its maximum date (last expiry of that month).
        // The list is already sorted ascending so the first group's last element
        // is the maximum date within that group.
        const int first_year = future.first().first.year();
        const int first_month = future.first().first.month();
        QString best;
        QDate best_date;
        for (const auto& [date, str] : future) {
            if (date.year() != first_year || date.month() != first_month)
                break; // moved past the earliest future month
            if (!best_date.isValid() || date > best_date) {
                best_date = date;
                best = str;
            }
        }
        return best;
    }

    // Unknown mode: fall back to nearest future expiry.
    return future.first().second;
}

// ---------------------------------------------------------------------------
// resolve_entry_legs
// ---------------------------------------------------------------------------

QVector<fincept::algo::AlgoOrderLeg> resolve_entry_legs(const fincept::services::options::OptionChain& chain,
                                                        const QJsonArray& strategy_legs, QString* error) {
    using fincept::algo::AlgoOrderLeg;
    using fincept::services::options::OptionChainRow;

    const QVector<AlgoFnoLeg> leg_rules = fno_legs_from_json(strategy_legs);
    if (leg_rules.isEmpty()) {
        if (error)
            *error = FnoLegResolver::tr("the strategy has no F&O legs");
        return {};
    }
    const QVector<ResolvedLeg> resolved = FnoLegResolver::resolve(leg_rules, chain);

    // All-or-nothing: the basket the user defined is traded whole or not at all.
    // Dropping an unresolvable leg (a FUT leg, a DELTA leg before Greeks land, a
    // strike missing from the chain) used to send the remaining legs as a partial
    // basket — e.g. the short leg of a spread without its hedge.
    auto refuse = [&](int i, const QString& why) -> QVector<AlgoOrderLeg> {
        if (error) {
            const AlgoFnoLeg& rule = leg_rules[i];
            *error = FnoLegResolver::tr("leg %1 (%2 %3 %4): %5")
                         .arg(QString::number(i + 1), rule.side, rule.kind, rule.strike_mode, why);
        }
        return {};
    };

    QVector<AlgoOrderLeg> out;
    out.reserve(resolved.size());

    for (int i = 0; i < resolved.size(); ++i) {
        const ResolvedLeg& rl = resolved[i];
        if (!rl.valid)
            return refuse(i, rl.error);
        if (rl.lots <= 0)
            return refuse(i, FnoLegResolver::tr("%1 lots").arg(rl.lots));

        const bool is_call = (rl.kind == QLatin1String("CE"));

        // Find the chain row whose CE or PE token matches the resolved token.
        const OptionChainRow* row = nullptr;
        for (const auto& r : chain.rows) {
            const qint64 tok = is_call ? r.ce_token : r.pe_token;
            if (tok == rl.token) {
                row = &r;
                break;
            }
        }
        if (!row)
            return refuse(i, FnoLegResolver::tr("the option chain has no contract %1").arg(rl.symbol));
        if (row->lot_size <= 0)
            return refuse(i, FnoLegResolver::tr("the lot size of %1 is unknown").arg(rl.symbol));

        AlgoOrderLeg leg;
        leg.symbol = rl.symbol;
        leg.instrument_token = rl.token;
        leg.side = rl.side;
        leg.quantity = static_cast<double>(rl.lots) * row->lot_size;
        leg.price = is_call ? row->ce_quote.ltp : row->pe_quote.ltp;
        leg.is_call = is_call;
        leg.strike = rl.strike;
        // Neither the order-value limit nor the stop-loss works from a premium nobody knows.
        if (!(leg.price > 0))
            return refuse(i, FnoLegResolver::tr("the option chain has no price of %1").arg(rl.symbol));

        // Two rules may end on one contract (ATM and delta 0.5, say). The position in it is one,
        // so there is one order for it - and none when the rules contradict each other.
        const auto same = std::find_if(out.begin(), out.end(), [&leg](const AlgoOrderLeg& other) {
            return other.instrument_token == leg.instrument_token;
        });
        if (same == out.end())
            out.append(leg);
        else if (same->side == leg.side)
            same->quantity += leg.quantity;
        else
            return refuse(i, FnoLegResolver::tr("another leg trades %1 the other way round").arg(rl.symbol));
    }

    return out;
}

// ---------------------------------------------------------------------------
// build_exit_legs
// ---------------------------------------------------------------------------

QVector<fincept::algo::AlgoOrderLeg> build_exit_legs(const QVector<fincept::algo::AlgoLegPosition>& open_legs) {
    using fincept::algo::AlgoOrderLeg;

    QVector<AlgoOrderLeg> out;
    out.reserve(open_legs.size());

    for (const auto& leg : open_legs) {
        AlgoOrderLeg el;
        el.symbol = leg.symbol;
        el.instrument_token = leg.instrument_token;
        // Flip the side: long (side_sign > 0) exits as SELL; short exits as BUY.
        el.side = (leg.side_sign > 0) ? QStringLiteral("SELL") : QStringLiteral("BUY");
        el.quantity = leg.quantity;
        el.price = leg.current_price;
        out.append(el);
    }

    return out;
}

// ---------------------------------------------------------------------------
// build_basket_request
// ---------------------------------------------------------------------------

LegBasket build_basket_request(const QVector<fincept::algo::AlgoOrderLeg>& legs, const QString& product_type,
                               const std::function<double(const QString& symbol)>& largest) {
    using namespace fincept::trading;

    const ProductType product = fincept::algo::algo_basket_product(product_type);

    LegBasket basket;
    basket.request.strategy_name = QStringLiteral("algo_fno_basket");
    // An entry sells no option whose cover was refused, and an exit keeps the cover of a short leg
    // that could not be bought back.
    basket.request.legs_belong_together = true;
    for (int leg = 0; leg < legs.size(); ++leg) {
        UnifiedOrder o;
        o.symbol = legs[leg].symbol;
        o.exchange = fincept::algo::algo_basket_exchange();
        o.side = (legs[leg].side == QLatin1String("BUY")) ? OrderSide::Buy : OrderSide::Sell;
        o.order_type = OrderType::Market;
        o.price = 0; // market
        o.product_type = product;
        const auto pieces = order_pieces(legs[leg].quantity, largest ? largest(o.symbol) : 0);
        for (const double quantity : pieces) {
            o.quantity = quantity;
            basket.request.orders.append(o);
            basket.leg_of_order.append(leg);
        }
    }
    return basket;
}

// ---------------------------------------------------------------------------
// match_basket_results
// ---------------------------------------------------------------------------

QVector<int> match_basket_results(const QVector<fincept::trading::UnifiedOrder>& orders,
                                  const QVector<fincept::trading::BasketOrderResult::OrderResult>& results) {
    QVector<int> sent(orders.size());
    std::iota(sent.begin(), sent.end(), 0);
    std::stable_partition(sent.begin(), sent.end(),
                          [&orders](int i) { return orders[i].side == fincept::trading::OrderSide::Buy; });

    QVector<int> result_of(orders.size(), -1);
    QVector<bool> taken(results.size(), false);
    for (const int order : std::as_const(sent)) {
        for (int r = 0; r < results.size(); ++r) {
            if (taken[r] || results[r].symbol != orders[order].symbol)
                continue;
            result_of[order] = r;
            taken[r] = true;
            break;
        }
    }
    return result_of;
}

// ---------------------------------------------------------------------------
// leg_positions_to_json / leg_positions_from_json
// ---------------------------------------------------------------------------

QJsonArray leg_positions_to_json(const QVector<fincept::algo::AlgoLegPosition>& legs) {
    return fincept::algo::algo_legs_to_json(legs);
}

QVector<fincept::algo::AlgoLegPosition> leg_positions_from_json(const QJsonArray& arr) {
    return fincept::algo::algo_legs_from_json(arr);
}

// ---------------------------------------------------------------------------
// leg_marks_from_chain
// ---------------------------------------------------------------------------

QHash<QString, double> leg_marks_from_chain(const QVector<fincept::algo::AlgoLegPosition>& legs,
                                            const fincept::services::options::OptionChain& chain) {
    QHash<QString, double> marks;
    for (const auto& leg : legs) {
        double ltp = 0;
        // Match the token on BOTH sides: a leg whose is_call flag was lost (older
        // persisted baskets defaulted every leg to a call) is still marked from
        // the side its token actually belongs to.
        for (const auto& r : chain.rows) {
            if (leg.instrument_token != 0 && r.ce_token == leg.instrument_token) {
                ltp = r.ce_quote.ltp;
                break;
            }
            if (leg.instrument_token != 0 && r.pe_token == leg.instrument_token) {
                ltp = r.pe_quote.ltp;
                break;
            }
        }
        if (ltp > 0)
            marks.insert(leg.symbol, ltp);
    }
    return marks;
}

} // namespace fincept::algo::fno
