#include "services/economics/TradeDependence.h"

#include <QHash>

#include <algorithm>
#include <cmath>
#include <functional>
#include <utility>

namespace fincept::services::trade_flows {

namespace {

double tdp_value(const Partner& p, Direction d) {
    const double v = d == Direction::Exports ? p.exports : p.imports;
    return std::isfinite(v) && v > 0 ? v : 0.0;
}

} // namespace

Concentration concentration(const QVector<Partner>& partners, Direction direction) {
    Concentration c;
    QVector<double> values;
    double largest = 0;
    for (const Partner& p : partners) {
        const double v = tdp_value(p, direction);
        if (v <= 0)
            continue;
        values.append(v);
        c.total += v;
        if (v > largest) {
            largest = v;
            c.leader = p.name;
        }
    }
    c.partners = static_cast<int>(values.size());
    if (c.partners == 0)
        return c;
    std::sort(values.begin(), values.end(), std::greater<>());
    c.index = 0;
    c.adds_up.reserve(values.size());
    double sum = 0;
    for (const double v : std::as_const(values)) {
        const double share = v / c.total;
        c.index += share * share;
        sum += share;
        c.adds_up.append(std::min(1.0, sum));
        if (c.for_80 == 0 && sum >= 0.8 - 1e-12)
            c.for_80 = static_cast<int>(c.adds_up.size());
    }
    c.first = c.adds_up.first();
    c.five = c.adds_up.at(std::min<qsizetype>(4, c.adds_up.size() - 1));
    return c;
}

QVector<Partner> largest_balances(QVector<Partner> partners, int most) {
    const auto balance = [](const Partner& p) {
        return tdp_value(p, Direction::Exports) - tdp_value(p, Direction::Imports);
    };
    partners.removeIf([&balance](const Partner& p) { return balance(p) == 0; });
    std::stable_sort(partners.begin(), partners.end(),
                     [&balance](const Partner& a, const Partner& b) { return balance(a) > balance(b); });
    const qsizetype room = std::max(0, most);
    if (partners.size() <= room)
        return partners;
    const qsizetype surpluses =
        std::count_if(partners.cbegin(), partners.cend(), [&balance](const Partner& p) { return balance(p) > 0; });
    const qsizetype deficits = partners.size() - surpluses;
    const qsizetype front = std::min(surpluses, std::max(room / 2, room - deficits));
    return partners.first(front) + partners.last(room - front);
}

QVector<Change> largest_changes(const QVector<Partner>& now, const QVector<Partner>& before, int most) {
    QVector<Change> out;
    if (now.isEmpty() || before.isEmpty())
        return out;
    QHash<QString, qsizetype> at;
    const auto entry = [&out, &at](const Partner& p) -> Change& {
        const auto it = at.constFind(p.code);
        if (it != at.constEnd())
            return out[it.value()];
        at.insert(p.code, out.size());
        Change c;
        c.name = p.name;
        c.code = p.code;
        out.append(c);
        return out.last();
    };
    for (const Partner& p : now)
        entry(p).after += tdp_value(p, Direction::Exports) + tdp_value(p, Direction::Imports);
    for (const Partner& p : before)
        entry(p).before += tdp_value(p, Direction::Exports) + tdp_value(p, Direction::Imports);
    std::stable_sort(out.begin(), out.end(),
                     [](const Change& a, const Change& b) { return std::abs(a.delta()) > std::abs(b.delta()); });
    while (!out.isEmpty() && out.last().delta() == 0)
        out.removeLast();
    if (out.size() > most)
        out.resize(std::max(0, most));
    return out;
}

QVector<DependenceFact> dependence_facts(const QVector<Partner>& now, const QVector<Partner>& before) {
    using Kind = DependenceFact::Kind;
    QVector<DependenceFact> out;
    const auto say = [&out](Kind kind, double weight, const QString& name, double a, double b = kNoTrade) {
        out.append(DependenceFact{kind, weight, name, a, b});
    };
    const Concentration sells = concentration(now, Direction::Exports);
    const Concentration buys = concentration(now, Direction::Imports);

    // One statement per direction: the largest partner when it is that large, else the whole picture.
    const auto one_way = [&say](const Concentration& c, Kind hang, Kind few) {
        if (c.partners == 0)
            return;
        if (c.first >= 0.25)
            say(hang, 9 + c.first, c.leader, c.first);
        else if (c.equal_partners() < 12)
            say(few, 7, c.leader, c.equal_partners(), c.five);
    };
    one_way(sells, Kind::ExportsHang, Kind::FewCustomers);
    one_way(buys, Kind::ImportsHang, Kind::FewSuppliers);
    if (sells.equal_partners() >= 12 && buys.equal_partners() >= 12)
        say(Kind::WellSpread, 6, QString(), sells.equal_partners(), buys.equal_partners());
    if (sells.partners > 1 && buys.partners > 1 && sells.leader == buys.leader)
        say(Kind::BothWays, 8, sells.leader, sells.first, buys.first);

    double deficits = 0;
    const Partner* deepest = nullptr;
    for (const Partner& p : now) {
        if (!(p.balance() < 0))
            continue;
        deficits -= p.balance();
        if (!deepest || p.balance() < deepest->balance())
            deepest = &p;
    }
    if (deepest && -deepest->balance() >= 0.2 * deficits)
        say(Kind::DeficitWith, 6.5, deepest->name, -deepest->balance() / deficits, deepest->balance());

    if (!before.isEmpty()) {
        const Concentration was = concentration(before, Direction::Exports);
        const double moved = sells.five - was.five;
        if (std::abs(moved) >= 0.01)
            say(moved > 0 ? Kind::MoreDependent : Kind::LessDependent, 7.5, QString(), sells.five, was.five);
        const QVector<Change> changes = largest_changes(now, before, static_cast<int>(now.size() + before.size()));
        const auto up = std::find_if(changes.cbegin(), changes.cend(), [](const Change& c) { return c.delta() > 0; });
        const auto down = std::find_if(changes.cbegin(), changes.cend(), [](const Change& c) { return c.delta() < 0; });
        if (up != changes.cend())
            say(Kind::GrewMost, 5.5, up->name, up->delta(), up->percent());
        if (down != changes.cend())
            say(Kind::FellMost, 5.4, down->name, down->delta(), down->percent());
    }
    std::stable_sort(out.begin(), out.end(),
                     [](const DependenceFact& x, const DependenceFact& y) { return x.weight > y.weight; });
    return out;
}

} // namespace fincept::services::trade_flows
