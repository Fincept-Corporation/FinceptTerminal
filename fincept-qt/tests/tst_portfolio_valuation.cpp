// Unit tests for multi-currency cost basis FX modes in PortfolioValuation.

#include "services/portfolio/PortfolioValuation.h"

#include <QtTest>

#include <cmath>

using fincept::portfolio::cost_fx_basis_from_string;
using fincept::portfolio::cost_fx_basis_to_string;
using fincept::portfolio::CostFxBasis;
using fincept::portfolio::LedgerPosition;
using fincept::portfolio::LedgerResult;
using fincept::portfolio::Portfolio;
using fincept::portfolio::PortfolioAsset;
using fincept::portfolio::TaxLot;
using fincept::portfolio::valuation_currencies;
using fincept::portfolio::ValuationInputs;
using fincept::portfolio::value_portfolio;
using fincept::services::QuoteData;

class TestPortfolioValuation : public QObject {
    Q_OBJECT

  private slots:
    void test_purchase_date_vs_current_spot_fx() {
        Portfolio pf;
        pf.id = QStringLiteral("p1");
        pf.currency = QStringLiteral("USD");

        PortfolioAsset asset;
        asset.symbol = QStringLiteral("SAP.DE");
        asset.quantity = 10.0;
        asset.avg_buy_price = 100.0;

        QuoteData q;
        q.symbol = QStringLiteral("SAP.DE");
        q.price = 110.0;
        q.currency = QStringLiteral("EUR");

        TaxLot lot;
        lot.quantity = 10.0;
        lot.cost_local = 1000.0;
        lot.cost_base = 1050.0; // purchased when 1 EUR = 1.05 USD
        lot.fx_rate = 1.05;

        LedgerPosition lp;
        lp.symbol = QStringLiteral("SAP.DE");
        lp.currency = QStringLiteral("EUR");
        lp.quantity = 10.0;
        lp.cost_local = 1000.0;
        lp.cost_base = 1050.0;
        lp.lots.append(lot);

        LedgerResult ledger;
        ledger.positions.insert(QStringLiteral("SAP.DE"), lp);

        ValuationInputs in;
        in.portfolio = pf;
        in.assets = {asset};
        in.quotes.insert(QStringLiteral("SAP.DE"), q);
        in.ledger = &ledger;
        in.spot_fx = [](const QString& ccy) -> std::optional<double> {
            if (ccy == QLatin1String("EUR"))
                return 1.20; // today: 1 EUR = 1.20 USD
            return std::nullopt;
        };

        // Default: PurchaseDate keeps historical cost_base (1050) and computes fx_pnl.
        const auto hist = value_portfolio(in);
        QVERIFY(hist.complete);
        QCOMPARE(hist.holdings.size(), 1);
        QVERIFY(hist.holdings.first().cost_fx_historical);
        QVERIFY(std::abs(hist.holdings.first().cost_basis - 1050.0) < 1e-6);
        QVERIFY(std::abs(hist.holdings.first().market_value - 1320.0) < 1e-6);
        QVERIFY(std::abs(hist.holdings.first().fx_pnl - 150.0) < 1e-6);

        // CurrentSpot: revalues cost basis at 1.20 (1200) and zeroes fx_pnl.
        in.cost_fx_basis = CostFxBasis::CurrentSpot;
        const auto spot = value_portfolio(in);
        QVERIFY(spot.complete);
        QVERIFY(!spot.holdings.first().cost_fx_historical);
        QVERIFY(std::abs(spot.holdings.first().cost_basis - 1200.0) < 1e-6);
        QVERIFY(std::abs(spot.holdings.first().market_value - 1320.0) < 1e-6);
        QVERIFY(std::abs(spot.holdings.first().fx_pnl - 0.0) < 1e-6);
    }

