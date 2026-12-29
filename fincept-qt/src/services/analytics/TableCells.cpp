#include "services/analytics/TableCells.h"

#include <QDate>
#include <QDateTime>
#include <QMetaType>

#include <algorithm>
#include <array>
#include <cmath>

namespace fincept::services::analytics {

namespace {

constexpr double kTcNone = std::numeric_limits<double>::quiet_NaN();
constexpr double kTcDay = 86400000.0;
/// More digits in a row than this are an identifier, not a quantity (and a double cannot hold them).
constexpr int kTcLongest = 15;

inline bool tc_digit(QChar c) {
    return c.unicode() >= u'0' && c.unicode() <= u'9';
}

inline bool tc_space(QChar c) {
    const char16_t u = c.unicode();
    return u == u' ' || u == u'\t' || u == 0x00A0 || u == 0x202F || u == 0x2009 || u == 0xFEFF || u == u'\r' ||
           u == u'\n';
}

inline char16_t tc_lower(QChar c) {
    const char16_t u = c.unicode();
    return u >= u'A' && u <= u'Z' ? static_cast<char16_t>(u + 32) : u;
}

inline bool tc_letter(QChar c) {
    const char16_t u = tc_lower(c);
    return u >= u'a' && u <= u'z';
}

bool tc_is(QStringView s, const char* lower) {
    qsizetype i = 0;
    for (; i < s.size() && lower[i]; ++i) {
        if (tc_lower(s.at(i)) != static_cast<char16_t>(static_cast<unsigned char>(lower[i])))
            return false;
    }
    return i == s.size() && !lower[i];
}

double tc_pow10(int e) {
    static constexpr double kPow[] = {1e0,  1e1,  1e2,  1e3,  1e4,  1e5,  1e6,  1e7,  1e8,  1e9,  1e10, 1e11,
                                      1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22};
    return e >= 0 && e <= 22 ? kPow[e] : std::pow(10.0, e);
}

/// Moves through the text; every take_... leaves it where it was when it finds nothing.
struct TcScan {
    QStringView s{};
    qsizetype at = 0;

