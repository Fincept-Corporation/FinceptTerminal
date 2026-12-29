#include "services/ai_quant_lab/SignalChurn.h"

#include <QHash>
#include <QMap>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::services::quant {

namespace {

constexpr int kSgcMinDates = 3;
constexpr int kSgcMinNames = 3;
constexpr int kSgcAfter[] = {1, 2, 5, 10, 20};

using SgcRow = std::pair<double, QString>; // score, name

/// Best score first; equal scores by name, so that the order does not depend on the input's.
bool sgc_better(const SgcRow& a, const SgcRow& b) {
    return a.first != b.first ? a.first > b.first : a.second < b.second;
}

} // namespace

SignalChurn signal_churn(const QVector<SignalScore>& scores, bool cut, int top) {
    SignalChurn s;
    QMap<QDate, QHash<QString, double>> by_date; // the last score of a name on a date counts
    for (const SignalScore& row : scores) {
        if (row.date.isValid() && !row.name.isEmpty() && std::isfinite(row.score))
            by_date[row.date].insert(row.name, row.score);
    }
    if (cut && !by_date.isEmpty())
        by_date.erase(by_date.begin());

    QVector<QVector<SgcRow>> ranked;
    QSet<QString> names;
    for (auto it = by_date.constBegin(); it != by_date.constEnd(); ++it) {
        QVector<SgcRow> day;
        day.reserve(it->size());
        for (auto row = it->constBegin(); row != it->constEnd(); ++row)
            day.append({row.value(), row.key()});
        std::sort(day.begin(), day.end(), sgc_better);
        if (day.size() < 2 || day.first().first == day.last().first) {
            ++s.flat_dates;
            continue;
        }
        for (const SgcRow& row : std::as_const(day))
            names.insert(row.second);
        s.dates.append(it.key());
        ranked.append(day);
    }
    s.names = static_cast<int>(names.size());
    const int dates = static_cast<int>(s.dates.size());
    if (dates < kSgcMinDates || s.names < kSgcMinNames)
        return s;
    // One name is no group: its days say little.
    s.top = std::clamp(top > 0 ? top : std::max(2, static_cast<int>(std::lround(s.names / 5.0))), 1, s.names - 1);
    s.by_chance = double(s.top) / s.names;

    QVector<QSet<QString>> groups;
    QHash<QString, NameHistory> history;
    for (int d = 0; d < dates; ++d) {
        const QVector<SgcRow>& day = ranked.at(d);
        QSet<QString> group;
        const int n = static_cast<int>(day.size());
        for (int k = 0; k < n; ++k) {
            const QString& name = day.at(k).second;
            NameHistory& h = history[name];
            if (h.place.isEmpty()) {
                h.name = name;
                h.place.fill(kNoChurn, dates);
            }
            h.place[d] = 1 - double(k) / (n - 1);
            if (k < s.top) {
                group.insert(name);
                ++h.days_in;
            }
        }
        groups.append(group);
    }
    for (int days : kSgcAfter) {
        if (days >= dates)
            break;
        GroupAfter g;
        g.days = days;
        double held = 0;
        double was = 0;
        for (int d = days; d < dates; ++d) {
            const QSet<QString>& before = groups.at(d - days);
            was += static_cast<double>(before.size());
            for (const QString& name : before)
                held += groups.at(d).contains(name) ? 1 : 0;
            ++g.samples;
        }
        g.kept = held / was;
        g.yearly_cost = (1 - g.kept) * 2 * kTradeCost * kTradingDays / days;
        s.after.append(g);
    }
    // The chance to leave is the same every day, as far as the record can tell: 1 / it is the stay.
    s.stay = s.kept() < 1 ? 1 / (1 - s.kept()) : std::numeric_limits<double>::infinity();

    s.history = QVector<NameHistory>(history.cbegin(), history.cend());
    std::sort(s.history.begin(), s.history.end(), [](const NameHistory& a, const NameHistory& b) {
        return a.days_in != b.days_in ? a.days_in > b.days_in : a.name < b.name;
    });
    const QVector<SgcRow>& last = ranked.last();
    for (int k = 0; k < std::min(s.top, static_cast<int>(last.size())); ++k) {
        if (!groups.at(dates - 2).contains(last.at(k).second))
            s.entered.append(last.at(k).second);
    }
    for (const SgcRow& row : ranked.at(dates - 2)) {
        if (groups.at(dates - 2).contains(row.second) && !groups.last().contains(row.second))
            s.left.append(row.second);
    }
    return s;
}

QVector<ChurnFact> churn_facts(const SignalChurn& s) {
    using Kind = ChurnFact::Kind;
    QVector<ChurnFact> out;
    const auto add = [&out](Kind kind, double weight) -> ChurnFact& {
        ChurnFact f;
        f.kind = kind;
        f.weight = weight;
        out.append(f);
        return out.last();
    };
    if (s.flat_dates > 0)
        add(Kind::NoOrder, s.valid() ? 50 : 100).n = s.flat_dates;
    if (!s.valid())
        return out;

    // A ranking at random keeps by_chance of the names, give or take what so many draws allow.
    const GroupAfter& next = s.after.first();
    const double noise = std::sqrt(s.by_chance * (1 - s.by_chance) / (double(next.samples) * s.top));
    const Kind how = next.kept >= 0.98                     ? Kind::Frozen
                     : next.kept > s.by_chance + 2 * noise ? Kind::Keeps
                     : noise > 0.05                        ? Kind::Unclear
                                                           : Kind::Lottery;
    ChurnFact& f = add(how, 90);
    f.a = next.kept;
    f.b = s.by_chance;
    f.c = s.stay;

    if (how != Kind::Frozen) {
        // For contrast the longest interval that keeps at least half of the lead over chance, where it saves
        // something: names that come and go are bought back, names that drift out are sold once at any pace.
        // A ranking that starts anew every day has none: slower would make it cheaper, not right.
        const GroupAfter* slower = nullptr;
        for (const GroupAfter& g : s.after) {
            if (how == Kind::Keeps && g.days > 1 && g.kept >= s.by_chance + 0.5 * (next.kept - s.by_chance) &&
                g.yearly_cost < 0.8 * next.yearly_cost)
                slower = &g;
        }
        ChurnFact& c = add(Kind::Costs, 80);
        c.a = next.yearly_cost;
        if (slower) {
            c.b = slower->yearly_cost;
            c.c = slower->days;
        }
    }
    if (!s.entered.isEmpty()) {
        ChurnFact& e = add(Kind::Entered, 70);
        e.names = s.entered;
        e.more = s.left;
    }
    QStringList regulars;
    const int dates = static_cast<int>(s.dates.size());
    for (const NameHistory& h : s.history) {
        if (h.days_in >= 0.9 * dates)
            regulars.append(h.name);
    }
    if (!regulars.isEmpty() && dates >= 10 && how == Kind::Keeps) {
        ChurnFact& r = add(Kind::Regulars, 40);
        r.names = regulars;
        r.n = dates;
    }
    std::stable_sort(out.begin(), out.end(),
                     [](const ChurnFact& a, const ChurnFact& b) { return a.weight > b.weight; });
    return out;
}

} // namespace fincept::services::quant
