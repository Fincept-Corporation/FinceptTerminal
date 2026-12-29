// A cloud message costs credits each time the server takes it, and the server cannot tell a repeat
// from a new message. Under test: a resumed run never sends a message the server may still be
// answering, a gateway's error page is not taken for the server's refusal, and a turn whose bill
// never arrived still counts against the run's credit budget.
//
// The real CloudTurnDriver, CloudTurnExecutor and CloudPlanExecutor run here;
// tests/cloud_turn_stubs shadows the chat service, the network client and the run service.
#include "screens/chat_mode/ChatModeService.h"
#include "services/agent_tasks/CloudAgentClient.h"
#include "services/agent_tasks/CloudPlanExecutor.h"
#include "services/agent_tasks/CloudStoredTurn.h"
#include "services/agent_tasks/CloudTurnDriver.h"
#include "services/agent_tasks/CloudTurnExecutor.h"

#include <QDateTime>
#include <QPointer>
#include <QTest>
#include <QTimeZone>

#include <memory>

using namespace fincept::agent_tasks;
using fincept::chat_mode::ChatMessage;
using fincept::chat_mode::ChatModeService;

namespace {

constexpr qint64 kMinute = 60 * 1000;

ChatMessage message(const char* role, const QString& text, qint64 stored_ms = 0) {
    ChatMessage m;
    m.uuid = QStringLiteral("m-") + text.left(8);
    m.role = QString::fromLatin1(role);
    m.content = text;
    if (stored_ms > 0) // as the server writes it: UTC, microseconds, no offset
        m.created_at = QDateTime::fromMSecsSinceEpoch(stored_ms, QTimeZone::utc())
                           .toString(QStringLiteral("yyyy-MM-ddTHH:mm:ss.zzz")) +
                       QStringLiteral("000");
    return m;
}

struct Listener final : ICloudTurnListener {
    QVector<RunEvent> events;
    QVector<CloudTurnOutcome> outcomes;

    void cloud_turn_event(const QString&, const RunEvent& e) override { events.append(e); }
    void cloud_turn_text(const QString&, int, const QString&) override {}
    void cloud_turn_usage(const QString&, double, int) override {}
    void cloud_turn_outcome(const QString&, const CloudTurnOutcome& o) override { outcomes.append(o); }
    void cloud_turn_closed(const QString&) override {}

    int unbilled() const {
        int n = 0;
        for (const RunEvent& e : events)
            n += e.kind == RunEventKind::Usage && e.data.value("credits_unreported").toBool() ? 1 : 0;
        return n;
    }
    bool says(const char* text) const {
        for (const RunEvent& e : events)
            if (e.title.contains(QLatin1String(text)) || e.body.contains(QLatin1String(text)))
                return true;
        return false;
    }
};

// ── A backend whose turns the test plays ─────────────────────────────────────

struct PlayedTurn final : QObject, ICloudTurn {
    PlayedTurn(ICloudTurnListener* l, const QString& id, QObject* parent) : QObject(parent), listener(l), run_id(id) {}
    void start(const CloudTurnRequest& r) override { request = r; }
    void detach() override {}
    void release() override { released = true; }
    bool recovering() const override { return false; }
    bool is_open() const override { return false; }

    void unbilled(bool resending) {
        RunEvent e;
        e.kind = RunEventKind::Usage;
        e.data = {{"turn_end", true}, {"credits_unreported", true}};
        if (resending)
            e.data["resending"] = true;
        listener->cloud_turn_event(run_id, e);
    }
    void answer(const QString& text, double credits) {
        if (credits > 0)
            listener->cloud_turn_usage(run_id, credits, 0);
        CloudTurnOutcome o;
        o.kind = CloudTurnOutcome::Kind::Answered;
        o.text = text;
        o.adopted = credits <= 0;
        listener->cloud_turn_outcome(run_id, o);
    }

    ICloudTurnListener* listener;
    QString run_id;
    CloudTurnRequest request;
    bool released = false;
};

struct PlayedBackend final : ICloudBackend {
    QVector<PlayedTurn*> turns; // children of the executor
    ICloudTurn* create_turn(ICloudTurnListener* l, const QString& id, QObject* parent) override {
        turns.append(new PlayedTurn(l, id, parent));
        return turns.last();
    }
    void create_session(QObject*, std::function<void(bool, QString, QString)>) override {}
    const TaskRun* find_run(const QString&) const override { return nullptr; }
    QVector<RunStep> run_steps(const QString&) const override { return {}; }
    void log_info(const QString&) override {}
};

/// An interrupted two-step run whose first step was on its way when the terminal closed.
struct ResumedPlan {
    PlayedBackend* backend = new PlayedBackend;
    CloudPlanExecutor ex{std::unique_ptr<ICloudBackend>(backend)};
    QVector<RunStatus> ended;

