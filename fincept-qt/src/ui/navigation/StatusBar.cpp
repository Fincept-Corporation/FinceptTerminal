#include "ui/navigation/StatusBar.h"

#include "core/symbol/SymbolContext.h"
#include "core/symbol/SymbolGroup.h"
#include "core/symbol/SymbolGroupRegistry.h"
#include "core/symbol/SymbolRef.h"
#include "python/PythonRunner.h"
#include "ui/theme/Theme.h"
#include "ui/theme/ThemeManager.h"
#include "ui/widgets/DataHealthChip.h"
#include "ui/widgets/EnterprisePromo.h"
#include "ui/widgets/NotifBell.h"
#include "ui/widgets/PlanHint.h"
#include "ui/widgets/PythonSetupChip.h"
#include "ui/widgets/ThemeHelpers.h"

#include <QEvent>
#include <QPushButton>

namespace fincept::ui {

StatusBar::StatusBar(QWidget* parent) : QWidget(parent) {
    metrics::follow_fixed_height(this, 26); // grows with the user's font
    setObjectName("appStatusBar");

    auto* hl = new QHBoxLayout(this);
    hl->setContentsMargins(12, 0, 12, 0);
    hl->setSpacing(0);

    auto mk = [](const QString& t, const QString& name) {
        auto* l = new QLabel(t);
        l->setObjectName(name);
        return l;
    };

    hl->addWidget(mk("v" FINCEPT_VERSION_STRING, "sbVersion"));
    hl->addWidget(mk("  |  ", "sbSep"));

    // Edition: this build is the open-source one; ENTERPRISE ↗ opens the
    // private edition's page. Styled by refresh_theme() — no inline sheets.
    edition_label_ = mk({}, "sbEdition");
    hl->addWidget(edition_label_);
    hl->addWidget(mk(QString::fromUtf8(" \xc2\xb7 "), "sbSep")); // U+00B7 middle dot
    enterprise_btn_ = new QPushButton(this);
    enterprise_btn_->setObjectName("sbEnterprise");
    enterprise_btn_->setFlat(true);
    enterprise_btn_->setCursor(Qt::PointingHandCursor);
    enterprise_btn_->setFocusPolicy(Qt::NoFocus);
    connect(enterprise_btn_, &QPushButton::clicked, this, []() {
        enterprise::open_url(enterprise::url_with_ref(enterprise::site_url(), QStringLiteral("statusbar")));
    });
    hl->addWidget(enterprise_btn_);
    hl->addWidget(mk("  |  ", "sbSep"));

    const char* feeds[] = {"EQ", "FX", "CM", "FI", "CR"};
    for (auto& f : feeds) {
        hl->addWidget(mk(f, "sbFeed"));
        hl->addWidget(mk(" ", "sbSpacer"));
    }

    // ── Status chips — add_status_widget() inserts here, before the stretch ──
    chips_layout_ = new QHBoxLayout;
    chips_layout_->setContentsMargins(8, 0, 0, 0);
    chips_layout_->setSpacing(8);
    hl->addLayout(chips_layout_);
    chips_layout_->addWidget(new DataHealthChip(this));
    // Python environment install/sync progress — hidden unless a setup or
    // background sync is running or the last one failed (click retries).
    chips_layout_->addWidget(new PythonSetupChip(this));
    python_queue_label_ = mk({}, "sbPythonQueue");
    python_queue_label_->hide();
    chips_layout_->addWidget(python_queue_label_);
    python_queue_delay_.setSingleShot(true);
    python_queue_delay_.setInterval(1000);
    connect(&python_queue_delay_, &QTimer::timeout, this,
            [this]() { python_queue_label_->setVisible(python::PythonRunner::instance().queue_state().waiting > 0); });
    // What the plan means for market data, always in view: on Free the price
    // per call and "Included with Pro" (opens Plans & Pricing); on Pro the
    // confirmation that data uses no credits. Hidden until the server has sent
    // its plan table (PlanAccess).
    chips_layout_->addWidget(new PlanHintLabel(QStringLiteral("market_data"), this));

    hl->addStretch();

    // Phase 7 polish: the active-symbol indicator. Sits left of READY so
    // it has natural prominence as the user's eye reaches the right side
    // of the status bar.
    link_label_ = mk(QString(), "sbLink");
    link_label_->setVisible(false); // hidden until first publish
    hl->addWidget(link_label_);
    auto* ready_sep = mk("  |  ", "sbSep2");
    hl->addWidget(ready_sep);

    // READY / BUSY: nothing reports activity to set_ready() yet, so a label that always
    // read READY (also while requests were in flight) is hidden until something does.
    ready_label_ = mk({}, "sbReady");
    hl->addWidget(ready_label_);
    ready_label_->setVisible(false);
    ready_sep->setVisible(false);

    hl->addSpacing(12);
    hl->addWidget(new NotifBell(this));

    retranslateUi();

    connect(&ThemeManager::instance(), &ThemeManager::theme_changed, this,
            [this](const ThemeTokens&) { refresh_theme(); });
    refresh_theme();

    wire_link_indicator();
}

void StatusBar::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange) {
        retranslateUi();
        if (python_queue_wired_)
            update_python_queue();
    }
    QWidget::changeEvent(e);
}

void StatusBar::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    if (python_queue_wired_)
        return;
    // Not in the constructor: the first use of the runner looks for the interpreter.
    python_queue_wired_ = true;
    connect(&python::PythonRunner::instance(), &python::PythonRunner::queue_changed, this,
            &StatusBar::update_python_queue);
    update_python_queue();
}

