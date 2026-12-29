// src/screens/calendars/CalendarsScreen.cpp
#include "screens/calendars/CalendarsScreen.h"

#include "core/agent/AgentRiskMarkers.h"
#include "core/keys/KeyConfigManager.h"
#include "core/session/ScreenStateManager.h"
#include "screens/calendars/CalendarPanel.h"
#include "screens/calendars/CalendarUi.h"
#include "screens/calendars/EconWeekPanel.h"
#include "screens/calendars/NamesCalendarPanel.h"
#include "screens/common/CommandRows.h"
#include "services/billing/PlanAccess.h"
#include "ui/theme/Theme.h"

#include <QCoreApplication>
#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <iterator>

namespace fincept::screens {

namespace fd = services::fincept_data;

namespace calendars_screen_detail {

struct SubTab {
    fd::CalendarKind kind;
    const char* title;
};
const SubTab kSubTabs[] = {
    {fd::CalendarKind::Earnings, QT_TRANSLATE_NOOP("fincept::screens::CalendarsScreen", "Earnings")},
    {fd::CalendarKind::Ipos, QT_TRANSLATE_NOOP("fincept::screens::CalendarsScreen", "IPOs")},
    {fd::CalendarKind::Splits, QT_TRANSLATE_NOOP("fincept::screens::CalendarsScreen", "Splits")},
    {fd::CalendarKind::Economic, QT_TRANSLATE_NOOP("fincept::screens::CalendarsScreen", "Economic")},
};

} // namespace calendars_screen_detail

using namespace calendars_screen_detail;

CalendarsScreen::CalendarsScreen(QWidget* parent) : QWidget(parent) {
    build_ui();
    retranslate();
}

void CalendarsScreen::build_ui() {
    setStyleSheet(QString("* { background:%1; color:%2; }").arg(ui::colors::BG_BASE(), ui::colors::TEXT_PRIMARY()) +
                  calendar_ui::stylesheet());
    auto* vl = new QVBoxLayout(this);
    vl->setContentsMargins(0, 0, 0, 0);
    vl->setSpacing(0);

    // ── Title bar (same look as Equity Research) ─────────────────────────────
    auto* bar = new QWidget(this);
    bar->setObjectName(QStringLiteral("calTitleBar"));
    bar->setAttribute(Qt::WA_StyledBackground, true);
    bar->setStyleSheet(
        QString("* { background:%1; } QWidget#calTitleBar { border-bottom:1px solid %2; }"
                "QLabel#calTitle { color:%3; font-size:" +
                fincept::ui::fonts::px(0) +
                "px; font-weight:700; letter-spacing:2px; }"
                "QLabel#calHint { color:%4; font-size:" +
                fincept::ui::fonts::px(-2) + "px; }")
            .arg(ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM(), ui::colors::AMBER(), ui::colors::TEXT_TERTIARY()));
    auto* hl = new QHBoxLayout(bar);
    hl->setContentsMargins(12, 4, 12, 4);
    title_label_ = new QLabel(bar);
    title_label_->setObjectName(QStringLiteral("calTitle"));
    hl->addWidget(title_label_);
    hl->addStretch(1);
    hint_label_ = new QLabel(bar);
    hint_label_->setObjectName(QStringLiteral("calHint"));
    hl->addWidget(hint_label_);
    vl->addWidget(bar);

    // ── Sub-tabs ─────────────────────────────────────────────────────────────
    tabs_ = new QTabWidget(this);
    tabs_->setDocumentMode(true);
    tabs_->tabBar()->setElideMode(Qt::ElideNone);
    tabs_->tabBar()->setExpanding(false);
    tabs_->setStyleSheet(QString(R"(
        QTabWidget::pane { border:0; background:%1; }
        QTabBar::tab {
            background:%2; color:%3; padding:5px 14px;
            border:0; border-bottom:2px solid transparent;
            font-size:)" + fincept::ui::fonts::px(-2) +
                                 R"(px; letter-spacing:1px;
        }
        QTabBar::tab:selected { color:%4; border-bottom:2px solid %4; }
        QTabBar::tab:hover    { color:%5; }
    )")
                             .arg(ui::colors::BG_BASE(), ui::colors::BG_SURFACE(), ui::colors::TEXT_SECONDARY(),
                                  ui::colors::AMBER(), ui::colors::TEXT_PRIMARY()));
    // Titles are set by retranslate().
    names_ = new NamesCalendarPanel(tabs_);
    tabs_->addTab(names_, QString());
    for (const auto& spec : kSubTabs) {
        auto* panel = new CalendarPanel(spec.kind, tabs_);
        panels_.append(panel);
        tabs_->addTab(panel, QString());
    }
    week_ = new EconWeekPanel(tabs_);
    tabs_->addTab(week_, QString());
    vl->addWidget(tabs_, 1);

