// Unit tests for src/services/portfolio/PortfolioLedgerRules.h: sales of units nobody held, files
// imported again, and what a list of holdings adds to a book. Numbers are worked out by hand.

#include "services/portfolio/PortfolioLedgerRules.h"

#include <QtTest>

using namespace fincept::portfolio;

namespace {

const QString kPid = QStringLiteral("5b1f0f5e-0000-4000-8000-000000000001");
const QString kStamp = QStringLiteral("2026-12-28 10:00:00");

/// Row number `n` was entered at second `n`.
Transaction tlr_row(int n, const char* date, const QString& type, const char* symbol, double quantity, double price) {
    Transaction t;
    t.id = QStringLiteral("00000000-0000-4000-8000-%1").arg(n, 12, 10, QLatin1Char('0'));
    t.transaction_date = QString::fromLatin1(date);
    t.transaction_type = type;
    t.symbol = QString::fromLatin1(symbol);
    t.quantity = quantity;
    t.price = price;
    t.created_at =
        QStringLiteral("2026-01-01 00:%1:%2").arg(n / 60, 2, 10, QLatin1Char('0')).arg(n % 60, 2, 10, QLatin1Char('0'));
    return t;
}

Transaction tlr_listed(const char* symbol, double quantity, double price, const char* date = "", const char* ccy = "") {
    Transaction t;
    t.transaction_type = txn::kBuy;
    t.symbol = QString::fromLatin1(symbol);
    t.quantity = quantity;
    t.price = price;
    t.transaction_date = QString::fromLatin1(date);
    t.currency = QString::fromLatin1(ccy);
    return t;
}

QVector<PortfolioAsset> tlr_held(const char* symbol, double quantity, double average) {
    PortfolioAsset a;
    a.symbol = QString::fromLatin1(symbol);
    a.quantity = quantity;
    a.avg_buy_price = average;
    return {a};
}

} // namespace

class TstPortfolioLedgerRules : public QObject {
    Q_OBJECT

  private slots:
    void sale_dated_before_its_purchase();
    void purchase_changed_after_its_units_were_sold();
    void new_sale_takes_the_units_of_a_later_one();
    void split_covers_a_sale();
    void rows_of_one_second_keep_their_order();

    void file_imported_twice();
    void equal_fills_stay_two();
    void numbers_are_no_identity();
    void row_typed_in_before_the_import();
    void one_split_for_two_accounts();
    void sales_keep_their_lot();
    void day_trade_listed_the_wrong_way_round();

    void new_positions_are_recorded();
    void list_of_unknown_source();
    void list_of_the_same_account();
    void list_of_another_account();
    void lots_of_one_position();
    void prices_in_another_unit();

    void explained_position_follows_the_ledger();
    void sale_of_units_older_than_the_ledger();
    void sale_across_both_parts();
    void purchase_beside_an_older_position_and_back();
    void splits_of_an_older_position();
    void unknown_cost_keeps_the_average();
};

namespace {

/// `held` after its ledger went from `before` to `after` (rows of "ABC" in quoted units).
StoredPosition tlr_after(StoredPosition held, const QVector<Transaction>& before, const QVector<Transaction>& after) {
    const QString abc = QStringLiteral("ABC");
    return position_after(held, replay_ledger(before, {}).positions.value(abc),
                          replay_ledger(after, {}).positions.value(abc),
                          split_product(after, abc) / split_product(before, abc));
}

bool tlr_near(const StoredPosition& p, double quantity, double average) {
    return std::abs(p.quantity - quantity) < 1e-9 && std::abs(p.average - average) < 1e-9;
}

} // namespace

