// src/screens/economics/panels/FredGroupAnswer.h
// The FRED Analytics groups (yield curve, financial stress, sentiment, PCE) as one table: a column per
// series, named and with its unit, and the one the group is called after.
//
// The answer holds {"<group>": {"<key>": {"title", "units", "frequency", "seasonal_adjustment",
// "observations": [{"date", "value"}]}}}; a series that failed has "error" instead of observations.
// QtCore only and free of widgets: the panel runs it on a worker, tst_fred_group_answer without a window.
#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QPair>
#include <QSet>
#include <QString>
#include <QStringList>

#include <utility>

namespace fincept::screens::fred_groups {

struct Answer {
    QJsonArray rows;           ///< one per date, oldest first
    QStringList order;         ///< date, the headline series, then the group's own order
    QString value_column;      ///< the headline series, as shown; empty: it did not come
    QStringList chart_columns; ///< drawn together (same unit), as shown
    QString units;             ///< of the headline series, as are the next two
    QString frequency;
    QString seasonal_adj;
    bool mixed_units = false;
    int percent = -1;    ///< econ_table::Meta::percent
    QStringList missing; ///< series that did not come, in words
};

/// What is known about a group: its series in the order to show them, the first being the headline.
struct Group {
    QList<QPair<QString, QString>> series; ///< key in the answer, name
    QStringList drawn;                     ///< keys drawn together; empty: the headline alone
    int percent = -1;
};

inline Group group_of(const QString& command) {
    if (command == QLatin1String("yield_curve"))
        return {{{"10y", "10 years"},
                 {"1m", "1 month"},
                 {"3m", "3 months"},
                 {"6m", "6 months"},
                 {"1y", "1 year"},
                 {"2y", "2 years"},
                 {"3y", "3 years"},
                 {"5y", "5 years"},
                 {"7y", "7 years"},
                 {"20y", "20 years"},
                 {"30y", "30 years"},
                 {"10y_2y_spread", "10 years minus 2 years"},
                 {"10y_3m_spread", "10 years minus 3 months"}},
                {"3m", "2y", "10y", "30y"},
                1};
    if (command == QLatin1String("stress")) // around zero, so they move by points; the VIX is on another scale
        return {{{"stlfsi", "St. Louis Fed stress index"},
                 {"kansas_city_fsi", "Kansas City Fed stress index"},
                 {"nfci", "Chicago Fed financial conditions"},
                 {"anfci", "Chicago Fed financial conditions, adjusted"},
                 {"vix", "VIX"}},
                {"stlfsi", "kansas_city_fsi", "nfci", "anfci"},
                2};
    if (command == QLatin1String("sentiment"))
        return {{{"umich_sentiment", "University of Michigan sentiment"},
                 {"oecd_consumer_confidence", "OECD consumer confidence"}},
                {},
                2};
    if (command == QLatin1String("pce"))
        return {{{"pce_price_index", "PCE price index"},
                 {"core_pce_price_index", "Core PCE price index"},
                 {"pce_goods", "PCE prices, goods"},
                 {"pce_services", "PCE prices, services"},
                 {"pce_food", "PCE prices, food"},
                 {"pce_energy", "PCE prices, energy"},
                 {"core_cpi_index", "Core CPI"},
                 {"pce", "Consumer spending"}},
                {"pce_price_index", "core_pce_price_index"},
                0};
    return {};
}

inline Answer shape(const QString& command, const QJsonObject& data) {
    // Every series of the answer, whichever group it sits in ("yield_curve" comes with "spreads").
    QMap<QString, QJsonObject> bodies;
    for (auto g = data.begin(); g != data.end(); ++g) {
        const QJsonObject members = g.value().toObject(); // scalars and lists convert to an empty object
        for (auto m = members.begin(); m != members.end(); ++m)
            if (const QJsonObject body = m.value().toObject(); !body.isEmpty())
                bodies.insert(m.key(), body);
    }
    const Group known = group_of(command);
    QList<QPair<QString, QString>> series;
    for (const auto& s : known.series)
        if (bodies.contains(s.first))
            series.append(s);
    for (auto b = bodies.cbegin(); b != bodies.cend(); ++b) { // one the list above does not know
        bool listed = false;
        for (const auto& s : known.series)
            listed = listed || s.first == b.key();
        if (!listed)
            series.append({b.key(), b.value().value(QStringLiteral("title")).toString(b.key())});
    }

    Answer a;
    a.percent = known.percent;
    QSet<QString> units;
    for (const auto& s : series)
        if (bodies.value(s.first).contains(QStringLiteral("observations")))
            units.insert(bodies.value(s.first).value(QStringLiteral("units")).toString());
    a.mixed_units = units.size() > 1;

    a.order << QStringLiteral("date");
    QMap<QString, QJsonObject> by_date;
    QMap<QString, QString> column_of;
    for (const auto& s : series) {
        const QJsonObject body = bodies.value(s.first);
        const QJsonArray observations = body.value(QStringLiteral("observations")).toArray();
        const QString unit = body.value(QStringLiteral("units")).toString();
        if (observations.isEmpty()) {
            a.missing << s.second;
            continue;
        }
        const QString column =
            a.mixed_units && !unit.isEmpty() ? QStringLiteral("%1 (%2)").arg(s.second, unit) : s.second;
        column_of.insert(s.first, column);
        a.order << column;
        for (const auto& ov : observations) {
            const QJsonObject o = ov.toObject();
            const QString date = o.value(QStringLiteral("date")).toString();
            if (date.isEmpty() || !o.value(QStringLiteral("value")).isDouble())
                continue;
            QJsonObject& row = by_date[date];
            row.insert(QStringLiteral("date"), date);
            row.insert(column, o.value(QStringLiteral("value")));
        }
    }
    for (const auto& row : std::as_const(by_date))
        a.rows.append(row);

    if (!known.series.isEmpty()) {
        const QString headline = known.series.first().first;
        a.value_column = column_of.value(headline);
        const QJsonObject body = bodies.value(headline);
        a.units = body.value(QStringLiteral("units")).toString();
        a.frequency = body.value(QStringLiteral("frequency")).toString();
        a.seasonal_adj = body.value(QStringLiteral("seasonal_adjustment")).toString();
    }
    for (const auto& key : known.drawn)
        if (column_of.contains(key))
            a.chart_columns << column_of.value(key);
    return a;
}

} // namespace fincept::screens::fred_groups
