// The total of a wallet: SOL and known tokens, never the price an unknown token gives itself.

#include "services/wallet/WalletWorth.h"

#include <QtTest>

using namespace fincept::wallet;

class TstWalletWorth : public QObject {
    Q_OBJECT
  private:
    static TokenHolding token(const QString& mint, const QString& raw, int decimals, bool verified) {
        TokenHolding t;
        t.mint = mint;
        t.amount_raw = raw;
        t.decimals = decimals;
        t.verified = verified;
        return t;
    }

  private slots:
    void unknown_tokens_do_not_count() {
        WalletBalance b;
        b.sol_lamports = 2'000'000'000; // 2 SOL
        b.tokens = {token("USDC", "150000000", 6, true), token("SPAM", "1000000", 0, false),
                    token(kFncptMint, "5000000", 6, false), token("BONK", "10", 0, true)};
        const auto w = wallet_worth(b, {{kWrappedSolMint, 200.0}, {"USDC", 1.0}, {"SPAM", 50.0}, {kFncptMint, 0.1}});
        QCOMPARE(w.usd, 400.0 + 150.0 + 0.5); // not the 50 million of the token nobody knows
        QCOMPARE(w.priced, 3);
        QCOMPARE(w.without_price, 1); // BONK
        QCOMPARE(w.unknown, 1);
    }

    void nothing_known() {
        QCOMPARE(wallet_worth({}, {}).usd, 0.0);
        QCOMPARE(wallet_worth({}, {}).priced, 0);
        WalletBalance b;
        b.tokens = {token("USDC", "0", 6, true)};
        QCOMPARE(wallet_worth(b, {}).without_price, 0); // an empty account is no holding
    }
};

QTEST_APPLESS_MAIN(TstWalletWorth)
#include "tst_wallet_worth.moc"
