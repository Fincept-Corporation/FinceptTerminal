// Unit tests for src/services/portfolio/PortfolioHistory.h (which stored NAV rows still
// describe the book, when to replay it, what a replay may change) and for the writes of
// PortfolioRepository that belong together, on a temp-file database: all of them are
// stored, or none.

#include "services/portfolio/PortfolioHistory.h"
#include "storage/repositories/PortfolioRepository.h"
#include "storage/sqlite/Database.h"

#include <QTemporaryDir>
#include <QtTest>

namespace fincept {
void register_migration_v006();
void register_migration_v019();
void register_migration_v022();
void register_migration_v055();
} // namespace fincept

using namespace fincept;
using namespace fincept::portfolio;

namespace {

PortfolioSnapshot tph_row(const char* date, double value, const char* written = "2026-01-01 00:00:00",
                          double cost = 0) {
    PortfolioSnapshot s;
    s.snapshot_date = QString::fromLatin1(date);
    s.total_value = value;
    s.total_cost_basis = cost;
    s.created_at = QString::fromLatin1(written);
    return s;
}

QDate tph_date(const char* date) {
    return QDate::fromString(QString::fromLatin1(date), Qt::ISODate);
}

Transaction tph_txn(const char* date, const QString& type, const char* symbol, double quantity, double price) {
    static int next_id = 0;
    Transaction t;
    t.id = QStringLiteral("t%1").arg(++next_id);
    t.transaction_date = QString::fromLatin1(date);
    t.transaction_type = type;
    t.symbol = QString::fromLatin1(symbol);
    t.quantity = quantity;
    t.price = price;
    return t;
}

PortfolioAsset tph_asset(const char* symbol, double quantity) {
    PortfolioAsset a;
    a.symbol = QString::fromLatin1(symbol);
    a.quantity = quantity;
    return a;
}

QStringList tph_days(const QVector<PortfolioSnapshot>& rows) {
    QStringList out;
    for (const auto& r : rows)
        out.append(r.snapshot_date);
    return out;
}

const QString kPid = QStringLiteral("p1");

} // namespace

class TstPortfolioHistory : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase();
    void cleanupTestCase();

    void state_survives_storage();
    void rows_written_before_an_edit_are_out_of_date();
    void switching_the_basis_back_revives_its_rows();
    void which_rows_move_the_value();
    void transferred_positions_enter_at_market();
    void ledger_must_explain_every_holding();
    void when_a_replay_is_due();
    void what_a_replay_covers();

    void plan_rewrites_only_what_changed();
    void plan_deletes_only_days_with_nothing_held();
    void plan_keeps_what_cannot_be_rebuilt();
    void plan_leaves_the_running_session_alone();
    void replay_answer_is_read_as_it_is();
    void when_a_valuation_is_stored();

    void repository_stores_all_or_nothing();
    void ledger_row_and_position_belong_together();

  private:
    QTemporaryDir dir_;
};

void TstPortfolioHistory::initTestCase() {
    QVERIFY(dir_.isValid());
    register_migration_v006();
    register_migration_v019();
    register_migration_v022();
    register_migration_v055();
    const auto opened = Database::instance().open(dir_.filePath(QStringLiteral("fincept.db")));
    QVERIFY2(opened.is_ok(), opened.is_ok() ? "" : opened.error().c_str());
    QVERIFY(Database::instance().execute("INSERT INTO portfolios (id, name) VALUES (?, 'Test')", {kPid}).is_ok());
}

void TstPortfolioHistory::cleanupTestCase() {
    Database::instance().close();
}