void TstPortfolioLedgerRules::explained_position_follows_the_ledger() {
    const auto buy = tlr_row(1, "2025-01-02", txn::kBuy, "ABC", 10, 100);
    const auto more = tlr_row(2, "2025-02-03", txn::kBuy, "ABC", 10, 130);
    const auto sell = tlr_row(3, "2025-03-03", txn::kSell, "ABC", 10, 150);
    QVERIFY(tlr_near(tlr_after({}, {}, {buy}), 10, 100));
    QVERIFY(tlr_near(tlr_after({10, 100}, {buy}, {buy, more}), 20, 115));
    QVERIFY(tlr_near(tlr_after({20, 115}, {buy, more}, {buy, more, sell}), 10, 130)); // first in, first out
    QCOMPARE(tlr_after({10, 100}, {buy}, {}).quantity, 0.0);
    // Closed by sales the ledger does not cover: it decides from then on.
    const auto all = tlr_row(4, "2025-03-03", txn::kSell, "ABC", 4, 150);
    QCOMPARE(tlr_after({4, 90}, {}, {all}).quantity, 0.0);
    QCOMPARE(tlr_after({0, 0}, {all}, {tlr_row(5, "2025-01-02", txn::kBuy, "ABC", 4, 80), all}).quantity, 0.0);
}

void TstPortfolioLedgerRules::sale_of_units_older_than_the_ledger() {
    const auto first = tlr_row(1, "2025-03-03", txn::kSell, "ABC", 4, 150);
    const auto second = tlr_row(2, "2025-04-03", txn::kSell, "ABC", 1, 150);
    QVERIFY(tlr_near(tlr_after({10, 100}, {}, {first}), 6, 100));
    QVERIFY(tlr_near(tlr_after({6, 100}, {first}, {first, second}), 5, 100));
    QVERIFY(tlr_near(tlr_after({5, 100}, {first, second}, {second}), 9, 100)); // the first one taken back
    auto larger = first;
    larger.quantity = 5;
    QVERIFY(tlr_near(tlr_after({5, 100}, {first, second}, {larger, second}), 4, 100));
    auto dearer = first;
    dearer.price = 160;
    QVERIFY(tlr_near(tlr_after({5, 100}, {first, second}, {dearer, second}), 5, 100));
}

void TstPortfolioLedgerRules::sale_across_both_parts() {
    // 10 older units at 100 beside 5 bought at 200.
    const auto buy = tlr_row(1, "2025-01-02", txn::kBuy, "ABC", 5, 200);
    const auto sell = tlr_row(2, "2025-03-03", txn::kSell, "ABC", 8, 250);
    const StoredPosition both{15, 2000.0 / 15};
    // The ledger books the gain of its 5 against their 200, so the 7 that are left cost 100.
    const auto left = tlr_after(both, {buy}, {buy, sell});
    QVERIFY(tlr_near(left, 7, 100));
    const auto back = tlr_after(left, {buy, sell}, {buy});
    QVERIFY(tlr_near(back, 15, 2000.0 / 15));
}

void TstPortfolioLedgerRules::purchase_beside_an_older_position_and_back() {
    const auto buy = tlr_row(1, "2025-01-02", txn::kBuy, "ABC", 5, 200);
    const auto both = tlr_after({10, 100}, {}, {buy});
    QVERIFY(tlr_near(both, 15, 2000.0 / 15));
    QVERIFY(tlr_near(tlr_after(both, {buy}, {}), 10, 100)); // a purchase taken back leaves no trace
    // Bought before the date of a sale that had taken older units: the ledger covers it now.
    const auto sell = tlr_row(2, "2025-03-03", txn::kSell, "ABC", 8, 250);
    const auto covered = tlr_after({2, 100}, {sell}, {buy, sell});
    QVERIFY(tlr_near(covered, 7, 100));
}

void TstPortfolioLedgerRules::splits_of_an_older_position() {
    const auto split = tlr_row(1, "2025-02-03", txn::kSplit, "ABC", 2, 0);
    QVERIFY(tlr_near(tlr_after({10, 100}, {}, {split}), 20, 50));
    QVERIFY(tlr_near(tlr_after({20, 50}, {split}, {}), 10, 100));
    // 10 older units, 5 bought, 8 sold after the split that is recorded only now: 15 x 2 - 8.
    const auto buy = tlr_row(2, "2025-01-02", txn::kBuy, "ABC", 5, 100);
    const auto sell = tlr_row(3, "2025-03-03", txn::kSell, "ABC", 8, 60);
    QVERIFY(tlr_near(tlr_after({7, 100}, {buy, sell}, {buy, split, sell}), 22, 50));
    // Sold before the split: 3 of the older units are gone, 7 x 2 are left.
    const auto early = tlr_row(4, "2025-01-20", txn::kSell, "ABC", 3, 110);
    QVERIFY(tlr_near(tlr_after({7, 100}, {early}, {early, split}), 14, 50));
    QVERIFY(tlr_near(tlr_after({14, 50}, {early, split}, {split}), 20, 50));
}

