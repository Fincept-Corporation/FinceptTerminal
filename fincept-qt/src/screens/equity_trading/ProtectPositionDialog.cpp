#include "screens/equity_trading/ProtectPositionDialog.h"

#include "trading/ExitPlans.h"
#include "ui/formatting/AmountInput.h"
#include "ui/theme/Theme.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>

#include <cmath>

namespace fincept::screens {

using trading::ExitPlan;
using trading::ExitPlans;
using trading::OrderSide;
namespace fmt = fincept::ui::formatting;

QVector<ExitPlan> plans_of_position(const HeldPosition& held) {
    QVector<ExitPlan> plans;
    const QString owner = held.portfolio_id.isEmpty() ? held.account_id : held.portfolio_id;
    for (const ExitPlan& plan : ExitPlans::instance().plans_of(owner)) {
        const bool same_place = plan.exchange.isEmpty() || held.exchange.isEmpty() || plan.exchange == held.exchange;
        if (trading::exit_covers(plan) > 0 && plan.symbol == held.symbol && same_place &&
            plan.entry_side == held.side &&
            trading::product_from_broker_str(plan.product) == trading::product_from_broker_str(held.product))
            plans.append(plan);
    }
    return plans;
}

QString protection_waits_for(const ExitPlan& plan) {
    using trading::ExitState;
    if (plan.state == ExitState::Overnight)
        return ProtectPositionDialog::tr(
            "Not in place now: it goes in when the market opens, if the terminal is running");
    if (plan.state == ExitState::Closing)
        return ProtectPositionDialog::tr("Taken back while another order closes the position; it goes in again if that "
                                         "does not fill");
    if (plan.asked > 0)
        return ProtectPositionDialog::tr("The broker has not confirmed it yet");
    if (trading::exit_due(plan) > 0)
        return ProtectPositionDialog::tr("On its way to the broker");
    return {};
}

ProtectPositionDialog::ProtectPositionDialog(QWidget* parent, const HeldPosition& held)
    : QDialog(parent), held_(held), plans_(plans_of_position(held)) {
    uncovered_ = held.quantity;
    for (const ExitPlan& plan : std::as_const(plans_))
        uncovered_ = std::max(0.0, uncovered_ - trading::exit_covers(plan));

    setWindowTitle(tr("Stop and target: %1").arg(held.symbol));
    setMinimumWidth(380);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(18, 16, 18, 16);
    layout->setSpacing(10);

    const bool is_long = held.side == OrderSide::Buy;
    QStringList about{(is_long ? tr("LONG %1") : tr("SHORT %1")).arg(fmt::quantity(held.quantity)),
                      tr("average %1").arg(fmt::price(held.average))};
    if (held.last > 0)
        about << tr("now %1").arg(fmt::price(held.last));
    auto* what = new QLabel(about.join(QStringLiteral(" · ")));
    what->setStyleSheet(
        QString("color:%1;font-weight:700;").arg(is_long ? ui::colors::POSITIVE() : ui::colors::NEGATIVE()));
    layout->addWidget(what);

    which_ = new QComboBox;
    which_->setAccessibleName(tr("Which stop"));
    for (const ExitPlan& plan : std::as_const(plans_)) {
        QStringList levels;
        if (plan.stop > 0)
            levels << tr("stop %1").arg(fmt::price(plan.stop));
        if (plan.target > 0)
            levels << tr("target %1").arg(fmt::price(plan.target));
        which_->addItem(
            tr("%1 protected: %2").arg(fmt::quantity(trading::exit_covers(plan)), levels.join(QStringLiteral(", "))));
    }
    if (uncovered_ > 0)
        which_->addItem(tr("%1 not protected yet").arg(fmt::quantity(uncovered_)));
    which_->setVisible(which_->count() > 1);

    stop_ = new QLineEdit;
    target_ = new QLineEdit;
    trail_ = new QCheckBox(tr("The stop follows the price"));
    quantity_ = new QLineEdit;
    auto* form = new QFormLayout;
    form->addRow(which_);
    form->addRow(tr("Stop-loss"), stop_);
    form->addRow(tr("Target"), target_);
    form->addRow(QString(), trail_);
    form->addRow(tr("Quantity"), quantity_);
    layout->addLayout(form);

    outlook_ = new QLabel;
    outlook_->setWordWrap(true);
    layout->addWidget(outlook_);
    message_ = new QLabel;
    message_->setWordWrap(true);
    message_->setStyleSheet(QString("color:%1;").arg(ui::colors::WARNING()));
    layout->addWidget(message_);

    remove_ = new QPushButton(tr("REMOVE"));
    remove_->setProperty("fincept_agent_risk", "order");
    remove_->setToolTip(tr("Take this stop and target back. The position stays open, unprotected"));
    auto* leave = new QPushButton(tr("CLOSE"));
    leave->setDefault(true); // Enter never sends an order
    save_ = new QPushButton;
    save_->setProperty("fincept_agent_risk", "order");
    auto* buttons = new QHBoxLayout;
    buttons->addWidget(remove_);
    buttons->addStretch();
    buttons->addWidget(leave);
    buttons->addWidget(save_);
    layout->addLayout(buttons);

    connect(which_, &QComboBox::currentIndexChanged, this, &ProtectPositionDialog::show_chosen);
    for (QLineEdit* edit : {stop_, target_, quantity_})
        connect(edit, &QLineEdit::textChanged, this, &ProtectPositionDialog::review);
    connect(trail_, &QCheckBox::toggled, this, &ProtectPositionDialog::review);
    connect(leave, &QPushButton::clicked, this, &QDialog::reject);
    connect(save_, &QPushButton::clicked, this, &ProtectPositionDialog::save);
    connect(remove_, &QPushButton::clicked, this, [this]() {
        if (const ExitPlan* plan = chosen())
            ExitPlans::instance().cancel(plan->id);
        accept();
    });
    show_chosen();
}

const ExitPlan* ProtectPositionDialog::chosen() const {
    const int i = which_->currentIndex();
    return i >= 0 && i < plans_.size() ? &plans_[i] : nullptr;
}

void ProtectPositionDialog::show_chosen() {
    const ExitPlan* plan = chosen();
    const auto text = [](double value) { return value > 0 ? fmt::amount_input_text(value) : QString(); };
    stop_->setText(text(plan ? plan->stop : 0));
    target_->setText(text(plan ? plan->target : 0));
    trail_->setChecked(plan && plan->trail > 0);
    quantity_->setText(text(plan ? trading::exit_covers(*plan) : uncovered_));
    quantity_->setEnabled(!plan);
    remove_->setVisible(plan != nullptr);
    save_->setText(plan ? tr("CHANGE") : tr("PROTECT"));
    review();
}

void ProtectPositionDialog::review() {
    const ExitPlan* plan = chosen();
    QString problem;
    const auto read = [&problem](const QLineEdit* edit) {
        if (edit->text().trimmed().isEmpty())
            return 0.0;
        const fmt::AmountInput typed = fmt::read_number_input(edit->text());
        if (typed.ok() && *typed.value > 0)
            return *typed.value;
        if (problem.isEmpty())
            problem = typed.ok() ? ProtectPositionDialog::tr("Prices and quantities must be above zero.") : typed.error;
        return 0.0;
    };
    stop_value_ = read(stop_);
    target_value_ = read(target_);
    quantity_value_ = read(quantity_);
    trail_->setEnabled(stop_value_ > 0 && held_.last > 0);
    trail_value_ = 0;
    if (trail_->isChecked() && trail_->isEnabled())
        trail_value_ = plan && plan->trail > 0 && std::abs(plan->stop - stop_value_) < 1e-9
                           ? plan->trail
                           : std::abs(held_.last - stop_value_);

    if (problem.isEmpty() && plan && plan->state == trading::ExitState::Closing)
        problem = protection_waits_for(*plan) + QLatin1Char('.');
    if (problem.isEmpty() && stop_value_ <= 0 && target_value_ <= 0)
        problem =
            plan ? tr("Enter a stop-loss or a target, or remove it.") : tr("Enter a stop-loss, a target, or both.");
    if (problem.isEmpty() && !trading::exit_levels_fit(held_.side, held_.last, stop_value_, target_value_))
        problem = held_.side == OrderSide::Buy
                      ? tr("The stop-loss belongs below the price now, and the target above it.")
                      : tr("The stop-loss belongs above the price now, and the target below it.");
    if (problem.isEmpty() && !plan && !(quantity_value_ > 0 && quantity_value_ <= uncovered_ + 1e-9))
        problem = tr("The quantity can be up to %1.").arg(fmt::quantity(uncovered_));

    QStringList lines;
    if (problem.isEmpty()) {
        const double units = quantity_value_ * held_.worth;
        const double sign = held_.side == OrderSide::Buy ? 1 : -1;
        const auto result = [&](double level) {
            return fmt::signed_money(fmt::to_major_units((level - held_.average) * sign * units, held_.currency),
                                     fmt::major_currency(held_.currency));
        };
        if (stop_value_ > 0 && units > 0)
            lines << tr("Out at the stop: %1").arg(result(stop_value_));
        if (target_value_ > 0 && units > 0)
            lines << tr("Out at the target: %1").arg(result(target_value_));
        if (trail_value_ > 0)
            lines << tr("The stop stays %1 behind the best price from now on.").arg(fmt::price(trail_value_));
        if (const QString waits = plan ? protection_waits_for(*plan) : QString(); !waits.isEmpty())
            lines << waits + QLatin1Char('.');
        lines << ExitPlans::means_text(held_.account_id, trading::product_from_broker_str(held_.product), stop_value_,
                                       target_value_, trail_value_, /*held=*/true);
    }
    outlook_->setText(lines.join(QLatin1Char('\n')));
    outlook_->setVisible(!lines.isEmpty());
    message_->setText(problem);
    message_->setVisible(!problem.isEmpty());
    const bool changed = !plan || std::abs(plan->stop - stop_value_) > 1e-9 ||
                         std::abs(plan->target - target_value_) > 1e-9 || std::abs(plan->trail - trail_value_) > 1e-9;
    save_->setEnabled(problem.isEmpty() && changed);
}

void ProtectPositionDialog::save() {
    auto& service = ExitPlans::instance();
    if (const ExitPlan* plan = chosen()) {
        if (!service.change(plan->id, stop_value_, target_value_, trail_value_)) {
            message_->setText(
                tr("An earlier step of this stop is still on its way to the broker. Try again in a moment."));
            message_->show();
            return;
        }
        accept();
        return;
    }
    ExitPlan plan;
    plan.account_id = held_.portfolio_id.isEmpty() ? held_.account_id : QString();
    plan.portfolio_id = held_.portfolio_id;
    plan.symbol = held_.symbol;
    plan.exchange = held_.exchange;
    plan.product = held_.product;
    plan.entry_side = held_.side;
    plan.stop = stop_value_;
    plan.target = target_value_;
    plan.trail = trail_value_;
    if (!plan.account_id.isEmpty())
        plan.method = trading::exit_method(ExitPlans::means_for(plan.account_id, plan.product), plan.stop, plan.target);
    service.add(plan, quantity_value_);
    accept();
}

} // namespace fincept::screens
