#pragma once
// OwnDataTable.h — the user's own portfolio or watchlist as text for an AI model.
//
// A name tells a model nothing, and most models cannot look into the terminal. So an attached
// portfolio or watchlist goes out as a table: with the time of its prices, what could not be
// priced, and the totals of the rows that did not fit. The user is shown the same text.
//
// Figures are written with a decimal point and thousands commas whatever the user's locale,
// because the reader is a model. A figure that is not known is "-", never 0.
//
// Header-only (Qt Core); covered by tests/tst_own_data_table.cpp.

#include "screens/portfolio/PortfolioTypes.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QLocale>
#include <QString>
#include <QStringList>
#include <QVector>

#include <algorithm>
#include <cmath>

namespace fincept::ai_chat {

/// One symbol of a watchlist with its last price; absent figures are NaN.
struct WatchedSymbol {
    QString symbol;
    QString name;
    double price = portfolio::kAbsent;
    double change = portfolio::kAbsent;     ///< since the previous close, in `currency`
    double change_pct = portfolio::kAbsent; ///< percent
    QString currency;                       ///< as quoted ("GBp")
    QString price_date;                     ///< trading day of the price, "YYYY-MM-DD"
    bool saved = false;                     ///< an older price: the source could not be asked for a new one
};

struct OwnDataTable {
    QString text;   ///< exactly what is sent
    int listed = 0; ///< rows in the table
    int total = 0;  ///< rows the portfolio or watchlist has
};

namespace own_data_detail {

constexpr int kMaxNamed = 20; ///< symbols a note lists by name

/// Text from outside in a table cell: one line, no column separator.
inline QString cell(QString s) {
    s = s.simplified();
    s.replace(QLatin1Char('|'), QLatin1Char('/'));
    return s.isEmpty() ? QStringLiteral("-") : s;
}

inline QString number(double v, int decimals) {
    if (!std::isfinite(v))
        return QStringLiteral("-");
    if (std::abs(v) < 0.5 * std::pow(10.0, -decimals))
        v = 0; // no "-0.00"
    return QLocale(QLocale::English, QLocale::UnitedStates).toString(v, 'f', decimals);
}

inline QString signed_number(double v, int decimals) {
    const QString s = number(v, decimals);
    const bool rises = std::isfinite(v) && v >= 0.5 * std::pow(10.0, -decimals);
    return rises ? QLatin1Char('+') + s : s;
}

/// A price or a quantity: the decimals it needs (five digits of a price below 1), no zeros
/// at the end.
inline QString plain_number(double v, int decimals) {
    if (!std::isfinite(v))
        return QStringLiteral("-");
    if (const double a = std::abs(v); a > 0 && a < 1)
        decimals = std::clamp(4 - static_cast<int>(std::floor(std::log10(a))), decimals, 12);
    QString s = number(v, decimals);
    if (s.contains(QLatin1Char('.'))) {
        while (s.endsWith(QLatin1Char('0')))
            s.chop(1);
        if (s.endsWith(QLatin1Char('.')))
            s.chop(1);
    }
    return s;
}

/// "2026-12-28 15:42 (UTC+05:30)"
inline QString moment(const QDateTime& t) {
    const int offset = t.offsetFromUtc();
    const int minutes = std::abs(offset) / 60;
    return QStringLiteral("%1 (UTC%2%3:%4)")
        .arg(t.toString(QStringLiteral("yyyy-MM-dd HH:mm")), QString(QLatin1Char(offset < 0 ? '-' : '+')))
        .arg(minutes / 60, 2, 10, QLatin1Char('0'))
        .arg(minutes % 60, 2, 10, QLatin1Char('0'));
}

/// "AAPL, MSFT, NVDA and 4 more"
inline QString names(const QStringList& symbols) {
    if (symbols.size() <= kMaxNamed)
        return symbols.join(QStringLiteral(", "));
    return QCoreApplication::translate("OwnDataTable", "%1 and %2 more")
        .arg(symbols.mid(0, kMaxNamed).join(QStringLiteral(", ")), QString::number(symbols.size() - kMaxNamed));
}

struct Column {
    QString title;
    bool optional = false; ///< left out first when the table does not fit
    QStringList cells;     ///< one per row
    QString total{};       ///< in the last row, for a table that has one
};

inline QString table_line(const QStringList& cells) {
    return QStringLiteral("| ") + cells.join(QStringLiteral(" | ")) + QStringLiteral(" |");
}

/// Lays `columns` out between `before` and `after`, with as many of the rows as fit `max_chars`
/// (the head and the totals are always there). `beyond`: rows there are besides those in
/// `columns`. `not_listed(n)`: the line about everything from row n on.
template <typename NotListed>
OwnDataTable lay_out(const QStringList& before, QVector<Column> columns, bool has_total, const QStringList& after,
                     qsizetype max_chars, qsizetype beyond, NotListed not_listed) {
    OwnDataTable out;
    out.listed = columns.isEmpty() ? 0 : static_cast<int>(columns.first().cells.size());
    out.total = out.listed + static_cast<int>(beyond);

    const auto compose = [&](int rows) {
        QStringList lines = before;
        lines << QString();
        QStringList line;
        for (const Column& c : columns)
            line << c.title;
        lines << table_line(line);
        lines << QStringLiteral("|") + QStringLiteral("---|").repeated(columns.size());
        for (int r = 0; r < rows; ++r) {
            line.clear();
            for (const Column& c : columns)
                line << c.cells.at(r);
            lines << table_line(line);
        }
        if (has_total) {
            line.clear();
            for (const Column& c : columns)
                line << c.total;
            lines << table_line(line);
        }
        lines << QString();
        if (rows < out.total)
            lines << not_listed(rows);
        lines += after;
        while (!lines.isEmpty() && lines.last().isEmpty())
            lines.removeLast();
        return lines.join(QLatin1Char('\n'));
    };

    out.text = compose(out.listed);
    if (out.text.size() <= max_chars)
        return out;
    columns.removeIf([](const Column& c) { return c.optional; });
    out.text = compose(out.listed);
    while (out.listed > 0 && out.text.size() > max_chars) {
        // Rows are of similar length: drop about as many as are too much, at least one.
        const qsizetype per_row = std::max<qsizetype>(20, out.text.size() / (out.listed + 1));
        const qsizetype too_many = (out.text.size() - max_chars) / per_row;
        out.listed = std::max(0, out.listed - static_cast<int>(std::clamp<qsizetype>(too_many, 1, out.listed)));
        out.text = compose(out.listed);
    }
    return out;
}

/// The one trading day every row's price is from; empty when they differ or none is known.
inline QString common_date(const QStringList& dates) {
    QString day;
    for (const QString& d : dates) {
        if (d.isEmpty())
            continue;
        if (day.isEmpty())
            day = d;
        else if (d != day)
            return {};
    }
    return day;
}

/// The line about the day of the prices, or a column when the rows differ.
inline void add_price_dates(const QStringList& dates, QStringList& before, QVector<Column>& columns) {
    if (const QString day = common_date(dates); !day.isEmpty()) {
        before << QCoreApplication::translate("OwnDataTable", "The prices are from the trading day %1.").arg(day);
        return;
    }
    if (std::all_of(dates.begin(), dates.end(), [](const QString& d) { return d.isEmpty(); }))
        return;
    Column c{QCoreApplication::translate("OwnDataTable", "Price from"), false, {}};
    for (const QString& d : dates)
        c.cells << cell(d);
    columns.append(c);
}

} // namespace own_data_detail

/// A portfolio: every position with its cost, value, weight, day and total profit/loss, largest
/// first. `read_at`: when the figures were read, in local time.
inline OwnDataTable portfolio_table(const portfolio::PortfolioSummary& s, const QDateTime& read_at,
                                    qsizetype max_chars) {
    using namespace own_data_detail;
    const QString base = s.base_currency.isEmpty() ? s.portfolio.currency : s.base_currency;

    QVector<portfolio::HoldingWithQuote> rows;
    for (const portfolio::HoldingWithQuote& h : s.holdings)
        if (h.quantity != 0)
            rows.append(h);
    std::stable_sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) {
        if (a.valued() != b.valued())
            return a.valued();
        return a.valued() ? std::abs(a.market_value) > std::abs(b.market_value) : a.cost_basis > b.cost_basis;
    });

    QStringList before{
        QCoreApplication::translate("OwnDataTable", "Portfolio “%1”, read from the user's terminal on %2.")
            .arg(cell(s.portfolio.name), moment(read_at))};
    QStringList after;
    if (s.cash_in_nav && !s.cash_balances.isEmpty()) {
        QStringList cash;
        QStringList currencies = s.cash_balances.keys();
        currencies.sort();
        for (const QString& c : std::as_const(currencies))
            cash << c + QLatin1Char(' ') + number(s.cash_balances.value(c), 2);
        after << QCoreApplication::translate("OwnDataTable", "Cash in the portfolio, not in the table: %1.")
                     .arg(cash.join(QStringLiteral(", ")));
        if (std::isfinite(s.cash_value) && s.valued_positions > 0)
            after << QCoreApplication::translate("OwnDataTable", "Value with cash: %1 %2.")
                         .arg(base, number(s.total_market_value, 2));
    }
    if (std::abs(s.total_realized_pnl) >= 0.005 || std::abs(s.total_dividends) >= 0.005)
        after << QCoreApplication::translate("OwnDataTable",
                                             "Not in the table: realised profit/loss so far %1 %2, dividends received "
                                             "%1 %3.")
                     .arg(base, signed_number(s.total_realized_pnl, 2), number(s.total_dividends, 2));
    if (rows.isEmpty()) {
        before << QCoreApplication::translate("OwnDataTable", "It holds no positions.");
        return {(before + after).join(QLatin1Char('\n')), 0, 0};
    }

    before << QCoreApplication::translate("OwnDataTable",
                                          "Value, cost and profit/loss are in %1. Average cost and last price are in "
                                          "the currency of the row.")
                  .arg(base);
    const auto money = [&base](const char* title) {
        return QStringLiteral("%1 (%2)").arg(QCoreApplication::translate("OwnDataTable", title), base);
    };
    Column symbol{QCoreApplication::translate("OwnDataTable", "Symbol"),
                  false,
                  {},
                  QCoreApplication::translate("OwnDataTable", "Total")};
    Column name{QCoreApplication::translate("OwnDataTable", "Name"), true, {}};
    Column quantity{QCoreApplication::translate("OwnDataTable", "Quantity"), false, {}};
    Column average{QCoreApplication::translate("OwnDataTable", "Average cost"), false, {}};
    Column last{QCoreApplication::translate("OwnDataTable", "Last price"), false, {}};
    Column currency{QCoreApplication::translate("OwnDataTable", "Currency"), false, {}};
    Column cost{money(QT_TRANSLATE_NOOP("OwnDataTable", "Cost")), false, {}};
    Column value{money(QT_TRANSLATE_NOOP("OwnDataTable", "Value")), false, {}};
    Column weight{QCoreApplication::translate("OwnDataTable", "Weight %"), false, {}};
    Column day{money(QT_TRANSLATE_NOOP("OwnDataTable", "Day P&L")), false, {}};
    Column day_pct{QCoreApplication::translate("OwnDataTable", "Day %"), false, {}};
    Column pnl{money(QT_TRANSLATE_NOOP("OwnDataTable", "Total P&L")), false, {}};
    Column pnl_pct{QCoreApplication::translate("OwnDataTable", "Total P&L %"), false, {}};
    Column sector{QCoreApplication::translate("OwnDataTable", "Sector"), true, {}};
    QStringList dates;
    bool any_name = false;
    bool any_sector = false;
    bool any_foreign = false;
    for (const portfolio::HoldingWithQuote& h : std::as_const(rows)) {
        symbol.cells << cell(h.symbol);
        name.cells << cell(h.name);
        quantity.cells << plain_number(h.quantity, 8);
        average.cells << plain_number(h.avg_buy_price, 4);
        last.cells << plain_number(h.current_price, 4);
        currency.cells << cell(h.price_currency);
        cost.cells << number(h.cost_basis, 2);
        value.cells << number(h.market_value, 2);
        weight.cells << number(h.weight, 2);
        day.cells << signed_number(h.day_change_value, 2);
        day_pct.cells << signed_number(h.day_change_percent, 2);
        pnl.cells << signed_number(h.unrealized_pnl, 2);
        pnl_pct.cells << signed_number(h.unrealized_pnl_percent, 2);
        sector.cells << cell(h.sector);
        dates << h.as_of;
        any_name = any_name || (!h.name.trimmed().isEmpty() && h.name != h.symbol);
        any_sector = any_sector || !h.sector.trimmed().isEmpty();
        any_foreign = any_foreign || (!h.currency.isEmpty() && h.currency != base);
    }
    const bool known = s.valued_positions > 0;
    cost.total = known ? number(s.total_cost_basis, 2) : QStringLiteral("-");
    value.total = known ? number(s.total_cost_basis + s.total_unrealized_pnl, 2) : QStringLiteral("-");
    weight.total = known ? number(100, 2) : QStringLiteral("-");
    day.total = known ? signed_number(s.total_day_change, 2) : QStringLiteral("-");
    day_pct.total = known ? signed_number(s.total_day_change_percent, 2) : QStringLiteral("-");
    pnl.total = known ? signed_number(s.total_unrealized_pnl, 2) : QStringLiteral("-");
    pnl_pct.total = known ? signed_number(s.total_unrealized_pnl_percent, 2) : QStringLiteral("-");

    QVector<Column> columns{symbol};
    if (any_name)
        columns << name;
    columns << quantity << average << last << currency << cost << value << weight << day << day_pct << pnl << pnl_pct;
    if (any_sector)
        columns << sector;
    add_price_dates(dates, before, columns);

    QStringList notes;
    if (!s.unpriced.isEmpty())
        notes << QCoreApplication::translate(
                     "OwnDataTable", "No price could be read for %1. Their value is not known, and they are not "
                                     "in the total.")
                     .arg(names(s.unpriced));
    if (!s.fx_missing.isEmpty())
        notes << QCoreApplication::translate("OwnDataTable",
                                             "No exchange rate could be read for %1. They are not in the total.")
                     .arg(names(s.fx_missing));
    if (!s.fx_stale.isEmpty())
        notes << QCoreApplication::translate("OwnDataTable",
                                             "The exchange rates of %1 are old, so the converted figures are "
                                             "approximate.")
                     .arg(names(s.fx_stale));
    if (s.cost_at_spot && any_foreign)
        notes << QCoreApplication::translate("OwnDataTable",
                                             "Costs are converted at today's exchange rates, so the profit/loss leaves "
                                             "out what currencies did.");

    const auto not_listed = [&rows, &base](int from) {
        double worth = 0;
        double gain = 0;
        double moved = 0;
        double share = 0;
        int unknown = 0;
        for (qsizetype i = from; i < rows.size(); ++i) {
            const portfolio::HoldingWithQuote& h = rows.at(i);
            if (!h.valued()) {
                ++unknown;
                continue;
            }
            worth += h.market_value;
            share += h.weight;
            gain += h.unrealized_pnl;
            if (std::isfinite(h.day_change_value))
                moved += h.day_change_value;
        }
        QString line = QCoreApplication::translate("OwnDataTable",
                                                   "%1 smaller positions are not listed, but counted in the total. "
                                                   "Together: value %2 %3 (%4 %), day P&L %2 %5, total P&L %2 %6.")
                           .arg(QString::number(rows.size() - from), base, number(worth, 2), number(share, 2),
                                signed_number(moved, 2), signed_number(gain, 2));
        if (unknown > 0)
            line += QLatin1Char(' ') +
                    QCoreApplication::translate("OwnDataTable", "%1 of them have no price, so they are not counted.")
                        .arg(unknown);
        return line;
    };
    return lay_out(before, columns, /*has_total=*/true, notes + after, max_chars, /*beyond=*/0, not_listed);
}

