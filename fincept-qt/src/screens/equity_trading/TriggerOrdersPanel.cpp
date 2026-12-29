#include "screens/equity_trading/TriggerOrdersPanel.h"

#include "screens/equity_trading/TriggerOrderDialog.h"
#include "trading/AccountManager.h"
#include "trading/BrokerRegistry.h"
#include "trading/DataStreamManager.h"
#include "trading/ExitPlans.h"
#include "trading/OrderThreadPool.h"
#include "trading/UnifiedTrading.h"
#include "trading/instruments/InstrumentService.h"
#include "ui/formatting/DateFormat.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"

#include <QCoreApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrent>

namespace fincept::screens {

using trading::AccountManager;
using trading::ExitPlan;
using trading::ExitPlans;
using trading::GttOrder;
using trading::GttTrigger;
using trading::UnifiedTrading;
namespace fmt = fincept::ui::formatting;

namespace {

enum TriggerCol {
    kTrigSymbol,
    kTrigSide,
    kTrigQty,
    kTrigTrigger,
    kTrigLimit,
    kTrigStatus,
    kTrigCreated,
    kTrigAction,
    kTrigCols
};

bool simulated(const trading::BrokerAccount& account) {
    return account.trading_mode == QLatin1String("paper") &&
           !UnifiedTrading::instance().uses_native_paper(account.account_id);
}

bool still_waiting(const GttOrder& order) {
    return order.status.isEmpty() || order.status.compare(QLatin1String("active"), Qt::CaseInsensitive) == 0;
}

QString status_word(const GttOrder& order) {
    const QString status = order.status.toLower();
    if (still_waiting(order))
        return TriggerOrdersPanel::tr("Waiting");
    if (status == QLatin1String("triggered"))
        return TriggerOrdersPanel::tr("Triggered");
    if (status == QLatin1String("cancelled"))
        return TriggerOrdersPanel::tr("Cancelled");
    if (status == QLatin1String("expired"))
        return TriggerOrdersPanel::tr("Expired");
    return order.status;
}

/// The plan whose stop or target this order is.
std::optional<ExitPlan> plan_behind(const QString& account_id, const QString& gtt_id) {
    for (const ExitPlan& plan : ExitPlans::instance().plans_of(account_id)) {
        if (plan.method == trading::ExitMethod::Trigger && plan.orders.contains(gtt_id))
            return plan;
    }
    return std::nullopt;
}

} // namespace

TriggerOrdersPanel::TriggerOrdersPanel(QWidget* parent) : QWidget(parent) {
    setObjectName("eqTriggerOrders");
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto* bar = new QHBoxLayout;
    bar->setContentsMargins(12, 4, 12, 4);
    bar->setSpacing(8);
    hint_ = new QLabel;
    hint_->setObjectName("eqOeBrokerage");
    hint_->setWordWrap(true);
    bar->addWidget(hint_, 1);
    refresh_btn_ = new QPushButton;
    refresh_btn_->setObjectName("eqApiBtn");
    connect(refresh_btn_, &QPushButton::clicked, this, &TriggerOrdersPanel::refresh);
    bar->addWidget(refresh_btn_);
    new_btn_ = new QPushButton;
    new_btn_->setObjectName("eqApiBtn");
    connect(new_btn_, &QPushButton::clicked, this, &TriggerOrdersPanel::new_requested);
    bar->addWidget(new_btn_);
    layout->addLayout(bar);

    table_ = new QTableWidget;
    table_->setObjectName("eqTable");
    table_->setColumnCount(kTrigCols);
    table_->verticalHeader()->setVisible(false);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setShowGrid(false);
    table_->horizontalHeader()->setStretchLastSection(true);
    layout->addWidget(table_, 1);

    again_ = new QTimer(this);
    again_->setSingleShot(true);
    again_->setInterval(1500);
    connect(again_, &QTimer::timeout, this, &TriggerOrdersPanel::refresh);
    connect(&ExitPlans::instance(), &ExitPlans::changed, this, [this]() {
        if (isVisible())
            again_->start();
    });
    retranslate();
}

void TriggerOrdersPanel::retranslate() {
    refresh_btn_->setText(tr("REFRESH"));
    new_btn_->setText(tr("NEW TRIGGER ORDER"));
    table_->setAccessibleName(tr("Trigger orders"));
    table_->setHorizontalHeaderLabels(
        {tr("Symbol"), tr("Side"), tr("Qty"), tr("Trigger"), tr("Limit"), tr("Status"), tr("Created"), tr("Action")});
    show_orders();
}

void TriggerOrdersPanel::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(event);
}

void TriggerOrdersPanel::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    refresh();
}