    // Agents: the frame's Refresh key (F5 by default) reloads the current tab — a billed
    // /data call unless the plan includes market data. The key is handled outside this
    // screen, so it is named here for the focused widget's ancestor walk.
    auto sync_refresh_key = [this]() {
        const QString key =
            KeyConfigManager::instance().key(KeyAction::Refresh).toString(QKeySequence::PortableText);
        const bool billed_tab = qobject_cast<CalendarPanel*>(tabs_->currentWidget()) != nullptr;
        if (key.isEmpty() || !billed_tab || CalendarPanel::plan_includes_loads())
            setProperty(fincept::core::agent::kAgentRiskKeysProperty, QVariant());
        else
            setProperty(fincept::core::agent::kAgentRiskKeysProperty, key + QStringLiteral("=spend"));
    };
    sync_refresh_key();
    connect(tabs_, &QTabWidget::currentChanged, this, [this, sync_refresh_key](int) {
        ScreenStateManager::instance().notify_changed(this);
        sync_refresh_key();
        activate_current();
    });
    connect(&billing::PlanAccess::instance(), &billing::PlanAccess::changed, this, sync_refresh_key);
    connect(&KeyConfigManager::instance(), &KeyConfigManager::key_changed, this,
            [sync_refresh_key](KeyAction a, const QKeySequence&) {
                if (a == KeyAction::Refresh)
                    sync_refresh_key();
            });
}

void CalendarsScreen::retranslate() {
    title_label_->setText(tr("CALENDARS"));
    hint_label_->setText(tr("Double-click a symbol to open it in Equity Research"));
    for (int i = 0; i < panels_.size(); ++i)
        tabs_->setTabText(tabs_->indexOf(panels_.at(i)), tr(kSubTabs[i].title));
    const auto name = [this](QWidget* panel, const QString& title, const QString& tip) {
        const int at = tabs_->indexOf(panel);
        tabs_->setTabText(at, title);
        tabs_->setTabToolTip(at, tip);
    };
    name(names_, tr("My names"),
         tr("Earnings, ex-dividend days and dividend payments of the companies you hold or watch. Free."));
    name(week_, tr("This week"),
         tr("Economic events of the current week with their importance, by country. Free: forecasts, no results."));
}

QString CalendarsScreen::key_of(const QWidget* tab) const {
    if (tab == names_)
        return QStringLiteral("names");
    if (tab == week_)
        return QStringLiteral("week");
    const auto* panel = qobject_cast<const CalendarPanel*>(tab);
    return panel ? panel->key() : QString();
}

bool CalendarsScreen::show_tab(const QString& key) {
    for (int i = 0; i < tabs_->count(); ++i)
        if (key_of(tabs_->widget(i)) == key) {
            tabs_->setCurrentIndex(i);
            return true;
        }
    return false;
}

void CalendarsScreen::activate_current() {
    if (!isVisible())
        return;
    if (auto* panel = qobject_cast<CalendarPanel*>(tabs_->currentWidget()))
        panel->activate();
}

void CalendarsScreen::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    // One turn later: a saved session restored right after the first show selects
    // its sub-tab first, so only that one loads.
    QTimer::singleShot(0, this, &CalendarsScreen::activate_current);
}

