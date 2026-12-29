// Whose currency a screen's figures are in, how they are ranked, and what the results table says
// (src/services/screener/ScreenerMoney.h, src/screens/screener/ScreenerResultsModel). The three
// London listings are as Yahoo sends them; the exchange rates are made up.

#include "screens/screener/ScreenerResultsModel.h"
#include "ui/widgets/KeySortProxy.h"

#include <QTest>

#include <cmath>

using namespace fincept;
using namespace fincept::services;
namespace sm = fincept::services::screener_money;
using Model = fincept::screens::ScreenerResultsModel;

namespace {

constexpr double kTsmNaN = std::numeric_limits<double>::quiet_NaN();

ScreenerRow tsm_row(const char* symbol, const char* quote, double price, double cap, const char* cap_currency,
                    const char* reports_in, double revenue, double dividend) {
    ScreenerRow r;
    r.symbol = QLatin1String(symbol);
    r.currency = QLatin1String(quote);
    r.price = price;
    r.market_cap = cap;
    r.market_cap_currency = QLatin1String(cap_currency);
    r.financial_currency = QLatin1String(reports_in);
    r.fields = {{QStringLiteral("revenue"), revenue}, {QStringLiteral("dividend_ps"), dividend}};
    return r;
}

QVector<ScreenerRow> tsm_london() {
    return {tsm_row("TYT.L", "JPY", 3551, 41.66e12, "JPY", "JPY", 53.0e12, 100),
            tsm_row("AZN.L", "GBp", 13916, 215.8e9, "GBP", "USD", 62.4e9, 2.39),
            tsm_row("BNC.L", "GBp", 898, 129.4e9, "GBP", "EUR", 49.6e9, 0.2117)};
}

QVector<ScreenerRow> tsm_new_york() {
    return {tsm_row("AAPL", "USD", 250, 3.7e12, "USD", "USD", 4.0e11, 1.04),
            tsm_row("MSFT", "USD", 430, 3.2e12, "USD", "USD", 2.6e11, 3.32)};
}

QVector<ScreenerColumn> tsm_columns() {
    return {{QStringLiteral("revenue"),
             QStringLiteral("revenue"),
             QStringLiteral("Revenue (TTM)"),
             QStringLiteral("money"),
             {}},
            {QStringLiteral("dividend_ps"),
             QStringLiteral("dividend_ps"),
             QStringLiteral("Fwd Dividend / Share"),
             QStringLiteral("listing_per_share"),
             {}}};
}

const QHash<QString, double> kTsmDollars{{QStringLiteral("USD"), 1.0},
                                         {QStringLiteral("GBP"), 1.30},
                                         {QStringLiteral("GBp"), 0.013},
                                         {QStringLiteral("JPY"), 0.0065},
                                         {QStringLiteral("EUR"), 1.10}};
constexpr int kTsmRevenue = Model::kBaseColumnCount, kTsmDividend = Model::kBaseColumnCount + 1;

QStringList tsm_symbols(const QAbstractItemModel& table) {
    QStringList out;
    for (int r = 0; r < table.rowCount(); ++r)
        out << table.index(r, Model::ColSymbol).data().toString();
    return out;
}

/// The symbols as the table lists them when sorted by a column.
QStringList tsm_sorted(Model& model, int column, Qt::SortOrder order) {
    ui::KeySortProxy proxy;
    proxy.setSourceModel(&model);
    proxy.setSortRole(Model::SortRole);
    proxy.sort(column, order);
    return tsm_symbols(proxy);
}

} // namespace