bool TriggerOrdersPanel::available(const trading::BrokerAccount& account) {
    if (account.account_id.isEmpty())
        return false;
    const auto* broker = trading::BrokerRegistry::instance().get(account.broker_id);
    return simulated(account) || (broker && broker->profile().trigger_orders);
}

void TriggerOrdersPanel::set_account(const QString& account_id) {
    if (account_id == account_id_)
        return;
    account_id_ = account_id;
    orders_.clear();
    show_orders();
    if (isVisible())
        refresh();
}

void TriggerOrdersPanel::say(const QString& text) {
    hint_->setText(text);
}

void TriggerOrdersPanel::refresh() {
    const int asked = ++asked_;
    if (account_id_.isEmpty())
        return;
    QPointer<TriggerOrdersPanel> self = this;
    (void)QtConcurrent::run(&trading::order_thread_pool(), [self, asked, account_id = account_id_]() {
        const auto list = UnifiedTrading::instance().list_gtts(account_id);
        QMetaObject::invokeMethod(
            QCoreApplication::instance(),
            [self, asked, list]() {
                if (!self || self->asked_ != asked)
                    return;
                if (!list.success || !list.data) {
                    self->say(tr("The trigger orders could not be read: %1").arg(list.error));
                    return; // what was read last stays on show
                }
                self->orders_ = *list.data;
                std::stable_sort(self->orders_.begin(), self->orders_.end(), [](const GttOrder& a, const GttOrder& b) {
                    return still_waiting(a) != still_waiting(b) ? still_waiting(a) : a.created_at > b.created_at;
                });
                self->show_orders();
            },
            Qt::QueuedConnection);
    });
}

void TriggerOrdersPanel::show_orders() {
    say(simulated(AccountManager::instance().get_account(account_id_))
            ? tr("They wait in this paper account until the price gets there, while the terminal is open.")
            : tr("They wait at your broker until the price gets there, also while the terminal is closed."));
    table_->setRowCount(int(orders_.size()));
    for (int row = 0; row < orders_.size(); ++row) {
        const GttOrder& order = orders_[row];
        const auto cell = [&](int col, const QString& text, const QString& color = ui::colors::TEXT_PRIMARY()) {
            auto* item = new QTableWidgetItem(text);
            item->setForeground(QColor(color));
            table_->setItem(row, col, item);
        };
        const GttTrigger first = order.triggers.value(0);
        const auto prices = [&order](double GttTrigger::*price) {
            QStringList out;
            for (const GttTrigger& leg : order.triggers)
                out << (leg.*price > 0 ? fmt::price(leg.*price) : TriggerOrdersPanel::tr("market"));
            return out.join(QStringLiteral(" · "));
        };
        const bool buys = first.side == trading::OrderSide::Buy;
        const bool waiting = still_waiting(order);
        cell(kTrigSymbol,
             order.exchange.isEmpty() ? order.symbol : order.symbol + QStringLiteral(" · ") + order.exchange);
        cell(kTrigSide, buys ? tr("BUY") : tr("SELL"), buys ? ui::colors::POSITIVE() : ui::colors::NEGATIVE());
        cell(kTrigQty, fmt::quantity(first.quantity));
        cell(kTrigTrigger, prices(&GttTrigger::trigger_price));
        cell(kTrigLimit, prices(&GttTrigger::limit_price));
        const auto plan = plan_behind(account_id_, order.gtt_id);
        cell(kTrigStatus, plan ? tr("%1 · protects your position").arg(status_word(order)) : status_word(order),
             waiting ? ui::colors::AMBER() : ui::colors::TEXT_SECONDARY());
        const QDateTime created = QDateTime::fromString(order.created_at, Qt::ISODate);
        cell(kTrigCreated, created.isValid() ? fmt::date_time(created) : order.created_at);

        table_->setCellWidget(row, kTrigAction, nullptr);
        if (!waiting)
            continue;
        auto* actions = new QWidget;
        auto* line = new QHBoxLayout(actions);
        line->setContentsMargins(2, 0, 2, 0);
        line->setSpacing(4);
        const auto button = [&](const QString& text, const char* act, const QString& name) {
            auto* b = new QPushButton(text);
            b->setObjectName("eqTableBtn");
            b->setProperty("act", act);
            b->setProperty("fincept_agent_risk", "order");
            b->setAccessibleName(name);
            line->addWidget(b);
            return b;
        };
        if (!plan) // the stop and target of a position are changed there
            connect(button(tr("EDIT"), "edit", tr("Change the trigger order of %1").arg(order.symbol)),
                    &QPushButton::clicked, this, [this, order]() { change(order); });
        connect(button(tr("CANCEL"), "cancel", tr("Cancel the trigger order of %1").arg(order.symbol)),
                &QPushButton::clicked, this, [this, order]() { cancel(order); });
        line->addStretch();
        table_->setCellWidget(row, kTrigAction, actions);
    }
}

