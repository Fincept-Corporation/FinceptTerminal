#include "screens/equity_trading/ModifyOrderDialog.h"

#include "ui/formatting/AmountInput.h"
#include "ui/theme/Theme.h"

#include <QComboBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>

#include <cmath>

namespace fincept::screens {

using trading::OrderEdit;
using trading::OrderType;
namespace fmt = fincept::ui::formatting;

namespace {

bool modify_has_limit(OrderType type) {
    return type == OrderType::Limit || type == OrderType::StopLossLimit;
}

bool modify_has_stop(OrderType type) {
    return type == OrderType::StopLoss || type == OrderType::StopLossLimit;
}

} // namespace

std::optional<OrderEdit> ModifyOrderDialog::ask(QWidget* parent, const trading::BrokerOrderInfo& order, bool live) {
    ModifyOrderDialog dialog(parent, order, live);
    return dialog.exec() == QDialog::Accepted ? std::optional(dialog.edit_) : std::nullopt;
}

ModifyOrderDialog::ModifyOrderDialog(QWidget* parent, const trading::BrokerOrderInfo& order, bool live)
    : QDialog(parent),
      order_(order),
      type_now_(trading::order_type_from_str(order.order_type).value_or(OrderType::Limit)) {
    setWindowTitle(tr("Change order"));
    setMinimumWidth(360);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(18, 16, 18, 16);
    layout->setSpacing(10);

    auto* what =
        new QLabel(QStringLiteral("%1 %2 %3").arg(order.side.toUpper(), fmt::quantity(order.quantity), order.symbol));
    what->setStyleSheet(QString("color:%1;font-weight:700;")
                            .arg(order.side.compare(QLatin1String("buy"), Qt::CaseInsensitive) == 0
                                     ? ui::colors::POSITIVE()
                                     : ui::colors::NEGATIVE()));
    layout->addWidget(what);
    QStringList about{live ? tr("LIVE order") : tr("Paper order")};
    if (!order.exchange.isEmpty())
        about << order.exchange;
    if (!order.product_type.isEmpty())
        about << order.product_type;
    if (order.filled_qty > 0)
        about << tr("%1 already filled").arg(fmt::quantity(order.filled_qty));
    layout->addWidget(new QLabel(about.join(QStringLiteral(" · "))));

    type_ = new QComboBox;
    type_->addItem(tr("Market"), int(OrderType::Market));
    type_->addItem(tr("Limit"), int(OrderType::Limit));
    type_->addItem(tr("Stop (market when triggered)"), int(OrderType::StopLoss));
    type_->addItem(tr("Stop-limit"), int(OrderType::StopLossLimit));
    type_->setCurrentIndex(type_->findData(int(type_now_)));
    const auto field = [](double value) {
        return new QLineEdit(value > 0 ? fmt::amount_input_text(value) : QString());
    };
    quantity_ = field(order.quantity);
    price_ = field(order.price);
    stop_ = field(order.trigger_price > 0 ? order.trigger_price : order.stop_price);

    auto* form = new QFormLayout;
    form->addRow(tr("Type"), type_);
    form->addRow(tr("Quantity in all"), quantity_);
    form->addRow(tr("Limit price"), price_);
    form->addRow(tr("Trigger price"), stop_);
    layout->addLayout(form);

    message_ = new QLabel;
    message_->setWordWrap(true);
    message_->setStyleSheet(QString("color:%1;").arg(ui::colors::WARNING()));
    layout->addWidget(message_);

    save_ = new QPushButton(live ? tr("CHANGE LIVE ORDER") : tr("CHANGE ORDER"));
    save_->setProperty("fincept_agent_risk", "order");
    auto* keep = new QPushButton(tr("KEEP AS IT IS"));
    keep->setDefault(true); // Enter never changes an order
    auto* buttons = new QHBoxLayout;
    buttons->addStretch();
    buttons->addWidget(keep);
    buttons->addWidget(save_);
    layout->addLayout(buttons);

    connect(type_, &QComboBox::currentIndexChanged, this, &ModifyOrderDialog::review);
    for (QLineEdit* edit : {quantity_, price_, stop_})
        connect(edit, &QLineEdit::textChanged, this, &ModifyOrderDialog::review);
    connect(save_, &QPushButton::clicked, this, &QDialog::accept);
    connect(keep, &QPushButton::clicked, this, &QDialog::reject);
    review();
}

void ModifyOrderDialog::review() {
    const OrderType type = OrderType(type_->currentData().toInt());
    price_->setEnabled(modify_has_limit(type));
    stop_->setEnabled(modify_has_stop(type));

    QString problem;
    // The number in a field, and into `change` when it is not what the order has.
    const auto read = [&problem](const QLineEdit* edit, double now, const QString& name,
                                 std::optional<double>& change) {
        const fmt::AmountInput typed = fmt::read_number_input(edit->text());
        if (!typed.ok() || *typed.value <= 0) {
            if (problem.isEmpty())
                problem = typed.ok() || edit->text().trimmed().isEmpty()
                              ? ModifyOrderDialog::tr("%1 is missing.").arg(name)
                              : typed.error;
            return;
        }
        if (std::abs(*typed.value - now) > 1e-9)
            change = typed.value;
    };
    edit_ = {};
    edit_.source = QStringLiteral("ticket");
    if (type != type_now_)
        edit_.type = type;
    read(quantity_, order_.quantity, tr("The quantity"), edit_.quantity);
    if (modify_has_limit(type))
        read(price_, order_.price, tr("The limit price"), edit_.price);
    if (modify_has_stop(type))
        read(stop_, order_.trigger_price > 0 ? order_.trigger_price : order_.stop_price, tr("The trigger price"),
             edit_.stop_price);
    if (problem.isEmpty() && edit_.quantity && *edit_.quantity <= order_.filled_qty)
        problem = tr("%1 have filled already: the quantity in all must be larger. To stop here, cancel the order.")
                      .arg(fmt::quantity(order_.filled_qty));

    const bool changed = edit_.type || edit_.quantity || edit_.price || edit_.stop_price;
    message_->setText(problem);
    message_->setVisible(!problem.isEmpty());
    save_->setEnabled(problem.isEmpty() && changed);
}

} // namespace fincept::screens
