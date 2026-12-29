// Gate rules of a workflow run (services/workflow/WorkflowGate): what a connection carries, whether
// a node that moves money may act on it, what a size gate has to check, and which wiring the editor
// warns about. tst_workflow_executor runs the same rules through the real executor.

#include "services/workflow/WorkflowGate.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QTest>

using namespace fincept::workflow;
using wf_gate::Flow;

namespace {

struct Builder {
    WorkflowDef wf;

    QString node(const QString& type, const QString& name, const QJsonObject& params = {}, bool disabled = false) {
        NodeDef nd;
        nd.id = name;
        nd.type = type;
        nd.name = name;
        nd.parameters = params;
        nd.disabled = disabled;
        wf.nodes.append(nd);
        return nd.id;
    }
    void edge(const QString& from, const QString& port, const QString& to, const QString& to_port = "input_0") {
        EdgeDef e;
        e.id = QString("e%1").arg(wf.edges.size() + 1);
        e.source_node = from;
        e.source_port = port;
        e.target_node = to;
        e.target_port = to_port;
        wf.edges.append(e);
    }
    QString order(const QString& name, const QString& symbol, double qty, const QString& side = "buy",
                  const QJsonObject& more = {}) {
        QJsonObject p{{"symbol", symbol}, {"quantity", qty}, {"side", side}};
        for (auto it = more.begin(); it != more.end(); ++it)
            p.insert(it.key(), it.value());
        return node("trading.place_order", name, p);
    }
};

NodeExecutionResult ok(const QJsonValue& output) {
    NodeExecutionResult r;
    r.success = true;
    r.output = output;
    return r;
}

NodeExecutionResult failed(const QString& error) {
    NodeExecutionResult r;
    r.error = error;
    return r;
}

const QJsonObject kPassed{{"_branch", "true"}, {"price", 10.0}};
const QJsonObject kFailed{{"_branch", "false"},
                          {"risk_failures", QJsonArray{"Position size 12.00% exceeds max 5.00%"}}};
const QJsonObject kSkipped{{"_skipped", true}};

QStringList messages(const Builder& b, const QSet<QString>& run_only = {}) {
    QStringList out;
    for (const auto& i : wf_gate::wiring_issues(wf_gate::build_graph(b.wf), run_only))
        out << i.node_id + ": " + i.message;
    return out;
}

} // namespace

class TstWorkflowGate : public QObject {
    Q_OBJECT

    /// block_reason for `node`, asking the nodes before it first as the executor does.
    static QString block(const Builder& b, const QHash<QString, NodeExecutionResult>& results, const QString& node) {
        const auto g = wf_gate::build_graph(b.wf);
        QHash<QString, QString> blocks;
        for (const QString& id : g.order) { // the tests list their nodes sources first
            const QString why = wf_gate::block_reason(id, g, results, blocks);
            if (id == node)
                return why;
            if (!why.isEmpty())
                blocks.insert(id, why);
        }
        return "no such node";
    }

  private slots:
    // ── What moves money ────────────────────────────────────────────────────────────────────────
    void money_nodes() {
        const auto money = [](const QString& type, const QString& tool = {}) {
            NodeDef nd;
            nd.type = type;
            return wf_gate::moves_money(nd, tool);
        };
        for (const char* t :
             {"trading.place_order", "trading.cancel_order", "trading.modify_order", "trading.close_position",
              "trading.bracket_order", "trading.trailing_stop", "trading.scale_in", "trading.smart_order",
              "trading.cancel_all", "trading.close_all", "control.execute_workflow"})
            QVERIFY2(money(t), t);
        for (const char* t : {"trading.get_orders", "trading.get_quote", "trading.get_position", "trading.alert",
                              "market.get_quote", "notify.slack", "core.set", "agent.run"})
            QVERIFY2(!money(t), t);
        QVERIFY(money("mcp.tool_call"));                      // not known yet
        QVERIFY(money("mcp.tool_call", "ui_act"));            // can press an order button
        QVERIFY(money("mcp.tool_call", "python"));            // can run a broker script
        QVERIFY(money("mcp.tool_call", "somebroker__place")); // an external server's tool
        QVERIFY(!money("mcp.tool_call", "ui_read"));
    }

