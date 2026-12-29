// WorkflowExecutor end to end with scripted nodes: an order node must not run when a gate wired into
// it failed, was skipped, is disabled or was left out of the run — whatever else feeds it.
// NodeRegistry and AuditLogger are replaced below (the real ones pull in every service of the app).

#include "services/workflow/AuditLogger.h"
#include "services/workflow/NodeRegistry.h"
#include "services/workflow/WorkflowExecutor.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QTest>

namespace fincept::workflow {

// ── Stand-ins ───────────────────────────────────────────────────────────────────────────────────

NodeRegistry::NodeRegistry() = default;
NodeRegistry& NodeRegistry::instance() {
    static NodeRegistry r;
    return r;
}
void NodeRegistry::register_type(NodeTypeDef def) {
    const QString id = def.type_id;
    registry_.insert(id, std::move(def));
}
const NodeTypeDef* NodeRegistry::find(const QString& type_id) const {
    const auto it = registry_.constFind(type_id);
    return it == registry_.constEnd() ? nullptr : &it.value();
}

static QStringList g_audit;
AuditLogger::AuditLogger() : QObject(nullptr) {}
AuditLogger& AuditLogger::instance() {
    static AuditLogger a;
    return a;
}
void AuditLogger::log(AuditAction action, const QString&, const QString& node_id, const QString&,
                      const QString& details, const QJsonObject&, bool) {
    if (action == AuditAction::RiskCheckFailed)
        g_audit << node_id + ": " + details;
}

} // namespace fincept::workflow

using namespace fincept::workflow;

class TstWorkflowExecutor : public QObject {
    Q_OBJECT

    QStringList ran_;                    // node names in the order their execute function was called
    QHash<QString, QJsonObject> params_; // ... with these parameters
    QHash<QString, QVector<QJsonValue>> inputs_;
    QHash<QString, NodeExecutionResult> results_; // node id -> its result

    /// Every type runs the same script: parameter "out" is the output, "error" makes it fail.
    void add_type(const QString& type) {
        NodeTypeDef def;
        def.type_id = type;
        def.inputs = {{"input_0", "In"}, {"input_1", "In 2"}};
        def.execute = [this](const QJsonObject& params, const QVector<QJsonValue>& inputs,
                             std::function<void(bool, QJsonValue, QString)> cb) {
            const QString name = params.value("name").toString();
            ran_ << name;
            params_.insert(name, params);
            inputs_.insert(name, inputs);
            const QString error = params.value("error").toString();
            if (!error.isEmpty() && ran_.count(name) <= params.value("failures").toInt(1000))
                cb(false, {}, error);
            else
                cb(true, params.contains("out") ? params.value("out") : (inputs.isEmpty() ? QJsonValue() : inputs[0]),
                   {});
        };
        NodeRegistry::instance().register_type(std::move(def));
    }

    static NodeDef node(const QString& type, const QString& name, QJsonObject params = {}) {
        NodeDef nd;
        nd.id = nd.name = name;
        nd.type = type;
        params.insert("name", name);
        nd.parameters = params;
        return nd;
    }
    static EdgeDef edge(const QString& from, const QString& port, const QString& to,
                        const QString& to_port = "input_0") {
        EdgeDef e;
        e.id = from + port + to;
        e.source_node = from;
        e.source_port = port;
        e.target_node = to;
        e.target_port = to_port;
        return e;
    }

    WorkflowExecutionResult run(const WorkflowDef& wf, const QString& from = {}) {
        ran_.clear();
        params_.clear();
        inputs_.clear();
        results_.clear();
        g_audit.clear();
        WorkflowExecutor ex;
        bool done = false;
        WorkflowExecutionResult result;
        connect(&ex, &WorkflowExecutor::node_completed, this,
                [this](const QString& id, const NodeExecutionResult& r) { results_.insert(id, r); });
        connect(&ex, &WorkflowExecutor::execution_finished, this, [&](const WorkflowExecutionResult& r) {
            result = r;
            done = true;
        });
        if (from.isEmpty())
            ex.execute(wf);
        else
            ex.execute_from(wf, from);
        [&] { QTRY_VERIFY(done); }();
        return result;
    }

