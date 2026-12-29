#include "services/prediction/PredictionEdge.h"

#include <QRegularExpression>
#include <QStringList>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <numeric>
#include <utility>

namespace fincept::services::prediction {

namespace micro = fincept::services::analytics::micro;

namespace {

constexpr double kPedgeOdd = 0.02;        // neighbouring limits this far the wrong way round contradict each other
constexpr double kPedgeWholeEvent = 0.98; // a smaller sum misses an answer: no shares are read from it
constexpr double kPedgeMsPerDay = 86'400'000.0;
constexpr double kPedgeYearlyFrom = 7; // days: of fewer, a yearly figure says how short they are and little else

bool pedge_is_chance(double v) {
    return std::isfinite(v) && v > 0 && v < 1;
}

// ── Labels ───────────────────────────────────────────────────────────────────

QString pedge_plain(const QString& label) {
    static const QRegularExpression kBrackets(QStringLiteral("\\([^)]*\\)"));
    QString s = label.toLower();
    for (const char16_t dash : {u'\u2010', u'\u2011', u'\u2012', u'\u2013', u'\u2014', u'\u2212'})
        s.replace(QChar(dash), QLatin1Char('-'));
    s.replace(QChar(u'\u2265'), QLatin1String(">="));      // ≥
    s.replace(QChar(u'\u2264'), QLatin1String("<="));      // ≤
    s.replace(QChar(u'\u2191'), QLatin1String(" above ")); // ↑
    s.replace(QChar(u'\u2193'), QLatin1String(" below ")); // ↓
    s.remove(kBrackets);
    s.remove(QLatin1Char('?'));
    return s.simplified();
}

/// "Other", "Never": an answer without a place on the scale of the others.
bool pedge_is_rest(const QString& label) {
    static const QRegularExpression kRest(
        QStringLiteral("^(?:any other|others?\\b|another\\b|someone else|none of\\b|never\\b|not\\b)"));
    return kRest.match(pedge_plain(label)).hasMatch();
}

/// `written`: the label reads as a date, even if there is no such day.
LabelScale pedge_date(const QString& s, const QDate& today, bool* written) {
    static const QString kMonth = QStringLiteral(
        "(jan(?:uary)?|feb(?:ruary)?|mar(?:ch)?|apr(?:il)?|may|june?|july?|aug(?:ust)?|sep(?:t(?:ember)?)?|"
        "oct(?:ober)?|nov(?:ember)?|dec(?:ember)?)\\.?");
    static const QString kBefore =
        QStringLiteral("^(?:(by|before|until|after|on|in|since)\\s+)?(?:the\\s+)?(?:end of\\s+)?");
    static const QString kYear = QStringLiteral("(?:,?\\s*(20\\d{2}))?");
    static const QString kAfter = QStringLiteral("(\\+|\\s+or (?:later|after)|\\s+or (?:earlier|before|sooner))?$");
    static const QString kDay = QStringLiteral("(\\d{1,2})(?:st|nd|rd|th)?");
    // "jan 5", "jan 5-11", "jan 5 - feb 2", "october", "october 2026"
    static const QRegularExpression kMonthDay(kBefore + kMonth + QStringLiteral("(?:\\s+") + kDay +
                                              QStringLiteral("(?:\\s*-\\s*(?:[a-z]+\\.?\\s*)?\\d{1,2})?(?!\\d))?") +
                                              kYear + kAfter);
    static const QRegularExpression kDayMonth(kBefore + kDay + QStringLiteral("\\s+") + kMonth + kYear + kAfter);
    static const QRegularExpression kQuarter(kBefore + QStringLiteral("q([1-4])\\s*(20\\d{2})?") + kAfter);
    static const QRegularExpression kYearOnly(kBefore + QStringLiteral("(20[2-6]\\d)") + kAfter);
    static const QStringList kMonths = {QStringLiteral("jan"), QStringLiteral("feb"), QStringLiteral("mar"),
                                        QStringLiteral("apr"), QStringLiteral("may"), QStringLiteral("jun"),
                                        QStringLiteral("jul"), QStringLiteral("aug"), QStringLiteral("sep"),
                                        QStringLiteral("oct"), QStringLiteral("nov"), QStringLiteral("dec")};

    QString word;
    QString suffix;
    QString year;
    int month = 1;
    int day = 1;
    if (const auto m = kMonthDay.match(s); m.hasMatch()) {
        word = m.captured(1);
        month = static_cast<int>(kMonths.indexOf(m.captured(2).left(3))) + 1;
        day = m.captured(3).isEmpty() ? 1 : m.captured(3).toInt();
        year = m.captured(4);
        suffix = m.captured(5);
    } else if (const auto d = kDayMonth.match(s); d.hasMatch()) {
        word = d.captured(1);
        day = d.captured(2).toInt();
        month = static_cast<int>(kMonths.indexOf(d.captured(3).left(3))) + 1;
        year = d.captured(4);
        suffix = d.captured(5);
    } else if (const auto q = kQuarter.match(s); q.hasMatch()) {
        word = q.captured(1);
        month = 3 * q.captured(2).toInt() - 2;
        year = q.captured(3);
        suffix = q.captured(4);
    } else if (const auto y = kYearOnly.match(s); y.hasMatch()) {
        word = y.captured(1);
        year = y.captured(2);
        suffix = y.captured(3);
    } else {
        *written = false;
        return {};
    }
    *written = true;
    QDate date;
    if (!year.isEmpty()) {
        date = QDate(year.toInt(), month, day);
    } else {
        // The next one; a deadline that has just passed is still this year's.
        const QDate from = today.addDays(-45);
        for (int y = from.year(); y <= from.year() + 4 && !(date.isValid() && date >= from); ++y) // 29 February
            date = QDate(y, month, day);
    }
    if (!date.isValid())
        return {};
    LabelScale out;
    out.kind = LabelScale::Kind::Date;
    out.at = double(date.toJulianDay());
    if (word == QLatin1String("by") || word == QLatin1String("before") || word == QLatin1String("until") ||
        suffix.contains(QLatin1String("earlier")) || suffix.contains(QLatin1String("before")) ||
        suffix.contains(QLatin1String("sooner")))
        out.side = -1;
    else if (word == QLatin1String("after") || word == QLatin1String("since") || !suffix.isEmpty())
        out.side = 1;
    return out;
}

double pedge_multiplier(const QString& unit) {
    if (unit == QLatin1String("k") || unit == QLatin1String("thousand"))
        return 1e3;
    if (unit == QLatin1String("m") || unit == QLatin1String("mm") || unit == QLatin1String("mn") ||
        unit == QLatin1String("million"))
        return 1e6;
    if (unit == QLatin1String("b") || unit == QLatin1String("bn") || unit == QLatin1String("billion"))
        return 1e9;
    if (unit == QLatin1String("t") || unit == QLatin1String("tn") || unit == QLatin1String("trillion"))
        return 1e12;
    return 1;
}

LabelScale pedge_number(QString s) {
    static const QRegularExpression kZero(
        QStringLiteral("^(no changes?|unchanged|no (?:cuts?|hikes?)|(?:fed )?(?:maintains?|holds?)(?: the)?(?: "
                       "rates?)?(?: steady)?|none|zero)$"));
    static const QRegularExpression kToken(QStringLiteral(
        "(?<sign>(?<![^\\s])-)?[$\u20ac\u00a3\u00a5\u20b9]?(?<num>\\d[\\d,]*(?:\\.\\d+)?|\\.\\d+)(?<plus>\\+)?\\s?"
        "(?<unit>%|bps?\\b|thousand\\b|million\\b|billion\\b|trillion\\b|mm\\b|mn\\b|bn\\b|tn\\b|[kmbtx]\\b|"
        "points?\\b|pts?\\b|\u00b0\\s?[fc]\\b|\u00b0)?(?<plus2>\\+)?"));
    static const QRegularExpression kUp(
        QStringLiteral("\\b(?:above|over|more than|greater than|at least)\\b|>=?|\\b(?:or|and) "
                       "(?:more|above|higher|greater|over|up)\\b"));
    static const QRegularExpression kDown(
        QStringLiteral("\\b(?:below|under|less than|fewer than|at most|up to)\\b|<=?|\\b(?:or|and) "
                       "(?:less|below|lower|fewer|under)\\b"));
    static const QRegularExpression kMinus(QStringLiteral("\\b(?:decrease|cut|lower|drop)s?\\b"));
    static const QRegularExpression kPlus(QStringLiteral("\\b(?:increase|hike|raise|rise)s?\\b"));
    static const QRegularExpression kNoise(QStringLiteral("\\b(?:between|exactly|to|and|the|a|fed|by|of)\\b|[-/,.:#]"));
    static const QRegularExpression kPlural(QStringLiteral("s\\b"));

    LabelScale out;
    if (kZero.match(s).hasMatch()) {
        out.kind = LabelScale::Kind::Number;
        return out;
    }
    QVector<double> found;
    bool plus = false;
    bool is_rate = false; // "25 bps", "2%": a "cut" of it is a minus. "3 cuts" is a count.
    int from = 0;
    while (true) {
        const auto m = kToken.match(s, from);
        if (!m.hasMatch())
            break;
        const qsizetype end = m.capturedEnd();
        // "1st", "20somethings": a number glued to letters is a name.
        if ((end < s.size() && s.at(end).isLetter() && !s.at(end - 1).isSpace()) ||
            (m.capturedStart() > 0 && s.at(m.capturedStart() - 1).isLetterOrNumber()))
            return {};
        const QString unit = m.captured(QStringLiteral("unit"));
        double v = m.captured(QStringLiteral("num")).remove(QLatin1Char(',')).toDouble() * pedge_multiplier(unit);
        if (!m.captured(QStringLiteral("sign")).isEmpty())
            v = -v;
        found.append(v);
        plus = plus || !m.captured(QStringLiteral("plus")).isEmpty() || !m.captured(QStringLiteral("plus2")).isEmpty();
        is_rate = is_rate || unit.startsWith(QLatin1String("bp")) || unit == QLatin1String("%") ||
                  unit.startsWith(QLatin1String("p"));
        // A mark, not a space: the dash of "90-94" must not become a minus sign.
        s.replace(m.capturedStart(), m.capturedLength(), QStringLiteral("#"));
        from = static_cast<int>(m.capturedStart()) + 1;
    }
    // One number, or a range from the lower to the higher one ("3-1" is a score).
    if (found.isEmpty() || found.size() > 2 || (found.size() == 2 && !(found.at(1) > found.at(0))))
        return {};
    if (s.contains(kUp) || plus)
        out.side = 1;
    else if (s.contains(kDown))
        out.side = -1;
    out.at = found.first();
    s.remove(kUp).remove(kDown);
    if (is_rate && s.contains(kMinus)) {
        out.at = -out.at;
        out.side = -out.side; // "50+ bps decrease" reaches further down
        s.remove(kMinus);
    } else if (is_rate) {
        s.remove(kPlus);
    }
    s.remove(kNoise).remove(kPlural);
    out.noun = s.simplified();
    out.kind = LabelScale::Kind::Number;
    return out;
}

bool pedge_is_deadline(const QString& question) {
    static const QRegularExpression kBy(QStringLiteral("\\b(?:by|before)\\b"),
                                        QRegularExpression::CaseInsensitiveOption);
    return kBy.match(question).hasMatch();
}

/// "Will Anna win?", "Will Ben win?": where an exchange gives no short names, the words that every question
/// shares at its start and at its end are left out ("Anna", "Ben").
QVector<EventQuestion> pedge_shortened(const QVector<EventQuestion>& questions) {
    QVector<QStringList> words;
    for (const EventQuestion& q : questions) {
        if (q.label.isEmpty() || q.label != q.question)
            return questions;
        QString text = q.label;
        text.remove(QLatin1Char('?'));
        words.append(text.split(QLatin1Char(' '), Qt::SkipEmptyParts));
    }
    if (words.size() < 2)
        return questions;
    for (const bool front : {true, false}) {
        while (std::all_of(words.cbegin(), words.cend(), [&words, front](const QStringList& w) {
            return w.size() > 1 && (front ? w.first() == words.first().first() : w.last() == words.first().last());
        })) {
            for (QStringList& w : words)
                front ? w.removeFirst() : w.removeLast();
        }
    }
    QVector<EventQuestion> out = questions;
    for (int i = 0; i < out.size(); ++i) {
        QString text = words.at(i).join(QLatin1Char(' '));
        while (text.endsWith(QLatin1Char(',')))
            text.chop(1);
        if (text.isEmpty())
            return questions;
        out[i].label = text;
    }
    return out;
}

/// Places of the open questions on one scale; empty when they do not share one. `with_dates` = false
/// reads "2050" as a number.
QVector<LabelScale> pedge_scale(const QVector<EventQuestion>& open, const QDate& today, bool with_dates, int* rest) {
    *rest = -1;
    QVector<LabelScale> out;
    LabelScale::Kind kind = LabelScale::Kind::None;
    QString noun;
    for (int i = 0; i < open.size(); ++i) {
        const QString& label = open.at(i).label;
        const bool is_rest = pedge_is_rest(label);
        LabelScale s;
        if (!is_rest)
            s = with_dates ? label_scale(label, today) : pedge_number(pedge_plain(label));
        if (s.kind == LabelScale::Kind::None) {
            // A name. One catch-all ("Other", "No meeting") is all that may be off the scale.
            if (*rest >= 0 || !(is_rest || label.startsWith(QLatin1String("no "), Qt::CaseInsensitive)))
                return {};
            *rest = i;
            out.append(s);
            continue;
        }
        if ((kind != LabelScale::Kind::None && s.kind != kind) ||
            (!noun.isEmpty() && !s.noun.isEmpty() && s.noun != noun))
            return {};
        kind = s.kind;
        if (noun.isEmpty())
            noun = s.noun;
        if (kind == LabelScale::Kind::Date && s.side == 0 && pedge_is_deadline(open.at(i).question))
            s.side = -1;
        out.append(s);
    }
    if (open.size() - (*rest >= 0 ? 1 : 0) < 2)
        return {};
    // Two answers in the same place have no order.
    for (int i = 0; i < out.size(); ++i) {
        for (int j = i + 1; j < out.size(); ++j) {
            if (i != *rest && j != *rest && out.at(i).at == out.at(j).at && out.at(i).side == out.at(j).side)
                return {};
        }
    }
    return out;
}

// ── Book ─────────────────────────────────────────────────────────────────────

/// Offers (to buy from) or bids (to sell to) of one side as price and size, the best first.
QVector<OrderLevel> pedge_levels(const PredictionOrderBook& book, bool first, bool offers) {
    const auto good = [](const OrderLevel& l) {
        return pedge_is_chance(l.price) && std::isfinite(l.size) && l.size > 0;
    };
    double best_bid = 0;
    double best_ask = 1;
    for (const OrderLevel& l : book.bids)
        best_bid = good(l) ? std::max(best_bid, l.price) : best_bid;
    for (const OrderLevel& l : book.asks)
        best_ask = good(l) ? std::min(best_ask, l.price) : best_ask;
    if (best_bid >= best_ask)
        return {};
    // The second outcome's offers are the first one's bids, seen from the other end.
    const bool from_asks = first == offers;
    QVector<OrderLevel> out;
    for (const OrderLevel& l : from_asks ? book.asks : book.bids) {
        if (good(l))
            out.append({first ? l.price : 1 - l.price, l.size});
    }
    std::stable_sort(out.begin(), out.end(), [offers](const OrderLevel& a, const OrderLevel& b) {
        return offers ? a.price < b.price : a.price > b.price;
    });
    return out;
}

double pedge_unit_fee(double price, const TradingFee& fee) {
    return fee.known ? fee.rate * std::pow(price * (1 - price), fee.exponent) : 0;
}

HolderSide pedge_holder_side(const QVector<HolderPosition>& holders, bool first, double outstanding) {
    HolderSide out;
    QVector<double> sizes;
    double entry_sum = 0;
    double entry_size = 0;
    for (const HolderPosition& h : holders) {
        if (h.first != first || !std::isfinite(h.contracts) || h.contracts <= 0)
            continue;
        sizes.append(h.contracts);
        out.contracts += h.contracts;
        if (std::isfinite(h.entry) && h.entry > 0 && h.entry <= 1) {
            ++out.with_entry;
            entry_sum += h.entry * h.contracts;
            entry_size += h.contracts;
            out.entry_low = out.with_entry == 1 ? h.entry : std::min(out.entry_low, h.entry);
            out.entry_high = out.with_entry == 1 ? h.entry : std::max(out.entry_high, h.entry);
        }
    }
    out.listed = static_cast<int>(sizes.size());
    if (sizes.isEmpty())
        return out;
    std::sort(sizes.begin(), sizes.end(), std::greater<>());
    out.of_all = std::isfinite(outstanding) && outstanding > 0 && outstanding >= out.contracts * 0.999;
    out.base = out.of_all ? outstanding : out.contracts;
    out.largest = std::min(1.0, sizes.first() / out.base);
    if (out.of_all || out.listed > 10)
        out.top_ten =
            std::min(1.0, std::accumulate(sizes.cbegin(), sizes.cbegin() + std::min<qsizetype>(10, sizes.size()), 0.0) /
                              out.base);
    if (entry_size > 0) {
        out.entry = entry_sum / entry_size;
        out.entry_cover = entry_size / out.contracts;
    }
    return out;
}

} // namespace

// ── The whole event ──────────────────────────────────────────────────────────

LabelScale label_scale(const QString& label, const QDate& today) {
    const QString s = pedge_plain(label);
    if (s.isEmpty())
        return {};
    bool written = false;
    const LabelScale date = pedge_date(s, today, &written);
    return written ? date : pedge_number(s);
}

double EventBoard::surplus() const {
    if (exclusivity != Exclusivity::OnlyOne || decided || open.size() < 2 || (unpriced > 0 && sum < 1))
        return kNoOdds;
    return sum - 1;
}

double EventBoard::fair(int i) const {
    if (i < 0 || i >= open.size() || !(surplus() >= kPedgeWholeEvent - 1))
        return kNoOdds;
    return open.at(i).chance / sum;
}

int EventBoard::favourite(int rank) const {
    if (rank < 0 || rank >= open.size())
        return -1;
    QVector<int> by_chance(open.size());
    std::iota(by_chance.begin(), by_chance.end(), 0);
    std::stable_sort(by_chance.begin(), by_chance.end(),
                     [this](int a, int b) { return open.at(a).chance > open.at(b).chance; });
    return by_chance.at(rank);
}

EventBoard event_board(const QVector<EventQuestion>& all, Exclusivity exclusivity, const QDate& today) {
    EventBoard b;
    b.exclusivity = exclusivity;
    const QVector<EventQuestion> questions = pedge_shortened(all);
    for (const EventQuestion& q : questions) {
        if (q.closed) {
            ++b.closed;
            b.decided = b.decided || (exclusivity == Exclusivity::OnlyOne && q.chance >= 0.99);
        } else if (pedge_is_chance(q.chance)) {
            b.open.append(q);
        } else {
            ++b.unpriced;
        }
    }
    if (b.open.isEmpty())
        return b;
    b.sum = 0;
    for (const EventQuestion& q : std::as_const(b.open))
        b.sum += q.chance;

    int rest = -1;
    QVector<LabelScale> scale = pedge_scale(b.open, today, true, &rest);
    if (scale.isEmpty())
        scale = pedge_scale(b.open, today, false, &rest);
    if (scale.isEmpty()) {
        std::stable_sort(b.open.begin(), b.open.end(),
                         [](const EventQuestion& x, const EventQuestion& y) { return x.chance > y.chance; });
        return b;
    }

    // Along the scale. At the same number "below 90" comes before "90-94", "100 or more" after it.
    QVector<int> at(b.open.size());
    std::iota(at.begin(), at.end(), 0);
    std::stable_sort(at.begin(), at.end(), [&scale, rest](int x, int y) {
        if ((x == rest) != (y == rest))
            return y == rest;
        const LabelScale& a = scale.at(x);
        const LabelScale& c = scale.at(y);
        return a.at != c.at ? a.at < c.at : a.side < c.side;
    });
    QVector<EventQuestion> sorted;
    QVector<int> sides;
    LabelScale::Kind kind = LabelScale::Kind::None;
    for (int i : std::as_const(at)) {
        sorted.append(b.open.at(i));
        sides.append(scale.at(i).side);
        kind = i == rest ? kind : scale.at(i).kind;
    }
    b.open = sorted;
    b.order = kind == LabelScale::Kind::Date ? EventBoard::Order::Dates : EventBoard::Order::Numbers;

    const int n = static_cast<int>(b.open.size());
    if (exclusivity != Exclusivity::OnlyOne) {
        b.ladder = rest < 0 && sides.first() != 0 &&
                   std::all_of(sides.cbegin(), sides.cend(), [&sides](int s) { return s == sides.first(); });
        for (int i = 0; i + 1 < n; ++i) {
            if (sides.at(i) == 0 || sides.at(i) != sides.at(i + 1))
                continue;
            // "Above 5" is part of "above 4", "by March" part of "by June".
            const double wrong = (b.open.at(i + 1).chance - b.open.at(i).chance) * sides.at(i);
            if (wrong >= kPedgeOdd - 1e-9)
                b.contradictions.append({i, i + 1});
        }
        for (int i = 0; b.ladder && i + 1 < n && b.middle_from < 0; ++i) {
            const double here = (b.open.at(i).chance - 0.5) * sides.first();
            const double next = (b.open.at(i + 1).chance - 0.5) * sides.first();
            if (here >= 0 && next <= 0) {
                b.middle_from = i;
                b.middle_to = i + 1;
            }
        }
    } else if (b.surplus() >= kPedgeWholeEvent - 1 && (rest < 0 || b.order == EventBoard::Order::Dates)) {
        // Of numbers a catch-all could lie anywhere; "never" lies beyond the last date.
        double below = 0;
        for (int i = 0; i < n && b.middle_from < 0; ++i) {
            below += b.open.at(i).chance / b.sum;
            if (below >= 0.5) {
                const bool is_rest = rest >= 0 && i == n - 1;
                b.middle_from = b.middle_to = is_rest ? -1 : i;
                break;
            }
        }
    }
    return b;
}

// ── A trade ──────────────────────────────────────────────────────────────────

QVector<OfferStep> offer_steps(const PredictionOrderBook& book, bool first, const TradingFee& fee) {
    QVector<OfferStep> out;
    double total = 0;
    const QVector<OrderLevel> levels = pedge_levels(book, first, true);
    out.reserve(levels.size());
    for (const OrderLevel& l : levels) {
        total += l.size;
        out.append(OfferStep{l.price, l.price + pedge_unit_fee(l.price, fee), l.size, total});
    }
    return out;
}

TradeCost trade_cost(const PredictionOrderBook& book, bool first, double contracts, const TradingFee& fee) {
    TradeCost c;
    if (!std::isfinite(contracts) || contracts <= 0)
        return c;
    c.wanted = contracts;
    double charged = 0;
    const QVector<OrderLevel> levels = pedge_levels(book, first, true);
    for (const OrderLevel& l : levels) {
        const double take = std::min(l.size, contracts - c.filled);
        if (take <= contracts * 1e-12)
            break;
        c.filled += take;
        c.paid += take * l.price;
        charged += take * pedge_unit_fee(l.price, fee);
        c.best = std::isfinite(c.best) ? c.best : l.price;
        c.worst = l.price;
    }
    if (fee.known && c.filled > 0)
        c.fee = charged;
    return c;
}

double exit_value(const PredictionOrderBook& book, bool first, double contracts, const TradingFee& fee) {
    if (!std::isfinite(contracts) || contracts <= 0)
        return kNoOdds;
    double left = contracts;
    double got = 0;
    const QVector<OrderLevel> levels = pedge_levels(book, first, false);
    for (const OrderLevel& l : levels) {
        const double take = std::min(l.size, left);
        got += take * (l.price - pedge_unit_fee(l.price, fee));
        left -= take;
        if (left <= contracts * 1e-12)
            return got;
    }
    return kNoOdds;
}

HoldingReturn holding_return(const TradeCost& cost, const QDateTime& now, const QDateTime& ends) {
    HoldingReturn r;
    if (cost.filled > 0 && cost.cost() > 0)
        r.if_right = cost.if_right() / cost.cost();
    if (!now.isValid() || !ends.isValid())
        return r;
    r.days = std::max(0.0, double(now.msecsTo(ends)) / kPedgeMsPerDay);
    if (r.days >= kPedgeYearlyFrom)
        r.per_year = r.if_right * 365 / r.days;
    return r;
}

KellyStake kelly_stake(double chance, double break_even) {
    KellyStake k;
    if (!std::isfinite(chance) || chance < 0 || chance > 1 || !std::isfinite(break_even) || break_even <= 0)
        return k;
    k.full = break_even < 1 ? std::max(0.0, (chance - break_even) / (1 - break_even)) : 0;
    k.half = k.full / 2;
    k.stake = std::min(k.half, kKellyCap);
    return k;
}

WorthBuying worth_buying(const QVector<OfferStep>& steps, double chance) {
    WorthBuying w;
    for (const OfferStep& s : steps) {
        if (!(s.break_even < chance))
            break;
        w.contracts += s.size;
        w.cost += s.size * s.break_even;
    }
    w.expected = w.contracts > 0 ? w.contracts * chance - w.cost : 0;
    return w;
}

// ── The last trades ──────────────────────────────────────────────────────────

double TradeFlow::largest_share() const {
    double most = 0;
    for (const FirstPrint& p : prints)
        most = std::max(most, p.contracts);
    const double all = sums.buy + sums.sell;
    return all > 0 ? most / all : kNoOdds;
}

TradeFlow trade_flow(const QVector<PredictionTrade>& trades, const QString& first, const QString& second) {
    TradeFlow f;
    QVector<micro::Print> tape;
    for (const PredictionTrade& t : trades) {
        const bool is_first = !first.isEmpty() && t.outcome.compare(first, Qt::CaseInsensitive) == 0;
        const bool is_second = !second.isEmpty() && t.outcome.compare(second, Qt::CaseInsensitive) == 0;
        const bool buy = t.side.compare(QLatin1String("BUY"), Qt::CaseInsensitive) == 0;
        const bool sell = t.side.compare(QLatin1String("SELL"), Qt::CaseInsensitive) == 0;
        if (is_first == is_second || buy == sell || t.ts_ms <= 0 || !pedge_is_chance(t.price) ||
            !std::isfinite(t.size) || t.size <= 0) {
            ++f.left_out;
            continue;
        }
        FirstPrint p;
        p.ms = t.ts_ms;
        p.price = is_first ? t.price : 1 - t.price;
        p.contracts = t.size;
        p.bought = is_first == buy;
        p.money = t.price * t.size;
        f.prints.append(p);
    }
    std::stable_sort(f.prints.begin(), f.prints.end(),
                     [](const FirstPrint& a, const FirstPrint& b) { return a.ms < b.ms; });
    tape.reserve(f.prints.size());
    for (const FirstPrint& p : std::as_const(f.prints))
        tape.append(micro::Print{p.ms, p.price, p.contracts, p.bought});
    f.sums = micro::flow_summary(tape);
    if (f.prints.isEmpty())
        return f;
    f.from_ms = f.prints.first().ms;
    f.to_ms = f.prints.last().ms;
    f.largest = f.prints;
    std::stable_sort(f.largest.begin(), f.largest.end(),
                     [](const FirstPrint& a, const FirstPrint& b) { return a.money > b.money; });
    if (f.largest.size() > 5)
        f.largest.resize(5);
    return f;
}

HolderRead holder_read(const QVector<HolderPosition>& holders, double outstanding) {
    HolderRead r;
    r.first = pedge_holder_side(holders, true, outstanding);
    r.second = pedge_holder_side(holders, false, outstanding);
    return r;
}

// ── What stands out ──────────────────────────────────────────────────────────

QVector<EdgeFact> edge_facts(const EdgeView& v) {
    using Kind = EdgeFact::Kind;
    QVector<EdgeFact> out;
    const auto add = [&out](Kind kind, double weight) -> EdgeFact& {
        EdgeFact f;
        f.kind = kind;
        f.weight = weight;
        out.append(f);
        return out.last();
    };

    // The event.
    const EventBoard& b = v.board;
    const int answers = static_cast<int>(b.open.size());
    const auto wrong_by = [&b](const QPair<int, int>& p) {
        return std::abs(b.open.at(p.first).chance - b.open.at(p.second).chance);
    };
    if (!b.contradictions.isEmpty()) {
        QPair<int, int> worst = b.contradictions.first();
        for (const QPair<int, int>& p : b.contradictions)
            worst = wrong_by(p) > wrong_by(worst) ? p : worst;
        EdgeFact& f = add(Kind::Contradiction, 72);
        f.name = b.open.at(worst.first).label;
        f.name2 = b.open.at(worst.second).label;
        f.a = b.open.at(worst.first).chance;
        f.b = b.open.at(worst.second).chance;
    }
    const double surplus = b.surplus();
    if (surplus >= 0.01 - 1e-9 || surplus <= -0.02 + 1e-9) {
        EdgeFact& f = add(surplus > 0 ? Kind::Surcharge : Kind::Gap, 50 + std::min(15.0, 100 * std::abs(surplus)));
        f.a = b.sum;
        f.b = std::abs(surplus);
        f.n = answers;
    }
    if (b.middle_from >= 0) {
        EdgeFact& f = add(Kind::Middle, 47);
        f.name = b.open.at(b.middle_from).label;
        f.name2 = b.middle_to != b.middle_from ? b.open.at(b.middle_to).label : QString();
    } else if (b.exclusivity == Exclusivity::OnlyOne && !b.decided && answers >= 3) {
        const EventQuestion& top = b.open.at(b.favourite());
        const bool race = top.chance < 0.35 && answers >= 4;
        EdgeFact& f = add(race ? Kind::OpenRace : Kind::Favourite, 46);
        f.name = top.label;
        f.a = top.chance;
        if (race) {
            double together = 0;
            while (f.n < answers && together < 0.5 * std::max(1.0, b.sum) - 1e-12)
                together += b.open.at(b.favourite(f.n++)).chance;
        } else {
            f.name2 = b.open.at(b.favourite(1)).label;
            f.b = b.open.at(b.favourite(1)).chance;
        }
    }

    // The trade.
    const TradeCost& c = v.cost;
    const double even = c.break_even();
    if (c.wanted > 0 && !c.complete()) {
        EdgeFact& f = add(Kind::ThinBook, 80);
        f.a = c.filled;
        f.b = c.wanted;
    } else if (c.average() - c.best >= 0.01 - 1e-9) {
        EdgeFact& f = add(Kind::SizeMovesPrice, 57);
        f.a = c.average();
        f.b = c.best;
    }
    if (even >= 1) {
        add(Kind::CannotWin, 95).a = even;
    } else if (even > 0) {
        // A book that is too thin for the order and worth buying to its end has been told above.
        if (v.worth.contracts > 0 && (c.complete() || v.worth.contracts < c.filled)) {
            EdgeFact& f = add(Kind::WorthUpTo, 75);
            f.a = v.worth.contracts;
            f.b = v.worth.cost;
        }
        if (v.chance > even && v.days >= kPedgeYearlyFrom) {
            EdgeFact& f = add(Kind::EarnsPerYear, 60);
            f.a = v.chance / even - 1;
            f.b = f.a * 365 / v.days;
        } else if (v.chance <= even && !(v.worth.contracts > 0)) {
            EdgeFact& f = add(Kind::NoEdge, 75);
            f.a = v.chance;
            f.b = even;
        }
        if (even >= 0.8)
            add(Kind::SmallPrize, 54).a = even / (1 - even);
        else if (even <= 0.1)
            add(Kind::LongShot, 54).a = 1 / even;
        const double lost = c.cost() - v.exit;
        if (lost / c.cost() >= 0.05) {
            EdgeFact& f = add(Kind::CostlyExit, 56 + std::min(10.0, 20 * lost / c.cost()));
            f.a = lost / c.cost();
            f.b = lost;
        }
    }

    // The trades. An old tape says nothing about who presses now.
    const micro::FlowSummary& s = v.flow.sums;
    const double hours = double(v.now_ms - v.flow.to_ms) / 3'600'000;
    const double share = s.buy_share();
    if (s.prints > 0 && v.now_ms > 0 && hours >= 48) {
        add(Kind::OldPrice, 65).a = hours;
    } else if (s.prints >= 10 && v.flow.largest_share() >= 0.3) {
        const FirstPrint& big =
            *std::max_element(v.flow.prints.cbegin(), v.flow.prints.cend(),
                              [](const FirstPrint& x, const FirstPrint& y) { return x.contracts < y.contracts; });
        EdgeFact& f = add(Kind::OneTrade, 52);
        f.a = v.flow.largest_share();
        f.b = big.money;
        f.n = s.prints;
        f.m = big.bought ? 1 : 0;
    } else if (s.prints >= 20 && (share >= 0.65 || share <= 0.35)) {
        EdgeFact& f = add(Kind::OneSided, 52);
        f.a = std::max(share, 1 - share);
        f.b = s.last - s.first;
        f.n = s.prints;
        f.m = share >= 0.65 ? 1 : 0;
    }

    // The holders: of the two sides the one that says more.
    const HolderSide& one = v.holders.first;
    const HolderSide& two = v.holders.second;
    const auto grip = [](const HolderSide& h) { return h.of_all && std::isfinite(h.top_ten) ? h.top_ten : 0.0; };
    const HolderSide& tight = grip(one) >= grip(two) ? one : two;
    if (grip(tight) >= 0.5 || (tight.of_all && tight.largest >= 0.2)) {
        EdgeFact& f = add(Kind::Concentrated, 49);
        f.a = tight.top_ten;
        f.b = tight.largest;
        f.m = &tight == &one ? 1 : 0;
    }
    const auto ahead = [&v](const HolderSide& h, bool first) {
        const double now = first ? v.price : 1 - v.price;
        return h.with_entry >= 3 && h.entry_cover >= 0.5 && std::isfinite(now) ? now - h.entry : 0.0;
    };
    const double gain_one = ahead(one, true);
    const double gain_two = ahead(two, false);
    const bool is_one = std::abs(gain_one) >= std::abs(gain_two);
    const double gain = is_one ? gain_one : gain_two;
    if (std::abs(gain) >= 0.05) {
        EdgeFact& f = add(gain > 0 ? Kind::EntryAhead : Kind::EntryBehind, 44);
        f.a = is_one ? one.entry : two.entry;
        f.b = f.a + gain;
        f.m = is_one ? 1 : 0;
    }

    std::stable_sort(out.begin(), out.end(), [](const EdgeFact& x, const EdgeFact& y) { return x.weight > y.weight; });
    return out;
}

} // namespace fincept::services::prediction
