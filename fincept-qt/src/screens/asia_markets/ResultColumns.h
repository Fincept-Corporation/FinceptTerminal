#pragma once
// ResultColumns — what the header of an AkShare column says about the numbers below it: a code or a date,
// a move (signed, in the gain / loss colour) or any other figure.
//
// The headers are those of the akshare functions, Chinese for the most part. A per cent sign says nothing:
// 涨跌幅 is a price change and 资产负债率 a debt ratio. Neither does a single character: 近1年 is a one-year
// return, 最小变动价位 a tick size, 同比指数 an index with a year ago = 100.
//
// Header-only, Qt Core only; unit-tested by tests/tst_macro_rules.cpp.

#include <QJsonValue>
#include <QRegularExpression>
#include <QString>

namespace fincept::screens::asia_links {

enum class ColumnKind {
    Figure,       ///< a number without a direction: a price, a ratio, a margin
    Label,        ///< a code, a rank, a date: printed without grouping
    Move,         ///< a change, a growth rate, a return over a period, a net flow
    MoveIfSigned, ///< a change some tables give as a bare amount beside a "bought / sold" column: a move
                  ///< only where the column holds negative numbers as well
};

inline ColumnKind column_kind(const QString& header) {
    using RE = QRegularExpression;
    static const RE kRank(QStringLiteral("排名$|排名百分比$|^名次"));
    // 7日年化收益率 and 变化-1日 end in a number of days, 除息日 in a date; 时间价值 is an option's time value.
    static const RE kLabel(QStringLiteral("代码|编码|序号|编号|日期|时间(?!价值)|报告期|统计期|年份|年度$|^年$|"
                                          "月份|季度$|(?<!\\d)日$"));
    static const RE kLatinLabel(QStringLiteral("(?:^|_)(?:id|no|rank)$|^year\\d*$|[a-z]_year$|"
                                               "(?:code|symbol|date|time|timestamp)$"));
    // Words of a move that mean something else here: price limits, tick sizes, holdings before and after a
    // change, indices, money raised, names and reasons.
    static const RE kNoMove(QStringLiteral("停板|最小变动|变动[前后人]|变动信息|变动均价|变动平均价格|"
                                           "(?:同比|环比)指数|募集|原因|最大股|是否"));
    static const RE kMove(
        QStringLiteral("涨跌|涨幅|跌幅|涨速|增长|年增率|同比|环比|净流入|净买|净占比|"
                       "^近(?:\\d+|[一二三四五六半]+)(?:周|月|年|个月)$|^(?:今年|成立)(?:以)?来|"
                       "YoY|MoM|QoQ|累计收益率|^\\d+个月收益率$|^\\d{4}年收益率$|^上榜后\\d+[日天]$"));
    static const RE kLatinMove(
        QStringLiteral("(?<!ex)(?<!min_)change|chg|growth|(?:^|[^a-z])(?:yoy|mom|qoq|wow|ytd)(?:[^a-z]|$)"));
    static const RE kPerhaps(QStringLiteral("变动|变化|增减|增幅|调整幅度|净额|日增"));
    static const RE kCamel(QStringLiteral("([a-z0-9])([A-Z])"));

    const QString name = header.trimmed();
    QString latin = name;
    latin = latin.replace(kCamel, QStringLiteral("\\1_\\2")).toLower();
    if (kRank.match(name).hasMatch() || kLatinLabel.match(latin).hasMatch())
        return ColumnKind::Label;
    const bool label = kLabel.match(name).hasMatch();
    if (kNoMove.match(name).hasMatch())
        return label ? ColumnKind::Label : ColumnKind::Figure;
    if (kMove.match(name).hasMatch() || kLatinMove.match(latin).hasMatch())
        return ColumnKind::Move;
    if (label)
        return ColumnKind::Label;
    return kPerhaps.match(name).hasMatch() ? ColumnKind::MoveIfSigned : ColumnKind::Figure;
}

/// The number in a cell: a JSON number, or text that is one, also with a per cent sign or a Chinese unit
/// (several tables carry "12.5", "-3.20%" or "1.24亿"). False for anything else.
inline bool cell_number(const QJsonValue& v, double* out) {
    if (v.isDouble()) {
        *out = v.toDouble();
        return true;
    }
    if (!v.isString())
        return false;
    QString s = v.toString().trimmed();
    double unit = 1.0;
    if (s.endsWith(QLatin1Char('%'))) {
        s.chop(1);
    } else {
        if (s.endsWith(QChar(0x4EBF))) { // 亿
            unit = 1e8;
            s.chop(1);
        }
        if (s.endsWith(QChar(0x4E07))) { // 万, also in 万亿
            unit *= 1e4;
            s.chop(1);
        }
    }
    bool ok = false;
    const double d = s.trimmed().toDouble(&ok);
    if (ok)
        *out = d * unit;
    return ok;
}

/// True when `rows` (JSON objects) hold a negative number under `column`.
template <class Rows>
bool has_negative(const Rows& rows, const QString& column) {
    for (const auto& row : rows) {
        double d = 0;
        if (cell_number(row.value(column), &d) && d < 0)
            return true;
    }
    return false;
}

} // namespace fincept::screens::asia_links
