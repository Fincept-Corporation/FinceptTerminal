// src/algo_engine/AlgoPaperSelftest.cpp
#include "algo_engine/AlgoPaperSelftest.h"

#include "algo_engine/AlgoEngine.h"
#include "algo_engine/AlgoMarket.h"
#include "algo_engine/OrderSizing.h"
#include "core/market/MarketSessions.h"
#include "datahub/DataHub.h"
#include "services/markets/MarketDataService.h"
#include "storage/sqlite/Database.h"
#include "trading/AccountManager.h"
#include "trading/PaperTrading.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QJsonArray>
#include <QJsonObject>
#include <QSqlQuery>
#include <QStringList>
#include <QThread>
#include <QUuid>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <stdexcept>

namespace fincept::algo {

namespace {

using fincept::services::algo::AlgoDeployment;
using fincept::services::algo::AlgoStrategy;
namespace pt = fincept::trading;

int aps_failures = 0;

void aps_check(bool ok, const char* what) {
    std::fprintf(stdout, "  %s %s\n", ok ? "PASS" : "FAIL", what);
    std::fflush(stdout);
    if (!ok)
        ++aps_failures;
}

bool aps_near(double a, double b, double eps = 1e-3) {
    return std::abs(a - b) <= eps;
}

bool aps_wait(int timeout_ms, const std::function<bool()>& done) {
    QElapsedTimer t;
    t.start();
    while (!done()) {
        if (t.elapsed() > timeout_ms)
            return false;
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(5);
    }
    return true;
}

void aps_pump(int ms) {
    aps_wait(ms, []() { return false; });
}

QJsonObject aps_rule(const char* op, double value) {
    return QJsonObject{{"indicator", "CLOSE"}, {"params", QJsonObject{}}, {"field", "value"},
                       {"operator", op},       {"compare_mode", "value"}, {"value", value}};
}

// In above 100, out below 50, looked at with every price.
AlgoStrategy aps_strategy(const QString& side) {
    AlgoStrategy s;
    s.id = QStringLiteral("selftest-") + side;
    s.name = QStringLiteral("Self-test ") + side;
    s.timeframe = QStringLiteral("live");
    s.entry_side = side;
    s.entry_conditions = QJsonArray{aps_rule(">", 100)};
    s.exit_conditions = QJsonArray{aps_rule("<", 50)};
    return s;
}

int aps_logged(const QString& deployment_id, const QString& text) {
    QSqlQuery q(fincept::Database::instance().connection());
    q.prepare(QStringLiteral("SELECT COUNT(*) FROM algo_events WHERE deployment_id = ? AND message LIKE ?"));
    q.addBindValue(deployment_id);
    q.addBindValue(QLatin1Char('%') + text + QLatin1Char('%'));
    return q.exec() && q.next() ? q.value(0).toInt() : 0;
}

// A symbol no provider knows, on a market that never closes.
struct ApsMarket {
    QString symbol;
    QString ticker;

    explicit ApsMarket(const QString& name) : symbol(name), ticker(yahoo_symbol_for(name, QString())) {
        const auto* venue = algo_venue(name, QString());
        if (ticker.isEmpty() || !venue || !venue->is_24x7())
            throw std::runtime_error("the made-up symbol is not read as a coin");
    }

