// src/services/report_builder/SheetNames.h
//
// Excel's rules for the name of a sheet, for every workbook the terminal writes. Pure (Qt Core).
#pragma once

#include <QRegularExpression>
#include <QString>
#include <QStringList>

namespace fincept::services {

/// `wanted` without the characters Excel refuses ([]:*?/\'), at most 31 characters long and different
/// from the names in `taken` (Excel does not tell upper from lower case). `fallback` when nothing is left.
inline QString sheet_name(const QString& wanted, const QStringList& taken, const QString& fallback) {
    static const QRegularExpression forbidden(QStringLiteral("[\\[\\]:*?/\\\\']"));
    constexpr int kLongest = 31;
    QString base = QString(wanted).replace(forbidden, QStringLiteral(" ")).simplified().left(kLongest).trimmed();
    if (base.isEmpty())
        base = fallback.left(kLongest);
    QString name = base;
    for (int n = 2; taken.contains(name, Qt::CaseInsensitive); ++n) {
        const QString suffix = QStringLiteral(" %1").arg(n);
        name = base.left(kLongest - static_cast<int>(suffix.size())) + suffix;
    }
    return name;
}

} // namespace fincept::services