    ResumedPlan(double max_credits, double spent, int unreported) {
        QObject::connect(&ex, &IRunExecutor::finished, &ex,
                         [this](const QString&, RunStatus s, const QString&, const QString&) { ended.append(s); });
        TaskRun run;
        run.id = QStringLiteral("run-1");
        run.prompt = QStringLiteral("Review AAPL");
        run.engine = QString::fromLatin1(kEngineCloud);
        run.plan_first = true;
        run.session_uuid = QStringLiteral("sess-1");
        run.budget.max_credits = max_credits;
        run.credits_spent = spent;
        run.credits_unreported = unreported;
        run.resume_after_restart = true;
        QVector<RunStep> steps(2);
        for (int i = 0; i < 2; ++i) {
            steps[i].idx = i;
            steps[i].title = QStringLiteral("S%1").arg(i + 1);
            steps[i].instruction = QStringLiteral("do %1").arg(i + 1);
        }
        steps[0].attempts = 1;
        ex.start(run, steps);
        QCoreApplication::processEvents();
    }
};

} // namespace

class TstCloudTurnResume : public QObject {
    Q_OBJECT

  private slots:
    void init();

    // ── CloudStoredTurn.h ──
    void finds_the_message_and_its_answer();
    void reads_the_servers_times_data();
    void reads_the_servers_times();
    void when_a_message_may_go_out();
    void whose_error_it_was();

    // ── CloudTurnDriver ──
    void resume_waits_for_the_first_answer();
    void resume_adopts_a_stored_answer();
    void resume_sends_what_never_arrived();
    void resume_sends_again_once_the_server_is_done();
    void resume_stopped_while_waiting();
    void gateway_error_is_looked_up();
    void gateway_error_before_delivery();
    void servers_own_refusal_ends_at_once();

    // ── CloudTurnExecutor ──
    void a_single_reply_keeps_to_its_credit_limit();

    // ── CloudPlanExecutor ──
    void unreported_turns_count_in_the_budget();
    void sending_again_needs_the_budget();
    void an_answer_already_paid_for_is_kept();

  private:
    CloudTurnRequest request(bool resumed) const {
        CloudTurnRequest r;
        r.session_uuid = QStringLiteral("sess-1");
        r.text = text_;
        r.check_stored_first = resumed;
        return r;
    }
    QVector<ChatMessage>& conversation() { return ChatModeService::instance().conversation; }

    const QString text_ = QStringLiteral("Compare AAPL and MSFT");
};

void TstCloudTurnResume::init() {
    conversation().clear();
    ChatModeService::instance().lookups = 0;
    CloudAgentClient::sent.clear();
}

void TstCloudTurnResume::finds_the_message_and_its_answer() {
    QVector<ChatMessage> c;
    CloudStoredTurn t = find_stored_turn(c, text_);
    QVERIFY(!t.arrived);
    QCOMPARE(t.answer, -1);

    c << message("user", QStringLiteral("  Compare AAPL and MSFT\n"), 5000);
    t = find_stored_turn(c, text_);
    QVERIFY(t.arrived);
    QCOMPARE(t.arrived_ms, 5000);
    QCOMPARE(t.answer, -1);

    // A trade decision is recorded as a message of its own; it answers nothing.
    ChatMessage decision = message("assistant", QStringLiteral("Trade rejected"));
    decision.metadata.insert("proposal_decision", QJsonObject{{"status", "rejected"}});
    c << decision;
    QCOMPARE(find_stored_turn(c, text_).answer, -1);
    c << message("assistant", QStringLiteral("AAPL is larger."));
    QCOMPARE(find_stored_turn(c, text_).answer, 2);

    // Asked again later: the newer message counts, and it has no answer yet.
    c << message("user", text_, 9000);
    t = find_stored_turn(c, text_);
    QCOMPARE(t.answer, -1);
    QCOMPARE(t.arrived_ms, 9000);
    QVERIFY(!find_stored_turn(c, QStringLiteral("Something else")).arrived);
}

