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