void TstPortfolioLedgerRules::unknown_cost_keeps_the_average() {
    LedgerPosition before, after;
    after.quantity = 5;
    after.cost_local = kAbsent; // paid for in another currency, no rate
    QVERIFY(tlr_near(position_after({10, 100}, before, after, 1.0), 15, 100));
    QVERIFY(tlr_near(position_after({}, before, after, 1.0), 5, 0)); // the caller has to know better
}

void TstPortfolioLedgerRules::sale_dated_before_its_purchase() {
    const QVector<Transaction> before = {tlr_row(1, "2025-06-02", txn::kBuy, "AAA", 10, 100)};
    const auto early = newly_uncovered_sales(
        before, before + QVector<Transaction>{tlr_row(2, "2025-05-01", txn::kSell, "AAA", 5, 90)});
    QCOMPARE(early.size(), 1);
    QCOMPARE(early[0].quantity, 5.0);
    QCOMPARE(early[0].held, 0.0);
    QCOMPARE(early[0].date, QDate(2025, 5, 1));
    // The same day, entered later: covered. More than was held: not.
    QVERIFY(newly_uncovered_sales(before,
                                  before + QVector<Transaction>{tlr_row(2, "2025-06-02", txn::kSell, "AAA", 10, 90)})
                .isEmpty());
    const auto more = newly_uncovered_sales(
        before, before + QVector<Transaction>{tlr_row(2, "2025-06-03", txn::kSell, "AAA", 11, 90)});
    QCOMPARE(more.size(), 1);
    QCOMPARE(more[0].held, 10.0);
}

void TstPortfolioLedgerRules::purchase_changed_after_its_units_were_sold() {
    const QVector<Transaction> before = {tlr_row(2, "2025-03-03", txn::kSell, "AAA", 8, 110),
                                         tlr_row(1, "2025-01-02", txn::kBuy, "AAA", 10, 100)};
    QVector<Transaction> after = before;
    after[1].quantity = 6;
    QCOMPARE(newly_uncovered_sales(before, after).size(), 1);
    QCOMPARE(newly_uncovered_sales(before, after)[0].held, 6.0);
    after[1].quantity = 8;
    QVERIFY(newly_uncovered_sales(before, after).isEmpty());
    after[1].transaction_date = QStringLiteral("2025-04-01");
    QCOMPARE(newly_uncovered_sales(before, after)[0].held, 0.0);
    QCOMPARE(newly_uncovered_sales(before, {before[0]}).size(), 1); // deleted
    QVERIFY(newly_uncovered_sales(before, {before[1]}).isEmpty());  // the sale deleted
    QVERIFY(newly_uncovered_sales(before, after, QStringLiteral("BBB")).isEmpty());

    // A sale that was short already is not this change's fault, unless it gets shorter.
    QVector<Transaction> shortfall = before;
    shortfall[0].quantity = 12;
    QVERIFY(newly_uncovered_sales(shortfall,
                                  shortfall + QVector<Transaction>{tlr_row(3, "2025-05-01", txn::kBuy, "AAA", 5, 1)})
                .isEmpty());
    after = shortfall;
    after[1].quantity = 9;
    QCOMPARE(newly_uncovered_sales(shortfall, after).size(), 1);
}

void TstPortfolioLedgerRules::new_sale_takes_the_units_of_a_later_one() {
    const QVector<Transaction> before = {tlr_row(3, "2025-04-01", txn::kBuy, "AAA", 10, 100),
                                         tlr_row(2, "2025-03-03", txn::kSell, "AAA", 10, 110),
                                         tlr_row(1, "2025-01-02", txn::kBuy, "AAA", 10, 100)};
    const auto sales = newly_uncovered_sales(
        before, before + QVector<Transaction>{tlr_row(4, "2025-02-03", txn::kSell, "AAA", 5, 90)});
    QCOMPARE(sales.size(), 1);
    QCOMPARE(sales[0].date, QDate(2025, 3, 3)); // the February sale is covered, the March one no longer
    QCOMPARE(sales[0].held, 5.0);
}

