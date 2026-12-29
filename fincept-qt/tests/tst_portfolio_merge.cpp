// tests/tst_portfolio_merge.cpp
//
// src/trading/PortfolioMerge.h: what several accounts hold, as one list with one total. And
// mark_position() of TradingTypes.h, which moves a position's result with the price.

#include "trading/PortfolioMerge.h"

#include <QtTest>

using namespace fincept::trading;

namespace {

BrokerPosition position(const char* symbol, double quantity, double average, double last, double pnl,
                        const char* side = "LONG") {
    BrokerPosition p;
    p.symbol = QString::fromLatin1(symbol);
    p.quantity = quantity;
    p.avg_price = average;
    p.ltp = last;
    p.pnl = pnl;
    p.side = QString::fromLatin1(side);
    return p;
}

BrokerHolding holding(double quantity, double average, double last, double prev_close = 0) {
    BrokerHolding h;
    h.symbol = "ITC";
    h.quantity = quantity;
    h.avg_price = average;
    h.ltp = last;
    h.prev_close = prev_close;
    return h;
}

std::optional<double> same(double amount, const QString&) {
    return amount;
}

} // namespace

class TstPortfolioMerge : public QObject {
    Q_OBJECT
  private slots:
    void accounts_share_a_row();
    void other_exchanges_and_currencies_do_not();
    void a_short_counts_against_a_long();
    void us_option_contracts_are_a_hundred_shares();
    void a_tick_keeps_what_is_booked();
    void a_holding_without_a_price_is_not_worth_nothing();
    void one_accounts_price_serves_all();
    void totals_in_one_currency();
    void totals_over_currencies();
    void what_is_left_out_is_counted();
    void shares_owned_outright_are_invested();
    void a_position_moves_with_the_price();
};

void TstPortfolioMerge::accounts_share_a_row() {
    PortfolioRows rows;
    rows.add("RELIANCE", "NSE", "INR", merge::line_of(position("RELIANCE", 10, 1280, 1300, 200), 0));
    rows.add("RELIANCE", "NSE", "INR", merge::line_of(position("RELIANCE", 5, 1296, 1300, 20), 0));
    rows.add("TCS", "NSE", "INR", merge::line_of(position("TCS", 2, 3400, 3380, -40), 0));
    const auto all = rows.rows();
    QCOMPARE(all.size(), 2);
    QCOMPARE(all[0].children.size(), 2);
    QCOMPARE(all[0].total_qty, 15.0);
    QCOMPARE(all[0].w_avg_price, (10 * 1280.0 + 5 * 1296.0) / 15);
    QCOMPARE(all[0].pnl, 220.0);
    QCOMPARE(all[0].invested, 10 * 1280.0 + 5 * 1296.0);
    QCOMPARE(all[0].pnl_pct(), 220.0 / 19280 * 100);
    QCOMPARE(all[1].symbol, QString("TCS"));
}

void TstPortfolioMerge::other_exchanges_and_currencies_do_not() {
    PortfolioRows rows;
    const auto line = merge::line_of(position("SHEL", 1, 30, 31, 1), 0);
    rows.add("SHEL", "LSE", "GBP", line);
    rows.add("SHEL", "NYSE", "USD", line);
    rows.add("SHEL", "NYSE", "EUR", line);
    QCOMPARE(rows.rows().size(), 3);
}

void TstPortfolioMerge::a_short_counts_against_a_long() {
    PortfolioRows rows;
    rows.add("INFY", "NSE", "INR", merge::line_of(position("INFY", 10, 1500, 1520, 200), 0));
    rows.add("INFY", "NSE", "INR", merge::line_of(position("INFY", 10, 1510, 1520, -100, "SHORT"), 0));
    rows.add("INFY", "NSE", "INR", merge::line_of(position("INFY", -4, 1510, 1520, -40, ""), 0)); // signed itself
    const AggRow row = rows.rows().first();
    QCOMPARE(row.total_qty, -4.0);
    QCOMPARE(row.pnl, 60.0);
    // In percent of all that is at stake, not of the four shares net.
    QCOMPARE(row.pnl_pct(), 60.0 / (10 * 1500.0 + 10 * 1510.0 + 4 * 1510.0) * 100);
}

