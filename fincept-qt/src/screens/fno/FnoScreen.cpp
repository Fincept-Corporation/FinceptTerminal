#include "screens/fno/FnoScreen.h"

#include "core/i18n/MessageTexts.h"
#include "core/logging/Logger.h"
#include "core/market/MarketProfile.h"
#include "core/session/ScreenStateManager.h"
#include "screens/common/CommandRows.h"
#include "screens/common/PaperBlotterPanel.h"
#include "screens/fno/BuilderSubTab.h"
#include "screens/fno/ChainSubTab.h"
#include "screens/fno/FiiDiiSubTab.h"
#include "screens/fno/FnoFormat.h"
#include "screens/fno/LegEditorTable.h"
#include "screens/fno/MultiStraddleSubTab.h"
#include "screens/fno/OISubTab.h"
#include "screens/fno/OptionChainModel.h"
#include "screens/fno/OptionChainTable.h"
#include "screens/fno/ScreenerSubTab.h"
#include "screens/fno/VolatilitySubTab.h"
#include "services/options/OptionChainService.h"
#include "trading/instruments/InstrumentService.h"
#include "ui/notifications/NotificationService.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/Requirements.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QHBoxLayout>
#include <QHash>
#include <QHideEvent>
#include <QLabel>
#include <QLocale>
#include <QShowEvent>
#include <QString>
#include <QVBoxLayout>

#include <cmath>
#include <iterator>

