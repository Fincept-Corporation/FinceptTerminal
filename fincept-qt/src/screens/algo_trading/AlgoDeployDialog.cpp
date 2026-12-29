#include "screens/algo_trading/AlgoDeployDialog.h"

#include "algo_engine/AlgoEngine.h"
#include "algo_engine/AlgoMarket.h"
#include "algo_engine/PaperBook.h"
#include "algo_engine/RiskLimits.h"
#include "core/logging/Logger.h"
#include "core/market/MarketProfile.h"
#include "core/market/MarketSessions.h"
#include "services/algo_trading/AlgoTradingService.h"
#include "services/algo_trading/AlgoTradingTypes.h"
#include "trading/AccountManager.h"
#include "trading/BrokerRegistry.h"
#include "trading/PaperTrading.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/algo/AlgoCurrency.h"

#include <QCheckBox>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QScreen>
#include <QSpinBox>
#include <QStyle>
#include <QTimeEdit>
#include <QTimer>
#include <QUuid>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <limits>

namespace fincept::screens {

using namespace fincept::ui;
using namespace fincept::trading;
using namespace fincept::services::algo;
using fincept::algo::OrderSizing;
using fincept::algo::SizeMode;

namespace {

// More symbols than this in one go is a mistyped list.
constexpr int kDeployMaxSymbols = 25;

} // namespace

AlgoDeployDialog::AlgoDeployDialog(const QString& strategy_id, const QString& strategy_name, QWidget* parent)
    : QDialog(parent), strategy_id_(strategy_id), strategy_name_(strategy_name) {
    setWindowTitle(tr("Deploy Strategy"));
    setMinimumWidth(920);
    // One sheet for the whole dialog; what differs is styled by its object name.
    setStyleSheet(QString("QDialog { background: %1; color: %2; }"
                          "QLabel, QCheckBox { color: %3; font-size: " +
                          fincept::ui::fonts::px(-3) +
                          "px; background: transparent; }"
                          "QLineEdit, QComboBox, QAbstractSpinBox { background: %4; color: %2;"
                          " border: 1px solid %5; padding: 4px 8px; font-size: " +
                          fincept::ui::fonts::px(-3) +
                          "px; }"
                          "QLineEdit:focus, QComboBox:focus, QAbstractSpinBox:focus { border-color: %6; }"
                          "QLabel#deployNote { color: %7; font-size: " +
                          fincept::ui::fonts::px(-4) +
                          "px; }"
                          "QLabel#deployNote[bad=\"true\"] { color: %8; }")
                      .arg(colors::BG_SURFACE(), colors::TEXT_PRIMARY(), colors::TEXT_SECONDARY(), colors::BG_BASE(),
                           colors::BORDER_DIM(), colors::CYAN(), colors::TEXT_TERTIARY(), colors::WARNING()));
    build_ui();
}

AlgoDeployDialog::AlgoDeployDialog(const AlgoStrategy& strategy, QWidget* parent)
    : AlgoDeployDialog(strategy.id, strategy.name, parent) {
    last_backtest_ = strategy.last_backtest;
    cost_model_ = strategy.cost_model;
    backtested_side_ = strategy.entry_side.isEmpty() ? QStringLiteral("BUY") : strategy.entry_side;
    stop_loss_ = strategy.stop_loss;
    trailing_stop_ = strategy.trailing_stop;
    // One click away: the size the backtest traded with.
    percent_spin_->setValue(strategy.position_size_pct > 0 ? strategy.position_size_pct : 100.0);
    if (const double tested = last_backtest_.value(QStringLiteral("initial_capital")).toDouble(); tested > 0)
        capital_spin_->setValue(tested);
    // Match the dialog's timeframe to the strategy so the deployment evaluates on
    // the same bars the strategy was designed/backtested on (build_ui already ran).
    if (timeframe_combo_ && !strategy.timeframe.isEmpty())
        timeframe_combo_->setCurrentText(strategy.timeframe);
    // Deploy the side the strategy was backtested on (a short-side backtest
    // deploys as SELL entries); changing it is allowed but flagged.
    if (side_combo_) {
        const int idx = side_combo_->findData(backtested_side_);
        if (idx >= 0)
            side_combo_->setCurrentIndex(idx);
    }
    refresh_backtest_note();
    refresh_size_row();
}

QString AlgoDeployDialog::backtest_summary_text() const {
    const QJsonObject& b = last_backtest_;
    if (b.isEmpty() || !b.contains(QStringLiteral("total_return")))
        return tr("No backtest has been run for this strategy.");
    namespace fmt = fincept::ui::formatting;
    const double ret = b.value(QStringLiteral("total_return")).toDouble();
    const double mdd = b.value(QStringLiteral("max_drawdown")).toDouble();
    const double sharpe = b.value(QStringLiteral("sharpe_ratio")).toDouble();
    const int trades = b.value(QStringLiteral("total_trades")).toInt();
    const bool net = b.value(QStringLiteral("costs_applied")).toBool();
    const QString period =
        QStringLiteral("%1 → %2")
            .arg(QDateTime::fromMSecsSinceEpoch(static_cast<qint64>(b.value(QStringLiteral("start_time")).toDouble()))
                     .date()
                     .toString(Qt::ISODate),
                 QDateTime::fromMSecsSinceEpoch(static_cast<qint64>(b.value(QStringLiteral("end_time")).toDouble()))
                     .date()
                     .toString(Qt::ISODate));
    return tr("Last backtest — %1 %2 %3 (%4): return %5 %6, Sharpe %7, max drawdown %8, %9 trades.")
        .arg(b.value(QStringLiteral("symbol")).toString(), b.value(QStringLiteral("timeframe")).toString(),
             b.value(QStringLiteral("side")).toString().toLower(), period, fmt::pct(ret, 2, true),
             net ? tr("net of costs") : tr("GROSS, no costs"), fmt::number(sharpe, 2), fmt::pct(-std::abs(mdd), 2, true))
        .arg(trades);
}

void AlgoDeployDialog::refresh_backtest_note() {
    if (backtest_note_) {
        backtest_note_->setText((QStringList{backtest_summary_text()} + tested_notes_).join(QLatin1Char('\n')));
        const bool none = last_backtest_.isEmpty();
        backtest_note_->setStyleSheet(QString("color: %1; font-size: " + fincept::ui::fonts::px(-4) +
                                              "px; background: %2; border: 1px solid %3; padding: 4px 8px;")
                                          .arg(colors::TEXT_SECONDARY(),
                                               none ? colors::tint(colors::WARNING, 0.10) : colors::BG_RAISED(),
                                               none ? colors::WARNING() : colors::BORDER_DIM()));
    }
    if (side_note_ && side_combo_) {
        const bool differs = side_combo_->currentData().toString() != backtested_side_;
        side_note_->setVisible(differs);
        side_note_->setText(tr("Differs from the side the strategy was backtested on (%1).").arg(backtested_side_));
    }
}

QJsonObject AlgoDeployDialog::risk_limits_json() const {
    fincept::algo::DeploymentRiskLimits r;
    r.max_drawdown = max_dd_spin_ ? max_dd_spin_->value() : 0.0;
    r.max_trades_per_day = max_trades_spin_ ? max_trades_spin_->value() : 0;
    if (window_check_ && window_check_->isChecked() && window_start_ && window_end_) {
        r.window_start = window_start_->time().toString(QStringLiteral("HH:mm"));
        r.window_end = window_end_->time().toString(QStringLiteral("HH:mm"));
    }
    r.regular_session_only = true; // the engine works in the regular session only; see session_note_
    r.flatten_on_stop = flatten_check_ && flatten_check_->isChecked();
    QJsonObject o = r.to_json();
    if (const OrderSizing s = sizing(); !is_fno() && !s.is_fixed())
        o[OrderSizing::json_key()] = s.to_json();
    return o;
}

QString AlgoDeployDialog::session_note_text() const {
    return tr("Rules, stop-loss and take-profit work in the exchange's regular session only.");
}

bool AlgoDeployDialog::is_live() const {
    return mode_combo_ && mode_combo_->currentData().toString() == QLatin1String("live");
}

QString AlgoDeployDialog::account_id() const {
    return account_combo_ ? account_combo_->currentData().toString() : QString();
}

bool AlgoDeployDialog::on_public_prices() const {
    return is_builtin_paper_account(account_id());
}

QString AlgoDeployDialog::exchange_id() const {
    return exchange_combo_ ? exchange_combo_->currentData().toString() : QString();
}

QStringList AlgoDeployDialog::symbols() const {
    static const QRegularExpression separators(QStringLiteral("[,;\\n]"));
    QStringList out;
    const auto parts = symbol_edit_->text().toUpper().split(separators, Qt::SkipEmptyParts);
    for (const QString& part : parts)
        if (const QString s = part.trimmed(); !s.isEmpty() && !out.contains(s))
            out << s;
    return out;
}

QString AlgoDeployDialog::ticker_of(const QString& symbol) const {
    return fincept::algo::yahoo_symbol_for(symbol, exchange_id());
}

QString AlgoDeployDialog::deploy_currency() const {
    const QString account = account_id();
    const QString broker_id = account.isEmpty() ? QString() : AccountManager::instance().get_account(account).broker_id;
    return fincept::ui::algo::algo_currency_for(is_fno() ? fno_underlying_ : symbols().value(0), exchange_id(),
                                                broker_id);
}

void AlgoDeployDialog::refresh_money_units() {
    const QString ccy = deploy_currency();
    // 1000 is a trade in dollars and less than one share in rupees: proposed as a part of the usual
    // paper balance, until something else is entered.
    const double account = core::market::default_paper_balance(ccy);
    const auto propose = [](QDoubleSpinBox* spin, double& usual, double value) {
        if (spin->value() == usual)
            spin->setValue(value);
        usual = value;
    };
    propose(amount_spin_, usual_amount_, account / 20);
    propose(capital_spin_, usual_capital_, account / 10);
    for (QDoubleSpinBox* s : {max_order_spin_, max_loss_spin_, max_dd_spin_, amount_spin_, capital_spin_})
        fincept::ui::algo::algo_bind_money_spin(s, ccy);
}

QString AlgoDeployDialog::risk_limits_text() const {
    namespace fmt = fincept::ui::formatting;
    const auto r = fincept::algo::DeploymentRiskLimits::from_json(risk_limits_json());
    QStringList parts;
    if (r.max_drawdown > 0) // P&L below its peak, in the deployment's currency
        parts << tr("max drawdown %1").arg(fmt::money(r.max_drawdown, deploy_currency()));
    if (r.max_trades_per_day > 0)
        parts << tr("max %1 trade(s)/day").arg(r.max_trades_per_day);
    if (r.has_window())
        parts << tr("entries %1-%2 exchange time").arg(r.window_start, r.window_end);
    if (r.flatten_on_stop)
        parts << tr("close position on stop");
    return parts.isEmpty() ? tr("none") : parts.join(QStringLiteral(", "));
}

void AlgoDeployDialog::set_symbol(const QString& symbol) {
    if (!symbol_edit_)
        return;
    symbol_edit_->setText(symbol.trimmed().toUpper());
    // A symbol that names its own exchange (VOD.L, BTC-USD) decides the list below too.
    if (!on_public_prices())
        return;
    if (const auto* venue = fincept::algo::algo_venue(symbols().value(0), exchange_id()))
        if (const int i = exchange_combo_->findData(venue->id); i >= 0)
            exchange_combo_->setCurrentIndex(i);
}

void AlgoDeployDialog::set_market(const QString& account_id, const QString& exchange) {
    if (const int i = account_combo_->findData(account_id); i >= 0)
        account_combo_->setCurrentIndex(i); // fills in its broker's exchanges
    if (const int i = exchange_combo_->findData(exchange); i >= 0)
        exchange_combo_->setCurrentIndex(i);
}

void AlgoDeployDialog::set_fno_context(const QString& instrument_type, const QString& underlying,
                                       const QString& expiry_rule,
                                       const QVector<fincept::algo::fno::AlgoFnoLeg>& legs) {
    fno_instrument_type_ = instrument_type;
    fno_underlying_ = underlying;
    fno_expiry_rule_ = expiry_rule;
    fno_legs_ = legs;

    if (!is_fno())
        return;
    populate_accounts(); // option chains come from a broker

    // Each leg carries its own side and lots × lot size; the single-symbol Entry
    // Side / size are not used for an F&O deployment, so they are not asked. Its paper
    // fills are always booked in a paper account.
    for (QWidget* w : {static_cast<QWidget*>(side_label_), static_cast<QWidget*>(side_combo_),
                       static_cast<QWidget*>(quantity_label_), size_row_, static_cast<QWidget*>(size_note_),
                       static_cast<QWidget*>(book_check_), static_cast<QWidget*>(price_note_)})
        if (w)
            w->setVisible(false);

    // F&O deployment: the symbol field is not a free-text instrument symbol.
    // Show the underlying and expiry rule as read-only context; disable editing.
    if (symbol_edit_) {
        QString label = underlying;
        if (!underlying.isEmpty() && !expiry_rule.isEmpty())
            label = underlying + QStringLiteral(" · ") + expiry_rule;
        else if (underlying.isEmpty())
            label = expiry_rule;
        symbol_edit_->setText(label);
        symbol_edit_->setEnabled(false);
    }
    if (symbol_label_)
        symbol_label_->setText(tr("Underlying:"));

    // Default exchange to NFO for F&O if available.
    if (exchange_combo_) {
        const int nfo_idx = exchange_combo_->findData(QStringLiteral("NFO"));
        if (nfo_idx >= 0)
            exchange_combo_->setCurrentIndex(nfo_idx);
    }

    // Default product type to NRML/Margin if available (case-insensitive search).
    if (product_type_combo_) {
        int nrml_idx =
            product_type_combo_->findText(QStringLiteral("NRML"), Qt::MatchFixedString | Qt::MatchCaseSensitive);
        if (nrml_idx < 0)
            nrml_idx =
                product_type_combo_->findText(QStringLiteral("Margin"), Qt::MatchFixedString | Qt::MatchCaseSensitive);
        if (nrml_idx >= 0)
            product_type_combo_->setCurrentIndex(nrml_idx);
    }
    refresh_money_units(); // the underlying's currency (an NFO underlying: INR)
}

void AlgoDeployDialog::build_ui() {
    auto* root = new QVBoxLayout(this);
    root->setSpacing(12);
    root->setContentsMargins(16, 16, 16, 16);

    // strategy_name_ is user data; only the "DEPLOY:" prefix is translatable.
    title_label_ = new QLabel(tr("DEPLOY: %1").arg(strategy_name_), this);
    title_label_->setStyleSheet(QString("color: %1; font-size: " + fincept::ui::fonts::px(-1) + "px; font-weight: 700; font-family: %2;")
                                    .arg(colors::AMBER(), fonts::DATA_FAMILY()));
    root->addWidget(title_label_);

    auto* id_label = new QLabel(strategy_id_, this);
    id_label->setStyleSheet(
        QString("color: %1; font-size: " + fincept::ui::fonts::px(-5) + "px; font-family: %2;").arg(colors::TEXT_TERTIARY(), fonts::DATA_FAMILY()));
    root->addWidget(id_label);

    // Live banner — hidden in paper mode, impossible to miss in live mode.
    live_warning_ = new QLabel(tr("⚠  LIVE MODE — this strategy will place REAL orders with REAL money."), this);
    live_warning_->setWordWrap(true);
    live_warning_->setStyleSheet(QString("color: %1; background: %3;"
                                         " border: 1px solid %1; padding: 6px 10px;"
                                         " font-size: " + fincept::ui::fonts::px(-3) + "px; font-weight: 700; font-family: %2;")
                                     .arg(colors::DANGER(), fonts::DATA_FAMILY(), colors::alpha(colors::DANGER, 0.10)));
    live_warning_->setVisible(false);
    root->addWidget(live_warning_);

    // What the strategy did in its last backtest — deploy decisions should not be
    // made blind (filled by refresh_backtest_note()).
    backtest_note_ = new QLabel(this);
    backtest_note_->setWordWrap(true);
    root->addWidget(backtest_note_);

    // Two columns: what is traded where, and how much of it may be lost.
    auto* columns = new QHBoxLayout;
    columns->setSpacing(24);
    left_form_ = new QFormLayout;
    auto* right_form = new QFormLayout;
    for (QFormLayout* f : {left_form_, right_form}) {
        f->setSpacing(8);
        f->setLabelAlignment(Qt::AlignRight);
        columns->addLayout(f, 1);
    }
    QFormLayout* form = left_form_;
    auto make_note = [this]() {
        auto* l = new QLabel(this);
        l->setObjectName(QStringLiteral("deployNote"));
        l->setWordWrap(true);
        return l;
    };

    symbol_edit_ = new QLineEdit(this);
    symbol_label_ = new QLabel(tr("Symbols:"), this);
    form->addRow(symbol_label_, symbol_edit_);
    price_note_ = make_note();
    form->addRow(QString(), price_note_);

    mode_combo_ = new QComboBox(this);
    // Visible labels translatable; userData ("paper"/"live") drives logic.
    mode_combo_->addItem(tr("Paper"), "paper");
    mode_combo_->addItem(tr("Live"), "live");
    mode_combo_->setProperty("fincept_agent_risk", "account"); // paper <-> live switch
    connect(mode_combo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &AlgoDeployDialog::on_mode_changed);
    mode_label_ = new QLabel(tr("Mode:"), this);
    form->addRow(mode_label_, mode_combo_);

    account_label_ = new QLabel(tr("Account:"), this);
    account_combo_ = new QComboBox(this);
    connect(account_combo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            &AlgoDeployDialog::on_account_changed);
    form->addRow(account_label_, account_combo_);
    book_check_ = new QCheckBox(this);
    book_check_->setEnabled(false); // refresh_book_check() ticks it when it becomes possible
    form->addRow(QString(), book_check_);

    exchange_label_ = new QLabel(tr("Exchange:"), this);
    exchange_combo_ = new QComboBox(this);
    form->addRow(exchange_label_, exchange_combo_);

    product_type_label_ = new QLabel(tr("Product Type:"), this);
    product_type_combo_ = new QComboBox(this);
    form->addRow(product_type_label_, product_type_combo_);

    // Entry Side — userData ("BUY"/"SELL") is the order side passed to the engine.
    side_combo_ = new QComboBox(this);
    side_combo_->addItem(tr("BUY"), "BUY");
    side_combo_->addItem(tr("SELL"), "SELL");
    side_label_ = new QLabel(tr("Entry Side:"), this);
    form->addRow(side_label_, side_combo_);
    side_note_ = make_note();
    side_note_->setProperty("bad", true);
    side_note_->setVisible(false);
    form->addRow(QString(), side_note_);
    connect(side_combo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        refresh_backtest_note();
        refresh_size_note();
    });