void TstPortfolioHistory::state_survives_storage() {
    HistoryState st;
    note_basis(st, {QStringLiteral("EUR"), false}, QStringLiteral("2026-01-01 08:00:00"));
    note_basis(st, {QStringLiteral("EUR"), true}, QStringLiteral("2026-02-01 08:00:00"));
    note_ledger_edit(st, tph_date("2025-06-02"), QStringLiteral("2026-02-02 09:30:00"));
    st.replayed_at = QStringLiteral("2026-02-02 10:00:00");
    st.through = tph_date("2026-01-30");
    st.unvalued = {3, {QStringLiteral("GONE")}, {QStringLiteral("USD")}};
    st.splits = {{QStringLiteral("SPL"), tph_date("2025-06-10"), 10.0, QStringLiteral("missing"), 0.0}};
    st.market_splits = {{QStringLiteral("SPL"), tph_date("2025-06-10"), 10.0, {}, 0.0},
                        {QStringLiteral("OLD"), tph_date("2024-01-02"), 3.0, {}, 0.0}};
    st.settled = {QStringLiteral("OLD|2024-01-02")};
    st.off_market = {{QStringLiteral("t1"), QStringLiteral("AAA"), tph_date("2026-01-29"), 1020.5, 501.0}};
    st.in_kind = {QStringLiteral("t1")};
    const HistoryState back = history_from_json(history_to_json(st));
    QCOMPARE(history_to_json(back), history_to_json(st));
    QCOMPARE(back.unvalued.unpriced, st.unvalued.unpriced);
    QCOMPARE(back.splits.size(), 1);
    QCOMPARE(back.splits[0].key(), QStringLiteral("SPL|2025-06-10"));
    QCOMPARE(back.splits[0].factor, 10.0);
    QCOMPARE(back.settled, st.settled);
    QCOMPARE(back.market_splits.size(), 2);
    QCOMPARE(back.market_splits[1].factor, 3.0);
    // A replay replaces them, but for an instrument it got no prices for.
    HistoryReplay replay;
    replay.market_splits = {{QStringLiteral("NEW"), tph_date("2026-01-05"), 2.0, {}, 0.0}};
    replay.unvalued.unpriced = QStringList{QStringLiteral("OLD")};
    const auto after = market_splits_after(back.market_splits, replay);
    QCOMPARE(after.size(), 2);
    QCOMPARE(after[0].symbol, QStringLiteral("NEW"));
    QCOMPARE(after[1].symbol, QStringLiteral("OLD"));
    QCOMPARE(back.off_market.size(), 1);
    QCOMPARE(back.off_market[0].value, 1020.5);
    QCOMPARE(back.in_kind, st.in_kind);
    QCOMPARE(back.edits.size(), 1);
    QCOMPARE(back.edits[0].from, tph_date("2025-06-02"));
    QCOMPARE(back.past.size(), 1);
    QCOMPARE(back.past[0].until, QStringLiteral("2026-02-01 08:00:00"));
    QVERIFY(back.basis == st.basis);
    QCOMPARE(back.through, st.through);
    // Unreadable text is the empty state, which asks for a replay.
    QVERIFY(history_due(history_from_json(QStringLiteral("not json")), tph_date("2026-01-30")));
}

void TstPortfolioHistory::rows_written_before_an_edit_are_out_of_date() {
    HistoryState st;
    // 10:00: a purchase of 1 May is corrected. 12:00: another one of 1 June.
    note_ledger_edit(st, tph_date("2025-05-01"), QStringLiteral("2025-07-01 10:00:00"));
    note_ledger_edit(st, tph_date("2025-06-01"), QStringLiteral("2025-07-01 12:00:00"));
    QCOMPARE(st.edits.size(), 2);
    QVERIFY(snapshot_is_current(tph_row("2025-04-30", 1, "2025-07-01 09:00:00"), st)); // before both dates
    QVERIFY(!snapshot_is_current(tph_row("2025-05-02", 1, "2025-07-01 09:00:00"), st));
    QVERIFY(snapshot_is_current(tph_row("2025-05-02", 1, "2025-07-01 11:00:00"), st)); // the second edit starts later
    QVERIFY(!snapshot_is_current(tph_row("2025-06-02", 1, "2025-07-01 11:00:00"), st));
    QVERIFY(snapshot_is_current(tph_row("2025-06-02", 1, "2025-07-01 12:00:00"), st));
    QVERIFY(!snapshot_is_current(tph_row("2025-06-02", 1, ""), st)); // written at an unknown time
    // A later edit that starts earlier covers both.
    note_ledger_edit(st, tph_date("2025-01-01"), QStringLiteral("2025-07-01 13:00:00"));
    QCOMPARE(st.edits.size(), 1);
    QCOMPARE(tph_days(current_snapshots({tph_row("2024-12-31", 1, "2025-07-01 09:00:00"),
                                         tph_row("2025-05-02", 1, "2025-07-01 11:00:00"),
                                         tph_row("2025-06-02", 1, "2025-07-01 14:00:00")},
                                        st)),
             QStringList({QStringLiteral("2024-12-31"), QStringLiteral("2025-06-02")}));
}

