#include "screens/fno/BuilderSubTab.h"

#include "core/i18n/MessageTexts.h"
#include "core/logging/Logger.h"
#include "datahub/DataHub.h"
#include "datahub/DataHubMetaTypes.h"
#include "screens/fno/BuilderAnalyticsRibbon.h"
#include "screens/fno/FnoFormat.h"
#include "screens/fno/LegEditorTable.h"
#include "screens/fno/PayoffStripWidget.h"
#include "screens/fno/StrategyOrderFlow.h"
#include "screens/fno/TemplateToolbar.h"
#include "services/options/ChainMath.h"
#include "services/options/OptionChainService.h"
#include "services/options/OptionExpiry.h"
#include "services/options/StrategyAnalytics.h"
#include "services/options/StrategyOrders.h"
#include "services/options/StrategyTemplates.h"
#include "storage/repositories/StrategiesRepository.h"
#include "trading/UnifiedTrading.h"
#include "trading/instruments/InstrumentService.h"
#include "ui/formatting/FormatWidgets.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/notifications/NotificationService.h"
#include "ui/theme/StyleSheets.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/EmptyState.h"
#include "ui/widgets/LoadingSkeleton.h"

#include <QHBoxLayout>
#include <QHideEvent>
#include <QInputDialog>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QShowEvent>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTimeZone>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace fincept::screens::fno {

namespace {

/// Live premium of a leg's own contract; 0 when the chain on screen does not carry it, or
/// has no price for it.
double fnobuilder_live_premium(const fincept::services::options::OptionChain& chain,
                               const fincept::services::options::StrategyLeg& leg) {
    const auto* row = fincept::services::options::chain_math::leg_row(chain, leg);
    if (!row)
        return 0.0;
    return leg.type == fincept::trading::InstrumentType::CE ? row->ce_quote.ltp : row->pe_quote.ltp;
}

/// Fill in any leg whose lot size the chain didn't carry (Fyers' options-chain
/// endpoint omits it entirely, so `StrategyTemplates::instantiate` copies a 0).
/// Without this a template-built strategy is un-tradable, and — before the
/// Builder's pre-flight check existed — would have dispatched one *unit* per
/// lot. All contracts on one underlying/expiry share a lot size, so a sibling
/// lookup is authoritative.
void backfill_lot_sizes(QVector<fincept::services::options::StrategyLeg>& legs,
                        const fincept::services::options::OptionChain& chain) {
    bool any_missing = false;
    for (const auto& leg : legs)
        if (leg.lot_size <= 0)
            any_missing = true;
    if (!any_missing || chain.broker_id.isEmpty())
        return;

    auto& insts = fincept::trading::InstrumentService::instance();
    int shared_lot = 0;
    const auto siblings =
        insts.find_options_for_underlying(chain.broker_id, chain.underlying, chain.expiry, chain.exchange);
    for (const auto& in : siblings) {
        if (in.lot_size > 0) {
            shared_lot = in.lot_size;
            break;
        }
    }
    for (auto& leg : legs) {
        if (leg.lot_size > 0)
            continue;
        if (!leg.symbol.isEmpty()) {
            if (auto inst = insts.resolve(leg.symbol, chain.broker_id); inst && inst->lot_size > 0) {
                leg.lot_size = inst->lot_size;
                continue;
            }
        }
        // A saved leg may belong to another underlying, with another lot size.
        const bool on_chain = leg.symbol.isEmpty() ||
                              (fincept::services::options::same_expiry(leg.expiry, chain.expiry) &&
                               fincept::services::options::chain_math::symbol_names(leg.symbol, chain.underlying));
        if (shared_lot > 0 && on_chain)
            leg.lot_size = shared_lot;
    }
}

/// A leg as saved with the Builder's state (save_state / restore_state).
QVariantMap fnobuilder_leg_to_map(const fincept::services::options::StrategyLeg& l) {
    return {{QStringLiteral("token"), l.instrument_token},
            {QStringLiteral("symbol"), l.symbol},
            {QStringLiteral("type"), int(l.type)},
            {QStringLiteral("strike"), l.strike},
            {QStringLiteral("expiry"), l.expiry},
            {QStringLiteral("lot_size"), l.lot_size},
            {QStringLiteral("lots"), l.lots},
            {QStringLiteral("entry"), l.entry_price},
            {QStringLiteral("iv"), l.iv_at_entry},
            {QStringLiteral("active"), l.is_active}};
}

fincept::services::options::StrategyLeg fnobuilder_leg_from_map(const QVariantMap& m) {
    fincept::services::options::StrategyLeg l;
    l.instrument_token = m.value(QStringLiteral("token")).toLongLong();
    l.symbol = m.value(QStringLiteral("symbol")).toString();
    l.type = fincept::trading::InstrumentType(m.value(QStringLiteral("type")).toInt());
    l.strike = m.value(QStringLiteral("strike")).toDouble();
    l.expiry = m.value(QStringLiteral("expiry")).toString();
    l.lot_size = m.value(QStringLiteral("lot_size")).toInt();
    l.lots = m.value(QStringLiteral("lots")).toInt();
    l.entry_price = m.value(QStringLiteral("entry")).toDouble();
    l.iv_at_entry = m.value(QStringLiteral("iv")).toDouble();
    l.is_active = m.value(QStringLiteral("active"), true).toBool();
    return l;
}

QString fnobuilder_series_key(const fincept::services::options::OptionChain& c) {
    return c.broker_id + QLatin1Char('|') + c.underlying + QLatin1Char('|') + c.expiry;
}

} // namespace

