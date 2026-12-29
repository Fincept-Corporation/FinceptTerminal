// src/screens/equity_research/EquityStatementCompare.cpp
#include "screens/equity_research/EquityStatementCompare.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::screens::fin_compare {

namespace {

/// Index of the date nearest to `day`, -1 when none is within `max_days`.
int fc_nearest(const QDate& day, const QVector<QDate>& dates, int max_days) {
    int best = -1;
    qint64 gap = max_days + 1LL;
    for (int i = 0; i < dates.size(); ++i)
        if (const qint64 d = std::abs(day.daysTo(dates.at(i))); d < gap) {
            gap = d;
            best = i;
        }
    return best;
}

fin_an::Unit fc_unit(fin_model::Kind kind, fin_model::View view) {
    using fin_model::Kind;
    if (kind == Kind::Ratio || view == fin_model::View::Growth)
        return fin_an::Unit::Percent;
    if (kind == Kind::Shares)
        return fin_an::Unit::Shares;
    if (kind == Kind::PerShare)
        return fin_an::Unit::PerShare;
    return view == fin_model::View::CommonSize ? fin_an::Unit::Percent : fin_an::Unit::Money;
}

template <typename T>
QVector<T> fc_pick(const QVector<T>& values, const QVector<QPair<int, int>>& pairs, bool first, const T& none) {
    QVector<T> out;
    for (const auto& p : pairs)
        out << values.value(first ? p.first : p.second, none);
    return out;
}

bool fc_any(const QVector<double>& values) {
    return std::any_of(values.cbegin(), values.cend(), [](double v) { return std::isfinite(v); });
}

/// Both companies' rows in one order; -1 = the company does not have the line.
template <typename Row, typename Key>
QVector<QPair<int, int>> fc_merge(const QVector<Row>& first, const QVector<Row>& second, Key key) {
    QVector<QPair<int, int>> out;
    for (int i = 0; i < first.size(); ++i)
        out << qMakePair(i, -1);
    qsizetype after = -1; // where the second company's last line went
    for (int j = 0; j < second.size(); ++j) {
        const auto same = std::find_if(out.begin(), out.end(), [&](const QPair<int, int>& p) {
            return p.first >= 0 && p.second < 0 && key(first.at(p.first)) == key(second.at(j));
        });
        if (same != out.end()) {
            same->second = j;
            after = std::distance(out.begin(), same);
        } else {
            out.insert(++after, qMakePair(-1, j));
        }
    }
    return out;
}

/// Headings over nothing are dropped.
void fc_drop_empty_headings(QVector<Line>& lines) {
    QVector<Line> kept;
    for (int i = 0; i < lines.size(); ++i)
        if (!lines.at(i).heading || (i + 1 < lines.size() && !lines.at(i + 1).heading))
            kept << lines.at(i);
    lines = kept;
}

QVector<QPair<int, int>> fc_last(QVector<QPair<int, int>> pairs, int keep) {
    return pairs.size() > keep ? pairs.mid(pairs.size() - keep) : pairs;
}

template <typename Column>
QVector<QDate> fc_ends(const QVector<Column>& columns) {
    QVector<QDate> out;
    for (const Column& c : columns)
        out << c.end;
    return out;
}

template <typename Column>
QVector<Period> fc_periods(const QVector<QPair<int, int>>& pairs, const QVector<Column>& first,
                           const QVector<Column>& second) {
    QVector<Period> out;
    for (const auto& p : pairs) {
        Period period;
        if (p.first >= 0) {
            period.first_label = first.at(p.first).label;
            period.first_end = first.at(p.first).end;
        }
        if (p.second >= 0) {
            period.second_label = second.at(p.second).label;
            period.second_end = second.at(p.second).end;
        }
        out << period;
    }
    return out;
}

} // namespace

