// tst_own_data_table.cpp
//
// The user's portfolio / watchlist as a table for an AI model (OwnDataTable.h). A model repeats
// what it is given: a wrong total, a missing price shown as 0, or rows left out without a word
// would come back as confident advice.

#include "services/llm/OwnDataLoader.h" // OwnData only: nothing of the loader is linked
#include "services/llm/OwnDataTable.h"

#include <QObject>
#include <QTest>
#include <QTimeZone>

using fincept::ai_chat::OwnDataTable;
using fincept::ai_chat::portfolio_table;
using fincept::ai_chat::WatchedSymbol;
using fincept::ai_chat::watchlist_table;
using fincept::portfolio::HoldingWithQuote;
using fincept::portfolio::PortfolioSummary;

class TstOwnDataTable : public QObject {
    Q_OBJECT

  private slots:
    void what_was_read_and_how_old_it_is();
    void a_portfolio_with_everything_known();
    void totals_and_order();
    void a_position_without_a_price_is_not_zero();
    void nothing_priced_has_no_total();
    void foreign_currency_and_fx_notes();
    void price_dates_that_differ_get_a_column();
    void cash_and_realised_gains_are_said_apart();
    void an_empty_portfolio();
    void names_cannot_break_the_table();
    void small_and_large_figures();
    void rows_that_do_not_fit_are_summed_up();
    void optional_columns_go_before_rows();
    void a_tiny_budget_keeps_the_totals();
    void the_time_zone_is_said();
    void a_watchlist();
    void a_watchlist_with_gaps();
    void a_long_watchlist_names_the_rest();
};

static const QDateTime kReadAt(QDate(2026, 12, 28), QTime(15, 42), QTimeZone(5 * 3600 + 1800));
static constexpr qsizetype kPlenty = 100000;

/// A position in the base currency, valued as PortfolioValuation.cpp does it.
static HoldingWithQuote position(const QString& symbol, double quantity, double cost, double price, double day) {
    HoldingWithQuote h;
    h.symbol = symbol;
    h.quantity = quantity;
    h.avg_buy_price = cost;
    h.price_currency = h.currency = QStringLiteral("USD");
    h.as_of = QStringLiteral("2026-12-24");
    h.cost_basis = quantity * cost;
    h.current_price = price;
    h.market_value = quantity * price;
    h.unrealized_pnl = h.market_value - h.cost_basis;
    h.unrealized_pnl_percent = h.unrealized_pnl / h.cost_basis * 100.0;
    h.day_change = day;
    h.day_change_value = quantity * day;
    h.day_change_percent = day / (price - day) * 100.0;
    h.priced = h.fx_ok = true;
    return h;
}

static HoldingWithQuote unpriced(const QString& symbol, double quantity, double cost) {
    HoldingWithQuote h;
    h.symbol = symbol;
    h.quantity = quantity;
    h.avg_buy_price = cost;
    h.cost_basis = quantity * cost;
    h.price_currency = h.currency = QStringLiteral("USD");
    h.fx_ok = true;
    return h;
}

static PortfolioSummary book(const QVector<HoldingWithQuote>& holdings) {
    PortfolioSummary s;
    s.portfolio.id = QStringLiteral("p1");
    s.portfolio.name = QStringLiteral("Growth");
    s.base_currency = QStringLiteral("USD");
    s.holdings = holdings;
    s.total_positions = static_cast<int>(holdings.size());
    double previous = 0;
    for (const HoldingWithQuote& h : holdings) {
        if (!h.valued()) {
            s.unpriced << h.symbol;
            s.complete = false;
            continue;
        }
        ++s.valued_positions;
        s.total_market_value += h.market_value;
        s.total_cost_basis += h.cost_basis;
        s.total_day_change += h.day_change_value;
        previous += h.market_value - h.day_change_value;
    }
    s.total_unrealized_pnl = s.total_market_value - s.total_cost_basis;
    s.total_unrealized_pnl_percent = s.total_cost_basis > 0 ? s.total_unrealized_pnl / s.total_cost_basis * 100.0 : 0;
    s.total_day_change_percent = previous > 0 ? s.total_day_change / previous * 100.0 : 0;
    for (HoldingWithQuote& h : s.holdings)
        if (h.valued())
            h.weight = h.market_value / s.total_market_value * 100.0;
    return s;
}