void TstPortfolioLedgerRules::split_covers_a_sale() {
    const QVector<Transaction> before = {tlr_row(3, "2025-03-03", txn::kSell, "AAA", 20, 55),
                                         tlr_row(2, "2025-02-03", txn::kSplit, "AAA", 2, 0),
                                         tlr_row(1, "2025-01-02", txn::kBuy, "AAA", 10, 100)};
    QVERIFY(newly_uncovered_sales({}, before).isEmpty());
    const auto without = newly_uncovered_sales(before, {before[0], before[2]});
    QCOMPARE(without.size(), 1);
    QCOMPARE(without[0].held, 10.0);
}

void TstPortfolioLedgerRules::rows_of_one_second_keep_their_order() {
    // Purchase and sale of one day, stored within one second and listed newest first.
    QVector<Transaction> before = {tlr_row(2, "2025-03-03", txn::kSell, "AAA", 10, 110),
                                   tlr_row(1, "2025-03-03", txn::kBuy, "AAA", 10, 100)};
    before[0].created_at = before[1].created_at;
    QVERIFY(newly_uncovered_sales({}, before).isEmpty());
    QVERIFY(
        newly_uncovered_sales(before, before + QVector<Transaction>{tlr_row(9, "2025-01-02", txn::kBuy, "BBB", 1, 1)})
            .isEmpty());
}

void TstPortfolioLedgerRules::file_imported_twice() {
    const QVector<Transaction> file = {tlr_row(1, "2025-01-02", txn::kBuy, "AAA", 10, 100),
                                       tlr_row(2, "2025-01-03", txn::kDeposit, "", 500, 1),
                                       tlr_row(3, "2025-02-03", txn::kSell, "AAA", 4, 110)};
    const ImportPlan first = plan_import(file, {}, kPid, QStringLiteral("USD"));
    QCOMPARE(first.add.size(), 3);
    QCOMPARE(first.already_there, 0);
    QVERIFY(first.add[0].id != file[0].id); // the file's ids may belong to another portfolio here
    QCOMPARE(first.add[0].id, imported_row_id(kPid, file[0].id));
    QCOMPARE(first.add[0].portfolio_id, kPid);

    const ImportPlan again = plan_import(file, first.add, kPid, QStringLiteral("USD"));
    QVERIFY(again.add.isEmpty());
    QCOMPARE(again.already_there, 3);
    QCOMPARE(again.edited, 0);

    // The price was corrected and the deposit moved since: still the same rows, and they stay.
    QVector<Transaction> ledger = first.add;
    ledger[0].price = 101;
    ledger[1].transaction_date = QStringLiteral("2025-01-06");
    const ImportPlan after_edit = plan_import(file, ledger, kPid, QStringLiteral("USD"));
    QVERIFY(after_edit.add.isEmpty());
    QCOMPARE(after_edit.already_there, 3);
    QCOMPARE(after_edit.edited, 2);

    // Into the portfolio it came from, and a later export with one more trade.
    QVERIFY(plan_import(file, file, kPid, QStringLiteral("USD")).add.isEmpty());
    const ImportPlan later = plan_import(file + QVector<Transaction>{tlr_row(4, "2025-03-03", txn::kBuy, "BBB", 1, 5)},
                                         first.add, kPid, QStringLiteral("USD"));
    QCOMPARE(later.add.size(), 1);
    QCOMPARE(later.add[0].symbol, QStringLiteral("BBB"));
}