void TstPortfolioHistory::switching_the_basis_back_revives_its_rows() {
    const NavBasis plain{QStringLiteral("USD"), false}, with_cash{QStringLiteral("USD"), true};
    HistoryState st;
    QVERIFY(note_basis(st, plain, QStringLiteral("2026-01-01 00:00:00")));
    QVERIFY(st.past.isEmpty()); // first sight: the stored rows are taken as they are
    QVERIFY(!note_basis(st, plain, QStringLiteral("2026-01-02 00:00:00")));
    const auto before = tph_row("2025-12-01", 1, "2025-12-01 20:00:00");
    const auto during = tph_row("2025-12-02", 1, "2026-01-15 00:00:00");
    QVERIFY(note_basis(st, with_cash, QStringLiteral("2026-01-10 00:00:00")));
    QVERIFY(!snapshot_is_current(before, st));
    QVERIFY(snapshot_is_current(during, st));
    QVERIFY(note_basis(st, plain, QStringLiteral("2026-01-20 00:00:00")));
    QVERIFY(snapshot_is_current(before, st));
    QVERIFY(!snapshot_is_current(during, st));
}

void TstPortfolioHistory::which_rows_move_the_value() {
    for (const QString& t : {txn::kBuy, txn::kSell, txn::kSplit})
        QVERIFY(row_moves_nav(t, false));
    for (const QString& t : {txn::kDividend, txn::kDeposit, txn::kFee}) {
        QVERIFY(!row_moves_nav(t, false));
        QVERIFY(row_moves_nav(t, true));
    }

    const Transaction buy = tph_txn("2026-03-02", txn::kBuy, "AAA", 10, 50);
    QCOMPARE(ledger_effect(nullptr, &buy, false), LedgerEffect::Values);
    QCOMPARE(ledger_effect(&buy, nullptr, false), LedgerEffect::Values);
    Transaction edited = buy;
    edited.notes = QStringLiteral("x");
    QCOMPARE(ledger_effect(&buy, &edited, true), LedgerEffect::None);
    edited.price = 51; // the shares are worth the same, their cost is not; with tracked cash, cash differs too
    QCOMPARE(ledger_effect(&buy, &edited, false), LedgerEffect::Costs);
    QCOMPARE(ledger_effect(&buy, &edited, true), LedgerEffect::Values);
    edited.quantity = 11;
    QCOMPARE(ledger_effect(&buy, &edited, false), LedgerEffect::Values);
    const Transaction dividend = tph_txn("2026-03-02", txn::kDividend, "AAA", 10, 1);
    QCOMPARE(ledger_effect(nullptr, &dividend, false), LedgerEffect::None);
}

void TstPortfolioHistory::transferred_positions_enter_at_market() {
    // 10 AAA imported on 2 March at the average cost of 50, when they traded at 102; 5 BBB bought at 20.
    const QVector<Transaction> ledger = {tph_txn("2026-03-02", txn::kBuy, "AAA", 10, 50),
                                         tph_txn("2026-03-02", txn::kBuy, "BBB", 5, 20)};
    HistoryState st;
    note_basis(st, {QStringLiteral("USD"), false}, QStringLiteral("2026-03-02 08:00:00"));
    st.off_market = {{ledger[0].id, QStringLiteral("AAA"), tph_date("2026-03-02"), 1020.0, 500.0}};
    LedgerOptions opt;
    auto flows = flows_at_market(replay_ledger(ledger, opt).flows, st.off_market);
    QCOMPARE(flows.size(), 2);
    QCOMPARE(flows[0].amount_base, 1020.0);
    QCOMPARE(flows[1].amount_base, 100.0);
    // With tracked cash the purchase only moves money inside the book: 500 left it, 1,020 came in.
    opt.track_cash = true;
    flows = flows_at_market(replay_ledger(ledger, opt).flows, st.off_market);
    QCOMPARE(flows.size(), 1);
    QCOMPARE(flows[0].amount_base, 520.0);
    QCOMPARE(flows[0].date, tph_date("2026-03-02"));
    // The amounts are in the base currency they were measured in.
    note_basis(st, {QStringLiteral("USD"), true}, QStringLiteral("2026-03-03 08:00:00"));
    QCOMPARE(st.off_market.size(), 1);
    note_basis(st, {QStringLiteral("EUR"), true}, QStringLiteral("2026-03-04 08:00:00"));
    QVERIFY(st.off_market.isEmpty());
}