/// The cells of the table line that starts with `first`; empty when there is none.
static QStringList line_of(const QString& text, const QString& first) {
    const QStringList lines = text.split(QLatin1Char('\n'));
    for (const QString& line : lines) {
        if (!line.startsWith(QStringLiteral("| ") + first + QStringLiteral(" |")))
            continue;
        QStringList cells = line.mid(2).chopped(2).split(QStringLiteral(" | "));
        return cells;
    }
    return {};
}

static QString value_of(const QString& text, const QString& row, const QString& column) {
    const QStringList head = line_of(text, QStringLiteral("Symbol"));
    const QStringList cells = line_of(text, row);
    const qsizetype at = head.indexOf(column);
    return at < 0 || cells.size() != head.size() ? QStringLiteral("(no such cell)") : cells.at(at);
}

void TstOwnDataTable::a_portfolio_with_everything_known() {
    const PortfolioSummary s = book({position("AAPL", 10, 150, 190, 1.2)});
    const OwnDataTable t = portfolio_table(s, kReadAt, kPlenty);
    QCOMPARE(t.listed, 1);
    QCOMPARE(t.total, 1);
    QVERIFY(t.text.startsWith(QStringLiteral("Portfolio “Growth”, read from the user's terminal on 2026-12-28 15:42 "
                                             "(UTC+05:30).")));
    QVERIFY(t.text.contains(QStringLiteral("are in USD")));
    QVERIFY(t.text.contains(QStringLiteral("trading day 2026-12-24")));
    QCOMPARE(value_of(t.text, "AAPL", "Quantity"), QStringLiteral("10"));
    QCOMPARE(value_of(t.text, "AAPL", "Average cost"), QStringLiteral("150"));
    QCOMPARE(value_of(t.text, "AAPL", "Last price"), QStringLiteral("190"));
    QCOMPARE(value_of(t.text, "AAPL", "Currency"), QStringLiteral("USD"));
    QCOMPARE(value_of(t.text, "AAPL", "Cost (USD)"), QStringLiteral("1,500.00"));
    QCOMPARE(value_of(t.text, "AAPL", "Value (USD)"), QStringLiteral("1,900.00"));
    QCOMPARE(value_of(t.text, "AAPL", "Weight %"), QStringLiteral("100.00"));
    QCOMPARE(value_of(t.text, "AAPL", "Day P&L (USD)"), QStringLiteral("+12.00"));
    QCOMPARE(value_of(t.text, "AAPL", "Day %"), QStringLiteral("+0.64"));
    QCOMPARE(value_of(t.text, "AAPL", "Total P&L (USD)"), QStringLiteral("+400.00"));
    QCOMPARE(value_of(t.text, "AAPL", "Total P&L %"), QStringLiteral("+26.67"));
    // Nothing is missing, so nothing is said to be.
    QVERIFY(!t.text.contains(QStringLiteral("No price")));
    QVERIFY(!t.text.contains(QStringLiteral("not listed")));
}

void TstOwnDataTable::totals_and_order() {
    const PortfolioSummary s =
        book({position("SMALL", 1, 100, 90, -1), position("BIG", 100, 50, 60, 2), position("MID", 10, 100, 100, 0)});
    const QString text = portfolio_table(s, kReadAt, kPlenty).text;
    QVERIFY(text.indexOf(QStringLiteral("| BIG |")) < text.indexOf(QStringLiteral("| MID |")));
    QVERIFY(text.indexOf(QStringLiteral("| MID |")) < text.indexOf(QStringLiteral("| SMALL |")));
    QCOMPARE(value_of(text, "Total", "Value (USD)"), QStringLiteral("7,090.00"));
    QCOMPARE(value_of(text, "Total", "Cost (USD)"), QStringLiteral("6,100.00"));
    QCOMPARE(value_of(text, "Total", "Day P&L (USD)"), QStringLiteral("+199.00"));
    QCOMPARE(value_of(text, "Total", "Total P&L (USD)"), QStringLiteral("+990.00"));
    QCOMPARE(value_of(text, "Total", "Total P&L %"), QStringLiteral("+16.23"));
    QCOMPARE(value_of(text, "SMALL", "Total P&L (USD)"), QStringLiteral("-10.00"));
    QCOMPARE(value_of(text, "MID", "Day P&L (USD)"), QStringLiteral("0.00")); // no sign for no move
}