    // What was paid stays what it was: only the P&L shown follows the choice.
    void test_recorded_cost_in_both_modes() {
        PortfolioAsset sap; // 10 at 100 EUR when 1 EUR = 1.05 USD
        sap.symbol = QStringLiteral("SAP.DE");
        sap.quantity = 10.0;
        sap.avg_buy_price = 100.0;
        PortfolioAsset aapl; // 2 at 150 USD
        aapl.symbol = QStringLiteral("AAPL");
        aapl.quantity = 2.0;
        aapl.avg_buy_price = 150.0;
        const auto position = [](const QString& symbol, const QString& ccy, double qty, double local, double base) {
            TaxLot lot;
            lot.currency = ccy;
            lot.quantity = qty;
            lot.cost_local = local;
            lot.cost_base = base;
            lot.fx_rate = base / local;
            LedgerPosition lp;
            lp.symbol = symbol;
            lp.currency = ccy;
            lp.quantity = qty;
            lp.cost_local = local;
            lp.cost_base = base;
            lp.lots.append(lot);
            return lp;
        };
        const auto quote = [](const QString& symbol, const QString& ccy, double price) {
            QuoteData q;
            q.symbol = symbol;
            q.currency = ccy;
            q.price = price;
            return q;
        };
        LedgerResult ledger;
        ledger.positions.insert(sap.symbol, position(sap.symbol, QStringLiteral("EUR"), 10, 1000, 1050));
        ledger.positions.insert(aapl.symbol, position(aapl.symbol, QStringLiteral("USD"), 2, 300, 300));

        ValuationInputs in;
        in.portfolio.id = QStringLiteral("p1");
        in.portfolio.currency = QStringLiteral("USD");
        in.assets = {sap, aapl};
        in.quotes.insert(sap.symbol, quote(sap.symbol, QStringLiteral("EUR"), 90.0));
        in.quotes.insert(aapl.symbol, quote(aapl.symbol, QStringLiteral("USD"), 160.0));
        in.ledger = &ledger;
        in.spot_fx = [](const QString& ccy) -> std::optional<double> {
            return ccy == QLatin1String("EUR") ? std::optional(1.20) : std::nullopt;
        };
        const auto near = [](double a, double b) { return std::abs(a - b) < 1e-6; };

        const auto bought = value_portfolio(in);
        QVERIFY(!bought.cost_at_spot);
        QVERIFY(near(bought.total_cost_basis, 1350.0));
        QVERIFY(near(bought.recorded_cost_basis, 1350.0));
        QVERIFY(near(bought.total_unrealized_pnl, 50.0)); // 1080 + 320 - 1350
        QVERIFY(near(bought.total_price_pnl, -100.0));    // -100 EUR at 1.20, +20 USD
        QVERIFY(near(bought.total_fx_pnl, 150.0));
        QCOMPARE(bought.gainers, 2);

        in.cost_fx_basis = CostFxBasis::CurrentSpot;
        const auto spot = value_portfolio(in);
        QVERIFY(spot.cost_at_spot);
        QVERIFY(near(spot.total_market_value, bought.total_market_value));
        QVERIFY(near(spot.total_cost_basis, 1500.0));
        QVERIFY(near(spot.recorded_cost_basis, 1350.0));
        QVERIFY(near(spot.total_unrealized_pnl, -100.0)); // the price moves alone
        QVERIFY(near(spot.total_price_pnl, spot.total_unrealized_pnl));
        QVERIFY(std::isnan(spot.total_fx_pnl)); // left out, not zero
        QCOMPARE(spot.gainers, 1);
        QCOMPARE(spot.losers, 1);
        QVERIFY(near(spot.holdings.at(0).recorded_cost_basis, 1050.0));
        QVERIFY(near(spot.holdings.at(0).recorded_pnl(), 30.0));
        QVERIFY(near(spot.holdings.at(1).cost_basis, 300.0));

        // Nothing held in another currency: nothing is left out.
        in.assets = {aapl};
        QVERIFY(near(value_portfolio(in).total_fx_pnl, 0.0));
    }

