#include "trading/instruments/InstrumentNormalize.h"

#include <QHash>
#include <QRegularExpression>
#include <QStringList>

namespace fincept::trading::norm {

namespace {

// Index names that differ between brokers → the one used here, as in the core symbol table
// (core/instrument/VenueSymbols.cpp). Upper-case, without spaces and hyphens.
const QHash<QString, QString>& index_aliases() {
    static const QHash<QString, QString> m = {
        {"NIFTY50", "NIFTY"},
        {"NIFTYBANK", "BANKNIFTY"},
        {"NIFTYFINSERVICE", "FINNIFTY"},
        {"NIFTYFINANCIALSERVICES", "FINNIFTY"},
        {"NIFTYFINANCIAL", "FINNIFTY"},
        {"NIFTYFINSERVICES", "FINNIFTY"},
        {"NIFTYNEXT50", "NIFTYNXT50"},
        {"NIFTYJR", "NIFTYNXT50"},
        {"NIFTYMIDSELECT", "MIDCPNIFTY"},
        {"NIFTYMIDCAPSELECT", "MIDCPNIFTY"},
        {"NIFTYFPI150", "NIFTYFPI"},
        {"NIFTYMCAP50", "NIFTYMIDCAP50"},
        {"MIDCAP50", "NIFTYMIDCAP50"},
        {"NIFTYMIDCAP", "NIFTYMIDCAP100"},
        {"NIFTYMID100FREE", "NIFTYMIDCAP100"},
        {"NIFTYSMLCAP50", "NIFTYSMALLCAP50"},
        {"NIFTYSMLCAP100", "NIFTYSMALLCAP100"},
        {"NIFTYSMALL", "NIFTYSMALLCAP100"},
        {"NIFTYSMLCAP250", "NIFTYSMALLCAP250"},
        {"NIFTYMIDSMALLCAP400", "NIFTYMIDSML400"},
        {"NIFTYTOTALMCAP", "NIFTYTOTALMKT"},
        {"NIFTYCDTY", "NIFTYCOMMODITIES"},
        {"NIFTY100ENHESG", "NIFTY100ENHANCEDESG"},
        {"NIFTY500EW", "NIFTY500EQUALWEIGHT"},
        {"NIFTY50EQUALWEIGHT", "NIFTY50EQLWGT"},
        {"NIFTY100EQUALWEIGHT", "NIFTY100EQLWGT"},
        {"NIFTY100LOWVOLATILITY30", "NIFTY100LOWVOL30"},
        {"BSESENSEX", "SENSEX"},
        {"SNSX50", "SENSEX50"},
        {"BSEBANKEX", "BANKEX"},
        {"BSEFOCUSEDIT", "FOCIT"},
        {"BSEFOC", "FOCIT"},
        {"BSEMIDCAP", "MIDCAP"},
        {"BSESMLCAP", "SMLCAP"},
    };
    return m;
}

// NSE series of shares and fund units. The others are bonds, notes, bills, warrants and block
// deals (BL), which are not the share itself.
const QStringList& nse_share_series() {
    static const QStringList m{QStringLiteral("EQ"), QStringLiteral("BE"), QStringLiteral("BZ"), QStringLiteral("SM"),
                               QStringLiteral("ST"), QStringLiteral("SZ"), QStringLiteral("IT"), QStringLiteral("E1"),
                               QStringLiteral("MF"), QStringLiteral("SF"), QStringLiteral("IV"), QStringLiteral("RR")};
    return m;
}

} // namespace

QDate expiry_date(const QString& raw) {
    const QString s = raw.trimmed().toUpper(); // so month names match
    if (s.size() < 7)
        return {};
    if (s.at(4) == QLatin1Char('-'))
        return QDate::fromString(s.left(10), Qt::ISODate); // a time may follow
    const QChar mark = s.at(2);
    const bool long_year = s.size() == (mark == QLatin1Char('-') ? 11 : mark == QLatin1Char('/') ? 10 : 9);
    const QString day_month = mark == QLatin1Char('-')   ? QStringLiteral("dd-MMM-")
                              : mark == QLatin1Char('/') ? QStringLiteral("dd/MM/")
                                                         : QStringLiteral("ddMMM");
    // Two-digit years are in this century.
    return QDate::fromString(s, day_month + (long_year ? QStringLiteral("yyyy") : QStringLiteral("yy")), 2000);
}

QString expiry_to_nodash(const QString& raw) {
    const QDate d = expiry_date(raw);
    return d.isValid() ? d.toString(QStringLiteral("ddMMMyy")).toUpper() : QString();
}

QString nodash_to_display(const QString& nd) {
    if (nd.size() != 7)
        return {};
    return nd.left(2) + "-" + nd.mid(2, 3) + "-" + nd.right(2);
}

QString expiry_display(const QString& raw) {
    return nodash_to_display(expiry_to_nodash(raw));
}

QString format_strike(double strike) {
    // Whole number → no decimal. e.g. 25000.0 → "25000".
    if (qFuzzyCompare(strike, static_cast<double>(qRound64(strike))))
        return QString::number(qRound64(strike));
    // Fractional → trim trailing zeros (and a dangling '.').
    QString s = QString::number(strike, 'f', 4);
    while (s.endsWith('0'))
        s.chop(1);
    if (s.endsWith('.'))
        s.chop(1);
    return s;
}

QString expiry_friendly(const QString& display_expiry) {
    // Stored form is "DD-MMM-YY" (e.g. "07-JUL-26"). Make it "7 Jul 26": drop the
    // day's leading zero and title-case the month.
    const QStringList parts = display_expiry.split('-', Qt::SkipEmptyParts);
    if (parts.size() != 3)
        return display_expiry;
    const int day = parts[0].toInt();
    if (day <= 0)
        return display_expiry;
    const QString mon = parts[1].left(1).toUpper() + parts[1].mid(1).toLower();
    return QStringLiteral("%1 %2 %3").arg(QString::number(day), mon, parts[2]);
}

QString display_name(const QString& name, InstrumentType itype, const QString& expiry, double strike,
                     const QString& fallback_symbol) {
    switch (itype) {
        case InstrumentType::FUT:
            return QStringLiteral("%1 %2 FUT").arg(name, expiry_friendly(expiry));
        case InstrumentType::CE:
            return QStringLiteral("%1 %2 %3 CE").arg(name, expiry_friendly(expiry), format_strike(strike));
        case InstrumentType::PE:
            return QStringLiteral("%1 %2 %3 PE").arg(name, expiry_friendly(expiry), format_strike(strike));
        case InstrumentType::INDEX:
            return name.isEmpty() ? fallback_symbol : name;
        case InstrumentType::EQ:
        case InstrumentType::UNKNOWN:
        default:
            return fallback_symbol.isEmpty() ? name : fallback_symbol;
    }
}

QString strip_eq_suffix(const QString& trading_symbol) {
    const QString s = trading_symbol.trimmed().toUpper();
    const QString series = nse_series(s);
    const bool plain = nse_share_series().contains(series) || series == QLatin1String("SG");
    return plain ? s.chopped(series.size() + 1) : s;
}

QString normalise_index_symbol(const QString& raw_name) {
    QString s = raw_name.toUpper();
    s.remove(QLatin1String("S&P "));
    s.remove(QLatin1Char(' '));
    s.remove(QLatin1Char('-'));
    s.remove(QLatin1Char(':')); // "BSE SENSEX SIXTY 65:35"; it separates exchange and symbol
    if (s.endsWith(QLatin1String("INDEX")))
        s.chop(5);
    return index_aliases().value(s, s);
}

QString nse_series(const QString& trading_symbol) {
    const qsizetype dash = trading_symbol.lastIndexOf(QLatin1Char('-'));
    return dash > 0 && trading_symbol.size() - dash == 3 ? trading_symbol.sliced(dash + 1).toUpper() : QString();
}

ContractName parse_contract_name(const QString& trading_symbol, const QDate& expiry) {
    if (!expiry.isValid())
        return {};
    // The month for a monthly contract ("27JAN"), else year, month and day ("27107").
    const QString year = expiry.toString(QStringLiteral("yy"));
    QString code = year + expiry.toString(QStringLiteral("MMM")).toUpper();
    qsizetype at = trading_symbol.indexOf(code, 1);
    if (at < 0) {
        code = year + QStringLiteral("123456789OND").at(expiry.month() - 1) + expiry.toString(QStringLiteral("dd"));
        at = trading_symbol.indexOf(code, 1);
    }
    if (at < 0)
        return {};
    QStringView strike = QStringView(trading_symbol).sliced(at + code.size());
    strike.chop(qMin<qsizetype>(2, strike.size())); // CE / PE; nothing numeric is left of "FUT"
    return {trading_symbol.left(at), strike.toDouble()};
}

InstrumentType contract_type(const QString& option) {
    return option == QLatin1String("CE")   ? InstrumentType::CE
           : option == QLatin1String("PE") ? InstrumentType::PE
                                           : InstrumentType::FUT;
}

QString synthesize_symbol(const QString& name, InstrumentType itype, const QString& expiry_nd, double strike,
                          const QString& eq_or_index_fallback) {
    switch (itype) {
        case InstrumentType::FUT:
            return name.toUpper() + expiry_nd + "FUT";
        case InstrumentType::CE:
            return name.toUpper() + expiry_nd + format_strike(strike) + "CE";
        case InstrumentType::PE:
            return name.toUpper() + expiry_nd + format_strike(strike) + "PE";
        case InstrumentType::INDEX:
            return normalise_index_symbol(eq_or_index_fallback);
        case InstrumentType::EQ:
        case InstrumentType::UNKNOWN:
        default:
            return strip_eq_suffix(eq_or_index_fallback);
    }
}

void complete(Instrument& inst, const QString& exchange, const QDate& expiry, const QString& index_name) {
    const QString compact = expiry.isValid() ? expiry.toString(QStringLiteral("ddMMMyy")).toUpper() : QString();
    inst.expiry = nodash_to_display(compact);
    inst.exchange = normalise_exchange(exchange, inst.instrument_type);
    inst.symbol = synthesize_symbol(inst.name, inst.instrument_type, compact, inst.strike, index_name);
}

void complete_cash(Instrument& inst, const QString& exchange, const QString& ticker, const QString& series) {
    const bool nse = exchange == QLatin1String("NSE");
    QString symbol = ticker.trimmed().toUpper();
    const QString kind = series.isEmpty() && nse ? nse_series(symbol) : series.trimmed().toUpper();
    const bool share = kind.isEmpty() || (nse ? nse_share_series().contains(kind)
                                              : kind != QLatin1String("F") && kind != QLatin1String("G"));
    inst.instrument_type = share ? InstrumentType::EQ : InstrumentType::UNKNOWN;
    inst.exchange = exchange;
    if (nse) { // several bonds can share a name, so theirs keeps the series
        const QString suffix = QLatin1Char('-') + kind;
        symbol = strip_eq_suffix(kind.isEmpty() || symbol.endsWith(suffix) ? symbol : symbol + suffix);
    }
    inst.symbol = symbol;
}

QString normalise_exchange(const QString& exchange, InstrumentType itype) {
    QString ex = exchange.trimmed().toUpper();
    if (itype == InstrumentType::INDEX && !ex.endsWith("_INDEX"))
        ex += "_INDEX";
    return ex;
}

qint64 stable_token(const QString& broker_native_token) {
    const QString s = broker_native_token.trimmed();
    if (s.isEmpty())
        return 0;
    // Leading integer (e.g. Samco "758960_NSE" → 758960).
    int i = 0;
    while (i < s.size() && s[i].isDigit())
        ++i;
    if (i > 0) {
        bool ok = false;
        const qint64 n = QStringView(s).left(i).toLongLong(&ok);
        if (ok && n > 0)
            return n;
    }
    // 64-bit FNV-1a hash of the full key, forced positive & non-zero.
    const QByteArray bytes = s.toUtf8();
    quint64 h = 1469598103934665603ULL; // FNV offset basis
    for (char c : bytes) {
        h ^= static_cast<unsigned char>(c);
        h *= 1099511628211ULL; // FNV prime
    }
    qint64 v = static_cast<qint64>(h & 0x7FFFFFFFFFFFFFFFULL);
    return v == 0 ? 1 : v;
}

} // namespace fincept::trading::norm