using fincept::services::options::OptionChain;
using fincept::services::options::OptionChainService;
using fincept::services::options::Strategy;
using fincept::services::options::StrategyAnalytics;
using fincept::services::options::StrategyInstantiationOptions;
using fincept::services::options::StrategyLeg;
using fincept::services::options::StrategyOrderLeg;
using fincept::services::options::analytics::PayoffComputeOptions;
using namespace fincept::ui;

BuilderSubTab::BuilderSubTab(QWidget* parent) : QWidget(parent) {
    setObjectName("fnoBuilderTab");
    setStyleSheet(QString("#fnoBuilderTab { background:%1; }"
                          "#fnoBldrFooter { background:%2; border-top:1px solid %3; }"
                          "#fnoSaveBtn, #fnoLoadBtn { background:%2; color:%4; border:1px solid %3; "
                          "  padding:5px 14px; font-size:" + fincept::ui::fonts::px(-4) + "px; font-weight:700; letter-spacing:0.4px; }"
                          "#fnoSaveBtn:hover, #fnoLoadBtn:hover { background:%5; }"
                          "#fnoTradeBtn { background:%3; color:%6; border:none; padding:5px 14px; "
                          "  font-size:" + fincept::ui::fonts::px(-4) + "px; font-weight:700; letter-spacing:0.4px; }"
                          "#fnoBldrOiLabel { color:%6; font-size:" + fincept::ui::fonts::px(-4) + "px; font-weight:700; "
                          "  letter-spacing:0.4px; background:transparent; }"
                          "#fnoBldrOiValue { color:%4; font-size:" + fincept::ui::fonts::px(-4) + "px; font-weight:700; background:transparent; }"
                          "QToolButton::menu-indicator { width:14px; }")
                      .arg(colors::BG_BASE(), colors::BG_RAISED(), colors::BORDER_DIM(), colors::TEXT_PRIMARY(),
                           colors::BG_HOVER(), colors::TEXT_SECONDARY()));

    setup_ui();
    connect(toolbar_, &TemplateToolbar::template_chosen, this, &BuilderSubTab::on_template_chosen);
    connect(toolbar_, &TemplateToolbar::add_leg_requested, this, [this]() {
        // A +1-lot call at the chain's ATM strike, resolved from the live chain. The
        // row used to be a strike-0 scratch leg with no way to edit its strike, so it
        // distorted the payoff and could never be completed. Strike and Type are now
        // editable in the table. A lot size the chain can't supply stays 0 - never
        // defaulted to 1, which would have dispatched ONE UNIT for "1 lot"; order_legs()
        // refuses such a row.
        legs_view_->leg_model()->append_blank_leg();
    });
    connect(legs_view_->leg_model(), &LegEditorModel::legs_changed, this, &BuilderSubTab::on_legs_changed);
    connect(save_btn_, &QPushButton::clicked, this, &BuilderSubTab::on_save_clicked);
    connect(load_btn_, &QToolButton::clicked, this, &BuilderSubTab::on_load_clicked);
    connect(trade_btn_, &QPushButton::clicked, this, &BuilderSubTab::trade_all);
    orders_ = new StrategyOrderFlow(this);
    connect(orders_, &StrategyOrderFlow::busy_changed, this, [this]() { update_trade_button_state(); });
    connect(orders_, &StrategyOrderFlow::margin_known, this,
            [this](const fincept::services::options::StrategyMargin& margin) {
                using Basis = fincept::services::options::StrategyMargin::Basis;
                if (margin.basis != Basis::None)
                    ribbon_->set_margin(margin.required, /*estimated*/ margin.basis == Basis::SumOfLegs);
            });

    connect(&OptionChainService::instance(), &OptionChainService::chain_published, this,
            [this](const OptionChain& chain) {
                // Only the series the Chain tab shows: a late publish of another
                // expiry / underlying (or an algo deployment's chain) would re-price
                // the legs by strike against the wrong contracts.
                if (!OptionChainService::instance().is_focus_chain(chain))
                    return;
                apply_chain(chain);
            });
    chain_subscribed_ = true;

    const auto& cached = OptionChainService::instance().last_chain();
    if (!cached.rows.isEmpty() && OptionChainService::instance().is_focus_chain(cached))
        apply_chain(cached);
    update_body();
    // A currency / number-format change re-formats the footer from the chain held;
    // the ribbon, leg table and payoff strip re-render themselves.
    fincept::ui::formatting::on_format_changed(this, [this]() { render_chain_footer(); });
}

void BuilderSubTab::render_chain_footer() {
    // The strategy's money is in the chain's currency (rupees on NSE, dollars on
    // Databento's US options).
    const QString ccy = fno_chain_ccy(last_chain_.broker_id);
    if (ribbon_)
        ribbon_->set_currency(ccy);
    if (last_chain_.rows.isEmpty() && last_chain_.pcr <= 0)
        return; // no chain yet: the footer keeps its "—"
    if (pcr_label_)
        pcr_label_->setText(fincept::ui::formatting::number(last_chain_.pcr, 2));
    // Same units as the header bar (the user's compact scheme), not thousands.
    if (ce_oi_label_)
        ce_oi_label_->setText(fno_fmt_oi(qint64(last_chain_.total_ce_oi), ccy));
    if (pe_oi_label_)
        pe_oi_label_->setText(fno_fmt_oi(qint64(last_chain_.total_pe_oi), ccy));
}

