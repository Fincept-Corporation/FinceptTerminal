// SwapCheck: a swap transaction comes from a third party. It is signed only if a node's simulation of it
// shows what the user typed.

#include "services/wallet/Base58.h"
#include "services/wallet/SwapCheck.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QTest>

#include <cmath>

using namespace fincept::wallet;
using Verdict = SwapCheck::Verdict;

namespace {

const QString kSystem = QString(32, QLatin1Char('1'));
const QString kToken = QStringLiteral("TokenkegQfeZyiNwAJbNbGKPFXCWuBvf9Ss623VQ5DA");
const QString kToken2022 = QStringLiteral("TokenzQdBNbLqP5VEhdkAS6EPFLC1PHnBqCXEpPxuEb");
const QString kPumpSwap = QStringLiteral("pAMMBay6oceH9fJKBRHGP5D4bD4sWpmSwMn52FMfXEA");
const QString kWrappedSol = QStringLiteral("So11111111111111111111111111111111111111112");

QString address(char fill) {
    return base58_encode(QByteArray(32, fill));
}
const QString kWallet = address(7);
const QString kMint = address(9);
const QString kOther = address(11);

struct Step {
    QString program;
    QByteArray data;
};

/// An unsigned transaction with these steps. Its accounts: the wallet, the programs, one more.
struct Tx {
    QVector<Step> steps;
    QString signer = kWallet;
    int signatures = 1;
    bool versioned = true;

    QStringList keys() const {
        QStringList k = {signer};
        for (const Step& s : steps)
            if (!k.contains(s.program))
                k << s.program;
        k << kOther;
        return k;
    }
    QString base64() const {
        const QStringList k = keys();
        QByteArray b;
        b.append(char(signatures)).append(QByteArray(64 * signatures, '\0'));
        if (versioned)
            b.append(char(0x80));
        b.append(char(signatures)).append(char(0)).append(char(k.size() - 1)).append(char(k.size()));
        for (const QString& key : k)
            b.append(base58_decode(key));
        b.append(QByteArray(32, 'h')).append(char(steps.size()));
        for (const Step& s : steps)
            b.append(char(k.indexOf(s.program)))
                .append(char(1))
                .append(char(0))
                .append(char(s.data.size()))
                .append(s.data);
        if (versioned)
            b.append(char(0)); // no lookup tables
        return QString::fromLatin1(b.toBase64());
    }
};

QByteArray bytes(std::initializer_list<int> list) {
    QByteArray b;
    for (int v : list)
        b.append(char(v));
    return b;
}

/// What the builder really sends for a buy: wrap SOL, swap, close the wrapped account, pay the builder.
Tx swap_tx() {
    Tx tx;
    tx.steps = {{kSystem, bytes({2, 0, 0, 0, 0x20, 0x16, 0x21, 3, 0, 0, 0, 0})},
                {kToken, bytes({17})},
                {kPumpSwap, bytes({0x66, 6, 0x3d, 0x12, 1, 0xda, 0xeb, 0xea})},
                {kToken, bytes({9})},
                {kSystem, bytes({2, 0, 0, 0, 0x90, 0xd0, 3, 0, 0, 0, 0, 0})}};
    return tx;
}

QJsonObject token(const QString& mint, const QString& owner, qint64 units, int decimals = 6) {
    return {{"mint", mint},
            {"owner", owner},
            {"uiTokenAmount", QJsonObject{{"amount", QString::number(units)}, {"decimals", decimals}}}};
}

/// The node's answer. SOL in lamports.
QJsonObject simulated(const Tx& tx, double sol_before, double sol_after, const QJsonArray& before,
                      const QJsonArray& after) {
    QJsonArray pre{sol_before}, post{sol_after};
    for (qsizetype i = 1; i < tx.keys().size(); ++i) {
        pre.append(1);
        post.append(1);
    }
    return {{"err", QJsonValue()},
            {"preBalances", pre},
            {"postBalances", post},
            {"preTokenBalances", before},
            {"postTokenBalances", after},
            {"innerInstructions", QJsonArray()},
            {"loadedAddresses", QJsonObject{{"writable", QJsonArray()}, {"readonly", QJsonArray()}}},
            {"accounts", QJsonArray{QJsonObject{{"owner", kSystem}}}}};
}

/// A real answer for 0.05 SOL at 5 %: the wallet's old wrapped balance came back as SOL on the way.
QJsonObject good_buy(const Tx& tx = swap_tx()) {
    return simulated(tx, 67456766469.0, 67456766469.0 + 2949121611.0, {token(kWrappedSol, kWallet, 3000367559, 9)},
                     {token(kMint, kWallet, 3405993009)});
}

SwapOrder buying(double sol = 0.05, double expected = 3500) {
    return {kWallet, kMint, true, sol, 5, expected};
}
SwapOrder selling(double tokens = 1000, double expected = 0.0137) {
    return {kWallet, kMint, false, tokens, 5, expected};
}

} // namespace

