#pragma once
// BarSize — how the app writes the size of a chart's bars ("5", "15m", "4h", "D", "1w", "M"), in
// minutes. Qt Core only; covered by tests/tst_broker_metaapi.cpp.

#include <QHash>
#include <QString>

namespace fincept::trading {

inline constexpr int kBarWeek = 10'080;
inline constexpr int kBarMonth = 43'200;

/// Minutes of a bar of `resolution` ("5", "15m", "4h", "D", "1w", "M"); 0 = none.
inline int bar_minutes(const QString& resolution) {
    static const QHash<QString, int> kUnits{
        {"", 1},           {"m", 1},          {"min", 1},          {"h", 60},        {"hour", 60},
        {"d", 1440},       {"day", 1440},     {"w", kBarWeek},     {"wk", kBarWeek}, {"week", kBarWeek},
        {"mo", kBarMonth}, {"mn", kBarMonth}, {"month", kBarMonth}};
    const QString text = resolution.trimmed();
    qsizetype digits = 0;
    while (digits < text.size() && text.at(digits).isDigit())
        ++digits;
    const QString unit = text.mid(digits);
    const int count = digits == 0 ? 1 : text.left(digits).toInt();
    return text.isEmpty() ? 0 : count * kUnits.value(unit == QLatin1String("M") ? "month" : unit.toLower());
}

} // namespace fincept::trading
