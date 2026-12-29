#include "screens/fno/StrategyOrderFlow.h"

#include "core/i18n/MessageTexts.h"
#include "core/logging/Logger.h"
#include "screens/fno/FnoFormat.h"
#include "screens/fno/OrderConfirmDialog.h"
#include "trading/AccountManager.h"
#include "trading/ActionCenter.h"
#include "trading/OrderSourceCapture.h"
#include "trading/OrderThreadPool.h"
#include "trading/OrderWatch.h"
#include "trading/UnifiedTrading.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/notifications/NotificationService.h"

#include <QMessageBox>
#include <QMetaObject>
#include <QPushButton>
#include <QtConcurrent/QtConcurrent>

#include <algorithm>
#include <utility>

namespace fincept::screens::fno {

namespace {

namespace fmt = fincept::ui::formatting;
namespace opt = fincept::services::options;
using fincept::trading::ActionCenter;
using fincept::trading::BasketOrderRequest;
using fincept::trading::BasketOrderResult;
using fincept::trading::BrokerOrderInfo;
using fincept::trading::OrderSide;
using fincept::trading::OrderWatch;
using fincept::trading::UnifiedOrder;
using fincept::trading::UnifiedTrading;
using State = opt::LegOutcome::State;

constexpr const char* kFlowTag = "FnoOrders";
/// OrderWatch reads the book 0.7 s and 5.7 s after an order, then every few seconds.
constexpr int kPatienceMs = 15'000;
constexpr int kMostLines = 20;

/// "BUY 75 NIFTY29DEC2624000CE: filled at ₹102.35"
QString sof_line(const UnifiedOrder& order, const QString& contract, const opt::LegOutcome& leg, const QString& ccy) {
    const QString what =
        StrategyOrderFlow::tr("%1 %2 %3")
            .arg(order.side == OrderSide::Buy ? StrategyOrderFlow::tr("BUY") : StrategyOrderFlow::tr("SELL"),
                 fmt::quantity(order.quantity), contract);
    const QString part =
        StrategyOrderFlow::tr("%1 of %2 filled").arg(fmt::quantity(leg.filled), fmt::quantity(order.quantity));
    const QString why = i18n::message_text(leg.message.trimmed());
    QString state;
    switch (leg.state) {
        case State::Filled:
            state = leg.avg_price > 0 ? StrategyOrderFlow::tr("filled at %1")
                                            .arg(fmt::price_with_symbol(leg.avg_price, fno_price_fmt(ccy)))
                                      : StrategyOrderFlow::tr("filled");
            break;
        case State::Open:
            state = StrategyOrderFlow::tr("still open, %1").arg(part);
            break;
        case State::Cancelled:
            state = why.isEmpty() ? StrategyOrderFlow::tr("cancelled, %1").arg(part)
                                  : StrategyOrderFlow::tr("cancelled, %1 (%2)").arg(part, why);
            break;
        case State::Refused:
            state = why.isEmpty() ? StrategyOrderFlow::tr("refused without a reason")
                                  : StrategyOrderFlow::tr("refused: %1").arg(why);
            break;
        case State::NotSent:
            state = StrategyOrderFlow::tr("not sent");
            break;
        case State::Unknown:
            state = why.isEmpty() ? StrategyOrderFlow::tr("accepted, but not seen in the broker's order book")
                                  : StrategyOrderFlow::tr("no answer, it may have been placed (%1)").arg(why);
            break;
    }
    return StrategyOrderFlow::tr("%1: %2").arg(what, state);
}

} // namespace

StrategyOrderFlow::StrategyOrderFlow(QWidget* screen) : QObject(screen), screen_(screen) {
    patience_.setSingleShot(true);
    patience_.setInterval(kPatienceMs);
    connect(&patience_, &QTimer::timeout, this, &StrategyOrderFlow::report);
    connect(&OrderWatch::instance(), &OrderWatch::book_read, this,
            [this](const QString& account_id, const QVector<BrokerOrderInfo>& book) {
                if (looking_ && account_id == account_id_)
                    on_book(book);
            });
}

void StrategyOrderFlow::set_busy(bool busy) {
    if (busy_ == busy)
        return;
    busy_ = busy;
    emit busy_changed(busy);
}

void StrategyOrderFlow::warn(const QString& title, const QString& text) {
    QMessageBox::warning(screen_, title, text);
}

void StrategyOrderFlow::trade(const StrategyTicket& ticket) {
    if (busy_ || ticket.legs.isEmpty())
        return;
    if (!OrderConfirmDialog::has_account(ticket.broker_id)) {
        warn(tr("Trade Strategy"),
             tr("There is no %1 account to trade this strategy with. Add one under Equity Trading "
                "> Accounts.")
                 .arg(ticket.broker_id));
        return;
    }
    set_busy(true); // the dialog runs an event loop, in which TRADE could be pressed again
    OrderConfirmDialog dialog(ticket, screen_);
    if (dialog.exec() != QDialog::Accepted) {
        set_busy(false);
        return;
    }
    if (dialog.margin())
        emit margin_known(*dialog.margin());
    // The market went on while the window was open.
    StrategyTicket current = ticket;
    QString why = ticket.reprice ? ticket.reprice(current.legs) : QString();
    if (why.isEmpty())
        why = OrderConfirmDialog::objection_to(current.legs, dialog.terms());
    if (!why.isEmpty()) {
        set_busy(false);
        warn(tr("Trade Strategy"), tr("Nothing was sent. %1").arg(why));
        return;
    }
    send(current, dialog.account_id(), dialog.terms());
}

void StrategyOrderFlow::send(const StrategyTicket& ticket, const QString& account_id,
                             const opt::StrategyTerms& chosen) {
    // Who placed it, captured after the confirmation: the agent's while an agent pressed the button.
    opt::StrategyTerms terms = chosen;
    terms.source = fincept::trading::capture_order_source(QStringLiteral("basket"));

    name_ = ticket.name;
    currency_ = ticket.currency;
    account_id_ = account_id;
    simulated_ = terms.paper;
    answers_ = {};
    outcomes_.clear();
    orders_ = opt::strategy_orders(ticket.legs, terms);
    contracts_.clear();
    for (const UnifiedOrder& order : std::as_const(orders_))
        contracts_ << order.symbol;
    BasketOrderRequest basket;
    basket.orders = orders_;
    basket.strategy_name = ticket.name;
    basket.legs_belong_together = true;

    // An account that wants every order approved gets the whole strategy as one entry.
    if (ActionCenter::instance().should_queue(account_id, QStringLiteral("basketorder"))) {
        const QString id = ActionCenter::instance().queue_order(account_id, QStringLiteral("basketorder"),
                                                                ActionCenter::serialize_basket_order(basket));
        set_busy(false);
        if (id.isEmpty())
            warn(tr("Trade Strategy"), tr("The strategy could not be put into the approval queue. Nothing was sent."));
        else
            QMessageBox::information(
                screen_, tr("Waiting for approval"),
                tr("%1 waits in the Action Center for your approval (%2 orders). Nothing has been sent yet.")
                    .arg(name_)
                    .arg(basket.orders.size()));
        return;
    }
    QPointer<StrategyOrderFlow> self = this;
    UnifiedTrading::instance().place_basket_orders(account_id, basket, [self](const BasketOrderResult& answers) {
        if (self)
            self->on_answers(answers);
    });
}

void StrategyOrderFlow::on_answers(const BasketOrderResult& answers) {
    answers_ = answers;
    outcomes_ = opt::strategy_outcomes(orders_, answers_, simulated_, std::nullopt);
    if (simulated_ || answers.successful == 0) {
        report();
        return;
    }
    // Accepted is not filled, nor even kept: margin is checked after the broker has taken the order.
    looking_ = true;
    patience_.start();
    OrderWatch::instance().watch(account_id_);
    fincept::ui::ToastService::instance().post(fincept::ui::ToastService::Severity::Info,
                                               tr("%1: orders sent, checking what fills…").arg(name_),
                                               QStringLiteral("fno"));
}

void StrategyOrderFlow::on_book(const QVector<BrokerOrderInfo>& book) {
    outcomes_ = opt::strategy_outcomes(orders_, answers_, false, book);
    if (opt::tally(outcomes_).waiting == 0)
        report();
}

void StrategyOrderFlow::report() {
    looking_ = false;
    patience_.stop();
    const opt::StrategyTally t = opt::tally(outcomes_);
    LOG_INFO(kFlowTag, QStringLiteral("Strategy of %1 orders: %2 filled, %3 open or unknown, %4 missing")
                           .arg(orders_.size())
                           .arg(t.filled)
                           .arg(t.waiting)
                           .arg(t.missing));
    // What needs attention first.
    QStringList trouble, fine;
    for (qsizetype i = 0; i < orders_.size(); ++i)
        (outcomes_[i].state == State::Filled ? fine : trouble)
            << sof_line(orders_[i], contracts_[i], outcomes_[i], currency_);
    QStringList lines = trouble + fine;
    if (lines.size() > kMostLines) {
        const qsizetype more = lines.size() - kMostLines;
        lines = lines.mid(0, kMostLines) << tr("… and %1 more").arg(more);
    }
    const QString list = lines.join(QLatin1Char('\n'));

    if (t.whole()) {
        set_busy(false);
        QMessageBox::information(screen_, simulated_ ? tr("Paper strategy traded") : tr("Strategy traded"),
                                 tr("Every leg of %1 has filled.\n\n%2").arg(name_, list));
        return;
    }
    if (t.filled + t.waiting == 0) {
        set_busy(false);
        warn(tr("Strategy not traded"),
             tr("No leg of %1 went through. You hold nothing of it.\n\n%2").arg(name_, list));
        return;
    }
    if (answers_.successful == 0) { // the first order got no answer: there is no number to act on
        set_busy(false);
        warn(
            tr("Strategy incomplete"),
            tr("Nobody can say whether the first order of %1 was placed; nothing was sent after it. Look for it in the "
               "broker's order list before you send the strategy again.\n\n%2")
                .arg(name_, list));
        return;
    }
    QMessageBox box(screen_.data());
    box.setWindowTitle(tr("Strategy incomplete"));
    box.setIcon(t.torn() ? QMessageBox::Critical : QMessageBox::Warning);
    box.setText(
        t.torn() ? tr("%1 is INCOMPLETE. What is there now is not the position you confirmed, and it can lose "
                      "more.\n\n%2")
                       .arg(name_, list)
                 : tr("Not every leg of %1 has filled yet. An open order stays until it fills or is cancelled.\n\n%2")
                       .arg(name_, list));
    QString about =
        tr("Take back: open orders are cancelled, and what has filled is closed with market orders, the sold "
           "legs first.");
    if (std::any_of(outcomes_.cbegin(), outcomes_.cend(),
                    [](const opt::LegOutcome& leg) { return leg.state == State::Unknown; }))
        about += QLatin1Char(' ') + tr("An order without an answer cannot be taken back here: look for it in the "
                                       "broker's order list.");
    box.setInformativeText(about);
    auto* undo = box.addButton(tr("Take back what went out"), QMessageBox::DestructiveRole);
    undo->setProperty("fincept_agent_risk", "order");
    auto* keep = box.addButton(tr("Keep it as it is"), QMessageBox::RejectRole);
    box.setDefaultButton(keep);
    box.setEscapeButton(keep);
    box.exec();
    if (box.clickedButton() == undo)
        take_back();
    else
        set_busy(false);
}

void StrategyOrderFlow::take_back() {
    const auto sold = opt::accepted_orders(orders_, answers_, OrderSide::Sell);
    const auto bought = opt::accepted_orders(orders_, answers_, OrderSide::Buy);
    // A sold leg without an answer may be there, and nothing here can buy it back.
    bool unclear = false;
    for (qsizetype i = 0; i < orders_.size(); ++i)
        unclear = unclear || (orders_[i].side == OrderSide::Sell && outcomes_[i].state == State::Unknown &&
                              !answers_.results.value(i).success);
    const QString source = fincept::trading::capture_order_source(QStringLiteral("basket"));
    QPointer<StrategyOrderFlow> self = this;
    (void)QtConcurrent::run(&fincept::trading::order_thread_pool(), [self, account = account_id_, sold, bought, unclear,
                                                                     source]() {
        auto& trading = UnifiedTrading::instance();
        auto done = trading.unwind_basket_legs(account, sold, source);
        // The bought legs are the cover of the sold ones: they stay while one of those does.
        const bool clear = !unclear && std::all_of(done.cbegin(), done.cend(), [](const auto& leg) { return leg.ok; });
        if (clear)
            done += trading.unwind_basket_legs(account, bought, source);
        if (!self)
            return;
        QMetaObject::invokeMethod(
            self,
            [self, done, clear, kept = clear ? 0 : int(bought.size())]() {
                if (!self)
                    return;
                self->set_busy(false);
                QStringList lines;
                bool all = clear;
                for (const auto& leg : done) {
                    all = all && leg.ok;
                    QStringList said;
                    for (const QString& s : {leg.action, leg.error})
                        if (!s.isEmpty())
                            said << i18n::message_text(s);
                    lines << QStringLiteral("%1 %2: %3")
                                 .arg(leg.ok ? QStringLiteral("✓") : QStringLiteral("✗"), leg.symbol,
                                      said.join(QStringLiteral("; ")));
                }
                if (kept > 0)
                    lines << tr(
                        "The bought legs were kept: they cover the sold ones that are, or may be, still there.");
                const QString list = lines.join(QLatin1Char('\n'));
                if (all)
                    QMessageBox::information(self->screen_, tr("Strategy taken back"), list);
                else
                    self->warn(tr("Not everything was taken back"),
                               tr("Check these legs at the broker now.\n\n%1").arg(list));
            },
            Qt::QueuedConnection);
    });
}

} // namespace fincept::screens::fno