    // A position the ledger does not explain has no purchase-day rate: its cost is at today's either way.
    void test_unexplained_position_costs_the_same_in_both_modes() {
        PortfolioAsset sap;
        sap.symbol = QStringLiteral("SAP.DE");
        sap.quantity = 10.0;
        sap.avg_buy_price = 100.0;
        QuoteData q;
        q.symbol = sap.symbol;
        q.currency = QStringLiteral("EUR");
        q.price = 110.0;
        const LedgerResult ledger;
        ValuationInputs in;
        in.portfolio.id = QStringLiteral("p1");
        in.portfolio.currency = QStringLiteral("USD");
        in.assets = {sap};
        in.quotes.insert(sap.symbol, q);
        in.ledger = &ledger;
        in.spot_fx = [](const QString&) { return std::optional(1.20); };
        for (const auto basis : {CostFxBasis::PurchaseDate, CostFxBasis::CurrentSpot}) {
            in.cost_fx_basis = basis;
            const auto s = value_portfolio(in);
            QVERIFY(!s.holdings.first().cost_fx_historical);
            QVERIFY(std::abs(s.holdings.first().cost_basis - 1200.0) < 1e-6);
            QVERIFY(std::abs(s.holdings.first().recorded_cost_basis - 1200.0) < 1e-6);
            QVERIFY(std::abs(s.recorded_cost_basis - 1200.0) < 1e-6);
            QVERIFY(std::isnan(s.total_fx_pnl));
        }
        // Without a rate there is no figure to show or keep.
        in.spot_fx = [](const QString&) { return std::optional<double>(); };
        const auto unknown = value_portfolio(in);
        QVERIFY(std::isnan(unknown.holdings.first().cost_basis));
        QVERIFY(std::isnan(unknown.holdings.first().recorded_cost_basis));
        QVERIFY(std::isnan(unknown.holdings.first().recorded_pnl()));
        QCOMPARE(unknown.recorded_cost_basis, 0.0);
    }

    // A US share bought in rupees in a rupee book costs those rupees, not as many dollars.
    void test_lots_paid_in_another_currency() {
        PortfolioAsset aapl;
        aapl.symbol = QStringLiteral("AAPL");
        aapl.quantity = 2.0;
        aapl.avg_buy_price = 15000.0;
        QuoteData q;
        q.symbol = aapl.symbol;
        q.currency = QStringLiteral("USD");
        q.price = 200.0;
        const auto lot = [](const char* ccy, double quantity, double local, double base) {
            TaxLot l;
            l.currency = QString::fromLatin1(ccy);
            l.quantity = quantity;
            l.cost_local = local;
            l.cost_base = base;
            return l;
        };
        const auto position = [&](const QVector<TaxLot>& lots) {
            LedgerPosition p;
            p.symbol = aapl.symbol;
            p.currency = lots.first().currency;
            p.cost_base = 0;
            for (const auto& l : lots) {
                p.quantity += l.quantity;
                p.cost_local += l.cost_local;
                p.cost_base += l.cost_base;
                p.mixed_currency = p.mixed_currency || l.currency != p.currency;
            }
            if (p.mixed_currency)
                p.cost_local = std::nan("");
            p.lots = lots;
            return p;
        };
        LedgerResult ledger;
        QHash<QString, double> rates{{QStringLiteral("USD"), 85.0}};
        ValuationInputs in;
        in.portfolio.id = QStringLiteral("p1");
        in.portfolio.currency = QStringLiteral("INR");
        in.assets = {aapl};
        in.quotes.insert(aapl.symbol, q);
        in.ledger = &ledger;
        in.spot_fx = [&rates](const QString& ccy) {
            return rates.contains(ccy) ? std::optional(rates.value(ccy)) : std::nullopt;
        };
        const auto near = [](double a, double b) { return std::abs(a - b) < 1e-6; };

        ledger.positions.insert(aapl.symbol, position({lot("INR", 2, 30000, 30000)}));
        for (const auto basis : {CostFxBasis::PurchaseDate, CostFxBasis::CurrentSpot}) {
            in.cost_fx_basis = basis;
            const auto s = value_portfolio(in);
            const auto& h = s.holdings.first();
            QVERIFY(s.complete && h.ledger_explained);
            QCOMPARE(h.paid_in, QStringLiteral("INR"));
            QVERIFY(near(h.cost_basis, 30000.0));
            QVERIFY(near(h.recorded_cost_basis, 30000.0));
            QVERIFY(near(h.unrealized_pnl, 4000.0)); // 2 x 200 x 85 - 30,000
            QVERIFY(near(h.avg_buy_price, 30000.0 / 85 / 2));
            QVERIFY(near(h.price_pnl, 4000.0));
            QVERIFY(std::isnan(h.fx_pnl) && !h.cost_fx_historical);
            QVERIFY(std::isnan(s.total_fx_pnl));
        }
        in.cost_fx_basis = CostFxBasis::PurchaseDate;

        // One lot in rupees, one in dollars (at 80 rupees).
        ledger.positions.insert(aapl.symbol, position({lot("INR", 1, 15000, 15000), lot("USD", 1, 190, 15200)}));
        auto s = value_portfolio(in);
        QVERIFY(near(s.recorded_cost_basis, 30200.0));
        QCOMPARE(s.holdings.first().paid_in, QStringLiteral("INR"));

        // Paid in euros on a day whose rate is not known, with no rate for today either.
        const double unknown = std::nan("");
        ledger.positions.insert(aapl.symbol, position({lot("EUR", 2, 330, unknown)}));
        QCOMPARE(valuation_currencies(in), QStringList({QStringLiteral("USD"), QStringLiteral("EUR")}));
        s = value_portfolio(in);
        QVERIFY(!s.complete);
        QCOMPARE(s.valued_positions, 0);
        QCOMPARE(s.fx_missing, QStringList{QStringLiteral("AAPL (EUR)")});
        QVERIFY(near(s.total_cost_basis, 0.0));
        rates.insert(QStringLiteral("EUR"), 100.0);
        s = value_portfolio(in);
        QVERIFY(s.complete);
        QVERIFY(near(s.recorded_cost_basis, 33000.0));
    }