void TstPortfolioLedgerRules::equal_fills_stay_two() {
    // An older export without ids: two equal fills, then a third row.
    QVector<Transaction> file = {tlr_row(1, "2025-01-02", txn::kBuy, "AAA", 10, 100),
                                 tlr_row(2, "2025-01-02", txn::kBuy, "AAA", 10, 100),
                                 tlr_row(3, "2025-01-02", txn::kBuy, "AAA", 10, 100.5)};
    for (auto& r : file)
        r.id.clear();
    const ImportPlan first = plan_import(file, {}, kPid, QStringLiteral("USD"));
    QCOMPARE(first.add.size(), 3);
    QCOMPARE(QSet<QString>({first.add[0].id, first.add[1].id, first.add[2].id}).size(), 3);
    QVERIFY(plan_import(file, first.add, kPid, QStringLiteral("USD")).add.isEmpty());
    const ImportPlan rest = plan_import(file, {first.add[1]}, kPid, QStringLiteral("USD"));
    QCOMPARE(rest.already_there, 1);
    QCOMPARE(rest.add.size(), 2);
    // With other fees the same trade is found, after the exact copy.
    file[0].fees = 1;
    const ImportPlan fees = plan_import(file, first.add, kPid, QStringLiteral("USD"));
    QCOMPARE(fees.already_there, 3);
    QCOMPARE(fees.edited, 1);
}

void TstPortfolioLedgerRules::numbers_are_no_identity() {
    // Line numbers, and an order id shared by two fills: rows are told apart by what they say.
    QVector<Transaction> january = {tlr_row(1, "2025-01-02", txn::kBuy, "AAA", 10, 100)};
    QVector<Transaction> february = {tlr_row(1, "2025-02-03", txn::kBuy, "AAA", 10, 100)};
    january[0].id = february[0].id = QStringLiteral("1");
    const ImportPlan first = plan_import(january, {}, kPid, QStringLiteral("USD"));
    QCOMPARE(plan_import(february, first.add, kPid, QStringLiteral("USD")).add.size(), 1);
    QVERIFY(plan_import(january, first.add, kPid, QStringLiteral("USD")).add.isEmpty());

    QVector<Transaction> fills = {tlr_row(7, "2025-01-02", txn::kBuy, "AAA", 10, 100),
                                  tlr_row(7, "2025-01-02", txn::kBuy, "AAA", 5, 101)};
    const ImportPlan both = plan_import(fills, {}, kPid, QStringLiteral("USD"));
    QCOMPARE(both.add.size(), 2);
    QVERIFY(both.add[0].id != both.add[1].id);
    QVERIFY(plan_import(fills, both.add, kPid, QStringLiteral("USD")).add.isEmpty());
}

void TstPortfolioLedgerRules::row_typed_in_before_the_import() {
    Transaction typed = tlr_row(50, "2025-01-02T14:30:00Z", txn::kBuy, "AAA", 10, 100);
    typed.currency = QStringLiteral("USD");
    Transaction cash = tlr_row(51, "2025-01-02", txn::kDeposit, "", 500, 1);
    cash.currency = QStringLiteral("EUR");
    QVector<Transaction> file = {tlr_row(1, "2025-01-02", txn::kBuy, "aaa", 10, 100),
                                 tlr_row(2, "2025-01-02", txn::kDeposit, "", 500, 1)};
    // 500 without a currency is the portfolio's: euros here, dollars there.
    QCOMPARE(plan_import(file, {typed, cash}, kPid, QStringLiteral("EUR")).already_there, 2);
    QCOMPARE(plan_import(file, {typed, cash}, kPid, QStringLiteral("USD")).already_there, 1);
}

void TstPortfolioLedgerRules::one_split_for_two_accounts() {
    // Recorded here on the ex-date, a Monday, and in the other account on the Friday before: applying
    // both would turn 10 shares into 1,000.
    const QVector<Transaction> ledger = {tlr_row(51, "2024-06-10", txn::kSplit, "NVDA", 10, 0),
                                         tlr_row(50, "2024-01-02", txn::kBuy, "NVDA", 1, 480)};
    const QVector<Transaction> file = {tlr_row(1, "2024-02-01", txn::kBuy, "NVDA", 2, 630),
                                       tlr_row(2, "2024-06-07", txn::kSplit, "NVDA", 10, 0)};
    const ImportPlan plan = plan_import(file, ledger, kPid, QStringLiteral("USD"));
    QCOMPARE(plan.add.size(), 1);
    QCOMPARE(plan.add[0].transaction_type, txn::kBuy);
    QCOMPARE(replay_ledger(plan.add + ledger, {}).positions[QStringLiteral("NVDA")].quantity, 30.0);
    // Another factor, or another year, is another event.
    QCOMPARE(plan_import({tlr_row(2, "2024-06-07", txn::kSplit, "NVDA", 4, 0)}, ledger, kPid, QStringLiteral("USD"))
                 .add.size(),
             1);
    QCOMPARE(plan_import({tlr_row(2, "2021-07-20", txn::kSplit, "NVDA", 10, 0)}, ledger, kPid, QStringLiteral("USD"))
                 .add.size(),
             1);
}