namespace fincept::screens::fno {

using namespace fincept::ui;

namespace {

template <typename Sub>
void replace_placeholder(QStackedWidget* stack, QHash<int, QWidget*>& tabs, int slot, Sub*& target, QWidget* parent) {
    if (target)
        return;
    target = new Sub(parent);
    QWidget* old = stack->widget(slot);
    stack->removeWidget(old);
    stack->insertWidget(slot, target);
    tabs.insert(slot, target);
    if (old)
        old->deleteLater();
}

// Map a symbol as other screens spell it onto an F&O underlying name. Watchlist /
// Markets / Equity Research publish yfinance-style or exchange-prefixed spellings
// ("RELIANCE.NS", "NSE:RELIANCE-EQ", "^NSEI", "NIFTY 50"), none of which match the
// instrument master's bare underlying ("RELIANCE", "NIFTY"), so a linked symbol change
// silently did nothing. Unrecognised input passes through unchanged (and is still
// validated against the broker's picker by ChainSubTab::request_underlying).
QString fno_underlying_for_link(QString s) {
    s = s.trimmed().toUpper();
    if (const int c = s.indexOf(QLatin1Char(':')); c >= 0)
        s = s.mid(c + 1);
    for (const QString& suf : {QStringLiteral(".NS"), QStringLiteral(".BO"), QStringLiteral("-EQ"),
                               QStringLiteral("-INDEX")}) {
        if (s.endsWith(suf))
            s.chop(int(suf.size()));
    }
    static const QHash<QString, QString> kAlias = {
        {QStringLiteral("^NSEI"), QStringLiteral("NIFTY")},
        {QStringLiteral("NIFTY 50"), QStringLiteral("NIFTY")},
        {QStringLiteral("NIFTY50"), QStringLiteral("NIFTY")},
        {QStringLiteral("^NSEBANK"), QStringLiteral("BANKNIFTY")},
        {QStringLiteral("NIFTY BANK"), QStringLiteral("BANKNIFTY")},
        {QStringLiteral("NIFTYBANK"), QStringLiteral("BANKNIFTY")},
        {QStringLiteral("BANK NIFTY"), QStringLiteral("BANKNIFTY")},
        {QStringLiteral("NIFTY FIN SERVICE"), QStringLiteral("FINNIFTY")},
        {QStringLiteral("NIFTY MID SELECT"), QStringLiteral("MIDCPNIFTY")},
    };
    return kAlias.value(s, s);
}

} // namespace

QString FnoScreen::tab_label_for(int index) {
    switch (index) {
        case TabChain:
            return tr("Chain");
        case TabBuilder:
            return tr("Builder");
        case TabOI:
            return tr("OI");
        case TabVolatility:
            return tr("Volatility");
        case TabMultiStraddle:
            return tr("Multi-Straddle");
        case TabFiiDii: // flows on the National Stock Exchange of India: said where it is not obvious
            return fincept::core::market::MarketProfileStore::instance().current_id() == QLatin1String("IN")
                       ? tr("FII / DII")
                       : tr("FII / DII (India)");
        case TabScreener:
            return tr("Screener");
        case TabPositions:
            return tr("Positions");
        default:
            return {};
    }
}

QString FnoScreen::tab_detail_for(int index) {
    // Sub-title shown on a slot's placeholder. Every sub-tab is implemented, so
    // the placeholder is replaced before it can be shown — these strings only
    // surface if construction of a sub-tab ever fails. They describe what the
    // tab does; the old "(Phase N)" roadmap markers were stale build notes.
    switch (index) {
        case TabChain:
            return tr("Live option chain");
        case TabBuilder:
            return tr("Strategy builder + payoff");
        case TabOI:
            return tr("Open Interest analytics");
        case TabVolatility:
            return tr("Expected move, skew, IV rank and gamma exposure");
        case TabMultiStraddle:
            return tr("Multi straddle / strangle charts");
        case TabFiiDii:
            return tr("Institutional flows");
        case TabScreener:
            return tr("Chain screener");
        case TabPositions:
            return tr("Paper positions, orders & square-off");
        default:
            return {};
    }
}

FnoScreen::FnoScreen(QWidget* parent) : QWidget(parent) {
    setObjectName("fnoScreen");
    setStyleSheet(
        QString("#fnoScreen { background:%1; }"
                "#fnoTabBar { background:%1; border-bottom:1px solid %2; }"
                "#fnoTabBtn { background:transparent; color:%3; border:none; padding:8px 18px; "
                "             font-size:" +
                fincept::ui::fonts::px(-4) +
                "px; font-weight:700; letter-spacing:0.5px; }"
                "#fnoTabBtn:hover { background:%4; color:%5; }"
                "#fnoTabBtn[active=\"true\"] { color:%6; border-bottom:2px solid %6; }"
                "#fnoComingSoon { color:%3; font-size:" +
                fincept::ui::fonts::px(0) +
                "px; background:transparent; }"
                "#fnoComingSoonHint { color:%7; font-size:" +
                fincept::ui::fonts::px(-3) +
                "px; background:transparent; }"
                "#fnoSourceStrip { background:%1; border-bottom:1px solid %2; }"
                "#fnoSourceStripText { color:%8; font-size:" +
                fincept::ui::fonts::px(-4) +
                "px; font-weight:700; background:transparent; }"
                "#fnoSourceStripBtn { background:transparent; color:%6; border:1px solid %2; padding:3px 10px; "
                "                     font-size:" +
                fincept::ui::fonts::px(-5) +
                "px; font-weight:700; letter-spacing:0.4px; }"
                "#fnoSourceStripBtn:hover { border-color:%6; }"
                "#fnoVolTab { background:%1; }"
                "#fnoVolNote { color:%3; font-size:" +
                fincept::ui::fonts::px(-4) + "px; background:transparent; }")
            .arg(colors::BG_BASE(), colors::BORDER_DIM(), colors::TEXT_SECONDARY(), colors::BG_HOVER(),
                 colors::TEXT_PRIMARY(), colors::AMBER(), colors::TEXT_DIM(), colors::WARNING()));

    setup_ui();
    LOG_DEBUG("FnoScreen", "Constructed");
}

void FnoScreen::setup_ui() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    root->addWidget(build_tab_bar());

