// The deployments page as the user sees it (screens/algo_trading/DeploymentsView): what its state
// column, its notes and its buttons say, and that its tables show what they are given.
// tests/algo_view_stubs stands in for the exchange rates.

#include "screens/algo_trading/DeploymentsView.h"

#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QSignalSpy>
#include <QTableView>
#include <QtTest>

using fincept::algo::AlgoHold;
using fincept::screens::DeploymentsCondRow;
using fincept::screens::DeploymentsView;
using fincept::screens::DeploymentsViewRow;
using fincept::screens::kDeploymentSilentMs;
using fincept::services::algo::AlgoEventRow;
using fincept::services::algo::AlgoTradeRow;

namespace {

const QString kId = QStringLiteral("dep-1");

DeploymentsViewRow running_row(const QString& mode = QStringLiteral("live")) {
    DeploymentsViewRow r;
    r.id = kId;
    r.strategy = QStringLiteral("Breakout");
    r.symbol = QStringLiteral("RELIANCE");
    r.timeframe = QStringLiteral("5m");
    r.mode = mode;
    r.side = QStringLiteral("BUY");
    r.currency = QStringLiteral("INR");
    r.status = QStringLiteral("running");
    r.heard_ms = QDateTime::currentMSecsSinceEpoch();
    r.last_update_ms = r.heard_ms;
    r.ltp = 1300.5;
    return r;
}

struct Page {
    DeploymentsView view;

    explicit Page(const DeploymentsViewRow& row) {
        view.resize(1500, 800);
        view.set_page(DeploymentsView::Page::Table);
        show(row);
        view.show();
    }

    void show(const DeploymentsViewRow& row) { view.set_rows({row}); }

    QTableView* table(const char* accessible_name) const {
        for (auto* t : view.findChildren<QTableView*>())
            if (t->accessibleName() == QLatin1String(accessible_name))
                return t;
        qFatal("no table named \"%s\"", accessible_name);
    }
    /// The text of the cell under the header `column`.
    QString cell(const QTableView* t, int row, const QString& column) const {
        for (int c = 0; c < t->model()->columnCount(); ++c)
            if (t->model()->headerData(c, Qt::Horizontal).toString() == column)
                return t->model()->index(row, c).data().toString();
        return QStringLiteral("no column ") + column;
    }
    QString state() const { return cell(table("Deployments"), 0, QStringLiteral("STATE")); }
    QString state_tip() const { return table("Deployments")->model()->index(0, 0).data(Qt::ToolTipRole).toString(); }
    bool shown(const QWidget* w) const { return w->isVisibleTo(&view); }
    /// Is this sentence written out on the page, not only in a tooltip?
    bool says(const QString& text) const {
        for (auto* l : view.findChildren<QLabel*>())
            if (shown(l) && l->text().contains(text))
                return true;
        return false;
    }
};

AlgoTradeRow fill(const QString& side, const QString& reason, double price, double ref) {
    AlgoTradeRow t;
    t.t_ms = 1'700'000'000'000 + (reason == QLatin1String("entry_signal") ? 0 : 60000);
    t.symbol = QStringLiteral("RELIANCE");
    t.side = side;
    t.reason = reason;
    t.quantity = 10;
    t.price = price;
    t.ref_price = ref;
    t.broker_order_id = side + reason;
    return t;
}

} // namespace

