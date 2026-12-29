#pragma once
// WalletWorth — what a wallet is worth. One sum for the bar at the top of the Crypto Center and for the
// holdings table, so that they never disagree. Pure: tests/tst_wallet_worth.cpp.

#include "services/wallet/WalletTypes.h"

#include <QHash>
#include <QString>

namespace fincept::wallet {

/// A token whose price means something. Anybody can make a token and trade it with himself at any price: the
/// ones not on the verified list are often sent to a wallet for that reason. FNCPT is known by its address.
inline bool is_known_token(const TokenHolding& t) {
    return t.verified || t.mint == QLatin1String(kFncptMint);
}

struct WalletWorth {
    double usd = 0;        ///< SOL and the known tokens that have a price
    int priced = 0;        ///< assets in `usd`
    int without_price = 0; ///< known, held, no price
    int unknown = 0;       ///< held tokens that are not known: never part of `usd`
};

/// `price_usd`: US dollars per token by mint; SOL under the wrapped-SOL mint.
inline WalletWorth wallet_worth(const WalletBalance& balance, const QHash<QString, double>& price_usd) {
    WalletWorth worth;
    const auto add = [&](const QString& mint, double amount) {
        const auto price = price_usd.constFind(mint);
        if (!(amount > 0))
            return;
        if (price == price_usd.constEnd()) {
            ++worth.without_price;
            return;
        }
        worth.usd += amount * price.value();
        ++worth.priced;
    };
    add(QString::fromLatin1(kWrappedSolMint), balance.sol());
    for (const TokenHolding& t : balance.tokens) {
        if (is_known_token(t))
            add(t.mint, t.ui_amount());
        else if (t.ui_amount() > 0)
            ++worth.unknown;
    }
    return worth;
}

} // namespace fincept::wallet