void TstPortfolioMerge::us_option_contracts_are_a_hundred_shares() {
    auto line = merge::line_of(position("AAPL  270115C00190000", 2, 5.00, 5.00, 0), 0);
    QCOMPARE(line.worth, 100.0);
    QCOMPARE(line.invested, 1000.0);
    QCOMPARE(line.pnl, 0.0);
    merge::mark(line, 5.50);
    QCOMPARE(line.pnl, 100.0);
    QCOMPARE(line.current, 1100.0);

    BrokerPosition gold = position("GOLD05FEB27FUT", 1, 130000, 130100, 10000); // a lot of 100
    gold.multiplier = 100;
    line = merge::line_of(gold, 0);
    merge::mark(line, 130150);
    QCOMPARE(line.pnl, 15000.0);
}

void TstPortfolioMerge::a_tick_keeps_what_is_booked() {
    BrokerPosition p = position("SBIN", 10, 800, 805, 550); // 50 open and 500 from an earlier sale today
    p.day_pnl = 550;
    auto line = merge::line_of(p, 0);
    merge::mark(line, 803);
    QCOMPARE(line.pnl, 530.0);
    QCOMPARE(line.day_pnl, 530.0);
    // Carried from yesterday: the day's part is the move since the close.
    line = merge::line_of(position("SBIN", 10, 800, 805, 50), 0);
    line.product = "NRML";
    line.day_pnl = merge::kUnknown;
    merge::mark(line, 806, 801);
    QCOMPARE(line.pnl, 60.0);
    QCOMPARE(line.day_pnl, 50.0);
}

void TstPortfolioMerge::a_holding_without_a_price_is_not_worth_nothing() {
    PortfolioRows rows;
    rows.add("ITC", "NSE", "INR", merge::line_of(holding(50, 380, 0)));
    AggRow row = rows.rows().first();
    QCOMPARE(row.invested, 19000.0);
    QVERIFY(std::isnan(row.current)); // it was 0, a loss of 100 %
    QVERIFY(std::isnan(row.pnl));
    merge::mark(row.children[0], 410, 405);
    merge::settle(row);
    QCOMPARE(row.current, 20500.0);
    QCOMPARE(row.pnl, 1500.0);
    QCOMPARE(row.day_pnl, 250.0);
}

void TstPortfolioMerge::one_accounts_price_serves_all() {
    PortfolioRows rows;
    rows.add("ITC", "NSE", "INR", merge::line_of(holding(100, 400, 410, 405)));
    rows.add("ITC", "NSE", "INR", merge::line_of(holding(50, 380, 0)));
    const AggRow row = rows.rows().first();
    QCOMPARE(row.total_qty, 150.0);
    QCOMPARE(row.invested, 59000.0);
    QCOMPARE(row.current, 150 * 410.0);
    QCOMPARE(row.pnl, 150 * 410.0 - 59000);
    QCOMPARE(row.day_pnl, 150 * 5.0);
}

void TstPortfolioMerge::totals_in_one_currency() {
    PortfolioRows positions, holdings;
    BrokerPosition p = position("RELIANCE", 10, 1280, 1300, 200);
    p.product_type = "MIS";
    positions.add("RELIANCE", "NSE", "INR", merge::line_of(p, 0));
    holdings.add("ITC", "NSE", "INR", merge::line_of(holding(100, 400, 410, 405)));
    QCOMPARE(summary_currency(positions.rows(), holdings.rows(), "USD"), QString("INR"));
    QCOMPARE(summary_currency({}, {}, "USD"), QString("USD"));

    PortfolioSummary sum;
    add_to_summary(sum, positions.rows().first(), false, same);
    add_to_summary(sum, holdings.rows().first(), true, same);
    QCOMPARE(sum.positions_pnl, 200.0);
    QCOMPARE(sum.positions_day_pnl, 200.0); // intraday: all of it is today's
    QCOMPARE(sum.holdings_pnl, 1000.0);
    QCOMPARE(sum.holdings_day_pnl, 500.0);
    QCOMPARE(sum.invested, 40000.0); // an intraday trade is no investment
    QCOMPARE(sum.current, 41000.0);
    QCOMPARE(sum.return_pct, 2.5);
}

