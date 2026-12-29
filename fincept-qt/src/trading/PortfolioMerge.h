#pragma once
// PortfolioMerge — what several accounts hold, as one list: a row per instrument and in it a line per
// account. Money stays in the currency of its account. What cannot be known (the value of a holding
// without a price) is NaN and no part of a sum. A total over several currencies is converted.
//
// Pure, Qt Core only; covered by tests/tst_portfolio_merge.cpp.

#include "trading/TradeSizing.h"
#include "trading/TradingTypes.h"

#include <QMap>
#include <QString>
#include <QVector>

#include <cmath>
#include <functional>
#include <limits>
#include <optional>

namespace fincept::trading {

/// One account's part of a row.
struct AggChild {
    QString account_id;
    QString broker_label; // "Fyers — TILAK"
    QString product;      // the broker's word ("MIS" / "CNC" / "INTRADAY" …)
    QString side;         // "LONG" / "SHORT"; empty for a holding
    double qty = 0;       // as the broker reports it (some sign it, some leave that to `side`)
    double avg_price = 0;
    double ltp = 0;        // 0 = no price yet
    double prev_close = 0; // 0 = not known yet
    double worth = 1;      // money per 1.00 of price for one unit of `qty`
    double pnl = 0;
    double day_pnl = 0;
    double invested = 0; // at cost
    double current = 0;  // at the last price

    double signed_size() const { return position_is_short(side, qty) ? -std::abs(qty) : qty; }
};

/// One instrument. Several accounts hold it, or one in several products.
struct AggRow {
    QString symbol;
    QString exchange;
    QString currency;       // of its money
    double total_qty = 0;   // a short counts negative
    double w_avg_price = 0; // weighted by size, whatever the side; 0 when nothing is held
    double ltp = 0;
    double pnl = 0;
    double day_pnl = 0;
    double invested = 0;
    double current = 0;
    QVector<AggChild> children;

    /// The result in percent of what it cost; NaN while that is not known.
    double pnl_pct() const { return invested > 0 ? pnl / invested * 100.0 : std::numeric_limits<double>::quiet_NaN(); }
};

namespace merge {

inline constexpr double kUnknown = std::numeric_limits<double>::quiet_NaN();

inline AggChild line_of(const BrokerPosition& p, double prev_close) {
    AggChild c;
    c.product = p.product_type;
    c.side = p.side;
    c.qty = p.quantity;
    c.avg_price = p.avg_price;
    c.ltp = p.ltp;
    c.prev_close = prev_close;
    c.worth = p.multiplier > 0 ? p.multiplier : value_per_point(p.symbol);
    const double size = std::abs(p.quantity) * c.worth;
    c.invested = p.avg_price * size;
    c.current = p.ltp > 0 ? p.ltp * size : kUnknown;
    c.pnl = p.pnl != 0 ? p.pnl : p.ltp > 0 ? (p.ltp - p.avg_price) * c.signed_size() * c.worth : kUnknown;
    c.day_pnl = position_day_result(p, prev_close).value_or(kUnknown);
    return c;
}

inline AggChild line_of(const BrokerHolding& h) {
    AggChild c;
    c.product = QStringLiteral("CNC");
    c.qty = h.quantity;
    c.avg_price = h.avg_price;
    c.ltp = h.ltp;
    c.prev_close = h.prev_close;
    c.invested = h.invested_value > 0 ? h.invested_value : h.quantity * h.avg_price;
    c.current = h.current_value > 0 ? h.current_value : h.ltp > 0 ? h.quantity * h.ltp : kUnknown;
    c.pnl = h.pnl != 0 ? h.pnl : c.invested > 0 ? c.current - c.invested : kUnknown; // its cost is not known
    c.day_pnl = h.prev_close > 0 && h.ltp > 0 ? (h.ltp - h.prev_close) * h.quantity : kUnknown;
    return c;
}

/// `price` is the last one now, `prev_close` the close before today (0 = not said).
inline void mark(AggChild& c, double price, double prev_close = 0) {
    const double per_point = c.signed_size() * c.worth;
    if (prev_close > 0)
        c.prev_close = prev_close;
    if (c.ltp > 0 && std::isfinite(c.pnl)) {
        const double moved = (price - c.ltp) * per_point; // what it has booked already stays
        c.pnl += moved;
        c.day_pnl += moved; // stays unknown when it was
    } else if (!std::isfinite(c.pnl)) {
        c.pnl = (price - c.avg_price) * per_point;
    }
    if (!std::isfinite(c.day_pnl) && c.prev_close > 0)
        c.day_pnl = (price - c.prev_close) * per_point;
    c.ltp = price;
    c.current = price * std::abs(per_point);
}

/// The row's figures, made anew from its lines. A line without a price takes it from another one:
/// it is the same instrument.
inline void settle(AggRow& row) {
    row.ltp = 0;
    double prev_close = 0;
    for (const AggChild& c : std::as_const(row.children)) {
        row.ltp = c.ltp > 0 ? c.ltp : row.ltp;
        prev_close = c.prev_close > 0 ? c.prev_close : prev_close;
    }
    double size = 0;
    row.total_qty = row.w_avg_price = 0;
    row.pnl = row.day_pnl = row.invested = row.current = 0;
    bool pnl = false, day = false, value = false;
    const auto add = [](double& sum, double part, bool& known) {
        if (std::isfinite(part)) {
            sum += part;
            known = true;
        }
    };
    for (AggChild& c : row.children) {
        if (c.ltp <= 0 && row.ltp > 0)
            mark(c, row.ltp, prev_close);
        row.total_qty += c.signed_size();
        row.w_avg_price += c.avg_price * std::abs(c.qty);
        size += std::abs(c.qty);
        row.invested += c.invested;
        add(row.pnl, c.pnl, pnl);
        add(row.day_pnl, c.day_pnl, day);
        add(row.current, c.current, value);
    }
    row.w_avg_price = size > 0 ? row.w_avg_price / size : 0;
    row.pnl = pnl ? row.pnl : kUnknown;
    row.day_pnl = day ? row.day_pnl : kUnknown;
    row.current = value ? row.current : kUnknown;
}

} // namespace merge

/// Collects the lines of all accounts; rows() has them by instrument, in the order of their names.
class PortfolioRows {
  public:
    void add(const QString& symbol, const QString& exchange, const QString& currency, const AggChild& line) {
        AggRow& row = rows_[symbol + QLatin1Char('\n') + exchange + QLatin1Char('\n') + currency];
        row.symbol = symbol;
        row.exchange = exchange;
        row.currency = currency;
        row.children.append(line);
    }
    QVector<AggRow> rows() const {
        QVector<AggRow> out;
        out.reserve(rows_.size());
        for (AggRow row : rows_) {
            merge::settle(row);
            out.append(row);
        }
        return out;
    }