    timeframe_combo_ = new QComboBox(this);
    for (const auto& tf : algo_timeframes())
        timeframe_combo_->addItem(tf);
    // Default 5m. (A hard-coded index 4 landed on "10m" — not 5m — once "live" was prepended
    // to the list, so a bare deploy silently ran on the wrong bars.)
    timeframe_combo_->setCurrentIndex(qMax(0, timeframe_combo_->findText(QStringLiteral("5m"))));
    timeframe_label_ = new QLabel(tr("Timeframe:"), this);
    form->addRow(timeframe_label_, timeframe_combo_);

    form = right_form;
    quantity_label_ = new QLabel(tr("Size of an entry:"), this);
    size_row_ = build_size_row();
    form->addRow(quantity_label_, size_row_);
    size_note_ = make_note();
    form->addRow(QString(), size_note_);

    max_order_spin_ = new QDoubleSpinBox(this);
    max_order_spin_->setRange(0, 99999999);
    max_order_spin_->setValue(0);
    max_order_spin_->setDecimals(0);
    max_order_spin_->setSpecialValueText(tr("No limit"));
    max_order_label_ = new QLabel(tr("Max Order Value:"), this);
    form->addRow(max_order_label_, max_order_spin_);

    max_loss_spin_ = new QDoubleSpinBox(this);
    max_loss_spin_->setRange(0, 99999999);
    max_loss_spin_->setValue(0);
    max_loss_spin_->setDecimals(0);
    max_loss_spin_->setSpecialValueText(tr("No limit"));
    max_loss_label_ = new QLabel(tr("Max Daily Loss:"), this);
    max_loss_spin_->setToolTip(tr("Realized loss today PLUS the open position's unrealized loss. Counted on the "
                                  "exchange's trading day; survives a restart."));
    form->addRow(max_loss_label_, max_loss_spin_);

