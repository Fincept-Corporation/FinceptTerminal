#pragma once
// ResultPresentation — a node's output as text and as a line, without widgets: what the run log
// prints for each value, and which line is worth drawing above a list of rows. The units come from
// services/workflow/OutputUnits.h.

#include "services/workflow/OutputUnits.h"
#include "ui/formatting/DateFormat.h"
#include "ui/formatting/NumberFormat.h"

#include <QCoreApplication>
#include <QDate>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QMap>
#include <QPointF>
#include <QString>
#include <QStringList>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <limits>

namespace fincept::workflow {

/// What a row says about its own prices: the instrument they are of, and the price now.
struct ResultRow {
    ui::formatting::InstrumentFmt instrument;
    double price = std::numeric_limits<double>::quiet_NaN();
};

inline ResultRow result_row(const QJsonObject& row) {
    ResultRow out;
    out.instrument = ui::formatting::instrument_for_symbol(row.value(QLatin1String("symbol")).toString(),
                                                           row.value(QLatin1String("currency")).toString());
    for (const char* key : {"price", "ltp", "last", "current_price", "close"}) {
        const QJsonValue v = row.value(QLatin1String(key));
        if (v.isDouble() && v.toDouble() > 0.0) {
            out.price = v.toDouble();
            break;
        }
    }
    return out;
}

/// Bookkeeping of the executor or the node, never shown.
inline bool result_key_is_hidden(const QString& key) {
    return key.startsWith(QLatin1Char('_')) || key == QLatin1String("display") || key == QLatin1String("node_type") ||
           key == QLatin1String("success");
}

/// "change_percent" -> "CHANGE %", "sharpeRatio" -> "SHARPE RATIO".
inline QString result_heading(const QString& key) {
    QString out;
    for (int i = 0; i < key.size(); ++i) {
        const QChar c = key[i];
        if (c == QLatin1Char('_')) {
            out += QLatin1Char(' ');
            continue;
        }
        if (c.isUpper() && i > 0 && key[i - 1].isLower())
            out += QLatin1Char(' ');
        out += c;
    }
    out = out.toUpper();
    out.replace(QLatin1String(" PERCENT"), QLatin1String(" %"));
    out.replace(QLatin1String(" PCT"), QLatin1String(" %"));
    return out;
}

/// Whether the sign is good or bad news: such values get a "+" and the gain / loss colours.
/// `table` as in output_unit().
inline bool result_is_signed(const QString& key, const QString& table = {}) {
    switch (output_unit(key, table)) {
        case OutputUnit::Ratio:
        case OutputUnit::Price:
        case OutputUnit::Volume:
        case OutputUnit::Count:
        case OutputUnit::Time:
            return false; // "return_bars" is a number of bars
        default:
            break;
    }
    QString k = output_units_detail::flat(output_units_detail::tables().contains(table) ? table : key);
    k.remove(QLatin1String("exchange"));
    if (k.startsWith(QLatin1String("returnon")) || k == QLatin1String("targetreturn"))
        return false; // a level (return on equity) or a wish
    return k.contains(QLatin1String("pnl")) || k.contains(QLatin1String("return")) ||
           k.contains(QLatin1String("change")) || k == QLatin1String("expectancy");
}

/// The number under `key` as its unit is written: "+3.04%", "1.0834", "12/24/26 21:00".
inline QString result_number(const QString& key, double v, const QString& table = {}, const ResultRow& row = {}) {
    namespace fmt = ui::formatting;
    if (!std::isfinite(v))
        return fmt::placeholder();
    const bool sign = result_is_signed(key, table);
    // A small figure that is not zero is not written as zero.
    const auto percent = [sign](double p) { return fmt::pct(p, p != 0.0 && std::fabs(p) < 0.1 ? 4 : 2, sign); };
    const auto plain_decimals = [](double number) {
        const double a = std::fabs(number);
        if (a >= 10.0)
            return 2;
        return a >= 0.01 || a == 0.0 ? 4 : std::min(10, 2 - static_cast<int>(std::floor(std::log10(a))));
    };

    switch (output_unit(key, table)) {
        case OutputUnit::Fraction:
            return percent(v * 100.0);
        case OutputUnit::Share:
            return percent(std::fabs(v) <= 1.0 ? v * 100.0 : v);
        case OutputUnit::Percent:
            return percent(v);
        case OutputUnit::Ratio:
            return fmt::number(v, 2);
        case OutputUnit::Price:
            return fmt::price(v, row.instrument);
        case OutputUnit::PriceChange:
            return std::isfinite(row.price) ? fmt::price_change(v, row.price, row.instrument)
                                            : fmt::signed_number(v, plain_decimals(v));
        case OutputUnit::Money:
            return sign ? fmt::signed_number(v, 2) : fmt::number(v, 2);
        case OutputUnit::Volume:
            return fmt::volume(v);
        case OutputUnit::Count:
            return fmt::quantity(v);
        case OutputUnit::Time:
            if (v == 0.0)
                return fmt::placeholder();
            if (const double ms = output_time_ms(key, v); std::isfinite(ms))
                return fmt::date_time(static_cast<qint64>(std::floor(ms / 1000.0)), fmt::DateStyle::Short);
            break;
        case OutputUnit::Plain:
            break;
    }
    return v == std::floor(v) && std::fabs(v) < 1e15 ? fmt::number(v, 0) : fmt::number(v, plain_decimals(v));
}

/// Any value as one line of text. An object is written out with the units of its fields:
/// "RETURN +14.20%, VOLATILITY 17.80%".
inline QString result_text(const QString& key, const QJsonValue& v, const QString& table = {},
                           const ResultRow& row = {}) {
    constexpr int kMostChars = 160;
    if (v.isDouble())
        return result_number(key, v.toDouble(), table, row);
    if (v.isBool())
        return v.toBool() ? QCoreApplication::translate("ExecutionResultsPanel", "Yes")
                          : QCoreApplication::translate("ExecutionResultsPanel", "No");
    if (v.isString())
        return v.toString();
    if (v.isNull() || v.isUndefined())
        return ui::formatting::placeholder();

    QString text;
    if (v.isObject()) {
        const QJsonObject object = v.toObject();
        const ResultRow own = result_row(object);
        for (auto it = object.constBegin(); it != object.constEnd() && text.size() <= kMostChars; ++it) {
            if (result_key_is_hidden(it.key()))
                continue;
            if (!text.isEmpty())
                text += QLatin1String(", ");
            const QString inner = result_text(it.key(), it.value(), key, own);
            text += result_heading(it.key()) + QLatin1Char(' ') +
                    (it.value().isObject() ? QLatin1Char('(') + inner + QLatin1Char(')') : inner);
        }
    } else {
        text = QString::fromUtf8(QJsonDocument(v.toArray()).toJson(QJsonDocument::Compact));
    }
    return text.size() > kMostChars ? text.left(kMostChars) + QStringLiteral("…") : text;
}

/// Epoch milliseconds of a cell under a time key; NaN when it holds none. A date without a time is
/// its local midnight: the charts print local dates.
inline double result_time_ms(const QString& key, const QJsonValue& v) {
    if (v.isDouble())
        return output_time_ms(key, v.toDouble());
    if (v.isString()) {
        QDateTime at = QDateTime::fromString(v.toString(), Qt::ISODate);
        if (!at.isValid())
            at = QDate::fromString(v.toString().left(10), Qt::ISODate).startOfDay();
        if (at.isValid())
            return static_cast<double>(at.toMSecsSinceEpoch());
    }
    return std::numeric_limits<double>::quiet_NaN();
}

/// The result of the closed trades in `rows`, added up in the order they were closed: x = when, in
/// epoch ms. It starts at 0 where the first of them was opened. Empty unless the rows are trades and
/// two or more of them are closed.
inline QVector<QPointF> closed_trades_curve(const QJsonArray& rows) {
    QMap<double, double> closed; // when -> what the trades closed then made together
    double opened = std::numeric_limits<double>::infinity();
    int trades = 0;
    for (const QJsonValue& value : rows) {
        const QJsonObject trade = value.toObject();
        const QJsonValue pnl = trade.value(QLatin1String("pnl"));
        const double exit = result_time_ms(QStringLiteral("exitDate"), trade.value(QLatin1String("exitDate")));
        if (!pnl.isDouble() || !std::isfinite(exit))
            continue; // still open, or no trade
        closed[exit] += pnl.toDouble();
        ++trades;
        const double entry = result_time_ms(QStringLiteral("entryDate"), trade.value(QLatin1String("entryDate")));
        if (std::isfinite(entry))
            opened = std::min(opened, entry);
    }
    QVector<QPointF> points;
    if (trades < 2)
        return points;
    if (opened < closed.firstKey())
        points.append(QPointF(opened, 0.0));
    double total = 0.0;
    for (auto it = closed.constBegin(); it != closed.constEnd(); ++it) {
        total += it.value();
        points.append(QPointF(it.key(), total));
    }
    return points;
}

/// The column of `rows` that makes a line over `time_key`: a history's close, else its value or
/// price, else its first number. None when a line would join what does not belong together: events
/// (trades, orders), or several series in one list.
inline QString series_column(const QJsonArray& rows, const QStringList& columns, const QString& time_key) {
    int moments = 0;
    for (const QString& column : columns) {
        const QString k = output_units_detail::flat(column);
        if (k == QLatin1String("side") || k == QLatin1String("orderid"))
            return {};
        moments += is_time_key(column) ? 1 : 0;
    }
    if (time_key.isEmpty() || moments != 1)
        return {};

    double last = std::numeric_limits<double>::quiet_NaN();
    int direction = 0;
    for (const QJsonValue& value : rows) {
        const double t = result_time_ms(time_key, value.toObject().value(time_key));
        if (!std::isfinite(t))
            continue;
        if (std::isfinite(last)) {
            const int step = t > last ? 1 : t < last ? -1 : 0;
            if (step == 0 || (direction != 0 && step != direction))
                return {};
            direction = step;
        }
        last = t;
    }

    for (const char* wanted : {"close", "value", "price"}) {
        for (const QString& column : columns) {
            if (output_units_detail::flat(column) == QLatin1String(wanted))
                return column;
        }
    }
    const QJsonObject first = rows.isEmpty() ? QJsonObject() : rows.first().toObject();
    for (const QString& column : columns) {
        if (column != time_key && first.value(column).isDouble())
            return column;
    }
    return {};
}

} // namespace fincept::workflow