BuilderSubTab::~BuilderSubTab() {
    fincept::datahub::DataHub::instance().unsubscribe(this);
}

void BuilderSubTab::setup_ui() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // Row 1: analytics ribbon (2 rows, ~44px)
    ribbon_ = new BuilderAnalyticsRibbon(this);
    root->addWidget(ribbon_);

    // Row 2: template toolbar (28px)
    toolbar_ = new TemplateToolbar(this);
    root->addWidget(toolbar_);

    // Rows 3-4: leg editor (stretch) + payoff strip — or a skeleton while the Chain
    // tab loads / the "needs an option chain" page.
    body_ = new QStackedWidget(this);
    work_ = new QWidget(body_);
    auto* work_lay = new QVBoxLayout(work_);
    work_lay->setContentsMargins(0, 0, 0, 0);
    work_lay->setSpacing(0);
    legs_view_ = new LegEditorTable(work_);
    work_lay->addWidget(legs_view_, 1);
    chart_ = new PayoffStripWidget(work_);
    work_lay->addWidget(chart_);
    body_->addWidget(work_);
    skeleton_ = new fincept::ui::LoadingSkeleton(fincept::ui::LoadingSkeleton::Shape::Table, body_);
    skeleton_->set_row_count(4);
    skeleton_->set_message(fno_chain_loading_caption());
    body_->addWidget(skeleton_);
    no_chain_ = new fincept::ui::EmptyState(body_);
    connect(no_chain_, &fincept::ui::EmptyState::primary_clicked, this, &BuilderSubTab::open_chain_requested);
    body_->addWidget(no_chain_);
    root->addWidget(body_, 1);

    // Row 5: footer
    auto* footer = new QWidget(this);
    footer->setObjectName("fnoBldrFooter");
    auto* foot_lay = new QHBoxLayout(footer);
    foot_lay->setContentsMargins(8, 6, 8, 6);
    foot_lay->setSpacing(8);

    save_btn_ = new QPushButton(tr("SAVE"), footer);
    save_btn_->setObjectName("fnoSaveBtn");
    save_btn_->setCursor(Qt::PointingHandCursor);
    foot_lay->addWidget(save_btn_);

    load_btn_ = new QToolButton(footer);
    load_btn_->setObjectName("fnoLoadBtn");
    load_btn_->setText(tr("LOAD") + " \xe2\x96\xbe");
    load_btn_->setCursor(Qt::PointingHandCursor);
    load_btn_->setPopupMode(QToolButton::InstantPopup);
    foot_lay->addWidget(load_btn_);

    foot_lay->addSpacing(16);
    target_label_ = new QLabel(tr("TARGET +"), footer);
    target_label_->setObjectName("fnoBldrOiLabel");
    days_to_target_spin_ = new QSpinBox(footer);
    days_to_target_spin_->setRange(0, 365);
    days_to_target_spin_->setValue(0);
    days_to_target_spin_->setSuffix(" d");
    days_to_target_spin_->setToolTip(tr("Days from today for the dashed target-day P/L curve. 0 = T+0."));
    days_to_target_spin_->setStyleSheet(
        QString("QSpinBox { background:%1; color:%2; border:1px solid %3; padding:2px 4px; "
                "  font-size:" + fincept::ui::fonts::px(-3) + "px; min-width:54px; }")
            .arg(colors::BG_RAISED(), colors::TEXT_PRIMARY(), colors::BORDER_DIM()));
    connect(days_to_target_spin_, QOverload<int>::of(&QSpinBox::valueChanged), this,
            [this](int) { refresh_analytics(); });
    foot_lay->addWidget(target_label_);
    foot_lay->addWidget(days_to_target_spin_);

    foot_lay->addStretch(1);

    // PCR / OI labels on the right
    pcr_key_ = new QLabel(tr("PCR"), footer);
    pcr_key_->setObjectName("fnoBldrOiLabel");
    pcr_label_ = new QLabel(QString::fromUtf8("—"), footer);
    pcr_label_->setObjectName("fnoBldrOiValue");
    foot_lay->addWidget(pcr_key_);
    foot_lay->addWidget(pcr_label_);
    foot_lay->addSpacing(8);

    ce_key_ = new QLabel(tr("CE OI"), footer);
    ce_key_->setObjectName("fnoBldrOiLabel");
    ce_oi_label_ = new QLabel(QString::fromUtf8("—"), footer);
    ce_oi_label_->setObjectName("fnoBldrOiValue");
    foot_lay->addWidget(ce_key_);
    foot_lay->addWidget(ce_oi_label_);
    foot_lay->addSpacing(8);

    pe_key_ = new QLabel(tr("PE OI"), footer);
    pe_key_->setObjectName("fnoBldrOiLabel");
    pe_oi_label_ = new QLabel(QString::fromUtf8("—"), footer);
    pe_oi_label_->setObjectName("fnoBldrOiValue");
    foot_lay->addWidget(pe_key_);
    foot_lay->addWidget(pe_oi_label_);
    foot_lay->addSpacing(16);

    trade_btn_ = new QPushButton(tr("TRADE ALL"), footer);
    trade_btn_->setObjectName("fnoTradeBtn");
    trade_btn_->setProperty("fincept_agent_risk", "order");
    trade_btn_->setEnabled(false);
    trade_btn_->setToolTip(tr("Build a strategy first — Trade All needs at least one active leg."));
    trade_btn_->setCursor(Qt::PointingHandCursor);
    foot_lay->addWidget(trade_btn_);
    root->addWidget(footer);

    // ── Accessibility + keyboard traversal ────────────────────────────────
    save_btn_->setAccessibleName(tr("Save strategy"));
    load_btn_->setAccessibleName(tr("Load or delete a saved strategy"));
    days_to_target_spin_->setAccessibleName(tr("Days to target date"));
    trade_btn_->setAccessibleName(tr("Trade all active legs, on paper or live"));
    setTabOrder(toolbar_, legs_view_);
    setTabOrder(legs_view_, save_btn_);
    setTabOrder(save_btn_, load_btn_);
    setTabOrder(load_btn_, days_to_target_spin_);
    setTabOrder(days_to_target_spin_, trade_btn_);
}

