#include "app/LeaveTerminal.h"

#include "algo_engine/AlgoEngine.h"
#include "auth/InactivityGuard.h"
#include "core/logging/Logger.h"
#include "core/session/ShutdownReason.h"
#include "trading/ExitPlans.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QMessageBox>
#include <QPushButton>

namespace fincept {

namespace {
class LeaveTerminal {
    Q_DECLARE_TR_FUNCTIONS(LeaveTerminal)
};
} // namespace

bool may_leave_terminal(QWidget* parent) {
    constexpr int kMaxListed = 12;
    constexpr qint64 kOneClosingMs = 15'000; // several windows, or a restart that closes them
    static QElapsedTimer agreed;
    if (shutdown::reason() != shutdown::Reason::Unknown || qApp->isSavingSession()) // nobody can answer
        return true;
    if (agreed.isValid() && agreed.elapsed() < kOneClosingMs)
        return true;
    QStringList work = trading::ExitPlans::instance().needs_terminal();
    for (const QString& algo : algo::AlgoEngine::instance().live_names())
        work << LeaveTerminal::tr("Live algo %1").arg(algo);
    if (work.isEmpty())
        return true;

    QString list = QStringLiteral("• ") + work.mid(0, kMaxListed).join(QStringLiteral("\n• "));
    if (work.size() > kMaxListed)
        list += QStringLiteral("\n") + LeaveTerminal::tr("… and %1 more").arg(work.size() - kMaxListed);
    if (auth::InactivityGuard::instance().is_terminal_locked())
        list = LeaveTerminal::tr("%n stop(s) or live algo(s)", nullptr, int(work.size()));
    QMessageBox box(
        QMessageBox::Warning, LeaveTerminal::tr("Close the terminal?"),
        LeaveTerminal::tr("The terminal looks after live positions. This rests while it is closed:\n\n%1").arg(list),
        QMessageBox::NoButton, parent);
    auto* stay = box.addButton(LeaveTerminal::tr("Keep it open"), QMessageBox::RejectRole);
    auto* leave = box.addButton(LeaveTerminal::tr("Close anyway"), QMessageBox::DestructiveRole);
    box.setDefaultButton(stay);
    box.setEscapeButton(stay);
    box.exec();
    const bool leaves = box.clickedButton() == leave;
    LOG_INFO("LeaveTerminal",
             QString("Closing with live work: resting=%1 answer=%2").arg(work.size()).arg(leaves ? "close" : "stay"));
    if (leaves)
        agreed.start();
    return leaves;
}

} // namespace fincept
