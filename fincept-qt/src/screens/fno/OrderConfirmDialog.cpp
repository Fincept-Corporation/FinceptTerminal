#include "screens/fno/OrderConfirmDialog.h"

#include "core/i18n/MessageTexts.h"
#include "core/logging/Logger.h"
#include "screens/fno/FnoFormat.h"
#include "trading/AccountManager.h"
#include "trading/BrokerInterface.h"
#include "trading/BrokerRegistry.h"
#include "trading/TradeSizing.h"
#include "trading/UnifiedTrading.h"
#include "ui/formatting/DateFormat.h"
#include "ui/formatting/FormatWidgets.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"

#include <QComboBox>
#include <QEvent>
#include <QFontMetrics>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMetaObject>
#include <QPointer>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStyle>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrent>

#include <algorithm>
#include <cmath>

namespace fincept::screens::fno {

namespace {

namespace fmt = fincept::ui::formatting;
namespace colors = fincept::ui::colors;
namespace fonts = fincept::ui::fonts;
using fincept::services::options::StrategyMargin;
using fincept::services::options::StrategyOrderLeg;
using fincept::services::options::StrategyTerms;
using fincept::trading::AccountManager;
using fincept::trading::BrokerAccount;
using fincept::trading::BrokerRegistry;
using fincept::trading::ConnectionState;
using fincept::trading::ProductType;
using fincept::trading::UnifiedTrading;

constexpr int kMarginWaitMs = 5000; // a slow broker must not keep the user from trading
constexpr qsizetype kMostOrders = 100;

enum LegColumn { ColContract = 0, ColSide, ColQuantity, ColOrders, ColPrice, ColProduct, ColCount };

QVector<BrokerAccount> ocd_accounts(const QString& broker_id) {
    QVector<BrokerAccount> all = AccountManager::instance().list_accounts(broker_id);
    if (std::any_of(all.cbegin(), all.cend(), [](const BrokerAccount& a) { return a.is_active; }))
        all.removeIf([](const BrokerAccount& a) { return !a.is_active; });
    return all;
}

/// Orders of this account fill in the terminal's own simulator.
bool ocd_simulated(const BrokerAccount& account) {
    return account.trading_mode != QLatin1String("live") &&
           !UnifiedTrading::instance().uses_native_paper(account.account_id);
}

/// A payoff bound: "+₹1,240", "−₹820", "unlimited", "—".
QString ocd_bound(double v, const QString& ccy) {
    if (std::isnan(v))
        return fmt::placeholder();
    if (std::isinf(v))
        return OrderConfirmDialog::tr("unlimited");
    return fno_signed_money(v, ccy);
}

/// A caption over a value.
void ocd_add_figure(QHBoxLayout* row, QLabel*& key, QLabel*& value) {
    auto* box = new QVBoxLayout;
    box->setSpacing(0);
    key = new QLabel;
    key->setObjectName("confirmKey");
    value = new QLabel(fmt::placeholder());
    value->setObjectName("confirmValue");
    box->addWidget(key);
    box->addWidget(value);
    row->addLayout(box);
}

void ocd_mark(QLabel* label, const char* property, bool on) {
    if (label->property(property).toBool() == on && label->property(property).isValid())
        return;
    label->setProperty(property, on);
    label->style()->unpolish(label);
    label->style()->polish(label);
}

} // namespace

bool OrderConfirmDialog::has_account(const QString& broker_id) {
    return !ocd_accounts(broker_id).isEmpty();
}

OrderConfirmDialog::OrderConfirmDialog(const StrategyTicket& ticket, QWidget* parent)
    : QDialog(parent), ticket_(ticket) {
    setModal(true);
    resize(760, 540);
    setStyleSheet(
        QStringLiteral(
            "QDialog { background:%1; }"
            "QLabel { background:transparent; }"
            "#confirmMode { color:%3; font-size:%10px; font-weight:700; letter-spacing:0.4px; }"
            "#confirmMode[live=\"true\"] { color:%9; background:%5; padding:6px 10px; }"
            "#confirmTitle { color:%2; font-size:%10px; font-weight:700; }"
            "#confirmSub { color:%3; font-size:%11px; }"
            "#confirmObjection { color:%5; font-size:%11px; font-weight:700; }"
            "#confirmKey { color:%3; font-size:%12px; font-weight:700; letter-spacing:0.4px; }"
            "#confirmValue { color:%2; font-size:%10px; font-weight:700; }"
            "QPushButton#confirmPlace { background:%4; color:%9; border:none; padding:7px 18px; font-size:%13px; "
            "                           font-weight:700; letter-spacing:0.4px; }"
            "QPushButton#confirmPlace:disabled { background:%6; color:%3; }"
            "QPushButton#confirmCancel { background:%6; color:%2; border:1px solid %7; padding:7px 14px; "
            "                            font-size:%13px; font-weight:700; }"
            "QPushButton#confirmCancel:hover { background:%8; }"
            "QTableWidget { background:%1; color:%2; border:1px solid %7; gridline-color:%7; }"
            "QHeaderView::section { background:%6; color:%3; border:none; border-bottom:1px solid %7; "
            "                       padding:5px 8px; font-size:%12px; font-weight:700; letter-spacing:0.4px; }")
            .arg(colors::BG_BASE(), colors::TEXT_PRIMARY(), colors::TEXT_SECONDARY(), colors::POSITIVE(),
                 colors::NEGATIVE(), colors::BG_RAISED(), colors::BORDER_DIM(), colors::BG_HOVER(),
                 colors::TEXT_ON_ACCENT())
            .arg(fonts::px(-1), fonts::px(-4), fonts::px(-5), fonts::px(-3)));

    setup_ui();
    fill_choices();
    on_choice();
    connect(&fincept::ui::ThemeManager::instance(), &fincept::ui::ThemeManager::theme_changed, this,
            [this](const fincept::ui::ThemeTokens&) { render(); });
    fmt::on_format_changed(this, [this]() { render(); });
}

void OrderConfirmDialog::setup_ui() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(16, 14, 16, 14);
    root->setSpacing(10);

