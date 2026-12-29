// src/screens/excel/XlsxFormat.cpp
#include "screens/excel/XlsxFormat.h"

#include "screens/excel/FormulaEngine.h"
#include "screens/excel/XlsxFormula.h"

#include <QDate>
#include <QLocale>
#include <QTime>

#include <algorithm>
#include <cmath>

namespace fincept::screens::xlsx {

namespace {

constexpr double kLastSerial = 2958466.0; // 10000-01-01
constexpr int kNumberDigits = 15;         // what Excel keeps of a number

/// Built-in formats a file refers to by number alone. The currency ones (5-8, 42,
/// 44) take their sign from the reader's own system, so none is assumed here.
QString builtin_code(int id) {
    switch (id) {
        case 1:
            return QStringLiteral("0");
        case 2:
            return QStringLiteral("0.00");
        case 3:
            return QStringLiteral("#,##0");
        case 4:
            return QStringLiteral("#,##0.00");
        case 5:
        case 6:
        case 37:
        case 38:
        case 41:
        case 42:
            return QStringLiteral("#,##0;(#,##0)");
        case 7:
        case 8:
        case 39:
        case 40:
        case 43:
        case 44:
            return QStringLiteral("#,##0.00;(#,##0.00)");
        case 9:
            return QStringLiteral("0%");
        case 10:
            return QStringLiteral("0.00%");
        case 11:
            return QStringLiteral("0.00E+00");
        case 12:
            return QStringLiteral("# ?/?");
        case 13:
            return QStringLiteral("# ?\?/?\?");
        case 14:
        case 15:
        case 16:
        case 17:
            return QStringLiteral("yyyy-mm-dd");
        case 18:
        case 20:
            return QStringLiteral("h:mm");
        case 19:
        case 21:
            return QStringLiteral("h:mm:ss");
        case 22:
            return QStringLiteral("yyyy-mm-dd h:mm");
        case 27:
        case 28:
        case 29:
        case 30:
        case 31:
            return QStringLiteral("yyyy-mm-dd");
        case 32:
        case 33:
            return QStringLiteral("h:mm");
        case 34:
        case 35:
        case 36:
            return QStringLiteral("yyyy-mm-dd");
        case 45:
            return QStringLiteral("mm:ss");
        case 46:
            return QStringLiteral("[h]:mm:ss");
        case 47:
            return QStringLiteral("mm:ss.0");
        case 48:
            return QStringLiteral("##0.0E+0");
        case 49:
            return QStringLiteral("@");
        case 50:
        case 51:
        case 52:
        case 53:
        case 54:
        case 57:
        case 58:
            return QStringLiteral("yyyy-mm-dd");
        case 55:
        case 56:
            return QStringLiteral("h:mm");
        default:
            return {};
    }
}

/// One section of a format code with everything that is only decoration removed:
/// quoted and escaped text, padding, colours, conditions.
struct Section {
    QString pattern;    // lower case
    QString currency;   // sign the grid can read back
    bool money = false; // a currency of any kind, including one it cannot
    bool elapsed = false;
};

bool is_currency_sign(const QString& s) {
    double probe = 0.0;
    return !s.isEmpty() && formula::parse_number(s + QLatin1Char('1'), &probe) && !formula::parse_number(s, &probe) &&
           !s.contains(QLatin1Char('-')) && !s.contains(QLatin1Char('+')) && s != QLatin1String(".");
}

QVector<Section> read_sections(const QString& code) {
    QVector<Section> sections(1);
    auto literal = [&sections](const QString& text) {
        const QString t = text.trimmed();
        if (!is_currency_sign(t))
            return;
        sections.last().money = true;
        if (sections.last().currency.isEmpty())
            sections.last().currency = t;
    };
    const qsizetype n = code.size();
    for (qsizetype i = 0; i < n; ++i) {
        const QChar c = code[i];
        if (c == QLatin1Char('"')) {
            const qsizetype e = code.indexOf(QLatin1Char('"'), i + 1);
            const qsizetype end = e < 0 ? n : e;
            literal(code.mid(i + 1, end - i - 1));
            i = end;
        } else if (c == QLatin1Char('\\')) {
            if (i + 1 < n)
                literal(QString(code[i + 1]));
            ++i;
        } else if (c == QLatin1Char('_') || c == QLatin1Char('*')) {
            ++i; // the width of a character, or a fill character
        } else if (c == QLatin1Char('[')) {
            const qsizetype e = code.indexOf(QLatin1Char(']'), i + 1);
            const qsizetype end = e < 0 ? n : e;
            const QString inner = code.mid(i + 1, end - i - 1);
            const QString lower = inner.toLower();
            if (inner.startsWith(QLatin1Char('$'))) { // [$sign-locale], or [$-locale] without a sign
                const QString sign = inner.mid(1).section(QLatin1Char('-'), 0, 0).trimmed();
                sections.last().money = sections.last().money || !sign.isEmpty();
                literal(sign);
            } else if (!lower.isEmpty() &&
                       (lower.count(QLatin1Char('h')) == lower.size() ||
                        lower.count(QLatin1Char('m')) == lower.size() || lower.count(QLatin1Char('s')) == lower.size()))
                sections.last().elapsed = true;
            i = end;
        } else if (c == QLatin1Char(';')) {
            sections.append(Section());
        } else {
            if (is_currency_sign(QString(c)))
                literal(QString(c));
            sections.last().pattern += c.toLower();
        }
    }
    return sections;
}

bool is_placeholder(QChar c) {
    return c == QLatin1Char('0') || c == QLatin1Char('#') || c == QLatin1Char('?');
}

/// The number's 15 significant digits - all Excel itself keeps - written without
/// an exponent. Empty for sizes where only an exponent is readable.
QString plain_digits(double x) {
    const double a = std::fabs(x);
    if (a == 0.0)
        return QStringLiteral("0");
    if (!(a < 1e15) || a < 1e-9)
        return {};
    const int magnitude = static_cast<int>(std::floor(std::log10(a))) + 1; // digits before the point
    QString s = QString::number(a, 'f', std::clamp(15 - magnitude, 0, 24));
    if (s.contains(QLatin1Char('.'))) {
        while (s.endsWith(QLatin1Char('0')))
            s.chop(1);
        if (s.endsWith(QLatin1Char('.')))
            s.chop(1);
    }
    return s;
}

QString padded_text(const QString& digits, int min_decimals, bool grouped) {
    const qsizetype dot = digits.indexOf(QLatin1Char('.'));
    QString whole = dot < 0 ? digits : digits.left(dot);
    for (qsizetype at = whole.size() - 3; at > 0 && grouped; at -= 3)
        whole.insert(at, QLatin1Char(','));
    const QString frac = (dot < 0 ? QString() : digits.mid(dot + 1)).leftJustified(min_decimals, QLatin1Char('0'));
    return frac.isEmpty() ? whole : whole + QLatin1Char('.') + frac;
}

/// A whole number written out with more digits than Excel keeps: an account or order
/// number, which only stays what it is as text.
bool is_long_identifier(const QString& t) {
    if (t.size() <= kNumberDigits ||
        !std::all_of(t.cbegin(), t.cend(), [](QChar ch) { return ch >= QLatin1Char('0') && ch <= QLatin1Char('9'); }))
        return false;
    qsizetype first = 0;
    qsizetype last = t.size();
    while (first < last && t[first] == QLatin1Char('0'))
        ++first;
    while (last > first && t[last - 1] == QLatin1Char('0'))
        --last;
    return last - first > kNumberDigits;
}

/// Digits of a value times one hundred, moved as text so 0.07 is "7" and not
/// "7.000000000000001".
QString percent_digits(const QString& digits) {
    const qsizetype dot = digits.indexOf(QLatin1Char('.'));
    QString whole = dot < 0 ? digits : digits.left(dot);
    QString frac = dot < 0 ? QString() : digits.mid(dot + 1);
    whole += frac.leftJustified(2, QLatin1Char('0')).left(2);
    frac = frac.mid(2);
    while (whole.size() > 1 && whole.startsWith(QLatin1Char('0')))
        whole.remove(0, 1);
    return frac.isEmpty() ? whole : whole + QLatin1Char('.') + frac;
}

qsizetype decimals_of(const QString& digits) {
    const qsizetype dot = digits.indexOf(QLatin1Char('.'));
    return dot < 0 ? 0 : digits.size() - dot - 1;
}

/// Text a person reads as this value, only if it really does read back as it.
QString checked(const QString& text, double value) {
    double back = 0.0;
    if (formula::parse_number(text, &back) && std::fabs(back - value) <= std::fabs(value) * 1e-14)
        return text;
    return {};
}

QString time_text(int msecs, bool with_fraction) {
    const QTime t = QTime::fromMSecsSinceStartOfDay(msecs);
    return t.toString(with_fraction ? QStringLiteral("HH:mm:ss.zzz") : QStringLiteral("HH:mm:ss"));
}

/// ISO text of a serial date in the 1900 system, or of a time of day when `serial` < 1.
QString iso_text(double serial, bool time_only, bool round_to_seconds) {
    double whole = std::floor(serial);
    qint64 msecs = std::llround((serial - whole) * 86400000.0);
    if (round_to_seconds)
        msecs = (msecs + 500) / 1000 * 1000;
    if (msecs >= 86400000) {
        if (time_only) {
            msecs = 86399999; // a time of day never reads as the next midnight
        } else {
            msecs = 0;
            whole += 1.0;
        }
    }
    const bool fraction = msecs % 1000 != 0;
    if (time_only)
        return time_text(static_cast<int>(msecs), fraction);
    const QString day = QDate(1899, 12, 30).addDays(static_cast<qint64>(whole)).toString(QStringLiteral("yyyy-MM-dd"));
    return msecs == 0 ? day : day + QLatin1Char(' ') + time_text(static_cast<int>(msecs), fraction);
}

} // namespace

NumberFormatInfo describe_number_format(int id, const QString& code_in) {
    NumberFormatInfo info;
    const QString code = code_in.isEmpty() ? builtin_code(id) : code_in;
    if (code.isEmpty())
        return info;
    const QVector<Section> sections = read_sections(code);
    const Section& first = sections.first();
    QString p = first.pattern;
    if (p.contains(QLatin1String("general")))
        return info;
    if (p.contains(QLatin1Char('@'))) {
        info.kind = NumberKind::Text;
        return info;
    }

    // Dates and times. "E+" is an exponent; "am/pm" holds an 'm' that is no month.
    const bool clock = p.contains(QLatin1String("am/pm")) || p.contains(QLatin1String("a/p"));
    p.remove(QLatin1String("am/pm"));
    p.remove(QLatin1String("a/p"));
    const bool exponent = p.contains(QLatin1String("e+")) || p.contains(QLatin1String("e-"));
    if (!exponent) {
        info.has_time = clock || first.elapsed || p.contains(QLatin1Char('h')) || p.contains(QLatin1Char('s'));
        info.has_date = p.contains(QLatin1Char('y')) || p.contains(QLatin1Char('d')) ||
                        (p.contains(QLatin1Char('m')) && !info.has_time);
        if (info.has_date || info.has_time) {
            info.kind = NumberKind::DateTime;
            info.elapsed = first.elapsed;
            info.fraction = p.contains(QLatin1String("s.0"));
            return info;
        }
    }

    qsizetype last = -1;
    qsizetype head = -1;
    for (qsizetype i = 0; i < p.size(); ++i) {
        if (is_placeholder(p[i])) {
            if (head < 0)
                head = i;
            last = i;
        }
    }
    if (head < 0)
        return info; // nothing but text: treat the value as it is

    info.symbol = first.currency;
    if (exponent || p.contains(QLatin1Char('/'))) { // scientific, fractions
        info.kind = NumberKind::Number;
        return info;
    }
    const qsizetype dot = p.indexOf(QLatin1Char('.'), head);
    info.decimals = 0;
    if (dot >= 0)
        for (qsizetype i = dot + 1; i < p.size() && is_placeholder(p[i]); ++i)
            ++info.decimals;
    const qsizetype whole_end = dot >= 0 ? dot : last + 1;
    const QString whole = p.mid(head, whole_end - head);
    const qsizetype comma = whole.indexOf(QLatin1Char(','));
    if (comma >= 0)
        info.grouped = std::any_of(whole.cbegin() + comma, whole.cend(), is_placeholder);
    // "#,##0," and "0.0,," divide by a thousand for each comma after the last digit.
    info.scaled = (last + 1 < p.size() && p[last + 1] == QLatin1Char(',')) || whole.endsWith(QLatin1Char(','));
    if (p.contains(QLatin1Char('%'))) {
        info.kind = NumberKind::Percent;
    } else {
        info.kind = first.money ? NumberKind::Currency : NumberKind::Number;
    }
    if (info.kind == NumberKind::Number && dot < 0 && !info.scaled && whole.size() > 1 &&
        whole.size() <= kNumberDigits && whole.count(QLatin1Char('0')) == whole.size())
        info.zeros = static_cast<int>(whole.size());
    info.parens = sections.size() > 1 && sections[1].pattern.contains(QLatin1Char('('));
    return info;
}

QString exact_number(double value) {
    if (value == 0.0)
        return QStringLiteral("0");
    if (std::floor(value) == value && std::fabs(value) < 1e15)
        return QString::number(static_cast<qlonglong>(value));
    return QString::number(value, 'g', QLocale::FloatingPointShortest).replace(QLatin1Char('e'), QLatin1Char('E'));
}

CellText number_cell_text(double value, const NumberFormatInfo& format, bool date1904) {
    const QString general = formula::export_text(formula::Value::num(value));
    CellText out;
    out.text = general;

    if (format.kind == NumberKind::DateTime) {
        const bool time_only = value >= 0.0 && value < 1.0 && format.has_time;
        if (!time_only && (format.elapsed || value < 1.0))
            return out; // a duration of a day or more, or no day at all: the number says more
        const double serial = time_only ? value : value + (date1904 ? k1904Offset : 0);
        // Excel's calendar has a 29 February 1900 that never was: before March 1900
        // its dates and ours differ by a day, so the number is left as it is.
        if (!time_only && (serial < 61.0 || serial >= kLastSerial))
            return out;
        out.text = iso_text(serial, time_only, false);
        const QString seconds = iso_text(serial, time_only, true);
        if (!format.fraction && seconds != out.text)
            out.shown = seconds;
        return out;
    }

    if (format.zeros > 0 && value >= 0.0 && value < 1e15 && std::floor(value) == value) {
        out.text = general.rightJustified(format.zeros, QLatin1Char('0'));
        return out;
    }
    const bool percent = format.kind == NumberKind::Percent;
    if ((!percent && !format.grouped) || format.scaled)
        return out;
    const QString digits = plain_digits(value);
    if (digits.isEmpty())
        return out;

    auto dress = [&](const QString& body) {
        if (percent)
            return (value < 0 ? QStringLiteral("-") : QString()) + body + QLatin1Char('%');
        const QString money = format.symbol + body;
        if (value >= 0)
            return money;
        return format.parens ? QLatin1Char('(') + money + QLatin1Char(')') : QLatin1Char('-') + money;
    };
    const int decimals = std::max(0, format.decimals);
    const QString full = percent ? percent_digits(digits) : digits;
    const QString text = checked(dress(padded_text(full, decimals, format.grouped)), value);
    if (text.isEmpty())
        return out;
    out.text = text;
    if (decimals_of(full) > decimals) {
        const QString rounded = QString::number(std::fabs(percent ? value * 100.0 : value), 'f', decimals);
        out.shown = dress(padded_text(rounded, decimals, format.grouped));
    }
    return out;
}

QString text_cell_text(const QString& stored) {
    if (stored.isEmpty())
        return stored;
    double serial = 0.0;
    const bool plain = formula::literal_value(stored).is_text() && !stored.startsWith(QLatin1Char('=')) &&
                       !stored.startsWith(QLatin1Char('\'')) && !formula::iso_text_serial(stored, &serial);
    return plain ? stored : QLatin1Char('\'') + stored;
}

TypedCell read_typed_cell(const QString& raw) {
    TypedCell cell;
    if (raw.isEmpty())
        return cell;
    if (raw.startsWith(QLatin1Char('='))) {
        cell.text = formula_for_file(raw);
        if (cell.text.isEmpty()) { // a lone "="
            cell.kind = TypedCell::Kind::Text;
            cell.text = raw;
        } else {
            cell.kind = TypedCell::Kind::Formula;
        }
        return cell;
    }

    const formula::Value v = formula::literal_value(raw);
    if (v.is_bool()) {
        cell.kind = TypedCell::Kind::Bool;
        cell.boolean = v.boolean;
        return cell;
    }
    if (v.is_error()) {
        cell.kind = TypedCell::Kind::Error;
        cell.text = v.text;
        return cell;
    }
    if (v.is_number()) {
        const QString t = raw.trimmed();
        if (is_long_identifier(t)) {
            cell.kind = TypedCell::Kind::Text;
            cell.text = t;
            return cell;
        }
        cell.kind = TypedCell::Kind::Number;
        cell.number = v.number;
        const qsizetype dot = t.indexOf(QLatin1Char('.'));
        int decimals = 0;
        if (dot >= 0)
            for (qsizetype i = dot + 1; i < t.size() && t[i].isDigit(); ++i)
                ++decimals;
        decimals = std::min(decimals, 30); // the most a number format takes
        const QString frac = decimals > 0 ? QLatin1Char('.') + QString(decimals, QLatin1Char('0')) : QString();
        if (t.endsWith(QLatin1Char('%'))) {
            cell.format = QStringLiteral("0") + frac + QLatin1Char('%');
            cell.format_kind = NumberKind::Percent;
            return cell;
        }
        const bool parens = t.startsWith(QLatin1Char('(')) && t.endsWith(QLatin1Char(')'));
        QString currency;
        for (const QChar ch : t) {
            if (ch == QLatin1Char('$')) {
                currency = QStringLiteral("$");
                break;
            }
            if (ch == QChar(0x20AC) || ch == QChar(0x00A3) || ch == QChar(0x00A5) || ch == QChar(0x20B9)) {
                currency = QStringLiteral("\"") + ch + QStringLiteral("\"");
                break;
            }
        }
        if (!t.contains(QLatin1Char(',')) && !parens && currency.isEmpty()) {
            // "007": the number 7, shown the way it was typed.
            if (t.size() > 1 && t.size() <= kNumberDigits && t.startsWith(QLatin1Char('0')) &&
                std::all_of(t.cbegin(), t.cend(), [](QChar ch) { return ch.isDigit(); })) {
                cell.format = QString(t.size(), QLatin1Char('0'));
                cell.format_kind = NumberKind::Number;
            }
            return cell;
        }
        const QString body = currency + QStringLiteral("#,##0") + frac;
        cell.format = parens ? body + QStringLiteral(";(") + body + QLatin1Char(')') : body;
        cell.format_kind = currency.isEmpty() ? NumberKind::Number : NumberKind::Currency;
        return cell;
    }

    const bool forced = raw.startsWith(QLatin1Char('\''));
    double serial = 0.0;
    const bool date = raw.contains(QLatin1Char('-'));
    // A day Excel's calendar cannot hold (before March 1900, see number_cell_text) stays text.
    if (!forced && formula::iso_text_serial(raw, &serial) && (!date || (serial >= 61.0 && serial < kLastSerial))) {
        const QString t = raw.trimmed();
        const bool time = t.contains(QLatin1Char(':'));
        cell.kind = TypedCell::Kind::Number;
        cell.number = serial;
        cell.format_kind = NumberKind::DateTime;
        cell.counts_days = date;
        const QString clock =
            t.contains(QLatin1Char('.')) ? QStringLiteral("hh:mm:ss.000") : QStringLiteral("hh:mm:ss");
        cell.format = date && time ? QStringLiteral("yyyy-mm-dd ") + clock
                      : date       ? QStringLiteral("yyyy-mm-dd")
                                   : clock;
        return cell;
    }
    cell.kind = TypedCell::Kind::Text;
    cell.text = forced ? raw.mid(1) : raw;
    if (cell.text.isEmpty())
        cell.kind = TypedCell::Kind::Empty;
    return cell;
}

} // namespace fincept::screens::xlsx
