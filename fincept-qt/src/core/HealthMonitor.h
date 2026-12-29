#pragma once
// HealthMonitor — what is wrong with the terminal's data right now, in words the user can act on:
// no connection, Yahoo Finance limiting us, a provider that refuses its key, prices older than they
// should be, a damaged Python environment, a broker that wants a new sign-in, a backup that failed.
//
// It looks when one of them reports a change, and every half minute (prices grow old without a word).
// What is worth telling is decided in HealthRules.h. Shown by the bottom bar (ui/widgets/DataHealthChip)
// and the dashboard's Connection Health tile. GUI thread.

#include "core/HealthRules.h"

#include <QObject>
#include <QTimer>
#include <QVector>

namespace fincept {

class HealthMonitor : public QObject {
    Q_OBJECT
  public:
    /// Watches from the first call on.
    static HealthMonitor& instance();

    /// The most important first; empty when all is well.
    const QVector<HealthIssue>& issues() const { return issues_; }
    /// What the issues were made from.
    const HealthFacts& facts() const { return facts_; }

  signals:
    /// issues() has changed.
    void changed();

  private:
    HealthMonitor();
    void look();
    static HealthFacts collect();

    QTimer timer_;
    QTimer soon_; ///< gathers reports that come together
    HealthFacts facts_;
    QVector<HealthIssue> issues_;
};

} // namespace fincept