    QString reason(const QString& id) const { return results_.value(id).output.toObject().value("reason").toString(); }

    /// Quote -> Risk Check -> [Pass] Buy, and the quote straight into Buy as well.
    static WorkflowDef quote_and_check(const QJsonObject& check) {
        WorkflowDef wf;
        wf.id = "wf";
        wf.nodes = {node("market.get_quote", "Quote", {{"out", QJsonObject{{"price", 10.0}}}}),
                    node("safety.risk_check", "Check", check),
                    node("trading.place_order", "Buy", {{"symbol", "AAPL"}, {"quantity", 500}, {"side", "buy"}}),
                    node("notify.slack", "Told")};
        wf.edges = {edge("Quote", "output_main", "Check"), edge("Quote", "output_main", "Buy"),
                    edge("Check", "output_pass", "Buy"), edge("Buy", "output_main", "Told")};
        return wf;
    }
    static QJsonObject passes() { return {{"out", QJsonObject{{"_branch", "true"}, {"price", 10.0}}}}; }
    static QJsonObject refuses() {
        return {{"out", QJsonObject{{"_branch", "false"}, {"risk_failures", QJsonArray{"too big"}}}}};
    }

  private slots:
    void initTestCase() {
        for (const char* t :
             {"trigger.manual", "trigger.price_alert", "market.get_quote", "core.set", "control.if_else",
              "control.merge", "control.split", "control.switch", "control.error_handler", "transform.filter",
              "safety.risk_check", "trading.place_order", "notify.slack"})
            add_type(t);
    }

    void order_runs_when_the_gate_passes() {
        QVERIFY(run(quote_and_check(passes())).success);
        QCOMPARE(ran_, (QStringList{"Quote", "Check", "Buy", "Told"}));
        QCOMPARE(params_.value("Buy").value("mode").toString(), QString("paper"));
        // The gate is told what the order node will send, not only what the payload says.
        const QJsonArray orders = params_.value("Check").value("_orders").toArray();
        QCOMPARE(orders.size(), 1);
        QCOMPARE(orders[0].toObject().value("quantity").toDouble(), 500.0);
        // Routing marks do not travel on.
        QVERIFY(!inputs_.value("Buy").at(1).toObject().contains("_branch"));
        QVERIFY(g_audit.isEmpty());
    }

    void order_is_held_back_when_the_gate_refuses() {
        QVERIFY(run(quote_and_check(refuses())).success); // a gate doing its job is not a failed run
        QCOMPARE(ran_, (QStringList{"Quote", "Check"}));
        QCOMPARE(reason("Buy"), QString("'Check' did not pass: too big"));
        QVERIFY(results_.value("Buy").output.toObject().value("_blocked").toBool());
        QVERIFY(results_.value("Told").output.toObject().value("_skipped").toBool()); // nothing to tell
        QCOMPARE(g_audit, (QStringList{"Buy: Not run: 'Check' did not pass: too big"}));
    }

    void order_is_held_back_when_the_gate_errors_and_the_run_continues() {
        WorkflowDef wf = quote_and_check({{"error", "no portfolio value"}});
        wf.nodes[1].continue_on_fail = true;
        QVERIFY(!run(wf).success);
        QCOMPARE(ran_, (QStringList{"Quote", "Check"}));
        QCOMPARE(reason("Buy"), QString("'Check' failed: no portfolio value"));
    }

    void a_retry_that_passes_lets_the_order_through() {
        WorkflowDef wf = quote_and_check(passes());
        wf.nodes[1].parameters.insert("error", "timeout");
        wf.nodes[1].parameters.insert("failures", 1);
        wf.nodes[1].retry_on_fail = true;
        wf.nodes[1].max_tries = 2;
        QVERIFY(run(wf).success);
        QCOMPARE(ran_, (QStringList{"Quote", "Check", "Check", "Buy", "Told"}));
    }

    void an_order_is_never_retried() {
        WorkflowDef wf = quote_and_check(passes());
        wf.nodes[2].parameters.insert("error", "timeout");
        wf.nodes[2].retry_on_fail = true;
        wf.nodes[2].max_tries = 5;
        QVERIFY(!run(wf).success);
        QCOMPARE(ran_.count("Buy"), 1);
    }