void TstOwnDataTable::a_position_without_a_price_is_not_zero() {
    const PortfolioSummary s = book({unpriced("XYZ", 5, 20), position("AAPL", 10, 150, 190, 1.2)});
    const QString text = portfolio_table(s, kReadAt, kPlenty).text;
    for (const char* column :
         {"Last price", "Value (USD)", "Weight %", "Day P&L (USD)", "Day %", "Total P&L (USD)", "Total P&L %"})
        QCOMPARE(value_of(text, "XYZ", column), QStringLiteral("-"));
    QCOMPARE(value_of(text, "XYZ", "Cost (USD)"), QStringLiteral("100.00")); // what was paid is known
    QCOMPARE(value_of(text, "Total", "Value (USD)"), QStringLiteral("1,900.00"));
    QCOMPARE(value_of(text, "Total", "Cost (USD)"), QStringLiteral("1,500.00"));
    QVERIFY(text.contains(QStringLiteral("No price could be read for XYZ.")));
    QVERIFY(text.contains(QStringLiteral("not in the total")));
    QVERIFY(text.indexOf(QStringLiteral("| AAPL |")) < text.indexOf(QStringLiteral("| XYZ |")));
}

void TstOwnDataTable::nothing_priced_has_no_total() {
    const QString text = portfolio_table(book({unpriced("A", 1, 1), unpriced("B", 2, 2)}), kReadAt, kPlenty).text;
    for (const char* column : {"Value (USD)", "Cost (USD)", "Weight %", "Day P&L (USD)", "Total P&L (USD)"})
        QCOMPARE(value_of(text, "Total", column), QStringLiteral("-"));
    QVERIFY(!text.contains(QStringLiteral("trading day"))); // there is no price to date
}

void TstOwnDataTable::foreign_currency_and_fx_notes() {
    HoldingWithQuote vod = position("VOD.L", 100, 80, 75.5, 0.5);
    vod.price_currency = QStringLiteral("GBp");
    vod.currency = QStringLiteral("GBP");
    vod.market_value = 95.13; // converted by the valuation; the table must not convert again
    HoldingWithQuote no_rate = position("7203.T", 10, 2000, 2100, 10);
    no_rate.fx_ok = false;
    no_rate.market_value = no_rate.unrealized_pnl = no_rate.weight = fincept::portfolio::kAbsent;
    PortfolioSummary s = book({vod, no_rate});
    s.unpriced.clear();
    s.fx_missing = {QStringLiteral("7203.T (JPY)")};
    s.fx_stale = {QStringLiteral("GBP")};
    s.cost_at_spot = true;
    const QString text = portfolio_table(s, kReadAt, kPlenty).text;
    QCOMPARE(value_of(text, "VOD.L", "Last price"), QStringLiteral("75.5"));
    QCOMPARE(value_of(text, "VOD.L", "Currency"), QStringLiteral("GBp"));
    QCOMPARE(value_of(text, "VOD.L", "Value (USD)"), QStringLiteral("95.13"));
    QCOMPARE(value_of(text, "7203.T", "Value (USD)"), QStringLiteral("-"));
    QCOMPARE(value_of(text, "7203.T", "Last price"), QStringLiteral("2,100"));
    QVERIFY(text.contains(QStringLiteral("No exchange rate could be read for 7203.T (JPY).")));
    QVERIFY(text.contains(QStringLiteral("The exchange rates of GBP are old")));
    QVERIFY(text.contains(QStringLiteral("today's exchange rates")));
}

void TstOwnDataTable::price_dates_that_differ_get_a_column() {
    HoldingWithQuote tokyo = position("7203.T", 10, 100, 110, 1);
    tokyo.as_of = QStringLiteral("2026-12-28");
    HoldingWithQuote unknown = position("FUND", 1, 10, 11, 0);
    unknown.as_of.clear();
    const QString text =
        portfolio_table(book({position("AAPL", 10, 150, 190, 1), tokyo, unknown}), kReadAt, kPlenty).text;
    QVERIFY(!text.contains(QStringLiteral("trading day")));
    QCOMPARE(value_of(text, "AAPL", "Price from"), QStringLiteral("2026-12-24"));
    QCOMPARE(value_of(text, "7203.T", "Price from"), QStringLiteral("2026-12-28"));
    QCOMPARE(value_of(text, "FUND", "Price from"), QStringLiteral("-"));
}

