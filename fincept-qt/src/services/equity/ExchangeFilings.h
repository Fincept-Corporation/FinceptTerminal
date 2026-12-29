// src/services/equity/ExchangeFilings.h
//
// What a company published at its own exchange, read from the answer of
// scripts/exchange_filings.py latest. Qt Core only (tests/tst_exchange_filings.cpp).
#pragma once

#include <QDateTime>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QVector>

namespace fincept::services::equity {

struct ExchangeFiling {
    QDateTime at;          ///< with the exchange's distance to UTC; invalid when the source gave no date
    bool has_time = false; ///< false: the source gives the day alone
    QString type;          ///< one of exchange_filing_types()
    QString title;
    QString form; ///< the source's own name of the kind; often empty
    QString url;  ///< the document; empty when there is no web address
};

struct ExchangeFilings {
    bool ok = false;
    QString symbol;
    QString company;
    QString source; ///< the exchange or register ("HKEXnews")
    QString source_url;
    QDateTime fetched_at;
    QVector<ExchangeFiling> rows; ///< in the order of the source
    QStringList notes;
    QString message; ///< not ok: why there is no list
    QString link;    ///< not ok: the page where a person can read the filings
};

/// Every type a row can have, in the order a filter shows them.
inline const QStringList& exchange_filing_types() {
    static const QStringList kTypes = {
        QStringLiteral("results"),  QStringLiteral("annual_report"), QStringLiteral("interim_report"),
        QStringLiteral("dividend"), QStringLiteral("meeting"),       QStringLiteral("insider"),
        QStringLiteral("buyback"),  QStringLiteral("capital"),       QStringLiteral("merger"),
        QStringLiteral("halt"),     QStringLiteral("other")};
    return kTypes;
}

/// `text` when it is a http or https address with a host, else empty: nothing else may reach the browser.
inline QString exchange_filing_link(const QString& text) {
    const QUrl url(text.trimmed());
    const bool web = url.scheme() == QLatin1String("https") || url.scheme() == QLatin1String("http");
    return url.isValid() && web && !url.host().isEmpty() ? url.toString(QUrl::FullyEncoded) : QString();
}

inline ExchangeFilings parse_exchange_filings(const QJsonObject& answer) {
    const auto text = [](const QJsonObject& o, const char* key) {
        return o.value(QLatin1String(key)).toString().simplified();
    };
    const auto address = [](const QJsonObject& o, const char* key) {
        return exchange_filing_link(o.value(QLatin1String(key)).toString());
    };
    ExchangeFilings out;
    out.ok = answer.value(QLatin1String("ok")).toBool();
    out.symbol = text(answer, "symbol");
    out.company = text(answer, "company");
    out.source = text(answer, "source");
    out.source_url = address(answer, "source_url");
    out.fetched_at = QDateTime::fromString(text(answer, "fetched_at"), Qt::ISODate);
    out.message = text(answer, "message");
    out.link = address(answer, "link");
    for (const QJsonValue& v : answer.value(QLatin1String("notes")).toArray())
        if (const QString note = v.toString().simplified(); !note.isEmpty())
            out.notes << note;
    if (!out.ok)
        return out;
    for (const QJsonValue& v : answer.value(QLatin1String("rows")).toArray()) {
        const QJsonObject o = v.toObject();
        ExchangeFiling row;
        row.title = text(o, "title");
        if (row.title.isEmpty())
            continue;
        const QString date = text(o, "date");
        row.at = QDateTime::fromString(date, Qt::ISODate);
        row.has_time = row.at.isValid() && date.contains(QLatin1Char('T'));
        const QString type = text(o, "type").toLower();
        row.type = exchange_filing_types().contains(type) ? type : QStringLiteral("other");
        row.form = text(o, "form");
        row.url = address(o, "url");
        out.rows.append(row);
    }
    return out;
}

} // namespace fincept::services::equity