    void a_node_in_between_does_not_launder_the_block() {
        WorkflowDef wf = quote_and_check(refuses());
        wf.nodes.append(node("core.set", "Set"));
        wf.edges = {edge("Quote", "output_main", "Check"), edge("Quote", "output_main", "Set"),
                    edge("Check", "output_pass", "Set"), edge("Set", "output_main", "Buy")};
        run(wf);
        QVERIFY(ran_.contains("Set")); // moves no money: runs on the quote, as before
        QVERIFY(!ran_.contains("Buy"));
        QCOMPARE(reason("Buy"), QString("'Check' did not pass: too big"));
    }

    void merge_lets_either_branch_through() {
        WorkflowDef wf;
        wf.nodes = {node("trigger.manual", "Start", {{"out", QJsonObject{{"v", 1}}}}),
                    node("control.if_else", "Dip?", {{"out", QJsonObject{{"_branch", "false"}}}}),
                    node("core.set", "A"),
                    node("core.set", "B"),
                    node("control.merge", "Merge"),
                    node("trading.place_order", "Buy")};
        wf.edges = {edge("Start", "output_main", "Dip?"),
                    edge("Dip?", "output_true", "A"),
                    edge("Dip?", "output_false", "B"),
                    edge("A", "output_main", "Merge", "input_0"),
                    edge("B", "output_main", "Merge", "input_1"),
                    edge("Merge", "output_main", "Buy")};
        QVERIFY(run(wf).success);
        QVERIFY(!ran_.contains("A"));
        QVERIFY(ran_.contains("Buy"));

        // Both branches straight into the order: one of them never comes, so it cannot run.
        wf.edges[3].target_node = wf.edges[4].target_node = "Buy";
        wf.edges.removeLast();
        run(wf);
        QVERIFY(!ran_.contains("Buy"));
        QCOMPARE(reason("Buy"), QString("'Dip?' took its other output"));
    }

    void disabled_gate_runs_no_order_on_either_output() {
        WorkflowDef wf;
        wf.nodes = {node("market.get_quote", "Quote", {{"out", QJsonObject{{"price", 10.0}}}}),
                    node("control.if_else", "Dip?"), node("trading.place_order", "Buy"),
                    node("trading.place_order", "Sell"), node("notify.slack", "Told")};
        wf.nodes[1].disabled = true;
        wf.edges = {edge("Quote", "output_main", "Dip?"), edge("Dip?", "output_true", "Buy"),
                    edge("Dip?", "output_false", "Sell"), edge("Dip?", "output_true", "Told")};
        QVERIFY(run(wf).success);
        QCOMPARE(ran_, (QStringList{"Quote", "Told"})); // a message still passes through a disabled node
        QVERIFY(reason("Buy").contains("disabled"));
        QVERIFY(reason("Sell").contains("disabled"));
    }

    void run_from_here_does_not_skip_the_gate() {
        const WorkflowDef wf = quote_and_check(passes());
        run(wf, "Buy");
        QCOMPARE(ran_, QStringList());
        QVERIFY(reason("Buy").contains("'Check' in front of it is not part of this run"));
        // Starting at the gate includes it.
        run(wf, "Check");
        QCOMPARE(ran_, (QStringList{"Check", "Buy", "Told"}));
    }

    void unmet_trigger_beside_a_met_one() {
        WorkflowDef wf;
        wf.nodes = {
            node("trigger.price_alert", "Alert", {{"out", QJsonObject{{"_skipped", true}, {"reason", "below 200"}}}}),
            node("trigger.manual", "Start", {{"out", QJsonObject{{"v", 1}}}}), node("trading.place_order", "Buy")};
        wf.edges = {edge("Alert", "output_main", "Buy"), edge("Start", "output_main", "Buy", "input_1")};
        run(wf);
        QVERIFY(!ran_.contains("Buy"));
        QCOMPARE(reason("Buy"), QString("'Alert' was not triggered: below 200"));
        wf.nodes[0].disabled = true; // switched off, it has no say
        run(wf);
        QCOMPARE(ran_, (QStringList{"Start", "Buy"}));
    }

