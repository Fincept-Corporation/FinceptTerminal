// tst_agent_budget_text.cpp
//
// How a local agentic task's budget reads (LocalAgentPort.h), and that a run's token count takes
// in the final answer (LocalAgenticExecutor). The snapshots are what
// scripts/agents/finagent_core/agentic/budget.py sends: dollars that are not known must never
// read as "$0.00 of $5.00".
//
// (The test class is declared before any raw string literal: moc can miss a Q_OBJECT class that
// follows one. No raw string is passed to a macro.)

#include "services/agent_tasks/LocalAgentPort.h"
#include "services/agent_tasks/LocalAgenticExecutor.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QObject>
#include <QTest>

#include <memory>
#include <utility>

class TstAgentBudgetText : public QObject {
    Q_OBJECT

  private slots:
    void known_cost();
    void unknown_cost_is_not_zero();
    void partly_known_cost_is_a_lower_bound();
    void an_older_snapshot_without_the_flag();
    void budget_stop_by_cost();
    void the_final_answer_counts_in_the_run();
};

using namespace fincept::agent_tasks;

// The app's default constructor (LocalAgentEngine.cpp: AgentService) — moc refers to it.
namespace fincept::agent_tasks {
LocalAgenticExecutor::LocalAgenticExecutor(QObject* parent) : LocalAgenticExecutor(nullptr, parent) {}
} // namespace fincept::agent_tasks

static QJsonObject tabt_budget(const char* json) {
    return QJsonDocument::fromJson(QByteArray(json)).object();
}

void TstAgentBudgetText::known_cost() {
    const QString used =
        local_agent_cost_text(tabt_budget(R"({"cost_used":0.1234,"cost_known":true,"max_cost_usd":5})"));
    QCOMPARE(used, QStringLiteral("$0.12/$5.00"));
    // A model on the user's own computer costs nothing, and that is known.
    const QString local =
        local_agent_cost_text(tabt_budget(R"({"cost_used":0,"cost_known":true,"max_cost_usd":12.5})"));
    QCOMPARE(local, QStringLiteral("$0.00/$12.50"));
}

void TstAgentBudgetText::unknown_cost_is_not_zero() {
    const QString text = local_agent_cost_text(tabt_budget(R"({"cost_used":0,"cost_known":false,"max_cost_usd":5})"));
    QVERIFY(!text.contains(QLatin1Char('$')));
    QCOMPARE(text, QStringLiteral("cost not known"));
}

void TstAgentBudgetText::partly_known_cost_is_a_lower_bound() {
    const QString text = local_agent_cost_text(tabt_budget(R"({"cost_used":0.4,"cost_known":false,"max_cost_usd":5})"));
    QCOMPARE(text, QStringLiteral("at least $0.40/$5.00"));
}

void TstAgentBudgetText::an_older_snapshot_without_the_flag() {
    const QString text = local_agent_cost_text(tabt_budget(R"({"cost_used":1,"max_cost_usd":5})"));
    QCOMPARE(text, QStringLiteral("$1.00/$5.00"));
}

void TstAgentBudgetText::budget_stop_by_cost() {
    const QString text = local_agent_budget_text(
        QStringLiteral("cost"), tabt_budget(R"({"cost_used":5.017,"cost_known":true,"max_cost_usd":5})"));
    QVERIFY(text.contains(QStringLiteral("$5.02 of $5.00")));
}

/// The engine as far as the token count needs it: it hands the executor its events.
class TabtEngine final : public ILocalAgentEngine {
  public:
    void set_listener(ILocalAgentListener* l) override { listener = l; }
    LocalAgentReadiness readiness() const override { return {}; }
    QString start_task(const QString&, const QJsonObject&) override { return QStringLiteral("req-1"); }
    QString resume_task(const QString&, const QJsonObject&) override { return {}; }
    QString reply_to_question(const QString&, const QString&, const QJsonObject&) override { return {}; }
    void pause_task(const QString&) override {}
    void cancel_task(const QString&) override {}
    const TaskRun* find_run(const QString&) const override { return nullptr; }
    QVector<RunStep> run_steps(const QString&) const override { return {}; }
    void log_info(const QString&) override {}

    void send(const char* json) {
        QJsonObject e = tabt_budget(json);
        e["task_id"] = QStringLiteral("t1");
        e["request_id"] = QStringLiteral("req-1");
        listener->local_agent_event(QStringLiteral("t1"), e);
    }

    ILocalAgentListener* listener = nullptr;
};

void TstAgentBudgetText::the_final_answer_counts_in_the_run() {
    auto engine = std::make_unique<TabtEngine>();
    TabtEngine* agent = engine.get();
    LocalAgenticExecutor executor(std::move(engine));
    int tokens = 0;
    int completed = 0;
    connect(&executor, &IRunExecutor::usage, this, [&tokens](const QString&, double, int n) { tokens += n; });
    connect(&executor, &IRunExecutor::finished, this,
            [&completed](const QString&, RunStatus status) { completed += status == RunStatus::Completed; });

    TaskRun run;
    run.id = QStringLiteral("loc-1");
    run.prompt = QStringLiteral("Review AAPL");
    executor.start(run, {});
    agent->send(R"({"kind":"task_started"})");
    agent->send(R"({"kind":"plan_ready","plan":{"steps":[{"name":"Look up","config":{"query":"look up"}}]}})");
    agent->send(R"({"kind":"step_end","step_index":0,"result":{"response":"Done."},"budget":{"tokens_used":900}})");
    QCOMPARE(tokens, 900);
    agent->send(R"({"kind":"done","final":"Hold.","steps_completed":1,"budget":{"tokens_used":1500}})");
    QCOMPARE(tokens, 1500);
    QCOMPARE(completed, 1);
}

QTEST_GUILESS_MAIN(TstAgentBudgetText)
#include "tst_agent_budget_text.moc"
