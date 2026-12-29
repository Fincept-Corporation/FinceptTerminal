#include "screens/equity_trading/TriggerOrderDialog.h"

#include "trading/ExitPlan.h"
#include "trading/brokers/MarketProtection.h"
#include "ui/formatting/AmountInput.h"
#include "ui/theme/Theme.h"

#include <QComboBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>

namespace fincept::screens {

using trading::GttOrder;
using trading::GttOrderType;
using trading::GttTrigger;
using trading::OrderSide;
namespace fmt = fincept::ui::formatting;

std::optional<GttOrder> TriggerOrderDialog::ask(QWidget* parent, const GttOrder& order, const Terms& terms) {
    TriggerOrderDialog dialog(parent, order, terms);
    return dialog.exec() == QDialog::Accepted ? std::optional(dialog.order_) : std::nullopt;
}

TriggerOrderDialog::TriggerOrderDialog(QWidget* parent, const GttOrder& order, const Terms& terms)
    : QDialog(parent), order_(order), terms_(terms) {
    const bool is_new = order.gtt_id.isEmpty();
    setWindowTitle(is_new ? tr("New trigger order") : tr("Change trigger order"));
    setMinimumWidth(400);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(18, 16, 18, 16);
    layout->setSpacing(10);

    QStringList about{order.symbol, order.exchange};
    about.removeAll(QString());
    if (order.last_price > 0)
        about << tr("now %1").arg(fmt::price(order.last_price));
    auto* what = new QLabel(about.join(QStringLiteral(" · ")));
    what->setStyleSheet(QString("color:%1;font-weight:700;").arg(ui::colors::TEXT_PRIMARY()));
    layout->addWidget(what);

    side_ = new QComboBox;
    side_->addItem(tr("Buy"), int(OrderSide::Buy));
    side_->addItem(tr("Sell"), int(OrderSide::Sell));
    kind_ = new QComboBox;
    kind_->addItem(tr("One trigger"), 1);
    if (terms.one_cancels_other || order.triggers.size() == 2)
        kind_->addItem(tr("Stop and target, one cancels the other"), 2);
    product_ = new QComboBox;
    for (const auto& product : terms.products)
        product_->addItem(product.label, int(product.value));
    quantity_ = new QLineEdit;
    form_ = new QFormLayout;
    form_->addRow(tr("Side"), side_);
    form_->addRow(tr("Kind"), kind_);
    form_->addRow(tr("Product"), product_);
    form_->addRow(tr("Quantity"), quantity_);
    for (int i = 0; i < 2; ++i) {
        trigger_[i] = new QLineEdit;
        limit_[i] = new QLineEdit;
        limit_[i]->setPlaceholderText(tr("A little beyond the trigger"));
        form_->addRow(QStringLiteral(" "), trigger_[i]); // named by review()
        form_->addRow(QStringLiteral(" "), limit_[i]);
    }
    layout->addLayout(form_);

    outlook_ = new QLabel;
    outlook_->setWordWrap(true);
    layout->addWidget(outlook_);
    message_ = new QLabel;
    message_->setWordWrap(true);
    message_->setStyleSheet(QString("color:%1;").arg(ui::colors::WARNING()));
    layout->addWidget(message_);

    send_ = new QPushButton(is_new ? (terms.live ? tr("PLACE LIVE ORDER") : tr("PLACE ORDER"))
                                   : (terms.live ? tr("CHANGE LIVE ORDER") : tr("CHANGE ORDER")));
    send_->setProperty("fincept_agent_risk", "order");
    auto* leave = new QPushButton(is_new ? tr("CANCEL") : tr("KEEP AS IT IS"));
    leave->setDefault(true); // Enter never sends an order
    auto* buttons = new QHBoxLayout;
    buttons->addStretch();
    buttons->addWidget(leave);
    buttons->addWidget(send_);
    layout->addLayout(buttons);

    if (!order.triggers.isEmpty()) {
        const GttTrigger& first = order.triggers.first();
        const auto text = [](double value) { return value > 0 ? fmt::amount_input_text(value) : QString(); };
        side_->setCurrentIndex(side_->findData(int(first.side)));
        kind_->setCurrentIndex(order.triggers.size() == 2 ? 1 : 0);
        product_->setCurrentIndex(std::max(0, product_->findData(int(first.product))));
        quantity_->setText(text(first.quantity));
        for (int i = 0; i < 2 && i < order.triggers.size(); ++i) {
            trigger_[i]->setText(text(order.triggers[i].trigger_price));
            limit_[i]->setText(text(order.triggers[i].limit_price));
        }
        // What it is for does not change; another one would be another order.
        side_->setEnabled(false);
        kind_->setEnabled(false);
        product_->setEnabled(false);
    }
    // A limit keeps its distance when its trigger is moved, until it is typed over: a stop at 90 with
    // the limit of one at 95 would never sell.
    for (int i = 0; i < 2 && i < order.triggers.size(); ++i) {
        const GttTrigger& leg = order.triggers[i];
        if (leg.limit_price <= 0)
            continue;
        const double distance = leg.limit_price - leg.trigger_price;
        connect(limit_[i], &QLineEdit::textEdited, this, [this, i]() { own_limit_[i] = true; });
        connect(trigger_[i], &QLineEdit::textChanged, this, [this, i, distance]() {
            const fmt::AmountInput trigger = fmt::read_number_input(trigger_[i]->text());
            if (own_limit_[i] || !trigger.ok() || !(*trigger.value > 0))
                return;
            const double tick = terms_.tick > 0 ? terms_.tick : 0.01;
            const double limit = std::round((*trigger.value + distance) / tick) * tick;
            limit_[i]->setText(limit > 0 ? fmt::amount_input_text(limit) : QString());
        });
    }
    for (QComboBox* box : {side_, kind_, product_})
        connect(box, &QComboBox::currentIndexChanged, this, &TriggerOrderDialog::review);
    for (QLineEdit* edit : {quantity_, trigger_[0], trigger_[1], limit_[0], limit_[1]})
        connect(edit, &QLineEdit::textChanged, this, &TriggerOrderDialog::review);
    connect(leave, &QPushButton::clicked, this, &QDialog::reject);
    connect(send_, &QPushButton::clicked, this, &QDialog::accept);
    review();
}

void TriggerOrderDialog::review() {
    const bool both = kind_->currentData().toInt() == 2;
    const auto name = [this](QWidget* field, const QString& text) {
        if (auto* label = qobject_cast<QLabel*>(form_->labelForField(field)))
            label->setText(text);
        field->setAccessibleName(text);
    };
    name(trigger_[0], both ? tr("Stop trigger") : tr("Trigger price"));
    name(limit_[0], both ? tr("Stop limit") : tr("Limit price"));
    name(trigger_[1], tr("Target trigger"));
    name(limit_[1], tr("Target limit"));
    form_->setRowVisible(trigger_[1], both);
    form_->setRowVisible(limit_[1], both);

    QString problem;
    const auto read = [&problem](const QLineEdit* edit, const QString& what) {
        const QString typed = edit->text().trimmed();
        const fmt::AmountInput number = fmt::read_number_input(typed);
        if (number.ok() && *number.value > 0)
            return *number.value;
        if (problem.isEmpty() && (!typed.isEmpty() || !what.isEmpty()))
            problem =
                typed.isEmpty() || number.ok() ? TriggerOrderDialog::tr("%1 is missing.").arg(what) : number.error;
        return 0.0;
    };
    const auto side = OrderSide(side_->currentData().toInt());
    GttTrigger leg;
    leg.side = side;
    leg.product = trading::ProductType(product_->currentData().toInt());
    leg.quantity = read(quantity_, tr("The quantity"));
    order_.triggers.clear();
    for (int i = 0; i < (both ? 2 : 1); ++i) {
        leg.trigger_price = read(trigger_[i], tr("A trigger price"));
        leg.limit_price = read(limit_[i], {});
        if (leg.limit_price <= 0 && leg.trigger_price > 0)
            leg.limit_price =
                i == 1
                    ? leg.trigger_price // a target asks for no worse than its price
                    : trading::protected_limit(
                          {.side = side, .reference = leg.trigger_price, .option = terms_.option, .tick = terms_.tick})
                          .value_or(leg.trigger_price);
        order_.triggers.append(leg);
    }
    order_.type = both ? GttOrderType::OCO : GttOrderType::Single;

    const double last = order_.last_price;
    const OrderSide held = side == OrderSide::Buy ? OrderSide::Sell : OrderSide::Buy;
    if (problem.isEmpty() && both &&
        !trading::exit_levels_fit(held, last, order_.triggers[0].trigger_price, order_.triggers[1].trigger_price))
        problem = side == OrderSide::Sell
                      ? tr("To sell, the stop belongs below the price now and the target above it.")
                      : tr("To buy back, the stop belongs above the price now and the target below it.");
    if (problem.isEmpty() && last > 0 && order_.triggers[0].trigger_price == last)
        problem = tr("The trigger is at the price now.");

    QStringList lines;
    if (problem.isEmpty()) {
        for (const GttTrigger& t : std::as_const(order_.triggers)) {
            const QString when = last <= 0                ? tr("When the price reaches %1")
                                 : t.trigger_price < last ? tr("When the price falls to %1")
                                                          : tr("When the price rises to %1");
            lines << tr("%1: %2 %3 at %4 or better.")
                         .arg(when.arg(fmt::price(t.trigger_price)), side == OrderSide::Buy ? tr("buy") : tr("sell"),
                              fmt::quantity(t.quantity), fmt::price(t.limit_price));
        }
    }
    outlook_->setText(lines.join(QLatin1Char('\n')));
    outlook_->setVisible(!lines.isEmpty());
    message_->setText(problem);
    message_->setVisible(!problem.isEmpty());
    send_->setEnabled(problem.isEmpty());
}

} // namespace fincept::screens