class TstSwapCheck : public QObject {
    Q_OBJECT

  private slots:
    void base58_text() {
        QCOMPARE(base58_encode(QByteArray(32, '\0')), kSystem);
        QCOMPARE(base58_decode(kSystem), QByteArray(32, '\0'));
        QCOMPARE(base58_encode("Hello World!"), QStringLiteral("2NEpo7TZRRrLZSi2U"));
        for (const QString& s : {kToken, kToken2022, kPumpSwap, kWrappedSol, kWallet}) {
            QCOMPARE(base58_decode(s).size(), 32);
            QCOMPARE(base58_encode(base58_decode(s)), s);
        }
        QVERIFY(base58_decode(QStringLiteral("0OIl")).isEmpty()); // letters it does not use
        QVERIFY(base58_decode(QString()).isEmpty() && base58_encode({}).isEmpty());
    }

    void an_honest_buy() {
        const Tx tx = swap_tx();
        const SwapCheck c = check_swap(tx.base64(), good_buy(), buying());
        QVERIFY2(c.verdict == Verdict::Matches, qPrintable(c.reason));
        QVERIFY(c.reason.isEmpty() && c.amounts_known);
        QVERIFY(std::fabs(c.sol_change + 0.051245948) < 1e-9);
        QVERIFY(std::fabs(c.token_change - 3405.993009) < 1e-6);
        Tx old = tx;
        old.versioned = false; // the older message format
        QVERIFY(check_swap(old.base64(), good_buy(), buying()).verdict == Verdict::Matches);
    }