class TstScreenerMoney : public QObject {
    Q_OBJECT
  private slots:
    void whose_currency() {
        const ScreenerRow azn = tsm_london().at(1);
        QCOMPARE(sm::currency_of(azn, QStringLiteral("price")), QStringLiteral("GBp"));
        QCOMPARE(sm::currency_of(azn, QStringLiteral("mcap")), QStringLiteral("GBP"));
        QCOMPARE(sm::currency_of(azn, QStringLiteral("listing_per_share")), QStringLiteral("GBP")); // 2.39 pounds
        QCOMPARE(sm::currency_of(azn, QStringLiteral("money")), QStringLiteral("USD"));
        QCOMPARE(sm::currency_of(azn, QStringLiteral("per_share")), QStringLiteral("USD"));
        QVERIFY(sm::currency_of(azn, QStringLiteral("pct")).isEmpty());
        QVERIFY(!sm::is_money(QStringLiteral("shares")) && sm::is_money(QStringLiteral("money")));
    }

    void one_currency_or_several() {
        const auto revenue = [](const ScreenerRow& r) { return r.fields.value(QStringLiteral("revenue"), kTsmNaN); };
        const auto us = sm::currencies_of(tsm_new_york(), QStringLiteral("money"), revenue);
        QVERIFY(!us.mixed());
        QCOMPARE(us.only(), QStringLiteral("USD"));
        const auto london = sm::currencies_of(tsm_london(), QStringLiteral("money"), revenue);
        QVERIFY(london.mixed() && london.only().isEmpty());
        QCOMPARE(london.codes, (QStringList{QStringLiteral("JPY"), QStringLiteral("USD"), QStringLiteral("EUR")}));
        // A figure whose currency is not said is not taken for one in dollars.
        auto rows = tsm_new_york();
        rows[1].financial_currency.clear();
        QVERIFY(sm::currencies_of(rows, QStringLiteral("money"), revenue).mixed());
        rows[1].fields.clear(); // no figure: its currency does not matter
        QCOMPARE(sm::currencies_of(rows, QStringLiteral("money"), revenue).only(), QStringLiteral("USD"));
    }

    void a_mixed_column_is_ranked_by_value() {
        Model model;
        model.set_result(tsm_london(), tsm_columns());
        QVERIFY(model.is_mixed(Model::ColMarketCap));
        QVERIFY(model.is_mixed(model.column_of(QStringLiteral("revenue"))));
        QCOMPARE(model.column_of(QStringLiteral("market_cap")), int(Model::ColMarketCap));
        QCOMPARE(model.column_of(QStringLiteral("beta")), -1);
        QVERIFY(!model.is_mixed(-1));
        QStringList wanted = model.currencies_to_compare();
        wanted.sort();
        QCOMPARE(wanted, (QStringList{QStringLiteral("EUR"), QStringLiteral("GBP"), QStringLiteral("GBp"),
                                      QStringLiteral("JPY"), QStringLiteral("USD")}));

        model.set_rates(kTsmDollars);
        // 215.8 bn pounds = 280.5 bn dollars, 41.66 tn yen = 270.8, 129.4 bn pounds = 168.2. By the bare
        // number the yen come first.
        const QStringList by_cap{QStringLiteral("AZN.L"), QStringLiteral("TYT.L"), QStringLiteral("BNC.L")};
        QCOMPARE(tsm_sorted(model, Model::ColMarketCap, Qt::DescendingOrder), by_cap);
        // 180.9, 23.1 and 11.7 dollars a share.
        QCOMPARE(tsm_sorted(model, Model::ColPrice, Qt::DescendingOrder), by_cap);
        // 344.5, 62.4 and 54.6 bn dollars; 3.107, 0.65 and 0.275 dollars a share.
        QCOMPARE(tsm_sorted(model, kTsmRevenue, Qt::DescendingOrder),
                 (QStringList{QStringLiteral("TYT.L"), QStringLiteral("AZN.L"), QStringLiteral("BNC.L")}));
        QCOMPARE(tsm_sorted(model, kTsmDividend, Qt::DescendingOrder), by_cap);
    }