class TstAlgoDeploymentsView : public QObject {
    Q_OBJECT
  private slots:
    void every_table_shows_its_rows() {
        Page p(running_row());
        p.view.set_history(kId, {fill("SELL", "stop_loss", 1290, 1291), fill("BUY", "entry_signal", 1300, 1300)},
                           {AlgoEventRow{1'700'000'000'000, QStringLiteral("order"), QStringLiteral("sent")}}, false);
        DeploymentsCondRow rule;
        rule.key = QStringLiteral("entry0");
        rule.section = QStringLiteral("entry");
        rule.label = QStringLiteral("Close > SMA(20)");
        rule.computed = 1300;
        rule.target = 1290;
        rule.met = true;
        p.view.set_conditions(kId, {rule}, 1'700'000'000'000, {});

        const auto* fills = p.table("Fills of the selected deployment");
        QCOMPARE(fills->model()->rowCount(), 2);
        QCOMPARE(p.cell(fills, 0, "SIDE"), QStringLiteral("SELL")); // newest first
        QVERIFY(p.cell(fills, 0, "PRICE").contains(QStringLiteral("1,290")));
        const auto* log = p.table("Signal, order and risk log of the selected deployment");
        QCOMPARE(p.cell(log, 0, "MESSAGE"), QStringLiteral("sent"));
        const auto* rules = p.table("Rule status of the selected deployment");
        QCOMPARE(p.cell(rules, 0, "CONDITION"), QStringLiteral("Close > SMA(20)"));
        QVERIFY(p.cell(rules, 0, "STATUS").contains(QStringLiteral("MET")));
        for (const QTableView* t :
             std::initializer_list<const QTableView*>{p.table("Deployments"), fills, log, rules}) {
            QVERIFY(t->model()->columnCount() > 0);
            for (int c = 0; c < t->model()->columnCount(); ++c) {
                QVERIFY(!t->model()->headerData(c, Qt::Horizontal).toString().isEmpty());
                QVERIFY(t->columnWidth(c) >= 24);
            }
        }
        // The widths of the page are the ones it asked for, not Qt's 100 pixels for everything.
        QVERIFY(rules->columnWidth(2) > 2 * rules->columnWidth(1));
    }

    void a_rule_without_data_is_not_a_rule_that_failed() {
        Page p(running_row());
        DeploymentsCondRow unknown;
        unknown.key = QStringLiteral("entry0");
        unknown.section = QStringLiteral("entry");
        unknown.label = QStringLiteral("Close > SMA(200)");
        unknown.unknown = true;
        unknown.why = QStringLiteral("SMA(200) needs 200 bars, 40 are there");
        DeploymentsCondRow crossed;
        crossed.key = QStringLiteral("entry1");
        crossed.section = QStringLiteral("entry");
        crossed.label = QStringLiteral("not (SMA(5) crosses above SMA(20))");
        crossed.op = QStringLiteral("crosses_above");
        crossed.negated = true;
        crossed.computed = 101;
        crossed.target = 100;
        p.view.set_conditions(kId, {unknown, crossed}, 1'700'000'000'000, {});

        const auto* rules = p.table("Rule status of the selected deployment");
        QCOMPARE(p.cell(rules, 0, "STATUS"), QStringLiteral("? NO DATA"));
        QVERIFY(!p.cell(rules, 0, "NOW").contains(QLatin1Char('0'))); // a zero would be a made-up value
        QVERIFY(!p.cell(rules, 0, "TARGET").contains(QLatin1Char('0')));
        QCOMPARE(p.cell(rules, 0, "NOTE"), unknown.why);
        QCOMPARE(p.cell(rules, 1, "STATUS"), QStringLiteral("✗ NOT MET"));
        QCOMPARE(p.cell(rules, 1, "NOTE"), QString()); // "can't cross up" is what this rule wants
    }

    void the_night_is_not_an_alarm() {
        DeploymentsViewRow r = running_row();
        r.last_update_ms = r.heard_ms - 14 * 3600 * 1000; // the last price of the day before
        r.hold = AlgoHold::MarketClosed;
        r.hold_reason = QStringLiteral("NSE opens at 09:15");
        r.pos_qty = 10;
        Page p(r);
        QCOMPARE(p.state(), QStringLiteral("MARKET CLOSED"));
        QVERIFY(p.says(r.hold_reason));
        QVERIFY(!p.shown(p.view.resume_button()));
    }

    void a_position_nobody_watches_is_said_out_loud() {
        DeploymentsViewRow r = running_row();
        r.hold = AlgoHold::NoPrice;
        r.hold_reason = QStringLiteral("No price for 5 min: the stop-loss cannot be checked");
        r.pos_qty = 10;
        Page p(r);
        QCOMPARE(p.state(), QStringLiteral("NO PRICE"));
        QCOMPARE(p.state_tip(), r.hold_reason);
        QVERIFY(p.says(r.hold_reason));

        r.hold = AlgoHold::None;
        r.heard_ms -= kDeploymentSilentMs + 1000;
        p.show(r);
        QCOMPARE(p.state(), QStringLiteral("NO ANSWER"));
        QVERIFY(p.says(QStringLiteral("may not be running")));
        QVERIFY(p.says(QStringLiteral("your broker")));
    }