    void an_honest_sell() {
        const Tx tx = swap_tx();
        const QJsonArray before{token(kMint, kWallet, 5'000'000'000), token(kMint, kOther, 1)};
        const QJsonArray after{token(kMint, kWallet, 4'000'000'000), token(kMint, kOther, 1'000'000'001)};
        const SwapCheck c = check_swap(tx.base64(), simulated(tx, 1e9, 1e9 + 13'500'000, before, after), selling());
        QVERIFY2(c.verdict == Verdict::Matches, qPrintable(c.reason));
        QVERIFY(std::fabs(c.sol_change - 0.0135) < 1e-9 && std::fabs(c.token_change + 1000) < 1e-9);
        // Everything sold: the emptied account is closed and in no list any more.
        QVERIFY(check_swap(tx.base64(), simulated(tx, 1e9, 1.07e9, before, {}), selling(5000, 0)).verdict ==
                Verdict::Matches);
    }

    void money_that_does_not_match() {
        const Tx tx = swap_tx();
        const auto differs = [&tx](const QJsonObject& simulation, const SwapOrder& order) {
            const SwapCheck c = check_swap(tx.base64(), simulation, order);
            return c.verdict == Verdict::Differs && !c.reason.isEmpty();
        };
        const QJsonArray bought{token(kMint, kWallet, 3'400'000'000)};
        QVERIFY(differs(simulated(tx, 9e9, 6e9, {}, bought), buying()));    // 3 SOL for 0.05
        QVERIFY(differs(simulated(tx, 9e9, 9e9 - 51e6, {}, {}), buying())); // and no token for it
        QVERIFY(differs(simulated(tx, 9e9, 9e9 - 51e6, {}, {token(kMint, kWallet, 1)}), buying())); // or dust
        QVERIFY(differs(simulated(tx, 9e9, 9e9 - 51e6, {}, {token(kMint, kOther, 3'400'000'000)}), buying()));
        QVERIFY(differs(simulated(tx, 9e9, 9e9 - 51e6, {token(kOther, kWallet, 70)}, bought), buying())); // and another
        // The old wrapped balance is the user's too.
        QVERIFY(
            differs(simulated(tx, 9e9, 9e9 - 51e6, {token(kWrappedSol, kWallet, 3'000'000'000, 9)}, bought), buying()));
        const QJsonArray held{token(kMint, kWallet, 5'000'000'000)};
        QVERIFY(differs(simulated(tx, 1e9, 1.0135e9, held, {}), selling())); // all 5000 instead of 1000
        QVERIFY(differs(simulated(tx, 1e9, 1e9 - 55'000, held, {token(kMint, kWallet, 4'000'000'000)}), selling()));
        QVERIFY(
            differs(simulated(tx, 1e9, 1.0135e9, held, {token(kMint, kWallet, 4'000'000'000)}), selling(1000, 0.05)));
        // Without a current price the result is only shown.
        QVERIFY(!differs(simulated(tx, 1e9, 1.0135e9, held, {token(kMint, kWallet, 4'000'000'000)}), selling(1000, 0)));
    }

    void rights_given_away() {
        const auto top = [](const QString& program, const QByteArray& data) {
            Tx tx = swap_tx();
            tx.steps.append({program, data});
            return check_swap(tx.base64(), good_buy(tx), buying()).verdict;
        };
        QVERIFY(top(kToken, bytes({4, 1})) == Verdict::Differs);
        QVERIFY(top(kToken2022, bytes({6, 2, 1})) == Verdict::Differs);
        QVERIFY(top(kToken2022, bytes({13, 1})) == Verdict::Differs);
        QVERIFY(top(kToken, bytes({255, 1, 1, 9, 3, 2, 4, 1})) == Verdict::Differs); // close, then approve
        QVERIFY(top(kToken, bytes({255, 1, 1, 9, 3, 1, 17})) == Verdict::Matches);
        QVERIFY(top(kToken, bytes({255, 1, 200, 4})) == Verdict::Matches); // cut off: the chain refuses it as well

        const Tx tx = swap_tx();
        const auto inside = [&tx](const QJsonObject& instruction) {
            QJsonObject s = good_buy();
            s["innerInstructions"] = QJsonArray{QJsonObject{{"index", 2}, {"instructions", QJsonArray{instruction}}}};
            return check_swap(tx.base64(), s, buying()).verdict;
        };
        const auto worded = [](const QString& program, const QJsonObject& parsed) {
            return QJsonObject{{"programId", program}, {"parsed", parsed}};
        };
        QVERIFY(inside(worded(kToken, {{"type", "transferChecked"}})) == Verdict::Matches);
        QVERIFY(inside(worded(kToken2022, {{"type", "approveChecked"}})) == Verdict::Differs);
        QVERIFY(inside(worded(kToken, {{"type", "setAuthority"}})) == Verdict::Differs);
        const QJsonObject batch{{"type", "batch"},
                                {"info", QJsonObject{{"instructions", QJsonArray{QJsonObject{{"type", "burn"}},
                                                                                 QJsonObject{{"type", "approve"}}}}}}};
        QVERIFY(inside(worded(kToken, batch)) == Verdict::Differs);
        const QString approve = base58_encode(bytes({4, 1, 0, 0, 0, 0, 0, 0, 0}));
        QVERIFY(inside({{"programId", kToken}, {"data", approve}}) == Verdict::Differs);
        QVERIFY(inside({{"programIdIndex", tx.keys().indexOf(kToken)}, {"data", approve}}) == Verdict::Differs);
        QVERIFY(inside({{"programId", kPumpSwap}, {"data", approve}}) == Verdict::Matches); // a 4 of another program

        QJsonObject s = good_buy();
        s["accounts"] = QJsonArray{QJsonObject{{"owner", kOther}}};
        QVERIFY(check_swap(tx.base64(), s, buying()).verdict == Verdict::Differs);
        Tx two = tx;
        two.signatures = 2;
        QVERIFY(check_swap(two.base64(), good_buy(), buying()).verdict == Verdict::Differs);
        two = tx;
        two.signer = address(5);
        QVERIFY(check_swap(two.base64(), good_buy(), buying()).verdict == Verdict::Differs);
    }

    void what_nobody_can_tell_is_not_called_verified() {
        const Tx tx = swap_tx();
        const auto without = [&tx](const char* key) {
            QJsonObject s = good_buy();
            s.remove(QLatin1String(key));
            return check_swap(tx.base64(), s, buying());
        };
        for (const char* key : {"innerInstructions", "accounts", "preBalances", "postBalances", "preTokenBalances",
                                "postTokenBalances"}) {
            const SwapCheck c = without(key);
            QVERIFY2(c.verdict == Verdict::CannotTell && !c.reason.isEmpty(), key);
        }
        QVERIFY(without("accounts").amounts_known && !without("preBalances").amounts_known);
        QVERIFY(check_swap(tx.base64(), {}, buying()).verdict == Verdict::CannotTell);
        QVERIFY(check_swap(QString(), good_buy(), buying()).verdict == Verdict::CannotTell);
        QVERIFY(check_swap(QStringLiteral("not base64!"), good_buy(), buying()).verdict == Verdict::CannotTell);
        QVERIFY(check_swap(tx.base64().left(160), good_buy(), buying()).verdict == Verdict::CannotTell);

        // A program nobody knows, or the wallet's own account used for something else.
        Tx strange = tx;
        strange.steps.append({address(33), bytes({1})});
        SwapCheck c = check_swap(strange.base64(), good_buy(strange), buying());
        QVERIFY(c.verdict == Verdict::CannotTell && c.amounts_known && c.reason.contains(address(33)));
        // It takes the money as well: that much is certain.
        c = check_swap(strange.base64(), simulated(strange, 9e9, 1e9, {}, {token(kMint, kWallet, 3'400'000'000)}),
                       buying());
        QVERIFY(c.verdict == Verdict::Differs);
        strange = tx;
        strange.steps.append({kSystem, bytes({1, 0, 0, 0})});
        QVERIFY(check_swap(strange.base64(), good_buy(strange), buying()).verdict == Verdict::CannotTell);
    }
};

QTEST_APPLESS_MAIN(TstSwapCheck)
#include "tst_swap_check.moc"