void TstPortfolioHistory::ledger_must_explain_every_holding() {
    const QVector<Transaction> ledger = {
        tph_txn("2025-01-02", txn::kBuy, "AAA", 10, 100), tph_txn("2025-01-03", txn::kBuy, "BBB", 0.1, 100),
        tph_txn("2025-01-03", txn::kBuy, "BBB", 0.2, 100), tph_txn("2025-02-03", txn::kSell, "AAA", 4, 110)};
    const auto led = replay_ledger(ledger, {});
    QVERIFY(ledger_gaps(led, {tph_asset("AAA", 6), tph_asset("bbb", 0.3)}).isEmpty());
    // 15 held, 6 explained; and a holding the ledger never saw.
    const auto gaps = ledger_gaps(led, {tph_asset("AAA", 15), tph_asset("BBB", 0.3), tph_asset("NEW", 1)});
    QCOMPARE(gaps.size(), 2);
    QCOMPARE(gaps[0].symbol, QStringLiteral("AAA"));
    QCOMPARE(gaps[0].ledger_quantity, 6.0);
    QCOMPARE(gaps[0].held_quantity, 15.0);
    QCOMPARE(gaps[1].symbol, QStringLiteral("NEW"));
    // In the ledger, not in the book.
    QCOMPARE(ledger_gaps(led, {tph_asset("AAA", 6)}).size(), 1);
    // More sold than ever bought: the quantity ends at 0 both ways, the history before it does not fit.
    const auto oversold = replay_ledger(
        {tph_txn("2025-01-02", txn::kBuy, "AAA", 10, 100), tph_txn("2025-02-03", txn::kSell, "AAA", 12, 110)}, {});
    QCOMPARE(ledger_gaps(oversold, {}).size(), 1);
}

void TstPortfolioHistory::when_a_replay_is_due() {
    const QDate monday = tph_date("2026-03-02"), tuesday = tph_date("2026-03-03");
    HistoryState st;
    QVERIFY(history_due(st, monday)); // never done
    note_basis(st, {QStringLiteral("USD"), false}, QStringLiteral("2026-03-03 08:00:00"));
    st.replayed_at = QStringLiteral("2026-03-03 08:00:00");
    st.through = monday;
    QVERIFY(!history_due(st, monday));
    QVERIFY(history_due(st, tuesday)); // another session has closed
    // Traded today, during the session: the next valuation is enough. Back-dated: replay.
    HistoryState today = st, back_dated = st, older = st, basis = st;
    note_ledger_edit(today, tuesday, QStringLiteral("2026-03-03 15:00:00"));
    QVERIFY(!history_due(today, monday));
    note_ledger_edit(back_dated, tph_date("2026-02-20"), QStringLiteral("2026-03-03 15:00:00"));
    QVERIFY(history_due(back_dated, monday));
    note_ledger_edit(older, tph_date("2026-02-20"), QStringLiteral("2026-03-02 15:00:00")); // before the replay
    QVERIFY(!history_due(older, monday));
    note_basis(basis, {QStringLiteral("EUR"), false}, QStringLiteral("2026-03-03 15:00:00"));
    QVERIFY(history_due(basis, monday));
}

void TstPortfolioHistory::what_a_replay_covers() {
    const QDate fri = tph_date("2026-03-06"), thu = tph_date("2026-03-05");
    const QDateTime close(fri, QTime(21, 0), QTimeZone::UTC);
    QCOMPARE(history_through(fri, close, close.addSecs(600), thu), thu); // Friday's bar is not there yet
    QCOMPARE(history_through(fri, close, close.addSecs(600), fri), fri);
    QCOMPARE(history_through(fri, close, close.addSecs(qint64{4} * 3600), thu),
             fri); // there will be none (a holiday there)
}