    // Strip naming the free DELAYED source while its data is on screen (every tab
    // that reads the chain) — the numbers below are never mistaken for a live feed.
    source_strip_ = new QWidget(this);
    source_strip_->setObjectName("fnoSourceStrip");
    auto* strip_lay = new QHBoxLayout(source_strip_);
    strip_lay->setContentsMargins(12, 4, 12, 4);
    strip_lay->setSpacing(8);
    source_strip_label_ = new QLabel(source_strip_);
    source_strip_label_->setObjectName("fnoSourceStripText");
    source_strip_label_->setWordWrap(true);
    strip_lay->addWidget(source_strip_label_, 1);
    auto* strip_btn = new QPushButton(tr("OPEN ACCOUNTS"), source_strip_);
    strip_btn->setObjectName("fnoSourceStripBtn");
    strip_btn->setCursor(Qt::PointingHandCursor);
    strip_btn->setToolTip(tr("Connect a broker for its live NSE / BSE chain and orders"));
    connect(strip_btn, &QPushButton::clicked, this, [this]() {
        fincept::ui::open_setup_link(
            fincept::ui::SetupLink{QStringLiteral("equity_trading"), QStringLiteral("accounts"), QString()}, this);
    });
    strip_lay->addWidget(strip_btn, 0, Qt::AlignVCenter);
    source_strip_->setVisible(false);
    root->addWidget(source_strip_);

    stack_ = new QStackedWidget(this);
    // Pre-create all 6 slots with placeholders so QStackedWidget indices map
    // 1:1 to SubTab values. The Chain slot is replaced with the real widget
    // immediately so the user sees data on first reveal.
    for (int i = 0; i < TabCount; ++i) {
        auto* placeholder = build_placeholder(tab_label_for(i), tab_detail_for(i));
        stack_->addWidget(placeholder);
        tabs_.insert(i, placeholder);
    }
    root->addWidget(stack_, 1);

    ensure_tab_built(TabChain);
    stack_->setCurrentIndex(TabChain);
    refresh_tab_button_styles();
    if (chain_tab_) {
        connect(chain_tab_, &ChainSubTab::chain_status_changed, this, &FnoScreen::on_chain_status);
        connect(chain_tab_, &ChainSubTab::free_chain_changed, this, &FnoScreen::on_free_chain);
        // The strategy put together on the chain is the Builder's: its line is shown once it has legs.
        connect(chain_tab_, &ChainSubTab::basket_open_requested, this, [this]() { on_tab_clicked(TabBuilder); });
        connect(chain_tab_, &ChainSubTab::basket_trade_requested, this, [this]() {
            if (builder_tab_)
                builder_tab_->trade_all();
        });
        connect(chain_tab_, &ChainSubTab::basket_clear_requested, this, [this]() {
            if (builder_tab_)
                builder_tab_->clear_legs();
        });
        chain_status_ = chain_tab_->chain_status();
        chain_reason_ = chain_tab_->chain_status_reason();
    }

    // Connected here (not when the lazy Builder tab is first built): a Chain click
    // before the Builder was ever opened used to drop the leg silently.
    if (chain_tab_ && chain_tab_->table())
        connect(chain_tab_->table(), &OptionChainTable::leg_clicked, this, &FnoScreen::on_chain_leg_clicked);
}

