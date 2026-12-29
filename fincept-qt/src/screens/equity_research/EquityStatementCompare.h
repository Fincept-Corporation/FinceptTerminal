// src/screens/equity_research/EquityStatementCompare.h
//
// Two companies' statements on one page: which periods stand for the same time, and which lines are
// the same line. Pure (Qt Core); tests/tst_equity_statement_compare.cpp.
#pragma once

#include "screens/equity_research/EquityFinancialsAnalytics.h"
#include "screens/equity_research/EquityStatementModel.h"

#include <QDate>
#include <QPair>
#include <QString>
#include <QVector>

namespace fincept::screens::fin_compare {

/// One pair of columns. A company without a period near the other's has an invalid end there.
struct Period {
    QString first_label; ///< "FY2025"
    QString second_label;
    QDate first_end;
    QDate second_end;
};

struct Line {
    QString label;
    bool templated = true; ///< a label of the template, which the view translates
    bool heading = false;
    bool total = false;
    int level = 0;
    fin_an::Unit unit = fin_an::Unit::Money;
    QString note;          ///< definition of a ratio
    QVector<double> first; ///< per period; NaN = not reported
    QVector<double> second;
    QVector<QString> first_notes; ///< of a ratio, per period: why there is none, or what the figure rests on
    QVector<QString> second_notes;
};

struct Comparison {
    QVector<Period> periods; ///< oldest first
    QVector<Line> lines;     ///< none that both companies lack
};

/// Indices into the two lists of period ends (each oldest first), in order of time; -1 = no partner.
/// Two periods are a pair when each is the other's nearest and they end at most `max_days` apart:
/// so a company that has already reported a further quarter does not push all pairs out of step.
QVector<QPair<int, int>> pair_periods(const QVector<QDate>& first, const QVector<QDate>& second, int max_days);

/// The statements of two companies (fin_model::apply_view() already applied, `view` says which),
/// for the last `keep` periods. Lines come in the first company's order; one that only the second
/// has stands where it stands there.
Comparison statements(const fin_model::Table& first, const fin_model::Table& second, fin_model::View view, int max_days,
                      int keep);

/// The ratio families of both.
Comparison ratios(const fin_an::Analysis& first, const fin_an::Analysis& second, int max_days, int keep);

/// The second company's amounts in the first one's currency: `rate` of it for one of its own.
void convert_second(Comparison& c, double rate);

} // namespace fincept::screens::fin_compare
