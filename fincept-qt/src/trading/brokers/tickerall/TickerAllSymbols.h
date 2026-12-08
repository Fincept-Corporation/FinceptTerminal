#pragma once

#include <QSet>
#include <QString>
#include <QStringList>

namespace fincept::trading::tickerall {

// Two-letter Yahoo Finance venue suffixes stripped when mapping canonical
// terminal tickers (e.g. PETR4.SA -> PETR4) to MT5 server symbols. Deliberately
// excludes single-letter suffixes and MT5 broker suffixes (.m, .r, .pro, .raw,
// .ecn, .cash) so FX/CFD broker names and US share classes (BRK.B) stay intact.
inline bool is_yahoo_exchange_suffix(const QString& suffix_upper) {
    static const QSet<QString> kSuffixes = {
        QStringLiteral("SA"), // B3 (Brazil)
        QStringLiteral("NS"), // NSE (India)
        QStringLiteral("BO"), // BSE (India)
        QStringLiteral("TO"), // TSX (Canada)
        QStringLiteral("AX"), // ASX (Australia)
        QStringLiteral("HK"), // HKEX (Hong Kong)
        QStringLiteral("KS"), // KOSPI (Korea)
        QStringLiteral("KQ"), // KOSDAQ (Korea)
        QStringLiteral("TW"), // TWSE (Taiwan)
        QStringLiteral("SI"), // SGX (Singapore)
        QStringLiteral("DE"), // XETRA (Germany)
        QStringLiteral("PA"), // Euronext Paris
        QStringLiteral("AS"), // Euronext Amsterdam
        QStringLiteral("BR"), // Euronext Brussels
        QStringLiteral("LS"), // Euronext Lisbon
        QStringLiteral("MI"), // Borsa Italiana
        QStringLiteral("MC"), // BME Madrid
        QStringLiteral("SW"), // SIX Swiss
        QStringLiteral("ST"), // Nasdaq Stockholm
        QStringLiteral("OL"), // Oslo Bors
        QStringLiteral("CO"), // Nasdaq Copenhagen
        QStringLiteral("HE"), // Nasdaq Helsinki
        QStringLiteral("VI"), // Wiener Boerse
        QStringLiteral("WA"), // Warsaw
        QStringLiteral("MX"), // BMV (Mexico)
        QStringLiteral("BA"), // BCBA (Argentina)
        QStringLiteral("SN"), // Santiago
        QStringLiteral("IL"), // LSE IOB
        QStringLiteral("JK"), // IDX (Indonesia)
        QStringLiteral("KL"), // Bursa Malaysia
        QStringLiteral("BK"), // SET (Thailand)
        QStringLiteral("NZ"), // NZX (New Zealand)
        QStringLiteral("TA"), // TASE (Tel Aviv)
        QStringLiteral("JO"), // JSE (Johannesburg)
    };
    return kSuffixes.contains(suffix_upper);
}

inline QString find_in_broker_symbols(const QString& candidate, const QStringList& broker_symbols) {
    for (const QString& entry : broker_symbols) {
        if (entry.compare(candidate, Qt::CaseInsensitive) == 0)
            return entry;
    }
    return {};
}

// Convert a terminal symbol into the symbol name TickerAll's MT5 bridge expects:
//   - "PETR4.SA"     -> "PETR4"
//   - "B3:PETR4.SA"  -> "PETR4"
//   - "EURUSD=X"     -> "EURUSD"
//   - "EURUSD.pro"   -> "EURUSD.pro" (MT5 broker suffix preserved)
// When `broker_symbols` (from GET /v1/accounts/{id}/symbols) is available, an
// exact case-insensitive match on the server's list always takes precedence.
inline QString normalize_symbol(const QString& raw, const QStringList& broker_symbols = {}) {
    QString s = raw.trimmed();
    if (s.isEmpty())
        return {};

    // Strip optional "EXCHANGE:SYMBOL" prefix (e.g. "B3:PETR4", "FOREX:EURUSD").
    const qsizetype colon = s.indexOf(QLatin1Char(':'));
    if (colon > 0 && colon + 1 < s.size()) {
        bool valid_prefix = true;
        for (qsizetype i = 0; i < colon; ++i) {
            const QChar ch = s.at(i);
            if (!ch.isLetterOrNumber() && ch != QLatin1Char('_')) {
                valid_prefix = false;
                break;
            }
        }
        if (valid_prefix)
            s = s.mid(colon + 1).trimmed();
    }
    if (s.isEmpty())
        return {};

    if (!broker_symbols.isEmpty()) {
        const QString exact = find_in_broker_symbols(s, broker_symbols);
        if (!exact.isEmpty())
            return exact;
    }

    // Strip Yahoo FX suffix ("EURUSD=X" -> "EURUSD").
    if (s.size() > 2 && s.endsWith(QLatin1String("=X"), Qt::CaseInsensitive)) {
        s = s.left(s.size() - 2).toUpper();
    } else {
        const qsizetype dot = s.lastIndexOf(QLatin1Char('.'));
        if (dot > 0 && dot + 1 < s.size()) {
            const QString suffix = s.mid(dot + 1).toUpper();
            if (is_yahoo_exchange_suffix(suffix))
                s = s.left(dot).toUpper();
        }
    }

    if (!broker_symbols.isEmpty()) {
        const QString matched = find_in_broker_symbols(s, broker_symbols);
        if (!matched.isEmpty())
            return matched;
    }

    return s;
}

// Recognize B3 (Brazil) cash equity, ETF, FII, unit, and BDR tickers:
// 4 ASCII letters + standard B3 class code (3, 4, 5, 6, 11, 32, 33, 34, 35, 39),
// with an optional trailing 'F' for fractional-lot orders (e.g. PETR4F).
inline bool is_b3_symbol(const QString& raw) {
    const QString trimmed = raw.trimmed();
    if (trimmed.isEmpty())
        return false;
    if (trimmed.startsWith(QLatin1String("B3:"), Qt::CaseInsensitive) ||
        trimmed.endsWith(QLatin1String(".SA"), Qt::CaseInsensitive))
        return true;

    const QString up = normalize_symbol(trimmed).toUpper();
    if (up.size() < 5 || up.size() > 7)
        return false;

    for (int i = 0; i < 4; ++i) {
        const QChar c = up.at(i);
        if (c < QLatin1Char('A') || c > QLatin1Char('Z'))
            return false;
    }

    QString tail = up.mid(4);
    if (tail.endsWith(QLatin1Char('F')) && tail.size() >= 2)
        tail.chop(1);

    return tail == QLatin1String("3") || tail == QLatin1String("4") || tail == QLatin1String("5") ||
           tail == QLatin1String("6") || tail == QLatin1String("11") || tail == QLatin1String("32") ||
           tail == QLatin1String("33") || tail == QLatin1String("34") || tail == QLatin1String("35") ||
           tail == QLatin1String("39");
}

// Recognize common 6-letter FX / spot-metal pairs (with optional MT5 broker
// suffix like EURUSD.pro or EURUSDm) to detect whether a server offers FOREX.
inline bool is_forex_symbol(const QString& raw) {
    QString s = normalize_symbol(raw).toUpper();
    const qsizetype dot = s.indexOf(QLatin1Char('.'));
    if (dot > 0)
        s.truncate(dot);
    if (s.size() == 7 && s.at(6).isLetter())
        s.chop(1);
    if (s.size() != 6)
        return false;

    static const QSet<QString> kCcy = {
        QStringLiteral("USD"), QStringLiteral("EUR"), QStringLiteral("GBP"), QStringLiteral("JPY"),
        QStringLiteral("CHF"), QStringLiteral("AUD"), QStringLiteral("CAD"), QStringLiteral("NZD"),
        QStringLiteral("BRL"), QStringLiteral("XAU"), QStringLiteral("XAG"),
    };
    const QString base = s.left(3);
    const QString quote = s.mid(3, 3);
    return base != quote && kCcy.contains(base) && kCcy.contains(quote);
}

// Derive the exchange list for one connected MT5 account from its account
// currency and server symbol catalog. Never leaks B3 onto Forex-only accounts.
inline QStringList derive_account_exchanges(const QString& account_currency, const QStringList& broker_symbols,
                                            const QStringList& fallback_exchanges = {QStringLiteral("FOREX")}) {
    const bool is_brl = account_currency.trimmed().compare(QLatin1String("BRL"), Qt::CaseInsensitive) == 0;
    bool has_b3 = is_brl;
    bool has_fx = false;

    for (const QString& sym : broker_symbols) {
        if (!has_b3 && is_b3_symbol(sym))
            has_b3 = true;
        if (!has_fx && is_forex_symbol(sym))
            has_fx = true;
        if (has_b3 && has_fx)
            break;
    }

    QStringList out;
    if (has_b3)
        out << QStringLiteral("B3");
    if (has_fx) {
        out << QStringLiteral("FOREX");
    } else if (!has_b3) {
        for (const QString& ex : fallback_exchanges) {
            if (!out.contains(ex, Qt::CaseInsensitive))
                out << ex;
        }
    }
    return out.isEmpty() ? fallback_exchanges : out;
}

// Infer the venue exchange for orders/positions reported by an MT5 server.
// Keep DataStreamManager's P&L currency math exact: a non-BRL account (USD/EUR)
// reports profit in account currency, so it stays "FOREX" (major-currency
// fallback) rather than tagging a position "B3" (BRL).
inline QString infer_exchange(const QString& symbol, const QString& account_currency = {}) {
    const QString ccy = account_currency.trimmed().toUpper();
    if (ccy == QLatin1String("BRL"))
        return QStringLiteral("B3");
    if (!ccy.isEmpty())
        return QStringLiteral("FOREX");
    if (is_b3_symbol(symbol))
        return QStringLiteral("B3");
    return QStringLiteral("FOREX");
}

// Account-level symbol eligibility gate:
//   - When the broker returned a live symbol catalog (`has_catalog`), the
//     server's own symbol list is authoritative (accepts B3, US, EU, etc. that
//     the server actually carries, and rejects symbols it does not).
//   - Otherwise fall back to the account's exchange list (or broker profile).
inline bool allows_symbol(const QString& broker_symbol, const QString& exchange, const QStringList& account_exchanges,
                          const QSet<QString>& catalog_symbols_upper, bool has_catalog) {
    const QString sym = broker_symbol.trimmed();
    if (sym.isEmpty())
        return false;
    if (has_catalog)
        return catalog_symbols_upper.contains(sym.toUpper());
    return account_exchanges.isEmpty() || account_exchanges.contains(exchange, Qt::CaseInsensitive);
}

} // namespace fincept::trading::tickerall