void FnoScreen::on_chain_leg_clicked(qint64 token, double strike, bool is_call, int lots) {
    Q_UNUSED(token);
    // Resolve the leg from the chain the user is CLICKING in, not the service-wide
    // last_chain(): that is whichever series published last (any underlying/expiry),
    // so a click could pull another series' token/expiry/premium for the same strike —
    // and it carries no Greeks/IV, which are only applied to the republished hub snapshot.
    if (!chain_tab_ || !chain_tab_->table())
        return;
    ensure_tab_built(TabBuilder);
    if (!builder_tab_)
        return;
    const auto& chain = chain_tab_->table()->chain_model()->chain();
    fincept::services::options::StrategyLeg leg;
    leg.strike = strike;
    leg.type = is_call ? fincept::trading::InstrumentType::CE : fincept::trading::InstrumentType::PE;
    leg.lots = lots;
    leg.expiry = chain.expiry;
    for (const auto& row : chain.rows) {
        if (std::abs(row.strike - strike) < 1e-6) {
            const auto& q = is_call ? row.ce_quote : row.pe_quote;
            leg.entry_price = q.ltp;
            leg.iv_at_entry = is_call ? row.ce_iv : row.pe_iv;
            // ORDER SAFETY: never invent a lot size. This used to fall back to 1 when
            // the provider omitted it (Fyers' options-chain-v3 always does), which made
            // "1 lot" dispatch as ONE UNIT and understated every payoff/Greek by the lot
            // multiplier. Resolve it from the instrument master instead, and leave it at
            // 0 — which the Builder's pre-flight check refuses to trade — when it
            // genuinely can't be determined.
            leg.lot_size = row.lot_size;
            leg.instrument_token = is_call ? row.ce_token : row.pe_token;
            leg.symbol = is_call ? row.ce_symbol : row.pe_symbol;
            break;
        }
    }
    if (leg.lot_size <= 0 && !leg.symbol.isEmpty()) {
        auto& insts = fincept::trading::InstrumentService::instance();
        if (auto inst = insts.resolve(leg.symbol, chain.broker_id))
            leg.lot_size = inst->lot_size;
        if (leg.lot_size <= 0) {
            // All options on one underlying/expiry share a lot size — borrow it from
            // any sibling contract.
            const auto siblings =
                insts.find_options_for_underlying(chain.broker_id, chain.underlying, chain.expiry, chain.exchange);
            for (const auto& in : siblings) {
                if (in.lot_size > 0) {
                    leg.lot_size = in.lot_size;
                    break;
                }
            }
        }
    }
    if (leg.lot_size <= 0)
        LOG_WARN("FnoScreen", QString("Leg %1 has no resolvable lot size — it will be blocked "
                                      "from the Builder's Trade All.")
                                  .arg(leg.symbol));
    builder_tab_->append_chain_leg(leg);
    auto* model = builder_tab_->legs_view()->leg_model();
    // Visible from the Chain tab too — the Builder may be a page the user never opened.
    fincept::ui::ToastService::instance().post(
        fincept::ui::ToastService::Severity::Info,
        tr("Added %1 to Builder (%2 legs)")
            .arg(leg.symbol.isEmpty()
                     ? fincept::services::options::format_strike(strike) + (is_call ? " CE" : " PE")
                     : leg.symbol)
            .arg(model->rowCount()),
        QStringLiteral("fno"));
}

QWidget* FnoScreen::build_tab_bar() {
    auto* bar = new QWidget(this);
    bar->setObjectName("fnoTabBar");
    auto* lay = new QHBoxLayout(bar);
    lay->setContentsMargins(8, 0, 8, 0);
    lay->setSpacing(2);

    tab_btns_.reserve(TabCount);
    for (int i = 0; i < TabCount; ++i) {
        auto* btn = new QPushButton(tab_label_for(i).toUpper(), bar);
        btn->setObjectName("fnoTabBtn");
        btn->setCursor(Qt::PointingHandCursor);
        btn->setProperty("active", i == int(active_tab_));
        connect(btn, &QPushButton::clicked, this, [this, i]() { on_tab_clicked(i); });
        lay->addWidget(btn);
        tab_btns_.append(btn);
    }
    lay->addStretch(1);
    return bar;
}

QWidget* FnoScreen::build_placeholder(const QString& tab_name, const QString& detail) {
    auto* wrap = new QWidget;
    auto* lay = new QVBoxLayout(wrap);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(6);
    lay->addStretch(1);
    auto* title = new QLabel(tr("%1 — coming in a later phase").arg(tab_name), wrap);
    title->setObjectName("fnoComingSoon");
    title->setAlignment(Qt::AlignCenter);
    auto* hint = new QLabel(detail, wrap);
    hint->setObjectName("fnoComingSoonHint");
    hint->setAlignment(Qt::AlignCenter);
    lay->addWidget(title);
    lay->addWidget(hint);
    lay->addStretch(2);
    return wrap;
}

