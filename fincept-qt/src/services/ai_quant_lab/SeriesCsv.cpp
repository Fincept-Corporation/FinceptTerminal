// SeriesCsv.cpp — see SeriesCsv.h.

#include "services/ai_quant_lab/SeriesCsv.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QHash>
#include <QLocale>
#include <QRegularExpression>
#include <QStringDecoder>
#include <QTimeZone>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <optional>

namespace fincept::services::quant {

namespace series_csv_detail {

constexpr double kScvNan = std::numeric_limits<double>::quiet_NaN();
constexpr int kScvMaxRows = 200000;
constexpr int kScvMaxColumns = 400;

QString scv_shorten(const QString& s) {
    const QString t = s.simplified();
    return t.size() > 40 ? t.left(40) + QStringLiteral("…") : t;
}

struct Record {
    int line = 0; ///< where it starts in the file, from 1
    QStringList cells;
};

/// Text of the file; nullopt when it is no text.
std::optional<QString> scv_decode(const QByteArray& raw) {
    if (raw.startsWith("\xFF\xFE") || raw.startsWith("\xFE\xFF")) {
        QStringDecoder utf16(QStringDecoder::Utf16);
        return QString(utf16.decode(raw));
    }
    if (raw.left(4096).contains('\0'))
        return std::nullopt;
    QStringDecoder utf8(QStringDecoder::Utf8);
    const QString text = utf8.decode(raw);
    return utf8.hasError() ? QString::fromLocal8Bit(raw) : text;
}

/// The records of a CSV text (RFC 4180: a quoted cell can hold the separator and line breaks).
QVector<Record> scv_records(const QString& text, QChar separator, int first_line, int max_records) {
    QVector<Record> out;
    Record rec{first_line, {}};
    QString cell;
    bool quoted = false;
    int line = first_line;
    const auto end_cell = [&]() {
        rec.cells << cell.trimmed();
        cell.clear();
    };
    const auto end_record = [&]() {
        end_cell();
        const bool empty =
            std::all_of(rec.cells.begin(), rec.cells.end(), [](const QString& c) { return c.isEmpty(); });
        if (!empty && !rec.cells.first().startsWith(QLatin1Char('#')))
            out << rec;
        rec = Record{line + 1, {}};
    };
    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar c = text[i];
        if (quoted) {
            if (c == QLatin1Char('"')) {
                if (i + 1 < text.size() && text[i + 1] == QLatin1Char('"')) {
                    cell += c;
                    ++i;
                } else {
                    quoted = false;
                }
            } else {
                if (c == QLatin1Char('\n'))
                    ++line;
                cell += c;
            }
        } else if (c == QLatin1Char('"') && cell.trimmed().isEmpty()) {
            cell.clear();
            quoted = true;
        } else if (c == separator) {
            end_cell();
        } else if (c == QLatin1Char('\n')) {
            end_record();
            ++line;
            if (out.size() >= max_records)
                return out;
        } else if (c != QLatin1Char('\r')) {
            cell += c;
        }
    }
    if (!cell.isEmpty() || !rec.cells.isEmpty())
        end_record();
    return out;
}

/// The separator that cuts the first lines into the most columns, the same number in most of them.
QChar scv_separator(const QString& text) {
    QChar best = QLatin1Char(',');
    double best_score = 0;
    for (const char c : {';', '\t', ',', '|'}) {
        const QVector<Record> head = scv_records(text.left(200000), QLatin1Char(c), 1, 30);
        QHash<qsizetype, int> widths;
        for (const Record& r : head)
            ++widths[r.cells.size()];
        double score = 0;
        for (auto it = widths.cbegin(); it != widths.cend(); ++it)
            if (it.key() > 1)
                score = std::max(score, double(it.value()) * 1000 + double(it.key()));
        if (score > best_score) {
            best_score = score;
            best = QLatin1Char(c);
        }
    }
    return best;
}

bool scv_missing(const QString& cell) {
    static const QStringList kEmpty{QStringLiteral("-"),    QStringLiteral("--"),  QStringLiteral("—"),
                                    QStringLiteral("–"),    QStringLiteral("n/a"), QStringLiteral("na"),
                                    QStringLiteral("nan"),  QStringLiteral("nil"), QStringLiteral("null"),
                                    QStringLiteral("none"), QStringLiteral("#n/a")};
    return cell.isEmpty() || kEmpty.contains(cell, Qt::CaseInsensitive);
}

struct Number {
    double value = 0;
    bool percent = false;
};

/// "1,234.50", "1.234,50", "(12.5)", "$ 1 234", "-0.8%". `comma`: the decimal sign of this file.
std::optional<Number> scv_number(QString s, bool comma) {
    s = s.trimmed();
    Number n;
    bool negative = false;
    if (s.startsWith(QLatin1Char('(')) && s.endsWith(QLatin1Char(')'))) {
        negative = true;
        s = s.mid(1, s.size() - 2).trimmed();
    }
    if (s.endsWith(QLatin1Char('%'))) {
        n.percent = true;
        s.chop(1);
    }
    s.replace(QChar(0x2212), QLatin1Char('-'));
    static const QRegularExpression kDecoration(QStringLiteral("[\\s'’\\x{00A0}\\x{202F}\\p{Sc}]"));
    s.remove(kDecoration);
    static const QRegularExpression kPoint(
        QStringLiteral("\\A[+-]?(?:\\d{1,3}(?:,\\d{2,3})*|\\d*)(?:\\.\\d*)?(?:[eE][+-]?\\d+)?\\z"));
    static const QRegularExpression kComma(
        QStringLiteral("\\A[+-]?(?:\\d{1,3}(?:\\.\\d{3})*|\\d*)(?:,\\d*)?(?:[eE][+-]?\\d+)?\\z"));
    if (!(comma ? kComma : kPoint).match(s).hasMatch())
        return std::nullopt;
    s.remove(QLatin1Char(comma ? '.' : ','));
    if (comma)
        s.replace(QLatin1Char(','), QLatin1Char('.'));
    bool ok = false;
    n.value = QLocale::c().toDouble(s, &ok);
    if (!ok || !std::isfinite(n.value))
        return std::nullopt;
    if (negative)
        n.value = -n.value;
    return n;
}

// ── Dates ────────────────────────────────────────────────────────────────────

struct DateParts {
    enum class Form { Known, Numeric, None } form = Form::None;
    QDate date;                 ///< Known
    int a = 0, b = 0, year = 0; ///< Numeric: "a/b/year", which is the day is still open
};

int scv_year(int y) {
    return y >= 100 ? y : y < 70 ? 2000 + y : 1900 + y;
}

DateParts scv_date(const QString& cell) {
    DateParts d;
    const auto known = [&d](const QDate& date) {
        if (date.isValid()) {
            d.form = DateParts::Form::Known;
            d.date = date;
        }
        return d;
    };
    static const QRegularExpression kIso(QStringLiteral("\\A(\\d{4})[-/.](\\d{1,2})[-/.](\\d{1,2})(?:[T ].*)?\\z"));
    static const QRegularExpression kPlain(QStringLiteral("\\A((?:19|20)\\d{2})(\\d{2})(\\d{2})\\z"));
    static const QRegularExpression kNumeric(
        QStringLiteral("\\A(\\d{1,2})([-/.])(\\d{1,2})\\2(\\d{4}|\\d{2})(?:[T ,].*)?\\z"));
    static const QRegularExpression kDayName(
        QStringLiteral("\\A(\\d{1,2})[-/ .]+([A-Za-z]{3,9})\\.?[-/ ,]+(\\d{4}|\\d{2})\\b.*\\z"));
    static const QRegularExpression kNameDay(
        QStringLiteral("\\A([A-Za-z]{3,9})\\.?[- ]+(\\d{1,2})(?:st|nd|rd|th)?,?[- ]+(\\d{4})\\b.*\\z"));
    if (const auto m = kIso.match(cell); m.hasMatch())
        return known(QDate(m.captured(1).toInt(), m.captured(2).toInt(), m.captured(3).toInt()));
    if (const auto m = kPlain.match(cell); m.hasMatch())
        return known(QDate(m.captured(1).toInt(), m.captured(2).toInt(), m.captured(3).toInt()));
    if (const auto m = kNumeric.match(cell); m.hasMatch()) {
        const int a = m.captured(1).toInt(), b = m.captured(3).toInt(), y = scv_year(m.captured(4).toInt());
        if (m.captured(2) == QLatin1String(".")) // written so only where the day comes first
            return known(QDate(y, b, a));
        if (a < 1 || b < 1 || a > 31 || b > 31 || (a > 12 && b > 12))
            return d;
        d = {DateParts::Form::Numeric, {}, a, b, y};
        return d;
    }
    const auto month_of = [](const QString& name) {
        static const QStringList kMonths{"jan", "feb", "mar", "apr", "may", "jun",
                                         "jul", "aug", "sep", "oct", "nov", "dec"};
        return static_cast<int>(kMonths.indexOf(name.left(3).toLower())) + 1;
    };
    if (const auto m = kDayName.match(cell); m.hasMatch())
        return known(QDate(scv_year(m.captured(3).toInt()), month_of(m.captured(2)), m.captured(1).toInt()));
    if (const auto m = kNameDay.match(cell); m.hasMatch())
        return known(QDate(m.captured(3).toInt(), month_of(m.captured(1)), m.captured(2).toInt()));
    return d;
}

/// Seconds or milliseconds since 1970 as a date (years 1990 to 2100).
QDate scv_epoch(double v) {
    const double seconds = v > 1e11 ? v / 1000.0 : v;
    if (seconds < 631152000.0 || seconds > 4102444800.0)
        return {};
    return QDateTime::fromSecsSinceEpoch(static_cast<qint64>(seconds), QTimeZone::UTC).date();
}

/// −1 / 0 / +1: does the sequence fall, neither, or rise all the way (equal neighbours allowed)?
int scv_direction(const QVector<QDate>& d) {
    bool up = true, down = true;
    for (qsizetype i = 1; i < d.size(); ++i) {
        up = up && d[i] >= d[i - 1];
        down = down && d[i] <= d[i - 1];
    }
    return up ? 1 : down ? -1 : 0;
}

struct DateColumn {
    QString error;
    QVector<QDate> dates; ///< one per record; invalid where the cell is no date
};

/// Column `c` as dates. Empty `dates` and `error`: it is no date column.
DateColumn scv_date_column(const QVector<Record>& rows, int c, const QString& name) {
    DateColumn out;
    QVector<DateParts> parts;
    QVector<QDate> epochs;
    int filled = 0, found = 0, epoch = 0;
    static const QRegularExpression kTimeName(QStringLiteral("date|time|timestamp|day"),
                                              QRegularExpression::CaseInsensitiveOption);
    const bool named = kTimeName.match(name).hasMatch();
    for (const Record& r : rows) {
        const QString cell = r.cells.value(c);
        DateParts d;
        QDate e;
        if (!scv_missing(cell)) {
            ++filled;
            d = scv_date(cell);
            if (d.form != DateParts::Form::None)
                ++found;
            bool number = false;
            const double v = cell.toDouble(&number);
            if (named && number) {
                e = scv_epoch(v);
                if (e.isValid())
                    ++epoch;
            }
        }
        parts << d;
        epochs << e;
    }
    // A total or a remark at the end is no reason to give the column up.
    const auto most = [filled](int n) { return n > 0 && n * 10 >= filled * 9; };
    if (most(epoch) && !most(found)) {
        out.dates = epochs;
        return out;
    }
    if (!most(found))
        return out;

    int day_first = -1, month_first = -1; // the row that proves it
    bool open = false;
    for (int i = 0; i < parts.size(); ++i) {
        if (parts[i].form != DateParts::Form::Numeric)
            continue;
        open = true;
        if (parts[i].a > 12 && day_first < 0)
            day_first = i;
        if (parts[i].b > 12 && month_first < 0)
            month_first = i;
    }
    const auto read = [&parts](bool day) {
        QVector<QDate> d;
        for (const DateParts& p : parts)
            d << (p.form == DateParts::Form::Numeric ? QDate(p.year, day ? p.b : p.a, day ? p.a : p.b) : p.date);
        return d;
    };
    if (day_first >= 0 && month_first >= 0) {
        out.error = QCoreApplication::translate(
                        "QuantSeriesCsv", "The dates are written in two ways: “%1” (line %2) has the day first, “%3” "
                                          "(line %4) the month. Write them all as 2026-03-04.")
                        .arg(rows[day_first].cells.value(c), QString::number(rows[day_first].line),
                             rows[month_first].cells.value(c), QString::number(rows[month_first].line));
        return out;
    }
    if (!open) {
        out.dates = read(true);
        return out;
    }
    if (day_first >= 0 || month_first >= 0) {
        out.dates = read(day_first >= 0);
        return out;
    }
    // Nothing above 12 anywhere: the right reading is the one that runs forwards or backwards.
    const auto valid = [](QVector<QDate> d) {
        d.removeIf([](const QDate& x) { return !x.isValid(); });
        return d;
    };
    const bool day_runs = scv_direction(valid(read(true))) != 0;
    const bool month_runs = scv_direction(valid(read(false))) != 0;
    if (day_runs == month_runs) {
        const auto first = std::find_if(parts.begin(), parts.end(),
                                        [](const DateParts& p) { return p.form == DateParts::Form::Numeric; });
        out.error = QCoreApplication::translate("QuantSeriesCsv",
                                                "Is “%1” the day or the month first? The file does not tell. Write the "
                                                "dates as 2026-03-04.")
                        .arg(rows[first - parts.begin()].cells.value(c));
        return out;
    }
    out.dates = read(day_runs);
    return out;
}

bool scv_is_text(const QString& cell, bool comma) {
    return !scv_missing(cell) && !scv_number(cell, comma) && scv_date(cell).form == DateParts::Form::None;
}

} // namespace series_csv_detail