    // ── Extra risk limits — each can only make the deployment more conservative ──
    max_dd_spin_ = new QDoubleSpinBox(this);
    max_dd_spin_->setRange(0, 99999999);
    max_dd_spin_->setDecimals(0);
    max_dd_spin_->setSpecialValueText(tr("No limit"));
    max_dd_spin_->setToolTip(tr("Close the position and halt new entries once realized + unrealized P&L falls this far "
                                "below its peak. Stays halted until you resume the deployment."));
    max_dd_label_ = new QLabel(tr("Max Drawdown:"), this);
    form->addRow(max_dd_label_, max_dd_spin_);

    max_trades_spin_ = new QSpinBox(this);
    max_trades_spin_->setRange(0, 1000);
    max_trades_spin_->setSpecialValueText(tr("Unlimited"));
    max_trades_spin_->setToolTip(tr("Maximum entries per exchange trading day"));
    max_trades_label_ = new QLabel(tr("Max Trades / Day:"), this);
    form->addRow(max_trades_label_, max_trades_spin_);

    window_label_ = new QLabel(tr("Entry Window:"), this);
    form->addRow(window_label_, build_window_row());
    session_note_ = make_note();
    session_note_->setText(session_note_text());
    form->addRow(QString(), session_note_);
    flatten_check_ = new QCheckBox(tr("STOP closes the open position first"), this);
    flatten_check_->setToolTip(tr("The close goes through the normal order path: the paper simulator, or the broker "
                                  "with the Semi-Auto approval queue and fill confirmation."));
    form->addRow(QString(), flatten_check_);

    root->addLayout(columns);

    buttons_ = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttons_->button(QDialogButtonBox::Ok)->setText(tr("DEPLOY"));
    buttons_->button(QDialogButtonBox::Ok)->setProperty("fincept_agent_risk", "order");
    buttons_->setStyleSheet(
        QString("QPushButton { background: %1; color: %2; border: 1px solid %3;"
                " font-size: " + fincept::ui::fonts::px(-3) + "px; font-weight: 700; padding: 6px 20px; }"
                "QPushButton:hover { border-color: %4; color: %4; }")
            .arg(colors::BG_RAISED(), colors::TEXT_PRIMARY(), colors::BORDER_DIM(), colors::CYAN()));
    connect(buttons_, &QDialogButtonBox::accepted, this, &AlgoDeployDialog::on_ok);
    connect(buttons_, &QDialogButtonBox::rejected, this, &QDialog::reject);
    root->addWidget(buttons_);