    // ── What a connection carries ───────────────────────────────────────────────────────────────
    void delivery_routes() {
        using wf_gate::delivery;
        QCOMPARE(int(delivery(ok(kPassed), "safety.risk_check", "output_pass").flow), int(Flow::Delivers));
        QCOMPARE(int(delivery(ok(kPassed), "safety.risk_check", "output_fail").flow), int(Flow::OtherBranch));
        QCOMPARE(int(delivery(ok(kFailed), "safety.risk_check", "output_pass").flow), int(Flow::OtherBranch));
        QCOMPARE(int(delivery(ok(kFailed), "safety.risk_check", "output_fail").flow), int(Flow::Delivers));
        QCOMPARE(int(delivery(failed("x"), "control.if_else", "output_true").flow), int(Flow::SourceFailed));
        QCOMPARE(int(delivery(ok(kSkipped), "core.set", "output_main").flow), int(Flow::SourceSkipped));

        const QJsonObject route{{"_route", 1}, {"v", 7}};
        QCOMPARE(int(delivery(ok(route), "control.switch", "output_0").flow), int(Flow::OtherBranch));
        QCOMPARE(int(delivery(ok(route), "control.switch", "output_1").flow), int(Flow::Delivers));
        QCOMPARE(int(delivery(ok(route), "control.switch", "output_2").flow), int(Flow::OtherBranch));
    }

    void routing_marks_end_at_the_gate() {
        // Switch (case 2) -> Split -> two branches: Split hands its input on, mark included, and its
        // ports are called output_0 / output_1 like the Switch's. The first branch never got data.
        const QJsonObject carried =
            wf_gate::delivery(ok(QJsonObject{{"_route", 1}, {"v", 7}}), "control.switch", "output_1").value.toObject();
        QCOMPARE(carried, (QJsonObject{{"v", 7}}));
        QCOMPARE(int(wf_gate::delivery(ok(carried), "control.split", "output_0").flow), int(Flow::Delivers));
        QCOMPARE(int(wf_gate::delivery(ok(carried), "control.split", "output_1").flow), int(Flow::Delivers));
        QVERIFY(
            !wf_gate::delivery(ok(kPassed), "safety.risk_check", "output_pass").value.toObject().contains("_branch"));
    }

    void nothing_through() {
        using wf_gate::delivery;
        const auto empty_filter = delivery(ok(QJsonArray{}), "transform.filter", "output_main");
        QCOMPARE(int(empty_filter.flow), int(Flow::NothingThrough));
        QVERIFY(empty_filter.value.isArray()); // a report still gets the empty list
        QCOMPARE(int(delivery(ok(QJsonArray{1}), "transform.filter", "output_main").flow), int(Flow::Delivers));
        QCOMPARE(int(delivery(ok(QJsonArray{}), "transform.sort", "output_main").flow), int(Flow::Delivers));

        const QJsonObject loop{{"_loop", true}, {"items", QJsonArray{}}, {"done", QJsonObject{{"count", 0}}}};
        QCOMPARE(int(delivery(ok(loop), "control.loop", "output_item").flow), int(Flow::NothingThrough));
        QCOMPARE(int(delivery(ok(loop), "control.loop", "output_done").flow), int(Flow::Delivers));

        const QJsonObject compared{
            {"_ports", QJsonObject{{"output_added", QJsonArray{}}, {"output_removed", QJsonArray{1}}}}};
        QCOMPARE(int(delivery(ok(compared), "format.compare_datasets", "output_added").flow),
                 int(Flow::NothingThrough));
        QCOMPARE(int(delivery(ok(compared), "format.compare_datasets", "output_removed").flow), int(Flow::Delivers));
    }

    // ── Blocks ──────────────────────────────────────────────────────────────────────────────────
    void parallel_input_does_not_open_a_failed_gate() {
        Builder b;
        b.node("market.get_quote", "Quote");
        b.node("safety.risk_check", "Risk Check");
        b.order("Buy", "AAPL", 10);
        b.edge("Quote", "output_main", "Risk Check");
        b.edge("Quote", "output_main", "Buy");
        b.edge("Risk Check", "output_pass", "Buy");
        const auto quote = ok(QJsonObject{{"price", 10.0}});

        QCOMPARE(block(b, {{"Quote", quote}, {"Risk Check", ok(kPassed)}}, "Buy"), QString());
        const QString why = block(b, {{"Quote", quote}, {"Risk Check", ok(kFailed)}}, "Buy");
        QCOMPARE(why, QString("'Risk Check' did not pass: Position size 12.00% exceeds max 5.00%"));
        // It failed with "continue on fail", or was itself skipped.
        QCOMPARE(block(b, {{"Quote", quote}, {"Risk Check", failed("no data")}}, "Buy"),
                 QString("'Risk Check' failed: no data"));
    }