void TstPortfolioHistory::plan_rewrites_only_what_changed() {
    HistoryState st;
    note_ledger_edit(st, tph_date("2026-02-04"), QStringLiteral("2026-02-10 12:00:00"));
    const char* old = "2026-02-09 12:00:00";
    const QVector<PortfolioSnapshot> stored = {tph_row("2026-02-02", 100, old, 90), tph_row("2026-02-03", 101, old, 90),
                                               tph_row("2026-02-04", 102, old, 90),
                                               tph_row("2026-02-05T18:00:00", 7, old, 90)};
    HistoryReplay replay;
    replay.rows = {tph_row("2026-02-02", 100, "", 90), tph_row("2026-02-03", 101.5, "", 90),
                   tph_row("2026-02-04", 102, "", 90), tph_row("2026-02-05", 103, "", 90)};
    const HistoryPlan plan = plan_history(stored, replay, st, tph_date("2026-02-09"));
    // The 2nd is right already; the 3rd differs; the 4th is equal but was written before the edit
    // (its time must be renewed); the 5th replaces a row stored under a longer date.
    QCOMPARE(tph_days(plan.write),
             QStringList({QStringLiteral("2026-02-03"), QStringLiteral("2026-02-04"), QStringLiteral("2026-02-05")}));
    QCOMPARE(plan.remove, QStringList{QStringLiteral("2026-02-05T18:00:00")});
    QCOMPARE(plan.not_rebuilt, 0);
}

void TstPortfolioHistory::plan_deletes_only_days_with_nothing_held() {
    // A trade once entered with the wrong year left rows in 2015; the real ledger starts in 2025
    // and was empty in June.
    const QVector<PortfolioSnapshot> stored = {tph_row("2015-03-02", 500), tph_row("2025-01-01", 0),
                                               tph_row("2025-01-02", 100), tph_row("2025-06-02", 80),
                                               tph_row("2025-07-01", 90)};
    HistoryReplay replay;
    replay.rows = {tph_row("2025-01-02", 100), tph_row("2025-07-01", 90)};
    replay.empty = {{QDate(), tph_date("2025-01-01")}, {tph_date("2025-06-01"), tph_date("2025-06-30")}};
    const HistoryPlan plan = plan_history(stored, replay, {}, tph_date("2025-07-01"));
    QVERIFY(plan.write.isEmpty());
    QCOMPARE(plan.remove, QStringList({QStringLiteral("2015-03-02"), QStringLiteral("2025-06-02")}));
}

void TstPortfolioHistory::plan_keeps_what_cannot_be_rebuilt() {
    // The replay values nothing between 3 and 6 February: a holding's price history is gone.
    const QVector<PortfolioSnapshot> stored = {tph_row("2026-02-02", 100), tph_row("2026-02-03", 210),
                                               tph_row("2026-02-04", 211), tph_row("2026-02-07", 211) /* Saturday */};
    HistoryReplay replay;
    replay.rows = {tph_row("2026-02-02", 100)};
    replay.empty = {{QDate(), tph_date("2026-02-01")}};
    HistoryState st;
    HistoryPlan plan = plan_history(stored, replay, st, tph_date("2026-02-09"));
    QVERIFY(plan.write.isEmpty());
    QVERIFY(plan.remove.isEmpty());
    QCOMPARE(plan.not_rebuilt, 0);
    QVERIFY(!plan.leaves_outdated);
    // After an edit of 4 February they are still kept, but no longer used, and that is counted.
    note_ledger_edit(st, tph_date("2026-02-04"), QStringLiteral("2026-02-10 12:00:00"));
    plan = plan_history(stored, replay, st, tph_date("2026-02-09"));
    QVERIFY(plan.remove.isEmpty());
    QCOMPARE(plan.not_rebuilt, 1);
    QVERIFY(plan.leaves_outdated);
    int left_out = -1;
    QCOMPARE(current_snapshots(stored, st, &left_out).size(), 2);
    QCOMPARE(left_out, 1); // the Saturday is no trading day
}

void TstPortfolioHistory::plan_leaves_the_running_session_alone() {
    const QDate last_close = tph_date("2026-02-09");
    HistoryReplay replay;
    replay.rows = {tph_row("2026-02-10", 99)};
    QVERIFY(plan_history({tph_row("2026-02-10", 100)}, replay, {}, last_close).write.isEmpty());
    QCOMPARE(plan_history({}, replay, {}, last_close).write.size(), 1);
    QCOMPARE(plan_history({tph_row("2026-02-10", 100)}, replay, {}, tph_date("2026-02-10")).write.size(), 1);
}

