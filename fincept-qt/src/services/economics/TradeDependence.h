#pragma once
// TradeDependence — how much of a country's goods trade hangs on few partners: the share of the
// largest ones, the concentration index as a number of equal partners, who matters as a customer and
// who as a supplier, where the deficit comes from, and what changed since the year before.
//
// Pure (Qt Core only), unit-tested by tests/tst_trade_dependence.cpp. Units: values in USD MILLIONS;
// shares as fractions of the trade with the partners given (a caller that leaves some out gets the
// shares of what is left); NaN = no answer.

#include <QString>
#include <QVector>

#include <limits>

namespace fincept::services::trade_flows {

inline constexpr double kNoTrade = std::numeric_limits<double>::quiet_NaN();

/// One partner of the reporting country, one year.
struct Partner {
    QString name{};
    QString code{};
    double imports = 0; ///< the country's purchases from it
    double exports = 0; ///< the country's sales to it
    double total() const { return imports + exports; }
    double balance() const { return exports - imports; }
};

enum class Direction { Exports, Imports };

struct Concentration {
    double total = 0;
    int partners = 0; ///< with trade in this direction
    QString leader{};
    double first = kNoTrade; ///< share of the largest
    double five = kNoTrade;  ///< share of the five largest
    /// Herfindahl-Hirschman index: the sum of the squared shares. 1 = one partner, 1/n = n equal ones.
    double index = kNoTrade;
    int for_80 = 0;          ///< the fewest partners that make up 80 %
    QVector<double> adds_up; ///< share of the 1, 2, 3 … largest
    /// The same concentration as this many partners of equal size.
    double equal_partners() const { return index > 0 ? 1 / index : kNoTrade; }
};
Concentration concentration(const QVector<Partner>& partners, Direction direction);

/// The largest surpluses and deficits, largest surplus first and largest deficit last: half of `most`
/// from each side, more from one where the other has fewer. Partners in balance are left out.
QVector<Partner> largest_balances(QVector<Partner> partners, int most);

/// A partner's trade in both years; one that was not there before (or is no more) counts from zero.
struct Change {
    QString name{};
    QString code{};
    double before = 0;
    double after = 0;
    double delta() const { return after - before; }
    /// NaN from nothing.
    double percent() const { return before > 0 ? (after / before - 1) * 100 : kNoTrade; }
};
/// The largest changes of the total trade by size, up or down, at most `most`.
QVector<Change> largest_changes(const QVector<Partner>& now, const QVector<Partner>& before, int most);

struct DependenceFact {
    enum class Kind {
        ExportsHang,  ///< name takes a (share) of the exports, a quarter or more
        ImportsHang,  ///< name supplies a (share) of the imports, a quarter or more
        BothWays,     ///< name is the largest customer and the largest supplier
        FewCustomers, ///< exports as if to a equal partners; b = share of five
        FewSuppliers,
        WellSpread,    ///< both directions like 12 equal partners and more; a, b = the two numbers
        DeficitWith,   ///< name causes a (share) of the sum of all deficits
        MoreDependent, ///< share of the five largest customers: a now, b before
        LessDependent,
        GrewMost, ///< name; a = change of the total trade, USD millions; b = percent
        FellMost,
    };
    Kind kind = Kind::WellSpread;
    double weight = 0;
    QString name{};
    double a = kNoTrade;
    double b = kNoTrade;
};
/// `before` may be empty: the year before is not loaded. Heaviest first.
QVector<DependenceFact> dependence_facts(const QVector<Partner>& now, const QVector<Partner>& before);

} // namespace fincept::services::trade_flows