    void block_travels_through_other_nodes() {
        Builder b;
        b.node("market.get_quote", "Quote");
        b.node("safety.risk_check", "Risk Check");
        b.node("core.set", "Set");
        b.node("control.wait", "Wait");
        b.order("Buy", "AAPL", 10);
        b.edge("Quote", "output_main", "Risk Check");
        b.edge("Quote", "output_main", "Set");
        b.edge("Risk Check", "output_pass", "Set");
        b.edge("Set", "output_main", "Wait");
        b.edge("Wait", "output_main", "Buy");
        const auto data = ok(QJsonObject{{"price", 10.0}});
        QHash<QString, NodeExecutionResult> results{
            {"Quote", data}, {"Risk Check", ok(kFailed)}, {"Set", data}, {"Wait", data}};
        QVERIFY(block(b, results, "Buy").startsWith("'Risk Check' did not pass"));
        results["Risk Check"] = ok(kPassed);
        QCOMPARE(block(b, results, "Buy"), QString());
    }

    void merge_is_the_explicit_or() {
        Builder b;
        b.node("trigger.manual", "Start");
        b.node("control.if_else", "Dip?");
        b.node("core.set", "A");
        b.node("core.set", "B");
        b.node("control.merge", "Merge");
        b.order("Buy", "AAPL", 10);
        b.edge("Start", "output_main", "Dip?");
        b.edge("Dip?", "output_true", "A");
        b.edge("Dip?", "output_false", "B");
        b.edge("A", "output_main", "Merge", "input_0");
        b.edge("B", "output_main", "Merge", "input_1");
        b.edge("Merge", "output_main", "Buy");
        const auto data = ok(QJsonObject{{"v", 1}});
        QHash<QString, NodeExecutionResult> results{
            {"Start", data}, {"Dip?", ok(kPassed)}, {"A", data}, {"B", ok(kSkipped)}, {"Merge", data}};
        QCOMPARE(block(b, results, "Buy"), QString()); // one branch is enough
        results["A"] = ok(kSkipped);                   // neither delivered
        results["Dip?"] = failed("no value for 'price'");
        QVERIFY(!block(b, results, "Buy").isEmpty());
    }

    void merge_with_no_clean_input_stays_blocked() {
        Builder b;
        b.node("market.get_quote", "Quote");
        b.node("safety.risk_check", "Risk Check");
        b.node("core.set", "Set");
        b.node("control.merge", "Merge");
        b.order("Buy", "AAPL", 10);
        b.edge("Quote", "output_main", "Risk Check");
        b.edge("Quote", "output_main", "Set");
        b.edge("Risk Check", "output_pass", "Set");
        b.edge("Set", "output_main", "Merge", "input_0");
        b.edge("Risk Check", "output_pass", "Merge", "input_1");
        b.edge("Merge", "output_main", "Buy");
        const auto data = ok(QJsonObject{{"price", 10.0}});
        // Set ran on the quote alone: it delivers, but not cleanly.
        const QHash<QString, NodeExecutionResult> results{
            {"Quote", data}, {"Risk Check", ok(kFailed)}, {"Set", data}, {"Merge", data}};
        QVERIFY(block(b, results, "Buy").startsWith("'Risk Check' did not pass"));
    }

    void error_handler_takes_failures_but_not_blocks() {
        Builder b;
        b.node("trigger.manual", "Start");
        b.node("safety.risk_check", "Risk Check");
        b.order("First", "AAPL", 10);
        b.node("control.error_handler", "Catch");
        b.order("Fallback", "AAPL", 10);
        b.edge("Start", "output_main", "Risk Check");
        b.edge("Risk Check", "output_pass", "First");
        b.edge("First", "output_main", "Catch");
        b.edge("Catch", "output_error", "Fallback");
        const auto data = ok(QJsonObject{{"v", 1}});
        // The first order was rejected: the handler is the user's word for what happens then.
        QHash<QString, NodeExecutionResult> results{
            {"Start", data}, {"Risk Check", ok(kPassed)}, {"First", failed("rejected")}, {"Catch", ok(kFailed)}};
        QCOMPARE(block(b, results, "Fallback"), QString());
        // The first order was held back by the gate: that is not an error to recover from.
        results["Risk Check"] = ok(kFailed);
        results["First"] = ok(kSkipped);
        QVERIFY(block(b, results, "Fallback").startsWith("'Risk Check' did not pass"));
    }