QVariantMap BuilderSubTab::save_state() const {
    QVariantMap m;
    QVariantList legs;
    for (const auto& l : legs_view_->leg_model()->legs())
        legs.append(fnobuilder_leg_to_map(l));
    m[QStringLiteral("legs")] = legs;
    m[QStringLiteral("name")] = loaded_strategy_name_;
    m[QStringLiteral("strategy_id")] = loaded_strategy_id_;
    m[QStringLiteral("default")] = default_legs_;
    m[QStringLiteral("default_series")] = default_series_;
    m[QStringLiteral("target_days")] = days_to_target_spin_ ? days_to_target_spin_->value() : 0;
    return m;
}

void BuilderSubTab::restore_state(const QVariantMap& state) {
    QVector<StrategyLeg> legs;
    for (const QVariant& v : state.value(QStringLiteral("legs")).toList())
        legs.append(fnobuilder_leg_from_map(v.toMap()));
    if (days_to_target_spin_)
        days_to_target_spin_->setValue(state.value(QStringLiteral("target_days"), 0).toInt());
    applying_default_ = true; // restoring is not a user edit
    legs_view_->leg_model()->set_legs(legs);
    applying_default_ = false;
    loaded_strategy_name_ = state.value(QStringLiteral("name")).toString();
    loaded_strategy_id_ = state.value(QStringLiteral("strategy_id")).toLongLong();
    default_legs_ = !legs.isEmpty() && state.value(QStringLiteral("default")).toBool();
    default_series_ = state.value(QStringLiteral("default_series")).toString();
    if (!default_series_.isEmpty())
        default_tried_.insert(default_series_);
    refresh_analytics();
}

void BuilderSubTab::append_chain_leg(const StrategyLeg& leg) {
    if (default_legs_) {
        // The opening straddle was the tab's suggestion, not the user's strategy.
        applying_default_ = true;
        legs_view_->leg_model()->set_legs({});
        applying_default_ = false;
        default_legs_ = false;
        loaded_strategy_id_ = 0;
        loaded_strategy_name_.clear();
    }
    legs_view_->leg_model()->append_leg(leg);
}

void BuilderSubTab::set_chain_status(FnoChainStatus status, const QString& reason) {
    chain_status_ = status;
    chain_reason_ = reason;
    update_body();
}

void BuilderSubTab::set_external_chain(const OptionChain& chain) {
    apply_chain(chain);
}

void BuilderSubTab::apply_chain(const OptionChain& chain) {
    const bool series_changed = fnobuilder_series_key(chain) != fnobuilder_series_key(last_chain_);
    last_chain_ = chain;
    legs_view_->leg_model()->set_chain(last_chain_);
    render_chain_footer();
    if (series_changed && default_legs_ && !last_chain_.rows.isEmpty() &&
        fnobuilder_series_key(last_chain_) != default_series_) {
        // The untouched opening straddle follows the chain to its new series.
        applying_default_ = true;
        legs_view_->leg_model()->set_legs({});
        applying_default_ = false;
        default_legs_ = false;
    }
    seed_default_strategy();
    refresh_analytics();
    update_body();
}

void BuilderSubTab::seed_default_strategy() {
    if (!is_visible_ || last_chain_.rows.isEmpty() || !legs_view_->leg_model()->legs().isEmpty())
        return;
    const QString series = fnobuilder_series_key(last_chain_);
    if (default_tried_.contains(series))
        return; // the user cleared it for this series: leave the table empty
    default_tried_.insert(series);
    const auto* tpl = fincept::services::options::find(QStringLiteral("long_straddle"));
    if (!tpl && !fincept::services::options::catalog().isEmpty())
        tpl = &fincept::services::options::catalog().first();
    if (!tpl)
        return;
    auto r = fincept::services::options::instantiate(*tpl, last_chain_, {});
    if (r.is_err()) {
        LOG_DEBUG("FnoBuilder", QString("Default strategy not built: %1").arg(QString::fromStdString(r.error())));
        return;
    }
    auto legs = r.value().legs;
    backfill_lot_sizes(legs, last_chain_);
    applying_default_ = true;
    legs_view_->leg_model()->set_legs(legs);
    applying_default_ = false;
    default_legs_ = true;
    default_series_ = series;
    loaded_strategy_id_ = 0;
    loaded_strategy_name_ = tpl->name;
}

