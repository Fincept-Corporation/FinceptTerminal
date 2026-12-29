// src/algo_engine/PaperBook.cpp
#include "algo_engine/PaperBook.h"

#include "algo_engine/AlgoMarket.h"
#include "algo_engine/AlgoProduct.h"
#include "core/logging/Logger.h"
#include "core/market/MarketProfile.h"
#include "core/market/MarketSessions.h"
#include "trading/AccountManager.h"
#include "trading/PaperMarkService.h"
#include "trading/PaperTrading.h"
#include "trading/UnifiedTrading.h"
#include "ui/formatting/NumberFormat.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QMetaObject>
#include <QTimeZone>

#include <algorithm>
#include <cmath>
#include <exception>

namespace fincept::algo::paper_book {

namespace {

// Trades of the account that are looked through for the one that closed a position.
constexpr int64_t kPaperBookTrades = 200;

bool paper_book_same_row(const Row& row, const fincept::trading::PtPosition& p) {
    return p.symbol == row.symbol && p.product.compare(row.product, Qt::CaseInsensitive) == 0;
}

// Money in the account's currency per 1.00 of price.
double paper_book_cash(const Row& row) {
    const double fx = fincept::trading::pt_get_symbol_fx(row.portfolio_id, row.symbol);
    return fx > 0 && std::isfinite(fx) ? fx : 1.0;
}

// The account's screens and its price marking learn of the fill now, not at their next pass.
void paper_book_announce(const QString& portfolio_id) {
    auto& marks = fincept::trading::PaperMarkService::instance();
    QMetaObject::invokeMethod(
        &marks,
        [&marks, portfolio_id]() {
            marks.resync();
            emit marks.portfolio_changed(portfolio_id);
        },
        Qt::QueuedConnection);
}

} // namespace

bool account_has_book(const QString& account_id) {
    if (account_id.isEmpty())
        return false;
    const auto account = fincept::trading::AccountManager::instance().get_account(account_id);
    if (account.paper_portfolio_id.isEmpty())
        return false;
    if (fincept::trading::is_builtin_paper_account(account_id))
        return true;
    return account.trading_mode == QLatin1String("paper") &&
           !fincept::trading::UnifiedTrading::instance().uses_native_paper(account_id);
}

bool ensure_builtin_account(QString* why) {
    auto& accounts = fincept::trading::AccountManager::instance();
    auto account = accounts.builtin_paper_account();
    if (account.paper_portfolio_id.isEmpty()) {
        const QString currency = fincept::ui::formatting::display_currency();
        account =
            accounts.ensure_builtin_paper_account(currency, fincept::core::market::default_paper_balance(currency));
    }
    if (account.paper_portfolio_id.isEmpty()) {
        if (why)
            *why = QCoreApplication::translate("AlgoPaperBook", "The paper account could not be created: the terminal "
                                                                "database is not available.");
        return false;
    }
    auto& marks = fincept::trading::PaperMarkService::instance();
    if (!marks.is_public_tracked(account.paper_portfolio_id))
        marks.track_public_portfolio(account.paper_portfolio_id, QString());
    return true;
}

QString portfolio_of(const QString& paper_portfolio_id, const QString& account_id) {
    if (paper_portfolio_id != of_account())
        return paper_portfolio_id;
    return account_has_book(account_id)
               ? fincept::trading::AccountManager::instance().get_account(account_id).paper_portfolio_id
               : QString();
}

Row row_of(const fincept::services::algo::AlgoDeployment& d) {
    Row row;
    row.portfolio_id = portfolio_of(d.paper_portfolio_id, d.broker_account_id);
    if (row.portfolio_id.isEmpty())
        return row;
    const auto product = algo_order_product(d.product_type).value_or(fincept::trading::ProductType::Delivery);
    row.product = QString::fromLatin1(fincept::trading::product_to_broker_str(product));
    row.exchange = d.exchange.trimmed().toUpper();
    row.symbol = d.symbol.trimmed().toUpper();
    if (fincept::trading::is_builtin_paper_account(d.broker_account_id)) {
        row.symbol = yahoo_symbol_for(d.symbol, d.exchange);
        if (const auto* venue = algo_venue(d.symbol, d.exchange))
            row.exchange = venue->id;
    }
    return row;
}

double held(const Row& row) {
    double net = 0;
    for (const auto& p : fincept::trading::pt_get_positions(row.portfolio_id))
        if (paper_book_same_row(row, p))
            net += p.side == QLatin1String("short") ? -p.quantity : p.quantity;
    return net;
}

std::optional<Close> last_close(const Row& row, PositionSide side, int64_t since_ms) {
    const QLatin1String closing(side == PositionSide::Long ? "sell" : "buy");
    for (const auto& t : fincept::trading::pt_get_trades(row.portfolio_id, kPaperBookTrades)) { // newest first
        if (t.symbol != row.symbol || t.side != closing || !(t.price > 0) || !(t.quantity > 0))
            continue;
        QDateTime at = QDateTime::fromString(t.timestamp, Qt::ISODate);
        if (!at.isValid())
            continue;
        if (at.timeSpec() == Qt::LocalTime) // the paper engine writes UTC
            at = QDateTime(at.date(), at.time(), QTimeZone::UTC);
        if (at.toMSecsSinceEpoch() + 999 < since_ms) // it is written in whole seconds
            return std::nullopt;
        return Close{t.price, t.fee / t.quantity / paper_book_cash(row)};
    }
    return std::nullopt;
}

void prefetch_fx(const Row& row) {
    if (row.valid())
        fincept::trading::PaperMarkService::prepare_symbol_fx(row.portfolio_id, row.symbol, row.exchange);
}

Booking book(const Row& row, const QString& side, double quantity, double price, bool closing, const QString& source) {
    namespace tr = fincept::trading;
    Booking out;
    if (!row.valid()) {
        out.why = QCoreApplication::translate("AlgoPaperBook", "the paper account is not available");
        return out;
    }
    // Cash is booked in the account's currency at a real rate, never 1:1.
    const bool rate_known =
        closing ? tr::PaperMarkService::prepare_close_fx(row.portfolio_id, row.symbol, row.exchange, /*wait_ms=*/0)
                : tr::PaperMarkService::prepare_symbol_fx(row.portfolio_id, row.symbol, row.exchange);
    if (!rate_known) {
        out.outcome = Booking::Outcome::Wait;
        out.why = QCoreApplication::translate("AlgoPaperBook",
                                              "the exchange rate into the currency of the paper account has not "
                                              "arrived yet");
        return out;
    }

    const bool buy = side.compare(QLatin1String("BUY"), Qt::CaseInsensitive) == 0;
    // An exit must not open the opposite position. Two deployments on opposite sides of one
    // symbol net to nothing in the account, though: there the exit of the one restores the other.
    const double net = held(row);
    const bool reduce_only = closing && (buy ? -net : net) >= quantity * (1.0 - 1e-9);
    QString order_id;
    try {
        const auto order = tr::pt_place_order(
            row.portfolio_id, row.symbol, buy ? QStringLiteral("buy") : QStringLiteral("sell"),
            QStringLiteral("market"), quantity, price, std::nullopt, reduce_only, row.exchange, row.product, source);
        order_id = order.id;
        const auto trade = tr::pt_fill_order(order.id, price);
        out.outcome = Booking::Outcome::Booked;
        out.quantity = trade.quantity;
        out.fees = trade.fee / paper_book_cash(row);
    } catch (const std::exception& e) {
        out.why = QString::fromUtf8(e.what());
        LOG_WARN(
            "AlgoEngine",
            logf("Paper account refused an algo order",
                 {{"symbol", row.symbol}, {"side", side}, {"qty", quantity}, {"source", source}, {"error", out.why}}));
        if (!order_id.isEmpty()) { // accepted but not filled: its cash must not stay locked
            try {
                tr::pt_cancel_order(order_id);
            } catch (const std::exception& c) {
                LOG_ERROR("AlgoEngine", logf("Unfilled paper order could not be taken back",
                                             {{"order_id", order_id}, {"error", c.what()}}));
            }
        }
    }
    paper_book_announce(row.portfolio_id);
    return out;
}

} // namespace fincept::algo::paper_book