void TstPortfolioLedgerRules::sales_keep_their_lot() {
    QVector<Transaction> file = {tlr_row(1, "2025-01-02", txn::kBuy, "AAA", 10, 100),
                                 tlr_row(2, "2025-01-03", txn::kBuy, "AAA", 10, 120),
                                 tlr_row(3, "2025-02-03", txn::kSell, "AAA", 4, 110)};
    file[2].lot_id = file[1].id;
    const ImportPlan first = plan_import(file, {}, kPid, QStringLiteral("USD"));
    QCOMPARE(first.add[2].lot_id, first.add[1].id);
    QCOMPARE(first.lost_lots, 0);
    // Only the sale is new: it names the purchase as the ledger knows it.
    const ImportPlan sale = plan_import(file, {first.add[0], first.add[1]}, kPid, QStringLiteral("USD"));
    QCOMPARE(sale.add.size(), 1);
    QCOMPARE(sale.add[0].lot_id, first.add[1].id);
    // The purchase is in the ledger, but not in the file.
    QCOMPARE(plan_import({file[2]}, {first.add[0], first.add[1]}, kPid, QStringLiteral("USD")).add[0].lot_id,
             first.add[1].id);
    const ImportPlan lost = plan_import({file[2]}, {}, kPid, QStringLiteral("USD"));
    QCOMPARE(lost.lost_lots, 1);
    QVERIFY(lost.add[0].lot_id.isEmpty());
}

void TstPortfolioLedgerRules::day_trade_listed_the_wrong_way_round() {
    QVector<Transaction> add = {
        tlr_row(1, "2025-01-03", txn::kSell, "AAA", 10, 101), tlr_row(2, "2025-01-03", txn::kBuy, "BBB", 1, 5),
        tlr_row(3, "2025-01-03", txn::kBuy, "AAA", 10, 100), tlr_row(4, "2025-01-02", txn::kBuy, "CCC", 1, 5)};
    QVERIFY(order_for_ledger(add, {}, kStamp).isEmpty());
    QStringList order;
    for (const auto& t : add)
        order.append(t.transaction_type + QLatin1Char(' ') + t.symbol);
    QCOMPARE(order, QStringList({QStringLiteral("BUY CCC"), QStringLiteral("BUY AAA"), QStringLiteral("BUY BBB"),
                                 QStringLiteral("SELL AAA")}));
    QCOMPARE(add[0].created_at, QStringLiteral("2026-12-28 10:00:00.000001"));
    QVERIFY(add[0].created_at < add[1].created_at && add[2].created_at < add[3].created_at);

    // Sold in the morning, bought back later: 10 were held, so the file's order stands.
    const QVector<Transaction> held = {tlr_row(1, "2025-01-02", txn::kBuy, "AAA", 10, 90)};
    QVector<Transaction> back = {tlr_row(2, "2025-01-03", txn::kSell, "AAA", 10, 101),
                                 tlr_row(3, "2025-01-03", txn::kBuy, "AAA", 10, 100)};
    QVERIFY(order_for_ledger(back, held, kStamp).isEmpty());
    QCOMPARE(back[0].transaction_type, txn::kSell);
    // Nothing covers it.
    QVector<Transaction> wrong = {tlr_row(2, "2025-01-03", txn::kSell, "AAA", 11, 101)};
    QCOMPARE(order_for_ledger(wrong, held, kStamp).size(), 1);
}