    // ── Accessibility ────────────────────────────────────────────────────────
    // Screen readers otherwise announce these as bare "combo box" / "spin box".
    symbol_edit_->setAccessibleName(tr("Trading symbols, separated by commas"));
    mode_combo_->setAccessibleName(tr("Deployment mode, paper or live"));
    side_combo_->setAccessibleName(tr("Entry side, buy or sell"));
    account_combo_->setAccessibleName(tr("Account"));
    exchange_combo_->setAccessibleName(tr("Exchange"));
    product_type_combo_->setAccessibleName(tr("Product type"));
    timeframe_combo_->setAccessibleName(tr("Bar timeframe"));
    size_combo_->setAccessibleName(tr("How the size of an entry is set"));
    amount_spin_->setAccessibleName(tr("Amount per trade"));
    percent_spin_->setAccessibleName(tr("Percent of the capital"));
    capital_spin_->setAccessibleName(tr("Capital"));
    quantity_spin_->setAccessibleName(tr("Order quantity"));
    max_order_spin_->setAccessibleName(tr("Maximum order value"));
    max_loss_spin_->setAccessibleName(tr("Maximum daily loss"));
    if (auto* ok_btn = buttons_->button(QDialogButtonBox::Ok))
        ok_btn->setAccessibleName(tr("Deploy strategy"));

    // ── Keyboard order ───────────────────────────────────────────────────────
    // Mode comes second on purpose: paper-vs-live is the decision that matters.
    const QList<QWidget*> order = {symbol_edit_,     mode_combo_,         account_combo_, book_check_,
                                   exchange_combo_,  product_type_combo_, side_combo_,    timeframe_combo_,
                                   size_combo_,      quantity_spin_,      amount_spin_,   percent_spin_,
                                   capital_spin_,    max_order_spin_,     max_loss_spin_, max_dd_spin_,
                                   max_trades_spin_, window_check_,       flatten_check_, buttons_};
    for (int i = 1; i < order.size(); ++i)
        setTabOrder(order[i - 1], order[i]);

    // The money limits are in the deployment's quote currency, which follows the symbol,
    // the exchange and the account's broker: keep their unit in step.
    // The prices are asked for when typing pauses.
    price_timer_ = new QTimer(this);
    price_timer_->setSingleShot(true);
    price_timer_->setInterval(500);
    connect(price_timer_, &QTimer::timeout, this, &AlgoDeployDialog::ask_for_prices);
    const auto market_changed = [this]() {
        prices_pending_ = true; // about to be asked for
        refresh_money_units();
        refresh_size_row();
        refresh_price_note();
        price_timer_->start();
    };
    connect(symbol_edit_, &QLineEdit::textChanged, this, market_changed);
    connect(exchange_combo_, &QComboBox::currentIndexChanged, this, market_changed);

    on_mode_changed(0); // fills in the accounts too
    retranslateUi();
    refresh_money_units();
    refresh_size_row();
    refresh_backtest_note();
}

QWidget* AlgoDeployDialog::build_size_row() {
    auto* box = new QWidget(this);
    auto* v = new QVBoxLayout(box);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(4);
    size_combo_ = new QComboBox(box);
    for (const SizeMode m : {SizeMode::Quantity, SizeMode::Amount, SizeMode::Capital, SizeMode::Risk})
        size_combo_->addItem(QString(), OrderSizing::mode_id(m)); // texts: retranslateUi()
    v->addWidget(size_combo_);
    auto* h = new QHBoxLayout;
    h->setSpacing(6);
    quantity_spin_ = new QDoubleSpinBox(box);
    quantity_spin_->setRange(0.01, 99999999);
    quantity_spin_->setDecimals(2);
    quantity_spin_->setValue(1.0);
    amount_spin_ = new QDoubleSpinBox(box);
    amount_spin_->setRange(0, 9999999999.0);
    amount_spin_->setDecimals(0);
    percent_spin_ = new QDoubleSpinBox(box);
    percent_spin_->setRange(0.1, 100);
    percent_spin_->setDecimals(1);
    percent_spin_->setValue(100);
    percent_spin_->setSuffix(QStringLiteral(" %"));
    of_label_ = new QLabel(box);
    capital_spin_ = new QDoubleSpinBox(box);
    capital_spin_->setRange(0, 9999999999.0);
    capital_spin_->setDecimals(0);
    for (QWidget* w :
         {static_cast<QWidget*>(quantity_spin_), static_cast<QWidget*>(amount_spin_),
          static_cast<QWidget*>(percent_spin_), static_cast<QWidget*>(of_label_), static_cast<QWidget*>(capital_spin_)})
        h->addWidget(w);
    h->setStretchFactor(quantity_spin_, 1);
    h->setStretchFactor(amount_spin_, 1);
    h->setStretchFactor(capital_spin_, 1);
    v->addLayout(h);
    connect(size_combo_, &QComboBox::currentIndexChanged, this, [this](int) { refresh_size_row(); });
    for (QDoubleSpinBox* s : {quantity_spin_, amount_spin_, percent_spin_, capital_spin_})
        connect(s, &QDoubleSpinBox::valueChanged, this, [this](double) { refresh_size_note(); });
    return box;
}

QWidget* AlgoDeployDialog::build_window_row() {
    auto* w = new QWidget(this);
    auto* h = new QHBoxLayout(w);
    h->setContentsMargins(0, 0, 0, 0);
    window_check_ = new QCheckBox(tr("Only"), w);
    // Suggested entry window: from a quarter of an hour after the open to half an hour before
    // the close of the user's own exchange (09:30-15:00 in India, and as it was in the US).
    QTime from(9, 30);
    QTime to(15, 0);
    const auto& home = core::market::MarketProfileStore::instance().current();
    const auto* venue = core::market::venue_by_code(home.venues.value(0));
    if (venue && home.id != QLatin1String("US") && venue->close_min - venue->open_min > 60) {
        from = QTime(0, 0).addSecs((venue->open_min + 15) * 60);
        to = QTime(0, 0).addSecs((venue->close_min - 30) * 60);
    }
    window_start_ = new QTimeEdit(from, w);
    window_end_ = new QTimeEdit(to, w);
    window_start_->setDisplayFormat(QStringLiteral("HH:mm"));
    window_end_->setDisplayFormat(QStringLiteral("HH:mm"));
    window_start_->setEnabled(false);
    window_end_->setEnabled(false);
    h->addWidget(window_check_);
    h->addWidget(window_start_);
    h->addWidget(new QLabel(QStringLiteral("–"), w));
    h->addWidget(window_end_);
    h->addStretch();
    connect(window_check_, &QCheckBox::toggled, this, [this](bool on) {
        window_start_->setEnabled(on);
        window_end_->setEnabled(on);
    });
    w->setToolTip(tr("New entries only inside this window, in the exchange's local time. Exits are never "
                     "blocked."));
    return w;
}

void AlgoDeployDialog::set_risk_defaults(double quantity, double max_order_value) {
    if (quantity_spin_ && quantity > 0.0)
        quantity_spin_->setValue(quantity);
    if (max_order_spin_ && max_order_value >= 0.0)
        max_order_spin_->setValue(max_order_value);
}