  private:
    QMap<QString, AggRow> rows_;
};

/// Everything together, in `currency`.
struct PortfolioSummary {
    QString currency;
    double positions_pnl = 0;
    double positions_day_pnl = 0;
    double holdings_pnl = 0;
    double holdings_day_pnl = 0;
    double invested = 0; // in shares that are owned: holdings, and what was bought outright today
    double current = 0;
    double return_pct = 0; // of those
    int accounts_live = 0;
    int accounts_total = 0;
    int unpriced = 0;    // rows left out: no price yet
    int unconverted = 0; // rows left out: no exchange rate yet
};

/// An amount in this currency, in the summary's; nothing while there is no rate.
using ToSummaryCurrency = std::function<std::optional<double>(double amount, const QString& currency)>;

/// The one currency all rows are in, else `otherwise`.
inline QString summary_currency(const QVector<AggRow>& positions, const QVector<AggRow>& holdings,
                                const QString& otherwise) {
    QString one;
    for (const QVector<AggRow>* rows : {&positions, &holdings}) {
        for (const AggRow& row : *rows) {
            if (!one.isEmpty() && row.currency != one)
                return otherwise;
            one = row.currency;
        }
    }
    return one.isEmpty() ? otherwise : one;
}

/// Shares the account owns outright, as opposed to a contract, a short sale or an intraday trade.
inline bool is_owned(const AggRow& row, const AggChild& line) {
    return line.signed_size() > 0 && !contract_parts(row.symbol) &&
           (line.product.isEmpty() || product_is_delivery(line.product));
}

inline void add_to_summary(PortfolioSummary& sum, const AggRow& row, bool holding, const ToSummaryCurrency& convert) {
    if (!std::isfinite(row.pnl)) {
        ++sum.unpriced;
        return;
    }
    const auto rate = convert(1.0, row.currency);
    if (!rate) {
        ++sum.unconverted;
        return;
    }
    (holding ? sum.holdings_pnl : sum.positions_pnl) += row.pnl * *rate;
    if (std::isfinite(row.day_pnl))
        (holding ? sum.holdings_day_pnl : sum.positions_day_pnl) += row.day_pnl * *rate;
    for (const AggChild& line : row.children) {
        if (!std::isfinite(line.current) || !(holding || is_owned(row, line)))
            continue;
        sum.invested += line.invested * *rate;
        sum.current += line.current * *rate;
    }
    sum.return_pct = sum.invested > 0 ? (sum.current - sum.invested) / sum.invested * 100.0 : 0;
}

} // namespace fincept::trading