    void quote(double price, int seconds_ago = 0) const {
        services::QuoteData q;
        q.symbol = ticker;
        q.price = price;
        q.market_time = QDateTime::currentSecsSinceEpoch() - seconds_ago;
        q.currency = QStringLiteral("USD");
        datahub::DataHub::instance().publish(services::MarketDataService::quote_topic(ticker), QVariant::fromValue(q));
        aps_pump(120); // to the engine thread and back
    }
    // Two bars, which is what the rules need to be looked at: they decide on the second price.
    // For all deployments of the symbol at once: older prices than the last one are ignored.
    // Back when each of them has decided, however long a busy machine takes for it.
    void open_market(double price, const QStringList& deployments) const {
        const auto all = [&deployments](const std::function<bool(const QString&)>& does) {
            return std::all_of(deployments.cbegin(), deployments.cend(), does);
        };
        quote(price, 330);
        aps_wait(5000, [&all]() {
            const auto snaps = AlgoEngine::instance().live_snapshots();
            return all([&snaps](const QString& id) { return snaps.value(id).last_update_ms > 0; });
        });
        quote(price);
        aps_wait(10000, [&all]() {
            return all([](const QString& id) { return aps_logged(id, QStringLiteral("entry_signal:")) > 0; });
        });
    }
    // The price keeps coming, as on a market, until the engine has acted on it.
    bool quote_until(double price, const std::function<bool()>& done) const {
        QElapsedTimer t;
        t.start();
        do {
            quote(price);
        } while (!done() && t.elapsed() < 15000);
        return done();
    }
};

AlgoDeployment aps_deployment(const ApsMarket& market, const QString& portfolio_id, const QString& side) {
    AlgoDeployment d;
    d.id = QStringLiteral("selftest-") + QUuid::createUuid().toString(QUuid::WithoutBraces);
    d.strategy_id = QStringLiteral("selftest-") + side;
    d.strategy_name = QStringLiteral("Self-test ") + side;
    d.symbol = market.symbol;
    d.product_type = QStringLiteral("delivery");
    d.mode = QStringLiteral("paper");
    d.entry_side = side;
    d.broker_id = QString::fromLatin1(pt::kBuiltinPaperBrokerId);
    d.broker_account_id = QString::fromLatin1(pt::kBuiltinPaperAccountId); // prices only
    d.paper_portfolio_id = portfolio_id;
    d.timeframe = QStringLiteral("live");
    d.quantity = 10;
    d.cost_model = CostModel{}.to_json(); // no slippage: the figures below are exact
    return d;
}

double aps_position(const QString& deployment_id) {
    const auto m = AlgoEngine::instance().metrics(deployment_id);
    return m.current_position_side == QLatin1String("SHORT") ? -m.current_position_qty : m.current_position_qty;
}

double aps_held(const QString& portfolio_id) {
    double net = 0;
    for (const auto& p : pt::pt_get_positions(portfolio_id))
        net += p.side == QLatin1String("short") ? -p.quantity : p.quantity;
    return net;
}

struct ApsTrade {
    bool found = false;
    double price = 0, quantity = 0, fees = 0, pnl = 0;
};
ApsTrade aps_trade(const QString& deployment_id, const char* reason) {
    ApsTrade t;
    QSqlQuery q(fincept::Database::instance().connection());
    q.prepare(
        QStringLiteral("SELECT price, quantity, fees, pnl FROM algo_trades WHERE deployment_id = ? AND reason = ?"));
    q.addBindValue(deployment_id);
    q.addBindValue(QString::fromLatin1(reason));
    if (q.exec() && q.next())
        t = {true, q.value(0).toDouble(), q.value(1).toDouble(), q.value(2).toDouble(), q.value(3).toDouble()};
    return t;
}

// The rule to enter still holds when the position is closed by STOP, and the stop itself comes from
// another thread a moment later.
void aps_check_no_reentry(const QString& deployment_id) {
    aps_check(aps_logged(deployment_id, QStringLiteral("entry_signal:")) == 1,
              "and it did not enter again on its way out");
}

bool aps_saved(const QString& deployment_id) {
    QSqlQuery q(fincept::Database::instance().connection());
    q.prepare(QStringLiteral("SELECT 1 FROM algo_deployments WHERE id = ?"));
    q.addBindValue(deployment_id);
    return q.exec() && q.next();
}

QString aps_portfolio(double cash, double fee_rate) {
    const QString name = QStringLiteral("__selftest_algo_paper__");
    const QString tag = QStringLiteral("SELFTEST_ALGO");
    if (const auto left = pt::pt_find_portfolio(name, tag))
        pt::pt_delete_portfolio(left->id);
    return pt::pt_create_portfolio(name, cash, QStringLiteral("USD"), 1.0, QStringLiteral("cross"), fee_rate, tag).id;
}

// The trade is written a moment after the position has changed.
ApsTrade aps_trade_written(const QString& deployment_id, const char* reason) {
    aps_wait(5000, [&]() { return aps_trade(deployment_id, reason).found; });
    return aps_trade(deployment_id, reason);
}

// Started, and past the price history, which does not exist for the symbol.
bool aps_start(const AlgoDeployment& d, const AlgoStrategy& s) {
    AlgoEngine::instance().start_deployment(d, s);
    return aps_wait(40000, [&d]() {
        const auto snap = AlgoEngine::instance().live_snapshots().value(d.id);
        return snap.deployment_id == d.id && aps_logged(d.id, QStringLiteral("price history could not be loaded"));
    });
}

void aps_remove(const AlgoDeployment& d) {
    AlgoEngine::instance().remove_deployment(d.id);
    aps_wait(5000, [&d]() { return !AlgoEngine::instance().active_deployment_ids().contains(d.id); });
    aps_pump(100);
}

// What a run left that did not get to its end, this one included.
void aps_sweep() {
    QStringList ids;
    QSqlQuery q(fincept::Database::instance().connection());
    if (q.exec(QStringLiteral(
            "SELECT id FROM algo_deployments WHERE id LIKE 'selftest-%' UNION "
            "SELECT deployment_id FROM algo_deployment_state WHERE deployment_id LIKE 'selftest-%' UNION "
            "SELECT deployment_id FROM algo_events WHERE deployment_id LIKE 'selftest-%'")))
        while (q.next())
            ids << q.value(0).toString();
    for (const QString& id : AlgoEngine::instance().active_deployment_ids())
        if (id.startsWith(QLatin1String("selftest-")) && !ids.contains(id))
            ids << id;
    for (const QString& id : ids)
        AlgoEngine::instance().remove_deployment(id);
    aps_wait(5000, [&ids]() {
        const auto active = AlgoEngine::instance().active_deployment_ids();
        return std::none_of(ids.cbegin(), ids.cend(), [&active](const QString& id) { return active.contains(id); });
    });
    if (const auto left =
            pt::pt_find_portfolio(QStringLiteral("__selftest_algo_paper__"), QStringLiteral("SELFTEST_ALGO")))
        pt::pt_delete_portfolio(left->id);
}

void aps_books_in_the_account() {
    std::fprintf(stdout, "[1] An entry of 50%% of the capital, booked in the account and closed there by hand\n");
    const QString account = aps_portfolio(100000, 0.001);
    const ApsMarket market(QStringLiteral("FNCPTSELFTESTA-USD"));
    auto d = aps_deployment(market, account, QStringLiteral("BUY"));
    OrderSizing size;
    size.mode = SizeMode::Capital;
    size.value = 50;
    size.capital = 10000;
    d.risk_limits = QJsonObject{{OrderSizing::json_key(), size.to_json()}};
    aps_check(aps_start(d, aps_strategy(QStringLiteral("BUY"))), "the deployment starts without a broker");
    aps_check(aps_saved(d.id), "and is saved, so the Dashboard shows it and a restart goes on with it");
    market.open_market(200, {d.id});
    aps_check(aps_position(d.id) == 0, "it does not fill on the price it decided on");
    market.quote_until(250, [&d]() { return aps_position(d.id) != 0; });
    aps_check(aps_near(aps_position(d.id), 20), "5000 of 10000 buys 20 at the next price, 250");
    aps_check(aps_near(aps_held(account), 20), "the account holds the same 20");
    const auto entry = aps_trade_written(d.id, "entry_signal");
    aps_check(entry.found && aps_near(entry.fees, 5.0), "the fee is the account's: 0.1 % of 5000");
    aps_check(aps_near(pt::pt_get_portfolio(account).balance, 100000 - 5000 - 5, 0.01),
              "the account's cash paid for it");

    const auto by_hand =
        pt::pt_place_order(account, market.ticker, QStringLiteral("sell"), QStringLiteral("market"), 20, 260.0,
                           std::nullopt, true, QStringLiteral("CRYPTO"), QStringLiteral("CNC"));
    pt::pt_fill_order(by_hand.id, 260.0);
    aps_check(aps_wait(12000, [&d]() { return aps_position(d.id) == 0; }), "sold by hand, the deployment is flat too");
    const auto close = aps_trade_written(d.id, "closed_in_account");
    aps_check(close.found && aps_near(close.price, 260) && aps_near(close.pnl, 200 - 5 - 5.2, 0.01),
              "with the price, the fees and the P&L of that sale");
    aps_remove(d);
    pt::pt_delete_portfolio(account);
}

void aps_no_money() {
    std::fprintf(stdout, "[2] An order the account cannot pay for\n");
    const QString account = aps_portfolio(500, 0.0);
    const ApsMarket market(QStringLiteral("FNCPTSELFTESTB-USD"));
    const auto d = aps_deployment(market, account, QStringLiteral("BUY"));
    aps_start(d, aps_strategy(QStringLiteral("BUY")));
    market.open_market(200, {d.id});
    market.quote_until(200, [&d]() { return aps_logged(d.id, QStringLiteral("refused by the paper account")) > 0; });
    aps_check(aps_position(d.id) == 0 && aps_held(account) == 0, "10 x 200 with 500 in cash: nothing is bought");
    aps_check(aps_logged(d.id, QStringLiteral("refused by the paper account")), "and the log says who refused it");
    aps_check(aps_near(pt::pt_get_portfolio(account).balance, 500), "no cash stays locked");
    aps_remove(d);
    pt::pt_delete_portfolio(account);
}

void aps_two_sides() {
    std::fprintf(stdout, "[3] Long and short deployments of one symbol in one account, then STOP\n");
    const QString account = aps_portfolio(100000, 0.0);
    const ApsMarket market(QStringLiteral("FNCPTSELFTESTC-USD"));
    const auto buys = aps_deployment(market, account, QStringLiteral("BUY"));
    const auto sells = aps_deployment(market, account, QStringLiteral("SELL"));
    aps_start(buys, aps_strategy(QStringLiteral("BUY")));
    aps_start(sells, aps_strategy(QStringLiteral("SELL")));
    market.open_market(200, {buys.id, sells.id});
    market.quote_until(200, [&]() { return aps_position(buys.id) != 0 && aps_position(sells.id) != 0; });
    aps_check(aps_near(aps_position(buys.id), 10), "the first one is long 10");
    aps_check(aps_near(aps_position(sells.id), -10), "the second one is short 10");
    aps_check(aps_near(aps_held(account), 0), "the account nets them to nothing");
    aps_pump(6500); // a heartbeat, which compares the deployments with the account
    aps_check(aps_near(aps_position(buys.id), 10) && aps_near(aps_position(sells.id), -10),
              "neither takes the other for a sale by hand");
    AlgoEngine::instance().flatten_and_stop(buys.id);
    aps_pump(200);
    aps_check(market.quote_until(210, [&buys]() { return !AlgoEngine::instance().is_running(buys.id); }),
              "the first one stops");
    const auto exit = aps_trade_written(buys.id, "flatten_on_stop");
    aps_check(exit.found && aps_near(exit.pnl, 100), "after it sold its 10 at 210");
    aps_check_no_reentry(buys.id);
    aps_check(aps_near(aps_held(account), -10), "which leaves the account short 10, the second one's position");
    aps_check(aps_near(aps_position(sells.id), -10), "and the second one goes on");
    aps_remove(buys);
    aps_remove(sells);
    pt::pt_delete_portfolio(account);
}

void aps_stop_while_paused() {
    std::fprintf(stdout, "[4] STOP that closes the position of a paused deployment\n");
    const ApsMarket market(QStringLiteral("FNCPTSELFTESTD-USD"));
    const auto d = aps_deployment(market, QString(), QStringLiteral("BUY")); // a book of its own
    aps_start(d, aps_strategy(QStringLiteral("BUY")));
    market.open_market(200, {d.id});
    market.quote_until(200, [&d]() { return aps_position(d.id) != 0; });
    aps_check(aps_near(aps_position(d.id), 10), "without a paper account it keeps a book of its own");
    AlgoEngine::instance().pause_deployment(d.id);
    aps_pump(200);
    AlgoEngine::instance().flatten_and_stop(d.id);
    aps_pump(200);
    aps_check(market.quote_until(190, [&d]() { return !AlgoEngine::instance().is_running(d.id); }), "it stops");
    const auto exit = aps_trade_written(d.id, "flatten_on_stop");
    aps_check(exit.found && aps_near(exit.price, 190), "after it sold at the next price");
    aps_check_no_reentry(d.id);
    aps_remove(d);
}

} // namespace

int run_algo_paper_selftest() {
    std::fprintf(stdout, "== algo paper account self-test ==\n");
    aps_failures = 0;
    aps_sweep();
    try {
        aps_books_in_the_account();
        aps_no_money();
        aps_two_sides();
        aps_stop_while_paused();
    } catch (const std::exception& e) {
        aps_check(false, e.what());
    }
    aps_sweep();
    std::fprintf(stdout, "%s (%d failure(s))\n", aps_failures == 0 ? "PASS" : "FAIL", aps_failures);
    std::fflush(stdout);
    return aps_failures == 0 ? 0 : 1;
}

} // namespace fincept::algo
