#pragma once
// CurrencyStrength — which currency rose and which fell in the latest session, each measured against all the
// others at once: the mean of a row of the cross matrix. A pair says that EUR/USD rose; it does not say
// whether the euro was strong or the dollar weak.
//
// Pure (Qt Core only), unit-tested by tests/tst_currency_strength.cpp. Fed with the day's change of every
// currency's quote against the dollar (FxRateService::usd_leg_symbol).

#include <QPair>
#include <QString>
#include <QStringList>
#include <QVector>

#include <limits>

namespace fincept::services {

struct CurrencyStrength {
    QString code{};
    double percent = 0; ///< mean move against each of the others, percent
};

struct CurrencyBoard {
    QVector<CurrencyStrength> currencies{}; ///< strongest first; empty with fewer than three
    QStringList missing{};                  ///< asked for, without a quote
    /// The move of the strongest against the weakest, percent: the widest of all crosses.
    double widest = std::numeric_limits<double>::quiet_NaN();
};

/// A currency's move against the dollar as a fraction. `leg`: its quote, "EURUSD=X" (dollars per euro) or
/// "USDJPY=X" / "JPY=X" (yen per dollar), and that quote's change in percent. NaN when the change is unusable.
double move_against_usd(const QString& code, const QString& leg, double change_pct);

/// `moves`: the currencies with their move against the dollar (the dollar itself: 0), NaN = no quote.
CurrencyBoard currency_board(const QVector<QPair<QString, double>>& moves);

} // namespace fincept::services