QVector<QPair<int, int>> pair_periods(const QVector<QDate>& first, const QVector<QDate>& second, int max_days) {
    QVector<QPair<int, int>> out;
    QVector<bool> taken(second.size(), false);
    for (int i = 0; i < first.size(); ++i) {
        const int j = fc_nearest(first.at(i), second, max_days);
        const bool pair = j >= 0 && fc_nearest(second.at(j), first, max_days) == i;
        out << qMakePair(i, pair ? j : -1);
        if (pair)
            taken[j] = true;
    }
    for (int j = 0; j < second.size(); ++j)
        if (!taken.at(j))
            out << qMakePair(-1, j);
    const auto end_of = [&](const QPair<int, int>& p) {
        return p.first >= 0 ? first.at(p.first) : second.at(p.second);
    };
    std::stable_sort(out.begin(), out.end(), [&](const auto& x, const auto& y) { return end_of(x) < end_of(y); });
    return out;
}

Comparison statements(const fin_model::Table& first, const fin_model::Table& second, fin_model::View view, int max_days,
                      int keep) {
    Comparison out;
    const auto pairs = fc_last(pair_periods(fc_ends(first.columns), fc_ends(second.columns), max_days), keep);
    out.periods = fc_periods(pairs, first.columns, second.columns);
    const auto rows = fc_merge(first.rows, second.rows, [](const fin_model::Row& r) {
        return qMakePair(r.kind == fin_model::Kind::Heading, r.id);
    });
    for (const auto& [a, b] : rows) {
        const fin_model::Row& r = a >= 0 ? first.rows.at(a) : second.rows.at(b);
        Line l;
        l.label = r.label;
        l.heading = r.kind == fin_model::Kind::Heading;
        l.templated = r.templated || l.heading;
        l.total = r.total;
        l.level = r.level;
        l.unit = fc_unit(r.kind, view);
        l.first = fc_pick(a >= 0 ? first.rows.at(a).values : QVector<double>{}, pairs, true, fin_model::kNaN);
        l.second = fc_pick(b >= 0 ? second.rows.at(b).values : QVector<double>{}, pairs, false, fin_model::kNaN);
        if (l.heading || fc_any(l.first) || fc_any(l.second))
            out.lines << l;
    }
    fc_drop_empty_headings(out.lines);
    return out;
}

Comparison ratios(const fin_an::Analysis& first, const fin_an::Analysis& second, int max_days, int keep) {
    Comparison out;
    const auto pairs = fc_last(pair_periods(fc_ends(first.periods), fc_ends(second.periods), max_days), keep);
    out.periods = fc_periods(pairs, first.periods, second.periods);
    const auto rows = fc_merge(first.metrics, second.metrics, [](const fin_an::Metric& m) { return m.id; });
    QString family;
    for (const auto& [a, b] : rows) {
        const fin_an::Metric& m = a >= 0 ? first.metrics.at(a) : second.metrics.at(b);
        Line l;
        l.label = m.label;
        l.templated = false; // translated already
        l.level = 1;
        l.unit = m.unit;
        l.note = m.formula;
        const fin_an::Series one = a >= 0 ? first.metrics.at(a).s : fin_an::Series{};
        const fin_an::Series two = b >= 0 ? second.metrics.at(b).s : fin_an::Series{};
        l.first = fc_pick(one.v, pairs, true, fin_model::kNaN);
        l.second = fc_pick(two.v, pairs, false, fin_model::kNaN);
        l.first_notes = fc_pick(one.note, pairs, true, QString());
        l.second_notes = fc_pick(two.note, pairs, false, QString());
        if (!fc_any(l.first) && !fc_any(l.second))
            continue;
        if (m.family != family) {
            family = m.family;
            Line heading;
            heading.label = family;
            heading.templated = false;
            heading.heading = true;
            out.lines << heading;
        }
        out.lines << l;
    }
    return out;
}

void convert_second(Comparison& c, double rate) {
    for (Line& l : c.lines)
        if (l.unit == fin_an::Unit::Money || l.unit == fin_an::Unit::PerShare)
            for (double& v : l.second)
                v *= rate;
}

} // namespace fincept::screens::fin_compare
