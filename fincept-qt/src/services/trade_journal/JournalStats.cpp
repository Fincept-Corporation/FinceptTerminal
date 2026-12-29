#include "services/trade_journal/JournalStats.h"

#include "services/trade_journal/JournalTrades.h"

#include <QHash>

#include <algorithm>

namespace fincept::services::journal {

namespace {

/// Those with a result, in the order they were closed.
QVector<const Trade*> js_closed(const QVector<Trade>& trades) {
    QVector<const Trade*> out;
    out.reserve(trades.size());
    for (const Trade& trade : trades) {
        if (trade.has_result())
            out.append(&trade);
    }
    std::stable_sort(out.begin(), out.end(),
                     [](const Trade* a, const Trade* b) { return a->closed_ms < b->closed_ms; });
    return out;
}

Stats js_statistics(const QVector<const Trade*>& closed) {
    Stats s;
    int run = 0;
    double top = 0;
    qint64 top_ms = 0;
    for (const Trade* trade : closed) {
        ++s.trades;
        s.gross += trade->gross;
        s.charges += trade->charges;
        s.net += trade->net;
        if (trade->net > 0) {
            ++s.wins;
            s.won += trade->net;
            s.largest_win = std::max(s.largest_win, trade->net);
        } else if (trade->net < 0) {
            ++s.losses;
            s.lost += trade->net;
            s.largest_loss = std::min(s.largest_loss, trade->net);
        }
        run = trade->net < 0 ? run + 1 : 0;
        s.losing_run = std::max(s.losing_run, run);
        if (top_ms == 0)
            top_ms = trade->opened_ms; // the result starts at zero
        if (s.net >= top) {
            top = s.net;
            top_ms = trade->closed_ms;
        } else if (s.net - top < s.drawdown) {
            s.drawdown = s.net - top;
            s.drawdown_from_ms = top_ms;
            s.drawdown_to_ms = trade->closed_ms;
        }
        if (trade->times_known) {
            s.held_ms += double(trade->closed_ms - trade->opened_ms);
            ++s.held_known;
        }
        if (trade->r_multiple) {
            s.r_total += *trade->r_multiple;
            ++s.r_known;
        }
        s.charges_estimated = s.charges_estimated || trade->charges_estimated;
        s.charges_missing += trade->charges_missing ? 1 : 0;
    }
    return s;
}

bool js_matches(const Trade& trade, const QStringList& words) {
    for (const QString& word : words) {
        if (word.startsWith(QLatin1Char('#'))) {
            const QString tag = word.mid(1);
            if (std::none_of(trade.note.tags.cbegin(), trade.note.tags.cend(),
                             [&tag](const QString& t) { return t.startsWith(tag, Qt::CaseInsensitive); }))
                return false;
            continue;
        }
        if (!trade.symbol.contains(word, Qt::CaseInsensitive) &&
            !trade.note.setup.contains(word, Qt::CaseInsensitive) &&
            !trade.note.tags.join(QLatin1Char(' ')).contains(word, Qt::CaseInsensitive))
            return false;
    }
    return true;
}

} // namespace

QPair<QDate, QDate> period_days(Period period, const QDate& today) {
    const int year = today.year();
    const int month = today.month();
    switch (period) {
        case Period::Today:
            return {today, today};
        case Period::Week: {
            const QDate monday = today.addDays(1 - today.dayOfWeek());
            return {monday, monday.addDays(6)};
        }
        case Period::Month: {
            const QDate first(year, month, 1);
            return {first, first.addMonths(1).addDays(-1)};
        }
        case Period::Quarter: {
            const QDate first(year, (month - 1) / 3 * 3 + 1, 1);
            return {first, first.addMonths(3).addDays(-1)};
        }
        case Period::FinancialYear: {
            const QDate first(month >= 4 ? year : year - 1, 4, 1);
            return {first, first.addYears(1).addDays(-1)};
        }
        case Period::Year:
            return {QDate(year, 1, 1), QDate(year, 12, 31)};
        case Period::All:
        case Period::Custom:
            break;
    }
    return {};
}

QVector<Trade> filter(const QVector<Trade>& trades, const Filter& by) {
    const QStringList words = by.text.simplified().split(QLatin1Char(' '), Qt::SkipEmptyParts);
    QHash<int, QPair<QDate, QDate>> ranges; // "today" differs between exchanges
    const auto range_for = [&](int utc_offset_s) {
        if (by.period == Period::Custom)
            return qMakePair(by.from, by.to);
        const auto it = ranges.constFind(utc_offset_s);
        return it != ranges.cend()
                   ? *it
                   : *ranges.insert(utc_offset_s, period_days(by.period, journal_day(by.now_ms, utc_offset_s)));
    };
    QVector<Trade> out;
    for (const Trade& trade : trades) {
        if (!by.currency.isEmpty() && trade.currency != by.currency)
            continue;
        const auto [from, to] = range_for(trade.utc_offset_s);
        const bool open = trade.state == TradeState::Open;
        const QDate last = open ? QDate() : trade.close_day();
        const QDate first = open ? trade.open_day() : last;
        if ((from.isValid() && !open && last < from) || (to.isValid() && first > to))
            continue;
        if (js_matches(trade, words))
            out.append(trade);
    }
    return out;
}

QStringList currencies(const QVector<Trade>& trades) {
    QMap<QString, int> counts;
    for (const Trade& trade : trades)
        ++counts[trade.currency];
    QStringList out = counts.keys();
    std::stable_sort(out.begin(), out.end(),
                     [&counts](const QString& a, const QString& b) { return counts[a] > counts[b]; });
    return out;
}

LeftOut count_left_out(const QVector<Trade>& trades) {
    LeftOut out;
    for (const Trade& trade : trades) {
        if (trade.state == TradeState::Open) {
            ++out.open;
            if (std::isfinite(trade.net))
                out.open_booked += trade.net;
        } else if (trade.state == TradeState::EntryMissing) {
            ++out.entry_missing;
        } else if (!trade.has_result()) {
            ++out.size_unknown;
        }
    }
    return out;
}

Stats statistics(const QVector<Trade>& trades) {
    return js_statistics(js_closed(trades));
}

QString group_key(const Trade& trade, GroupBy what) {
    switch (what) {
        case GroupBy::Setup:
            return trade.note.setup;
        case GroupBy::Symbol:
            return underlying_of(trade.symbol);
        case GroupBy::Side:
            return trade.is_long ? QStringLiteral("long") : QStringLiteral("short");
        case GroupBy::Weekday:
            return QString::number(trade.close_day().dayOfWeek());
        case GroupBy::Hour:
            return trade.times_known ? journal_clock(trade.opened_ms, trade.utc_offset_s).toString(QStringLiteral("HH"))
                                     : QString();
        case GroupBy::Product:
            return trade.product ? QString::fromLatin1(trading::product_type_str(*trade.product)) : QString();
        case GroupBy::Account:
            return trade.account_id;
        case GroupBy::Month:
            return trade.close_day().toString(QStringLiteral("yyyy-MM"));
    }
    return {};
}

QVector<Group> group_by(const QVector<Trade>& trades, GroupBy what) {
    QMap<QString, QVector<const Trade*>> groups;
    for (const Trade* trade : js_closed(trades))
        groups[group_key(*trade, what)].append(trade);
    QVector<Group> out;
    out.reserve(groups.size());
    for (auto it = groups.cbegin(); it != groups.cend(); ++it)
        out.append({it.key(), js_statistics(it.value())});
    if (what != GroupBy::Weekday && what != GroupBy::Hour && what != GroupBy::Month) {
        std::stable_sort(out.begin(), out.end(),
                         [](const Group& a, const Group& b) { return a.stats.net > b.stats.net; });
    }
    return out;
}

QVector<CurvePoint> curve(const QVector<Trade>& trades) {
    QVector<CurvePoint> out;
    CurvePoint point;
    double top = 0;
    for (const Trade* trade : js_closed(trades)) {
        point.time_ms = trade->closed_ms;
        point.net += trade->net;
        point.gross += trade->gross;
        top = std::max(top, point.net);
        point.drawdown = point.net - top;
        out.append(point);
    }
    return out;
}

QMap<QDate, DayResult> by_day(const QVector<Trade>& trades) {
    QMap<QDate, DayResult> out;
    for (const Trade& trade : trades) {
        if (!trade.has_result())
            continue;
        DayResult& day = out[trade.close_day()];
        day.net += trade.net;
        ++day.trades;
        day.wins += trade.net > 0 ? 1 : 0;
    }
    return out;
}

} // namespace fincept::services::journal