using namespace series_csv_detail;

QStringList CsvSeries::names() const {
    QStringList out;
    for (const CsvColumn& c : columns)
        out << c.name;
    return out;
}

int CsvSeries::find(const QString& name) const {
    for (int i = 0; i < columns.size(); ++i)
        if (columns[i].name.compare(name.trimmed(), Qt::CaseInsensitive) == 0)
            return i;
    return -1;
}

CsvSeries parse_series_csv(const QByteArray& raw) {
    CsvSeries out;
    const auto fail = [&out](const QString& why) {
        out = {};
        out.error = why;
        return out;
    };
    if (raw.trimmed().isEmpty())
        return fail(QCoreApplication::translate("QuantSeriesCsv", "The file is empty."));
    if (raw.startsWith("PK\x03\x04") || raw.startsWith("\xD0\xCF\x11\xE0"))
        return fail(QCoreApplication::translate("QuantSeriesCsv", "This is an Excel workbook, not a CSV file. In "
                                                                  "Excel, use Save As and choose CSV."));
    if (raw.size() > kSeriesCsvMaxBytes)
        return fail(QCoreApplication::translate("QuantSeriesCsv", "The file is larger than %1 MB.")
                        .arg(kSeriesCsvMaxBytes / (1024LL * 1024)));
    const std::optional<QString> decoded = scv_decode(raw);
    if (!decoded)
        return fail(QCoreApplication::translate("QuantSeriesCsv", "This is not a text file. Choose a CSV file."));
    QString text = *decoded;
    text.remove(QChar(QChar::ByteOrderMark));
    int first_line = 1;
    QChar separator;
    // "sep=;" — how Excel is told the separator.
    static const QRegularExpression kSep(QStringLiteral("\\A\"?sep=(.)\"?\\r?\\n"),
                                         QRegularExpression::CaseInsensitiveOption);
    if (const auto m = kSep.match(text); m.hasMatch()) {
        separator = m.captured(1).at(0);
        text = text.mid(m.capturedEnd());
        first_line = 2;
    } else {
        separator = scv_separator(text);
    }

    QVector<Record> rows = scv_records(text, separator, first_line, kScvMaxRows + 2);
    if (rows.size() > kScvMaxRows)
        return fail(QCoreApplication::translate("QuantSeriesCsv", "The file has more than %1 rows.")
                        .arg(QLocale().toString(kScvMaxRows)));
    if (rows.isEmpty())
        return fail(QCoreApplication::translate("QuantSeriesCsv", "The file is empty."));

    // Decimal comma: only possible where the comma is not the separator. "1.234,5" or "0,35" prove it.
    bool comma = false;
    if (separator != QLatin1Char(',')) {
        static const QRegularExpression kDecimalComma(QStringLiteral("\\A[(+-]?\\D?[\\d.\\s]*\\d,\\d+\\s*[%)]?\\z"));
        static const QRegularExpression kDecimalPoint(QStringLiteral("\\A[(+-]?\\D?[\\d,\\s]*\\d\\.\\d+\\s*[%)]?\\z"));
        static const QRegularExpression kGroups(QStringLiteral("\\A[+-]?\\d{1,3}(?:[.,]\\d{3})+\\z"));
        int commas = 0, points = 0;
        for (const Record& r : std::as_const(rows))
            for (const QString& cell : r.cells) {
                if (kGroups.match(cell).hasMatch() || scv_date(cell).form != DateParts::Form::None)
                    continue; // "1.234" says nothing, "1.2.2026" is a date
                commas += kDecimalComma.match(cell).hasMatch();
                points += kDecimalPoint.match(cell).hasMatch();
            }
        comma = commas > points;
    }

    // Column names: the first line, when it holds words. Further lines of words under it (units, a
    // second header) are not data either.
    qsizetype width = 0;
    for (const Record& r : std::as_const(rows))
        width = std::max(width, r.cells.size());
    if (width > kScvMaxColumns)
        return fail(
            QCoreApplication::translate("QuantSeriesCsv", "The file has more than %1 columns.").arg(kScvMaxColumns));
    QStringList names;
    const auto has_text = [comma](const Record& r) {
        return std::any_of(r.cells.begin(), r.cells.end(), [comma](const QString& c) { return scv_is_text(c, comma); });
    };
    if (has_text(rows.first())) {
        names = rows.takeFirst().cells;
        const auto has_number = [comma](const Record& r) {
            return std::any_of(r.cells.begin(), r.cells.end(),
                               [comma](const QString& c) { return !scv_missing(c) && scv_number(c, comma); });
        };
        qsizetype words = 0;
        while (words < std::min<qsizetype>(3, rows.size()) && !has_number(rows[words]))
            ++words;
        if (words < rows.size() && has_number(rows[words]))
            rows.remove(0, words);
    }
    if (rows.isEmpty())
        return fail(QCoreApplication::translate("QuantSeriesCsv", "The file has column names but no rows."));
    QHash<QString, int> used;
    for (int c = 0; c < width; ++c) {
        QString name = names.value(c).simplified();
        if (name.isEmpty())
            name = QCoreApplication::translate("QuantSeriesCsv", "Column %1").arg(c + 1);
        if (const int n = ++used[name.toLower()]; n > 1)
            name += QStringLiteral(" (%1)").arg(n);
        if (c < names.size())
            names[c] = name;
        else
            names << name;
    }

    // The dates.
    int date_column = -1;
    DateColumn dates;
    for (int c = 0; c < width && date_column < 0; ++c) {
        dates = scv_date_column(rows, c, names[c]);
        if (!dates.error.isEmpty())
            return fail(dates.error);
        if (!dates.dates.isEmpty())
            date_column = c;
    }
    QVector<int> order(rows.size());
    std::iota(order.begin(), order.end(), 0);
    if (date_column >= 0) {
        QStringList dropped;
        order.removeIf([&](int i) {
            if (dates.dates[i].isValid())
                return false;
            if (dropped.size() < 3)
                dropped << QCoreApplication::translate("QuantSeriesCsv", "line %1 (“%2”)")
                               .arg(rows[i].line)
                               .arg(scv_shorten(rows[i].cells.value(date_column)));
            else if (dropped.size() == 3)
                dropped << QStringLiteral("…");
            return true;
        });
        if (!dropped.isEmpty())
            out.notes << QCoreApplication::translate("QuantSeriesCsv", "Left out, because there is no date: %1.")
                             .arg(dropped.join(QStringLiteral(", ")));
        // A file that runs backwards has its last row of a day first.
        QVector<QDate> d;
        for (const int i : std::as_const(order))
            d << dates.dates[i];
        if (scv_direction(d) < 0)
            std::reverse(order.begin(), order.end());
        std::stable_sort(order.begin(), order.end(),
                         [&dates](int a, int b) { return dates.dates[a] < dates.dates[b]; });
        QVector<int> last_of_day;
        for (const int i : std::as_const(order)) {
            if (!last_of_day.isEmpty() && dates.dates[last_of_day.last()] == dates.dates[i])
                last_of_day.last() = i;
            else
                last_of_day << i;
        }
        if (last_of_day.size() < order.size())
            out.notes << QCoreApplication::translate(
                "QuantSeriesCsv", "Several rows have the same date: the last one of each day is used.");
        order = last_of_day;
        for (const int i : std::as_const(order))
            out.dates << dates.dates[i];
    }
    out.rows = static_cast<int>(order.size());

    // The numbers.
    for (int c = 0; c < width; ++c) {
        if (c == date_column)
            continue;
        CsvColumn column;
        column.name = names[c];
        int numbers = 0, filled = 0;
        for (const int i : std::as_const(order)) {
            const QString cell = rows[i].cells.value(c);
            double v = kScvNan;
            if (!scv_missing(cell)) {
                ++filled;
                if (const auto n = scv_number(cell, comma)) {
                    ++numbers;
                    v = n->value;
                    column.percent = column.percent || n->percent;
                } else if (column.error.isEmpty()) {
                    column.error =
                        QCoreApplication::translate("QuantSeriesCsv", "Line %1: “%2” in column “%3” is not a number.")
                            .arg(QString::number(rows[i].line), scv_shorten(cell), column.name);
                }
            }
            column.values << v;
        }
        if (numbers > 0 && numbers * 2 >= filled) // else a column of words
            out.columns << column;
    }
    if (out.columns.isEmpty())
        return fail(QCoreApplication::translate("QuantSeriesCsv", "No column of the file holds numbers."));
    return out;
}