void FnoScreen::ensure_tab_built(SubTab which) {
    if (which == TabChain && !chain_tab_) {
        ChainSubTab* p = nullptr;
        replace_placeholder<ChainSubTab>(stack_, tabs_, TabChain, p, this);
        chain_tab_ = p;
    }
    if (which == TabBuilder && !builder_tab_) {
        BuilderSubTab* p = nullptr;
        replace_placeholder<BuilderSubTab>(stack_, tabs_, TabBuilder, p, this);
        builder_tab_ = p;
        attach_chain_reader(p);
        connect(p, &BuilderSubTab::basket_changed, chain_tab_, &ChainSubTab::set_basket);
        chain_tab_->set_basket(p->basket_text());
        // Chain → Builder leg clicks are wired once in setup_ui (on_chain_leg_clicked).
    }
    if (which == TabOI && !oi_tab_) {
        OISubTab* p = nullptr;
        replace_placeholder<OISubTab>(stack_, tabs_, TabOI, p, this);
        oi_tab_ = p;
        attach_chain_reader(p);
    }
    if (which == TabVolatility && !volatility_tab_) {
        VolatilitySubTab* p = nullptr;
        replace_placeholder<VolatilitySubTab>(stack_, tabs_, TabVolatility, p, this);
        volatility_tab_ = p;
        attach_chain_reader(p);
    }
    if (which == TabFiiDii && !fii_dii_tab_) {
        FiiDiiSubTab* p = nullptr;
        replace_placeholder<FiiDiiSubTab>(stack_, tabs_, TabFiiDii, p, this);
        fii_dii_tab_ = p;
    }
    if (which == TabMultiStraddle && !multi_straddle_tab_) {
        MultiStraddleSubTab* p = nullptr;
        replace_placeholder<MultiStraddleSubTab>(stack_, tabs_, TabMultiStraddle, p, this);
        multi_straddle_tab_ = p;
        attach_chain_reader(p);
    }
    if (which == TabScreener && !screener_tab_) {
        ScreenerSubTab* p = nullptr;
        replace_placeholder<ScreenerSubTab>(stack_, tabs_, TabScreener, p, this);
        screener_tab_ = p;
        attach_chain_reader(p);
    }
    if (which == TabPositions && !positions_tab_) {
        // Shared paper blotter: open positions / working orders / trades for every
        // active paper account, with square-off. Self-populating and live via
        // PaperMarkService — no per-screen marking wiring needed here.
        common::PaperBlotterPanel* p = nullptr;
        replace_placeholder<common::PaperBlotterPanel>(stack_, tabs_, TabPositions, p, this);
        positions_tab_ = p;
    }
}

template <typename Sub>
void FnoScreen::attach_chain_reader(Sub* tab) {
    if (!tab)
        return;
    connect(tab, &Sub::open_chain_requested, this, [this]() { on_tab_clicked(TabChain); });
    tab->set_chain_status(chain_status_, chain_reason_);
    if (!free_chain_.rows.isEmpty())
        tab->set_external_chain(free_chain_);
}

void FnoScreen::on_chain_status(FnoChainStatus status, const QString& reason) {
    chain_status_ = status;
    chain_reason_ = reason;
    if (builder_tab_)
        builder_tab_->set_chain_status(status, reason);
    if (oi_tab_)
        oi_tab_->set_chain_status(status, reason);
    if (volatility_tab_)
        volatility_tab_->set_chain_status(status, reason);
    if (multi_straddle_tab_)
        multi_straddle_tab_->set_chain_status(status, reason);
    if (screener_tab_)
        screener_tab_->set_chain_status(status, reason);
}

