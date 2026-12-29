// src/screens/economics/panels/ChinaMacroAnswer.h
// The four tables of China's statistics bureau the AkShare China panel shows, in words: the source names
// its columns in Chinese and mixes index levels, monthly and yearly changes in one table.
//
// QtCore only and free of widgets, so tst_china_macro_answer tests it without a window.
#pragma once

#include "screens/economics/panels/EconTableAnalysis.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

namespace fincept::screens::china_macro {

struct Answer {
    QJsonArray rows;
    QStringList order;         ///< date, the headline column, then the source's own order
    QString value_column;      ///< the headline figure, as shown
    QStringList chart_columns; ///< drawn together when two series belong together
    QString units;             ///< of the headline figure
    int percent = -1;          ///< econ_table::Meta::percent
};

/// The source's column names in words, per command ("cpi", "ppi", "gdp", "pmi").
inline QHash<QString, QString> column_names(const QString& command) {
    QHash<QString, QString> names{{QStringLiteral("月份"), QStringLiteral("date")},
                                  {QStringLiteral("季度"), QStringLiteral("date")}};
    // "当月" 100.6 means 0.6 % more than in the same month of the year before.
    const QString month_index = QStringLiteral("index (same month last year = 100)");
    const QString to_date_index = QStringLiteral("year to date (same period last year = 100)");
    if (command == QLatin1String("cpi")) {
        const QHash<QString, QString> areas{{QStringLiteral("全国"), QStringLiteral("Nationwide")},
                                            {QStringLiteral("城市"), QStringLiteral("Urban")},
                                            {QStringLiteral("农村"), QStringLiteral("Rural")}};
        for (auto a = areas.cbegin(); a != areas.cend(); ++a) {
            names.insert(a.key() + QStringLiteral("-当月"), a.value() + QStringLiteral(", ") + month_index);
            names.insert(a.key() + QStringLiteral("-同比增长"), a.value() + QStringLiteral(", y/y %"));
            names.insert(a.key() + QStringLiteral("-环比增长"), a.value() + QStringLiteral(", m/m %"));
            names.insert(a.key() + QStringLiteral("-累计"), a.value() + QStringLiteral(", ") + to_date_index);
        }
    } else if (command == QLatin1String("ppi")) {
        names.insert(QStringLiteral("当月"), QStringLiteral("PPI, ") + month_index);
        names.insert(QStringLiteral("当月同比增长"), QStringLiteral("PPI, y/y %"));
        names.insert(QStringLiteral("累计"), QStringLiteral("PPI, ") + to_date_index);
    } else if (command == QLatin1String("gdp")) {
        const QHash<QString, QString> parts{{QStringLiteral("国内生产总值"), QStringLiteral("GDP")},
                                            {QStringLiteral("第一产业"), QStringLiteral("Primary industry")},
                                            {QStringLiteral("第二产业"), QStringLiteral("Secondary industry")},
                                            {QStringLiteral("第三产业"), QStringLiteral("Tertiary industry")}};
        for (auto p = parts.cbegin(); p != parts.cend(); ++p) {
            names.insert(p.key() + QStringLiteral("-绝对值"),
                         p.value() + QStringLiteral(", year to date (CNY 100 million)"));
            names.insert(p.key() + QStringLiteral("-同比增长"),
                         p.value() + QStringLiteral(", year to date, real y/y %"));
        }
    } else if (command == QLatin1String("pmi")) {
        const QHash<QString, QString> surveys{{QStringLiteral("制造业"), QStringLiteral("Manufacturing PMI")},
                                              {QStringLiteral("非制造业"), QStringLiteral("Non-manufacturing PMI")}};
        for (auto s = surveys.cbegin(); s != surveys.cend(); ++s) {
            names.insert(s.key() + QStringLiteral("-指数"), s.value());
            // The index against its own value a year before, in per cent of it.
            names.insert(s.key() + QStringLiteral("-同比增长"), s.value() + QStringLiteral(", y/y % of the index"));
        }
    }
    return names;
}

/// "2026年11月份" as "2026-11" and "2026年第1-3季度" (the year up to the third quarter) as "2026-Q3".
inline QString plain_period(const QString& raw) {
    const econ_table::Period p = econ_table::parse_period(raw);
    if (p.gran == econ_table::Gran::Month)
        return p.date.toString(QStringLiteral("yyyy-MM"));
    if (p.gran == econ_table::Gran::Quarter)
        return QStringLiteral("%1-Q%2").arg(p.date.year()).arg((p.date.month() - 1) / 3 + 1);
    return raw;
}

inline Answer shape(const QString& command, const QJsonObject& data) {
    Answer a;
    const QHash<QString, QString> names = column_names(command);
    const auto shown = [&names](const QString& column) { return names.value(column, column); };
    for (const auto& rv : data.value(QStringLiteral("data")).toArray()) {
        const QJsonObject in = rv.toObject();
        QJsonObject out;
        for (auto it = in.begin(); it != in.end(); ++it) {
            const QString column = shown(it.key());
            out.insert(column,
                       column == QLatin1String("date") ? QJsonValue(plain_period(it.value().toString())) : it.value());
        }
        if (!out.isEmpty())
            a.rows.append(out);
    }

    if (command == QLatin1String("pmi")) {
        a.value_column = shown(QStringLiteral("制造业-指数"));
        a.chart_columns = {a.value_column, shown(QStringLiteral("非制造业-指数"))};
        a.units = QStringLiteral("Index, 50 = no change from the month before");
        a.percent = 2;
    } else {
        a.value_column = shown(command == QLatin1String("cpi")   ? QStringLiteral("全国-同比增长")
                               : command == QLatin1String("ppi") ? QStringLiteral("当月同比增长")
                                                                 : QStringLiteral("国内生产总值-同比增长"));
        a.units = QStringLiteral("Percent");
        a.percent = 1;
    }

    a.order << QStringLiteral("date") << a.value_column;
    for (const auto& c : a.chart_columns)
        if (!a.order.contains(c))
            a.order << c;
    for (const auto& c : data.value(QStringLiteral("columns")).toArray())
        if (const QString column = shown(c.toString()); !a.order.contains(column))
            a.order << column;
    return a;
}

} // namespace fincept::screens::china_macro
