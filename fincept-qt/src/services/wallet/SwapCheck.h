#pragma once
// SwapCheck — whether a swap transaction that somebody else built does what the user typed. A pure function
// of the transaction and of a node's simulation of it; Qt Core only.

#include <QJsonObject>
#include <QString>

namespace fincept::wallet {

struct SwapOrder {
    QString wallet;      ///< base58 of the wallet that is asked to sign
    QString token_mint;  ///< the token traded against SOL
    bool buy = true;     ///< SOL for the token
    double amount = 0.0; ///< as typed: SOL when buying, tokens when selling
    int slippage_pct = 0;
    double expected = 0.0; ///< what the price on the screen gives for it; 0 = no current price
};

struct SwapCheck {
    enum class Verdict {
        CannotTell, ///< something could not be looked into: nothing is verified
        Matches,
        Differs, ///< it does something else: do not sign
    };
    Verdict verdict = Verdict::CannotTell;
    QString reason;             ///< why, unless it matches
    bool amounts_known = false; ///< the two below
    double sol_change = 0.0;    ///< of the wallet, with all fees; wrapped SOL counts as SOL
    double token_change = 0.0;  ///< of the token traded
};

/// `simulation`: the "value" of the simulateTransaction answer that SolanaRpcClient asks for. Compared are
///   - the signature: one is wanted, the wallet's;
///   - the money: SOL and tokens leave and arrive as typed, within the slippage, the fees and the deposits
///     of new token accounts, and no other token of the wallet gets less;
///   - rights: nobody becomes the owner or a delegate of the wallet or its tokens. That changes no
///     balance now and empties the wallet later;
///   - the programs called: one this terminal does not know could behave differently once it is signed.
SwapCheck check_swap(const QString& tx_base64, const QJsonObject& simulation, const SwapOrder& order);

} // namespace fincept::wallet