    void rates_that_arrive_later_sort_the_table_again() {
        Model model;
        ui::KeySortProxy proxy;
        proxy.setSourceModel(&model);
        proxy.setSortRole(Model::SortRole);
        model.set_result(tsm_london(), tsm_columns());
        QCOMPARE(tsm_symbols(proxy), tsm_symbols(model)); // read first, as a view does
        proxy.sort(Model::ColMarketCap, Qt::DescendingOrder);
        QCOMPARE(tsm_symbols(proxy), tsm_symbols(model)); // no rate yet: Yahoo's order stays
        model.set_rates(kTsmDollars);
        QCOMPARE(tsm_symbols(proxy),
                 (QStringList{QStringLiteral("AZN.L"), QStringLiteral("TYT.L"), QStringLiteral("BNC.L")}));
    }

    void without_a_rate_it_comes_last() {
        Model model;
        model.set_result(tsm_london(), tsm_columns());
        QHash<QString, double> rates = kTsmDollars;
        rates.remove(QStringLiteral("JPY"));
        model.set_rates(rates);
        QCOMPARE(tsm_sorted(model, Model::ColMarketCap, Qt::DescendingOrder).last(), QStringLiteral("TYT.L"));
        QCOMPARE(tsm_sorted(model, Model::ColMarketCap, Qt::AscendingOrder).last(), QStringLiteral("TYT.L"));
    }

    void figures_name_their_currency() {
        Model model;
        const QStringList heads{"SYMBOL",  "NAME", "PRICE",  "CHG%",     "VOLUME",
                                "MKT CAP", "P/E",  "SECTOR", "EXCHANGE", "CCY"};
        model.set_base_headers(heads, QStringList(heads.size()));
        const auto text = [&model](int row, int col, int role = Qt::DisplayRole) {
            return model.index(row, col).data(role).toString();
        };
        const auto header = [&model](int col, int role = Qt::DisplayRole) {
            return model.headerData(col, Qt::Horizontal, role).toString();
        };
        model.set_result(tsm_london(), tsm_columns());
        QVERIFY(text(0, Model::ColMarketCap).contains(QStringLiteral("JPY")));
        QVERIFY(text(1, Model::ColMarketCap).contains(QStringLiteral("GBP")));
        QVERIFY(text(1, kTsmRevenue).contains(QStringLiteral("USD")));
        QCOMPARE(text(1, kTsmDividend).simplified(), QStringLiteral("GBP 2.39")); // was named US dollars
        QCOMPARE(text(2, kTsmDividend).simplified(), QStringLiteral("GBP 0.2117"));
        QVERIFY(text(1, kTsmDividend, Qt::ToolTipRole).endsWith(QStringLiteral(" GBP")));
        QCOMPARE(header(Model::ColMarketCap), QStringLiteral("MKT CAP"));
        QVERIFY(header(kTsmRevenue, Qt::ToolTipRole).contains(QStringLiteral("several currencies")));

        // One currency: once, in the header.
        model.set_result(tsm_new_york(), tsm_columns());
        QVERIFY(!text(0, Model::ColMarketCap).contains(QStringLiteral("USD")));
        QCOMPARE(header(Model::ColMarketCap), QStringLiteral("MKT CAP ($)"));
        QCOMPARE(header(kTsmRevenue), QStringLiteral("REVENUE (TTM) ($)"));
        QCOMPARE(header(Model::ColPrice), QStringLiteral("PRICE")); // the CCY column says it
        QVERIFY(model.currencies_to_compare().isEmpty());

        // The same companies, one without a word about its currency.
        auto rows = tsm_new_york();
        rows[1].financial_currency.clear();
        model.set_result(rows, tsm_columns());
        QVERIFY(text(0, kTsmRevenue).contains(QStringLiteral("USD")));
        QVERIFY(text(1, kTsmRevenue).endsWith(QStringLiteral(" ?")));
        QVERIFY(text(1, kTsmRevenue, Qt::ToolTipRole).contains(QStringLiteral("does not say")));
        QCOMPARE(header(kTsmRevenue), QStringLiteral("REVENUE (TTM)"));
    }
};

QTEST_MAIN(TstScreenerMoney)
#include "tst_screener_money.moc"