void TstCloudTurnResume::reads_the_servers_times_data() {
    QTest::addColumn<QString>("text");
    QTest::addColumn<qint64>("ms");
    const qint64 at = QDateTime(QDate(2026, 12, 28), QTime(9, 41, 0, 250), QTimeZone::utc()).toMSecsSinceEpoch();
    QTest::newRow("python isoformat") << "2026-12-28T09:41:00.250000" << at;
    QTest::newRow("milliseconds") << "2026-12-28T09:41:00.250" << at;
    QTest::newRow("Z") << "2026-12-28T09:41:00.250Z" << at;
    QTest::newRow("offset") << "2026-12-28T15:11:00.250000+05:30" << at;
    QTest::newRow("seconds") << "2026-12-28T09:41:00" << at - 250;
    QTest::newRow("empty") << "" << qint64(0);
    QTest::newRow("garbage") << "yesterday" << qint64(0);
}

void TstCloudTurnResume::reads_the_servers_times() {
    QFETCH(QString, text);
    QFETCH(qint64, ms);
    ChatMessage m = message("user", text_);
    m.created_at = text;
    QCOMPARE(find_stored_turn({m}, text_).arrived_ms, ms);
}

void TstCloudTurnResume::when_a_message_may_go_out() {
    const qint64 looking = 1000 * kMinute;
    CloudStoredTurn t;
    QVERIFY(cloud_may_send(t, looking, looking)); // the server never got it

    t.arrived = true;
    t.arrived_ms = looking - 1 * kMinute;
    QVERIFY(!cloud_may_send(t, looking, looking));
    QVERIFY(!cloud_may_send(t, looking, looking + 9 * kMinute));
    QVERIFY(cloud_may_send(t, looking, looking + 9 * kMinute + 1)); // ten minutes after it arrived
    t.arrived_ms = looking - 60 * kMinute;
    QVERIFY(cloud_may_send(t, looking, looking));

    // Without a readable time, and with one from a clock ahead of ours, count from the first look.
    for (const qint64 stored : {qint64(0), looking + 30 * kMinute}) {
        t.arrived_ms = stored;
        QVERIFY(!cloud_may_send(t, looking, looking + 10 * kMinute));
        QVERIFY(cloud_may_send(t, looking, looking + 10 * kMinute + 1));
    }
}

void TstCloudTurnResume::whose_error_it_was() {
    const QJsonObject envelope{{"success", false}, {"message", "The agent service is slow"}};
    for (const int status : {502, 504, 520, 522, 524}) {
        QVERIFY(cloud_gateway_answered(status, {}, {}));
        QVERIFY(!cloud_gateway_answered(status, QStringLiteral("agent_unavailable"), {}));
        QVERIFY(!cloud_gateway_answered(status, {}, envelope));
    }
    for (const int status : {0, 200, 400, 401, 402, 404, 409, 429, 500, 503, 525})
        QVERIFY2(!cloud_gateway_answered(status, {}, {}), qPrintable(QString::number(status)));
}

void TstCloudTurnResume::resume_waits_for_the_first_answer() {
    // The terminal closed a minute after the message went out and is open again; the server works.
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    conversation() << message("user", text_, now - kMinute);
    Listener l;
    CloudTurnDriver d(&l, QStringLiteral("run-1"));
    d.start(request(true));
    QTRY_VERIFY_WITH_TIMEOUT(ChatModeService::instance().lookups >= 2, 10000);
    QCOMPARE(CloudAgentClient::sent, QStringList()); // sent again it would be charged twice
    QVERIFY(l.outcomes.isEmpty());
    QVERIFY(l.says("already has this message"));
    QCOMPARE(l.unbilled(), 0);

    conversation() << message("assistant", QStringLiteral("AAPL is larger."));
    QTRY_COMPARE_WITH_TIMEOUT(l.outcomes.size(), 1, 10000);
    QVERIFY(l.outcomes[0].kind == CloudTurnOutcome::Kind::Answered);
    QCOMPARE(l.outcomes[0].text, QStringLiteral("AAPL is larger."));
    QCOMPARE(CloudAgentClient::sent, QStringList());
    QCOMPARE(l.unbilled(), 1);
}