void TstPortfolioLedgerRules::new_positions_are_recorded() {
    for (const auto source : {HoldingsSource::Unknown, HoldingsSource::SameAccount, HoldingsSource::OtherAccount}) {
        const HoldingsPlan plan = plan_holdings({tlr_listed("AAA", 10, 150), tlr_listed("BBB", 5, 20)}, {}, {}, source);
        QCOMPARE(plan.buys.size(), 2);
        QVERIFY(!plan.buys[0].derived);
        QVERIFY(plan.findings.isEmpty());
    }
    // Imported before and sold here since: the old list does not bring it back.
    const QVector<Transaction> ledger = {tlr_row(1, "2025-01-02", txn::kBuy, "AAA", 10, 150),
                                         tlr_row(2, "2025-02-03", txn::kSell, "AAA", 10, 170)};
    const HoldingsPlan old = plan_holdings({tlr_listed("AAA", 10, 150)}, {}, ledger, HoldingsSource::SameAccount);
    QVERIFY(old.buys.isEmpty());
    QCOMPARE(old.unchanged, 1);
}

void TstPortfolioLedgerRules::list_of_unknown_source() {
    const auto held = tlr_held("AAA", 10, 150);
    const QVector<Transaction> ledger = {tlr_row(1, "2025-01-02", txn::kBuy, "AAA", 10, 150)};
    QCOMPARE(plan_holdings({tlr_listed("AAA", 10, 150)}, held, ledger, HoldingsSource::Unknown).unchanged,
             1); // the same list
    QCOMPARE(plan_holdings({tlr_listed("AAA", 10, 150.3)}, held, ledger, HoldingsSource::Unknown).unchanged,
             1); // fees, rounding
    for (const auto& line : {tlr_listed("AAA", 15, 160), tlr_listed("AAA", 10, 170), tlr_listed("AAA", 4, 150)}) {
        const HoldingsPlan plan = plan_holdings({line, tlr_listed("NEW", 1, 1)}, held, ledger, HoldingsSource::Unknown);
        QCOMPARE(plan.findings.size(), 1);
        QCOMPARE(plan.findings[0].kind, HoldingFinding::Kind::AlreadyHeld);
        QCOMPARE(plan.findings[0].held, 10.0);
        QCOMPARE(plan.findings[0].stated, line.quantity);
        QCOMPARE(plan.buys.size(), 1); // the other line
    }
}

void TstPortfolioLedgerRules::list_of_the_same_account() {
    using Kind = HoldingFinding::Kind;
    auto plan = [](const Transaction& line, double held, double average) {
        return plan_holdings({line}, tlr_held("AAA", held, average), {}, HoldingsSource::SameAccount);
    };
    // 15 x 160 = 2,400 against 10 x 150 = 1,500: 5 more for 900, 180 each.
    const HoldingsPlan more = plan(tlr_listed("AAA", 15, 160, "2024-05-02"), 10, 150);
    QCOMPARE(more.buys.size(), 1);
    QVERIFY(more.buys[0].derived);
    QCOMPARE(more.buys[0].row.quantity, 5.0);
    QCOMPARE(more.buys[0].row.price, 180.0);
    QVERIFY(more.buys[0].row.transaction_date.isEmpty());

    QCOMPARE(plan(tlr_listed("AAA", 10, 170), 10, 150).unchanged, 1);
    QCOMPARE(plan(tlr_listed("AAA", 4, 150), 10, 150).findings.value(0).kind, Kind::Fewer);
    QCOMPARE(plan(tlr_listed("AAA", 9.9, 150), 10, 150).findings.value(0).kind, Kind::Fewer);
    // 10-for-1, a 1:20 bonus issue, 1-for-10: the cost has not changed.
    QCOMPARE(plan(tlr_listed("AAA", 100, 100), 10, 1000).findings.value(0).kind, Kind::Split);
    QCOMPARE(plan(tlr_listed("AAA", 105, 95.24), 100, 100).findings.value(0).kind, Kind::Split);
    QCOMPARE(plan(tlr_listed("AAA", 10, 10), 100, 1).findings.value(0).kind, Kind::Split);
    // 10 x 1,000, split 10-for-1, then 20 bought at 110: 110 more units for 2,200, 20 each. No such price.
    QCOMPARE(plan(tlr_listed("AAA", 120, 12200.0 / 120), 10, 1000).findings.value(0).kind, Kind::Unclear);
    QCOMPARE(plan(tlr_listed("AAA", 11, 80), 10, 100).findings.value(0).kind, Kind::Unclear); // more units, lower cost
    // One unit more on a thousand: the fees in the stored average hide its price.
    QCOMPARE(plan(tlr_listed("AAA", 1001, 100), 1000, 100.1).findings.value(0).kind, Kind::Unclear);
}