    void a_failed_order_holds_back_the_next_one() {
        Builder b;
        b.node("market.get_quote", "Quote");
        b.order("Entry", "AAPL", 10);
        b.node("market.get_news", "News");
        b.order("Hedge", "SPY", 5, "sell");
        b.edge("Quote", "output_main", "Entry");
        b.edge("Quote", "output_main", "Hedge");
        b.edge("Entry", "output_main", "Hedge");
        b.edge("News", "output_main", "Hedge");
        const auto data = ok(QJsonObject{{"price", 10.0}});
        QCOMPARE(block(b, {{"Quote", data}, {"Entry", failed("no margin")}, {"News", data}}, "Hedge"),
                 QString("'Entry' failed: no margin"));
        // News with "continue on fail" decides nothing: the run goes on without it, as asked.
        QCOMPARE(block(b, {{"Quote", data}, {"Entry", data}, {"News", failed("offline")}}, "Hedge"), QString());
    }

    void triggers() {
        Builder b;
        b.node("trigger.price_alert", "Alert");
        b.node("trigger.manual", "Manual", {}, /*disabled=*/true);
        b.node("trigger.schedule", "Schedule");
        b.order("Buy", "AAPL", 10);
        b.edge("Alert", "output_main", "Buy");
        b.edge("Manual", "output_main", "Buy");
        b.edge("Schedule", "output_main", "Buy");
        const auto data = ok(QJsonObject{{"v", 1}});
        // A disabled trigger neither feeds nor blocks.
        QCOMPARE(block(b, {{"Alert", data}, {"Manual", ok(kSkipped)}, {"Schedule", data}}, "Buy"), QString());
        // A trigger whose condition was not met said no.
        const auto unmet = ok(QJsonObject{{"_skipped", true}, {"reason", "AAPL is at 190, below 200"}});
        QCOMPARE(block(b, {{"Alert", unmet}, {"Manual", ok(kSkipped)}, {"Schedule", data}}, "Buy"),
                 QString("'Alert' was not triggered: AAPL is at 190, below 200"));
    }

    void disabled_gate_checks_nothing() {
        Builder b;
        b.node("market.get_quote", "Quote");
        b.node("control.if_else", "Dip?", {}, /*disabled=*/true);
        b.order("Buy", "AAPL", 10);
        b.order("Sell", "AAPL", 10, "sell");
        b.edge("Quote", "output_main", "Dip?");
        b.edge("Dip?", "output_true", "Buy");
        b.edge("Dip?", "output_false", "Sell");
        const auto g = wf_gate::build_graph(b.wf);
        // Bridged out, the quote reaches both orders at once.
        QCOMPARE(g.incoming.value("Buy").size(), 1);
        QCOMPARE(g.incoming.value("Buy").first().source_node, QString("Quote"));
        QCOMPARE(g.incoming.value("Sell").first().disabled_gate, QString("Dip?"));
        const QHash<QString, NodeExecutionResult> results{{"Quote", ok(QJsonObject{{"price", 10.0}})}};
        QVERIFY(block(b, results, "Buy").contains("'Dip?' in front of it is disabled"));
        QVERIFY(block(b, results, "Sell").contains("'Dip?' in front of it is disabled"));
    }

    void disabled_gate_behind_disabled_node() {
        // The mark survives being bridged twice, in either order of the two disabled nodes.
        for (const bool gate_first : {true, false}) {
            Builder b;
            b.node("market.get_quote", "Quote");
            if (gate_first) {
                b.node("safety.risk_check", "Gate", {}, true);
                b.node("core.set", "Set", {}, true);
            } else {
                b.node("core.set", "Set", {}, true);
                b.node("safety.risk_check", "Gate", {}, true);
            }
            b.order("Buy", "AAPL", 10);
            b.edge("Quote", "output_main", "Gate");
            b.edge("Gate", "output_pass", "Set");
            b.edge("Set", "output_main", "Buy");
            const auto edges = wf_gate::build_graph(b.wf).incoming.value("Buy");
            QCOMPARE(edges.size(), 1);
            QCOMPARE(edges.first().disabled_gate, QString("Gate"));
        }
        // A disabled node that decides nothing is simply passed through.
        Builder plain;
        plain.node("market.get_quote", "Quote");
        plain.node("core.set", "Set", {}, true);
        plain.order("Buy", "AAPL", 10);
        plain.edge("Quote", "output_main", "Set");
        plain.edge("Set", "output_main", "Buy");
        QCOMPARE(block(plain, {{"Quote", ok(QJsonObject{{"price", 1.0}})}}, "Buy"), QString());
    }