void StatusBar::update_python_queue() {
    const auto queue = python::PythonRunner::instance().queue_state();
    if (queue.waiting <= 0) {
        python_queue_delay_.stop();
        python_queue_label_->hide();
        return;
    }
    python_queue_label_->setText(tr("PYTHON: %1 WAITING").arg(queue.waiting));
    python_queue_label_->setToolTip(tr("Python tasks at work: %1 of %2 places, %3 of them for long ones such as "
                                       "training runs and backtests.\nWaiting for a place: %4, of these long ones: "
                                       "%5.\nThey start by themselves as soon as there is a place.")
                                        .arg(queue.running)
                                        .arg(queue.max_running)
                                        .arg(queue.running_long)
                                        .arg(queue.waiting)
                                        .arg(queue.waiting_long));
    if (python_queue_label_->isHidden() && !python_queue_delay_.isActive())
        python_queue_delay_.start();
}

void StatusBar::retranslateUi() {
    if (ready_label_)
        ready_label_->setText(ready_state_ ? tr("READY") : tr("BUSY"));
    if (edition_label_)
        edition_label_->setText(tr("OPEN SOURCE"));
    if (enterprise_btn_) {
        enterprise_btn_->setText(tr("ENTERPRISE ↗"));
        enterprise_btn_->setToolTip(
            tr("Fincept Terminal Enterprise — the private edition for firms (opens finceptterminal.ai)"));
    }
}

void StatusBar::add_status_widget(QWidget* w) {
    if (!w || !chips_layout_)
        return;
    w->setParent(this);
    chips_layout_->addWidget(w);
}

void StatusBar::wire_link_indicator() {
    auto& ctx = fincept::SymbolContext::instance();
    // Update on every active-symbol publish. Phase 7 already broadcasts
    // these process-wide via the SymbolContext singleton.
    connect(&ctx, &fincept::SymbolContext::active_symbol_changed, this,
            [this](const fincept::SymbolRef& ref, QObject*) {
                // active_symbol doesn't carry a group; look it up by
                // walking the groups for the matching ref. Most common
                // case: the publisher just set group X to ref, so X
                // wins. Fall back to None if no group holds the ref.
                fincept::SymbolGroup matched = fincept::SymbolGroup::None;
                auto& sc = fincept::SymbolContext::instance();
                for (auto g : fincept::all_symbol_groups()) {
                    if (sc.has_group_symbol(g) && sc.group_symbol(g) == ref) {
                        matched = g;
                        break;
                    }
                }
                update_link_label(matched, ref);
            });
    connect(&ctx, &fincept::SymbolContext::group_symbol_changed, this,
            [this](fincept::SymbolGroup g, const fincept::SymbolRef& ref, QObject*) {
                // group_symbol_changed fires for unsetting too — ref invalid means
                // the group was cleared.
                if (!ref.is_valid())
                    return;
                update_link_label(g, ref);
            });

    // Seed with whatever's already in SymbolContext (might have been
    // restored from workspace before the status bar was constructed).
    if (ctx.active().is_valid()) {
        // Try to attribute to a group if there's one.
        fincept::SymbolGroup matched = fincept::SymbolGroup::None;
        for (auto g : fincept::all_symbol_groups()) {
            if (ctx.has_group_symbol(g) && ctx.group_symbol(g) == ctx.active()) {
                matched = g;
                break;
            }
        }
        update_link_label(matched, ctx.active());
    }
}

void StatusBar::update_link_label(fincept::SymbolGroup g, const fincept::SymbolRef& ref) {
    if (!ref.is_valid()) {
        link_label_->setVisible(false);
        return;
    }
    QString text;
    if (g == fincept::SymbolGroup::None) {
        text = ref.display();
    } else {
        text = QString("%1 · %2").arg(QChar(fincept::symbol_group_letter(g))).arg(ref.display());
    }
    link_label_->setText(text);
    link_label_->setVisible(true);

    // Tint the label with the group's colour (made legible on the active
    // theme) so it visually echoes the GroupBadge in the panel tab. Falls back
    // to TEXT_DIM for unlinked.
    const QString tint = (g == fincept::SymbolGroup::None)
                             ? QString(colors::TEXT_DIM())
                             : colors::legible(SymbolGroupRegistry::instance().color(g));
    link_label_->setStyleSheet(QString("color:%1;background:transparent;font-weight:600;").arg(tint));
}

void StatusBar::refresh_theme() {
    setStyleSheet(QString("#appStatusBar { background:%1; border-top:1px solid %2; }"
                          "#sbVersion { color:%3; background:transparent; }"
                          "#sbSep { color:%2; background:transparent; }"
                          "#sbEdition { color:%3; background:transparent; letter-spacing:0.5px; }"
                          "QPushButton#sbEnterprise { color:%5; background:transparent; border:none; padding:0;"
                          "  font-weight:700; letter-spacing:0.5px; }"
                          "QPushButton#sbEnterprise:hover { color:%6; }"
                          "#sbFeed { color:%3; background:transparent; }"
                          "#sbSpacer { background:transparent; }"
                          "#sbPythonQueue { color:%5; background:transparent; font-weight:700; }"
                          "#sbReady { color:%4; font-weight:700; background:transparent; }")
                      .arg(colors::BG_BASE(), colors::BORDER_MED(), colors::TEXT_DIM(), colors::SUCCESS(),
                           colors::AMBER(), colors::TEXT_PRIMARY()));
}

void StatusBar::set_ready(bool ready) {
    ready_state_ = ready;
    ready_label_->setVisible(true);
    if (auto* sep = findChild<QLabel*>(QStringLiteral("sbSep2")))
        sep->setVisible(true);
    ready_label_->setText(ready ? tr("READY") : tr("BUSY"));
    ready_label_->setStyleSheet(QString("color:%1;font-weight:700;background:transparent;")
                                    .arg(ready ? colors::SUCCESS() : colors::TEXT_TERTIARY()));
}

} // namespace fincept::ui
