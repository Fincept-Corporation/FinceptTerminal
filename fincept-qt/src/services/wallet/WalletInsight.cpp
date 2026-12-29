#include "services/wallet/WalletInsight.h"

#include "services/wallet/WalletWorth.h"

#include <QSet>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::wallet {

namespace {

const QString& wins_sol() {
    static const QString kSol = QStringLiteral("SOL");
    return kSol;
}

QString wins_name(const TokenHolding& t) {
    return t.symbol.isEmpty() ? t.mint.left(10) : t.symbol;
}

/// "0.5000" or "1.2e-05" as the activity feed writes them; NaN when it is no amount.
double wins_amount(const QString& text) {
    bool ok = false;
    const double v = text.trimmed().toDouble(&ok);
    return ok && std::isfinite(v) && v > 0 ? v : kNotKnown;
}

} // namespace

bool follows_the_dollar(const QString& mint) {
    return mint == QLatin1String("EPjFWdd5AufqSSqeM2qN1xzybapC8G4wEGGkZwyTDt1v") ||
           mint == QLatin1String("Es9vMFrzaCERmJfrF4H2FYD4KCoNkY11McCe8BenwNYB");
}

double Allocation::effective() const {
    double squares = 0;
    for (const HoldingShare& h : holdings)
        squares += h.share * h.share;
    return squares > 0 ? 1 / squares : kNotKnown;
}

Allocation allocation(const WalletBalance& balance, const QHash<QString, double>& price_usd) {
    Allocation a;
    const WalletWorth worth = wallet_worth(balance, price_usd);
    a.usd = worth.usd;
    a.unknown = worth.unknown;
    const auto add = [&](const QString& mint, const QString& symbol, double amount) {
        if (!(amount > 0))
            return;
        const auto price = price_usd.constFind(mint);
        if (price == price_usd.constEnd()) {
            a.without_price.append(symbol);
            return;
        }
        HoldingShare h;
        h.mint = mint;
        h.symbol = symbol;
        h.amount = amount;
        h.usd = amount * price.value();
        h.share = a.usd > 0 ? h.usd / a.usd : 0;
        h.dollar = follows_the_dollar(mint);
        if (h.dollar)
            a.dollar_share += h.share;
        a.holdings.append(h);
    };
    add(QString::fromLatin1(kWrappedSolMint), wins_sol(), balance.sol());
    for (const TokenHolding& t : balance.tokens) {
        if (is_known_token(t))
            add(t.mint, wins_name(t), t.ui_amount());
    }
    std::stable_sort(a.holdings.begin(), a.holdings.end(),
                     [](const HoldingShare& x, const HoldingShare& y) { return x.usd > y.usd; });
    return a;
}

QHash<QString, TokenNow> tokens_now(const WalletBalance& balance, const QHash<QString, double>& price_usd) {
    QHash<QString, TokenNow> out;
    QSet<QString> shared;
    const auto add = [&](const QString& mint, const QString& symbol, double amount) {
        if (out.contains(symbol)) {
            shared.insert(symbol);
            return;
        }
        TokenNow now;
        now.held = amount;
        now.price = price_usd.value(mint, kNotKnown);
        out.insert(symbol, now);
    };
    add(QString::fromLatin1(kWrappedSolMint), wins_sol(), balance.sol());
    for (const TokenHolding& t : balance.tokens) {
        if (is_known_token(t))
            add(t.mint, wins_name(t), t.ui_amount());
    }
    for (const QString& symbol : std::as_const(shared))
        out.remove(symbol);
    return out;
}

double TokenFlow::share_of_held() const {
    return net() > 0 && now.held > 0 && net() <= now.held ? net() / now.held : kNotKnown;
}

FlowRead token_flows(const QVector<ParsedActivity>& activity, const QHash<QString, TokenNow>& now) {
    using Kind = ParsedActivity::Kind;
    static const QString kArrow = QStringLiteral("\u2192");
    FlowRead r;
    const auto flow = [&](const QString& symbol) -> TokenFlow& {
        for (TokenFlow& t : r.tokens) {
            if (t.symbol == symbol)
                return t;
        }
        TokenFlow t;
        t.symbol = symbol;
        t.now = now.value(symbol);
        r.tokens.append(t);
        return r.tokens.last();
    };
    const auto came = [&](const QString& symbol, double amount) {
        TokenFlow& t = flow(symbol);
        t.in += amount;
        ++t.times_in;
    };
    const auto left = [&](const QString& symbol, double amount) {
        TokenFlow& t = flow(symbol);
        t.out += amount;
        ++t.times_out;
    };

    for (const ParsedActivity& a : activity) {
        if (a.status.compare(QLatin1String("failed"), Qt::CaseInsensitive) == 0) {
            ++r.failed;
            continue;
        }
        if (a.kind == Kind::Swap) {
            // "SOL → TOKEN", "0.5000 → 12304.00": what was paid, then what came back. One side alone still counts.
            const QStringList names = a.asset.split(kArrow);
            const QStringList amounts = a.amount_ui.split(kArrow);
            if (names.size() != 2 || amounts.size() != 2) {
                ++r.unread;
                continue;
            }
            const QString paid = names.at(0).trimmed();
            const QString got = names.at(1).trimmed();
            const double paid_amount = paid.isEmpty() ? kNotKnown : wins_amount(amounts.at(0));
            const double got_amount = got.isEmpty() ? kNotKnown : wins_amount(amounts.at(1));
            if (std::isnan(paid_amount) && std::isnan(got_amount)) {
                ++r.unread;
                continue;
            }
            if (std::isfinite(paid_amount))
                left(paid, paid_amount);
            if (std::isfinite(got_amount))
                came(got, got_amount);
        } else {
            const QString symbol = a.asset.trimmed();
            const double amount = wins_amount(a.amount_ui);
            if ((a.kind != Kind::Receive && a.kind != Kind::Send) || symbol.isEmpty() || std::isnan(amount)) {
                ++r.unread;
                continue;
            }
            const bool in = a.kind == Kind::Receive;
            in ? came(symbol, amount) : left(symbol, amount);
            const double usd = amount * now.value(symbol).price;
            if (std::isfinite(usd))
                (in ? r.received_usd : r.sent_usd) += usd;
            else
                ++r.transfers_without_price;
        }
        ++r.counted;
        if (a.ts_ms > 0) {
            r.from_ms = r.from_ms == 0 ? a.ts_ms : std::min(r.from_ms, a.ts_ms);
            r.to_ms = std::max(r.to_ms, a.ts_ms);
        }
    }
    const auto moved = [](const TokenFlow& t) {
        const double usd = (t.in + t.out) * t.now.price;
        return std::isfinite(usd) ? usd : -1.0;
    };
    std::stable_sort(r.tokens.begin(), r.tokens.end(), [&moved](const TokenFlow& x, const TokenFlow& y) {
        const double a = moved(x);
        const double b = moved(y);
        return a != b ? a > b : x.times_in + x.times_out > y.times_in + y.times_out;
    });
    return r;
}

} // namespace fincept::wallet