    // One purchase day without a rate does not undo the rates that are known.
    void test_each_lot_at_its_own_rate() {
        PortfolioAsset sap;
        sap.symbol = QStringLiteral("SAP.DE");
        sap.quantity = 2.0;
        QuoteData q;
        q.symbol = sap.symbol;
        q.currency = QStringLiteral("EUR");
        q.price = 120.0;
        TaxLot known;
        known.currency = QStringLiteral("EUR");
        known.quantity = 1;
        known.cost_local = 100;
        known.cost_base = 105;
        TaxLot open_day = known;
        open_day.cost_base = std::nan("");
        LedgerPosition p;
        p.symbol = sap.symbol;
        p.currency = known.currency;
        p.quantity = 2;
        p.cost_local = 200;
        p.cost_base = std::nan("");
        p.lots = {known, open_day};
        LedgerResult ledger;
        ledger.positions.insert(sap.symbol, p);
        ValuationInputs in;
        in.portfolio.id = QStringLiteral("p1");
        in.portfolio.currency = QStringLiteral("USD");
        in.assets = {sap};
        in.quotes.insert(sap.symbol, q);
        in.ledger = &ledger;
        in.spot_fx = [](const QString&) { return std::optional(1.20); };
        const auto h = value_portfolio(in).holdings.first();
        QVERIFY(std::abs(h.cost_basis - 225.0) < 1e-6); // 105 + 100 x 1.20
        QVERIFY(std::abs(h.price_pnl - 48.0) < 1e-6);   // 40 EUR at 1.20
        QVERIFY(std::isnan(h.fx_pnl));
        QVERIFY(std::abs(h.avg_buy_price - 100.0) < 1e-6);
    }

    void test_setting_parsing() {
        QCOMPARE(cost_fx_basis_from_string(QStringLiteral("purchase_date")), CostFxBasis::PurchaseDate);
        QCOMPARE(cost_fx_basis_from_string(QStringLiteral("current_spot")), CostFxBasis::CurrentSpot);
        QCOMPARE(cost_fx_basis_from_string(QStringLiteral("spot")), CostFxBasis::CurrentSpot);
        QCOMPARE(cost_fx_basis_to_string(CostFxBasis::CurrentSpot), QStringLiteral("current_spot"));
        QCOMPARE(cost_fx_basis_to_string(CostFxBasis::PurchaseDate), QStringLiteral("purchase_date"));
    }
};

QTEST_GUILESS_MAIN(TestPortfolioValuation)
#include "tst_portfolio_valuation.moc"