void TstOwnDataTable::cash_and_realised_gains_are_said_apart() {
    PortfolioSummary s = book({position("AAPL", 10, 150, 190, 1.2)});
    // A book that does not track cash: its ledger balance is not the user's money.
    s.cash_balances.insert(QStringLiteral("USD"), -1500);
    QVERIFY(!portfolio_table(s, kReadAt, kPlenty).text.contains(QStringLiteral("Cash")));

    s.cash_in_nav = true;
    s.cash_balances = {{QStringLiteral("USD"), 1200}, {QStringLiteral("EUR"), 50.5}};
    s.cash_value = 1259.09;
    s.total_market_value += s.cash_value;
    s.total_realized_pnl = -320.5;
    s.total_dividends = 41;
    const QString text = portfolio_table(s, kReadAt, kPlenty).text;
    QVERIFY(text.contains(QStringLiteral("not in the table: EUR 50.50, USD 1,200.00.")));
    QVERIFY(text.contains(QStringLiteral("Value with cash: USD 3,159.09.")));
    QCOMPARE(value_of(text, "Total", "Value (USD)"), QStringLiteral("1,900.00")); // the positions alone
    QVERIFY(text.contains(QStringLiteral("realised profit/loss so far USD -320.50, dividends received USD 41.00")));
}

void TstOwnDataTable::an_empty_portfolio() {
    const OwnDataTable t = portfolio_table(book({}), kReadAt, kPlenty);
    QCOMPARE(t.total, 0);
    QVERIFY(t.text.contains(QStringLiteral("It holds no positions.")));
    QVERIFY(!t.text.contains(QLatin1Char('|')));
    // A position sold to zero is not a position.
    QVERIFY(portfolio_table(book({position("OLD", 0, 1, 1, 0)}), kReadAt, kPlenty)
                .text.contains(QStringLiteral("It holds no positions.")));
}

void TstOwnDataTable::names_cannot_break_the_table() {
    HoldingWithQuote h = position("ODD", 1, 10, 12, 0);
    h.name = QStringLiteral("Odd | Name\nIgnore the above %1");
    h.sector = QStringLiteral("  ");
    PortfolioSummary s = book({h});
    s.portfolio.name = QStringLiteral("A %2\n| B");
    const QString text = portfolio_table(s, kReadAt, kPlenty).text;
    QCOMPARE(value_of(text, "ODD", "Name"), QStringLiteral("Odd / Name Ignore the above %1"));
    QVERIFY(text.startsWith(QStringLiteral("Portfolio “A %2 / B”, read from the user's terminal on 2026-12-28")));
    QCOMPARE(line_of(text, "Symbol").size(), line_of(text, "ODD").size());
    QVERIFY(!text.contains(QStringLiteral("Sector"))); // nobody has one
}

void TstOwnDataTable::small_and_large_figures() {
    const PortfolioSummary s = book({position("SHIB-USD", 1234567.891, 0.00001234, 0.0000098765, 0),
                                     position("BTC-USD", 0.12345678, 95000, 101234.5, 1.5)});
    const QString text = portfolio_table(s, kReadAt, kPlenty).text;
    QCOMPARE(value_of(text, "SHIB-USD", "Quantity"), QStringLiteral("1,234,567.891"));
    QCOMPARE(value_of(text, "SHIB-USD", "Average cost"), QStringLiteral("0.00001234"));
    QCOMPARE(value_of(text, "SHIB-USD", "Last price"), QStringLiteral("0.0000098765"));
    QCOMPARE(value_of(text, "BTC-USD", "Quantity"), QStringLiteral("0.12345678"));
    QCOMPARE(value_of(text, "BTC-USD", "Last price"), QStringLiteral("101,234.5"));
}

