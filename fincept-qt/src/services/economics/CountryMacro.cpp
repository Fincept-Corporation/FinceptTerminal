#include "services/economics/CountryMacro.h"

#include <QCoreApplication>
#include <QJsonArray>

#include <algorithm>
#include <cmath>

namespace fincept::services::country_macro {

namespace {

struct CmacTitle {
    const char* id;
    const char* title;
};
const CmacTitle kCmacTitles[] = {
    {"policy_rate", QT_TRANSLATE_NOOP("CountryMacro", "Policy rate")},
    {"cpi_yoy", QT_TRANSLATE_NOOP("CountryMacro", "Inflation")},
    {"core_cpi_yoy", QT_TRANSLATE_NOOP("CountryMacro", "Core inflation")},
    {"gdp_yoy", QT_TRANSLATE_NOOP("CountryMacro", "GDP growth")},
    {"unemployment", QT_TRANSLATE_NOOP("CountryMacro", "Unemployment")},
    {"gov10y", QT_TRANSLATE_NOOP("CountryMacro", "10-year yield")},
    {"gov2y", QT_TRANSLATE_NOOP("CountryMacro", "2-year yield")},
    {"current_account_gdp", QT_TRANSLATE_NOOP("CountryMacro", "Current account, share of GDP")},
    {"public_debt_gdp", QT_TRANSLATE_NOOP("CountryMacro", "Public debt, share of GDP")},
    {"fx_reserves_usd", QT_TRANSLATE_NOOP("CountryMacro", "Currency reserves")},
};

QDate cmac_date(const QJsonValue& v) {
    return QDate::fromString(v.toString().left(10), Qt::ISODate);
}

QVector<QPointF> cmac_points(const QJsonValue& v) {
    QVector<QPointF> out;
    for (const QJsonValue& p : v.toArray()) {
        const double years = p[QLatin1String("years")].toDouble(-1);
        const QJsonValue rate = p[QLatin1String("rate")];
        if (years >= 0 && rate.isDouble())
            out.append(QPointF(years, rate.toDouble()));
    }
    std::sort(out.begin(), out.end(), [](const QPointF& a, const QPointF& b) { return a.x() < b.x(); });
    return out;
}

} // namespace

const Indicator* Snapshot::find(const QString& id) const {
    const auto it =
        std::find_if(indicators.cbegin(), indicators.cend(), [&id](const Indicator& i) { return i.id == id; });
    return it == indicators.cend() ? nullptr : &*it;
}

Snapshot read_snapshot(const QJsonObject& answer) {
    Snapshot s;
    s.country = answer.value(QLatin1String("country")).toString();
    for (const QJsonValue& v : answer.value(QLatin1String("indicators")).toArray()) {
        Indicator i;
        i.id = v[QLatin1String("id")].toString();
        i.name = v[QLatin1String("name")].toString();
        i.unit = v[QLatin1String("unit")].toString();
        i.source = v[QLatin1String("source")].toString();
        i.note = v[QLatin1String("note")].toString();
        i.frequency = v[QLatin1String("frequency")].toString();
        i.date = cmac_date(v[QLatin1String("period")]);
        const QJsonValue value = v[QLatin1String("value")];
        if (i.id.isEmpty() || !value.isDouble() || !i.date.isValid())
            continue;
        i.value = value.toDouble();
        if (const QJsonValue p = v[QLatin1String("previous")]; p.isDouble()) {
            i.previous = p.toDouble();
            i.previous_date = cmac_date(v[QLatin1String("previous_period")]);
        }
        for (const QJsonValue& h : v[QLatin1String("history")].toArray()) {
            const QDate day = cmac_date(h[0]);
            if (day.isValid() && h[1].isDouble())
                i.history.append({day, h[1].toDouble()});
        }
        std::sort(i.history.begin(), i.history.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        s.indicators.append(i);
    }
    for (const QJsonValue& m : answer.value(QLatin1String("missing")).toArray())
        s.missing.insert(m[QLatin1String("id")].toString(), m[QLatin1String("reason")].toString());
    return s;
}

std::optional<double> Curve::at(double years) const {
    for (const QPointF& p : now) {
        if (std::abs(p.x() - years) < 0.02)
            return p.y();
    }
    return std::nullopt;
}

Curve read_curve(const QJsonObject& answer) {
    Curve c;
    c.now = cmac_points(answer.value(QLatin1String("points")));
    c.date = cmac_date(answer.value(QLatin1String("date")));
    c.source = answer.value(QLatin1String("source")).toString();
    c.note = answer.value(QLatin1String("note")).toString();
    c.month_ago = cmac_points(answer.value(QLatin1String("month_ago")).toObject().value(QLatin1String("points")));
    c.year_ago = cmac_points(answer.value(QLatin1String("year_ago")).toObject().value(QLatin1String("points")));
    if (c.now.size() < 2 || !c.date.isValid()) {
        c.now.clear();
        c.problem = answer.value(QLatin1String("message")).toString();
    }
    return c;
}

const QStringList& indicator_ids() {
    static const QStringList ids = [] {
        QStringList out;
        for (const CmacTitle& t : kCmacTitles)
            out << QLatin1String(t.id);
        return out;
    }();
    return ids;
}

QString indicator_title(const QString& id) {
    for (const CmacTitle& t : kCmacTitles) {
        if (id == QLatin1String(t.id))
            return QCoreApplication::translate("CountryMacro", t.title);
    }
    return id;
}

} // namespace fincept::services::country_macro
