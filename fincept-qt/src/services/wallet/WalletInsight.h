#pragma once
// WalletInsight — how a wallet is spread over its tokens, and which tokens came in and which left over the
// recorded transactions.
//
// Pure (Qt Core only), unit-tested by tests/tst_wallet_insight.cpp. Shares are 0..1 of the holdings that have
// a price; amounts are tokens; prices and values are US dollars; NaN = not known.
//
// The recorded transactions name a token by its symbol only and keep the first movement of each
// transaction, with amounts rounded to four decimals or two. Flows are therefore a good picture of what
// happened, not an account of it.

#include "services/wallet/WalletTypes.h"

#include <QHash>
#include <QString>
#include <QStringList>
#include <QVector>

#include <limits>

namespace fincept::wallet {

inline constexpr double kNotKnown = std::numeric_limits<double>::quiet_NaN();

// ── Allocation ───────────────────────────────────────────────────────────────

/// USDC and USDT, made to stay at one dollar. Told by their addresses: anybody can give a token their names.
bool follows_the_dollar(const QString& mint);

struct HoldingShare {
    QString mint{};
    QString symbol{};
    double amount = 0;
    double usd = 0;
    double share = 0;
    bool dollar = false; ///< follows_the_dollar()
};
struct Allocation {
    double usd = 0;                 ///< of all `holdings`, the sum of wallet_worth()
    QVector<HoldingShare> holdings; ///< SOL and the known tokens with a price, largest first
    double dollar_share = 0;        ///< of the holdings that follow the dollar
    QStringList without_price;      ///< names of the known tokens that have none: in no share
    int unknown = 0;                ///< held tokens that are not on the verified list: in no share either
    /// The number of equally large holdings that would be spread as widely: 1 / sum of the squared shares.
    double effective() const;
};
/// `price_usd` by mint; SOL under the wrapped-SOL mint.
Allocation allocation(const WalletBalance& balance, const QHash<QString, double>& price_usd);

// ── Flows ────────────────────────────────────────────────────────────────────

/// A token as it stands now, to put a flow into proportion.
struct TokenNow {
    double held = kNotKnown;
    double price = kNotKnown;
};
/// SOL and the known tokens by symbol. A symbol that two of them share is left out: it names neither.
QHash<QString, TokenNow> tokens_now(const WalletBalance& balance, const QHash<QString, double>& price_usd);

struct TokenFlow {
    QString symbol{};
    double in = 0; ///< received, or got in a swap
    double out = 0;
    int times_in = 0;
    int times_out = 0;
    TokenNow now{};
    double net() const { return in - out; }
    /// -1 = it only left, +1 = it only came in.
    double lean() const { return in + out > 0 ? (in - out) / (in + out) : 0; }
    double net_usd() const { return net() * now.price; } ///< at today's price
    /// The net inflow as a share of what is held now, when it is one; otherwise NaN.
    double share_of_held() const;
};
struct FlowRead {
    QVector<TokenFlow> tokens; ///< by value of everything moved; those without a price after them, by number
    int counted = 0;           ///< transactions with a token and an amount
    int failed = 0;            ///< these moved nothing
    int unread = 0;            ///< without token details
    qint64 from_ms = 0;
    qint64 to_ms = 0;
    double received_usd = 0; ///< transfers into the wallet at today's prices, swaps not included
    double sent_usd = 0;
    int transfers_without_price = 0;
};
FlowRead token_flows(const QVector<ParsedActivity>& activity, const QHash<QString, TokenNow>& now);

} // namespace fincept::wallet