    mode_label_ = new QLabel(this);
    mode_label_->setObjectName("confirmMode");
    root->addWidget(mode_label_);
    title_label_ = new QLabel(this);
    title_label_->setObjectName("confirmTitle");
    root->addWidget(title_label_);
    sub_label_ = new QLabel(this);
    sub_label_->setObjectName("confirmSub");
    root->addWidget(sub_label_);

    auto* choices = new QGridLayout;
    choices->setHorizontalSpacing(12);
    const auto add_choice = [this, choices](int column, QLabel*& key, QComboBox*& combo) {
        key = new QLabel(this);
        key->setObjectName("confirmKey");
        combo = new QComboBox(this);
        choices->addWidget(key, 0, column);
        choices->addWidget(combo, 1, column);
        connect(combo, &QComboBox::currentIndexChanged, this, &OrderConfirmDialog::on_choice);
    };
    add_choice(0, account_key_, account_combo_);
    add_choice(1, product_key_, product_combo_);
    add_choice(2, price_key_, price_combo_);
    choices->setColumnStretch(0, 2);
    choices->setColumnStretch(1, 1);
    choices->setColumnStretch(2, 2);
    root->addLayout(choices);

    legs_table_ = new QTableWidget(0, ColCount, this);
    legs_table_->verticalHeader()->setVisible(false);
    legs_table_->setSelectionMode(QAbstractItemView::NoSelection);
    legs_table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    legs_table_->setShowGrid(false);
    legs_table_->setFocusPolicy(Qt::NoFocus);
    legs_table_->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    legs_table_->horizontalHeader()->setSectionResizeMode(ColContract, QHeaderView::Stretch);
    legs_table_->verticalHeader()->setDefaultSectionSize(qMax(24, QFontMetrics(fonts::font()).height() + 8));
    root->addWidget(legs_table_, 1);

    note_label_ = new QLabel(this);
    note_label_->setObjectName("confirmSub");
    note_label_->setWordWrap(true);
    root->addWidget(note_label_);

    auto* figures = new QHBoxLayout;
    figures->setSpacing(28);
    ocd_add_figure(figures, premium_key_, premium_value_);
    ocd_add_figure(figures, bounds_key_, bounds_value_);
    ocd_add_figure(figures, margin_key_, margin_value_);
    ocd_add_figure(figures, funds_key_, funds_value_);
    figures->addStretch(1);
    root->addLayout(figures);

    objection_label_ = new QLabel(this);
    objection_label_->setObjectName("confirmObjection");
    objection_label_->setWordWrap(true);
    root->addWidget(objection_label_);