    void disabled_gate_without_inputs() {
        Builder b;
        b.node("safety.trading_hours", "Hours", {}, true);
        b.node("trigger.manual", "Start");
        b.order("Buy", "AAPL", 10);
        b.edge("Hours", "output_open", "Buy");
        b.edge("Start", "output_main", "Buy");
        QVERIFY(wf_gate::build_graph(b.wf).skipped_roots.contains("Hours"));
        QVERIFY(block(b, {{"Hours", ok(kSkipped)}, {"Start", ok(QJsonObject{{"v", 1}})}}, "Buy").contains("disabled"));
    }

    void run_from_here_leaves_a_gate_out() {
        Builder b;
        b.node("market.get_quote", "Quote");
        b.node("safety.risk_check", "Risk Check");
        b.node("core.set", "Set");
        b.order("Buy", "AAPL", 10);
        b.edge("Quote", "output_main", "Risk Check");
        b.edge("Risk Check", "output_pass", "Set");
        b.edge("Set", "output_main", "Buy");
        const auto data = ok(QJsonObject{{"price", 10.0}});
        QVERIFY(block(b, {}, "Buy").contains("'Risk Check' in front of it is not part of this run"));
        QVERIFY(block(b, {{"Set", data}}, "Buy").contains("'Risk Check' in front of it is not part of this run"));

        // Nothing but data above: starting at the order is what the user asked for.
        Builder plain;
        plain.node("trigger.price_alert", "Alert");
        plain.node("market.get_quote", "Quote");
        plain.order("Buy", "AAPL", 10);
        plain.edge("Alert", "output_main", "Quote");
        plain.edge("Quote", "output_main", "Buy");
        QCOMPARE(block(plain, {}, "Buy"), QString());
    }

    void dangling_edges_are_dropped() {
        Builder b;
        b.node("trigger.manual", "Start");
        b.edge("Start", "output_main", "Gone");
        b.edge("Nowhere", "output_main", "Start");
        const auto g = wf_gate::build_graph(b.wf);
        QCOMPARE(g.dangling.size(), 2);
        QVERIFY(g.incoming.value("Start").isEmpty());
        QVERIFY(g.adjacency.value("Start").isEmpty());
    }

    // ── What a size gate checks ─────────────────────────────────────────────────────────────────
    void orders_behind_a_gate() {
        Builder b;
        b.node("market.get_quote", "Quote");
        b.node("safety.risk_check", "Risk Check");
        b.node("core.set", "Set");
        b.order("Buy A", "AAPL", 500);
        b.order("Buy B", "NASDAQ:AAPL", 20);
        b.order("Limit", "MSFT", 7, "buy", {{"order_type", "limit"}, {"price", 400.0}});
        b.order("On fail", "AAPL", 9999);
        b.node("trading.close_position", "Exit", {{"symbol", "AAPL"}, {"quantity", 77}});
        b.edge("Quote", "output_main", "Risk Check");
        b.edge("Risk Check", "output_pass", "Set");
        b.edge("Set", "output_main", "Buy A");
        b.edge("Set", "output_main", "Buy B");
        b.edge("Set", "output_main", "Limit");
        b.edge("Set", "output_main", "Exit");
        b.edge("Risk Check", "output_fail", "On fail");
        const QJsonArray orders = wf_gate::orders_behind("Risk Check", wf_gate::build_graph(b.wf));
        QCOMPARE(orders.size(), 2);
        QCOMPARE(orders[0].toObject().value("quantity").toDouble(), 520.0); // both buys go out
        QCOMPARE(orders[0].toObject().value("price").toDouble(), 0.0);
        QCOMPARE(orders[0].toObject().value("nodes").toArray(), (QJsonArray{"Buy A", "Buy B"}));
        QCOMPARE(orders[1].toObject().value("symbol").toString(), QString("MSFT"));
        QCOMPARE(orders[1].toObject().value("price").toDouble(), 400.0);
    }