    void empty_filter_result() {
        WorkflowDef wf;
        wf.nodes = {node("market.get_quote", "Quotes", {{"out", QJsonArray{1, 2}}}),
                    node("transform.filter", "Cheap", {{"out", QJsonArray{}}}), node("trading.place_order", "Buy"),
                    node("notify.slack", "Told")};
        wf.edges = {edge("Quotes", "output_main", "Cheap"), edge("Cheap", "output_main", "Buy"),
                    edge("Cheap", "output_main", "Told")};
        run(wf);
        QCOMPARE(ran_, (QStringList{"Quotes", "Cheap", "Told"}));
        QCOMPARE(inputs_.value("Told"), (QVector<QJsonValue>{QJsonArray{}})); // "none" is worth reporting
        QCOMPARE(reason("Buy"), QString("'Cheap' let nothing through"));
    }

    void switch_mark_does_not_route_a_split_behind_it() {
        WorkflowDef wf;
        wf.nodes = {node("control.switch", "Switch", {{"out", QJsonObject{{"_route", 1}, {"v", 7}}}}),
                    node("control.split", "Split"), node("core.set", "One"), node("core.set", "Two")};
        wf.edges = {edge("Switch", "output_1", "Split"), edge("Split", "output_0", "One"),
                    edge("Split", "output_1", "Two")};
        QVERIFY(run(wf).success);
        QVERIFY(ran_.contains("One")); // was filtered out by the Switch's mark
        QVERIFY(ran_.contains("Two"));
    }

    void error_handler_gets_the_failure() {
        WorkflowDef wf = quote_and_check(passes());
        wf.nodes[2].parameters.insert("error", "rejected");
        wf.nodes.append(node("control.error_handler", "Catch", {{"out", QJsonObject{{"_branch", "false"}}}}));
        wf.nodes.append(node("trading.place_order", "Fallback"));
        wf.edges.append(edge("Buy", "output_main", "Catch"));
        wf.edges.append(edge("Catch", "output_error", "Fallback"));
        run(wf);
        QVERIFY(ran_.contains("Fallback"));
        QCOMPARE(inputs_.value("Catch").at(0).toObject().value("error").toString(), QString("rejected"));
    }

    void a_workflow_must_not_run_inside_itself() {
        // Main runs Helper twice, side by side; Helper asks which workflows it is part of.
        QStringList seen;
        NodeTypeDef sub;
        sub.type_id = "control.execute_workflow";
        sub.outputs = {{"output_main", "Main", PortDirection::Output}};
        sub.execute = [&seen](const QJsonObject&, const QVector<QJsonValue>&,
                              std::function<void(bool, QJsonValue, QString)> cb) {
            const WorkflowExecutor* parent = WorkflowExecutor::launching_executor();
            for (const char* id : {"main", "helper", "other"}) {
                if (parent->is_within(id))
                    seen << id;
            }
            seen << "|";
            if (parent->is_within("helper")) { // the innermost level
                cb(true, {}, {});
                return;
            }
            WorkflowDef helper;
            helper.id = "helper";
            helper.nodes = {node("control.execute_workflow", "Again")};
            auto* ex = new WorkflowExecutor();
            connect(ex, &WorkflowExecutor::execution_finished, ex, [ex, cb](const WorkflowExecutionResult& r) {
                cb(r.success, {}, r.error);
                ex->deleteLater();
            });
            ex->execute(helper);
        };
        NodeRegistry::instance().register_type(sub);

        WorkflowDef main;
        main.id = "main";
        main.nodes = {node("control.execute_workflow", "First"), node("control.execute_workflow", "Second")};
        QVERIFY(run(main).success);
        QCOMPARE(seen.count("helper"), 2);
        QCOMPARE(seen.count("main"), 4); // both levels, both times
        QVERIFY(!seen.contains("other"));
        QCOMPARE(seen.first(), QString("main")); // the outer level is not inside Helper ...
        QCOMPARE(seen.at(1), QString("|"));
    }
};

QTEST_GUILESS_MAIN(TstWorkflowExecutor)
#include "tst_workflow_executor.moc"
