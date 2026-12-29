#include "screens/asia_markets/AsiaDatedSeries.h"

#include "screens/economics/panels/EconTableAnalysis.h"
#include "services/akshare/AkSnapshot.h"

#include <QDateTime>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QTimeZone>

#include <algorithm>
#include <cmath>

namespace fincept::screens::asia_links {

namespace an = fincept::services::analytics;

namespace {

constexpr int kAdsMinDates = 8;
constexpr qsizetype kAdsMaxSeries = 12;

bool ads_has(const QString& text, std::initializer_list<const char*> parts) {
    for (const char* p : parts) {
        if (text.contains(QString::fromUtf8(p), Qt::CaseInsensitive))
            return true;
    }
    return false;
}

bool ads_is(const QString& text, std::initializer_list<const char*> names) {
    for (const char* n : names) {
        if (text.compare(QString::fromUtf8(n), Qt::CaseInsensitive) == 0)
            return true;
    }
    return false;
}

/// The date of an observation, not a property of the row ("上市日期", "公告日期").
bool ads_is_date_header(const QString& header) {
    return ads_is(header.trimmed(),
                  {"日期",     "时间",     "月份",     "季度",     "年份",     "年度",         "年",
                   "统计时间", "统计日期", "统计年度", "净值日期", "交易日期", "信用交易日期", "数据日期",
                   "截止日期", "报告期",   "适用日期", "交易时间", "查询日期", "日期时间",     "date",
                   "month",    "year",     "quarter",  "time",     "datetime", "trade_date",   "report_date"});
}

/// The unit a header names in brackets: "成交额(亿元)" -> "亿元".
QString ads_unit(const QString& header) {
    static const QRegularExpression kUnit(QStringLiteral("[(\\x{FF08}]([^)\\x{FF09}]+)[)\\x{FF09}]"));
    const QRegularExpressionMatch m = kUnit.match(header);
    return m.hasMatch() ? m.captured(1).trimmed() : QString();
}

} // namespace

QDate table_date(const QJsonValue& cell) {
    if (cell.isDouble()) {
        const double d = cell.toDouble();
        if (d != std::floor(d))
            return {}; // 2015.1 may be January or October
        if (d > 1e11 && d < 1e14)
            return QDateTime::fromMSecsSinceEpoch(static_cast<qint64>(d), QTimeZone::utc()).date();
        return table_date(QString::number(static_cast<qint64>(d)));
    }
    const QString s = cell.toString().trimmed();
    static const QRegularExpression kDigits(QStringLiteral("^\\d+$"));
    if (kDigits.match(s).hasMatch()) {
        if (s.size() == 8)
            return QDate::fromString(s, QStringLiteral("yyyyMMdd"));
        if (s.size() == 6)
            return QDate::fromString(s + QStringLiteral("01"), QStringLiteral("yyyyMMdd"));
        if (s.size() != 4)
            return {};
    }
    return econ_table::parse_period(s).date;
}

an::SeriesKind series_kind(const QString& text) {
    if (ads_has(text, {"PMI", "经理", "景气", "信心"}))
        return an::SeriesKind::Points;
    // An exchange rate and a ratio are no percentages.
    if (ads_has(text, {"汇率", "比率", "量比"}))
        return an::SeriesKind::Level;
    if (ads_has(text,
                {"%", "率", "同比", "环比", "涨跌幅", "涨幅", "增速", "增长", "占比", "percent", "pct", "yoy", "mom"}))
        return an::SeriesKind::Percent;
    return an::SeriesKind::Level;
}

QVector<an::ContextSeries> dated_series(const QJsonArray& rows, const QStringList& columns) {
    QVector<an::ContextSeries> out;
    if (rows.size() < kAdsMinDates)
        return out;
    int date_column = -1;
    for (int c = 0; c < columns.size() && date_column < 0; ++c) {
        if (ads_is_date_header(columns.at(c)))
            date_column = c;
    }
    if (date_column < 0)
        return out;

    QVector<double> x(rows.size(), an::kNoStat);
    QSet<qint64> days;
    qsizetype dated = 0;
    for (int i = 0; i < rows.size(); ++i) {
        const QDate d = table_date(rows.at(i).toObject().value(columns.at(date_column)));
        if (!d.isValid())
            continue;
        ++dated;
        days.insert(d.toJulianDay());
        x[i] = an::series_ms(d);
    }
    // One row per date, but for a few corrections: otherwise the table lists many things a day.
    if (days.size() < kAdsMinDates || dated * 5 < rows.size() * 4 || double(days.size()) < 0.98 * double(dated))
        return out;

    // What the table is about, when every row says the same ("商品": "中国CPI年率报告").
    QString about;
    for (const QString& column : columns) {
        if (!ads_is(column.trimmed(), {"商品", "名称", "指标", "项目", "股票名称", "基金名称", "name", "report_name"}))
            continue;
        const QString first = rows.first().toObject().value(column).toString().trimmed();
        const bool same = std::all_of(rows.begin(), rows.end(), [&](const QJsonValue& r) {
            return r.toObject().value(column).toString().trimmed() == first;
        });
        if (same && !first.isEmpty()) {
            about = first;
            break;
        }
    }

    for (int c = 0; c < columns.size() && out.size() < 2 * kAdsMaxSeries; ++c) {
        const QString& header = columns.at(c);
        if (c == date_column || ads_is_date_header(header) ||
            ads_has(header, {"代码", "序号", "编号", "预测值", "前值", "code", "symbol"}) ||
            ads_is(header, {"id", "index"}))
            continue;
        an::ContextSeries s;
        s.points.reserve(rows.size());
        qsizetype texts = 0;
        for (int i = 0; i < rows.size(); ++i) {
            const QJsonValue cell = rows.at(i).toObject().value(header);
            const double v = services::akshare::snapshot_number(cell);
            if (std::isfinite(v) && std::isfinite(x.at(i)))
                s.points.append({x.at(i), v});
            else if (cell.isString() && cell.toString().trimmed().size() > 1)
                ++texts;
        }
        if (s.points.size() < kAdsMinDates || texts * 5 > rows.size())
            continue;
        const auto [lo, hi] = std::minmax_element(s.points.cbegin(), s.points.cend(),
                                                  [](const QPointF& a, const QPointF& b) { return a.y() < b.y(); });
        if (lo->y() == hi->y())
            continue; // a constant tells nothing
        const bool plain = ads_is(header, {"今值", "现值", "最新值", "value", "值"});
        s.id = header;
        s.name = about.isEmpty() ? header : plain ? about : QStringLiteral("%1 · %2").arg(about, header);
        s.unit = ads_unit(header);
        s.kind = series_kind(s.name);
        out.append(s);
    }
    // The figure the table is about comes first; otherwise the table's own order.
    std::stable_partition(out.begin(), out.end(), [](const an::ContextSeries& s) {
        return ads_is(s.id, {"今值", "现值", "最新值", "收盘", "收盘价", "收盘指数", "单位净值", "close", "value"});
    });
    if (out.size() > kAdsMaxSeries)
        out.resize(kAdsMaxSeries);
    return out;
}

} // namespace fincept::screens::asia_links