void TriggerOrdersPanel::create(const QString& symbol, const QString& exchange, double last_price) {
    GttOrder order;
    order.symbol = symbol;
    order.exchange = exchange;
    order.last_price = last_price;
    change(order);
}

void TriggerOrdersPanel::change(const GttOrder& now) {
    const auto account = AccountManager::instance().get_account(account_id_);
    if (!available(account)) {
        emit told(tr("This broker's API has no trigger orders."), false);
        return;
    }
    const auto* broker = trading::BrokerRegistry::instance().get(account.broker_id);
    const auto profile = broker ? broker->profile() : trading::BrokerProfile{};
    TriggerOrderDialog::Terms terms;
    terms.live = account.trading_mode == QLatin1String("live");
    terms.one_cancels_other = simulated(account) || profile.trigger_orders_oco;
    for (const auto& product : profile.product_types) {
        if (simulated(account) || profile.trigger_orders_intraday || product.value != trading::ProductType::Intraday)
            terms.products.append(product);
    }
    if (terms.products.isEmpty())
        terms.products = {{tr("Delivery"), trading::ProductType::Delivery},
                          {tr("Intraday"), trading::ProductType::Intraday}};
    if (const auto listing =
            trading::InstrumentService::instance().resolve(now.symbol, account.broker_id, now.exchange)) {
        terms.tick = listing->tick_size;
        terms.option = listing->instrument_type == trading::InstrumentType::CE ||
                       listing->instrument_type == trading::InstrumentType::PE;
    }
    GttOrder order = now;
    if (const auto* stream = trading::DataStreamManager::instance().stream_for(account_id_)) {
        const double last = stream->cached_quote(now.exchange + QLatin1Char(':') + now.symbol).ltp;
        order.last_price = last > 0 ? last : now.last_price;
    }
    if (const auto wanted = TriggerOrderDialog::ask(this, order, terms))
        send(*wanted);
}

void TriggerOrdersPanel::run(std::function<QString()> call, const QString& done) {
    QPointer<TriggerOrdersPanel> self = this;
    (void)QtConcurrent::run(&trading::order_thread_pool(), [self, call = std::move(call), done]() {
        const QString problem = call();
        QMetaObject::invokeMethod(
            QCoreApplication::instance(),
            [self, problem, done]() {
                if (!self)
                    return;
                emit self->told(problem.isEmpty() ? done : problem, problem.isEmpty());
                self->refresh();
            },
            Qt::QueuedConnection);
    });
}

void TriggerOrdersPanel::send(const GttOrder& order) {
    const QString account_id = account_id_;
    if (order.gtt_id.isEmpty())
        run(
            [account_id, order]() {
                const auto answer = UnifiedTrading::instance().place_gtt(account_id, order, QStringLiteral("ticket"));
                return answer.success ? QString() : tr("The trigger order was not placed: %1").arg(answer.error);
            },
            tr("Trigger order placed: %1").arg(order.symbol));
    else
        run(
            [account_id, order]() {
                const auto answer = UnifiedTrading::instance().modify_gtt(account_id, order.gtt_id, order);
                return answer.success ? QString() : tr("The trigger order was not changed: %1").arg(answer.error);
            },
            tr("Trigger order changed: %1").arg(order.symbol));
}

void TriggerOrdersPanel::cancel(const GttOrder& order) {
    const auto plan = plan_behind(account_id_, order.gtt_id);
    const QString question =
        plan ? tr("This order protects your position in %1. Without it the position has no stop.\n\n"
                  "Cancel it?")
                   .arg(order.symbol)
             : tr("Cancel the trigger order of %1?").arg(order.symbol);
    if (QMessageBox::question(this, tr("Cancel trigger order"), question, QMessageBox::Yes | QMessageBox::No,
                              QMessageBox::No) != QMessageBox::Yes)
        return;
    if (plan) {
        ExitPlans::instance().cancel(plan->id); // the list is read again when it is gone
        return;
    }
    run(
        [account_id = account_id_, id = order.gtt_id]() {
            const auto answer = UnifiedTrading::instance().cancel_gtt(account_id, id);
            return answer.success ? QString() : tr("The trigger order was not cancelled: %1").arg(answer.error);
        },
        tr("Trigger order cancelled: %1").arg(order.symbol));
}

} // namespace fincept::screens