void BuilderSubTab::update_body() {
    if (!body_)
        return;
    if (!last_chain_.rows.isEmpty()) {
        body_->setCurrentWidget(work_);
        return;
    }
    // Loading — or the Chain tab already shows a chain this tab is about to receive.
    if (chain_status_ != FnoChainStatus::Unavailable) {
        body_->setCurrentWidget(skeleton_);
        return;
    }
    no_chain_->apply(fno_no_chain_spec(
        tr("Strategy builder"),
        tr("Build option strategies from the chain on the Chain tab: legs, payoff at expiry and on a target day, "
           "Greeks, breakevens and probability of profit."),
        chain_reason_, fincept::ui::LoadingSkeleton::Shape::Chart));
    body_->setCurrentWidget(no_chain_);
}

double BuilderSubTab::rate_for_chain() const {
    if (last_chain_.rate > 0)
        return last_chain_.rate;
    // The free delayed chain is a US chain: price it on the US curve, as Databento's.
    const QString b = last_chain_.broker_id;
    return OptionChainService::instance().risk_free_rate_for(fno_is_us_source(b) ? QStringLiteral("databento") : b);
}

PayoffComputeOptions BuilderSubTab::payoff_options() const {
    PayoffComputeOptions opts;
    opts.current_spot = last_chain_.spot;
    opts.days_to_target = days_to_target_spin_ ? days_to_target_spin_->value() : 0;
    opts.risk_free_rate = rate_for_chain();
    opts.carry = last_chain_.carry;
    opts.fallback_iv = fincept::services::options::chain_math::atm_iv(last_chain_);
    opts.venue = fno_expiry_venue(last_chain_.broker_id);
    // From the moment the quotes are from: in the evening the chain still holds the closing
    // prices, and "today's curve" has to pass through them.
    if (last_chain_.timestamp_ms > 0)
        opts.now = QDateTime::fromMSecsSinceEpoch(last_chain_.timestamp_ms, QTimeZone::UTC);
    return opts;
}

void BuilderSubTab::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    is_visible_ = true;
    if (legs_view_->leg_model()->legs().isEmpty() && !last_chain_.rows.isEmpty()) {
        seed_default_strategy(); // first look at a chain: open on the ATM straddle
        analytics_dirty_ = true;
    }
    if (analytics_dirty_) {
        analytics_dirty_ = false;
        refresh_analytics();
    }
    if (chain_subscribed_)
        return;
    auto& hub = fincept::datahub::DataHub::instance();
    QPointer<BuilderSubTab> self = this;
    hub.subscribe_pattern(this, QStringLiteral("option:chain:*"), [self](const QString& topic, const QVariant& v) {
        if (!self)
            return;
        self->on_chain_published(topic, v);
    });
    chain_subscribed_ = true;
}

void BuilderSubTab::hideEvent(QHideEvent* e) {
    QWidget::hideEvent(e);
    is_visible_ = false;
}

void BuilderSubTab::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange)
        retranslateUi();
    QWidget::changeEvent(event);
}

void BuilderSubTab::retranslateUi() {
    if (save_btn_)
        save_btn_->setText(tr("SAVE"));
    if (load_btn_)
        load_btn_->setText(tr("LOAD") + " \xe2\x96\xbe");
    if (target_label_)
        target_label_->setText(tr("TARGET +"));
    if (days_to_target_spin_)
        days_to_target_spin_->setToolTip(tr("Days from today for the dashed target-day P/L curve. 0 = T+0."));
    if (pcr_key_)
        pcr_key_->setText(tr("PCR"));
    if (ce_key_)
        ce_key_->setText(tr("CE OI"));
    if (pe_key_)
        pe_key_->setText(tr("PE OI"));
    // Re-applies the TRADE button text + its enabled/tooltip state.
    if (trade_btn_)
        trade_btn_->setText(tr("TRADE ALL"));
    update_trade_button_state();
}

void BuilderSubTab::on_chain_published(const QString& topic, const QVariant& v) {
    Q_UNUSED(topic);
    if (!v.canConvert<OptionChain>())
        return;
    const OptionChain incoming = v.value<OptionChain>();
    if (!OptionChainService::instance().is_focus_chain(incoming))
        return; // another series (see the chain_published filter above)
    apply_chain(incoming);
}

void BuilderSubTab::on_template_chosen(const QString& template_id, const StrategyInstantiationOptions& options) {
    if (last_chain_.rows.isEmpty()) {
        QMessageBox::information(this, tr("No chain yet"),
                                 tr("Open the Chain tab first so a chain snapshot is loaded."));
        return;
    }
    const auto* tpl = fincept::services::options::find(template_id);
    if (!tpl) {
        LOG_WARN("FnoBuilder", QString("Unknown template id: %1").arg(template_id));
        return;
    }
    auto r = fincept::services::options::instantiate(*tpl, last_chain_, options);
    if (r.is_err()) {
        QMessageBox::warning(this, tr("Could not build strategy"),
                             i18n::message_text(QString::fromStdString(r.error())));
        return;
    }
    auto legs = r.value().legs;
    backfill_lot_sizes(legs, last_chain_);
    legs_view_->leg_model()->set_legs(legs);
    default_legs_ = false;
    loaded_strategy_id_ = 0;
    loaded_strategy_name_.clear();
    refresh_analytics();
}