void TstPortfolioLedgerRules::list_of_another_account() {
    const auto held = tlr_held("AAA", 10, 150);
    const QVector<Transaction> ledger = {tlr_row(1, "2025-01-02", txn::kBuy, "AAA", 10, 150)};
    const HoldingsPlan plan = plan_holdings({tlr_listed("AAA", 15, 160)}, held, ledger, HoldingsSource::OtherAccount);
    QCOMPARE(plan.buys.size(), 1);
    QCOMPARE(plan.buys[0].row.quantity, 15.0);
    // The same list once more.
    QCOMPARE(plan_holdings({tlr_listed("AAA", 15, 160)}, tlr_held("AAA", 25, 156),
                           ledger + QVector<Transaction>{tlr_row(2, "2025-02-03", txn::kBuy, "AAA", 15, 160)},
                           HoldingsSource::OtherAccount)
                 .unchanged,
             1);
}

void TstPortfolioLedgerRules::lots_of_one_position() {
    const Transaction first = tlr_listed("AAA", 10, 100, "2025-01-02"),
                      second = tlr_listed("AAA", 5, 120, "2025-02-03");
    QCOMPARE(plan_holdings({first, second}, {}, {}, HoldingsSource::Unknown).buys.size(), 2);
    const QVector<Transaction> ledger = {tlr_row(1, "2025-01-02", txn::kBuy, "AAA", 10, 100)};
    const HoldingsPlan next = plan_holdings({first, second}, tlr_held("AAA", 10, 100), ledger, HoldingsSource::Unknown);
    QCOMPARE(next.buys.size(), 1);
    QCOMPARE(next.buys[0].row.quantity, 5.0);
    QVERIFY(!next.buys[0].derived);
    // A lot of another day is another lot.
    QCOMPARE(plan_holdings({tlr_listed("AAA", 10, 100, "2025-01-09")}, tlr_held("AAA", 10, 100), ledger,
                           HoldingsSource::OtherAccount)
                 .buys.size(),
             1);
}

void TstPortfolioLedgerRules::prices_in_another_unit() {
    const auto pence = tlr_held("VOD.L", 100, 500);
    QCOMPARE(plan_holdings({tlr_listed("VOD.L", 100, 5, "", "GBP")}, pence, {}, HoldingsSource::Unknown).unchanged, 1);
    // 150 x 5.20 pounds = 780 against 500: 50 more for 280, 5.60 pounds or 560 pence each.
    const HoldingsPlan more =
        plan_holdings({tlr_listed("VOD.L", 150, 5.2, "", "GBP")}, pence, {}, HoldingsSource::SameAccount);
    QCOMPARE(more.buys.size(), 1);
    QCOMPARE(more.buys[0].row.price, 560.0);
    QVERIFY(more.buys[0].row.currency.isEmpty());
    // An average in dollars says nothing about pence.
    QCOMPARE(
        plan_holdings({tlr_listed("VOD.L", 100, 6.5, "", "USD")}, pence, {}, HoldingsSource::Unknown).findings.size(),
        1);
    QCOMPARE(plan_holdings({tlr_listed("VOD.L", 150, 6.5, "", "USD")}, pence, {}, HoldingsSource::SameAccount)
                 .findings.value(0)
                 .kind,
             HoldingFinding::Kind::Unclear);
}

QTEST_GUILESS_MAIN(TstPortfolioLedgerRules)
#include "tst_portfolio_ledger_rules.moc"