void AlgoDeployDialog::on_mode_changed(int index) {
    // The account is shown in BOTH modes: it is where the prices come from (warm-up history +
    // live quotes). Live additionally routes real orders through it; paper simulates the fills.
    // Hiding it for paper is what made users ask "which broker is it even using?".
    Q_UNUSED(index);
    const bool is_live = this->is_live();
    account_label_->setText(is_live ? tr("Broker (orders + data):") : tr("Prices from:"));
    populate_accounts(); // the built-in paper account cannot trade live

    // Live vs paper must be legible at a glance, not inferred from a dropdown:
    // red banner + red destructive-styled action button + explicit button text.
    if (live_warning_)
        live_warning_->setVisible(is_live);
    if (buttons_) {
        if (auto* ok_btn = buttons_->button(QDialogButtonBox::Ok)) {
            ok_btn->setText(is_live ? tr("DEPLOY LIVE") : tr("DEPLOY (PAPER)"));
            ok_btn->setStyleSheet(
                is_live ? QString("QPushButton { background: %3; color: %1;"
                                  " border: 1px solid %1; font-size: " + fincept::ui::fonts::px(-3) + "px; font-weight: 700; padding: 6px 20px; }"
                                  "QPushButton:hover { background: %1; color: %2; }")
                              .arg(colors::DANGER(), colors::TEXT_ON_ACCENT(), colors::alpha(colors::DANGER, 0.12))
                        : QString("QPushButton { background: %1; color: %2; border: 1px solid %3;"
                                  " font-size: " + fincept::ui::fonts::px(-3) + "px; font-weight: 700; padding: 6px 20px; }"
                                  "QPushButton:hover { border-color: %4; color: %4; }")
                              .arg(colors::BG_RAISED(), colors::TEXT_PRIMARY(), colors::BORDER_DIM(), colors::CYAN()));
        }
    }
    setWindowTitle(is_live ? tr("Deploy Strategy — LIVE") : tr("Deploy Strategy — Paper"));
}

void AlgoDeployDialog::populate_accounts() {
    const QString chosen = account_id();
    QSignalBlocker quiet(account_combo_);
    account_combo_->clear();
    auto& manager = AccountManager::instance();
    const auto accounts = manager.active_accounts();
    for (const auto& acct : accounts)
        if (manager.connection_state(acct.account_id) == ConnectionState::Connected)
            account_combo_->addItem(acct.display_name, acct.account_id);
    // No broker is needed for paper: the terminal's own paper account has public prices. Options
    // are the exception, their chains come from a broker.
    if (!is_live() && !is_fno())
        account_combo_->addItem(tr("Public prices, no broker"), QString::fromLatin1(kBuiltinPaperAccountId));
    if (account_combo_->count() == 0)
        account_combo_->addItem(tr("No connected accounts"), "");
    account_combo_->setCurrentIndex(std::max(0, account_combo_->findData(chosen)));
    quiet.unblock();
    on_account_changed(account_combo_->currentIndex());
}

void AlgoDeployDialog::on_account_changed(int index) {
    if (index < 0)
        return;
    populate_broker_fields(account_combo_->itemData(index).toString());
    account_combo_->setToolTip(on_public_prices() ? tr("Renewed about every 30 seconds. Some exchanges deliver them 15 "
                                                       "minutes late.")
                                                  : QString());
    refresh_book_check();
}

void AlgoDeployDialog::populate_broker_fields(const QString& account_id) {
    const QString exchange = exchange_id();
    exchange_combo_->clear();
    product_type_combo_->clear();

    if (is_builtin_paper_account(account_id)) {
        // Every exchange the terminal knows the hours of, the user's own first.
        const QStringList home = core::market::MarketProfileStore::instance().current().venues;
        for (const QString& id : home)
            if (const auto* v = core::market::venue_by_code(id))
                exchange_combo_->addItem(QStringLiteral("%1 — %2").arg(v->id, core::market::venue_display_name(*v)),
                                         v->id);
        for (const auto& v : core::market::all_venues())
            if (v.kind != core::market::VenueKind::Futures && exchange_combo_->findData(v.id) < 0)
                exchange_combo_->addItem(QStringLiteral("%1 — %2").arg(v.id, core::market::venue_display_name(v)),
                                         v.id);
        product_type_combo_->addItem(tr("Delivery (kept overnight)"), static_cast<int>(ProductType::Delivery));
        product_type_combo_->addItem(tr("Intraday (closed at the end of the session)"),
                                     static_cast<int>(ProductType::Intraday));
    } else if (auto* broker = account_id.isEmpty() ? nullptr : AccountManager::instance().broker_for(account_id)) {
        const auto profile = broker->profile();
        for (const auto& ex : profile.exchanges)
            exchange_combo_->addItem(ex, ex);
        for (const auto& pt : profile.product_types) {
            // Cover / bracket orders need stop + target legs the algo engine does not
            // send (it would have placed them as plain intraday orders) — not offered.
            if (pt.value == ProductType::CoverOrder || pt.value == ProductType::BracketOrder)
                continue;
            product_type_combo_->addItem(pt.label, static_cast<int>(pt.value));
        }
    }
    if (const int i = exchange_combo_->findData(exchange); i >= 0)
        exchange_combo_->setCurrentIndex(i);
}

void AlgoDeployDialog::grow_to_fit() {
    if (!isVisible())
        return;
    layout()->activate();
    int need =
        layout()->hasHeightForWidth() ? layout()->totalHeightForWidth(width()) : layout()->totalSizeHint().height();
    if (const QScreen* s = screen())
        need = std::min(need, s->availableGeometry().height());
    if (need > height())
        resize(width(), need);
}

void AlgoDeployDialog::refresh_book_check() {
    if (is_fno())
        return;
    const QString account = account_id();
    const bool can = !is_live() && !account.isEmpty() &&
                     (on_public_prices() || fincept::algo::paper_book::account_has_book(account));
    book_check_->setVisible(!is_live());
    if (can != book_check_->isEnabled())
        book_check_->setChecked(can);
    book_check_->setEnabled(can);
    book_check_->setToolTip(can ? tr("Its trades use the cash of the paper account, pay its fees and show in Equity "
                                     "Trading; an order the account cannot pay for is refused. Off: the deployment "
                                     "keeps a book of its own, without a cash limit.")
                                : tr("This account is in LIVE mode, so it has no paper account to trade in. The "
                                     "deployment keeps a book of its own."));
}

// ── Size of an entry ────────────────────────────────────────────────────────

double AlgoDeployDialog::stop_pct() const {
    return stop_loss_ > 0 ? stop_loss_ : trailing_stop_;
}

OrderSizing AlgoDeployDialog::sizing() const {
    OrderSizing s;
    if (!size_combo_)
        return s;
    s.mode = OrderSizing::mode_from_id(size_combo_->currentData().toString());
    s.value = s.mode == SizeMode::Amount ? amount_spin_->value() : s.uses_capital() ? percent_spin_->value() : 0.0;
    s.capital = s.uses_capital() ? capital_spin_->value() : 0.0;
    return s;
}

QString AlgoDeployDialog::sizing_text() const {
    namespace fmt = fincept::ui::formatting;
    const OrderSizing s = sizing();
    const QString ccy = deploy_currency();
    switch (s.mode) {
        case SizeMode::Amount:
            return tr("%1 per trade").arg(fmt::money(s.value, ccy));
        case SizeMode::Capital:
            return tr("%1 of %2, profits and losses included")
                .arg(fmt::pct(s.value, 1, false), fmt::money(s.capital, ccy));
        case SizeMode::Risk:
            return tr("a stop-loss costs %1 of %2").arg(fmt::pct(s.value, 1, false), fmt::money(s.capital, ccy));
        case SizeMode::Quantity:
            break;
    }
    return fmt::quantity(quantity_spin_->value(), quantity_spin_->decimals());
}

void AlgoDeployDialog::refresh_size_row() {
    if (!size_combo_ || is_fno())
        return;
    const OrderSizing s = sizing();
    quantity_spin_->setVisible(s.is_fixed());
    amount_spin_->setVisible(s.mode == SizeMode::Amount);
    percent_spin_->setVisible(s.uses_capital());
    of_label_->setVisible(s.uses_capital());
    capital_spin_->setVisible(s.uses_capital());
    // Coins are traded in fractions.
    const auto* venue = fincept::algo::algo_venue(symbols().value(0), exchange_id());
    const bool coins = venue && venue->is_24x7();
    quantity_spin_->setDecimals(coins ? 6 : 2);
    quantity_spin_->setMinimum(coins ? 0.000001 : 0.01);
    refresh_size_note();
}

