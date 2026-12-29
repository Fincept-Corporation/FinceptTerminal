// src/services/equity/MultipleHistory.h
//
// A company's multiples on a day of the past: the price of that day against the figures that were
// published by then. The year to December is not known in January; set against January's price it
// would show a multiple nobody could have seen. Pure (Qt Core); unit-tested in
// tests/tst_multiple_history.cpp.
#pragma once

#include "services/equity/EquityResearchModels.h"

#include <QDate>
#include <QVector>

#include <cmath>
#include <limits>

namespace fincept::services::equity::multiples {

/// How long after its period's end a report is taken to be out where its day is not on file.
inline constexpr int kUsualReportDays = 60;
/// A figure is not carried further than this past its period's end: a report in between is missing.
inline constexpr int kLongestUseDays = 550;

struct Published {
    QDate day;
    bool on_file = false; ///< the company's own report day; else the period's end + kUsualReportDays
};

/// The day the figures of the period that ended on `end` came out.
inline Published published(const QDate& end, const QVector<EarningsEvent>& reports) {
    Published out;
    for (const EarningsEvent& e : reports) {
        const qint64 after = e.report_date.isValid() ? end.daysTo(e.report_date) : 0;
        // An older report comes without its quarter: the first one 5 to 95 days after it.
        const bool of_it = e.quarter.isValid() ? qAbs(e.quarter.daysTo(end)) <= 12 : after >= 5 && after <= 95;
        if (after > 0 && of_it && (!out.day.isValid() || e.report_date < out.day))
            out = {e.report_date, true};
    }
    return out.on_file ? out : Published{end.addDays(kUsualReportDays), false};
}

/// One figure of the accounts through the periods, readable as of a day.
class Figure {
  public:
    void add(const QDate& end, const QDate& published, double value) {
        if (std::isfinite(value))
            rows_.append({end, published, value});
    }
    bool isEmpty() const { return rows_.isEmpty(); }
    /// That of the latest period published by `day`; NaN when there is none, or only a very old one.
    double on(const QDate& day) const {
        const Row* best = nullptr;
        for (const Row& r : rows_)
            if (r.published <= day && (!best || r.end > best->end))
                best = &r;
        return best && best->end.daysTo(day) <= kLongestUseDays ? best->value
                                                                : std::numeric_limits<double>::quiet_NaN();
    }

  private:
    struct Row {
        QDate end;
        QDate published;
        double value = 0.0;
    };
    QVector<Row> rows_;
};

/// Per quoted share, or totals of the company; all in the currency of the accounts.
struct Figures {
    Figure eps;      ///< twelve months, per share
    Figure book;     ///< common equity per share
    Figure ebitda;   ///< twelve months
    Figure net_debt; ///< debt less cash, plus minority interests and preferred stock
    Figure shares;   ///< the company counted in quoted shares
};

struct Multiples {
    double pe = std::numeric_limits<double>::quiet_NaN(); ///< NaN: a loss, or not known
    double pb = std::numeric_limits<double>::quiet_NaN();
    double ev_ebitda = std::numeric_limits<double>::quiet_NaN();
};

/// `price` of a quoted share on `day`, in the currency of the figures.
inline Multiples on(const Figures& f, const QDate& day, double price) {
    Multiples m;
    if (!std::isfinite(price) || price <= 0.0)
        return m;
    if (const double eps = f.eps.on(day); eps > 0.0)
        m.pe = price / eps;
    if (const double book = f.book.on(day); book > 0.0)
        m.pb = price / book;
    const double value = price * f.shares.on(day) + f.net_debt.on(day); // NaN when either is not known
    if (const double ebitda = f.ebitda.on(day); ebitda > 0.0 && value > 0.0)
        m.ev_ebitda = value / ebitda;
    return m;
}

} // namespace fincept::services::equity::multiples