void TstCloudTurnResume::resume_adopts_a_stored_answer() {
    conversation() << message("user", text_, 5000) << message("assistant", QStringLiteral("AAPL is larger."));
    Listener l;
    CloudTurnDriver d(&l, QStringLiteral("run-1"));
    d.start(request(true));
    QTRY_COMPARE_WITH_TIMEOUT(l.outcomes.size(), 1, 5000);
    QVERIFY(l.outcomes[0].adopted);
    QCOMPARE(CloudAgentClient::sent, QStringList());
    QCOMPARE(l.unbilled(), 1);
}

void TstCloudTurnResume::resume_sends_what_never_arrived() {
    conversation() << message("user", QStringLiteral("An earlier question"), 5000)
                   << message("assistant", QStringLiteral("An earlier answer"));
    Listener l;
    CloudTurnDriver d(&l, QStringLiteral("run-1"));
    d.start(request(true));
    QTRY_COMPARE_WITH_TIMEOUT(CloudAgentClient::sent, QStringList{text_}, 5000);
    QCOMPARE(l.unbilled(), 0); // nothing was charged before
    QVERIFY(l.outcomes.isEmpty());
}

void TstCloudTurnResume::resume_sends_again_once_the_server_is_done() {
    // Taken an hour ago and never answered: the only way to an answer is to ask again, and the
    // transcript says that the first send may have cost credits.
    conversation() << message("user", text_, QDateTime::currentMSecsSinceEpoch() - 60 * kMinute);
    Listener l;
    CloudTurnDriver d(&l, QStringLiteral("run-1"));
    d.start(request(true));
    QTRY_COMPARE_WITH_TIMEOUT(CloudAgentClient::sent, QStringList{text_}, 5000);
    QCOMPARE(l.unbilled(), 1);
    QVERIFY(l.says("may have been charged"));
}

void TstCloudTurnResume::resume_stopped_while_waiting() {
    conversation() << message("user", text_, QDateTime::currentMSecsSinceEpoch() - kMinute);
    Listener l;
    CloudTurnDriver d(&l, QStringLiteral("run-1"));
    d.start(request(true));
    QTRY_VERIFY_WITH_TIMEOUT(l.says("already has this message"), 5000);
    d.detach();
    QCOMPARE(l.outcomes.size(), 1);
    QVERIFY(l.outcomes[0].kind == CloudTurnOutcome::Kind::Stopped);
    QCOMPARE(l.unbilled(), 1); // the server took the message all the same
    QCOMPARE(CloudAgentClient::sent, QStringList());
}

void TstCloudTurnResume::gateway_error_is_looked_up() {
    Listener l;
    CloudTurnDriver d(&l, QStringLiteral("run-1"));
    d.start(request(false));
    QCOMPARE(CloudAgentClient::sent, QStringList{text_});
    conversation() << message("user", text_, QDateTime::currentMSecsSinceEpoch());
    emit CloudAgentClient::last->closed(false, 504, QStringLiteral("gateway"),
                                        QStringLiteral("Not confirmed (HTTP 504)."));
    QVERIFY(l.outcomes.isEmpty()); // a failure here would be retried: a second charge
    QVERIFY(d.recovering());
    conversation() << message("assistant", QStringLiteral("AAPL is larger."));
    QTRY_COMPARE_WITH_TIMEOUT(l.outcomes.size(), 1, 5000);
    QVERIFY(l.outcomes[0].kind == CloudTurnOutcome::Kind::Answered);
    QCOMPARE(CloudAgentClient::sent, QStringList{text_});
}

void TstCloudTurnResume::gateway_error_before_delivery() {
    Listener l;
    CloudTurnDriver d(&l, QStringLiteral("run-1"));
    d.start(request(false));
    emit CloudAgentClient::last->closed(false, 502, QStringLiteral("gateway"),
                                        QStringLiteral("Not confirmed (HTTP 502)."));
    QTRY_COMPARE_WITH_TIMEOUT(l.outcomes.size(), 1, 10000);
    QCOMPARE(l.outcomes[0].code, QStringLiteral("not_delivered"));
    QCOMPARE(l.unbilled(), 0);
}

void TstCloudTurnResume::servers_own_refusal_ends_at_once() {
    Listener l;
    CloudTurnDriver d(&l, QStringLiteral("run-1"));
    d.start(request(false));
    emit CloudAgentClient::last->closed(false, 429, QStringLiteral("agent_busy"), QStringLiteral("Too many requests."));
    QCOMPARE(l.outcomes.size(), 1);
    QCOMPARE(l.outcomes[0].code, QStringLiteral("agent_busy"));
    QCOMPARE(l.unbilled(), 0);
}

