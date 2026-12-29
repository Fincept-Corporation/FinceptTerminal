// src/screens/economics/panels/EconComparable.h
// What of an economics result can be put side by side (PeerComparison): the countries of a table, or its
// columns where they share a unit. Sources send three shapes:
//
//   a row per country and period   {country, year, value}            ILO, Our World in Data, WTO, ADB
//   a row per country              {country, "2024", "2025", ...}    IMF, "All Countries"
//   a column per series            {date, A, B, C}                   BIS, Eurostat, OECD: the chart's lines
//
// Rows that hold two figures for one country and period differ in something else (sex, product): nothing is
// compared then, rather than one of them picked. The same goes for figures in different units.
//
// QtCore only; any thread (the results view calls it on its worker, after analyse()). Unit-tested by
// tests/tst_econ_comparable.cpp.
#pragma once

#include "screens/economics/panels/EconTableAnalysis.h"
#include "services/analytics/PeerComparison.h"

#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>

namespace fincept::screens::econ_table {

/// `series` is empty when there is nothing to compare, else it holds three or more.
struct Comparable : services::analytics::PeerList {
    QStringList ids{}; ///< what the source calls each of them: a code ("DEU") or the name
};

/// The English name of the country with an ISO code of two or three letters; empty for any other text.
using CountryOfCode = std::function<QString(const QString& code)>;

/// `table` is the payload `a` was made from: {rows, title, order, keep, meta} and, where the panel shows
/// fewer periods than the source sent, "history" (yearly_history()).
Comparable comparable(const QJsonObject& table, const Analysis& a, const CountryOfCode& country_of_code);

/// {"DEU": {"1980": 1.3, "1981": 0.1}, ...} in short: {"from": 1980, "values": {"DEU": [1.3, 0.1], ...}}.
QJsonObject yearly_history(const QJsonObject& by_country);

} // namespace fincept::screens::econ_table