    auto* buttons = new QHBoxLayout;
    buttons->setSpacing(8);
    buttons->addStretch(1);
    cancel_btn_ = new QPushButton(this);
    cancel_btn_->setObjectName("confirmCancel");
    cancel_btn_->setCursor(Qt::PointingHandCursor);
    place_btn_ = new QPushButton(this);
    place_btn_->setObjectName("confirmPlace");
    place_btn_->setProperty("fincept_agent_risk", "order");
    place_btn_->setCursor(Qt::PointingHandCursor);
    buttons->addWidget(cancel_btn_);
    buttons->addWidget(place_btn_);
    root->addLayout(buttons);
    // Return must never send a strategy.
    cancel_btn_->setDefault(true);
    place_btn_->setAutoDefault(false);
    setTabOrder(cancel_btn_, place_btn_);
    connect(cancel_btn_, &QPushButton::clicked, this, &QDialog::reject);
    connect(place_btn_, &QPushButton::clicked, this, &QDialog::accept);
}

void OrderConfirmDialog::fill_choices() {
    const QSignalBlocker no_account_signal(account_combo_), no_product_signal(product_combo_),
        no_price_signal(price_combo_);
    const auto refill = [](QComboBox* combo, const QVector<QPair<QString, QVariant>>& rows) {
        const QVariant now = combo->currentData();
        combo->clear();
        for (const auto& row : rows)
            combo->addItem(row.first, row.second);
        combo->setCurrentIndex(std::max(0, combo->findData(now)));
    };
    QVector<QPair<QString, QVariant>> accounts;
    for (const BrokerAccount& a : ocd_accounts(ticket_.broker_id)) {
        const QString name = a.display_name.isEmpty() ? a.broker_id : a.display_name;
        accounts.append(
            {a.trading_mode == QLatin1String("live") ? tr("%1 (LIVE)").arg(name) : tr("%1 (paper)").arg(name),
             a.account_id});
    }
    refill(account_combo_, accounts);
    refill(product_combo_, {{tr("NRML (carry over)"), int(ProductType::Margin)},
                            {tr("MIS (closed today)"), int(ProductType::Intraday)}});
    refill(price_combo_, {{tr("Market"), false}, {tr("Limit: buy at the ask, sell at the bid"), true}});

    account_key_->setText(tr("ACCOUNT"));
    account_combo_->setAccessibleName(tr("Account"));
    product_key_->setText(tr("PRODUCT"));
    product_combo_->setAccessibleName(tr("Product"));
    price_key_->setText(tr("PRICE"));
    price_combo_->setAccessibleName(tr("Kind of price"));
    legs_table_->setAccessibleName(tr("Orders to be sent"));
    legs_table_->setHorizontalHeaderLabels(
        {tr("Contract"), tr("Side"), tr("Quantity"), tr("Orders"), tr("Price"), tr("Product")});
    premium_key_->setText(tr("NET PREMIUM"));
    bounds_key_->setText(tr("MAX PROFIT / LOSS"));
    funds_key_->setText(tr("AVAILABLE"));
    cancel_btn_->setText(tr("CANCEL"));
}

QString OrderConfirmDialog::account_id() const {
    return account_combo_->currentData().toString();
}

StrategyTerms OrderConfirmDialog::terms() const {
    StrategyTerms t;
    t.paper = ocd_simulated(AccountManager::instance().get_account(account_id()));
    t.product = ProductType(product_combo_->currentData().toInt());
    t.at_quotes = !t.paper && price_combo_->currentData().toBool();
    return t;
}

QString OrderConfirmDialog::objection_to(const QVector<StrategyOrderLeg>& legs, const StrategyTerms& terms) {
    if (terms.at_quotes) {
        for (const StrategyOrderLeg& leg : legs)
            if (!(fincept::services::options::quoted_limit(leg) > 0))
                return leg.buy
                           ? tr("Nobody offers %1 at the moment, so it has no limit price.").arg(leg.contract.symbol)
                           : tr("Nobody bids for %1 at the moment, so it has no limit price.").arg(leg.contract.symbol);
    }
    const auto orders = fincept::services::options::strategy_orders(legs, terms);
    if (orders.size() > kMostOrders)
        return tr("This would take %1 orders, because the exchange limits the size of one. Trade fewer lots.")
            .arg(orders.size());
    return {};
}