    void alternative_orders_are_not_added_up() {
        Builder b;
        b.node("safety.position_size_limit", "Size");
        b.node("control.if_else", "Dip?");
        b.order("Big", "AAPL", 100);
        b.order("Small", "AAPL", 30);
        b.order("Always", "AAPL", 5);
        b.edge("Size", "output_pass", "Dip?");
        b.edge("Dip?", "output_true", "Big");
        b.edge("Dip?", "output_false", "Small");
        b.edge("Size", "output_pass", "Always");
        const QJsonArray orders = wf_gate::orders_behind("Size", wf_gate::build_graph(b.wf));
        QCOMPARE(orders.size(), 1);
        QCOMPARE(orders[0].toObject().value("quantity").toDouble(), 105.0); // Big + Always, never 135
    }

    void order_quantity_defaults_match_the_bridges() {
        Builder b;
        b.node("safety.risk_check", "Gate");
        b.node("trading.place_order", "P", {{"symbol", "A"}});
        b.node("trading.bracket_order", "B", {{"symbol", "B"}, {"entry_price", 12.0}});
        b.node("trading.scale_in", "S", {{"symbol", "C"}});
        b.node("trading.smart_order", "T", {{"symbol", "D"}, {"position_size", -40}});
        b.node("trading.smart_order", "Flat", {{"symbol", "E"}, {"position_size", 0}});
        for (const char* id : {"P", "B", "S", "T", "Flat"})
            b.edge("Gate", "output_pass", id);
        const QJsonArray orders = wf_gate::orders_behind("Gate", wf_gate::build_graph(b.wf));
        QCOMPARE(orders.size(), 4); // flattening adds nothing
        QCOMPARE(orders[0].toObject().value("quantity").toDouble(), 1.0);
        QCOMPARE(orders[1].toObject().value("quantity").toDouble(), 1.0);
        QCOMPARE(orders[1].toObject().value("price").toDouble(), 12.0);
        QCOMPARE(orders[2].toObject().value("quantity").toDouble(), 100.0);
        QCOMPARE(orders[3].toObject().value("quantity").toDouble(), 40.0);
        QCOMPARE(orders[3].toObject().value("side").toString(), QString("sell"));
    }

    void size_checks_use_what_will_be_sent() {
        const QJsonObject payload{{"symbol", "AAPL"}, {"quantity", 5}, {"price", 200.0}};
        const auto order = [](const QString& symbol, double qty, double price = 0, const QString& side = "buy") {
            return QJsonObject{
                {"symbol", symbol}, {"side", side}, {"quantity", qty}, {"price", price}, {"nodes", QJsonArray{"Buy"}}};
        };
        // No order behind the gate: the payload is all there is to check.
        auto c = wf_gate::size_checks(payload, {});
        QCOMPARE(c.size(), 1);
        QCOMPARE(c[0].quantity, 5.0);
        QCOMPARE(c[0].price, 200.0);
        QVERIFY(c[0].order.isEmpty());

        // The payload says 5, the order node sends 500.
        c = wf_gate::size_checks(payload, QJsonArray{order("AAPL", 500)});
        QCOMPARE(c[0].quantity, 500.0);
        QCOMPARE(c[0].price, 200.0);
        QCOMPARE(c[0].order, QString("Buy"));
        // The payload asks for more than the order: check the larger one.
        QCOMPARE(wf_gate::size_checks(payload, QJsonArray{order("AAPL", 1)})[0].quantity, 5.0);

        // Another symbol's price says nothing about this order.
        QVERIFY(c[0].in_payload);
        c = wf_gate::size_checks(payload, QJsonArray{order("MSFT", 500)});
        QCOMPARE(c[0].quantity, 500.0);
        QCOMPARE(c[0].price, 0.0);
        QVERIFY(!c[0].in_payload);
        QCOMPARE(wf_gate::size_checks(payload, QJsonArray{order("MSFT", 500, 400.0)})[0].price, 400.0);

        // Spellings of one instrument.
        const QJsonObject nse{{"symbol", "RELIANCE.NS"}, {"price", 1300.0}};
        for (const char* s : {"RELIANCE", "NSE:RELIANCE-EQ", "reliance"})
            QCOMPARE(wf_gate::size_checks(nse, QJsonArray{order(s, 10)})[0].price, 1300.0);
        QCOMPARE(wf_gate::size_checks({{"symbol", "BRK-B"}, {"price", 480.0}}, QJsonArray{order("BRK.B", 1)})[0].price,
                 480.0);
        QCOMPARE(wf_gate::size_checks({{"symbol", "BRK-A"}, {"price", 7e5}}, QJsonArray{order("BRK.B", 1)})[0].price,
                 0.0);

        // A buy limit caps what is paid; a sell limit is only the least it can fetch.
        QCOMPARE(wf_gate::size_checks(payload, QJsonArray{order("AAPL", 5, 150.0)})[0].price, 150.0);
        QCOMPARE(wf_gate::size_checks(payload, QJsonArray{order("AAPL", 5, 150.0, "sell")})[0].price, 200.0);

        // Where the order goes: what its price is counted in when the payload is about something else.
        QJsonObject on_nse = order("TCS", 10);
        on_nse["exchange"] = "NSE";
        c = wf_gate::size_checks(payload, QJsonArray{on_nse});
        QCOMPARE(c[0].exchange, QString("NSE"));
        QCOMPARE(c[0].symbol, QString("TCS"));

        // A payload without a symbol is about whatever is being traded; garbage numbers are not numbers.
        QCOMPARE(wf_gate::size_checks({{"price", 9.0}}, QJsonArray{order("X", 3)})[0].price, 9.0);
        QVERIFY(wf_gate::size_checks({{"price", 9.0}}, QJsonArray{order("X", 3)})[0].in_payload);
        QCOMPARE(wf_gate::size_checks({{"price", -9.0}, {"quantity", "5"}}, {})[0].quantity, 0.0);
    }

