#pragma once
// DeploymentStatus — the one state the dashboard shows for a deployment: what the engine reported,
// what the user has asked for, and whether the engine can still be heard at all. No widgets here: what
// the screen says about the stop-loss of an open position is tested (tst_algo_deployment_status).

#include "algo_engine/AlgoEngineTypes.h"

#include <QString>
#include <QtGlobal>

namespace fincept::screens {

struct DeploymentStatus {
    QString status; ///< engine row: pending | starting | running | stopped | error | crashed
    bool paused = false;
    bool pause_pending = false;
    bool stop_pending = false; ///< the user's STOP is on its way to the engine
    bool settling = false;     ///< stopped, but the outcome of its last live order is not known yet
    bool risk_halted = false;
    QString halt_reason;
    fincept::algo::AlgoHold hold = fincept::algo::AlgoHold::None;
    QString hold_reason;
    bool resume_unblocks = false; ///< held back until the user presses RESUME
    double pos_qty = 0;
    qint64 heard_ms = 0; ///< last report of the engine; 0 = the row is new here, none was due yet

    bool active() const { return status == QLatin1String("running") || status == QLatin1String("starting"); }
    /// RESUME does something for a deployment that is not paused.
    bool can_resume_trading() const { return active() && !paused && (risk_halted || resume_unblocks); }
};

/// In the order in which they are shown when several apply: first what keeps an order from being
/// sent or a stop-loss from being watched.
enum class DeploymentShown {
    Stopping,
    Settling,
    Ended,  ///< the row's own word: stopped, pending
    Failed, ///< error, crashed
    Silent, ///< the engine has not reported for a while: it may not be running
    Paused,
    Blocked,
    NoPrice,
    Halted,
    MarketClosed,
    LoadingHistory,
    Starting,
    Running,
};

/// A running deployment reports every 5 seconds, whether prices arrive or not.
inline constexpr qint64 kDeploymentSilentMs = 30000;

inline DeploymentShown deployment_shown(const DeploymentStatus& s, qint64 now_ms) {
    using fincept::algo::AlgoHold;
    if (s.stop_pending)
        return DeploymentShown::Stopping;
    if (s.settling)
        return DeploymentShown::Settling;
    if (!s.active())
        return s.status == QLatin1String("error") || s.status == QLatin1String("crashed") ? DeploymentShown::Failed
                                                                                          : DeploymentShown::Ended;
    if (s.heard_ms > 0 && now_ms - s.heard_ms >= kDeploymentSilentMs)
        return DeploymentShown::Silent;
    if (s.paused)
        return DeploymentShown::Paused;
    if (s.hold == AlgoHold::Blocked)
        return DeploymentShown::Blocked;
    if (s.hold == AlgoHold::NoPrice)
        return DeploymentShown::NoPrice;
    if (s.risk_halted)
        return DeploymentShown::Halted;
    if (s.hold == AlgoHold::MarketClosed)
        return DeploymentShown::MarketClosed;
    if (s.hold == AlgoHold::History)
        return DeploymentShown::LoadingHistory;
    return s.status == QLatin1String("starting") ? DeploymentShown::Starting : DeploymentShown::Running;
}

/// Nobody watches the open position of this deployment now, or its exits cannot be sent.
inline bool position_unwatched(const DeploymentStatus& s, qint64 now_ms) {
    if (s.pos_qty == 0)
        return false;
    switch (deployment_shown(s, now_ms)) {
        case DeploymentShown::Settling:
        case DeploymentShown::Ended:
        case DeploymentShown::Failed:
        case DeploymentShown::Silent:
        case DeploymentShown::Paused:
        case DeploymentShown::Blocked:
        case DeploymentShown::NoPrice:
            return true;
        default:
            return false;
    }
}

} // namespace fincept::screens