CsvValues guess_values(const CsvColumn& column) {
    if (column.percent)
        return CsvValues::ReturnsPercent;
    QVector<double> size;
    bool positive = true;
    for (const double v : column.values)
        if (std::isfinite(v)) {
            positive = positive && v > 0;
            size << std::abs(v);
        }
    if (positive || size.isEmpty())
        return CsvValues::Prices;
    std::nth_element(size.begin(), size.begin() + size.size() / 2, size.end());
    return size[size.size() / 2] > 0.2 ? CsvValues::ReturnsPercent : CsvValues::Returns;
}

namespace series_csv_detail {
QString scv_key(const QString& name) {
    QString k = name.toLower();
    static const QRegularExpression kNoise(QStringLiteral("[^a-z]"));
    return k.remove(kNoise);
}

int scv_find(const CsvSeries& file, std::initializer_list<const char*> keys) {
    for (const char* key : keys)
        for (int i = 0; i < file.columns.size(); ++i)
            if (scv_key(file.columns[i].name) == QLatin1String(key))
                return i;
    return -1;
}
} // namespace series_csv_detail

int default_column(const CsvSeries& file) {
    if (file.columns.isEmpty())
        return -1;
    const int named = scv_find(file, {"adjclose", "adjustedclose", "close", "closeprice", "closingprice", "ltp", "last",
                                      "price", "nav", "value", "equity", "return", "returns", "dailyreturn"});
    if (named >= 0)
        return named;
    static const QStringList kNot{"open", "high", "low", "volume", "vol", "quantity", "shares", "index", "id", "no"};
    for (int i = 0; i < file.columns.size(); ++i)
        if (!kNot.contains(scv_key(file.columns[i].name)))
            return i;
    return 0;
}