void CalendarsScreen::refresh() {
    QWidget* tab = tabs_->currentWidget();
    if (tab == names_)
        names_->refresh();
    else if (tab == week_)
        week_->refresh();
    else if (auto* panel = qobject_cast<CalendarPanel*>(tab))
        panel->refresh();
}

void CalendarsScreen::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(event);
}

QVariantMap CalendarsScreen::save_state() const {
    QVariantMap state;
    state.insert(QStringLiteral("tab"), key_of(tabs_->currentWidget()));
    state.insert(QStringLiteral("names"), names_->save_state());
    state.insert(QStringLiteral("week"), week_->save_state());
    for (const auto* panel : panels_) {
        const QVariantMap s = panel->save_state();
        if (!s.isEmpty())
            state.insert(panel->key(), s);
    }
    return state;
}

void CalendarsScreen::restore_state(const QVariantMap& state) {
    for (auto* panel : panels_)
        panel->restore_state(state.value(panel->key()).toMap());
    if (state.contains(QStringLiteral("names")))
        names_->restore_state(state.value(QStringLiteral("names")).toMap());
    if (state.contains(QStringLiteral("week")))
        week_->restore_state(state.value(QStringLiteral("week")).toMap());
    show_tab(state.value(QStringLiteral("tab")).toString());
    activate_current();
}

bool CalendarsScreen::open_section(const QString& section, const QString& focus) {
    QString key = section.trimmed().toLower();
    if (key.isEmpty())
        return true; // "" + focus: nothing in a calendar takes a focus; the view stays as it is
    if (key.startsWith(QLatin1String("tab:")))
        key = key.mid(4);
    Q_UNUSED(focus);
    return show_tab(key); // the tab's own switch path (currentChanged: state + activate)
}

// ── Search box rows (core/command/CommandRegistry.h; screens/common/CommandRows.h) ──
namespace {

QList<command::CommandItem> cal_command_rows() {
    namespace rows = command_rows;
    const QString where = CalendarsScreen::tr("Calendars");
    return {
        rows::section(QStringLiteral("calendars"), QStringLiteral("names"), CalendarsScreen::tr("Calendar of my names"),
                      {QStringLiteral("my earnings"), QStringLiteral("ex-dividend"), QStringLiteral("dividend dates"),
                       QStringLiteral("holdings calendar"), QStringLiteral("reminders")},
                      where),
        rows::section(QStringLiteral("calendars"), QStringLiteral("week"),
                      CalendarsScreen::tr("Economic events of this week"),
                      {QStringLiteral("economic calendar free"), QStringLiteral("high impact events"),
                       QStringLiteral("importance")},
                      where),
        rows::section(QStringLiteral("calendars"), QStringLiteral("earnings"), CalendarsScreen::tr("Earnings calendar"),
                      {QStringLiteral("earnings"), QStringLiteral("eps"), QStringLiteral("results"),
                       QStringLiteral("reporting dates"), QStringLiteral("quarterly results")},
                      where),
        rows::section(QStringLiteral("calendars"), QStringLiteral("ipos"), CalendarsScreen::tr("IPO calendar"),
                      {QStringLiteral("ipo"), QStringLiteral("listings"), QStringLiteral("new issues"),
                       QStringLiteral("initial public offering")},
                      where),
        rows::section(QStringLiteral("calendars"), QStringLiteral("splits"), CalendarsScreen::tr("Splits calendar"),
                      {QStringLiteral("splits"), QStringLiteral("stock split"), QStringLiteral("reverse split")},
                      where),
        rows::section(QStringLiteral("calendars"), QStringLiteral("economic"), CalendarsScreen::tr("Economic calendar"),
                      {QStringLiteral("economic events"), QStringLiteral("macro events"), QStringLiteral("releases"),
                       QStringLiteral("cpi"), QStringLiteral("nfp"), QStringLiteral("fomc")},
                      where),
    };
}

void cal_install_commands() {
    command_rows::install(QStringLiteral("calendars"), &cal_command_rows);
}

} // namespace

Q_COREAPP_STARTUP_FUNCTION(cal_install_commands)

} // namespace fincept::screens