void AlgoDeployDialog::refresh_size_note() {
    if (!size_note_ || is_fno())
        return;
    namespace fmt = fincept::ui::formatting;
    const OrderSizing s = sizing();
    const QString symbol = symbols().value(0);
    const double price = prices_.value(ticker_of(symbol), 0.0);
    QString text;
    bool bad = false;
    if (s.mode == SizeMode::Risk && stop_pct() <= 0) {
        text = tr("The strategy has no stop-loss, so there is nothing to work the size out from.");
        bad = true;
    } else if (std::isfinite(price) && price > 0) {
        const auto* venue = fincept::algo::algo_venue(symbol, exchange_id());
        const auto costs = fincept::algo::with_tradable_lot(
            fincept::algo::execution::model_or_default(cost_model_, fincept::algo::venue_country_of(venue),
                                                       fincept::algo::bar_seconds_for(timeframe_combo_->currentText()) <
                                                           86400),
            venue && venue->is_24x7());
        const auto side = side_combo_->currentData().toString() == QLatin1String("SELL") ? fincept::algo::FillSide::Sell
                                                                                         : fincept::algo::FillSide::Buy;
        const double units = s.is_fixed() ? quantity_spin_->value() : s.units(costs, side, price, 0, stop_pct());
        const QString ccy = deploy_currency();
        const auto inst = fmt::instrument_for_symbol(symbol, ccy);
        if (units > 0) {
            text = tr("%4: now about %1 × %2 = %3")
                       .arg(fmt::quantity(units, venue && venue->is_24x7() ? 6 : 2),
                            fmt::price_with_symbol(price, inst), fmt::money(units * price, ccy), symbol);
            const double most = max_order_spin_ ? max_order_spin_->value() : 0;
            if (most > 0 && units * price > most) {
                text += QStringLiteral(". ") + tr("That is more than the max order value: no entry would be placed.");
                bad = true;
            }
        } else {
            text = tr("Too little for one unit of %1 at %2: no entry would be placed.")
                       .arg(symbol, fmt::price_with_symbol(price, inst));
            bad = true;
        }
    }
    if (size_note_->property("bad").toBool() != bad) {
        size_note_->setProperty("bad", bad);
        size_note_->style()->polish(size_note_);
    }
    size_note_->setText(text);
    size_note_->setVisible(!text.isEmpty());
    grow_to_fit();
}

// ── Do the symbols have a price? ────────────────────────────────────────────

void AlgoDeployDialog::ask_for_prices() {
    if (is_fno())
        return;
    QStringList tickers;
    for (const QString& s : symbols().mid(0, kDeployMaxSymbols))
        if (const QString t = ticker_of(s); !t.isEmpty() && !prices_.contains(t) && !tickers.contains(t))
            tickers << t;
    if (tickers.isEmpty()) {
        prices_pending_ = false;
        refresh_price_note();
        refresh_size_note();
        return;
    }
    const int seq = ++price_seq_;
    prices_pending_ = true;
    refresh_price_note();
    QPointer<AlgoDeployDialog> self = this;
    services::algo::AlgoTradingService::lookup_public_prices(
        tickers, [self, seq, tickers](bool answered, const QHash<QString, double>& prices) {
            if (!self)
                return;
            self->prices_.insert(prices);
            if (answered) // and without these: no such listing
                for (const QString& t : tickers)
                    if (!self->prices_.contains(t))
                        self->prices_.insert(t, std::numeric_limits<double>::quiet_NaN());
            if (seq == self->price_seq_)
                self->prices_pending_ = false;
            self->refresh_price_note();
            self->refresh_size_note();
        });
}

void AlgoDeployDialog::refresh_price_note() {
    if (!price_note_ || is_fno())
        return;
    namespace fmt = fincept::ui::formatting;
    const QStringList list = symbols();
    QStringList found, missing;
    for (const QString& s : list) {
        const QString ticker = ticker_of(s);
        const double price = prices_.value(ticker, 0.0);
        if (price > 0)
            found << QStringLiteral("%1 %2").arg(
                s, fmt::price_with_symbol(
                       price, fmt::instrument_for_symbol(s, fincept::ui::algo::algo_currency_for(s, exchange_id()))));
        else if (ticker.isEmpty() || std::isnan(price) || !prices_pending_)
            missing << s;
    }
    QString text;
    // At a broker the symbol may have a name of its own: only what is known is said there.
    const bool bad = on_public_prices() && !missing.isEmpty();
    if (bad)
        text = tr("No public price for %1 on %2. Check the symbol and the exchange.")
                   .arg(missing.join(QStringLiteral(", ")), exchange_id());
    else if (!found.isEmpty())
        text = found.mid(0, 4).join(QStringLiteral(" · ")) +
               (found.size() > 4 ? tr(" and %1 more").arg(found.size() - 4) : QString());
    else if (prices_pending_ && !list.isEmpty())
        text = tr("Looking up the price…");
    else if (list.isEmpty())
        text = tr("Several symbols, separated by commas, start one deployment each.");
    if (price_note_->property("bad").toBool() != bad) {
        price_note_->setProperty("bad", bad);
        price_note_->style()->polish(price_note_);
    }
    price_note_->setText(text);
    price_note_->setVisible(!text.isEmpty());
    grow_to_fit();
}

void AlgoDeployDialog::set_tested(const QStringList& symbols, double capital, const QStringList& notes) {
    set_market(QString::fromLatin1(kBuiltinPaperAccountId), exchange_id());
    set_symbol(symbols.join(QStringLiteral(", ")));
    size_combo_->setCurrentIndex(std::max(0, size_combo_->findData(OrderSizing::mode_id(SizeMode::Capital))));
    if (capital > 0)
        capital_spin_->setValue(capital);
    tested_notes_ = notes;
    refresh_backtest_note();
}

void AlgoDeployDialog::set_terms_of(const AlgoDeployment& d) {
    set_market(d.broker_account_id, d.exchange);
    if (!is_fno())
        set_symbol(d.symbol);
    if (const int i = side_combo_->findData(d.entry_side); i >= 0)
        side_combo_->setCurrentIndex(i);
    if (const int i = timeframe_combo_->findText(d.timeframe); i >= 0)
        timeframe_combo_->setCurrentIndex(i);
    for (int i = 0; i < product_type_combo_->count(); ++i)
        if (d.product_type ==
            QLatin1String(product_type_str(static_cast<ProductType>(product_type_combo_->itemData(i).toInt()))))
            product_type_combo_->setCurrentIndex(i);
    refresh_size_row(); // the decimals of the quantity
    set_risk_defaults(d.quantity, d.max_order_value);
    if (const OrderSizing s = OrderSizing::from_risk_limits(d.risk_limits); !s.is_fixed()) {
        size_combo_->setCurrentIndex(std::max(0, size_combo_->findData(OrderSizing::mode_id(s.mode))));
        (s.mode == SizeMode::Amount ? amount_spin_ : percent_spin_)->setValue(s.value);
        if (s.uses_capital())
            capital_spin_->setValue(s.capital);
    }
    if (book_check_->isEnabled() && d.mode != QLatin1String("live"))
        book_check_->setChecked(!d.paper_portfolio_id.isEmpty());
    max_loss_spin_->setValue(d.max_daily_loss);
    const auto r = fincept::algo::DeploymentRiskLimits::from_json(d.risk_limits);
    max_dd_spin_->setValue(r.max_drawdown);
    max_trades_spin_->setValue(r.max_trades_per_day);
    window_check_->setChecked(r.has_window());
    if (r.has_window()) {
        window_start_->setTime(QTime::fromString(r.window_start, QStringLiteral("HH:mm")));
        window_end_->setTime(QTime::fromString(r.window_end, QStringLiteral("HH:mm")));
    }
    flatten_check_->setChecked(r.flatten_on_stop);
}