void TstPortfolioHistory::replay_answer_is_read_as_it_is() {
    const auto r = history_replay_from_json(QJsonDocument::fromJson(R"({
        "dates": ["2026-02-02", "2026-02-03", "2026-02-04", "bad"], "navs": [110, null, 0, 5], "costs": [100, 100, null, 5],
        "empty": [[null, "2026-02-01"], ["2026-02-05", "2026-02-09"]], "examined_to": "2026-02-06",
        "skipped_days": 1, "missing": ["GONE"], "missing_fx": [],
        "splits_detected": [{"date": "2026-02-03", "symbol": "SPL", "factor": 2}],
        "off_market": [{"id": "t9", "symbol": "SPL", "date": "2026-02-02", "value": 110.5, "cost": 100}, {"id": "bad"}],
        "split_notes": [{"kind": "factor", "symbol": "ABC", "date": "2026-02-04", "factor": 3, "recorded": 2}]})")
                                                .object());
    QCOMPARE(tph_days(r.rows), QStringList({QStringLiteral("2026-02-02"), QStringLiteral("2026-02-04")}));
    QCOMPARE(r.rows[0].total_pnl, 10.0);
    QCOMPARE(r.rows[0].total_pnl_percent, 10.0);
    QCOMPARE(r.rows[1].total_cost_basis, 0.0); // cost unknown, value kept
    QCOMPARE(r.rows[1].total_pnl, 0.0);
    QCOMPARE(r.empty.size(), 2);
    QVERIFY(!r.empty[0].first.isValid());
    QCOMPARE(r.empty[1].second, tph_date("2026-02-09"));
    QCOMPARE(r.examined_to, tph_date("2026-02-06"));
    QCOMPARE(r.unvalued.days, 1);
    QCOMPARE(r.splits.size(), 2);
    QCOMPARE(r.splits[0].kind, QStringLiteral("missing"));
    QCOMPARE(r.splits[1].recorded, 2.0);
    QCOMPARE(r.off_market.size(), 1);
    QCOMPARE(r.off_market[0].txn_id, QStringLiteral("t9"));
    QCOMPARE(r.off_market[0].cost, 100.0);
}

void TstPortfolioHistory::when_a_valuation_is_stored() {
    const QDate friday = tph_date("2026-03-06");
    HistoryState st;
    const QVector<Transaction> bought = {tph_txn("2026-03-06", txn::kBuy, "AAA", 1, 100)};
    QVERIFY(nav_storable(bought, friday, st));
    // Monday's purchase entered at the weekend is in the holdings already, its money comes on Monday.
    const QVector<Transaction> ahead = bought + QVector<Transaction>{tph_txn("2026-03-09", txn::kBuy, "BBB", 1, 100)};
    QVERIFY(!nav_storable(ahead, friday, st));
    QVERIFY(nav_storable(ahead, tph_date("2026-03-09"), st));
    // A deposit changes the value only where cash is part of the book.
    const QVector<Transaction> deposit =
        bought + QVector<Transaction>{tph_txn("2026-03-09", txn::kDeposit, "", 500, 1)};
    QVERIFY(nav_storable(deposit, friday, st));
    st.basis.cash = true;
    QVERIFY(!nav_storable(deposit, friday, st));
    // Holdings short of a split are worth a fraction of the real book.
    st.basis.cash = false;
    st.splits = {{QStringLiteral("AAA"), friday, 10.0, QStringLiteral("missing"), 0.0}};
    QVERIFY(!nav_storable(bought, friday, st));
}

void TstPortfolioHistory::repository_stores_all_or_nothing() {
    auto& repo = PortfolioRepository::instance();
    auto days = [&repo]() {
        const auto r = repo.get_snapshots(kPid, 0);
        QStringList out;
        if (r.is_ok())
            for (const auto& s : r.value())
                out.append(s.snapshot_date + QLatin1Char('=') + QString::number(s.total_value));
        return out;
    };
    QVERIFY(
        repo.replace_snapshots(kPid, {tph_row("2026-01-05", 1), tph_row("2026-01-06", 2), tph_row("2026-01-07", 3)}, {})
            .is_ok());
    QCOMPARE(days(), QStringList({QStringLiteral("2026-01-05=1"), QStringLiteral("2026-01-06=2"),
                                  QStringLiteral("2026-01-07=3")}));
    QVERIFY(repo.replace_snapshots(kPid, {tph_row("2026-01-06", 20)}, {QStringLiteral("2026-01-05")}).is_ok());
    const QStringList after{QStringLiteral("2026-01-06=20"), QStringLiteral("2026-01-07=3")};
    QCOMPARE(days(), after);
    const auto stored = repo.get_snapshots(kPid, 0);
    QCOMPARE(stored.value().first().created_at.size(), 19); // "2026-01-06 12:34:56"
    // Rows read back are what history_stamp() times compare with.
    QVERIFY(stored.value().first().created_at <= history_stamp(QDateTime::currentDateTimeUtc()));
    QVERIFY(stored.value().first().created_at >= history_stamp(QDateTime::currentDateTimeUtc().addSecs(-600)));

    // The second write fails: the deletion and the first write are undone with it.
    QVERIFY(
        Database::instance()
            .exec("CREATE TRIGGER tph_fail BEFORE INSERT ON portfolio_snapshots WHEN NEW.snapshot_date = '2026-01-09' "
                  "BEGIN SELECT RAISE(ABORT, 'disk full'); END")
            .is_ok());
    QVERIFY(repo.replace_snapshots(kPid, {tph_row("2026-01-08", 4), tph_row("2026-01-09", 5)},
                                   {QStringLiteral("2026-01-06"), QStringLiteral("2026-01-07")})
                .is_err());
    QCOMPARE(days(), after);
    QVERIFY(
        repo.replace_snapshots(kPid, {tph_row("2026-01-08", std::nan(""))}, {QStringLiteral("2026-01-06")}).is_err());
    QCOMPARE(days(), after);
    // The connection is usable afterwards.
    QVERIFY(repo.replace_snapshots(kPid, {}, {QStringLiteral("2026-01-06")}).is_ok());
    QCOMPARE(days(), QStringList{QStringLiteral("2026-01-07=3")});
}