    // ── Wiring the editor warns about ───────────────────────────────────────────────────────────
    void wiring_clean() {
        Builder b;
        b.node("market.get_quote", "Quote");
        b.node("safety.risk_check", "Risk Check");
        b.node("control.if_else", "Dip?");
        b.order("Buy", "AAPL", 10);
        b.edge("Quote", "output_main", "Risk Check");
        b.edge("Quote", "output_main", "Buy"); // a parallel input: the run-time rule holds the order back
        b.edge("Risk Check", "output_pass", "Dip?");
        b.edge("Dip?", "output_true", "Buy");
        QCOMPARE(messages(b), QStringList());
    }

    void wiring_both_outputs_without_merge() {
        Builder b;
        b.node("control.if_else", "Dip?");
        b.node("core.set", "A");
        b.node("core.set", "B");
        b.order("Buy", "AAPL", 10);
        b.edge("Dip?", "output_true", "A");
        b.edge("Dip?", "output_false", "B");
        b.edge("A", "output_main", "Buy");
        b.edge("B", "output_main", "Buy");
        const QStringList m = messages(b);
        QCOMPARE(m.size(), 1);
        QVERIFY2(m[0].startsWith("Buy: Will not run: it needs two different outputs of 'Dip?'"), qPrintable(m[0]));

        // The same through a Merge is fine.
        Builder ok_wf = b;
        ok_wf.wf.nodes.insert(3, NodeDef{"M", "control.merge", "M", 1, 0, 0, {}, {}, false, false, false, 1});
        ok_wf.wf.edges[2].target_node = "M";
        ok_wf.wf.edges[3].target_node = "M";
        ok_wf.edge("M", "output_main", "Buy");
        QCOMPARE(messages(ok_wf), QStringList());
    }

    void wiring_merge_goes_around_a_gate() {
        Builder b;
        b.node("market.get_quote", "Quote");
        b.node("safety.risk_check", "Risk Check");
        b.node("control.merge", "Merge");
        b.order("Buy", "AAPL", 10);
        b.edge("Quote", "output_main", "Risk Check");
        b.edge("Quote", "output_main", "Merge", "input_0");
        b.edge("Risk Check", "output_pass", "Merge", "input_1");
        b.edge("Merge", "output_main", "Buy");
        const QStringList m = messages(b);
        QCOMPARE(m.size(), 1);
        QVERIFY2(m[0].startsWith("Buy: 'Risk Check' cannot stop it"), qPrintable(m[0]));
    }