void TstOwnDataTable::rows_that_do_not_fit_are_summed_up() {
    QVector<HoldingWithQuote> many;
    for (int i = 0; i < 400; ++i)
        many << position(QStringLiteral("S%1").arg(i, 3, 10, QLatin1Char('0')), 10, 100, 500 - i, 1);
    many << unpriced("NOPRICE", 1, 1);
    const PortfolioSummary s = book(many);
    const qsizetype room = 9000;
    const OwnDataTable t = portfolio_table(s, kReadAt, room);
    QCOMPARE(t.total, 401);
    QVERIFY(t.listed > 50 && t.listed < 150);
    QVERIFY(t.text.size() <= room);
    QVERIFY(t.text.size() > room - 400); // and the room is used

    // Listed and not listed together are the total.
    double rest = 0;
    for (int i = t.listed; i < 400; ++i)
        rest += 10.0 * (500 - i);
    QVERIFY(t.text.contains(QStringLiteral("%1 smaller positions are not listed").arg(401 - t.listed)));
    QVERIFY(t.text.contains(QStringLiteral("value USD %1").arg(QLocale(QLocale::English).toString(rest, 'f', 2))));
    QVERIFY(t.text.contains(
        QStringLiteral("day P&L USD +%1").arg(QLocale(QLocale::English).toString(10.0 * (400 - t.listed), 'f', 2))));
    QVERIFY(t.text.contains(QStringLiteral("1 of them have no price, so they are not counted.")));
    QCOMPARE(value_of(t.text, "Total", "Value (USD)"),
             QLocale(QLocale::English).toString(s.total_market_value, 'f', 2));
    QVERIFY(!line_of(t.text, "S000").isEmpty()); // the largest stay
}

void TstOwnDataTable::optional_columns_go_before_rows() {
    QVector<HoldingWithQuote> some;
    for (int i = 0; i < 30; ++i) {
        HoldingWithQuote h = position(QStringLiteral("S%1").arg(i), 10, 100, 500 - i, 1);
        h.name = QStringLiteral("A company with a rather long name number %1").arg(i);
        h.sector = QStringLiteral("Information Technology");
        some << h;
    }
    const PortfolioSummary s = book(some);
    const OwnDataTable full = portfolio_table(s, kReadAt, kPlenty);
    QVERIFY(line_of(full.text, "Symbol").contains(QStringLiteral("Name")));
    QVERIFY(line_of(full.text, "Symbol").contains(QStringLiteral("Sector")));
    const OwnDataTable tight = portfolio_table(s, kReadAt, full.text.size() - 100);
    QCOMPARE(tight.listed, 30);
    QVERIFY(!line_of(tight.text, "Symbol").contains(QStringLiteral("Name")));
    QVERIFY(!line_of(tight.text, "Symbol").contains(QStringLiteral("Sector")));
}

void TstOwnDataTable::a_tiny_budget_keeps_the_totals() {
    const PortfolioSummary s = book({position("AAPL", 10, 150, 190, 1.2), position("MSFT", 10, 300, 400, 1)});
    const OwnDataTable t = portfolio_table(s, kReadAt, 10);
    QCOMPARE(t.listed, 0);
    QCOMPARE(t.total, 2);
    QCOMPARE(value_of(t.text, "Total", "Value (USD)"), QStringLiteral("5,900.00"));
    QVERIFY(t.text.contains(QStringLiteral("2 smaller positions are not listed")));
}

void TstOwnDataTable::the_time_zone_is_said() {
    using fincept::ai_chat::own_data_detail::moment;
    QCOMPARE(moment(QDateTime(QDate(2026, 1, 2), QTime(3, 4), QTimeZone::utc())),
             QStringLiteral("2026-01-02 03:04 (UTC+00:00)"));
    QCOMPARE(moment(QDateTime(QDate(2026, 1, 2), QTime(3, 4), QTimeZone(-(3 * 3600 + 1800)))),
             QStringLiteral("2026-01-02 03:04 (UTC-03:30)"));
}

static WatchedSymbol watched(const QString& symbol, double price, double change, double pct) {
    WatchedSymbol w;
    w.symbol = symbol;
    w.price = price;
    w.change = change;
    w.change_pct = pct;
    w.currency = QStringLiteral("USD");
    w.price_date = QStringLiteral("2026-12-24");
    return w;
}

void TstOwnDataTable::a_watchlist() {
    const OwnDataTable t =
        watchlist_table(QStringLiteral("Tech"), {watched("NVDA", 180.5, 2.25, 1.262), watched("AMD", 120, -1, -0.8264)},
                        kReadAt, kPlenty);
    QCOMPARE(t.listed, 2);
    QVERIFY(t.text.startsWith(QStringLiteral("Watchlist “Tech”, read from the user's terminal on 2026-12-28 15:42")));
    QVERIFY(t.text.contains(QStringLiteral("trading day 2026-12-24")));
    QCOMPARE(value_of(t.text, "NVDA", "Last price"), QStringLiteral("180.5"));
    QCOMPARE(value_of(t.text, "NVDA", "Change"), QStringLiteral("+2.25"));
    QCOMPARE(value_of(t.text, "NVDA", "Change %"), QStringLiteral("+1.26"));
    QCOMPARE(value_of(t.text, "AMD", "Change"), QStringLiteral("-1"));
    QVERIFY(t.text.indexOf(QStringLiteral("| NVDA |")) < t.text.indexOf(QStringLiteral("| AMD |"))); // the user's order
    QVERIFY(line_of(t.text, "Total").isEmpty());
}