void BuilderSubTab::on_legs_changed() {
    if (!applying_default_)
        default_legs_ = false; // the user's strategy now
    ribbon_->clear_margin();   // it was for the legs before
    refresh_analytics();
}

Strategy BuilderSubTab::current_strategy() const {
    Strategy s;
    s.legs = legs_view_->leg_model()->legs();
    s.underlying = last_chain_.underlying;
    s.expiry = last_chain_.expiry;
    s.created = QDateTime::currentDateTime();
    s.modified = s.created;
    s.name = loaded_strategy_name_.isEmpty() ? tr("Custom") : loaded_strategy_name_;
    return s;
}

void BuilderSubTab::refresh_analytics() {
    // Deferred while hidden — showEvent replays it. Keeps a background tab from
    // running the full payoff + POP integral on every chain publish.
    if (!is_visible_) {
        analytics_dirty_ = true;
        update_trade_button_state();
        return;
    }
    const auto& legs = legs_view_->leg_model()->legs();
    if (legs.isEmpty() || last_chain_.rows.isEmpty()) {
        ribbon_->clear();
        chart_->clear_payoff();
        update_trade_button_state();
        return;
    }
    namespace an = fincept::services::options::analytics;
    const Strategy s = current_strategy();
    const PayoffComputeOptions opts = payoff_options();
    const StrategyAnalytics a = an::compute_all(s, last_chain_, opts);
    const auto curve = an::compute_payoff(an::with_chain_ivs(s, last_chain_), opts);

    chart_->set_payoff(curve, last_chain_.spot, a.breakevens);
    ribbon_->update_from(s, a);
    update_trade_button_state();
}

void BuilderSubTab::update_trade_button_state() {
    const auto& legs = legs_view_->leg_model()->legs();
    int active = 0;
    for (const auto& l : legs)
        if (l.is_active && l.lots != 0)
            ++active;
    const bool analysis_only = fno_is_us_source(last_chain_.broker_id);
    const bool ok = active > 0 && !last_chain_.rows.isEmpty() && !analysis_only && !orders_->busy();
    trade_btn_->setEnabled(ok);
    trade_btn_->setToolTip(analysis_only ? tr("US option chains are for analysis here — paper or live orders need a "
                                              "broker's chain (Equity Trading > Accounts).")
                           : orders_->busy() ? tr("A strategy is on its way. Its result comes first.")
                           : ok ? tr("Trade all active legs in one go. The account, on paper or live, is chosen "
                                     "in the next step.")
                                : tr("Build a strategy first — Trade All needs at least one active leg."));
    if (const QString text = basket_text(); text != told_basket_) {
        told_basket_ = text;
        emit basket_changed(text);
    }
}

QString BuilderSubTab::order_legs(const QVector<StrategyLeg>& legs, QVector<StrategyOrderLeg>& orders) const {
    namespace opt = fincept::services::options;
    orders.clear();
    QStringList invalid;
    int number = 0;
    for (const auto& leg : legs) {
        if (!leg.is_active || leg.lots == 0)
            continue;
        ++number;
        const QString label =
            leg.symbol.isEmpty() ? tr("row %1 (%2)").arg(number).arg(opt::format_strike(leg.strike)) : leg.symbol;
        const auto* row = opt::chain_math::leg_row(last_chain_, leg);
        StrategyOrderLeg o;
        o.contract = opt::order_contract(last_chain_.broker_id, leg.symbol, last_chain_.exchange);
        o.buy = leg.lots > 0;
        o.lots = std::abs(leg.lots);
        o.lot_size = o.contract.lot_size > 0 ? o.contract.lot_size : leg.lot_size;
        if (leg.symbol.isEmpty()) {
            invalid.append(tr("%1 — no contract symbol").arg(label));
            continue;
        }
        if (o.lot_size <= 0) {
            // Never a lot size of 1 instead: one unit would go out for one lot.
            invalid.append(tr("%1 — lot size not resolved").arg(label));
            continue;
        }
        if (!row) {
            invalid.append(
                tr("%1 — not in the chain on screen (%2 %3)").arg(label, last_chain_.underlying, last_chain_.expiry));
            continue;
        }
        const auto& quote = leg.type == fincept::trading::InstrumentType::CE ? row->ce_quote : row->pe_quote;
        if (!(quote.ltp > 0)) {
            invalid.append(tr("%1 — no live premium").arg(label));
            continue;
        }
        o.last = quote.ltp;
        o.bid = quote.bid;
        o.ask = quote.ask;
        o.token = leg.instrument_token;
        o.most = fincept::trading::UnifiedTrading::largest_order(o.contract.symbol, o.contract.exchange);
        orders.append(o);
    }
    return invalid.join(QLatin1Char('\n'));
}

