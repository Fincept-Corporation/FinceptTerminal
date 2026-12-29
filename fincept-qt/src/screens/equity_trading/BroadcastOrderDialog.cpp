// BroadcastOrderDialog.cpp — multi-account order broadcast
#include "screens/equity_trading/BroadcastOrderDialog.h"

#include "screens/equity_trading/EquityTypes.h"
#include "trading/AccountManager.h"
#include "trading/ActionCenter.h"
#include "trading/BrokerRegistry.h"
#include "trading/OrderSourceCapture.h"
#include "trading/OrderThreadPool.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"

#include <QHBoxLayout>
#include <QMetaObject>
#include <QPointer>
#include <QScrollArea>
#include <QtConcurrent/QtConcurrent>

namespace fincept::screens::equity {

using namespace fincept::ui;
using namespace fincept::trading;
namespace fmt = fincept::ui::formatting;

BroadcastOrderDialog::BroadcastOrderDialog(const trading::UnifiedOrder& order, QWidget* parent)
    : QDialog(parent), order_(order) {
    setWindowTitle(tr("Broadcast Order"));
    setMinimumSize(450, 380);
    setStyleSheet(QString("QDialog { background: %1; color: %2; }"
                          "QCheckBox { color: %2; font-size: " + fincept::ui::fonts::px(-2) + "px; spacing: 6px; }"
                          "QCheckBox::indicator { width: 14px; height: 14px; }"
                          "QLabel#header { color: %3; font-size: " + fincept::ui::fonts::px(0) + "px; font-weight: 700; }"
                          "QLabel#orderInfo { color: %4; font-size: " + fincept::ui::fonts::px(-3) + "px; }"
                          "QLabel#resultOk { color: %5; font-size: " + fincept::ui::fonts::px(-3) + "px; }"
                          "QLabel#resultErr { color: %6; font-size: " + fincept::ui::fonts::px(-3) + "px; }"
                          "QPushButton { padding: 8px 16px; font-weight: 700; font-size: " + fincept::ui::fonts::px(-2) + "px; border-radius: 2px; }")
                      .arg(colors::BG_SURFACE(), colors::TEXT_PRIMARY(), colors::AMBER(), colors::TEXT_SECONDARY(),
                           colors::POSITIVE(), colors::NEGATIVE()));
    setup_ui();
}

void BroadcastOrderDialog::setup_ui() {
    auto* root = new QVBoxLayout(this);
    root->setSpacing(10);
    root->setContentsMargins(16, 16, 16, 16);

    // Header
    header_label_ = new QLabel(tr("BROADCAST ORDER"));
    header_label_->setObjectName("header");
    root->addWidget(header_label_);

    // Order summary
    const QString side_str = order_.side == OrderSide::Buy ? tr("BUY") : tr("SELL");
    const QString type_str = order_type_str(order_.order_type);
    // The limit in the exchange's quote currency (venue table; a segment it does not
    // list gets no unit rather than a guessed one).
    const auto px = [this](double price) {
        return fmt::price_with_symbol(price,
                                      fmt::instrument_for_symbol(order_.symbol, exchange_currency(order_.exchange)));
    };
    QString text = QString("%1  %2  x%3  %4  @ %5")
                       .arg(side_str, order_.symbol, format_quantity(order_.quantity), type_str,
                            order_.price > 0 ? px(order_.price) : tr("MKT"));
    if (order_.stop_price > 0)
        text += QStringLiteral("  ") + tr("trigger %1").arg(px(order_.stop_price));
    if (order_.stop_loss > 0)
        text += QStringLiteral("\n") + tr("Stop loss %1").arg(px(order_.stop_loss));
    if (order_.take_profit > 0)
        text += QStringLiteral("\n") + tr("Take profit %1").arg(px(order_.take_profit));
    auto* info = new QLabel(text);
    info->setObjectName("orderInfo");
    root->addWidget(info);

    // Separator
    auto* sep = new QWidget(this);
    sep->setFixedHeight(1);
    sep->setStyleSheet(QString("background: %1;").arg(colors::BORDER_MED()));
    root->addWidget(sep);

    // Select All
    select_all_cb_ = new QCheckBox(tr("Select All"));
    select_all_cb_->setStyleSheet(QString("QCheckBox { color: %1; font-weight: 700; }").arg(colors::AMBER()));
    connect(select_all_cb_, &QCheckBox::toggled, this, &BroadcastOrderDialog::on_select_all);
    root->addWidget(select_all_cb_);

    // Scrollable account list
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setStyleSheet(
        QString("QScrollArea { border: 1px solid %1; background: %2; }").arg(colors::BORDER_MED(), colors::BG_BASE()));

    auto* list_widget = new QWidget(this);
    auto* list_layout = new QVBoxLayout(list_widget);
    list_layout->setContentsMargins(8, 8, 8, 8);
    list_layout->setSpacing(4);

    const auto accounts = AccountManager::instance().active_accounts();
    for (const auto& account : accounts) {
        auto* broker = BrokerRegistry::instance().get(account.broker_id);
        const QString broker_name = broker ? broker->profile().display_name : account.broker_id;
        const QString mode_tag = account.trading_mode == "live" ? tr("[LIVE]") : tr("[PAPER]");
        const QString text = QString("%1  [%2]  %3").arg(account.display_name, broker_name, mode_tag);

        auto* cb = new QCheckBox(text);
        // Color-code by connection state
        if (account.state == ConnectionState::Connected)
            cb->setStyleSheet(QString("QCheckBox { color: %1; }").arg(colors::TEXT_PRIMARY()));
        else
            cb->setStyleSheet(QString("QCheckBox { color: %1; }").arg(colors::TEXT_SECONDARY()));

        list_layout->addWidget(cb);
        account_cbs_.append(cb);
        account_ids_.append(account.account_id);

        // Connect each checkbox to update Select All state
        connect(cb, &QCheckBox::toggled, this, [this](bool) {
            bool all_checked = true;
            for (auto* c : account_cbs_) {
                if (!c->isChecked()) {
                    all_checked = false;
                    break;
                }
            }
            select_all_cb_->blockSignals(true);
            select_all_cb_->setChecked(all_checked);
            select_all_cb_->blockSignals(false);
        });
    }

    list_layout->addStretch();
    scroll->setWidget(list_widget);
    root->addWidget(scroll, 1);

    // Results area (hidden initially)
    results_widget_ = new QWidget(this);
    results_layout_ = new QVBoxLayout(results_widget_);
    results_layout_->setContentsMargins(0, 0, 0, 0);
    results_layout_->setSpacing(2);
    results_widget_->hide();
    root->addWidget(results_widget_);

    // Status
    status_label_ = new QLabel("");
    status_label_->setObjectName("orderInfo");
    root->addWidget(status_label_);

    // Buttons
    auto* btn_row = new QHBoxLayout;
    btn_row->addStretch();

    cancel_btn_ = new QPushButton(tr("CANCEL"));
    cancel_btn_->setStyleSheet(
        QString("QPushButton { background: %1; color: %2; }").arg(colors::BG_RAISED(), colors::TEXT_PRIMARY()));
    connect(cancel_btn_, &QPushButton::clicked, this, &QDialog::reject);
    btn_row->addWidget(cancel_btn_);

    place_btn_ = new QPushButton(order_.side == OrderSide::Buy ? tr("PLACE BUY") : tr("PLACE SELL"));
    place_btn_->setProperty("fincept_agent_risk", "order");
    place_btn_->setStyleSheet(
        QString("QPushButton { background: %1; color: %2; }")
            .arg(order_.side == OrderSide::Buy ? colors::POSITIVE() : colors::NEGATIVE(), colors::TEXT_ON_ACCENT()));
    connect(place_btn_, &QPushButton::clicked, this, &BroadcastOrderDialog::on_place_order);
    btn_row->addWidget(place_btn_);

    root->addLayout(btn_row);
}

void BroadcastOrderDialog::on_select_all(bool checked) {
    for (auto* cb : account_cbs_)
        cb->setChecked(checked);
}

void BroadcastOrderDialog::on_place_order() {
    // Collect selected account IDs
    QStringList selected;
    for (int i = 0; i < account_cbs_.size(); ++i) {
        if (account_cbs_[i]->isChecked())
            selected.append(account_ids_[i]);
    }

    if (selected.isEmpty()) {
        status_label_->setText(tr("Select at least one account"));
        status_label_->setStyleSheet(QString("color: %1;").arg(colors::NEGATIVE()));
        return;
    }

    // Provenance (UnifiedOrder::source), captured on the GUI thread at PLACE: the agent's
    // while an agent pressed it, else the ticket — the orders run on a worker.
    auto sourced = order_;
    sourced.source = fincept::trading::capture_order_source(QStringLiteral("ticket"));

    // Semi-Auto gate (headless): each account's mode is independent, so queue
    // orders for Semi-Auto accounts (they surface in the status-bar popover) and
    // broadcast only the Auto accounts immediately.
    QStringList immediate;
    int queued = 0;
    int queue_failed = 0;
    for (const QString& acct : selected) {
        if (ActionCenter::instance().should_queue(acct, "placeorder")) {
            const QString pid =
                ActionCenter::instance().queue_order(acct, "placeorder", ActionCenter::serialize_unified_order(sourced));
            if (!pid.isEmpty())
                ++queued;
            else
                ++queue_failed;
        } else {
            immediate.append(acct);
        }
    }
    if (immediate.isEmpty()) {
        // queued == 0: every queue attempt failed — nothing was sent or queued. Say so and
        // leave the dialog live so the user can retry instead of believing the order is pending.
        const bool none_queued = (queued == 0);
        status_label_->setText(none_queued ? tr("Could not queue the order for approval — nothing was sent")
                               : queue_failed > 0
                                   ? tr("%1 order(s) queued for approval; %2 could not be queued")
                                         .arg(queued)
                                         .arg(queue_failed)
                                   : tr("%1 order(s) queued for approval").arg(queued));
        status_label_->setStyleSheet(QString("color: %1;").arg(none_queued ? colors::NEGATIVE() : colors::AMBER()));
        if (none_queued)
            return;
        // Lock the dialog: a second PLACE would queue the same order AGAIN (each queued
        // copy executes on approval). Switch the button to DONE like the broadcast path.
        select_all_cb_->setEnabled(false);
        for (auto* cb : account_cbs_)
            cb->setEnabled(false);
        results_shown_ = true;
        place_btn_->setText(tr("DONE"));
        disconnect(place_btn_, &QPushButton::clicked, this, &BroadcastOrderDialog::on_place_order);
        connect(place_btn_, &QPushButton::clicked, this, &QDialog::accept);
        return;
    }

    // Disable UI during placement
    place_btn_->setEnabled(false);
    select_all_cb_->setEnabled(false);
    for (auto* cb : account_cbs_)
        cb->setEnabled(false);

    QString placing = queued > 0
                          ? tr("Placing %1 order(s); %2 queued for approval...").arg(immediate.size()).arg(queued)
                          : tr("Placing order across %1 account(s)...").arg(immediate.size());
    if (queue_failed > 0)
        placing += tr(" (%1 could not be queued)").arg(queue_failed);
    status_label_->setText(placing);
    status_label_->setStyleSheet(QString("color: %1;").arg(colors::AMBER()));

    // Run broadcast on background thread (P1: never block UI)
    QPointer<BroadcastOrderDialog> self = this;
    auto order_copy = sourced;
    (void)QtConcurrent::run(&fincept::trading::order_thread_pool(), [self, immediate, order_copy, queued]() {
        auto results = UnifiedTrading::instance().broadcast_order(immediate, order_copy);
        if (!self)
            return; // QMetaObject::invokeMethod asserts on a null receiver (dialog closed mid-flight)
        QMetaObject::invokeMethod(
            self,
            [self, results, queued]() {
                if (!self)
                    return;
                self->show_results(results);
                // show_results() summarises only the immediate placements; keep the
                // Semi-Auto accounts' queued orders visible in the final status line.
                if (queued > 0)
                    self->status_label_->setText(
                        self->status_label_->text() + self->tr("  ·  %1 queued for approval").arg(queued));
                emit self->broadcast_completed(results);
            },
            Qt::QueuedConnection);
    });
}

void BroadcastOrderDialog::show_results(const QVector<UnifiedTrading::BroadcastResult>& results) {
    // Clear old results
    while (results_layout_->count() > 0) {
        auto* item = results_layout_->takeAt(0);
        if (item->widget())
            item->widget()->deleteLater();
        delete item;
    }

    int success_count = 0;
    int fail_count = 0;

    for (const auto& r : results) {
        const QString mode_str = r.response.mode.isEmpty() ? "" : QString(" [%1]").arg(r.response.mode.toUpper());
        QString text;
        QString obj_name;
        if (r.response.success) {
            text = QString("%1 %2 %3: %4")
                       .arg(QString::fromUtf8("\xe2\x9c\x93"), r.display_name, mode_str, // checkmark
                            r.response.order_id.isEmpty() ? r.response.message : "Order #" + r.response.order_id);
            obj_name = "resultOk";
            ++success_count;
        } else {
            text = QString("%1 %2 %3: %4")
                       .arg(QString::fromUtf8("\xe2\x9c\x97"), r.display_name, mode_str, r.response.message); // X mark
            obj_name = "resultErr";
            ++fail_count;
        }
        auto* label = new QLabel(text);
        label->setObjectName(obj_name);
        label->setWordWrap(true);
        results_layout_->addWidget(label);
    }

    results_widget_->show();

    // Update status
    if (fail_count == 0) {
        status_label_->setText(tr("All %1 orders placed successfully").arg(success_count));
        status_label_->setStyleSheet(QString("color: %1;").arg(colors::POSITIVE()));
    } else if (success_count == 0) {
        status_label_->setText(tr("All %1 orders failed").arg(fail_count));
        status_label_->setStyleSheet(QString("color: %1;").arg(colors::NEGATIVE()));
    } else {
        status_label_->setText(tr("%1 succeeded, %2 failed").arg(success_count).arg(fail_count));
        status_label_->setStyleSheet(QString("color: %1;").arg(colors::WARNING()));
    }

    // Re-enable close
    results_shown_ = true;
    place_btn_->setText(tr("DONE"));
    place_btn_->setEnabled(true);
    disconnect(place_btn_, &QPushButton::clicked, this, &BroadcastOrderDialog::on_place_order);
    connect(place_btn_, &QPushButton::clicked, this, &QDialog::accept);
}

void BroadcastOrderDialog::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange)
        retranslateUi();
    QDialog::changeEvent(event);
}

void BroadcastOrderDialog::retranslateUi() {
    setWindowTitle(tr("Broadcast Order"));
    if (header_label_)
        header_label_->setText(tr("BROADCAST ORDER"));
    if (select_all_cb_)
        select_all_cb_->setText(tr("Select All"));
    if (cancel_btn_)
        cancel_btn_->setText(tr("CANCEL"));
    // place_btn_ becomes "DONE" once results are shown; before that it reflects
    // the order side. Account rows + result lines are data compositions and are
    // left as-is (re-rendered on the next broadcast).
    if (place_btn_) {
        if (results_shown_)
            place_btn_->setText(tr("DONE"));
        else
            place_btn_->setText(order_.side == trading::OrderSide::Buy ? tr("PLACE BUY") : tr("PLACE SELL"));
    }
}

} // namespace fincept::screens::equity