QString OrderConfirmDialog::objection() const {
    const BrokerAccount account = AccountManager::instance().get_account(account_id());
    if (account.account_id.isEmpty())
        return tr("There is no account to trade with.");
    const StrategyTerms t = terms();
    if (!t.paper && AccountManager::instance().connection_state(account.account_id) != ConnectionState::Connected)
        return tr("This account is not signed in. Sign in under Equity Trading > Accounts.");
    return objection_to(ticket_.legs, t);
}

void OrderConfirmDialog::on_choice() {
    ask_margin();
    render();
}

void OrderConfirmDialog::render() {
    const BrokerAccount account = AccountManager::instance().get_account(account_id());
    const StrategyTerms t = terms();
    const bool live = account.trading_mode == QLatin1String("live");
    const int orders = int(fincept::services::options::strategy_orders(ticket_.legs, t).size());

    setWindowTitle(live ? tr("Confirm LIVE orders") : tr("Confirm paper orders"));
    mode_label_->setText(live ? tr("LIVE ORDERS: REAL MONEY") : tr("PAPER ORDERS: SIMULATED"));
    ocd_mark(mode_label_, "live", live);
    title_label_->setText(ticket_.name);
    sub_label_->setText(ticket_.subtitle);
    price_combo_->setEnabled(!t.paper);
    price_combo_->setToolTip(
        t.paper ? tr("Paper orders fill at the last premium.")
                : tr("Limit orders trade at once if the quotes still stand. If a price has moved, that leg stays open "
                     "while others fill."));

    render_legs();

    QStringList notes;
    if (live) {
        notes << tr("The bought legs go out first, and after a refused one nothing more is sent, so that no option is "
                    "sold without its cover. The legs are separate orders: the exchange does not fill all or none.");
        const auto* broker = BrokerRegistry::instance().get(account.broker_id);
        if (broker && broker->profile().market_orders_as_limit && !t.at_quotes)
            notes << tr("This broker takes a market order as a limit order close to the last price: a leg can stay "
                        "open.");
    } else {
        notes << tr("Paper orders fill at the premium of the moment you confirm.");
    }
    if (ticket_.switched_off > 0)
        notes << tr("%n leg(s) of the strategy are switched off and not sent.", "", ticket_.switched_off);
    if (ticket_.prices_at.isValid())
        notes << tr("Prices as of %1.")
                     .arg(ticket_.prices_at.date() == QDate::currentDate()
                              ? fmt::time(ticket_.prices_at, true)
                              : fmt::date_time(ticket_.prices_at, fmt::DateStyle::Medium));
    note_label_->setText(notes.join(QLatin1Char(' ')));

    double premium = 0;
    for (const StrategyOrderLeg& leg : ticket_.legs)
        premium += (leg.buy ? 1.0 : -1.0) * leg.last * leg.quantity();
    const QString amount = fno_money(std::abs(premium), ticket_.currency);
    premium_value_->setText(premium > 0   ? tr("%1 to pay").arg(amount)
                            : premium < 0 ? tr("%1 to receive").arg(amount)
                                          : amount);
    bounds_value_->setText(QStringLiteral("%1 / %2").arg(ocd_bound(ticket_.max_profit, ticket_.currency),
                                                         ocd_bound(ticket_.max_loss, ticket_.currency)));
    render_margin();

    QString why = objection();
    place_btn_->setEnabled(why.isEmpty() && !(live && margin_waiting_));
    place_btn_->setText(live ? tr("SEND LIVE ORDERS (%1)").arg(orders) : tr("PLACE PAPER ORDERS (%1)").arg(orders));
    place_btn_->setAccessibleName(place_btn_->text());
    if (why.isEmpty() && live && margin_ && margin_->basis != StrategyMargin::Basis::None && margin_->available &&
        margin_->required > *margin_->available)
        why = tr("The margin is higher than the available funds: the broker may refuse legs.");
    objection_label_->setText(why);
    objection_label_->setVisible(!why.isEmpty());
}