/// A watchlist in the user's order: last price and change of every symbol. `more`: symbols of a
/// very long list that come after `rows` and were not looked up.
inline OwnDataTable watchlist_table(const QString& list_name, const QVector<WatchedSymbol>& rows,
                                    const QDateTime& read_at, qsizetype max_chars, const QStringList& more = {}) {
    using namespace own_data_detail;
    QStringList before{
        QCoreApplication::translate("OwnDataTable", "Watchlist “%1”, read from the user's terminal on %2.")
            .arg(cell(list_name), moment(read_at))};
    if (rows.isEmpty()) {
        before << QCoreApplication::translate("OwnDataTable", "It holds no symbols.");
        return {before.join(QLatin1Char('\n')), 0, 0};
    }
    Column symbol{QCoreApplication::translate("OwnDataTable", "Symbol"), false, {}};
    Column name{QCoreApplication::translate("OwnDataTable", "Name"), true, {}};
    Column last{QCoreApplication::translate("OwnDataTable", "Last price"), false, {}};
    Column currency{QCoreApplication::translate("OwnDataTable", "Currency"), false, {}};
    Column change{QCoreApplication::translate("OwnDataTable", "Change"), false, {}};
    Column change_pct{QCoreApplication::translate("OwnDataTable", "Change %"), false, {}};
    QStringList dates;
    QStringList unpriced;
    QStringList saved;
    bool any_name = false;
    for (const WatchedSymbol& w : rows) {
        const bool priced = std::isfinite(w.price);
        symbol.cells << cell(w.symbol);
        name.cells << cell(w.name);
        last.cells << plain_number(w.price, 4);
        currency.cells << cell(priced ? w.currency : QString());
        const QString moved = plain_number(w.change, 4);
        change.cells << (std::isfinite(w.change) && w.change > 0 ? QLatin1Char('+') + moved : moved);
        change_pct.cells << signed_number(w.change_pct, 2);
        dates << (priced ? w.price_date : QString());
        any_name = any_name || (!w.name.trimmed().isEmpty() && w.name != w.symbol);
        if (!priced)
            unpriced << w.symbol;
        else if (w.saved)
            saved << w.symbol;
    }
    QVector<Column> columns{symbol};
    if (any_name)
        columns << name;
    columns << last << currency << change << change_pct;
    add_price_dates(dates, before, columns);
    before << QCoreApplication::translate("OwnDataTable", "The change is since the previous close.");

    QStringList notes;
    if (!unpriced.isEmpty())
        notes << QCoreApplication::translate("OwnDataTable", "No price could be read for %1.").arg(names(unpriced));
    if (!saved.isEmpty())
        notes << QCoreApplication::translate("OwnDataTable",
                                             "Older saved prices, because no newer ones could be read: %1.")
                     .arg(names(saved));
    const auto not_listed = [&rows, &more](int from) {
        QStringList rest;
        for (qsizetype i = from; i < rows.size(); ++i)
            rest << rows.at(i).symbol;
        rest += more;
        return QCoreApplication::translate("OwnDataTable", "Also on the watchlist, without figures here: %1.")
            .arg(names(rest));
    };
    return lay_out(before, columns, /*has_total=*/false, notes, max_chars, more.size(), not_listed);
}

} // namespace fincept::ai_chat