void FnoScreen::on_free_chain(const fincept::services::options::OptionChain& chain) {
    free_chain_ = chain;
    if (builder_tab_)
        builder_tab_->set_external_chain(chain);
    if (oi_tab_)
        oi_tab_->set_external_chain(chain);
    if (volatility_tab_)
        volatility_tab_->set_external_chain(chain);
    if (multi_straddle_tab_)
        multi_straddle_tab_->set_external_chain(chain);
    if (screener_tab_)
        screener_tab_->set_external_chain(chain);
    update_source_strip();
    // A free chain that loaded is the symbol the screen reopens on (ChainSubTab saves
    // it as "free_underlying"): store it now, not only when the screen hides.
    if (!chain.rows.isEmpty())
        fincept::ScreenStateManager::instance().notify_changed(this);
}

void FnoScreen::update_source_strip() {
    if (!source_strip_)
        return;
    const bool chain_tab = active_tab_ == TabChain || active_tab_ == TabBuilder || active_tab_ == TabOI ||
                           active_tab_ == TabVolatility || active_tab_ == TabMultiStraddle ||
                           active_tab_ == TabScreener;
    const bool show = chain_tab && !free_chain_.rows.isEmpty();
    if (show) {
        const QDateTime at = QDateTime::fromMSecsSinceEpoch(free_chain_.timestamp_ms);
        const QString when = at.date() == QDate::currentDate() ? at.toString(QStringLiteral("HH:mm"))
                                                                : QLocale().toString(at, QLocale::ShortFormat);
        const QString text =
            tr("DELAYED US OPTIONS · %1 %2 · %3, as of %4 — free source, no broker needed; analysis only, no orders.")
                .arg(free_chain_.underlying, free_chain_.expiry, i18n::message_text(free_chain_.source_label), when);
        if (source_strip_label_->text() != text)
            source_strip_label_->setText(text);
    }
    if (source_strip_->isVisible() != show)
        source_strip_->setVisible(show);
}

void FnoScreen::on_tab_clicked(int index) {
    if (index < 0 || index >= TabCount)
        return;
    active_tab_ = SubTab(index);
    ensure_tab_built(active_tab_);
    stack_->setCurrentIndex(index);
    refresh_tab_button_styles();
    update_source_strip();
}

void FnoScreen::refresh_tab_button_styles() {
    for (int i = 0; i < tab_btns_.size(); ++i) {
        QPushButton* btn = tab_btns_.at(i);
        btn->setProperty("active", i == int(active_tab_));
        // Re-evaluate stylesheet when a dynamic property changes.
        btn->style()->unpolish(btn);
        btn->style()->polish(btn);
    }
}

namespace {

// Link ids of the sub-tabs, in SubTab order.
const char* const kFnoLinkTabs[] = {"chain",          "builder", "oi",       "volatility",
                                    "multi_straddle", "fii_dii", "screener", "positions"};
static_assert(std::size(kFnoLinkTabs) == FnoScreen::TabCount);

int fno_tab_index(const QString& id) {
    for (int i = 0; i < int(std::size(kFnoLinkTabs)); ++i)
        if (id.compare(QLatin1String(kFnoLinkTabs[i]), Qt::CaseInsensitive) == 0)
            return i;
    return -1;
}

} // namespace

QVariantMap FnoScreen::save_state() const {
    QVariantMap m;
    m["tab"] = QString::fromLatin1(kFnoLinkTabs[active_tab_]);
    if (chain_tab_)
        m["chain"] = chain_tab_->save_state();
    if (builder_tab_)
        m["builder"] = builder_tab_->save_state();
    if (oi_tab_)
        m["oi"] = oi_tab_->save_state();
    if (fii_dii_tab_)
        m["fii_dii"] = fii_dii_tab_->save_state();
    if (multi_straddle_tab_)
        m["multi_straddle"] = multi_straddle_tab_->save_state();
    if (screener_tab_)
        m["screener"] = screener_tab_->save_state();
    return m;
}

