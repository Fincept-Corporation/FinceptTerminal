#include "screens/alpha_arena/AlphaArenaScreen.h"

#include "screens/alpha_arena/ArenaEvidencePanel.h"
#include "screens/alpha_arena/ArenaTabs.h"
#include "screens/alpha_arena/EquityCurveWidget.h"
#include "screens/alpha_arena/LeaderboardCards.h"
#include "screens/alpha_arena/NewCompetitionWizard.h"
#include "services/alpha_arena/ArenaAccounting.h"
#include "services/alpha_arena/ArenaEngine.h"
#include "services/alpha_arena/ArenaMetrics.h"
#include "services/alpha_arena/ArenaModelRegistry.h"
#include "services/alpha_arena/ArenaStore.h"
#include "services/alpha_arena/PaperExchange.h"
#include "services/llm/ProviderCatalog.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/EmptyState.h"
#include "ui/widgets/ModelBadge.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QSpinBox>
#include <QSplitter>
#include <QStackedWidget>
#include <QStyle>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <numeric>

namespace fincept::screens::alpha_arena {
using fincept::arena::ArenaEngine;
using fincept::arena::ArenaStore;

namespace {
QString fmt_mid(double v) {
    const int dp = v >= 1000 ? 1 : v >= 10 ? 2 : 4;
    return QLocale(QLocale::English, QLocale::UnitedStates).toString(v, 'f', dp);
}

// Badge tone via a dynamic property matched by the header sheet; re-polish so
// the new selector applies (no per-state setStyleSheet).
void aa_set_tone(QWidget* w, const char* tone) {
    if (!w || w->property("tone").toString() == QLatin1String(tone))
        return;
    w->setProperty("tone", QString::fromLatin1(tone));
    w->style()->unpolish(w);
    w->style()->polish(w);
}

void set_sharpe(AgentCardData& c, const fincept::arena::ArenaPerformance& perf) {
    c.sharpe = perf.sharpe;
    c.sharpe_error = perf.sharpe_error;
    c.sharpe_valid = perf.sharpe_valid;
    c.sharpe_stands_out = perf.sharpe_stands_out();
    c.sharpe_returns = perf.returns_used;
}
} // namespace

AlphaArenaScreen::AlphaArenaScreen(QWidget* parent) : QWidget(parent) {
    setObjectName("aaScreen");
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    root->addWidget(build_header());
    root->addWidget(build_ticker_strip());

    disclaimer_ = new QLabel(tr("⚠ LIVE MODE — orders are sent to Hyperliquid with real funds. "
                                "Past performance ≠ future results. Not financial advice."));
    disclaimer_->setStyleSheet(QString("background:%1;color:%2;padding:4px 12px;font-weight:700;font-size:" +
                                       fincept::ui::fonts::px(-3) + "px;")
                                   .arg(ui::colors::DANGER(), ui::colors::TEXT_ON_ACCENT()));
    disclaimer_->hide();
    root->addWidget(disclaimer_);

    // Placed before it is filled (moving finished pages into a new parent
    // re-computes the stylesheet of every widget in them).
    body_ = new QStackedWidget(this);
    root->addWidget(body_, 1);
    body_->addWidget(build_empty_state());
    body_->addWidget(build_dashboard());

    countdown_ = new QTimer(this);
    countdown_->setInterval(1000);
    connect(countdown_, &QTimer::timeout, this, [this]() {
        const int s = ArenaEngine::instance().next_round_in_seconds();
        countdown_label_->setText(s >= 0 ? tr("next %1:%2").arg(s / 60).arg(s % 60, 2, 10, QChar('0'))
                                         : QStringLiteral("--"));
        round_label_->setText(tr("ROUND %1").arg(ArenaEngine::instance().round_seq()));
    });

    // The mids ticker is rich text with its colours written in.
    connect(&ui::ThemeManager::instance(), &ui::ThemeManager::theme_changed, this,
            [this](const ui::ThemeTokens&) { render_ticker(); });
}

QWidget* AlphaArenaScreen::build_header() {
    auto* hdr = new QWidget;
    hdr->setObjectName(QStringLiteral("aaHeader"));
    hdr->setMinimumHeight(38);
    // One sheet for the header and its children, scoped by object name (the old
    // selector-less sheet cascaded its border-bottom onto every label in it).
    // Running / paper are states (status green); live and KILL are the danger red.
    using namespace ui::colors;
    hdr->setStyleSheet(
        QString("QWidget#aaHeader{background:%1;border-bottom:1px solid %2;}"
                "QLabel#aaTitle{color:%3;font-weight:700;font-size:" + fincept::ui::fonts::px(-2) + "px;letter-spacing:1px;}"
                "QLabel#aaBadge{background:%4;color:%5;padding:1px 7px;font-weight:700;font-size:" + fincept::ui::fonts::px(-4) + "px;}"
                "QLabel#aaBadge[tone=\"running\"]{background:%6;color:%7;}"
                "QLabel#aaBadge[tone=\"paper\"]{color:%7;}"
                "QLabel#aaBadge[tone=\"live\"]{background:%8;color:%9;}"
                "QLabel#aaMono{color:%10;font-size:" + fincept::ui::fonts::px(-3) + "px;}"
                "QLabel#aaMonoDim{color:%5;font-size:" + fincept::ui::fonts::px(-3) + "px;}"
                "QPushButton#aaKill{background:%8;color:%9;font-weight:700;}"
                "QPushButton#aaKill:disabled{background:%11;color:%12;}"
                "QPushButton#aaNew{background:%3;color:%9;font-weight:700;}")
            .arg(BG_RAISED(), BORDER_DIM(), AMBER(), BG_HOVER(), TEXT_SECONDARY(), tint(SUCCESS, 0.18), SUCCESS(),
                 DANGER(), TEXT_ON_ACCENT())
            .arg(TEXT_PRIMARY(), tint(DANGER, 0.18), TEXT_TERTIARY()));
    auto* h = new QHBoxLayout(hdr);
    h->setContentsMargins(10, 0, 10, 0);
    h->setSpacing(8);
    auto* title = new QLabel(tr("ALPHA ARENA"));
    title->setObjectName(QStringLiteral("aaTitle"));
    h->addWidget(title);
    venue_badge_ = new QLabel(tr("PAPER"));
    status_badge_ = new QLabel(tr("IDLE"));
    round_label_ = new QLabel(tr("ROUND 0"));
    countdown_label_ = new QLabel(QStringLiteral("--"));
    venue_badge_->setObjectName(QStringLiteral("aaBadge"));
    status_badge_->setObjectName(QStringLiteral("aaBadge"));
    round_label_->setObjectName(QStringLiteral("aaMono"));
    countdown_label_->setObjectName(QStringLiteral("aaMonoDim"));
    h->addWidget(venue_badge_);
    h->addWidget(status_badge_);
    h->addWidget(round_label_);
    h->addWidget(countdown_label_);
    h->addStretch(1);
    switcher_ = new QComboBox;
    switcher_->setMinimumWidth(180);
    connect(switcher_, &QComboBox::activated, this,
            [this](int idx) { show_competition(switcher_->itemData(idx).toString()); });
    h->addWidget(switcher_);
    pause_btn_ = new QPushButton(tr("⏸ PAUSE"));
    pause_btn_->setProperty("fincept_agent_risk", "order"); // agents: pausing / resuming stops / restarts every agent's trading
    connect(pause_btn_, &QPushButton::clicked, this, &AlphaArenaScreen::on_pause_resume);
    force_btn_ = new QPushButton(tr("⚡ FORCE ROUND"));
    connect(force_btn_, &QPushButton::clicked, this, [this]() {
        // Forcing a round makes every agent decide and trade immediately. In
        // paper mode that is free; in live mode it is an out-of-band real order
        // burst, so confirm. KILL ALL already confirms for the same reason.
        if (live_mode_ &&
            QMessageBox::warning(this, tr("Alpha Arena — LIVE"),
                                 tr("Force an immediate trading round?\n\nThis competition is LIVE — every active "
                                    "agent will place real orders now."),
                                 QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
            return;
        ArenaEngine::instance().force_round();
    });
    kill_btn_ = new QPushButton(tr("✖ KILL ALL"));
    kill_btn_->setProperty("fincept_agent_risk", "order"); // agents: closes every position and halts all agents
    kill_btn_->setObjectName(QStringLiteral("aaKill"));
    kill_btn_->setToolTip(tr("Close every position at fresh marks and end the competition"));
    connect(kill_btn_, &QPushButton::clicked, this, &AlphaArenaScreen::on_kill_all);
    auto* new_btn = new QPushButton(tr("+ NEW"));
    new_btn->setObjectName(QStringLiteral("aaNew"));
    for (auto* b : {pause_btn_, force_btn_, kill_btn_, new_btn})
        b->setMinimumHeight(24);
    // Run controls act on the ENGINE's active competition; they stay disabled until
    // show_competition()/update_badges() sees the viewed one is that competition.
    for (auto* b : {pause_btn_, force_btn_, kill_btn_})
        b->setEnabled(false);
    connect(new_btn, &QPushButton::clicked, this, &AlphaArenaScreen::on_new_competition);
    for (auto* b : {pause_btn_, force_btn_, kill_btn_, new_btn})
        h->addWidget(b);
    return hdr;
}

// Second strip: live mids ticker (left, monospace, colored vs previous tick)
// + inline cadence editor (right: CADENCE [spin]s ✓).
QWidget* AlphaArenaScreen::build_ticker_strip() {
    using namespace ui::colors;
    auto* strip = new QWidget;
    strip->setMinimumHeight(24);
    strip->setStyleSheet(QString("background:%1;border-bottom:1px solid %2;").arg(BG_SURFACE(), BORDER_DIM()));
    auto* h = new QHBoxLayout(strip);
    h->setContentsMargins(10, 0, 10, 0);
    h->setSpacing(8);

    ticker_ = new QLabel(QStringLiteral("--"));
    ticker_->setTextFormat(Qt::RichText);
    ticker_->setStyleSheet(QString("color:%1;font-size:" + fincept::ui::fonts::px(-3) + "px;border:none;")
                               .arg(TEXT_TERTIARY()));
    h->addWidget(ticker_, 1);

    auto* cad = new QLabel(tr("CADENCE"));
    cad->setStyleSheet(QString("color:%1;font-size:" + fincept::ui::fonts::px(-4) + "px;font-weight:700;border:none;")
                           .arg(TEXT_TERTIARY()));
    h->addWidget(cad);
    cadence_spin_ = new QSpinBox;
    cadence_spin_->setRange(60, 3600);
    cadence_spin_->setValue(180);
    cadence_spin_->setSuffix(QStringLiteral("s"));
    cadence_spin_->setMinimumHeight(18);
    cadence_spin_->setToolTip(tr("Round cadence (60–3600 seconds)"));
    cadence_spin_->setStyleSheet(QString("QSpinBox{background:%1;color:%2;border:1px solid %3;font-size:" +
                                         fincept::ui::fonts::px(-3) + "px; padding:0 2px;}")
                                     .arg(BG_RAISED(), TEXT_PRIMARY(), BORDER_MED()));
    h->addWidget(cadence_spin_);
    auto* apply = new QPushButton(QStringLiteral("✓"));
    apply->setToolTip(tr("Apply cadence to the running competition"));
    apply->setMinimumSize(20, 18);
    apply->setCursor(Qt::PointingHandCursor);
    apply->setStyleSheet(QString("QPushButton{background:%1;color:%2;border:1px solid %3;"
                                 "font-weight:700;padding:0;}QPushButton:hover{background:%4;}")
                             .arg(BG_RAISED(), AMBER(), BORDER_MED(), BG_HOVER()));
    connect(apply, &QPushButton::clicked, this, [this]() {
        // set_cadence() targets the engine's ACTIVE competition; never apply a value
        // shown for a different (viewed, finished) one to it.
        if (competition_id_.isEmpty() || ArenaEngine::instance().active_competition_id() != competition_id_) {
            QMessageBox::information(this, tr("Alpha Arena"),
                                     tr("Cadence can only be changed on the competition that is running."));
            return;
        }
        if (auto r = ArenaEngine::instance().set_cadence(cadence_spin_->value()); r.is_err())
            QMessageBox::warning(this, tr("Alpha Arena"), QString::fromStdString(r.error()));
    });
    h->addWidget(apply);
    cadence_apply_btn_ = apply;
    return strip;
}

QWidget* AlphaArenaScreen::build_empty_state() {
    // The designed first-use state (no competition yet): the shared EmptyState,
    // built in its final parent. Starting a competition calls models (class C),
    // so nothing runs from here; the note says which models are ready
    // (refresh_start_page, on show).
    start_state_ = new ui::EmptyState(body_);
    ui::EmptyState::Spec s;
    s.glyph = QStringLiteral("⚔");
    s.title = tr("Alpha Arena");
    s.message = tr("Pit LLMs against each other in a live crypto trading competition: every round each model reads "
                   "the market, decides and trades its own account; the leaderboard ranks them by equity.");
    s.details = {{tr("Market data"), tr("Real Hyperliquid prices")},
                 {tr("Money"), tr("Paper — simulated fills, no real funds")},
                 {tr("Models"), tr("Any provider with an API key, an agent harness, or free with local Ollama")},
                 {tr("Cost"), tr("One model call per competitor per round (default every 3 minutes)")}};
    s.details_heading = tr("HOW IT RUNS");
    s.primary = tr("+  NEW COMPETITION");
    s.secondary = tr("MODEL SETTINGS");
    s.illustration = true;
    s.illustration_shape = ui::LoadingSkeleton::Shape::Table;
    start_state_->apply(s);
    connect(start_state_, &ui::EmptyState::primary_clicked, this, &AlphaArenaScreen::on_new_competition);
    connect(start_state_, &ui::EmptyState::secondary_clicked, this, []() { ui::open_llm_settings(); });
    return start_state_;
}

void AlphaArenaScreen::refresh_start_page() {
    if (!start_state_)
        return;
    // Which competitors could be picked right now (the wizard's own registry).
    // Keyless providers (Fincept LLM uses credits, local Ollama) are always
    // listed; say so when nothing with the user's own key is ready.
    QStringList ready;
    bool keyed = false;
    for (const auto& o : fincept::arena::ArenaModelRegistry::instance().available_models()) {
        if (!o.ready)
            continue;
        const QString name = fincept::ai_chat::ProviderCatalog::display_name(o.provider);
        if (!ready.contains(name))
            ready << name;
        keyed = keyed || (o.provider.toLower() != QLatin1String("fincept") &&
                          !fincept::ai_chat::ProviderCatalog::is_local(o.provider));
    }
    QString note;
    ui::EmptyState::Tone tone = ui::EmptyState::Tone::Info;
    if (!keyed) {
        note = tr("No provider key yet — Fincept LLM (uses credits) and local Ollama work without one; add keys in "
                  "Settings > LLM Configuration");
        tone = ui::EmptyState::Tone::Warning;
    } else {
        note = tr("Ready: %1").arg(ready.join(QStringLiteral(", ")));
    }
    if (note != start_note_) {
        start_note_ = note;
        start_state_->set_note(note, tone);
    }
}

QWidget* AlphaArenaScreen::build_dashboard() {
    // Built top-down, every widget inside its final parent (the page is
    // created in body_, which is already in the screen). The old bottom-up
    // build moved the finished chart / cards / grid through three new parents,
    // re-computing the stylesheet of every widget at each move.
    const QString handle_css = QString("QSplitter::handle{background:%1;}").arg(ui::colors::BORDER_MED());
    auto* page = new QWidget(body_);
    auto* v = new QVBoxLayout(page);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(0);

    auto* body = new QSplitter(Qt::Vertical, page);
    body->setHandleWidth(1);
    body->setChildrenCollapsible(false);
    body->setStyleSheet(handle_css);
    v->addWidget(body, 1);

    auto* top = new QSplitter(Qt::Horizontal, body);
    top->setHandleWidth(1);
    top->setChildrenCollapsible(false);
    top->setStyleSheet(handle_css);
    chart_tabs_ = new QTabWidget(top);
    chart_tabs_->setDocumentMode(true);
    chart_ = new EquityCurveWidget(chart_tabs_);
    chart_tabs_->addTab(chart_, tr("EQUITY"));
    evidence_ = new ArenaEvidencePanel(chart_tabs_);
    chart_tabs_->addTab(evidence_, tr("AGAINST HOLDING"));
    connect(chart_tabs_, &QTabWidget::currentChanged, this, [this](int) { feed_evidence(); });
    cards_ = new LeaderboardCards(top);
    connect(evidence_, &ArenaEvidencePanel::model_clicked, cards_, &LeaderboardCards::agent_selected);
    top->addWidget(chart_tabs_);
    top->addWidget(cards_);
    top->setStretchFactor(0, 58);
    top->setStretchFactor(1, 42);
    top->setSizes({580, 420});

    grid_ = new ArenaPanelGrid(body);
    body->addWidget(top);
    body->addWidget(grid_);
    body->setStretchFactor(0, 45);
    body->setStretchFactor(1, 55);
    body->setSizes({450, 550});

    connect(cards_, &LeaderboardCards::agent_selected, this,
            [this](const QString& id) { grid_->set_agent_filter(id); });
    connect(cards_, &LeaderboardCards::halt_requested, this, [this](const QString& id) {
        if (auto r = ArenaEngine::instance().halt_agent(id); r.is_err())
            QMessageBox::warning(this, tr("Alpha Arena"), QString::fromStdString(r.error()));
        refresh_dashboard();
    });
    connect(cards_, &LeaderboardCards::resume_requested, this, [this](const QString& id) {
        if (auto r = ArenaEngine::instance().resume_agent(id); r.is_err())
            QMessageBox::warning(this, tr("Alpha Arena"), QString::fromStdString(r.error()));
        refresh_dashboard();
    });
    connect(cards_, &LeaderboardCards::kill_requested, this, [this](const QString& id) {
        QString name = id.left(8);
        for (const auto& a : agents_cache_)
            if (a.id == id)
                name = a.display_name;
        if (QMessageBox::question(this, tr("Alpha Arena"), tr("Close all positions of %1 and halt it?").arg(name)) !=
            QMessageBox::Yes)
            return;
        // Asynchronous: the agent is halted at once; its positions close after a
        // bounded marks refresh, and the outcome arrives here.
        QPointer<AlphaArenaScreen> self = this;
        auto r = ArenaEngine::instance().kill_agent(id, [self](Result<void> fin) {
            if (!self)
                return;
            self->refresh_dashboard();
            if (fin.is_err()) {
                const QString err = QString::fromStdString(fin.error());
                // Deferred: never open a modal inside the engine's callback.
                QTimer::singleShot(0, self, [self, err]() {
                    if (self)
                        QMessageBox::warning(self, tr("Alpha Arena"), err);
                });
            }
        });
        if (r.is_err())
            QMessageBox::warning(this, tr("Alpha Arena"), QString::fromStdString(r.error()));
        refresh_dashboard();
    });
    connect(grid_, &ArenaPanelGrid::hitl_resolved, this,
            [](const QString& id, bool ok) { ArenaEngine::instance().resume_after_hitl(id, ok); });
    return page;
}

void AlphaArenaScreen::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    connect_engine();
    reload_competitions();
    // The active competition, else the remembered one, else the most recent
    // past one (the switcher lists newest first) — the start page only when
    // there is no competition at all (or the remembered one is gone).
    QString target = ArenaEngine::instance().active_competition_id();
    if (target.isEmpty())
        target = competition_id_;
    if (target.isEmpty() && switcher_->count() > 0)
        target = switcher_->itemData(0).toString();
    show_competition(target);
    if (body_->currentIndex() == 0 && !target.isEmpty() && switcher_->count() > 0 &&
        switcher_->itemData(0).toString() != target)
        show_competition(switcher_->itemData(0).toString()); // the remembered one was deleted
    if (body_->currentIndex() == 0)
        refresh_start_page();
    countdown_->start();
    // The engine's crash_recovery_pending signal fires at app startup, before
    // any screen exists — poll the queryable list here so the offer isn't lost.
    // Deferred: a modal dialog inside showEvent can re-enter during dock
    // retiling and stack a second prompt.
    QTimer::singleShot(0, this, &AlphaArenaScreen::maybe_offer_crash_recovery);
}

void AlphaArenaScreen::hideEvent(QHideEvent* e) {
    QWidget::hideEvent(e);
    disconnect_engine();
    countdown_->stop();
}

void AlphaArenaScreen::connect_engine() {
    if (!conns_.isEmpty())
        return; // re-show without hide must not stack duplicates
    auto& eng = ArenaEngine::instance();
    conns_ << connect(&eng, &ArenaEngine::round_completed, this, [this](int) { refresh_dashboard(); });
    conns_ << connect(&eng, &ArenaEngine::decision_received, this, [this](QString, QString, QString) {
        if (grid_)
            grid_->refresh();
    });
    conns_ << connect(&eng, &ArenaEngine::order_executed, this, [this](QString, QString, QString) {
        if (grid_)
            grid_->refresh();
    });
    conns_ << connect(&eng, &ArenaEngine::agent_status_changed, this,
                      [this](QString, QString, QString) { refresh_dashboard(); });
    conns_ << connect(&eng, &ArenaEngine::competition_status_changed, this, [this](QString id, QString status) {
        if (id == competition_id_)
            update_badges(status); // don't restyle a viewed past comp
        reload_competitions();
    });
    conns_ << connect(&eng, &ArenaEngine::hitl_requested, this, [this](QString id, QString agent_id, QString summary) {
        // Approvals belong to the engine's active competition; while another one is
        // on screen they wait in the engine and re-surface when it is shown again.
        if (ArenaEngine::instance().active_competition_id() != competition_id_)
            return;
        QString label = agent_id.left(8);
        if (auto r = ArenaStore::instance().agents_for(competition_id_); r.is_ok())
            for (const auto& a : r.value())
                if (a.id == agent_id)
                    label = a.display_name;
        if (grid_)
            grid_->add_hitl(id, label, summary);
    });
    conns_ << connect(&eng, &ArenaEngine::crash_recovery_pending, this,
                      [this](QStringList) { maybe_offer_crash_recovery(); });
    // Realtime: between-round live marks. Keep this handler LIGHT — ticker text,
    // board rows from cached agent meta + account_view, positions uPnL column.
    // No equity_series/chart re-read here (chart refreshes per round).
    conns_ << connect(&eng, &ArenaEngine::marks_updated, this, [this]() {
        update_ticker();
        rebuild_board_light();
        if (grid_)
            grid_->refresh_positions_only();
    });
}

void AlphaArenaScreen::disconnect_engine() {
    for (auto& c : conns_)
        QObject::disconnect(c);
    conns_.clear();
}

void AlphaArenaScreen::maybe_offer_crash_recovery() {
    static bool prompt_open = false; // multiple deferred show events must not stack dialogs
    if (prompt_open)
        return;
    auto& eng = ArenaEngine::instance();
    const QStringList ids = eng.pending_crash_recoveries();
    if (ids.isEmpty() || !eng.active_competition_id().isEmpty())
        return;
    // Resuming restarts real order flow if the recovered competition was in live
    // mode. The generic "Resume the most recent one?" prompt never said so —
    // a Yes could put real funds back to work without the word LIVE appearing.
    // Name the competition and, when it is live, demand an explicit Yes on a
    // warning-styled prompt that defaults to No.
    const QString resume_id = ids.first();
    QString resume_name = resume_id.left(8);
    bool resume_is_live = false;
    if (auto c = ArenaStore::instance().competition(resume_id); c.is_ok()) {
        resume_name = c.value().name;
        resume_is_live = c.value().live_mode;
    }

    prompt_open = true;
    QMessageBox::StandardButton pick;
    if (resume_is_live) {
        pick = QMessageBox::warning(
            this, tr("Alpha Arena — Resume LIVE Competition"),
            tr("\"%1\" was running in LIVE mode on Hyperliquid with real funds.\n\n"
               "Resuming restarts automated order placement immediately — agents may open, "
               "close and reverse real positions without further prompts.\n\n"
               "Resume live trading now?")
                .arg(resume_name),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    } else {
        pick = QMessageBox::question(
            this, tr("Alpha Arena — Crash Recovery"),
            tr("The previous session left %1 competition(s) running.\nResume \"%2\" (paper mode)?")
                .arg(ids.size())
                .arg(resume_name),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);
    }
    prompt_open = false;
    if (pick == QMessageBox::Yes) {
        if (auto r = eng.start(resume_id); r.is_ok())
            show_competition(resume_id);
    } else {
        for (const auto& id : ids)
            eng.dismiss_crash_recovery(id);
    }
    reload_competitions();
}

void AlphaArenaScreen::reload_competitions() {
    switcher_->blockSignals(true);
    switcher_->clear();
    if (auto r = ArenaStore::instance().list_competitions(); r.is_ok())
        for (const auto& c : r.value())
            switcher_->addItem(QStringLiteral("%1 (%2)").arg(c.name, c.status), c.id);
    for (int i = 0; i < switcher_->count(); ++i)
        if (switcher_->itemData(i).toString() == competition_id_)
            switcher_->setCurrentIndex(i);
    switcher_->blockSignals(false);
}

void AlphaArenaScreen::show_competition(const QString& id) {
    if (id.isEmpty()) {
        live_mode_ = false;
        body_->setCurrentIndex(0);
        for (auto* b : {pause_btn_, force_btn_, kill_btn_})
            b->setEnabled(false);
        return;
    }
    competition_id_ = id;
    auto comp = ArenaStore::instance().competition(id);
    if (comp.is_err()) {
        live_mode_ = false;
        body_->setCurrentIndex(0);
        for (auto* b : {pause_btn_, force_btn_, kill_btn_})
            b->setEnabled(false);
        return;
    }
    // Cached so header actions (FORCE ROUND) can gate on real-money mode
    // without a store round-trip on every click.
    live_mode_ = comp.value().live_mode;
    body_->setCurrentIndex(1);
    grid_->set_competition(id, comp.value().live_mode);
    disclaimer_->setVisible(comp.value().live_mode);
    cadence_spin_->setValue(comp.value().cadence_seconds);
    last_mids_.clear(); // fresh ticker baseline for the new competition
    ticker_dir_.clear();
    venue_badge_->setText(comp.value().live_mode ? tr("HYPERLIQUID • LIVE") : tr("PAPER"));
    aa_set_tone(venue_badge_, comp.value().live_mode ? "live" : "paper");
    update_badges(comp.value().status);
    restore_pending_approvals();
    refresh_dashboard();
    reload_competitions();
}

// set_competition() clears the approval banner; queued approvals live in the
// engine (and the store), so re-show them — a hidden panel or a view switch
// used to drop them from the UI until the next app start.
void AlphaArenaScreen::restore_pending_approvals() {
    auto& eng = ArenaEngine::instance();
    if (competition_id_.isEmpty() || eng.active_competition_id() != competition_id_)
        return;
    const auto approvals = eng.pending_approvals();
    if (approvals.isEmpty())
        return;
    QHash<QString, QString> names;
    if (auto r = ArenaStore::instance().agents_for(competition_id_); r.is_ok())
        for (const auto& a : r.value())
            names.insert(a.id, a.display_name);
    for (const auto& ap : approvals)
        grid_->add_hitl(ap.id, names.value(ap.agent_id, ap.agent_id.left(8)), ap.summary);
}

void AlphaArenaScreen::on_pause_resume() {
    auto& e = ArenaEngine::instance();
    if (e.active_competition_id() == competition_id_) {
        auto r = e.is_running() ? e.pause() : e.resume();
        if (r.is_err())
            QMessageBox::warning(this, tr("Alpha Arena"), QString::fromStdString(r.error()));
        return;
    }
    // A paused competition that is not loaded in the engine (the app was restarted
    // while it was paused) could never be resumed: RESUME is "start it again".
    if (competition_status_ != QLatin1String("paused"))
        return;
    if (!e.active_competition_id().isEmpty()) {
        QMessageBox::information(this, tr("Alpha Arena"),
                                 tr("Another competition is running. Stop it (KILL ALL) before resuming this one."));
        return;
    }
    auto comp = ArenaStore::instance().competition(competition_id_);
    if (comp.is_err())
        return;
    if (comp.value().live_mode &&
        QMessageBox::warning(this, tr("Alpha Arena — LIVE"),
                             tr("\"%1\" is a LIVE competition. Resuming restarts automated order placement with "
                                "real funds.\n\nResume now?")
                                 .arg(comp.value().name),
                             QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
        return;
    if (auto r = e.start(competition_id_); r.is_err()) {
        QMessageBox::warning(this, tr("Alpha Arena"), QString::fromStdString(r.error()));
        return;
    }
    show_competition(competition_id_);
}

void AlphaArenaScreen::on_kill_all() {
    if (QMessageBox::question(this, tr("Alpha Arena"), tr("Close every position and end the competition?")) !=
        QMessageBox::Yes)
        return;
    // Asynchronous (bounded ~2 s marks refresh, no nested event loop): controls
    // stay disabled until the engine reports the outcome.
    QPointer<AlphaArenaScreen> self = this;
    auto r = ArenaEngine::instance().kill_all([self](Result<void> fin) {
        if (!self)
            return;
        self->set_killing(false);
        self->reload_competitions();
        self->refresh_dashboard();
        if (fin.is_err()) {
            const QString err = QString::fromStdString(fin.error());
            QTimer::singleShot(0, self, [self, err]() {
                if (self)
                    QMessageBox::warning(self, tr("Alpha Arena"), err);
            });
        }
    });
    if (r.is_err()) {
        QMessageBox::warning(this, tr("Alpha Arena"), QString::fromStdString(r.error()));
        return;
    }
    if (ArenaEngine::instance().kill_in_progress())
        set_killing(true);
}

void AlphaArenaScreen::set_killing(bool on) {
    killing_ = on;
    kill_btn_->setText(on ? tr("KILLING…") : tr("✖ KILL ALL"));
    if (on) {
        for (auto* b : {pause_btn_, force_btn_, kill_btn_})
            b->setEnabled(false);
    } else {
        update_badges(competition_status_);
    }
}

void AlphaArenaScreen::refresh_dashboard() {
    if (competition_id_.isEmpty())
        return;
    auto comp = ArenaStore::instance().competition(competition_id_);
    auto agents = ArenaStore::instance().agents_for(competition_id_);
    if (comp.is_err() || agents.is_err())
        return;
    cap_ = comp.value().capital_per_agent;
    agents_cache_ = agents.value();
    const bool is_active = ArenaEngine::instance().active_competition_id() == competition_id_;

    // Chart series from equity snapshots.
    auto eq = ArenaStore::instance().equity_series(competition_id_);
    QHash<QString, EquitySeries> by_agent;
    for (const auto& a : agents.value()) {
        EquitySeries s;
        s.agent_id = a.id;
        s.label = a.display_name;
        s.color = QColor(a.color_hex);
        by_agent[a.id] = s;
    }
    QHash<QString, double> last_upnl; // as the last settled round stored it
    if (eq.is_ok())
        for (const auto& snap : eq.value())
            if (by_agent.contains(snap.agent_id)) {
                by_agent[snap.agent_id].points.append(QPointF(double(snap.ts), snap.equity));
                last_upnl[snap.agent_id] = snap.unrealized_pnl;
            }
    chart_->set_data(by_agent.values(), cap_);
    series_cache_.clear();
    for (auto it = by_agent.cbegin(); it != by_agent.cend(); ++it)
        series_cache_.insert(it.key(), it.value().points);

    // Agent board.
    auto tokens = ArenaStore::instance().token_totals(competition_id_);
    tokens_cache_ = tokens.is_ok() ? tokens.value() : QHash<QString, qint64>{};
    QVector<AgentCardData> rows;
    for (const auto& a : agents.value()) {
        AgentCardData c;
        c.agent_id = a.id;
        c.name = a.display_name;
        c.status = a.status;
        c.color = QColor(a.color_hex);
        c.tokens = tokens_cache_.value(a.id);
        if (is_active) {
            const auto acct = ArenaEngine::instance().account_view(a.id);
            c.equity = acct.equity;
            c.open_positions = acct.positions.size();
            c.not_current = acct.not_current;
            c.upnl = std::accumulate(acct.upnl.cbegin(), acct.upnl.cend(), 0.0);
        } else {
            const auto open = ArenaStore::instance().positions_for(competition_id_, a.id);
            const auto cash = ArenaStore::instance().account_balance(competition_id_, a.id);
            const auto& points = by_agent[a.id].points;
            const double last = points.isEmpty() ? 0.0 : points.last().y();
            c.open_positions = open.is_ok() ? static_cast<int>(open.value().size()) : 0;
            if (open.is_ok())
                c.upnl = fincept::arena::arena_past_upnl(
                    c.open_positions,
                    last_upnl.contains(a.id) ? std::optional<double>(last_upnl.value(a.id)) : std::nullopt);
            c.as_of_last_round = c.open_positions > 0;
            c.equity = fincept::arena::arena_final_equity(open.is_ok() && open.value().isEmpty() && cash.is_ok(),
                                                          cash.is_ok() ? cash.value() : 0.0,
                                                          points.isEmpty() ? nullptr : &last, cap_);
        }
        const auto perf = fincept::arena::compute_arena_performance(by_agent[a.id].points, cap_, c.equity);
        c.pnl_pct = perf.return_pct;
        c.max_dd_pct = perf.max_drawdown_pct;
        set_sharpe(c, perf);
        rows.append(c);
    }
    std::sort(rows.begin(), rows.end(),
              [](const AgentCardData& x, const AgentCardData& y) { return x.equity > y.equity; });
    cards_->set_data(rows);
    grid_->refresh();
    update_ticker();
    feed_evidence();
}

void AlphaArenaScreen::feed_evidence() {
    if (!evidence_ || !evidence_->isVisible() || competition_id_.isEmpty())
        return;
    auto& store = ArenaStore::instance();
    const auto comp = store.competition(competition_id_);
    if (comp.is_err())
        return;
    if (evidence_of_ != competition_id_) {
        evidence_of_ = competition_id_;
        evidence_rounds_.clear();
    }
    const auto fresh =
        store.round_markets(competition_id_, evidence_rounds_.isEmpty() ? 0 : evidence_rounds_.last().seq);
    if (fresh.is_ok())
        evidence_rounds_ += fresh.value();
    ArenaEvidenceInput in;
    in.rounds = evidence_rounds_;
    in.coins = comp.value().instruments;
    in.capital = comp.value().capital_per_agent;
    in.costs = {fincept::arena::PaperExchange::kTakerFee, fincept::arena::PaperExchange::kSlippage};
    in.cadence_seconds = comp.value().cadence_seconds;
    const auto totals = store.order_totals(competition_id_);
    QHash<QString, qsizetype> at;
    for (const auto& a : std::as_const(agents_cache_)) {
        fincept::arena::ArenaTrack t;
        t.id = a.id;
        t.name = a.display_name;
        t.color_hex = a.color_hex;
        if (totals.is_ok()) {
            const auto o = totals.value().value(a.id);
            t.fees = o.fees;
            t.traded = o.traded;
            t.orders = o.orders;
        }
        at.insert(a.id, in.tracks.size());
        in.tracks.append(t);
    }
    const auto equity = store.equity_series(competition_id_);
    if (equity.is_ok()) {
        for (const auto& s : equity.value()) {
            const auto it = at.constFind(s.agent_id);
            if (it == at.constEnd())
                continue;
            in.tracks[it.value()].seq.append(s.round_seq);
            in.tracks[it.value()].equity.append(s.equity);
        }
    }
    evidence_->set_data(in);
}

// Mids ticker: `BTC 94,126.0 ▲ · ETH 3,120.5 ▼ · …`, arrow/color vs the
// previously displayed mid. Runs every marks tick — string building only.
void AlphaArenaScreen::update_ticker() {
    const auto mids = ArenaEngine::instance().current_marks();
    ticker_dir_.clear(); // empty = no marks: the ticker shows "--"
    if (!mids.isEmpty()) {
        for (auto it = mids.cbegin(); it != mids.cend(); ++it) {
            const double prev = last_mids_.value(it.key(), it.value());
            ticker_dir_.insert(it.key(), it.value() > prev ? 1 : it.value() < prev ? -1 : 0);
        }
        last_mids_ = mids;
    }
    render_ticker();
}

void AlphaArenaScreen::render_ticker() {
    if (!ticker_)
        return;
    if (ticker_dir_.isEmpty()) {
        ticker_->setText(QStringLiteral("--"));
        return;
    }
    using namespace ui::colors;
    QStringList coins = ticker_dir_.keys();
    std::sort(coins.begin(), coins.end());
    QStringList parts;
    for (const auto& coin : coins) {
        const int dir = ticker_dir_.value(coin);
        const QString color = dir > 0 ? QString(POSITIVE()) : dir < 0 ? QString(NEGATIVE()) : QString(TEXT_SECONDARY());
        const QString arrow = dir > 0 ? QStringLiteral("▲") : dir < 0 ? QStringLiteral("▼") : QStringLiteral("–");
        parts << QStringLiteral("<span style='color:%1'>%2</span>"
                                " <span style='color:%3'>%4 %5</span>")
                     .arg(QString(TEXT_TERTIARY()), coin.toHtmlEscaped(), color, fmt_mid(last_mids_.value(coin)), arrow);
    }
    ticker_->setText(
        parts.join(QStringLiteral(" <span style='color:%1'>·</span> ").arg(QString(TEXT_DIM()))));
}

// Cheap board rebuild on a marks tick: cached agent meta/tokens + live
// account_view (≤8 agents). Skips entirely when viewing a past competition.
void AlphaArenaScreen::rebuild_board_light() {
    if (competition_id_.isEmpty() || agents_cache_.isEmpty())
        return;
    if (ArenaEngine::instance().active_competition_id() != competition_id_)
        return;
    QVector<AgentCardData> rows;
    for (const auto& a : agents_cache_) {
        AgentCardData c;
        c.agent_id = a.id;
        c.name = a.display_name;
        c.status = a.status;
        c.color = QColor(a.color_hex);
        c.tokens = tokens_cache_.value(a.id);
        const auto acct = ArenaEngine::instance().account_view(a.id);
        c.equity = acct.equity;
        c.open_positions = acct.positions.size();
        c.not_current = acct.not_current;
        c.upnl = std::accumulate(acct.upnl.cbegin(), acct.upnl.cend(), 0.0);
        const auto perf = fincept::arena::compute_arena_performance(series_cache_.value(a.id), cap_, c.equity);
        c.pnl_pct = perf.return_pct;
        c.max_dd_pct = perf.max_drawdown_pct;
        set_sharpe(c, perf);
        rows.append(c);
    }
    std::sort(rows.begin(), rows.end(),
              [](const AgentCardData& x, const AgentCardData& y) { return x.equity > y.equity; });
    cards_->set_data(rows);
}

void AlphaArenaScreen::on_new_competition() {
    // Guard on the ACTIVE competition, not just a running timer: a PAUSED one is still
    // active, and starting a new one would silently end it with its positions left
    // open and no final close.
    if (ArenaEngine::instance().is_running() || !ArenaEngine::instance().active_competition_id().isEmpty()) {
        QMessageBox::information(this, tr("Alpha Arena"),
                                 ArenaEngine::instance().is_running()
                                     ? tr("A competition is already running. Stop it (KILL ALL) before starting a new "
                                          "one.")
                                     : tr("A competition is paused. End it with KILL ALL (which closes its positions) "
                                          "before starting a new one."));
        return;
    }
    NewCompetitionWizard wiz(this);
    if (wiz.exec() != QDialog::Accepted)
        return;
    auto create_r = ArenaEngine::instance().create_competition(wiz.config());
    if (create_r.is_err()) {
        QMessageBox::critical(this, tr("Alpha Arena"), QString::fromStdString(create_r.error()));
        return;
    }
    if (auto r = ArenaEngine::instance().start(create_r.value()); r.is_err()) {
        QMessageBox::critical(this, tr("Alpha Arena"), QString::fromStdString(r.error()));
        return;
    }
    show_competition(create_r.value());
}

void AlphaArenaScreen::update_badges(const QString& status) {
    competition_status_ = status;
    status_badge_->setText(status.isEmpty() ? tr("IDLE") : status.toUpper());
    const bool running = status == QLatin1String("running");
    aa_set_tone(status_badge_, running ? "running" : "");
    pause_btn_->setText(running ? tr("⏸ PAUSE") : tr("▶ RESUME"));
    // PAUSE / FORCE ROUND / KILL ALL only make sense for the live engine competition.
    // Viewing an ended one (or another one while a different run is active) used to
    // leave them clickable: PAUSE→"no active competition" dialog, FORCE ROUND a silent
    // no-op, KILL ALL ending the competition the user was NOT looking at.
    auto& eng = ArenaEngine::instance();
    const bool is_active = !competition_id_.isEmpty() && eng.active_competition_id() == competition_id_;
    const bool controllable = (running || status == QLatin1String("paused")) && is_active && !killing_;
    for (auto* b : {pause_btn_, force_btn_, kill_btn_})
        b->setEnabled(controllable);
    // Same rule for CADENCE: its ✓ applies to the engine's active competition.
    if (cadence_apply_btn_)
        cadence_apply_btn_->setEnabled(controllable);
    if (cadence_spin_)
        cadence_spin_->setEnabled(controllable);
    // A paused competition left over from a previous session can be resumed
    // (on_pause_resume starts it) when nothing else is running.
    if (!is_active && status == QLatin1String("paused") && eng.active_competition_id().isEmpty() && !killing_)
        pause_btn_->setEnabled(true);
    if (cards_)
        cards_->set_controls_enabled(is_active);
}

void AlphaArenaScreen::restore_state(const QVariantMap& state) {
    competition_id_ = state.value(QStringLiteral("competition_id")).toString();
}

bool AlphaArenaScreen::open_section(const QString& section, const QString& focus) {
    // The header's own paths: NEW COMPETITION (on_new_competition) and the switcher
    // (activated → show_competition). Validated before anything changes.
    const QString raw = section.trimmed();
    const QString key = raw.toLower();
    if (key == QLatin1String("new")) {
        // Its wizard is modal: opened after this link has been delivered, not inside it.
        QTimer::singleShot(0, this, &AlphaArenaScreen::on_new_competition);
        return true;
    }
    QString id;
    if (key.startsWith(QLatin1String("competition:"))) {
        id = raw.mid(12).trimmed();
        if (id.isEmpty())
            return false;
    } else if (key.isEmpty()) {
        id = focus.trimmed();
        if (id.isEmpty())
            return true;
    } else {
        return false;
    }
    for (int i = 0; i < switcher_->count(); ++i)
        if (switcher_->itemData(i).toString() == id) {
            switcher_->setCurrentIndex(i);
            show_competition(id);
            return true;
        }
    return false; // no such competition: nothing changes
}

QVariantMap AlphaArenaScreen::save_state() const {
    return {{QStringLiteral("competition_id"), competition_id_}};
}

} // namespace fincept::screens::alpha_arena
