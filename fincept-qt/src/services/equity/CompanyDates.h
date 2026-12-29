// src/services/equity/CompanyDates.h
//
// The next days of one company that its shareholders wait for: the earnings report, the
// ex-dividend day and the dividend payment (topic calendar:company:<symbol>, produced by
// CompanyDatesService). Pure; unit-tested in tests/tst_names_calendar.cpp.
#pragma once

#include <QDate>
#include <QJsonArray>
#include <QJsonObject>
#include <QMetaType>
#include <QString>
#include <QStringList>
#include <QVector>

#include <limits>

namespace fincept::services::equity {

struct CompanyDates {
    enum class Dividends {
        None,       ///< pays no dividend
        Known,      ///< the days below are what the source has
        Pending,    ///< not asked for yet
        Failed,     ///< asked for without an answer
        NotCovered, ///< a fund: the source gives no days for it
    };

    QString symbol;
    QString name;
    QString type;                    ///< "EQUITY", "ETF", …
    QDate earnings;                  ///< calendar day at the exchange; invalid = none known
    QDate earnings_end;              ///< last possible day while the source gives a window
    bool earnings_estimated = false; ///< not confirmed by the company
    QDate ex_dividend;               ///< days that have passed are not given
    QDate dividend_paid;
    double dividend_yield_pct = std::numeric_limits<double>::quiet_NaN();
    Dividends dividends = Dividends::None;
};

struct CompanyDatesAnswer {
    QVector<CompanyDates> rows;
    QStringList unknown; ///< symbols the source has no quote for
};

inline QString company_dates_topic(const QString& symbol) {
    return QStringLiteral("calendar:company:") + symbol;
}

/// The answer of `equity_research_data.py dates`.
inline CompanyDatesAnswer parse_company_dates(const QJsonObject& answer) {
    CompanyDatesAnswer out;
    const auto day = [](const QJsonObject& o, const char* key) {
        return QDate::fromString(o.value(QLatin1String(key)).toString(), Qt::ISODate);
    };
    for (const auto& v : answer.value(QLatin1String("rows")).toArray()) {
        const QJsonObject o = v.toObject();
        CompanyDates d;
        d.symbol = o.value(QLatin1String("symbol")).toString();
        if (d.symbol.isEmpty())
            continue;
        d.name = o.value(QLatin1String("name")).toString();
        d.type = o.value(QLatin1String("type")).toString();
        d.earnings = day(o, "earnings_date");
        d.earnings_end = day(o, "earnings_end");
        d.earnings_estimated = o.value(QLatin1String("earnings_estimated")).toBool();
        d.ex_dividend = day(o, "ex_dividend_date");
        d.dividend_paid = day(o, "dividend_pay_date");
        d.dividend_yield_pct = o.value(QLatin1String("dividend_yield_pct")).toDouble(d.dividend_yield_pct);
        const QString state = o.value(QLatin1String("dividends")).toString();
        d.dividends = state == QLatin1String("known")         ? CompanyDates::Dividends::Known
                      : state == QLatin1String("pending")     ? CompanyDates::Dividends::Pending
                      : state == QLatin1String("not_covered") ? CompanyDates::Dividends::NotCovered
                      : state == QLatin1String("none")        ? CompanyDates::Dividends::None
                                                              : CompanyDates::Dividends::Failed;
        out.rows.append(d);
    }
    for (const auto& v : answer.value(QLatin1String("unknown")).toArray())
        out.unknown.append(v.toString());
    return out;
}

} // namespace fincept::services::equity

Q_DECLARE_METATYPE(fincept::services::equity::CompanyDates)