void AlgoDeployDialog::showEvent(QShowEvent* event) {
    QDialog::showEvent(event);
    QTimer::singleShot(0, this, &AlgoDeployDialog::grow_to_fit);
    ask_for_prices();
}

void AlgoDeployDialog::on_ok() {
    // For F&O deployments the symbol field holds a read-only context label, not a
    // tradeable symbol — skip the "symbol required" guard.
    const bool is_fno = this->is_fno();
    const QStringList list = is_fno ? QStringList() : symbols();
    if (!is_fno && list.isEmpty()) {
        QMessageBox::warning(this, tr("Validation"), tr("Symbol is required."));
        return;
    }
    if (list.size() > kDeployMaxSymbols) {
        QMessageBox::warning(this, tr("Validation"),
                             tr("At most %1 symbols can be deployed at once.").arg(kDeployMaxSymbols));
        return;
    }
    if (is_fno && fno_underlying_.trimmed().isEmpty()) {
        QMessageBox::warning(this, tr("Deploy"), tr("Select an underlying for the F&O deployment."));
        return;
    }
    // One amount for all of them, so it has to be one currency.
    QStringList currencies;
    for (const QString& s : list)
        if (const QString c = fincept::ui::algo::algo_currency_for(s, exchange_id(), QString());
            !c.isEmpty() && !currencies.contains(c))
            currencies << c;
    if (currencies.size() > 1) {
        QMessageBox::warning(this, tr("Validation"),
                             tr("These symbols trade in different currencies (%1), but the amounts here are in one. "
                                "Deploy them separately.")
                                 .arg(currencies.join(QStringLiteral(", "))));
        return;
    }
    const OrderSizing size = sizing();
    if (!is_fno && size.is_fixed() && quantity_spin_->value() <= 0) {
        QMessageBox::warning(this, tr("Validation"), tr("Quantity must be > 0."));
        return;
    }
    if (!is_fno && !size.valid(stop_pct())) {
        QMessageBox::warning(
            this, tr("Validation"),
            size.mode == SizeMode::Risk && stop_pct() <= 0
                ? tr("This size is worked out from the stop-loss, and the strategy has none. Give it a "
                     "stop-loss in the Builder, or choose another size.")
                : tr("Enter how much an entry may cost, and the capital it is taken from."));
        return;
    }

    const QString mode = mode_combo_->currentData().toString();

    // BOTH modes take their prices from the chosen account (DeploymentRunner subscribes the
    // quote feed through it). With none selected the deployment starts and never sees a price —
    // so refuse here, with the reason.
    if (account_id().isEmpty()) {
        QMessageBox::warning(this, tr("Validation"),
                             is_fno ? tr("No connected broker account is selected. Option chains come from a "
                                         "broker, for paper deployments too.\n\nConnect a broker in Equity Trading, "
                                         "then deploy again.")
                                    : tr("Live orders need a connected broker account.\n\nConnect a broker in Equity "
                                         "Trading, or deploy in paper mode, which needs none."));
        return;
    }
    if (on_public_prices()) {
        QStringList unknown;
        for (const QString& s : list)
            if (!(prices_.value(ticker_of(s), 0.0) > 0))
                unknown << s;
        if (!unknown.isEmpty()) {
            QMessageBox box(QMessageBox::Warning, tr("No price"),
                            tr("There is no public price for %1 on %2 (yet). Without one the deployment runs but "
                               "cannot trade.\n\nDeploy anyway?")
                                .arg(unknown.join(QStringLiteral(", ")), exchange_id()),
                            QMessageBox::Yes | QMessageBox::Cancel, this);
            box.setDefaultButton(QMessageBox::Cancel);
            if (box.exec() != QMessageBox::Yes)
                return;
        }
        QString why;
        if (!fincept::algo::paper_book::ensure_builtin_account(&why)) {
            QMessageBox::warning(this, tr("Deploy"), why);
            return;
        }
    }

    if (mode == "live") {
        const QString account_id = this->account_id();
        auto creds = AccountManager::instance().load_credentials(account_id);
        if (creds.access_token.isEmpty()) {
            QMessageBox::warning(this, tr("Validation"),
                                 tr("Account credentials expired. Re-authenticate in Equity Trading."));
            return;
        }

        // ── Live confirmation gate ───────────────────────────────────────────
        // Going live is irreversible from this dialog's point of view: the engine
        // starts a runner that will place real broker orders unattended. Restate
        // the exact terms and require a deliberate second confirmation, defaulted
        // to Cancel.
        const auto account = AccountManager::instance().get_account(account_id);
        const QString acct_label = account.display_name.isEmpty() ? account_id : account.display_name;
        const bool is_fno_confirm = is_fno;
        const QString instrument = is_fno_confirm
                                       ? tr("%1 %2 (%3)").arg(fno_underlying_, fno_expiry_rule_, fno_instrument_type_)
                                   : list.size() == 1 ? list.first()
                                                      : tr("%1 (%2 deployments, each with these terms)")
                                                            .arg(list.join(QStringLiteral(", ")))
                                                            .arg(list.size());
        // Limits in the deployment's quote currency (no unit when it is not known).
        namespace fmt = fincept::ui::formatting;
        const QString limit_ccy = deploy_currency();
        const QString max_order_text =
            max_order_spin_->value() > 0 ? fmt::money(max_order_spin_->value(), limit_ccy) : tr("no limit");
        const QString max_loss_text =
            max_loss_spin_->value() > 0 ? fmt::money(max_loss_spin_->value(), limit_ccy) : tr("no limit");

        // What is actually traded: the single symbol's side × quantity, or — for
        // F&O — every leg's side, type, strike rule and lots (the dialog's Entry
        // Side / Quantity are not used for a basket and are not shown).
        QString trade_lines;
        if (is_fno_confirm) {
            trade_lines = tr("  Legs (each lots × the contract's lot size):\n");
            for (int i = 0; i < fno_legs_.size(); ++i) {
                const auto& l = fno_legs_[i];
                QString strike = l.strike_mode;
                if (l.strike_mode != QLatin1String("ATM"))
                    strike += QStringLiteral(" ") + QString::number(l.strike_value);
                trade_lines += tr("    %1. %2 %3 %4 × %5 lot(s)\n")
                                   .arg(i + 1)
                                   .arg(l.side, l.kind, strike)
                                   .arg(l.lots);
            }
            if (fno_legs_.isEmpty())
                trade_lines += tr("    (no legs)\n");
        } else {
            trade_lines = tr("  Entry side:      %1\n"
                             "  Size:            %2\n")
                              .arg(side_combo_->currentData().toString(), sizing_text());
        }

        const QString terms = tr("You are about to deploy \"%1\" to LIVE trading.\n\n"
                                 "It will place REAL orders on a REAL account, unattended,\n"
                                 "until you stop it from the Dashboard.\n\n"
                                 "  Instrument:      %2\n"
                                 "%3"
                                 "  Timeframe:       %4\n"
                                 "  Broker account:  %5 (%6)\n"
                                 "  Exchange:        %7\n"
                                 "  Max order value: %8\n"
                                 "  Max daily loss:  %9\n")
                                  .arg(strategy_name_, instrument, trade_lines, timeframe_combo_->currentText(),
                                       acct_label, account.broker_id, exchange_id(), max_order_text, max_loss_text);
        // The extra risk limits and what the strategy did in its last backtest,
        // so the confirmation states every term the deployment runs under.
        const QString extra = tr("  Risk limits:     %1\n\n%2\n\nDeploy live?")
                                  .arg(risk_limits_text(), backtest_summary_text());
        const auto answer = QMessageBox::warning(this, tr("Confirm LIVE deployment"), terms + extra,
                                                 QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
        if (answer != QMessageBox::Yes)
            return;
    }

    AlgoDeployment terms;
    terms.strategy_id = strategy_id_;
    terms.strategy_name = strategy_name_;
    terms.strategy_kind = kind_to_string(kind_from_id(strategy_id_));
    terms.mode = mode;
    terms.entry_side = side_combo_->currentData().toString();
    terms.timeframe = timeframe_combo_->currentText();
    terms.quantity = quantity_spin_->value();
    terms.max_order_value = max_order_spin_->value();
    terms.max_daily_loss = max_loss_spin_->value();
    terms.risk_limits = risk_limits_json();
    // The strategy's cost model rides with the deployment: paper fills charge it,
    // live P&L deducts it as an estimate.
    terms.cost_model = cost_model_;

    // The account in BOTH modes — it's the market-data source. Live additionally routes real
    // orders through it (backend=equity_broker); paper simulates fills (backend=paper).
    const auto account = AccountManager::instance().get_account(account_id());
    terms.broker_id = account.broker_id;
    terms.broker_account_id = account_id();
    terms.exchange = exchange_id();
    terms.product_type =
        product_type_str(static_cast<trading::ProductType>(product_type_combo_->currentData().toInt()));
    terms.backend = backend_to_string(mode == "live" ? TradingBackend::EquityBroker : TradingBackend::Paper);
    if (mode != "live" && !is_fno && book_check_->isEnabled() && book_check_->isChecked())
        terms.paper_portfolio_id = fincept::algo::paper_book::of_account();

    // The id minted here is the runner key, the algo_deployments primary key, and the WHERE of
    // every status UPDATE.
    results_.clear();
    if (is_fno) {
        // F&O: instrument_type / underlying / expiry rule, no single symbol. Concrete legs and
        // expiry are resolved at entry-time by the runner (P3).
        terms.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        terms.instrument_type = fno_instrument_type_;
        terms.underlying = fno_underlying_;
        terms.resolved_expiry = fno_expiry_rule_;
        results_.append(terms);
    }
    for (const QString& symbol : list) {
        AlgoDeployment d = terms;
        d.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        d.symbol = symbol;
        if (on_public_prices()) // a symbol may name its own exchange: VOD.L, BTC-USD
            if (const auto* venue = fincept::algo::algo_venue(symbol, terms.exchange))
                d.exchange = venue->id;
        results_.append(d);
    }

    accept();
}

int AlgoDeployDialog::start_deployments(QWidget* parent, const QVector<AlgoDeployment>& deployments,
                                        const AlgoStrategy& strategy) {
    auto& engine = fincept::algo::AlgoEngine::instance();
    QPointer<QWidget> guard(parent);
    int started = 0;
    for (const auto& d : deployments) {
        const QString symbol = d.symbol.isEmpty() ? d.underlying : d.symbol;
        // Confirm before deploying an exact duplicate of an already-running setup.
        if (engine.has_active_duplicate(d.strategy_id, d.symbol, d.mode, d.entry_side)) {
            const auto btn = QMessageBox::question(
                parent, tr("Already deployed"),
                tr("An identical deployment is already running:\n\n%1 · %2 · %3 · %4\n\nDeploy another copy anyway?")
                    .arg(d.strategy_name, symbol, d.mode.toUpper(), d.entry_side),
                QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
            if (!guard)
                return started;
            if (btn != QMessageBox::Yes)
                continue;
        }
        if (!engine.start_deployment(d, strategy)) {
            QMessageBox::warning(parent, tr("Deploy"),
                                 tr("%1 on %2 could not be saved, so it was not started. The log has the details.")
                                     .arg(d.strategy_name, symbol));
            if (!guard)
                return started;
            continue;
        }
        ++started;
        LOG_INFO("AlgoTrading",
                 QString("Deploy requested: id=%1 strategy='%2' symbol=%3 mode=%4 broker=%5 qty=%6 size=%7")
                     .arg(d.id, strategy.name, symbol, d.mode, d.broker_id)
                     .arg(d.quantity)
                     .arg(OrderSizing::mode_id(OrderSizing::from_risk_limits(d.risk_limits).mode)));
    }
    return started;
}

void AlgoDeployDialog::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange)
        retranslateUi();
    QDialog::changeEvent(event);
}