void OrderConfirmDialog::render_legs() {
    const StrategyTerms t = terms();
    legs_table_->setRowCount(int(ticket_.legs.size()));
    int row = 0;
    for (const bool buys : {true, false}) { // in the order they are sent
        for (const StrategyOrderLeg& leg : ticket_.legs) {
            if (leg.buy != buys)
                continue;
            const auto put = [this, row](int column, const QString& text, const QColor& color = QColor()) {
                auto* item = new QTableWidgetItem(text);
                if (color.isValid())
                    item->setForeground(color);
                legs_table_->setItem(row, column, item);
            };
            const auto pieces = fincept::trading::order_pieces(leg.quantity(), t.paper ? 0.0 : leg.most);
            const QString now = fmt::price_with_symbol(leg.last, fno_price_fmt(ticket_.currency));
            put(ColContract, leg.contract.symbol);
            put(ColSide, buys ? tr("BUY") : tr("SELL"), QColor(buys ? colors::POSITIVE() : colors::NEGATIVE()));
            put(ColQuantity,
                tr("%1  (%2 × %3)")
                    .arg(fmt::quantity(leg.quantity()), fmt::quantity(leg.lots), fmt::quantity(leg.lot_size)));
            put(ColOrders, pieces.size() == 1
                               ? QStringLiteral("1")
                               : tr("%1, of at most %2").arg(pieces.size()).arg(fmt::quantity(leg.most)));
            put(ColPrice, t.at_quotes ? tr("Limit %1")
                                            .arg(fmt::price_with_symbol(fincept::services::options::quoted_limit(leg),
                                                                        fno_price_fmt(ticket_.currency)))
                                      : tr("Market, now %1").arg(now));
            put(ColProduct, QString::fromLatin1(fincept::trading::product_to_broker_str(t.product)));
            ++row;
        }
    }
}

void OrderConfirmDialog::render_margin() {
    using Basis = StrategyMargin::Basis;
    const Basis basis = margin_ ? margin_->basis : Basis::None;
    margin_key_->setText(basis == Basis::Basket      ? tr("MARGIN, ALL LEGS TOGETHER")
                         : basis == Basis::SumOfLegs ? tr("MARGIN, SUM OF THE LEGS")
                                                     : tr("MARGIN"));
    QString tip;
    if (margin_waiting_) {
        margin_value_->setText(tr("asking the broker…"));
    } else if (basis == Basis::None) {
        margin_value_->setText(fmt::placeholder());
        tip = margin_ && !margin_->reason.isEmpty()
                  ? tr("The broker gives no figure: %1").arg(i18n::message_text(margin_->reason))
                  : tr("The broker has not answered.");
    } else {
        margin_value_->setText(fno_money(margin_->required, ticket_.currency));
        if (basis == Basis::SumOfLegs)
            tip = tr("This broker computes the margin of single orders only. What the legs save each other is not "
                     "taken off, so it will block less.");
        else if (margin_->without_savings > margin_->required)
            tip = tr("The broker's figure. Without what the legs save each other it would be %1.")
                      .arg(fno_money(margin_->without_savings, ticket_.currency));
        else
            tip = tr("The broker's figure.");
    }
    margin_value_->setToolTip(tip);
    funds_value_->setText(margin_ && margin_->available ? fno_money(*margin_->available, ticket_.currency)
                                                        : fmt::placeholder());
}

void OrderConfirmDialog::ask_margin() {
    const int request = ++margin_request_;
    margin_.reset();
    margin_waiting_ = false;
    const BrokerAccount account = AccountManager::instance().get_account(account_id());
    auto* broker = BrokerRegistry::instance().get(account.broker_id);
    if (!broker || ticket_.legs.isEmpty())
        return;
    const auto creds = AccountManager::instance().load_credentials(account.account_id);
    if (creds.access_token.isEmpty())
        return;
    margin_waiting_ = true;
    QPointer<OrderConfirmDialog> self = this;
    (void)QtConcurrent::run([self, request, broker, creds, legs = ticket_.legs, t = terms()]() {
        const StrategyMargin answer = fincept::services::options::strategy_margin(*broker, creds, legs, t);
        if (!self)
            return;
        QMetaObject::invokeMethod(
            self,
            [self, request, answer]() {
                if (!self || self->margin_request_ != request)
                    return;
                if (answer.basis == StrategyMargin::Basis::None)
                    LOG_DEBUG("FnoOrders", QStringLiteral("No margin figure: %1").arg(answer.reason));
                self->margin_ = answer;
                self->margin_waiting_ = false;
                self->render();
            },
            Qt::QueuedConnection);
    });
    QTimer::singleShot(kMarginWaitMs, this, [this, request]() {
        if (margin_request_ != request || !margin_waiting_)
            return;
        margin_waiting_ = false; // a late answer is still shown
        render();
    });
}

void OrderConfirmDialog::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange) {
        fill_choices();
        render();
    }
    QDialog::changeEvent(event);
}

} // namespace fincept::screens::fno