    bool done() const { return at >= s.size(); }
    QChar peek() const { return at < s.size() ? s.at(at) : QChar(); }
    void spaces() {
        while (at < s.size() && tc_space(s.at(at)))
            ++at;
    }
    bool take(char16_t c) {
        if (at < s.size() && s.at(at).unicode() == c) {
            ++at;
            return true;
        }
        return false;
    }
    /// 1 to `most` digits; -1 when there are none or more.
    int number(int most, int* digits = nullptr) {
        const qsizetype from = at;
        int v = 0;
        while (at < s.size() && tc_digit(s.at(at)) && at - from <= most)
            v = 10 * v + (s.at(at++).unicode() - u'0');
        const int n = static_cast<int>(at - from);
        if (digits)
            *digits = n;
        if (n == 0 || n > most) {
            at = from;
            return -1;
        }
        return v;
    }
};

// ── Numbers ──────────────────────────────────────────────────────────────────

quint32 tc_pack(char16_t a, char16_t b = 0, char16_t c = 0) {
    return static_cast<quint32>(a & 0xFF) | static_cast<quint32>(b & 0xFF) << 8 | static_cast<quint32>(c & 0xFF) << 16;
}

/// A sign alone is stored in the upper half, letters (with a "$" after them, if any) in the lower.
quint32 tc_take_currency(TcScan* t) {
    const QChar first = t->peek();
    if (first.unicode() == u'$' || (first.unicode() > 0x7F && first.category() == QChar::Symbol_Currency)) {
        ++t->at;
        return static_cast<quint32>(first.unicode()) << 24 | 0x1u << 23 |
               static_cast<quint32>(first.unicode() >> 8) << 8;
    }
    if (!tc_letter(first))
        return 0;
    qsizetype n = 0;
    while (t->at + n < t->s.size() && n < 4 && tc_letter(t->s.at(t->at + n)))
        ++n;
    const QStringView word = t->s.sliced(t->at, n);
    if (n <= 2 && t->at + n < t->s.size() && t->s.at(t->at + n).unicode() == u'$') { // US$, R$, HK$
        t->at += n + 1;
        return tc_pack(word.at(0).unicode(), n > 1 ? word.at(1).unicode() : u'$', n > 1 ? u'$' : u'\0');
    }
    static constexpr const char* kCodes[] = {"USD", "EUR", "GBP", "JPY", "CNY", "INR", "CHF", "CAD", "AUD",
                                             "NZD", "SEK", "NOK", "DKK", "PLN", "CZK", "HUF", "TRY", "ZAR",
                                             "BRL", "MXN", "KRW", "IDR", "SGD", "HKD", "TWD", "THB", "PHP",
                                             "VND", "MYR", "ILS", "AED", "SAR", "RUB", "BTC", "ETH"};
    if (n == 3) {
        for (const char* code : kCodes) {
            if (word.at(0).unicode() == static_cast<char16_t>(code[0]) &&
                word.at(1).unicode() == static_cast<char16_t>(code[1]) &&
                word.at(2).unicode() == static_cast<char16_t>(code[2])) {
                t->at += 3;
                return tc_pack(word.at(0).unicode(), word.at(1).unicode(), word.at(2).unicode());
            }
        }
    }
    if (n == 2 && (tc_is(word, "rs") || tc_is(word, "kr"))) {
        t->at += 2;
        t->take(u'.');
        return tc_pack(word.at(0).unicode(), word.at(1).unicode());
    }
    return 0;
}

struct TcGroups {
    static constexpr int kMost = 12;
    std::array<int, kMost + 1> digits{}; ///< in each run of digits
    std::array<char16_t, kMost> signs{}; ///< between them
    int count = 0;                       ///< of signs
};

/// Digits before the decimal sign: 1,234,567 or, in India, 12,34,567; or all in one run.
bool tc_grouped(const TcGroups& g, int groups) {
    if (groups == 1)
        return true;
    if (g.digits[0] < 1 || g.digits[0] > 3 || g.digits[groups - 1] != 3)
        return false;
    bool threes = true;
    bool twos = g.digits[0] <= 2;
    for (int i = 1; i + 1 < groups; ++i) {
        threes = threes && g.digits[i] == 3;
        twos = twos && g.digits[i] == 2;
    }
    return threes || twos;
}

/// Digits after the decimal sign when `decimal` is that sign; -1 = the text is no number then.
int tc_decimals(const TcGroups& g, char16_t decimal, bool leading_zero) {
    const bool has_decimal = g.count > 0 && g.signs[g.count - 1] == decimal;
    const int groupings = has_decimal ? g.count - 1 : g.count;
    for (int i = 0; i < groupings; ++i) {
        if (g.signs[i] == decimal || g.signs[i] != g.signs[0])
            return -1;
    }
    if (groupings > 0 && leading_zero)
        return -1; // "0,123" has no thousands
    if (!tc_grouped(g, groupings + 1))
        return -1;
    return has_decimal ? g.digits[g.count] : 0;
}

bool tc_number(QStringView s, CellReading* out) {
    TcScan t{s};
    const bool bracket = t.take(u'(');
    bool negative = bracket;
    const auto sign = [&t, &negative]() {
        if (t.take(u'-') || t.take(0x2212)) {
            negative = true;
            return true;
        }
        return t.take(u'+');
    };
    t.spaces();
    bool signed_ = sign();
    t.spaces();
    quint32 currency = 0;
    if (!tc_digit(t.peek()) && t.peek().unicode() != u'.' && t.peek().unicode() != u',') {
        currency = tc_take_currency(&t);
        if (!currency)
            return false;
        t.spaces();
        signed_ = signed_ || sign();
        t.spaces();
    }

    TcGroups g;
    quint64 digits = 0;
    int n = 0;
    int run = 0;
    const qsizetype body = t.at;
    const QChar first = t.peek();
    for (; !t.done(); ++t.at) {
        const QChar c = t.peek();
        if (tc_digit(c)) {
            if (n < 19)
                digits = 10 * digits + static_cast<quint64>(c.unicode() - u'0');
            ++n;
            ++run;
            continue;
        }
        char16_t u = c.unicode();
        if (tc_space(c))
            u = u' ';
        else if (u == 0x2019)
            u = u'\'';
        if (u != u'.' && u != u',' && u != u' ' && u != u'\'')
            break;
        const bool more = t.at + 1 < s.size() && tc_digit(s.at(t.at + 1));
        if (!more && (u == u' ' || u == u'\''))
            break; // a space before "%" or a currency
        if (g.count == TcGroups::kMost)
            return false;
        g.digits[g.count] = run;
        g.signs[g.count++] = u;
        run = 0;
    }
    g.digits[g.count] = run;
    if (n == 0)
        return false;
    const qsizetype body_end = t.at;

    const bool zero_first = first.unicode() == u'0';
    if (zero_first && g.digits[0] > 1)
        return false; // "00123" names something
    if (n > kTcLongest && g.count == 0)
        return false; // so does a run of twenty digits
    double scale = 1;
    if (tc_lower(t.peek()) == u'e') {
        TcScan e{s, t.at + 1};
        const bool down = e.take(u'-');
        if (!down)
            e.take(u'+');
        const int power = e.number(3);
        if (power >= 0) { // otherwise it may be "5EUR"
            scale = down ? 1 / tc_pow10(power) : tc_pow10(power);
            t.at = e.at;
        }
    }
    t.spaces();
    const bool percent = t.take(u'%') || t.take(0xFF05);
    t.spaces();
    if (!currency && !t.done() && t.peek().unicode() != u')' && t.peek().unicode() != u'-')
        currency = tc_take_currency(&t);
    t.spaces();
    if (bracket && !t.take(u')'))
        return false;
    if (!bracket && !signed_ && !t.done())
        negative = t.take(u'-') || negative; // "1,234.50-", as ledgers write it
    if (!t.done())
        return false;

    const int point = tc_decimals(g, u'.', zero_first && g.digits[0] == 1);
    const int comma = tc_decimals(g, u',', zero_first && g.digits[0] == 1);
    if (point < 0 && comma < 0)
        return false;
    const auto value = [&](int decimals) {
        if (decimals < 0)
            return kTcNone;
        double v = 0;
        if (n <= kTcLongest) { // both parts are exact, so the quotient is rounded once
            v = static_cast<double>(digits) / tc_pow10(decimals);
        } else {
            QString plain;
            for (qsizetype i = body; i < body_end; ++i) {
                if (tc_digit(s.at(i)))
                    plain.append(s.at(i));
            }
            v = plain.toDouble() / tc_pow10(decimals);
        }
        v *= scale;
        return negative ? -v : v;
    };
    out->kind = CellReading::Kind::Number;
    out->percent = percent;
    out->currency = currency;
    out->value = value(point);
    out->other = value(comma);
    return true;
}

// ── Dates ────────────────────────────────────────────────────────────────────

int tc_month(QStringView word) {
    static constexpr const char* kShort[] = {"jan", "feb", "mar", "apr", "may", "jun",
                                             "jul", "aug", "sep", "oct", "nov", "dec"};
    static constexpr const char* kLong[] = {"january", "february", "march",     "april",   "may",      "june",
                                            "july",    "august",   "september", "october", "november", "december"};
    if (word.size() < 3 || word.size() > 9)
        return 0;
    const char16_t first = tc_lower(word.at(0));
    for (int m = 0; m < 12; ++m) {
        if (first != static_cast<char16_t>(kShort[m][0]))
            continue;
        if (tc_is(word, kShort[m]) || tc_is(word, kLong[m]))
            return m + 1;
    }
    return tc_is(word, "sept") ? 9 : 0;
}

int tc_take_month(TcScan* t) {
    const qsizetype from = t->at;
    while (!t->done() && tc_letter(t->peek()))
        ++t->at;
    const int m = tc_month(t->s.sliced(from, t->at - from));
    if (m == 0)
        t->at = from;
    else
        t->take(u'.');
    return m;
}

/// A year of four digits, or of two: 70 to 99 are in the last century.
int tc_take_year(TcScan* t) {
    int digits = 0;
    const qsizetype from = t->at;
    const int y = t->number(4, &digits);
    if (y >= 0 && digits == 4)
        return y;
    if (y >= 0 && digits == 2)
        return y < 70 ? 2000 + y : 1900 + y;
    t->at = from;
    return -1;
}

/// Between the parts of a date: one of "/", "-", "." or spaces, with a comma where English has one.
char16_t tc_take_between(TcScan* t) {
    const char16_t u = t->peek().unicode();
    if (u == u'/' || u == u'-' || u == u'.') {
        ++t->at;
        return u;
    }
    const qsizetype from = t->at;
    t->take(u',');
    t->spaces();
    return t->at > from ? u' ' : u'\0';
}

/// The rest after a date: nothing, or a time of day. False when it is something else.
bool tc_take_time(TcScan* t, double* ms, bool* with_time) {
    *ms = 0;
    if (t->done())
        return true;
    if (!t->take(u'T') && !t->take(u't') && !tc_space(t->peek()) && !t->take(u','))
        return false;
    t->spaces();
    int h = t->number(2);
    if (h < 0 || h > 24 || !t->take(u':'))
        return false;
    const int m = t->number(2);
    if (m < 0 || m > 59)
        return false;
    double seconds = 0;
    if (t->take(u':')) {
        const int whole = t->number(2);
        if (whole < 0 || whole > 60)
            return false;
        seconds = whole;
        if (t->take(u'.') || t->take(u',')) {
            double place = 0.1;
            bool any = false;
            for (; tc_digit(t->peek()); ++t->at, place /= 10, any = true)
                seconds += place * (t->peek().unicode() - u'0');
            if (!any)
                return false;
        }
    }
    t->spaces();
    const char16_t half = tc_lower(t->peek());
    if ((half == u'a' || half == u'p') && t->at + 1 < t->s.size() && tc_lower(t->s.at(t->at + 1)) == u'm') {
        if (h < 1 || h > 12)
            return false;
        h = h % 12 + (half == u'p' ? 12 : 0);
        t->at += 2;
        t->spaces();
    }
    double offset = 0;
    if (t->take(u'Z') || t->take(u'z')) {
        // UTC
    } else if (t->s.size() - t->at == 3 && (tc_is(t->s.sliced(t->at), "utc") || tc_is(t->s.sliced(t->at), "gmt"))) {
        t->at += 3;
    } else if (t->peek().unicode() == u'+' || t->peek().unicode() == u'-') {
        const double way = t->take(u'-') ? -1 : 1;
        t->take(u'+');
        const int oh = t->number(2);
        t->take(u':');
        const int om = t->done() ? 0 : t->number(2);
        if (oh < 0 || oh > 14 || om < 0 || om > 59)
            return false;
        offset = way * (oh * 60 + om) * 60000.0;
    }
    if (!t->done())
        return false;
    *ms = (h * 3600.0 + m * 60.0 + seconds) * 1000.0 - offset;
    *with_time = true;
    return true;
}

bool tc_date(QStringView s, CellReading* out) {
    TcScan t{s};
    double first = kTcNone;
    double second = kTcNone;
    const auto once = [&first, &second](double day) { first = second = day; };

    if (tc_letter(t.peek())) {
        if (tc_lower(t.peek()) == u'q') { // Q1 2026
            ++t.at;
            const int q = t.number(1);
            tc_take_between(&t);
            int digits = 0;
            const int y = t.number(4, &digits);
            if (q < 1 || q > 4 || digits != 4 || !t.done())
                return false;
            once(day_start_ms(y, 3 * q - 2, 1));
        } else { // Jan 5, 2026 · Jan 2026 · Jan-26
            const int m = tc_take_month(&t);
            if (m == 0 || tc_take_between(&t) == 0)
                return false;
            const qsizetype here = t.at;
            const int d = t.number(2);
            if (d >= 1 && d <= 31 && tc_take_between(&t) != 0) {
                const int y = tc_take_year(&t);
                if (y < 0)
                    return false;
                once(day_start_ms(y, m, d));
            } else {
                t.at = here;
                const int y = tc_take_year(&t);
                if (y < 0 || !t.done())
                    return false;
                once(day_start_ms(y, m, 1));
            }
        }
    } else {
        int digits = 0;
        const int a = t.number(4, &digits);
        if (a < 0 || digits == 3)
            return false;
        if (digits == 4) { // 2026-03-04 · 2026/03 · 2026Q1 · 2026-Q1
            const char16_t between = tc_take_between(&t);
            if (tc_lower(t.peek()) == u'q') {
                ++t.at;
                const int q = t.number(1);
                if (q < 1 || q > 4 || !t.done())
                    return false;
                once(day_start_ms(a, 3 * q - 2, 1));
            } else {
                if (between == 0 || between == u' ')
                    return false;
                int month_digits = 0;
                const int m = t.number(2, &month_digits);
                if (m < 1 || m > 12)
                    return false;
                if (t.done()) {
                    if (month_digits != 2 || between == u'.')
                        return false; // "2026.5" and "2026-7" are not months for sure
                    once(day_start_ms(a, m, 1));
                } else {
                    if (!t.take(between))
                        return false;
                    const int d = t.number(2);
                    once(day_start_ms(a, m, d));
                }
            }
        } else { // 04/03/2026 · 4.3.2026 · 04-Mar-26 · 4 March 2026
            const char16_t between = tc_take_between(&t);
            if (between == 0)
                return false;
            if (tc_letter(t.peek())) {
                const int m = tc_take_month(&t);
                if (m == 0 || tc_take_between(&t) == 0)
                    return false;
                const int y = tc_take_year(&t);
                if (y < 0)
                    return false;
                once(day_start_ms(y, m, a));
            } else {
                const int b = t.number(2);
                if (b < 0 || between == u' ' || !t.take(between))
                    return false;
                const int y = tc_take_year(&t);
                if (y < 0)
                    return false;
                first = day_start_ms(y, b, a);
                // Dots are only used with the day first.
                second = between == u'.' ? first : day_start_ms(y, a, b);
            }
        }
    }
    double time = 0;
    if (!tc_take_time(&t, &time, &out->with_time) || (first != first && second != second))
        return false;
    out->kind = CellReading::Kind::Date;
    out->value = first + time;
    out->other = second + time;
    return true;
}

// ── The common shapes, read at once ──────────────────────────────────────────

/// "271", "-4.25": digits with at most one point. Anything else is left to tc_number().
bool tc_plain_number(QStringView s, CellReading* out) {
    const QChar* p = s.data();
    const QChar* const end = p + s.size();
    const bool negative = p->unicode() == u'-';
    p += negative ? 1 : 0;
    const QChar* const start = p;
    quint64 digits = 0;
    for (; p < end && tc_digit(*p); ++p)
        digits = 10 * digits + static_cast<quint64>(p->unicode() - u'0');
    const auto whole = static_cast<int>(p - start);
    if (whole == 0 || whole > kTcLongest || (whole > 1 && start->unicode() == u'0'))
        return false;
    int decimals = 0;
    if (p < end) {
        if (p->unicode() != u'.')
            return false;
        for (++p; p < end && tc_digit(*p); ++p, ++decimals)
            digits = 10 * digits + static_cast<quint64>(p->unicode() - u'0');
        if (p < end || decimals == 0 || whole + decimals > kTcLongest)
            return false;
    }
    const double sign = negative ? -1 : 1;
    out->kind = CellReading::Kind::Number;
    out->value = sign * static_cast<double>(digits) / tc_pow10(decimals);
    if (decimals == 0)
        out->other = out->value;
    else if (decimals == 3 && whole <= 3 && start->unicode() != u'0') // "1.234" may be thousands
        out->other = sign * static_cast<double>(digits);
    return true;
}

/// "2026-03-04".
bool tc_plain_date(QStringView s, CellReading* out) {
    if (s.size() != 10 || s.at(4).unicode() != u'-' || s.at(7).unicode() != u'-')
        return false;
    const auto part = [&s](int from, int n) {
        int v = 0;
        for (int i = from; i < from + n; ++i) {
            if (!tc_digit(s.at(i)))
                return -1;
            v = 10 * v + (s.at(i).unicode() - u'0');
        }
        return v;
    };
    const double ms = day_start_ms(part(0, 4), part(5, 2), part(8, 2));
    if (ms != ms)
        return false;
    out->kind = CellReading::Kind::Date;
    out->value = out->other = ms;
    return true;
}

// ── Words ────────────────────────────────────────────────────────────────────

/// 2: hardly anything but "no value"; 1: usually that; 0: a word like others.
int tc_blank(QStringView s) {
    if (s.size() > 8)
        return 0;
    switch (tc_lower(s.at(0))) { // the first signs of the words below
        case u'n':
        case u'm':
        case u'-':
        case u'#':
        case u'(':
        case u'<':
        case u'?':
        case u'.':
        case 0x2013:
        case 0x2014:
        case 0x2212:
        case 0x2026:
            break;
        default:
            return 0;
    }
    for (const char* w : {"n/a", "null", "nan", "#n/a", "-", "--", "---", "n.a.", "(null)", "<na>", "#n/a n/a"}) {
        if (tc_is(s, w))
            return 2;
    }
    const char16_t u = s.at(0).unicode();
    if (s.size() == 1 && (u == 0x2013 || u == 0x2014 || u == 0x2212))
        return 2;
    for (const char* w : {"na", "none", "nil", "nd", "n.d.", "?", ".", "..", "...", "missing"}) {
        if (tc_is(s, w))
            return 1;
    }
    return s.size() == 1 && u == 0x2026 ? 1 : 0;
}

/// 1, 0, or -1 for neither.
int tc_yes(QStringView s) {
    const char16_t first = tc_lower(s.at(0));
    if (s.size() > 5 || (first != u't' && first != u'f' && first != u'y' && first != u'n'))
        return -1;
    if (tc_is(s, "true") || tc_is(s, "yes") || tc_is(s, "y") || tc_is(s, "t"))
        return 1;
    return tc_is(s, "false") || tc_is(s, "no") || tc_is(s, "n") || tc_is(s, "f") ? 0 : -1;
}

} // namespace

double day_start_ms(int year, int month, int day) {
    static constexpr int kDays[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (year < 1 || year > 9999 || month < 1 || month > 12 || day < 1)
        return kTcNone;
    const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    if (day > kDays[month - 1] + (leap && month == 2 ? 1 : 0))
        return kTcNone;
    // Days since 1970 in the Gregorian calendar (years counted from March, so that a leap day is last).
    const int y = month <= 2 ? year - 1 : year;
    const int era = y / 400;
    const int of_era = y - 400 * era;
    const int of_year = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
    const int days = era * 146097 + of_era * 365 + of_era / 4 - of_era / 100 + of_year - 719468;
    return days * kTcDay;
}

QString currency_text(quint32 currency) {
    if (currency == 0)
        return {};
    if (currency & (0x1u << 23)) {
        const auto sign = static_cast<char16_t>((currency >> 24 & 0xFF) | (currency & 0xFF00));
        return QString(QChar(sign));
    }
    QString out;
    for (int i = 0; i < 3; ++i) {
        if (const quint32 c = currency >> (8 * i) & 0xFF)
            out.append(QLatin1Char(static_cast<char>(c)));
    }
    return out;
}

CellReading read_cell_text(QStringView s) {
    CellReading out;
    qsizetype from = 0;
    qsizetype to = s.size();
    while (from < to && tc_space(s.at(from)))
        ++from;
    while (to > from && tc_space(s.at(to - 1)))
        --to;
    s = s.sliced(from, to - from);
    if (s.isEmpty())
        return out;
    const QChar c = s.at(0);
    if ((tc_digit(c) || c.unicode() == u'-') && (tc_plain_number(s, &out) || tc_plain_date(s, &out)))
        return out;
    const bool letter = tc_letter(c);
    if (s.size() <= 40) { // longer texts are texts
        if (letter || !tc_digit(c)) {
            if (const int blank = tc_blank(s)) {
                out.kind = CellReading::Kind::Blank;
                out.surely = blank == 2;
                return out;
            }
            if (letter) {
                if (const int yes = tc_yes(s); yes >= 0) {
                    out.kind = CellReading::Kind::YesNo;
                    out.value = out.other = yes;
                    return out;
                }
            }
        }
        // Neither a number nor a date is without a digit; most texts are.
        if (std::any_of(s.begin(), s.end(), [](QChar x) { return tc_digit(x); }) &&
            (tc_number(s, &out) || tc_date(s, &out)))
            return out;
        out = CellReading();
        if (c.unicode() == u'#' && s.size() >= 5 && (s.endsWith(u'!') || s.endsWith(u'?'))) {
            out.kind = CellReading::Kind::Error;
            return out;
        }
    }
    out.kind = CellReading::Kind::Text;
    return out;
}

CellReading read_cell(const QVariant& cell) {
    CellReading out;
    switch (cell.typeId()) {
        case QMetaType::UnknownType:
        case QMetaType::Nullptr:
            return out;
        case QMetaType::Double:
        case QMetaType::Float:
        case QMetaType::Int:
        case QMetaType::UInt:
        case QMetaType::LongLong:
        case QMetaType::ULongLong:
        case QMetaType::Short:
        case QMetaType::UShort: {
            const double v = cell.toDouble();
            if (std::isfinite(v)) {
                out.kind = CellReading::Kind::Number;
                out.value = out.other = v;
            }
            return out;
        }
        case QMetaType::Bool:
            out.kind = CellReading::Kind::YesNo;
            out.value = out.other = cell.toBool() ? 1 : 0;
            return out;
        case QMetaType::QDate: {
            const QDate d = cell.toDate();
            if (d.isValid()) {
                out.kind = CellReading::Kind::Date;
                out.value = out.other = day_start_ms(d.year(), d.month(), d.day());
            }
            return out;
        }
        case QMetaType::QDateTime: {
            const QDateTime d = cell.toDateTime();
            if (d.isValid()) {
                out.kind = CellReading::Kind::Date;
                out.with_time = true;
                out.value = out.other = static_cast<double>(d.toMSecsSinceEpoch());
            }
            return out;
        }
        case QMetaType::QString:
            return read_cell_text(*static_cast<const QString*>(cell.constData()));
        default:
            break;
    }
    out.kind = CellReading::Kind::Text; // a list or an object
    return out;
}

} // namespace fincept::services::analytics