void BuilderSubTab::trade_all() {
    if (orders_->busy() || last_chain_.rows.isEmpty() || fno_is_us_source(last_chain_.broker_id))
        return; // under way, nothing to trade, or a chain that is no order source
    Strategy s = current_strategy();
    StrategyTicket ticket;
    if (const QString invalid = order_legs(s.legs, ticket.legs); !invalid.isEmpty()) {
        QMessageBox::warning(
            this, tr("Cannot trade this strategy"),
            tr("These legs cannot be traded as they are:\n\n%1\n\n"
               "Orders are priced by the live chain, so each leg has to be a contract of the chain on the Chain tab. "
               "Legs added by clicking a premium there (or from a template) carry the contract and its lot size.")
                .arg(invalid));
        return;
    }
    if (ticket.legs.isEmpty()) {
        QMessageBox::information(this, tr("Nothing to trade"),
                                 tr("Switch on at least one leg with a non-zero lot count."));
        return;
    }

    // What the confirmation promises is at the premiums of now, too: a leg's entry price is the user's own,
    // typed in or from the day a saved strategy was built.
    const auto active = [](const StrategyLeg& leg) { return leg.is_active && leg.lots != 0; };
    int next = 0;
    for (auto& leg : s.legs) {
        if (!active(leg))
            continue;
        leg.entry_price = ticket.legs[next].last;
        leg.lot_size = ticket.legs[next].lot_size;
        ++next;
    }
    const StrategyAnalytics a = fincept::services::options::analytics::compute_all(s, last_chain_, payoff_options());
    ticket.name = QStringLiteral("%1 %2 %3").arg(s.name, s.underlying, s.expiry).trimmed();
    ticket.broker_id = last_chain_.broker_id;
    ticket.currency = fno_chain_ccy(last_chain_.broker_id);
    ticket.subtitle =
        tr("%1 at %2")
            .arg(s.underlying, last_chain_.spot > 0 ? fincept::ui::formatting::price_with_symbol(
                                                          last_chain_.spot, fno_price_fmt(ticket.currency))
                                                    : fincept::ui::formatting::placeholder());
    ticket.switched_off = int(std::count_if(
        s.legs.cbegin(), s.legs.cend(), [&active](const StrategyLeg& leg) { return leg.lots != 0 && !active(leg); }));
    ticket.max_profit = a.max_profit;
    ticket.max_loss = a.max_loss;
    if (last_chain_.timestamp_ms > 0)
        ticket.prices_at = QDateTime::fromMSecsSinceEpoch(last_chain_.timestamp_ms);
    ticket.reprice = [self = QPointer<BuilderSubTab>(this), legs = s.legs](QVector<StrategyOrderLeg>& orders) {
        if (!self)
            return tr("The F&O screen was closed.");
        const QString invalid = self->order_legs(legs, orders);
        return invalid.isEmpty() ? QString() : tr("The chain on screen has changed:\n\n%1").arg(invalid);
    };
    orders_->trade(ticket);
}

QString BuilderSubTab::basket_text() const {
    if (default_legs_ || last_chain_.rows.isEmpty())
        return {};
    int count = 0;
    double premium = 0;
    bool priced = true;
    for (const auto& leg : legs_view_->leg_model()->legs()) {
        if (!leg.is_active || leg.lots == 0)
            continue;
        ++count;
        const double last = fnobuilder_live_premium(last_chain_, leg);
        priced = priced && last > 0 && leg.lot_size > 0;
        premium += last * leg.lots * leg.lot_size;
    }
    if (count == 0)
        return {};
    const QString legs = tr("%n leg(s)", "", count);
    const QString amount = fno_money(std::abs(premium), fno_chain_ccy(last_chain_.broker_id));
    if (!priced)
        return tr("%1, not all of them in this chain").arg(legs);
    return premium >= 0 ? tr("%1, %2 to pay").arg(legs, amount) : tr("%1, %2 to receive").arg(legs, amount);
}

void BuilderSubTab::clear_legs() {
    legs_view_->leg_model()->set_legs({});
    loaded_strategy_id_ = 0;
    loaded_strategy_name_.clear();
}

void BuilderSubTab::on_save_clicked() {
    const auto& legs = legs_view_->leg_model()->legs();
    if (legs.isEmpty()) {
        QMessageBox::information(this, tr("Nothing to save"), tr("Build a strategy first."));
        return;
    }

    auto& repo = fincept::StrategiesRepository::instance();
    if (loaded_strategy_id_ != 0) {
        const QString loaded_name = loaded_strategy_name_.isEmpty() ? tr("Custom") : loaded_strategy_name_;
        // A loaded strategy can be updated in place or saved as a new copy.
        QMessageBox box(QMessageBox::Question, tr("Save strategy"),
                        tr("Update '%1' with the current legs, or save them as a new strategy?").arg(loaded_name),
                        QMessageBox::Cancel, this);
        QPushButton* update_btn = box.addButton(tr("Update '%1'").arg(loaded_name), QMessageBox::AcceptRole);
        update_btn->setProperty("fincept_agent_risk", "destructive"); // overwrites the saved strategy
        QPushButton* save_as_btn = box.addButton(tr("Save as…"), QMessageBox::ActionRole);
        box.setDefaultButton(update_btn);
        box.exec();
        if (box.clickedButton() == update_btn) {
            Strategy s = current_strategy();
            s.name = loaded_name;
            auto r = repo.update(loaded_strategy_id_, s);
            if (r.is_err()) {
                QMessageBox::warning(this, tr("Save failed"), QString::fromStdString(r.error()));
                return;
            }
            LOG_INFO("FnoBuilder", QString("Updated strategy '%1' (id=%2)").arg(s.name).arg(loaded_strategy_id_));
            fincept::ui::ToastService::instance().post(fincept::ui::ToastService::Severity::Success,
                                                       tr("Saved '%1'").arg(s.name), QStringLiteral("fno"));
            return;
        }
        if (box.clickedButton() != save_as_btn)
            return; // cancelled
        // Save as… → falls through to the new-strategy path below.
    }

    bool ok = false;
    const QString name =
        QInputDialog::getText(this, tr("Save strategy"), tr("Name"), QLineEdit::Normal, tr("My strategy"), &ok);
    if (!ok || name.trimmed().isEmpty())
        return;
    Strategy s = current_strategy();
    s.name = name.trimmed();
    auto r = repo.save(s);
    if (r.is_err()) {
        QMessageBox::warning(this, tr("Save failed"), QString::fromStdString(r.error()));
        return;
    }
    loaded_strategy_id_ = r.value();
    loaded_strategy_name_ = s.name;
    LOG_INFO("FnoBuilder", QString("Saved new strategy '%1' (id=%2)").arg(s.name).arg(r.value()));
    fincept::ui::ToastService::instance().post(fincept::ui::ToastService::Severity::Success,
                                               tr("Saved '%1'").arg(s.name), QStringLiteral("fno"));
}