CsvPick pick_series(const CsvSeries& file, const QStringList& names, CsvValues kind, int min_rows) {
    CsvPick out;
    const auto fail = [&out](const QString& why) {
        out = {};
        out.error = why;
        return out;
    };
    if (!file.ok())
        return fail(file.error);
    QVector<int> columns;
    for (const QString& name : names) {
        const int c = file.find(name);
        if (c < 0)
            return fail(QCoreApplication::translate("QuantSeriesCsv", "The file has no column “%1”. It has: %2.")
                            .arg(name, file.names().join(QStringLiteral(", "))));
        if (!file.columns[c].error.isEmpty())
            return fail(file.columns[c].error);
        if (!columns.contains(c))
            columns << c;
    }
    if (columns.isEmpty())
        return fail(QCoreApplication::translate("QuantSeriesCsv", "Choose a column of the file."));

    QVector<int> rows;
    for (int r = 0; r < file.rows; ++r)
        if (std::all_of(columns.begin(), columns.end(),
                        [&](int c) { return std::isfinite(file.columns[c].values[r]); }))
            rows << r;
    if (rows.size() < min_rows)
        return fail(
            QCoreApplication::translate("QuantSeriesCsv", "Only %1 rows have a value in %2. At least %3 are needed.")
                .arg(QString::number(rows.size()), names.join(QStringLiteral(", ")), QString::number(min_rows)));
    if (rows.size() < file.rows)
        out.notes << QCoreApplication::translate("QuantSeriesCsv", "%1 rows without a value were left out.")
                         .arg(file.rows - rows.size());
    out.notes = file.notes + out.notes;
    const auto when = [&file](int r) {
        return file.dates.isEmpty() ? QCoreApplication::translate("QuantSeriesCsv", "row %1").arg(r + 1)
                                    : file.dates[r].toString(Qt::ISODate);
    };

    for (const int c : std::as_const(columns)) {
        const CsvColumn& column = file.columns[c];
        QVector<double> close;
        if (kind == CsvValues::Prices) {
            for (const int r : std::as_const(rows)) {
                if (column.values[r] <= 0)
                    return fail(QCoreApplication::translate("QuantSeriesCsv",
                                                            "“%1” is %2 on %3. A price is above zero: if these are "
                                                            "returns, choose that under “Values are”.")
                                    .arg(column.name, QLocale().toString(column.values[r]), when(r)));
                close << column.values[r];
            }
        } else {
            QVector<double> size;
            for (const int r : std::as_const(rows))
                size << std::abs(column.values[r]);
            std::nth_element(size.begin(), size.begin() + size.size() / 2, size.end());
            if (kind == CsvValues::Returns && size[size.size() / 2] > 0.2)
                return fail(QCoreApplication::translate("QuantSeriesCsv",
                                                        "The usual size of “%1” is %2, which as a fraction would be "
                                                        "%3% a day. If these are percentages, choose that under "
                                                        "“Values are”.")
                                .arg(column.name, QLocale().toString(size[size.size() / 2], 'g', 3),
                                     QLocale().toString(size[size.size() / 2] * 100, 'f', 0)));
            close << 100.0; // the day before the first return
            for (const int r : std::as_const(rows)) {
                const double ret = column.values[r] / (kind == CsvValues::ReturnsPercent ? 100.0 : 1.0);
                if (ret <= -1.0)
                    return fail(QCoreApplication::translate("QuantSeriesCsv",
                                                            "“%1” is %2 on %3: a loss of 100% or more leaves no "
                                                            "series to analyse.")
                                    .arg(column.name, QLocale().toString(column.values[r]), when(r)));
                close << close.last() * (1.0 + ret);
            }
        }
        out.names << column.name;
        out.close << close;
    }
    if (!file.dates.isEmpty()) {
        if (kind != CsvValues::Prices) { // the last weekday before the first return
            QDate before = file.dates[rows.first()].addDays(-1);
            while (before.dayOfWeek() > 5)
                before = before.addDays(-1);
            out.dates << before;
        }
        for (const int r : std::as_const(rows))
            out.dates << file.dates[r];
    }

    if (kind == CsvValues::Prices) {
        // Open, high and low belong to the close of the same file; along with an adjusted close they
        // are adjusted by the same factor.
        const QString key = scv_key(out.names.first());
        const bool adjusted = key == QLatin1String("adjclose") || key == QLatin1String("adjustedclose");
        const int raw_close = scv_find(file, {"close", "closeprice", "closingprice"});
        const auto side = [&](std::initializer_list<const char*> keys, bool price) {
            const int c = scv_find(file, keys);
            QVector<double> v;
            if (c < 0 || !file.columns[c].error.isEmpty() || (price && adjusted && raw_close < 0))
                return v;
            for (int i = 0; i < rows.size(); ++i) {
                const int r = rows[i];
                double x = file.columns[c].values[r];
                if (price && adjusted)
                    x *= out.close.first()[i] / file.columns[raw_close].values[r];
                if (!std::isfinite(x) || (price ? x <= 0 : x < 0))
                    return QVector<double>(); // with gaps it is no series
                v << x;
            }
            return v;
        };
        if (adjusted || raw_close < 0 || columns.first() == raw_close) {
            out.open = side({"open", "openprice"}, true);
            out.high = side({"high", "highprice"}, true);
            out.low = side({"low", "lowprice"}, true);
            out.volume = side({"volume", "vol", "tottrdqty", "quantity"}, false);
        }
    }
    return out;
}

} // namespace fincept::services::quant