void AlgoDeployDialog::retranslateUi() {
    if (title_label_)
        title_label_->setText(tr("DEPLOY: %1").arg(strategy_name_));
    if (live_warning_)
        live_warning_->setText(tr("⚠  LIVE MODE — this strategy will place REAL orders with REAL money."));
    if (symbol_edit_)
        symbol_edit_->setPlaceholderText(core::market::symbol_hint(1));
    if (symbol_label_)
        symbol_label_->setText(is_fno() ? tr("Underlying:") : tr("Symbols:"));
    if (book_check_)
        book_check_->setText(tr("Trade in the paper account"));
    if (of_label_)
        of_label_->setText(tr("of"));
    if (size_combo_) {
        size_combo_->setItemText(0, tr("Fixed quantity"));
        size_combo_->setItemText(1, tr("Amount per trade"));
        size_combo_->setItemText(2, tr("% of capital, as in the backtest"));
        size_combo_->setItemText(3, tr("% of capital lost at the stop-loss"));
    }
    if (mode_label_)
        mode_label_->setText(tr("Mode:"));
    if (side_label_)
        side_label_->setText(tr("Entry Side:"));
    if (account_label_)
        account_label_->setText(tr("Account:"));
    if (exchange_label_)
        exchange_label_->setText(tr("Exchange:"));
    if (product_type_label_)
        product_type_label_->setText(tr("Product Type:"));
    if (timeframe_label_)
        timeframe_label_->setText(tr("Timeframe:"));
    if (quantity_label_)
        quantity_label_->setText(tr("Size of an entry:"));
    if (max_order_label_)
        max_order_label_->setText(tr("Max Order Value:"));
    if (max_loss_label_)
        max_loss_label_->setText(tr("Max Daily Loss:"));
    if (max_dd_label_)
        max_dd_label_->setText(tr("Max Drawdown:"));
    if (max_trades_label_)
        max_trades_label_->setText(tr("Max Trades / Day:"));
    if (window_label_)
        window_label_->setText(tr("Entry Window:"));
    if (window_check_)
        window_check_->setText(tr("Only"));
    if (session_note_)
        session_note_->setText(session_note_text());
    if (flatten_check_)
        flatten_check_->setText(tr("STOP closes the open position first"));
    if (max_dd_spin_)
        max_dd_spin_->setSpecialValueText(tr("No limit"));
    if (max_trades_spin_)
        max_trades_spin_->setSpecialValueText(tr("Unlimited"));
    refresh_backtest_note();

    // Combo visible labels (userData keys unchanged).
    if (mode_combo_ && mode_combo_->count() >= 2) {
        mode_combo_->setItemText(0, tr("Paper"));
        mode_combo_->setItemText(1, tr("Live"));
    }
    if (side_combo_ && side_combo_->count() >= 2) {
        side_combo_->setItemText(0, tr("BUY"));
        side_combo_->setItemText(1, tr("SELL"));
    }
    if (max_order_spin_)
        max_order_spin_->setSpecialValueText(tr("No limit"));
    if (max_loss_spin_)
        max_loss_spin_->setSpecialValueText(tr("No limit"));
    // Window title and the OK button's text/skin are mode-dependent (paper vs
    // live) — re-derive them rather than resetting to a neutral "DEPLOY", which
    // would erase the live-mode warning styling on a language switch.
    if (mode_combo_)
        on_mode_changed(mode_combo_->currentIndex());
    // (which rebuilds the accounts with their texts)
    refresh_price_note();
    refresh_size_note();
}

} // namespace fincept::screens