void TstCloudTurnResume::a_single_reply_keeps_to_its_credit_limit() {
    // Taken an hour ago and never answered. A second send fits a run without a limit and one
    // that may spend 10 credits, but not one that may spend 5, or 10 with 5 already spent.
    conversation() << message("user", text_, QDateTime::currentMSecsSinceEpoch() - 60 * kMinute);
    struct Case {
        double limit, spent;
        bool sends;
    };
    for (const Case& c : {Case{0, 0, true}, Case{10, 0, true}, Case{5, 0, false}, Case{10, 5, false}}) {
        CloudAgentClient::sent.clear();
        CloudTurnExecutor ex;
        QVector<RunStatus> ended;
        connect(&ex, &IRunExecutor::finished, &ex,
                [&ended](const QString&, RunStatus s, const QString&, const QString&) { ended.append(s); });
        TaskRun run;
        run.id = QStringLiteral("run-1");
        run.prompt = text_;
        run.engine = QString::fromLatin1(kEngineCloud);
        run.session_uuid = QStringLiteral("sess-1");
        run.budget.max_credits = c.limit;
        run.credits_spent = c.spent;
        QVector<RunStep> steps(1);
        steps[0].attempts = 1; // on its way when the terminal closed
        ex.start(run, steps);
        if (c.sends) {
            QTRY_COMPARE_WITH_TIMEOUT(CloudAgentClient::sent, QStringList{text_}, 5000);
            QVERIFY(ended.isEmpty());
        } else {
            QTRY_COMPARE_WITH_TIMEOUT(ended, QVector<RunStatus>{RunStatus::BudgetStopped}, 5000);
            QCoreApplication::processEvents();
            QCOMPARE(CloudAgentClient::sent, QStringList());
        }
    }
}

void TstCloudTurnResume::unreported_turns_count_in_the_budget() {
    // 5 reported and one turn (about 5) whose bill never came: a third turn fits 15, not 14.
    ResumedPlan enough(15, 5, 1);
    QCOMPARE(enough.backend->turns.size(), 1);
    QVERIFY(enough.ended.isEmpty());
    ResumedPlan short_of(14, 5, 1);
    QCOMPARE(short_of.backend->turns.size(), 0);
    QCOMPARE(short_of.ended, QVector<RunStatus>{RunStatus::BudgetStopped});
}

void TstCloudTurnResume::sending_again_needs_the_budget() {
    ResumedPlan enough(15, 5, 0);
    QCOMPARE(enough.backend->turns.size(), 1);
    enough.backend->turns[0]->unbilled(/*resending=*/true);
    QVERIFY(!enough.backend->turns[0]->released);
    QVERIFY(enough.ended.isEmpty());

    ResumedPlan short_of(10, 5, 0);
    QCOMPARE(short_of.backend->turns.size(), 1);
    short_of.backend->turns[0]->unbilled(/*resending=*/true);
    QVERIFY(short_of.backend->turns[0]->released); // a released turn sends nothing
    QCOMPARE(short_of.ended, QVector<RunStatus>{RunStatus::BudgetStopped});
}

void TstCloudTurnResume::an_answer_already_paid_for_is_kept() {
    ResumedPlan p(10, 5, 0);
    QCOMPARE(p.backend->turns.size(), 1);
    QStringList results;
    connect(&p.ex, &IRunExecutor::step_changed, &p.ex,
            [&results](const QString&, int, StepStatus s, const QString& summary) {
                if (s == StepStatus::Done)
                    results << summary;
            });
    p.backend->turns[0]->unbilled(/*resending=*/false);
    p.backend->turns[0]->answer(QStringLiteral("Stored one"), 0);
    QCOMPARE(results, QStringList{QStringLiteral("Stored one")});
    QVERIFY(p.ended.isEmpty());
    QCoreApplication::processEvents(); // the next step no longer fits
    QCOMPARE(p.backend->turns.size(), 1);
    QCOMPARE(p.ended, QVector<RunStatus>{RunStatus::BudgetStopped});
}

QTEST_GUILESS_MAIN(TstCloudTurnResume)
#include "tst_cloud_turn_resume.moc"
