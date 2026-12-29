// tst_algo_deployment_status — which state the dashboard shows for a deployment
// (screens/algo_trading/DeploymentStatus.h). It went by the age of the last price alone: a deployment
// was "NO DATA, may not be running" every night, and "RUNNING" while nothing watched its stop-loss.

#include "screens/algo_trading/DeploymentStatus.h"

#include <QTest>

using fincept::algo::AlgoHold;
using fincept::screens::deployment_shown;
using fincept::screens::DeploymentShown;
using fincept::screens::DeploymentStatus;
using fincept::screens::kDeploymentSilentMs;
using fincept::screens::position_unwatched;

namespace {

constexpr qint64 kNow = 1'700'000'000'000;

DeploymentStatus running() {
    DeploymentStatus s;
    s.status = QStringLiteral("running");
    s.heard_ms = kNow - 5000;
    return s;
}

} // namespace

class TstAlgoDeploymentStatus : public QObject {
    Q_OBJECT
  private slots:
    void what_the_engine_reports_is_shown() {
        DeploymentStatus s = running();
        QCOMPARE(deployment_shown(s, kNow), DeploymentShown::Running);
        s.hold = AlgoHold::MarketClosed;
        QCOMPARE(deployment_shown(s, kNow), DeploymentShown::MarketClosed);
        s.hold = AlgoHold::History;
        QCOMPARE(deployment_shown(s, kNow), DeploymentShown::LoadingHistory);
        s.hold = AlgoHold::NoPrice;
        QCOMPARE(deployment_shown(s, kNow), DeploymentShown::NoPrice);
        s.hold = AlgoHold::Blocked;
        QCOMPARE(deployment_shown(s, kNow), DeploymentShown::Blocked);
        s = running();
        s.status = QStringLiteral("starting");
        QCOMPARE(deployment_shown(s, kNow), DeploymentShown::Starting);
    }

    void the_more_serious_state_wins() {
        DeploymentStatus s = running();
        s.risk_halted = true;
        s.hold = AlgoHold::MarketClosed;
        QCOMPARE(deployment_shown(s, kNow), DeploymentShown::Halted); // it will not trade tomorrow either
        s.hold = AlgoHold::NoPrice;
        QCOMPARE(deployment_shown(s, kNow), DeploymentShown::NoPrice);
        s.paused = true;
        QCOMPARE(deployment_shown(s, kNow), DeploymentShown::Paused);
        s.stop_pending = true;
        QCOMPARE(deployment_shown(s, kNow), DeploymentShown::Stopping);
    }

    void a_silent_engine_is_noticed() {
        DeploymentStatus s = running();
        s.heard_ms = kNow - kDeploymentSilentMs;
        QCOMPARE(deployment_shown(s, kNow), DeploymentShown::Silent);
        s.paused = true; // paused is what it said last; it may be gone
        QCOMPARE(deployment_shown(s, kNow), DeploymentShown::Silent);
        s.heard_ms = 0;
        s.paused = false;
        QCOMPARE(deployment_shown(s, kNow), DeploymentShown::Running);
        s.status = QStringLiteral("stopped"); // reports nothing any more
        s.heard_ms = kNow - 10 * kDeploymentSilentMs;
        QCOMPARE(deployment_shown(s, kNow), DeploymentShown::Ended);
    }

    void ended_rows() {
        DeploymentStatus s;
        s.status = QStringLiteral("stopped");
        QCOMPARE(deployment_shown(s, kNow), DeploymentShown::Ended);
        s.settling = true; // the row says stopped, the runner still waits for its last order
        QCOMPARE(deployment_shown(s, kNow), DeploymentShown::Settling);
        s.settling = false;
        for (const char* failed : {"error", "crashed"}) {
            s.status = QLatin1String(failed);
            QCOMPARE(deployment_shown(s, kNow), DeploymentShown::Failed);
        }
    }

    void when_nobody_watches_the_position() {
        DeploymentStatus s = running();
        s.hold = AlgoHold::NoPrice;
        QVERIFY(!position_unwatched(s, kNow)); // no position
        s.pos_qty = 10;
        QVERIFY(position_unwatched(s, kNow));
        s.hold = AlgoHold::Blocked;
        QVERIFY(position_unwatched(s, kNow));
        // The stop-loss works without the history, and nothing can be sent to a closed exchange.
        for (AlgoHold hold : {AlgoHold::None, AlgoHold::History, AlgoHold::MarketClosed}) {
            s.hold = hold;
            QVERIFY(!position_unwatched(s, kNow));
        }
        s.risk_halted = true; // entries only
        QVERIFY(!position_unwatched(s, kNow));
        s.paused = true;
        QVERIFY(position_unwatched(s, kNow));
        s = running();
        s.pos_qty = -10;
        s.status = QStringLiteral("stopped");
        QVERIFY(position_unwatched(s, kNow));
    }

    void when_resume_does_something() {
        DeploymentStatus s = running();
        QVERIFY(!s.can_resume_trading());
        s.hold = AlgoHold::Blocked; // an unconfirmed fill: RESUME does not help
        QVERIFY(!s.can_resume_trading());
        s.resume_unblocks = true;
        QVERIFY(s.can_resume_trading());
        s = running();
        s.risk_halted = true;
        QVERIFY(s.can_resume_trading());
        s.paused = true; // its PAUSE button says RESUME
        QVERIFY(!s.can_resume_trading());
        s.paused = false;
        s.status = QStringLiteral("stopped");
        QVERIFY(!s.can_resume_trading());
    }
};

QTEST_APPLESS_MAIN(TstAlgoDeploymentStatus)
#include "tst_algo_deployment_status.moc"