void TstPortfolioMerge::totals_over_currencies() {
    PortfolioRows positions, holdings;
    positions.add("AAPL", "NASDAQ", "USD", merge::line_of(position("AAPL", 10, 200, 210, 100), 0));
    holdings.add("ITC", "NSE", "INR", merge::line_of(holding(100, 400, 410)));
    QCOMPARE(summary_currency(positions.rows(), holdings.rows(), "EUR"), QString("EUR"));
    const auto to_eur = [](double amount, const QString& currency) -> std::optional<double> {
        return amount * (currency == QLatin1String("USD") ? 0.9 : 0.01);
    };
    PortfolioSummary sum;
    add_to_summary(sum, positions.rows().first(), false, to_eur);
    add_to_summary(sum, holdings.rows().first(), true, to_eur);
    QCOMPARE(sum.positions_pnl, 90.0);
    QCOMPARE(sum.holdings_pnl, 10.0);
    QCOMPARE(sum.invested, 2000 * 0.9 + 40000 * 0.01);
}

void TstPortfolioMerge::what_is_left_out_is_counted() {
    PortfolioRows holdings;
    holdings.add("ITC", "NSE", "INR", merge::line_of(holding(100, 400, 410)));
    holdings.add("NOPRICE", "NSE", "INR", merge::line_of(holding(10, 100, 0)));
    holdings.add("SAP", "XETRA", "EUR", merge::line_of(holding(1, 100, 110)));
    const auto no_euro = [](double amount, const QString& currency) -> std::optional<double> {
        return currency == QLatin1String("EUR") ? std::nullopt : std::optional(amount);
    };
    PortfolioSummary sum;
    for (const AggRow& row : holdings.rows())
        add_to_summary(sum, row, true, no_euro);
    QCOMPARE(sum.unpriced, 1);
    QCOMPARE(sum.unconverted, 1);
    QCOMPARE(sum.invested, 40000.0); // and with it the return is that of what is counted
    QCOMPARE(sum.return_pct, 2.5);
}

void TstPortfolioMerge::shares_owned_outright_are_invested() {
    const auto total = [](const BrokerPosition& p) {
        PortfolioRows rows;
        rows.add(p.symbol, "NASDAQ", "USD", merge::line_of(p, 0));
        PortfolioSummary sum;
        add_to_summary(sum, rows.rows().first(), false, same);
        return sum.invested;
    };
    QCOMPARE(total(position("AAPL", 10, 200, 210, 100)), 2000.0); // brokers without a list of holdings
    QCOMPARE(total(position("AAPL", 10, 200, 210, -100, "SHORT")), 0.0);
    QCOMPARE(total(position("AAPL  270115C00190000", 2, 5, 5.5, 100)), 0.0);
    BrokerPosition p = position("RELIANCE", 10, 1280, 1300, 200);
    p.product_type = "MIS";
    QCOMPARE(total(p), 0.0);
    p.product_type = "CNC";
    QCOMPARE(total(p), 12800.0);
}

void TstPortfolioMerge::a_position_moves_with_the_price() {
    BrokerPosition p = position("SBIN", 10, 800, 805, 550);
    p.day_pnl = 550;
    mark_position(p, 803);
    QCOMPARE(p.pnl, 530.0);
    QCOMPARE(*p.day_pnl, 530.0);
    QCOMPARE(p.pnl_pct, 530.0 / 8000 * 100);

    p = position("SBIN", 10, 800, 805, -50, "SHORT");
    mark_position(p, 803);
    QCOMPARE(p.pnl, -30.0);

    p = position("AAPL  270115C00190000", 1, 2.50, 2.50, 0); // it showed a loss of 99 % when flat
    p.multiplier = 100;
    mark_position(p, 2.60);
    QCOMPARE(p.pnl, 10.0);
    QCOMPARE(p.pnl_pct, 4.0);

    p = position("SBIN", 10, 800, 0, 0); // the broker gave neither a price nor a result
    mark_position(p, 803);
    QCOMPARE(p.pnl, 30.0);

    p = position("SBIN", 0, 0, 805, 500); // closed today: its result stands
    mark_position(p, 900);
    QCOMPARE(p.pnl, 500.0);
}

QTEST_APPLESS_MAIN(TstPortfolioMerge)
#include "tst_portfolio_merge.moc"
