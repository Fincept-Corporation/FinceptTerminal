#pragma once
// CountryMacro — the economy of one country from official sources, as scripts/country_macro.py
// answers: ten indicators with their history, and the government yield curve. Qt Core only.

#include <QDate>
#include <QHash>
#include <QJsonObject>
#include <QPair>
#include <QPointF>
#include <QString>
#include <QStringList>
#include <QVector>

#include <optional>

namespace fincept::services::country_macro {

struct Indicator {
    QString id;   ///< "policy_rate"; see indicator_ids()
    QString name; ///< the source's own name ("BI-Rate")
    QString unit; ///< "%"
    QString source;
    QString note;
    QString frequency; ///< D, M, Q or A
    double value = 0;
    QDate date;                     ///< day, or end of the period
    std::optional<double> previous; ///< the period before; of a policy rate: before the last change
    QDate previous_date;
    QVector<QPair<QDate, double>> history; ///< oldest first
};

struct Snapshot {
    QString country; ///< ISO alpha-2
    QVector<Indicator> indicators;
    QHash<QString, QString> missing; ///< id -> why, in English
    const Indicator* find(const QString& id) const;
};
Snapshot read_snapshot(const QJsonObject& answer);

struct Curve {
    QDate date;
    QVector<QPointF> now; ///< (years, percent), short end first
    QVector<QPointF> month_ago;
    QVector<QPointF> year_ago;
    QString source;
    QString note;
    QString problem; ///< why there is none
    /// The yield at `years`; nullopt without a point there.
    std::optional<double> at(double years) const;
};
Curve read_curve(const QJsonObject& answer);

/// Every indicator the script knows, in display order.
const QStringList& indicator_ids();
/// "Policy rate", translated.
QString indicator_title(const QString& id);

} // namespace fincept::services::country_macro
