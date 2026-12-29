// WalletInsight: the spread of a wallet and the flows of its recorded transactions. Figures worked out by hand.

#include "services/wallet/WalletInsight.h"
#include "services/wallet/WalletWorth.h"

#include <QtTest>

#include <cmath>

using namespace fincept::wallet;
using Kind = ParsedActivity::Kind;

#define NEAR(actual, expected, eps)                                                                                    \
    QVERIFY2(std::abs((actual) - (expected)) <= (eps),                                                                 \
             qPrintable(QStringLiteral("%1 != %2").arg(double(actual), 0, 'g', 15).arg(double(expected), 0, 'g', 15)))

namespace {

TokenHolding token(const char* mint, const char* symbol, double amount, bool verified = true) {
    TokenHolding t;
    t.mint = QLatin1String(mint);
    t.symbol = QLatin1String(symbol);
    t.decimals = 6;
    t.amount_raw = QString::number(amount * 1e6, 'f', 0);
    t.verified = verified;
    return t;
}

const QString kSol = QString::fromLatin1(kWrappedSolMint);

/// 10 SOL, 300 AAA, 50 BBB without a price, 7 of an unverified token with one.
WalletBalance wallet() {
    WalletBalance b;
    b.sol_lamports = 10'000'000'000ull;
    b.tokens = {token("mintA", "AAA", 300), token("mintB", "BBB", 50), token("mintX", "FREE", 7, false)};
    return b;
}
QHash<QString, double> prices() {
    return {{kSol, 150}, {"mintA", 1}, {"mintX", 1'000'000}};
}

ParsedActivity act(Kind kind, const QString& asset, const QString& amount, qint64 ms,
                   const char* status = "confirmed") {
    ParsedActivity a;
    a.kind = kind;
    a.asset = asset;
    a.amount_ui = amount;
    a.ts_ms = ms;
    a.status = QLatin1String(status);
    return a;
}

const TokenFlow* find(const FlowRead& r, const char* symbol) {
    for (const TokenFlow& t : r.tokens) {
        if (t.symbol == QLatin1String(symbol))
            return &t;
    }
    return nullptr;
}

} // namespace

class TstWalletInsight : public QObject {
    Q_OBJECT
  private slots:
    void shares_of_what_has_a_price();
    void an_empty_wallet();
    void one_holding();
    void tokens_that_follow_the_dollar();
    void a_symbol_that_two_tokens_share();
    void flows_of_swaps_and_transfers();
    void what_cannot_be_read();
    void tiny_and_broken_amounts();
};

void TstWalletInsight::shares_of_what_has_a_price() {
    const Allocation a = allocation(wallet(), prices());
    NEAR(a.usd, 1800, 1e-9);
    NEAR(a.usd, wallet_worth(wallet(), prices()).usd, 0); // the same total as in the bar above
    QCOMPARE(a.holdings.size(), 2);
    QCOMPARE(a.holdings[0].symbol, QStringLiteral("SOL"));
    NEAR(a.holdings[0].share, 1500.0 / 1800, 1e-12);
    NEAR(a.holdings[1].share, 300.0 / 1800, 1e-12);
    QCOMPARE(a.without_price, QStringList{"BBB"});
    QCOMPARE(a.unknown, 1); // a million dollars each, says its maker
    NEAR(a.effective(), 1 / (25.0 / 36 + 1.0 / 36), 1e-12);

    // The order is that of the values, not of the list.
    const Allocation other = allocation(wallet(), {{kSol, 1}, {"mintA", 2}, {"mintB", 3}});
    QCOMPARE(other.holdings[0].symbol, QStringLiteral("AAA"));
    QCOMPARE(other.holdings[1].symbol, QStringLiteral("BBB"));
    QCOMPARE(other.holdings[2].symbol, QStringLiteral("SOL"));
}

void TstWalletInsight::an_empty_wallet() {
    const Allocation a = allocation({}, prices());
    QVERIFY(a.holdings.isEmpty());
    NEAR(a.usd, 0, 0);
    QVERIFY(std::isnan(a.effective()));
    // Held, but nothing has a price; or a price of zero.
    const Allocation unpriced = allocation(wallet(), {});
    QVERIFY(unpriced.holdings.isEmpty());
    QCOMPARE(unpriced.without_price, QStringList({"SOL", "AAA", "BBB"}));
    const Allocation worthless = allocation(wallet(), {{kSol, 0}});
    QCOMPARE(worthless.holdings.size(), 1);
    NEAR(worthless.holdings[0].share, 0, 0);
    QVERIFY(std::isnan(worthless.effective()));
}

void TstWalletInsight::one_holding() {
    WalletBalance b;
    b.sol_lamports = 1'000'000'000ull;
    const Allocation a = allocation(b, prices());
    NEAR(a.holdings[0].share, 1, 0);
    NEAR(a.effective(), 1, 1e-12);
    // A token without a symbol goes by the start of its address.
    b.tokens = {token("mint1234567890", "", 5)};
    QCOMPARE(allocation(b, {}).without_price.last(), QStringLiteral("mint123456"));
}