void FnoScreen::restore_state(const QVariantMap& state) {
    if (const int idx = fno_tab_index(state.value("tab").toString()); idx >= 0) {
        active_tab_ = SubTab(idx);
        ensure_tab_built(active_tab_);
        if (stack_)
            stack_->setCurrentIndex(idx);
        refresh_tab_button_styles();
        update_source_strip();
    }
    if (state.contains("chain")) {
        ensure_tab_built(TabChain);
        if (chain_tab_)
            chain_tab_->restore_state(state.value("chain").toMap());
    }
    if (state.contains("builder")) {
        ensure_tab_built(TabBuilder);
        if (builder_tab_)
            builder_tab_->restore_state(state.value("builder").toMap());
    }
    if (state.contains("oi")) {
        ensure_tab_built(TabOI);
        if (oi_tab_)
            oi_tab_->restore_state(state.value("oi").toMap());
    }
    if (state.contains("fii_dii")) {
        ensure_tab_built(TabFiiDii);
        if (fii_dii_tab_)
            fii_dii_tab_->restore_state(state.value("fii_dii").toMap());
    }
    if (state.contains("multi_straddle")) {
        ensure_tab_built(TabMultiStraddle);
        if (multi_straddle_tab_)
            multi_straddle_tab_->restore_state(state.value("multi_straddle").toMap());
    }
    if (state.contains("screener")) {
        ensure_tab_built(TabScreener);
        if (screener_tab_)
            screener_tab_->restore_state(state.value("screener").toMap());
    }
}

void FnoScreen::on_group_symbol_changed(const fincept::SymbolRef& ref) {
    // Yellow-group ticker change → switch the chain's underlying when the
    // symbol matches an entry the active broker has loaded under NFO.
    // ChainSubTab::request_underlying validates against the picker's
    // current dropdown (mirroring InstrumentService::list_underlyings) so
    // non-F&O tickers no-op silently.
    if (ref.symbol.isEmpty())
        return;
    ensure_tab_built(TabChain);
    if (chain_tab_)
        chain_tab_->request_underlying(fno_underlying_for_link(ref.symbol));
}

fincept::SymbolRef FnoScreen::current_symbol() const {
    if (!chain_tab_)
        return {};
    const QString underlying = chain_tab_->active_underlying();
    if (underlying.isEmpty())
        return {};
    fincept::SymbolRef ref;
    ref.symbol = underlying;
    if (fno_is_us_source(chain_tab_->active_source())) {
        // An index root ("SPX") is the Yahoo index the other screens read ("^SPX").
        const bool index = fno_is_us_index_root(underlying);
        if (index)
            ref.symbol = fno_us_index_yahoo(underlying);
        ref.asset_class = index ? QStringLiteral("index") : QStringLiteral("equity");
        ref.exchange = QStringLiteral("US");
        return ref;
    }
    const QString own =
        fincept::services::options::OptionChainService::underlying_symbol(chain_tab_->active_source(),
                                                                          underlying); // "BSE_INDEX:SENSEX"
    ref.asset_class = own.contains(QLatin1String("_INDEX:")) ? QStringLiteral("index") : QStringLiteral("equity");
    ref.exchange = own.left(3); // NSE, BSE
    return ref;
}

void FnoScreen::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    // The chain subscription follows the SCREEN's visibility (not the Chain page's), so
    // the other sub-tabs keep receiving chain updates.
    if (chain_tab_)
        chain_tab_->on_screen_shown();
}

void FnoScreen::hideEvent(QHideEvent* e) {
    QWidget::hideEvent(e);
    // A hidden Chain page gets no hide event of its own when the screen goes away, so
    // release the subscription explicitly (P3 / D3).
    if (chain_tab_)
        chain_tab_->on_screen_hidden();
}

void FnoScreen::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange)
        retranslateUi();
    QWidget::changeEvent(event);
}

