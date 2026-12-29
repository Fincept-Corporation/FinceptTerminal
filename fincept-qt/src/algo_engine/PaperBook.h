// src/algo_engine/PaperBook.h
#pragma once
// The fills of a paper deployment in the paper account of the terminal.
//
// A deployment keeps its own position and P&L. Booked in the paper account as well, its trades
// use that account's cash, pay its fees, are refused when the money or the exchange's rules do
// not allow them, and show among the positions in Equity Trading. The account holds one
// position per symbol, whoever opened it: closed there by hand, or squared off at the end of
// the session, it is gone for the deployment too (last_close() says at which price).
//
// Any thread; the paper engine has its own lock.

#include "algo_engine/AlgoEngineTypes.h"
#include "services/algo_trading/AlgoTradingTypes.h"

#include <QString>

#include <cstdint>
#include <optional>

namespace fincept::algo::paper_book {

/// Value of AlgoDeployment::paper_portfolio_id: the paper account of the deployment's own
/// account. By name, because a reset of that account gives it a new portfolio.
inline QString of_account() {
    return QStringLiteral("account");
}

/// Portfolio behind AlgoDeployment::paper_portfolio_id; empty when the deployment keeps only its
/// own book, or when the account has no paper portfolio (any more).
QString portfolio_of(const QString& paper_portfolio_id, const QString& account_id);

/// Has the account a paper portfolio that is marked and settled now? A broker account that was
/// switched to live, or whose paper trading happens at the broker, has none.
bool account_has_book(const QString& account_id);

/// The built-in paper account, made on first use with cash in the user's display currency (it
/// belongs to no broker). False with `why` when it could not be created. GUI thread.
bool ensure_builtin_account(QString* why = nullptr);

/// The row of the paper account a deployment trades: symbol, exchange and product as that
/// account stores them (the built-in one: Yahoo's spelling).
struct Row {
    QString portfolio_id;
    QString symbol;
    QString exchange;
    QString product;
    bool valid() const { return !portfolio_id.isEmpty() && !symbol.isEmpty(); }
};
Row row_of(const fincept::services::algo::AlgoDeployment& deployment);

/// What the account holds in that row: + long, - short.
double held(const Row& row);

/// The newest trade of the account that closed (part of) a `side` position since `since_ms`.
struct Close {
    double price = 0;
    double fees_per_unit = 0; ///< in the price's currency
};
std::optional<Close> last_close(const Row& row, PositionSide side, int64_t since_ms);

struct Booking {
    enum class Outcome {
        Booked,
        Wait,   ///< the exchange rate the cash is booked at has not arrived: ask again
        Refused ///< the account does not take it (cash, exchange rules)
    };
    Outcome outcome = Outcome::Refused;
    QString why;         ///< for the user, unless booked
    double quantity = 0; ///< what was filled
    double fees = 0;     ///< charged by the account, in the price's currency
};

/// Fill a market order for `quantity` at `price`. `side`: "BUY" / "SELL"; `closing`: it ends or
/// reduces the deployment's position. `source`: audit provenance (algo:<id>, algo_exit:<id>).
Booking book(const Row& row, const QString& side, double quantity, double price, bool closing, const QString& source);

/// Asks for the exchange rate the first order will need, so that it is there by then.
void prefetch_fx(const Row& row);

} // namespace fincept::algo::paper_book