void TstWalletInsight::tokens_that_follow_the_dollar() {
    const char* usdc = "EPjFWdd5AufqSSqeM2qN1xzybapC8G4wEGGkZwyTDt1v";
    const char* usdt = "Es9vMFrzaCERmJfrF4H2FYD4KCoNkY11McCe8BenwNYB";
    WalletBalance b = wallet(); // 1500 in SOL, 300 in AAA
    b.tokens.append(token(usdc, "USDC", 900));
    b.tokens.append(token(usdt, "USDT", 300));
    b.tokens.append(token("mintU", "USDC", 5000)); // the name alone is not enough
    QHash<QString, double> p = prices();
    p.insert(usdc, 1);
    p.insert(usdt, 1);
    p.insert("mintU", 0.4);
    const Allocation a = allocation(b, p);
    NEAR(a.usd, 5000, 1e-9);
    NEAR(a.dollar_share, 1200.0 / 5000, 1e-12);
    QCOMPARE(a.holdings[0].mint, QStringLiteral("mintU"));
    QVERIFY(!a.holdings[0].dollar);
    QVERIFY(a.holdings[2].dollar);
    NEAR(allocation(wallet(), prices()).dollar_share, 0, 0);
}

void TstWalletInsight::a_symbol_that_two_tokens_share() {
    WalletBalance b = wallet();
    b.tokens.append(token("mintA2", "AAA", 1));
    const auto now = tokens_now(b, prices());
    QVERIFY(!now.contains("AAA"));
    QVERIFY(!now.contains("FREE")); // not on the verified list
    NEAR(now.value("SOL").held, 10, 1e-12);
    NEAR(now.value("SOL").price, 150, 0);
    NEAR(now.value("BBB").held, 50, 1e-12);
    QVERIFY(std::isnan(now.value("BBB").price));
}

void TstWalletInsight::flows_of_swaps_and_transfers() {
    const QVector<ParsedActivity> list{
        act(Kind::Swap, "SOL → AAA", "2.0000 → 290.00", 5000),
        act(Kind::Swap, "AAA → SOL", "90.0000 → 0.60", 4000),
        act(Kind::Receive, "SOL", "3.0000", 3000),
        act(Kind::Send, "BBB", "25.0000", 2000),
        act(Kind::Receive, "ZZZ", "1000.0000", 1000), // not held any more
        act(Kind::Send, "SOL", "9.0000", 6000, "failed"),
    };
    const FlowRead r = token_flows(list, tokens_now(wallet(), prices()));
    QCOMPARE(r.counted, 5);
    QCOMPARE(r.failed, 1);
    QCOMPARE(r.unread, 0);
    QCOMPARE(r.from_ms, 1000);
    QCOMPARE(r.to_ms, 5000);
    const TokenFlow* sol = find(r, "SOL");
    QVERIFY(sol);
    NEAR(sol->in, 3.6, 1e-12);
    NEAR(sol->out, 2, 1e-12);
    NEAR(sol->net_usd(), 240, 1e-9);
    NEAR(sol->lean(), 1.6 / 5.6, 1e-12);
    NEAR(sol->share_of_held(), 0.16, 1e-12);
    QCOMPARE(sol->times_in, 2);
    QCOMPARE(sol->times_out, 1);
    const TokenFlow* a = find(r, "AAA");
    QVERIFY(a);
    NEAR(a->net(), 200, 1e-9);
    NEAR(a->share_of_held(), 200.0 / 300, 1e-12);
    const TokenFlow* b = find(r, "BBB");
    QVERIFY(b);
    NEAR(b->lean(), -1, 0);
    QVERIFY(std::isnan(b->net_usd()));
    QVERIFY(std::isnan(b->share_of_held())); // it left
    QVERIFY(std::isnan(find(r, "ZZZ")->share_of_held()));
    // Most money moved first (SOL 5.6 × 150, AAA 380 × 1), then those without a price.
    QCOMPARE(r.tokens[0].symbol, QStringLiteral("SOL"));
    QCOMPARE(r.tokens[1].symbol, QStringLiteral("AAA"));
    // Transfers only: 3 SOL came, BBB and ZZZ have no price.
    NEAR(r.received_usd, 450, 1e-9);
    NEAR(r.sent_usd, 0, 0);
    QCOMPARE(r.transfers_without_price, 2);
}

void TstWalletInsight::what_cannot_be_read() {
    // Without a key for parsed transactions every row is like this.
    const FlowRead r = token_flows({act(Kind::Other, "", "", 1000), act(Kind::Other, "", "", 2000)}, {});
    QCOMPARE(r.unread, 2);
    QCOMPARE(r.counted, 0);
    QVERIFY(r.tokens.isEmpty());
    QCOMPARE(r.from_ms, 0);
    QVERIFY(token_flows({}, {}).tokens.isEmpty());
}

void TstWalletInsight::tiny_and_broken_amounts() {
    const FlowRead r = token_flows(
        {
            act(Kind::Receive, "AAA", "1.234e-05", 1000),
            act(Kind::Receive, "AAA", "0", 1000),
            act(Kind::Receive, "AAA", "abc", 1000),
            act(Kind::Receive, "", "5", 1000),
            act(Kind::Swap, "SOL → AAA", " → 12.00", 1000), // only what came back is known
            act(Kind::Swap, "SOL → AAA", " → ", 1000),
            act(Kind::Swap, "SOL", "1", 1000),
            act(Kind::Swap, " → AAA", "1.0 → 2.0", 1000),
        },
        {});
    QCOMPARE(r.counted, 3);
    QCOMPARE(r.unread, 5);
    QCOMPARE(r.tokens.size(), 1);
    NEAR(r.tokens[0].in, 14.00001234, 1e-12);
    QCOMPARE(r.tokens[0].times_in, 3);
    // More came in than is held now: part of it has left again unseen, so there is no share to tell.
    TokenFlow t;
    t.in = 10;
    t.now.held = 5;
    QVERIFY(std::isnan(t.share_of_held()));
    NEAR(TokenFlow().lean(), 0, 0);
}

QTEST_APPLESS_MAIN(TstWalletInsight)
#include "tst_wallet_insight.moc"