void FnoScreen::retranslateUi() {
    for (int i = 0; i < tab_btns_.size(); ++i)
        if (tab_btns_.at(i))
            tab_btns_.at(i)->setText(tab_label_for(i).toUpper());
}

bool FnoScreen::open_section(const QString& section, const QString& focus) {
    QString key = section.trimmed();
    if (!key.isEmpty()) {
        QString rest;
        if (command_rows::split_kind(key, "tab", &rest))
            key = rest;
        const int index = fno_tab_index(key);
        if (index < 0)
            return false;
        on_tab_clicked(index); // the tab button's click path
    }
    const QString underlying = focus.trimmed();
    if (!underlying.isEmpty())
        on_group_symbol_changed(fincept::SymbolRef::equity(underlying)); // the linked-symbol path
    return true;
}

// ── Search box rows (core/command/CommandRegistry.h; screens/common/CommandRows.h) ──
namespace {

QList<command::CommandItem> fno_command_rows() {
    namespace rows = command_rows;
    const QString screen = QStringLiteral("fno");
    const QString where = FnoScreen::tr("F&O");
    auto row = [&](const char* id, const QString& title, const QStringList& keywords) {
        QStringList words = keywords;
        words << QStringLiteral("fno") << QStringLiteral("f&o") << QStringLiteral("futures and options");
        return rows::section(screen, QString::fromLatin1(id), title, words, where);
    };
    return {
        row("chain", FnoScreen::tr("Option chain"),
            {QStringLiteral("chain"), QStringLiteral("options chain"), QStringLiteral("strikes"),
             QStringLiteral("calls puts"), QStringLiteral("nifty options"), QStringLiteral("banknifty options")}),
        row("builder", FnoScreen::tr("Options strategy builder"),
            {QStringLiteral("strategy builder"), QStringLiteral("payoff"), QStringLiteral("payoff chart"),
             QStringLiteral("iron condor"), QStringLiteral("straddle"), QStringLiteral("spread"),
             QStringLiteral("legs")}),
        row("oi", FnoScreen::tr("Open interest"),
            {QStringLiteral("oi"), QStringLiteral("open interest"), QStringLiteral("oi buildup"),
             QStringLiteral("max pain"), QStringLiteral("pcr"), QStringLiteral("put call ratio")}),
        row("volatility", FnoScreen::tr("Option volatility and gamma exposure"),
            {QStringLiteral("iv rank"), QStringLiteral("iv percentile"), QStringLiteral("expected move"),
             QStringLiteral("skew"), QStringLiteral("term structure"), QStringLiteral("gamma exposure"),
             QStringLiteral("gex"), QStringLiteral("gamma flip")}),
        row("multi_straddle", FnoScreen::tr("Multi-straddle charts"),
            {QStringLiteral("straddle"), QStringLiteral("strangle"), QStringLiteral("straddle chart"),
             QStringLiteral("premium chart")}),
        row("fii_dii", FnoScreen::tr("FII / DII flows"),
            {QStringLiteral("fii"), QStringLiteral("dii"), QStringLiteral("institutional flows"),
             QStringLiteral("foreign investors"), QStringLiteral("fpi")}),
        row("screener", FnoScreen::tr("Option chain screener"),
            {QStringLiteral("options screener"), QStringLiteral("scan options"), QStringLiteral("unusual oi"),
             QStringLiteral("iv rank")}),
        row("positions", FnoScreen::tr("F&O paper positions"),
            {QStringLiteral("positions"), QStringLiteral("paper trades"), QStringLiteral("orders"),
             QStringLiteral("square off"), QStringLiteral("blotter")}),
    };
}

void fno_install_commands() {
    command_rows::install(QStringLiteral("fno"), &fno_command_rows);
}

} // namespace

Q_COREAPP_STARTUP_FUNCTION(fno_install_commands)

} // namespace fincept::screens::fno