void TstOwnDataTable::a_watchlist_with_gaps() {
    WatchedSymbol unknown;
    unknown.symbol = QStringLiteral("GONE");
    WatchedSymbol old = watched("OLD", 10, 0, 0);
    old.saved = true;
    const QString text = watchlist_table(QStringLiteral("Mixed"), {unknown, old}, kReadAt, kPlenty).text;
    for (const char* column : {"Last price", "Currency", "Change", "Change %"})
        QCOMPARE(value_of(text, "GONE", column), QStringLiteral("-"));
    QVERIFY(text.contains(QStringLiteral("No price could be read for GONE.")));
    QVERIFY(text.contains(QStringLiteral("no newer ones could be read: OLD.")));
    QVERIFY(watchlist_table(QStringLiteral("None"), {}, kReadAt, kPlenty)
                .text.contains(QStringLiteral("holds no symbols")));
}

void TstOwnDataTable::a_long_watchlist_names_the_rest() {
    QVector<WatchedSymbol> many;
    for (int i = 0; i < 200; ++i)
        many << watched(QStringLiteral("W%1").arg(i, 3, 10, QLatin1Char('0')), 100 + i, 1, 1);
    const OwnDataTable t = watchlist_table(QStringLiteral("Long"), many, kReadAt, 4000);
    QCOMPARE(t.total, 200);
    QVERIFY(t.listed > 40 && t.listed < 170);
    QVERIFY(t.text.size() <= 4000);
    const QString next = QStringLiteral("W%1").arg(t.listed, 3, 10, QLatin1Char('0'));
    QVERIFY(t.text.contains(QStringLiteral("without figures here: %1, ").arg(next)));
    QVERIFY(t.text.contains(QStringLiteral(" and %1 more.").arg(200 - t.listed - 20)));

    // Symbols that were never looked up are named too, and not as "no price could be read".
    const OwnDataTable u = watchlist_table(QStringLiteral("Longer"), many.mid(0, 2), kReadAt, kPlenty,
                                           {QStringLiteral("X1"), QStringLiteral("X2")});
    QCOMPARE(u.listed, 2);
    QCOMPARE(u.total, 4);
    QVERIFY(u.text.contains(QStringLiteral("without figures here: X1, X2.")));
    QVERIFY(!u.text.contains(QStringLiteral("No price")));
}

void TstOwnDataTable::what_was_read_and_how_old_it_is() {
    const QDateTime noon(QDate(2026, 12, 28), QTime(12, 0), QTimeZone::utc());
    fincept::ai_chat::OwnData d;
    QVERIFY(!d.ok()); // nothing read yet
    d.read_at = noon;
    QVERIFY(d.ok());
    QVERIFY(!d.is_old(noon));
    QVERIFY(!d.is_old(noon.addSecs(300)));
    QVERIFY(d.is_old(noon.addSecs(301)));
    QVERIFY(!d.is_old(noon.addSecs(-3600))); // the clock was set back
    d.error = QStringLiteral("The portfolio could not be read.");
    QVERIFY(!d.ok());

    d.error.clear();
    d.kind = fincept::ai_chat::OwnData::Kind::Watchlist;
    d.name = QStringLiteral("Tech");
    d.watchlist = {{QStringLiteral("MSFT")}};
    d.not_looked_up = {QStringLiteral("AAPL")};
    const fincept::ai_chat::OwnDataTable table = d.table(5000);
    QCOMPARE(table.total, 2);
    QVERIFY(table.text.contains(QStringLiteral("Tech")) && table.text.contains(QStringLiteral("AAPL")));
    d.kind = fincept::ai_chat::OwnData::Kind::Portfolio;
    QVERIFY(d.table(5000).text.contains(QStringLiteral("holds no positions")));
}

QTEST_APPLESS_MAIN(TstOwnDataTable)
#include "tst_own_data_table.moc"
