#pragma once
// ContractName — a future's or an option's symbol taken apart: the app's own names
// ("NIFTY29DEC2625000CE", "GOLD05FEB27FUT"), the US form ("AAPL  270115C00190000"), and as far as
// possible a broker's ("NIFTY26DEC25000CE", which does not say the day it expires).
//
// Header-only, Qt Core only; covered by tests/tst_trade_charges.cpp.

#include <QDate>
#include <QLocale>
#include <QRegularExpression>
#include <QString>

#include <algorithm>
#include <optional>

namespace fincept::trading {

struct ContractParts {
    enum class Kind { Future, Call, Put };
    QString underlying;
    QDate expiry; ///< invalid when the name does not say it
    double strike = 0;
    Kind kind = Kind::Future;
    bool us_option = false; ///< one contract is for 100 shares

    bool is_option() const { return kind != Kind::Future; }
};

/// Nothing for a share, a currency pair, a coin: anything that is not a contract with an end.
inline std::optional<ContractParts> contract_parts(const QString& symbol) {
    // No strike starts with a zero: "NIFTY26DEC25000CE" is a broker's name for 25000 in December
    // 2026, not the app's for the 26th of December 2025.
    static const QRegularExpression kApp(
        QStringLiteral("^(.+?)(\\d{2}(?:JAN|FEB|MAR|APR|MAY|JUN|JUL|AUG|SEP|OCT|NOV|DEC)\\d{2})"
                       "(?:(FUT)|([1-9]\\d*(?:\\.\\d+)?)(CE|PE))$"));
    static const QRegularExpression kUs(QStringLiteral("^([A-Z][A-Z.]{0,5}\\d?)\\s*(\\d{6})([CP])(\\d{8})$"));
    static const QRegularExpression kOther(QStringLiteral("^([A-Z&\\-]+)\\d.*?(FUT|\\dCE|\\dPE)$"));
    const QString name = symbol.trimmed().toUpper();
    if (std::none_of(name.cbegin(), name.cend(), [](QChar c) { return c.isDigit(); }))
        return std::nullopt; // most shares
    ContractParts out;
    if (const auto m = kApp.match(name); m.hasMatch()) {
        out.underlying = m.captured(1);
        // Two-digit years are in this century; month names are English on every system.
        out.expiry = QLocale::c().toDate(m.captured(2), QStringLiteral("ddMMMyy"), 2000);
        if (m.captured(3).isEmpty()) {
            out.strike = m.captured(4).toDouble();
            out.kind = m.captured(5) == QLatin1String("CE") ? ContractParts::Kind::Call : ContractParts::Kind::Put;
        }
        return out;
    }
    if (const auto m = kUs.match(name); m.hasMatch()) {
        out.underlying = m.captured(1);
        out.expiry = QDate::fromString(m.captured(2), QStringLiteral("yyMMdd"), 2000);
        out.kind = m.captured(3) == QLatin1String("C") ? ContractParts::Kind::Call : ContractParts::Kind::Put;
        out.strike = m.captured(4).toDouble() / 1000.0;
        out.us_option = true;
        return out;
    }
    if (const auto m = kOther.match(name); m.hasMatch()) {
        out.underlying = m.captured(1);
        if (m.captured(2).endsWith(QLatin1String("CE")))
            out.kind = ContractParts::Kind::Call;
        else if (m.captured(2).endsWith(QLatin1String("PE")))
            out.kind = ContractParts::Kind::Put;
        return out;
    }
    return std::nullopt;
}

} // namespace fincept::trading