void TstPortfolioHistory::ledger_row_and_position_belong_together() {
    auto& repo = PortfolioRepository::instance();
    QVector<Transaction> rows = {tph_txn("2026-01-05", txn::kBuy, "AAA", 10, 100),
                                 tph_txn("2026-01-05", txn::kSell, "AAA", 4, 101)};
    for (auto& t : rows) {
        t.portfolio_id = kPid;
        t.created_at = QStringLiteral("2026-01-06 09:00:00");
    }
    rows[1].lot_id = rows[0].id;
    auto ledger = [&repo]() { return repo.get_transactions(kPid, 100).value(); };
    QVERIFY(repo.atomically([&]() -> Result<void> {
                    auto r = repo.insert_transactions(rows);
                    return r.is_err() ? r
                                      : Result<void>(repo.add_asset(kPid, QStringLiteral("AAA"), 6, 100).is_ok()
                                                         ? Result<void>::ok()
                                                         : Result<void>::err("asset"));
                })
                .is_ok());
    // Newest first, also within one second.
    QCOMPARE(ledger().size(), 2);
    QCOMPARE(ledger()[0].transaction_type, txn::kSell);
    QCOMPARE(ledger()[0].id, rows[1].id);
    QCOMPARE(ledger()[0].lot_id, rows[0].id);
    QCOMPARE(replay_ledger(ledger(), {}).positions[QStringLiteral("AAA")].quantity, 6.0);
    // A row entered now sorts after them, with a finer time than seconds.
    Transaction later = tph_txn("2026-01-05", txn::kBuy, "AAA", 1, 1);
    later.portfolio_id = kPid;
    const auto added = repo.add_transaction(later);
    QVERIFY(added.is_ok());
    QCOMPARE(ledger()[0].id, added.value());
    QCOMPARE(ledger()[0].created_at.size(), 23);
    QVERIFY(repo.delete_transaction(added.value()).is_ok());

    // The position cannot be stored (or a row's id is taken): the row is not stored either.
    Transaction fresh = tph_txn("2026-01-07", txn::kBuy, "AAA", 1, 102);
    fresh.portfolio_id = kPid;
    fresh.created_at = QStringLiteral("2026-01-07 09:00:00");
    QVERIFY(repo.atomically([&]() -> Result<void> {
                    auto r = repo.insert_transactions({fresh});
                    return r.is_err() ? r : Result<void>::err("position not stored");
                })
                .is_err());
    QCOMPARE(ledger().size(), 2);
    QVERIFY(repo.atomically([&]() { return repo.insert_transactions({fresh, rows[0]}); }).is_err());
    QCOMPARE(ledger().size(), 2);
    fresh.created_at.clear();
    QVERIFY(repo.insert_transactions({fresh}).is_err());
    QCOMPARE(
        repo.create_portfolio(QStringLiteral("Given"), {}, QStringLiteral("EUR"), {}, {}, QStringLiteral("p2")).value(),
        QStringLiteral("p2"));
}

QTEST_GUILESS_MAIN(TstPortfolioHistory)
#include "tst_portfolio_history.moc"