    void resume_is_offered_when_it_does_something() {
        DeploymentsViewRow r = running_row();
        Page p(r);
        QVERIFY(!p.shown(p.view.resume_button()));

        r.hold = AlgoHold::Blocked;
        r.hold_reason = QStringLiteral("The broker holds 4, this deployment expects 10");
        r.resume_unblocks = true;
        p.show(r);
        QCOMPARE(p.state(), QStringLiteral("BLOCKED"));
        QVERIFY(p.says(r.hold_reason));
        QVERIFY(p.shown(p.view.resume_button()));
        QSignalSpy resume(&p.view, &DeploymentsView::resume_requested);
        QSignalSpy pause(&p.view, &DeploymentsView::pause_toggle_requested);
        p.view.resume_button()->click();
        QCOMPARE(resume.size(), 1);
        QCOMPARE(resume.at(0).at(0).toString(), kId);
        QCOMPARE(pause.size(), 0);

        r.hold = AlgoHold::None;
        r.resume_unblocks = false;
        r.risk_halted = true;
        r.halt_reason = QStringLiteral("max_drawdown_limit");
        p.show(r);
        QCOMPARE(p.state(), QStringLiteral("HALTED"));
        QVERIFY(p.says(QStringLiteral("RESUME to trade again")));
        QVERIFY(p.shown(p.view.resume_button()));

        r.paused = true; // one button that says RESUME is enough
        p.show(r);
        QCOMPARE(p.state(), QStringLiteral("PAUSED"));
        QVERIFY(!p.shown(p.view.resume_button()));
        QCOMPARE(p.view.pause_button()->text(), QStringLiteral("RESUME"));
    }

    void what_can_be_done_with_a_row() {
        DeploymentsViewRow r = running_row();
        Page p(r);
        QVERIFY(p.shown(p.view.stop_button()));
        QVERIFY(!p.shown(p.view.remove_button()));
        r.status = QStringLiteral("stopped");
        p.show(r);
        QVERIFY(!p.shown(p.view.stop_button()));
        QVERIFY(p.shown(p.view.remove_button()));
        r.status = QStringLiteral("error"); // started again with the terminal until it is stopped
        r.alert = QStringLiteral("Its strategy no longer exists");
        p.show(r);
        QVERIFY(p.shown(p.view.stop_button()));
        QVERIFY(p.shown(p.view.remove_button()));
        QVERIFY(p.says(r.alert));
        QVERIFY(!p.shown(p.view.pause_button()));
    }

    void simulated_slippage_is_called_simulated() {
        Page live(running_row());
        live.view.set_history(kId, {fill("BUY", "entry_signal", 1301.3, 1300)}, {}, false);
        const auto* measured = live.table("Fills of the selected deployment");
        QVERIFY(live.cell(measured, 0, "SLIPPAGE").contains(QStringLiteral("10")));

        Page paper(running_row(QStringLiteral("paper")));
        paper.view.set_history(kId, {fill("BUY", "entry_signal", 1301.3, 1300)}, {}, false);
        const auto* assumed = paper.table("Fills of the selected deployment");
        QVERIFY(paper.cell(assumed, 0, "SLIPPAGE (SIM.)").contains(QStringLiteral("10")));
        QVERIFY(paper.cell(assumed, 0, "SLIPPAGE").startsWith(QStringLiteral("no column")));
        for (int c = 0; c < assumed->model()->columnCount(); ++c)
            if (assumed->model()->headerData(c, Qt::Horizontal).toString() == QLatin1String("SLIPPAGE (SIM.)"))
                QVERIFY(assumed->model()
                            ->index(0, c)
                            .data(Qt::ToolTipRole)
                            .toString()
                            .contains(QStringLiteral("not a measurement")));
    }
};

QTEST_MAIN(TstAlgoDeploymentsView)
#include "tst_algo_deployments_view.moc"