    void wiring_each_branch_has_its_own_gate() {
        // If/Else splits, each branch passes its own check, Merge joins: nothing goes around.
        Builder b;
        b.node("control.if_else", "Dip?");
        b.node("safety.risk_check", "Check A");
        b.node("safety.risk_check", "Check B");
        b.node("control.merge", "Merge");
        b.order("Buy", "AAPL", 10);
        b.edge("Dip?", "output_true", "Check A");
        b.edge("Dip?", "output_false", "Check B");
        b.edge("Check A", "output_pass", "Merge", "input_0");
        b.edge("Check B", "output_pass", "Merge", "input_1");
        b.edge("Merge", "output_main", "Buy");
        QCOMPARE(messages(b), QStringList());

        // Two checks side by side into one Merge: either one is enough, so neither can stop it.
        b.wf.edges[0].source_node = "Start";
        b.wf.edges[1].source_node = "Start";
        b.wf.edges[0].source_port = b.wf.edges[1].source_port = "output_main";
        b.wf.nodes[0].id = b.wf.nodes[0].name = "Start";
        b.wf.nodes[0].type = "trigger.manual";
        QCOMPARE(messages(b).size(), 2);
    }

    void wiring_disabled_gate_and_failed_output() {
        Builder b;
        b.node("market.get_quote", "Quote");
        b.node("safety.risk_check", "Risk Check", {}, true);
        b.order("Buy", "AAPL", 10);
        b.edge("Quote", "output_main", "Risk Check");
        b.edge("Risk Check", "output_pass", "Buy");
        QStringList m = messages(b);
        QCOMPARE(m.size(), 1);
        QVERIFY2(m[0].contains("Will not run: 'Risk Check' in front of it is disabled"), qPrintable(m[0]));

        Builder wrong;
        wrong.node("safety.risk_check", "Risk Check");
        wrong.order("Buy", "AAPL", 10);
        wrong.node("trading.close_all", "Flatten");
        wrong.edge("Risk Check", "output_fail", "Buy");
        wrong.edge("Risk Check", "output_fail", "Flatten"); // a protective exit belongs there
        m = messages(wrong);
        QCOMPARE(m.size(), 1);
        QVERIFY2(m[0].startsWith("Buy: It runs when 'Risk Check' does NOT pass"), qPrintable(m[0]));
    }

    void wiring_of_a_partial_run() {
        Builder b;
        b.node("market.get_quote", "Quote");
        b.node("safety.risk_check", "Risk Check");
        b.node("core.set", "Set");
        b.order("Buy", "AAPL", 10);
        b.edge("Quote", "output_main", "Risk Check");
        b.edge("Risk Check", "output_pass", "Set");
        b.edge("Set", "output_main", "Buy");
        QCOMPARE(messages(b), QStringList());
        const QStringList m = messages(b, {"Set", "Buy"});
        QCOMPARE(m.size(), 1);
        QVERIFY2(m[0].contains("'Risk Check' in front of it is not part of this run"), qPrintable(m[0]));

        Builder plain;
        plain.node("market.get_quote", "Quote");
        plain.order("Buy", "AAPL", 10);
        plain.edge("Quote", "output_main", "Buy");
        QCOMPARE(messages(plain, {"Buy"}), QStringList());
    }

    void wiring_survives_cycles_and_many_merges() {
        Builder loop;
        loop.node("core.set", "A");
        loop.node("core.set", "B");
        loop.order("Buy", "AAPL", 10);
        loop.edge("A", "output_main", "B");
        loop.edge("B", "output_main", "A");
        loop.edge("B", "output_main", "Buy");
        QCOMPARE(messages(loop), QStringList()); // the cycle itself is reported elsewhere

        // 2^20 ways through a ladder of If/Else + Merge: given up on, not enumerated.
        Builder ladder;
        QString prev = ladder.node("trigger.manual", "Start");
        for (int i = 0; i < 20; ++i) {
            const QString gate = ladder.node("control.if_else", QString("G%1").arg(i));
            const QString merge = ladder.node("control.merge", QString("M%1").arg(i));
            ladder.edge(prev, "output_main", gate);
            ladder.edge(gate, "output_true", merge, "input_0");
            ladder.edge(gate, "output_false", merge, "input_1");
            prev = merge;
        }
        ladder.order("Buy", "AAPL", 10);
        ladder.edge(prev, "output_main", "Buy");
        QCOMPARE(messages(ladder), QStringList());
    }
};

QTEST_APPLESS_MAIN(TstWorkflowGate)
#include "tst_workflow_gate.moc"
