// src/services/equity/FilingCompare.h
//
// Which earlier filing one is compared with, over the "reports" list of
// fincept_mcp/edgar/main.py research_filings. Qt Core only (tests/tst_filing_compare.cpp).
#pragma once

#include <QDate>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include <cstdlib>

namespace fincept::services::equity {

/// The report of the same kind about the same period one year before the one at `url`: a 10-Q is
/// compared with last year's quarter, not with the quarter before it. Empty when there is none
/// (the first annual report, a filing of another kind).
inline QJsonObject year_before(const QJsonArray& reports, const QString& url) {
    const auto family = [](const QJsonObject& r) {
        const QString form = r.value(QLatin1String("form")).toString();
        return form == QLatin1String("10-K405") ? QStringLiteral("10-K") : form; // the 10-K's name until 2002
    };
    const auto day = [](const QJsonObject& r) {
        const QDate period = QDate::fromString(r.value(QLatin1String("period")).toString(), Qt::ISODate);
        return period.isValid() ? period : QDate::fromString(r.value(QLatin1String("filed")).toString(), Qt::ISODate);
    };
    QJsonObject current;
    for (const QJsonValue& v : reports)
        if (v.toObject().value(QLatin1String("url")).toString() == url)
            current = v.toObject();
    const QDate at = day(current);
    if (url.isEmpty() || !at.isValid())
        return {};
    // Fiscal years end on a weekday, or move with a merger; annual meetings move by weeks.
    const qint64 slack = family(current) == QLatin1String("DEF 14A") ? 90 : 45;
    QJsonObject best;
    qint64 nearest = slack + 1;
    for (const QJsonValue& v : reports) {
        const QJsonObject r = v.toObject();
        if (family(r) != family(current) || r.value(QLatin1String("url")).toString() == url || !day(r).isValid())
            continue;
        const qint64 off = std::llabs(day(r).daysTo(at.addYears(-1)));
        if (off < nearest) {
            nearest = off;
            best = r;
        }
    }
    return best;
}

} // namespace fincept::services::equity