void BuilderSubTab::on_load_clicked() {
    auto* menu = new QMenu(this);
    auto rows_r = fincept::StrategiesRepository::instance().list_all();
    if (rows_r.is_err() || rows_r.value().isEmpty()) {
        auto* a = menu->addAction(tr("(no saved strategies)"));
        a->setEnabled(false);
    } else {
        for (const auto& row : rows_r.value()) {
            QString label = row.strategy.name;
            if (!row.strategy.underlying.isEmpty())
                label += "  —  " + row.strategy.underlying;
            if (row.strategy.modified.isValid()) {
                const QString iso = row.strategy.modified.toString("yyyy-MM-dd HH:mm");
                label += "    [" + iso + "]";
            }
            auto* act = menu->addAction(label);
            const qint64 id = row.id;
            const QString name_for_msg = row.strategy.name;
            connect(act, &QAction::triggered, this, [this, id, name_for_msg]() {
                auto r = fincept::StrategiesRepository::instance().get(id);
                if (r.is_err()) {
                    QMessageBox::warning(this, tr("Load failed"), QString::fromStdString(r.error()));
                    return;
                }
                // A strategy saved in an earlier session can carry lot_size 0 if
                // the provider omitted it then. Re-resolve against today's
                // instrument master before it reaches the leg table.
                auto loaded_legs = r.value().strategy.legs;
                backfill_lot_sizes(loaded_legs, last_chain_);
                legs_view_->leg_model()->set_legs(loaded_legs);
                default_legs_ = false;
                loaded_strategy_id_ = id;
                loaded_strategy_name_ = name_for_msg;
                refresh_analytics();
                LOG_DEBUG("FnoBuilder", QString("Loaded strategy '%1' (id=%2)").arg(name_for_msg).arg(id));

                // Live premiums, Greeks and the spot come from the chain the Chain tab is
                // showing. For a strategy of another underlying or expiry they stay empty:
                // say why, and where to find them.
                const QString saved_under = r.value().strategy.underlying;
                QString saved_exp;
                for (const auto& l : loaded_legs)
                    if (!l.expiry.isEmpty()) {
                        saved_exp = l.expiry;
                        break;
                    }
                const bool under_differs =
                    !saved_under.isEmpty() && !last_chain_.underlying.isEmpty() && saved_under != last_chain_.underlying;
                const bool exp_differs = !saved_exp.isEmpty() && !last_chain_.expiry.isEmpty() &&
                                         !fincept::services::options::same_expiry(saved_exp, last_chain_.expiry);
                if (under_differs || exp_differs) {
                    QMessageBox::warning(
                        this, tr("Strategy is for a different chain"),
                        tr("'%1' was saved for %2 %3, but the Chain tab is showing %4 %5.\n\n"
                           "The payoff at expiry is right, but live premiums, Greeks, P&L and the probability of "
                           "profit stay empty until the matching underlying and expiry are open on the Chain tab.")
                            .arg(name_for_msg, saved_under.isEmpty() ? tr("?") : saved_under,
                                 saved_exp.isEmpty() ? tr("?") : saved_exp, last_chain_.underlying,
                                 last_chain_.expiry));
                }
            });
        }
        menu->addSeparator();
        for (const auto& row : rows_r.value()) {
            auto* del = menu->addAction(tr("Delete: %1").arg(row.strategy.name));
            del->setProperty("fincept_agent_risk", "delete");
            const qint64 id = row.id;
            const QString name = row.strategy.name;
            connect(del, &QAction::triggered, this, [this, id, name]() {
                const auto choice = QMessageBox::question(this, tr("Delete saved strategy"),
                                                          tr("Delete '%1'? This can't be undone.").arg(name),
                                                          QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
                if (choice != QMessageBox::Yes)
                    return;
                auto rr = fincept::StrategiesRepository::instance().remove(id);
                if (rr.is_err()) {
                    QMessageBox::warning(this, tr("Delete failed"), QString::fromStdString(rr.error()));
                    return;
                }
                // Deleting the strategy currently loaded: the next SAVE must create a
                // new row, not UPDATE the missing one (which "succeeded" with 0 rows).
                if (id == loaded_strategy_id_) {
                    loaded_strategy_id_ = 0;
                    loaded_strategy_name_.clear();
                }
            });
        }
    }
    menu->exec(load_btn_->mapToGlobal(QPoint(0, load_btn_->height())));
    menu->deleteLater();
}

} // namespace fincept::screens::fno
