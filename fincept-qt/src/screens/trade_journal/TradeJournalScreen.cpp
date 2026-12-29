// src/screens/trade_journal/TradeJournalScreen.cpp
#include "screens/trade_journal/TradeJournalScreen.h"

#include "core/agent/AgentRiskMarkers.h"
#include "core/events/EventBus.h"
#include "core/session/ScreenStateManager.h"
#include "screens/common/CommandRows.h"
#include "screens/equity_trading/EquitySymbolMap.h"
#include "screens/trade_journal/JournalCharts.h"
#include "screens/trade_journal/JournalDialogs.h"
#include "screens/trade_journal/JournalKit.h"
#include "screens/trade_journal/JournalTradesView.h"
#include "services/trade_journal/JournalFiles.h"
#include "ui/charts/ChartExport.h"
#include "ui/formatting/DateFormat.h"
#include "ui/formatting/FormatWidgets.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/widgets/EmptyState.h"
#include "ui/widgets/KpiStrip.h"
#include "ui/widgets/ScreenCommandBar.h"
#include "ui/widgets/ScreenStatusBar.h"
#include "ui/widgets/StatTile.h"

#include <QCoreApplication>
#include <QDateEdit>
#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMap>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QSet>
#include <QShortcut>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QTabBar>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace fincept::screens {

using namespace journal_kit;
using namespace services::journal;
using services::TradeJournalService;
using Bar = ui::ScreenCommandBar;
using StatusBar = ui::ScreenStatusBar;
namespace fmt = fincept::ui::formatting;

namespace {

constexpr int kTypingMs = 250;

/// The tabs by name, in their order.
const QStringList& tab_keys() {
    static const QStringList kKeys{QStringLiteral("trades"), QStringLiteral("calendar"), QStringLiteral("reports"),
                                   QStringLiteral("execution"), QStringLiteral("curve")};
    return kKeys;
}

void switch_to(const char* screen) {
    EventBus::instance().publish(QStringLiteral("nav.switch_screen"),
                                 {{QStringLiteral("screen_id"), QString::fromLatin1(screen)}});
}

struct PeriodChip {
    Period period;
    const char* key;
    const char* text;
    const char* tip;
};
constexpr PeriodChip kPeriods[] = {
    {Period::Today, "today", QT_TRANSLATE_NOOP("fincept::screens::TradeJournalScreen", "TODAY"),
     QT_TRANSLATE_NOOP("fincept::screens::TradeJournalScreen", "Trades closed today")},
    {Period::Week, "week", QT_TRANSLATE_NOOP("fincept::screens::TradeJournalScreen", "WEEK"),
     QT_TRANSLATE_NOOP("fincept::screens::TradeJournalScreen", "This week, from Monday")},
    {Period::Month, "month", QT_TRANSLATE_NOOP("fincept::screens::TradeJournalScreen", "MONTH"),
     QT_TRANSLATE_NOOP("fincept::screens::TradeJournalScreen", "This month")},
    {Period::Quarter, "quarter", QT_TRANSLATE_NOOP("fincept::screens::TradeJournalScreen", "QUARTER"),
     QT_TRANSLATE_NOOP("fincept::screens::TradeJournalScreen", "This quarter")},
    {Period::FinancialYear, "fy", QT_TRANSLATE_NOOP("fincept::screens::TradeJournalScreen", "FIN. YEAR"),
     QT_TRANSLATE_NOOP("fincept::screens::TradeJournalScreen", "India's financial year, April to March")},
    {Period::Year, "year", QT_TRANSLATE_NOOP("fincept::screens::TradeJournalScreen", "YEAR"),
     QT_TRANSLATE_NOOP("fincept::screens::TradeJournalScreen", "This calendar year")},
    {Period::All, "all", QT_TRANSLATE_NOOP("fincept::screens::TradeJournalScreen", "ALL"),
     QT_TRANSLATE_NOOP("fincept::screens::TradeJournalScreen", "Everything there is")},
    {Period::Custom, "custom", QT_TRANSLATE_NOOP("fincept::screens::TradeJournalScreen", "FROM – TO"),
     QT_TRANSLATE_NOOP("fincept::screens::TradeJournalScreen", "Choose the first and the last day")},
};

const PeriodChip& chip_of(Period period) {
    return *std::find_if(std::begin(kPeriods), std::end(kPeriods),
                         [period](const PeriodChip& c) { return c.period == period; });
}

QDate today_on(const QVector<Trade>& trades) {
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    return trades.isEmpty() ? QDate::currentDate() : journal_day(now, trades.last().utc_offset_s);
}

} // namespace

TradeJournalScreen::TradeJournalScreen(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("tjRoot"));
    setAttribute(Qt::WA_StyledBackground, true);
    setStyleSheet(stylesheet());
    filter_.period = Period::Month;
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    build_bars();
    build_views();
    layout->addWidget(bar_);
    auto* strip = new QVBoxLayout; // KpiStrip has no margins of its own
    strip->setContentsMargins(6, 6, 6, 0);
    strip->addWidget(figures_);
    layout->addLayout(strip);
    layout->addWidget(left_out_);
    layout->addWidget(tabs_);
    layout->addWidget(pages_, 1);
    layout->addWidget(status_);
    retranslate();

    auto& journal = TradeJournalService::instance();
    connect(&journal, &TradeJournalService::book_ready, this, [this](Ledger ledger) {
        if (ledger == ledger_)
            show_book();
    });
    connect(&journal, &TradeJournalService::book_changed, this, [this](Ledger ledger) {
        if (ledger != ledger_)
            return;
        stale_ = true;
        bring_up_to_date();
    });
    connect(&journal, &TradeJournalService::recording_changed, this, [this]() {
        show_recording();
        if (pages_->currentWidget() == empty_)
            show_empty(); // it lists the accounts
    });
    fmt::on_format_changed(this, [this]() { show_book(); });
    show_book();
}

// ── Construction ─────────────────────────────────────────────────────────────

void TradeJournalScreen::build_bars() {
    bar_ = new Bar(this);
    bar_->set_command_field({}, QStringLiteral("/"));
    bar_->set_command_width_chars(34, 24);
    bar_->add_segmented(QStringLiteral("ledger"),
                        {{QStringLiteral("live"), {}, {}, {}}, {QStringLiteral("paper"), {}, {}, {}}}, 95);
    const auto menu = [this](void (TradeJournalScreen::*fill)()) {
        auto* m = new QMenu(this);
        connect(m, &QMenu::aboutToShow, this, fill);
        return m;
    };
    account_menu_ = menu(&TradeJournalScreen::fill_account_menu);
    currency_menu_ = menu(&TradeJournalScreen::fill_currency_menu);
    import_menu_ = menu(&TradeJournalScreen::fill_import_menu);
    export_menu_ = new QMenu(this);
    bar_->add_menu_action(QStringLiteral("account"), {}, account_menu_, {}, {}, 80);
    bar_->add_menu_action(QStringLiteral("currency"), {}, currency_menu_, {}, {}, 85);
    bar_->add_menu_action(QStringLiteral("import"), {}, import_menu_, {}, {}, 90);
    bar_->add_menu_action(QStringLiteral("export"), {}, export_menu_, {}, {}, 60);
    bar_->add_action(QStringLiteral("brokerage"), {}, {}, {}, Bar::Role::Normal, 50);
    bar_->add_action(QStringLiteral("refresh"), {}, QStringLiteral("F5"), {}, Bar::Role::Normal, 40);
    for (const PeriodChip& c : kPeriods) {
        QPushButton* chip = bar_->add_chip(QString::fromLatin1(c.key), tr(c.text), {}, 60);
        if (c.period == Period::FinancialYear)
            financial_year_ = chip;
    }
    group_button_ = make_button({}, {}, bar_->chips_right_area());
    bar_->chips_right_area()->layout()->addWidget(group_button_);
    connect(group_button_, &QPushButton::clicked, this, [this]() {
        group_.reset();
        filters_changed();
    });

    range_ = new QWidget(bar_->chips_right_area());
    auto* dates = new QHBoxLayout(range_);
    dates->setContentsMargins(0, 0, 0, 0);
    dates->setSpacing(4);
    for (QDateEdit** edit : {&from_, &to_}) {
        *edit = new QDateEdit(QDate::currentDate(), range_);
        (*edit)->setObjectName(QStringLiteral("tjField"));
        (*edit)->setCalendarPopup(true);
        dates->addWidget(*edit);
        connect(*edit, &QDateEdit::dateChanged, this, [this]() {
            take_range();
            filters_changed();
        });
    }
    bar_->chips_right_area()->layout()->addWidget(range_);

    text_timer_.setSingleShot(true);
    text_timer_.setInterval(kTypingMs);
    connect(&text_timer_, &QTimer::timeout, this, [this]() { set_text(bar_->command_text()); });
    connect(bar_, &Bar::command_edited, this, [this]() { text_timer_.start(); });
    connect(bar_, &Bar::command_submitted, this, &TradeJournalScreen::set_text);
    auto* find = new QShortcut(QKeySequence(Qt::Key_Slash), this);
    find->setContext(Qt::WidgetWithChildrenShortcut);
    connect(find, &QShortcut::activated, this, [this]() { bar_->focus_command_field(); });
    connect(bar_, &Bar::segment_selected, this, [this](const QString&, const QString& key) {
        set_ledger(key == QLatin1String("paper") ? Ledger::Paper : Ledger::Live);
    });
    connect(bar_, &Bar::action_triggered, this, [this](const QString& id) {
        if (id == QLatin1String("refresh")) {
            refresh();
        } else if (id == QLatin1String("brokerage")) {
            JournalPlanDialog dialog(shown_.value(0).broker_id, this);
            dialog.exec();
        }
    });
    connect(bar_, &Bar::chip_toggled, this, [this](const QString& id, bool) {
        for (const PeriodChip& c : kPeriods) {
            if (id == QLatin1String(c.key))
                set_period(c.period);
        }
    });

    status_ = new StatusBar(this);
    status_->add_item(QStringLiteral("ledger"), StatusBar::Segment::Left, {}, StatusBar::Tone::Accent, 90);
    status_->add_item(QStringLiteral("count"), StatusBar::Segment::Left, {}, StatusBar::Tone::Normal, 80);
    status_->add_item(QStringLiteral("recording"), StatusBar::Segment::Right, {}, StatusBar::Tone::Dim, 100);
}

void TradeJournalScreen::build_views() {
    figures_ = new ui::KpiStrip(this);
    for (const char* key : {"net", "charges", "trades", "rate", "average", "expectancy", "factor", "drawdown", "streak",
                            "held", "r", "slippage"})
        figures_->add_tile(QString::fromLatin1(key), {})->set_compact(true);
    left_out_ = make_label("tjNote", this);
    left_out_->setContentsMargins(12, 4, 12, 2);

    pages_ = new QStackedWidget(this);
    trades_ = new JournalTradesView(pages_);
    calendar_ = new JournalCalendarView(pages_);
    reports_ = new JournalReportsView(pages_);
    execution_ = new JournalExecutionView(pages_);
    curve_ = new JournalCurveView(pages_);
    views_ = {trades_, calendar_, reports_, execution_, curve_};
    tabs_ = new QTabBar(this);
    tabs_->setObjectName(QStringLiteral("tjTabs"));
    tabs_->setExpanding(false);
    tabs_->setDrawBase(false);
    tabs_->setUsesScrollButtons(true);
    for (QWidget* view : std::as_const(views_)) {
        pages_->addWidget(view);
        tabs_->addTab(QString());
    }
    empty_ = new ui::EmptyState(pages_);
    pages_->addWidget(empty_);

    connect(tabs_, &QTabBar::currentChanged, this, [this]() {
        show_page();
        ScreenStateManager::instance().notify_changed(this);
    });
    connect(trades_, &JournalTradesView::open_symbol, this, &TradeJournalScreen::open_symbol);
    connect(trades_, &JournalTradesView::failed, this,
            [this](const QString& message) { status_->show_notice(message, {}, {}, 12000, StatusBar::Tone::Danger); });
    connect(trades_, &JournalTradesView::contract_size_wanted, this, [this](const Trade& trade) {
        JournalSizeDialog dialog(trade, this);
        dialog.exec();
    });
    connect(trades_, &JournalTradesView::entry_wanted, this, [this](const Trade& trade) {
        Fill draft;
        draft.account_id = trade.account_id;
        draft.account_name = trade.account_name;
        draft.broker_id = trade.broker_id;
        draft.symbol = trade.symbol;
        draft.exchange = trade.exchange;
        draft.product = QStringLiteral("CNC");
        draft.quantity = trade.exit_quantity;
        draft.time_ms = trade.opened_ms - 86'400'000;
        draft.utc_offset_s = trade.utc_offset_s;
        draft.time_known = false;
        enter_fill(draft, true,
                   tr("When and at which price were these %1 shares of %2 bought? For bonus shares the price is 0.")
                       .arg(fmt::quantity(trade.exit_quantity), trade.symbol));
    });
    connect(trades_, &JournalTradesView::settlement_wanted, this, [this](const Trade& trade) {
        Fill draft;
        draft.account_id = trade.account_id;
        draft.account_name = trade.account_name;
        draft.broker_id = trade.broker_id;
        draft.symbol = trade.symbol;
        draft.exchange = trade.exchange;
        draft.product = trade.product ? QString::fromLatin1(trading::product_to_broker_str(*trade.product)) : QString();
        draft.buy = !trade.is_long;
        draft.quantity = trade.open_quantity;
        draft.source = kAtExpiry;
        draft.utc_offset_s = trade.utc_offset_s;
        draft.time_ms = QDateTime(trade.expiry, QTime(15, 30), QTimeZone::fromSecondsAheadOfUtc(trade.utc_offset_s))
                            .toMSecsSinceEpoch();
        enter_fill(draft, true,
                   tr("At which value did the exchange settle %1? For an option: what it was worth at the end, 0 "
                      "if nothing. For a future: the final settlement price.")
                       .arg(trade.symbol));
    });
    connect(trades_, &JournalTradesView::fill_removal_wanted, this, [this](const Fill& fill) {
        const auto removed = TradeJournalService::instance().remove_fills({fill});
        if (removed.is_err()) {
            status_->show_notice(tr("It could not be removed: %1").arg(QString::fromStdString(removed.error())), {}, {},
                                 12000, StatusBar::Tone::Danger);
            return;
        }
        status_->show_notice(tr("Execution removed: %1").arg(fill.symbol), tr("UNDO"),
                             [fill]() { TradeJournalService::instance().add_fills({fill}); });
    });
    connect(calendar_, &JournalCalendarView::day_chosen, this, [this](const QDate& day) {
        const QSignalBlocker quiet_from(from_);
        const QSignalBlocker quiet_to(to_);
        from_->setDate(day);
        to_->setDate(day);
        set_period(Period::Custom);
        tabs_->setCurrentIndex(0);
    });
    connect(reports_, &JournalReportsView::group_chosen, this, [this](GroupBy by, const QString& key) {
        group_ = GroupFilter{by, key};
        filters_changed();
        tabs_->setCurrentIndex(0);
    });
    const auto remember = [this]() { ScreenStateManager::instance().notify_changed(this); };
    connect(reports_, &JournalReportsView::grouping_changed, this, remember);
    connect(execution_, &JournalExecutionView::grouping_changed, this, remember);
    connect(empty_, &ui::EmptyState::primary_clicked, this, [this]() {
        switch (offer_) {
            case Offer::TryAgain:
                TradeJournalService::instance().request(ledger_);
                break;
            case Offer::ShowAll:
                clear_filters();
                break;
            case Offer::Import:
                run_import();
                break;
            case Offer::OpenTrading:
                switch_to("equity_trading");
                break;
        }
    });
    connect(empty_, &ui::EmptyState::secondary_clicked, this, []() { switch_to("equity_trading"); });
}

void TradeJournalScreen::retranslate() {
    bar_->set_title(tr("TRADE JOURNAL"));
    bar_->command_field()->setPlaceholderText(tr("Symbol, setup or #tag"));
    bar_->command_field()->setAccessibleName(tr("Filter the trades"));
    bar_->set_segment_text(QStringLiteral("ledger"), QStringLiteral("live"), tr("LIVE"),
                           tr("Executions of your broker accounts"));
    bar_->set_segment_text(QStringLiteral("ledger"), QStringLiteral("paper"), tr("PAPER"),
                           tr("Paper trading. It is never mixed with live trades"));
    bar_->set_action_text(QStringLiteral("import"), tr("IMPORT"));
    bar_->set_action_tooltip(QStringLiteral("import"),
                             tr("Add what the terminal did not see: a broker's trade history, or one execution"));
    bar_->set_action_text(QStringLiteral("export"), tr("EXPORT"));
    bar_->set_action_tooltip(QStringLiteral("export"), tr("What is shown, as a CSV file"));
    bar_->set_action_text(QStringLiteral("brokerage"), tr("BROKERAGE"));
    bar_->set_action_tooltip(QStringLiteral("brokerage"),
                             tr("What your brokers take, for the costs they do not report"));
    bar_->set_action_text(QStringLiteral("refresh"), tr("REFRESH"));
    bar_->set_action_tooltip(QStringLiteral("refresh"), tr("Ask the brokers for today's executions now"));
    bar_->set_chips_label(tr("CLOSED"));
    bar_->set_overflow_text(tr("More"));
    for (const PeriodChip& c : kPeriods) {
        bar_->set_chip_text(QString::fromLatin1(c.key), tr(c.text));
        bar_->set_chip_tooltip(QString::fromLatin1(c.key), tr(c.tip));
    }
    from_->setAccessibleName(tr("First day"));
    to_->setAccessibleName(tr("Last day"));
    export_menu_->clear();
    connect(export_menu_->addAction(tr("Trades (CSV)…")), &QAction::triggered, this, [this]() { export_table(true); });
    connect(export_menu_->addAction(tr("Executions (CSV)…")), &QAction::triggered, this,
            [this]() { export_table(false); });

    const std::pair<const char*, QString> tiles[] = {{"net", tr("NET RESULT")},
                                                     {"charges", tr("CHARGES")},
                                                     {"trades", tr("TRADES")},
                                                     {"rate", tr("WON")},
                                                     {"average", tr("AVG WIN / LOSS")},
                                                     {"expectancy", tr("PER TRADE")},
                                                     {"factor", tr("PROFIT FACTOR")},
                                                     {"drawdown", tr("DEEPEST FALL")},
                                                     {"streak", tr("LOSING RUN")},
                                                     {"held", tr("AVG HELD")},
                                                     {"r", tr("AVG R")},
                                                     {"slippage", tr("SLIPPAGE")}};
    for (const auto& [key, name] : tiles)
        figures_->tile(QString::fromLatin1(key))->set_label(name);
    const std::pair<const char*, QString> tips[] = {
        {"net", tr("Result of the closed trades after charges")},
        {"rate", tr("Trades that ended above zero after charges")},
        {"average", tr("The average winning and the average losing trade, after charges")},
        {"expectancy", tr("Net result divided by the number of trades")},
        {"factor", tr("All winnings divided by all losses. Below 1 the trades lose money")},
        {"drawdown", tr("The furthest the running net result fell below its highest point")},
        {"streak", tr("The most losing trades in a row")},
        {"r", tr("Result divided by the money the planned stop put at risk")},
        {"slippage",
         tr("The terminal notes the market's price when it sends an order to a broker. This is how much better or "
            "worse "
            "the orders were filled; it is part of the result already. Orders from a broker's own app and imported "
            "trades cannot be measured.")}};
    for (const auto& [key, tip] : tips)
        figures_->tile(QString::fromLatin1(key))->set_tooltip_text(tip);

    const QString tabs[] = {tr("TRADES"), tr("CALENDAR"), tr("REPORTS"), tr("EXECUTION"), tr("CURVE")};
    for (int i = 0; i < tabs_->count(); ++i)
        tabs_->setTabText(i, tabs[i]);
    tabs_->setAccessibleName(tr("Views of the trades"));
    trades_->retranslate();
    calendar_->retranslate();
    reports_->retranslate();
    execution_->retranslate();
    curve_->retranslate();
}

// ── The book on screen ───────────────────────────────────────────────────────

void TradeJournalScreen::bring_up_to_date() {
    if (!stale_ || !isVisible())
        return;
    stale_ = false;
    TradeJournalService::instance().request(ledger_);
}

void TradeJournalScreen::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    bring_up_to_date();
}

void TradeJournalScreen::hideEvent(QHideEvent* event) {
    trades_->flush();
    stale_ = true; // what is "today", and which contracts have expired, may have changed when it comes back
    QWidget::hideEvent(event);
}

void TradeJournalScreen::refresh() {
    TradeJournalService::instance().read_brokers();
    TradeJournalService::instance().request(ledger_);
}

QVector<Trade> TradeJournalScreen::of_account(const QVector<Trade>& trades) const {
    if (account_.isEmpty())
        return trades;
    QVector<Trade> out;
    std::copy_if(trades.cbegin(), trades.cend(), std::back_inserter(out),
                 [this](const Trade& t) { return t.account_id == account_; });
    return out;
}

QHash<QString, QString> TradeJournalScreen::account_names() const {
    QHash<QString, QString> names;
    if (book_) {
        for (const Trade& t : book_->trades)
            names.insert(t.account_id, t.account_name); // the latest name it had
    }
    for (const auto& account : TradeJournalService::instance().accounts()) {
        if (names.contains(account.account_id))
            names.insert(account.account_id, account.name);
    }
    return names;
}

void TradeJournalScreen::show_book() {
    book_ = TradeJournalService::instance().book(ledger_);
    const QVector<Trade> all = book_ ? of_account(book_->trades) : QVector<Trade>{};
    const QStringList money = currencies(all);
    shown_currency_ = money.contains(currency_) ? currency_ : money.value(0);
    if (filter_.period == Period::FinancialYear && !shown_currency_.isEmpty() &&
        shown_currency_ != QLatin1String("INR"))
        filter_.period = Period::Year;
    filter_.now_ms = QDateTime::currentMSecsSinceEpoch();
    filter_.currency = shown_currency_;

    shown_ = matching(all, filter_.period);

    show_chips();
    show_recording();
    status_->set_text(QStringLiteral("ledger"), ledger_ == Ledger::Live ? tr("LIVE") : tr("PAPER"));
    status_->set_text(QStringLiteral("count"),
                      !book_ ? tr("reading…") : tr("%1 of %2 trades").arg(shown_.size()).arg(all.size()));
    show_figures();
    up_to_date_.clear();
    show_page();
}

QVector<Trade> TradeJournalScreen::matching(const QVector<Trade>& trades, Period period) const {
    Filter by = filter_;
    by.period = period;
    QVector<Trade> out = filter(trades, by);
    if (group_)
        out.removeIf([this](const Trade& t) { return group_key(t, group_->by) != group_->key; });
    return out;
}

void TradeJournalScreen::show_page() {
    const bool no_journal = book_ && book_->trades.isEmpty();
    figures_->setVisible(!no_journal);
    tabs_->setVisible(!no_journal);
    QWidget* view = views_.at(tabs_->currentIndex());
    // A month without trades is still a month in the calendar.
    if (no_journal || (book_ && shown_.isEmpty() && view != calendar_)) {
        show_empty();
        pages_->setCurrentWidget(empty_);
        return;
    }
    if (!up_to_date_.contains(view)) {
        up_to_date_.insert(view);
        if (view == trades_) {
            trades_->show_trades(book_, shown_);
        } else if (view == calendar_) { // it has months of its own
            const QVector<Trade> all = book_ ? of_account(book_->trades) : QVector<Trade>{};
            calendar_->show_trades(matching(all, Period::All), shown_currency_, today_on(all));
        } else if (view == reports_) {
            reports_->show_trades(shown_, shown_currency_, account_names());
        } else if (view == execution_) {
            execution_->show_trades(book_, shown_, shown_currency_);
        } else {
            curve_->show_trades(shown_, shown_currency_);
        }
    }
    pages_->setCurrentWidget(view);
}

void TradeJournalScreen::show_figures() {
    using Tone = ui::StatTile::Tone;
    const Stats s = statistics(shown_);
    const QString& ccy = shown_currency_;
    const auto tile = [this](const char* key) { return figures_->tile(QString::fromLatin1(key)); };
    const auto put = [&tile](const char* key, const QString& value, const QString& sub, Tone tone = Tone::Neutral) {
        tile(key)->set_value(value);
        tile(key)->set_sub_label(sub);
        tile(key)->set_tone(tone);
    };
    const auto sign = [](double v) { return v > 0 ? Tone::Positive : v < 0 ? Tone::Negative : Tone::Neutral; };
    const auto day = [this](qint64 ms) {
        return ms > 0 ? fmt::calendar_date(journal_day(ms, shown_.first().utc_offset_s), fmt::DateStyle::Short)
                      : dash();
    };
    const QString few = tr("few trades so far");

    put("net", s.trades > 0 ? result_text(s.net, ccy) : dash(),
        s.trades > 0 ? tr("gross %1").arg(result_text(s.gross, ccy)) : QString(), sign(s.net));
    put("charges", s.trades > 0 ? fmt::money(s.charges, ccy) : dash(),
        s.trades == 0           ? QString()
        : s.charges_missing > 0 ? tr("%1 trades without costs").arg(s.charges_missing)
        : s.charges_estimated   ? tr("estimated")
                                : tr("as reported"),
        s.charges_missing > 0 ? Tone::Warning : Tone::Neutral);
    trading::charges::Charges items;
    for (const Trade& t : std::as_const(shown_)) {
        if (t.has_result())
            items += t.charge_items;
    }
    QStringList about = charge_lines(items, ccy);
    if (s.charges_estimated)
        about << estimate_text();
    if (s.charges_missing > 0)
        about << tr("What some executions cost is not known: enter what the broker takes under BROKERAGE.");
    tile("charges")->set_tooltip_text(about.join(QLatin1Char('\n')));

    put("trades", QString::number(s.trades), tr("%1 won, %2 lost").arg(s.wins).arg(s.losses));
    // Three of four is luck, not a rate of 75 %.
    put("rate",
        s.trades == 0 ? dash()
        : s.few()     ? tr("%1 of %2").arg(s.wins).arg(s.trades)
                      : fmt::fraction_pct(s.win_rate(), 0, false),
        s.trades == 0 ? QString()
        : s.few()     ? few
                      : tr("%1 of %2").arg(s.wins).arg(s.trades));
    put("average", QStringLiteral("%1 / %2").arg(result_text(s.average_win(), ccy), result_text(s.average_loss(), ccy)),
        s.trades > 0 ? tr("largest %1 / %2").arg(result_text(s.largest_win, ccy), result_text(s.largest_loss, ccy))
                     : QString());
    put("expectancy", result_text(s.expectancy(), ccy), s.trades > 0 && s.few() ? few : QString(),
        sign(s.expectancy()));
    put("factor", s.few() ? dash() : fmt::number(s.profit_factor()),
        s.trades > 0 && s.few() ? tr("from %1 trades on").arg(kFewTrades) : QString());
    put("drawdown", s.trades > 0 ? result_text(s.drawdown, ccy) : dash(),
        s.drawdown < 0 ? tr("%1 to %2").arg(day(s.drawdown_from_ms), day(s.drawdown_to_ms)) : QString(),
        sign(s.drawdown));
    put("streak", s.trades > 0 ? QString::number(s.losing_run) : dash(), s.trades > 0 ? tr("in a row") : QString());
    put("held", held_text(s.average_held_ms()), {});
    put("r", fmt::signed_number(s.average_r()),
        s.r_known > 0 ? tr("trades with a stop: %1").arg(s.r_known) : tr("needs planned stops"), sign(s.average_r()));

    const ExecutionStats slip = book_ ? execution_statistics(shown_, book_->fills, book_->slips) : ExecutionStats{};
    put("slippage", slip.measured > 0 ? result_text(slip.money, ccy) : dash(),
        slip.measured > 0
            ? tr("%1, %2 of %3 executions").arg(fmt::bp(slip.basis_points(), 1)).arg(slip.measured).arg(slip.executions)
            : tr("of orders sent from here"),
        sign(slip.money));

    const LeftOut left = count_left_out(shown_);
    QStringList notes;
    if (left.open > 0)
        notes << (left.open_booked != 0 ? tr("Open and not counted: %1 (booked on them so far: %2).")
                                              .arg(left.open)
                                              .arg(result_text(left.open_booked, ccy))
                                        : tr("Open and not counted: %1.").arg(left.open));
    if (left.entry_missing > 0)
        notes << tr("Sales without a known purchase: %1. Import older trades, or select one and enter it.")
                     .arg(left.entry_missing);
    if (left.size_unknown > 0)
        notes << tr("Trades in contracts of unknown size: %1. Select one to enter it.").arg(left.size_unknown);
    const bool incomplete = book_ && !book_->problem.isEmpty();
    if (incomplete)
        notes << tr("Not everything could be read: %1").arg(book_->problem);
    left_out_->setText(notes.join(QLatin1Char(' ')));
    left_out_->setVisible(!notes.isEmpty());
    set_tone(left_out_, incomplete || left.entry_missing + left.size_unknown > 0 ? journal_kit::Tone::Warn
                                                                                 : journal_kit::Tone::None);
}

void TradeJournalScreen::show_empty() {
    if (!book_->trades.isEmpty()) {
        offer_ = Offer::ShowAll;
        empty_->apply(ui::EmptyState::no_data_spec(tr("No trades here"), tr("Nothing matches the filters you chose."),
                                                   tr("SHOW ALL TRADES")));
        return;
    }
    if (!book_->problem.isEmpty()) {
        offer_ = Offer::TryAgain;
        empty_->apply(
            ui::EmptyState::error_spec(tr("The journal could not be read."), {}, tr("TRY AGAIN"), book_->problem));
        return;
    }
    if (ledger_ == Ledger::Paper) {
        offer_ = Offer::OpenTrading;
        empty_->apply(ui::EmptyState::no_data_spec(tr("No paper trades yet"),
                                                   tr("Filled paper orders appear here by themselves."),
                                                   tr("OPEN EQUITY TRADING")));
        return;
    }
    offer_ = Offer::Import;
    auto spec =
        ui::EmptyState::no_data_spec(tr("Your trades will be recorded here"),
                                     tr("Every execution at your brokers, as it happens."), tr("IMPORT TRADE HISTORY"));
    spec.secondary = tr("CONNECT A BROKER");
    spec.primary_tooltip =
        tr("Brokers list only the day's executions. Their websites have a file with the days before.");
    using Recording = TradeJournalService::Recording;
    for (const auto& a : TradeJournalService::instance().accounts()) {
        QString state = a.signed_in ? tr("signed in, not read yet") : tr("not signed in");
        if (a.recording == Recording::NotOffered)
            state = tr("lists none: import them");
        else if (a.recording == Recording::Failed) // why: in the status bar's tooltip
            state = tr("cannot be read");
        else if (a.signed_in && a.recording == Recording::Works)
            state = tr("recorded, none today");
        spec.details.append({a.name, state});
    }
    if (!spec.details.isEmpty())
        spec.details_heading = tr("YOUR ACCOUNTS");
    empty_->apply(spec);
}

void TradeJournalScreen::show_recording() {
    if (ledger_ == Ledger::Paper) {
        status_->set_item(QStringLiteral("recording"), tr("FROM THE PAPER ENGINE"), StatusBar::Tone::Dim);
        status_->set_tooltip(QStringLiteral("recording"), {});
        return;
    }
    using Recording = TradeJournalService::Recording;
    int works = 0;
    int waiting = 0;
    int failed = 0;
    int without = 0;
    qint64 latest = 0;
    QStringList lines;
    for (const auto& a : TradeJournalService::instance().accounts()) {
        const QString read =
            a.read_at_ms > 0 ? tr("last read %1").arg(fmt::date_time(a.read_at_ms / 1000)) : tr("never read");
        QString state = a.signed_in ? read : tr("not signed in, %1").arg(read);
        if (a.recording == Recording::NotOffered) {
            state = tr("the broker's API lists no executions: import its trade history");
            ++without;
        } else if (a.recording == Recording::Failed) {
            state = tr("%1 (%2)").arg(a.error, read);
            failed += a.signed_in ? 1 : 0;
        } else if (a.signed_in && a.recording == Recording::Works) {
            ++works;
            latest = std::max(latest, a.read_at_ms);
        } else if (a.signed_in) {
            ++waiting;
        }
        lines << QStringLiteral("%1 — %2").arg(a.name, state);
    }
    QStringList parts;
    if (works > 0)
        parts << tr("RECORDING %1 · READ %2").arg(works).arg(fmt::time(latest / 1000));
    if (waiting > 0)
        parts << tr("%1 NOT READ YET").arg(waiting);
    if (failed > 0)
        parts << tr("%1 CANNOT BE READ").arg(failed);
    if (without > 0)
        parts << tr("%1 WITHOUT EXECUTIONS").arg(without);
    if (parts.isEmpty())
        parts << tr("NOT RECORDING: NO BROKER SIGNED IN");
    status_->set_item(QStringLiteral("recording"), parts.join(QStringLiteral(" · ")),
                      failed > 0    ? StatusBar::Tone::Danger
                      : without > 0 ? StatusBar::Tone::Warn
                      : works > 0   ? StatusBar::Tone::Ok
                                    : StatusBar::Tone::Dim);
    lines << QString()
          << tr("Brokers list only the day's executions. Days on which the terminal was not signed in after the last "
                "trade are missing until their trade history is imported.");
    status_->set_tooltip(QStringLiteral("recording"), lines.join(QLatin1Char('\n')));
}

void TradeJournalScreen::show_chips() {
    bar_->set_segment(QStringLiteral("ledger"),
                      ledger_ == Ledger::Live ? QStringLiteral("live") : QStringLiteral("paper"));
    const auto names = account_names();
    bar_->set_action_text(QStringLiteral("account"),
                          tr("ACCOUNT: %1").arg(account_.isEmpty() ? tr("ALL") : names.value(account_, account_)));
    bar_->set_action_checked(QStringLiteral("account"), !account_.isEmpty());
    bar_->set_action_text(QStringLiteral("currency"),
                          tr("CURRENCY: %1").arg(shown_currency_.isEmpty() ? dash() : shown_currency_));
    const int kinds = book_ ? static_cast<int>(currencies(of_account(book_->trades)).size()) : 0;
    bar_->set_action_enabled(QStringLiteral("currency"), kinds > 1);
    bar_->set_action_tooltip(
        QStringLiteral("currency"),
        kinds > 1 ? tr("There are trades in %1 currencies. They are never added up: choose which to see.").arg(kinds)
                  : tr("All trades are in this currency"));
    for (const PeriodChip& c : kPeriods)
        bar_->set_chip_checked(QString::fromLatin1(c.key), c.period == filter_.period);
    const bool rupees = shown_currency_.isEmpty() || shown_currency_ == QLatin1String("INR");
    financial_year_->setEnabled(rupees);
    financial_year_->setToolTip(rupees ? tr(chip_of(Period::FinancialYear).tip)
                                       : tr("April to March: for trades in rupees"));
    range_->setVisible(filter_.period == Period::Custom);
    group_button_->setVisible(group_.has_value());
    if (group_) {
        group_button_->setText(QStringLiteral("%1: %2  ×")
                                   .arg(group_title(group_->by).toUpper(), group_text(group_->by, group_->key, names)));
        group_button_->setToolTip(tr("Only the trades of this group are shown. Click to see the others again"));
    }
}

// ── Filters ──────────────────────────────────────────────────────────────────

void TradeJournalScreen::filters_changed() {
    trades_->flush();
    show_book();
    ScreenStateManager::instance().notify_changed(this);
}

void TradeJournalScreen::set_ledger(Ledger ledger) {
    if (ledger == ledger_)
        return;
    trades_->flush();
    ledger_ = ledger;
    account_.clear(); // the other book has other accounts
    TradeJournalService::instance().request(ledger_);
    filters_changed();
}

void TradeJournalScreen::set_period(Period period) {
    filter_.period = period;
    if (period == Period::Custom)
        take_range();
    filters_changed();
}

void TradeJournalScreen::take_range() {
    filter_.from = std::min(from_->date(), to_->date());
    filter_.to = std::max(from_->date(), to_->date());
}

void TradeJournalScreen::set_text(const QString& text) {
    text_timer_.stop();
    if (filter_.text == text.simplified())
        return;
    filter_.text = text.simplified();
    filters_changed();
}

void TradeJournalScreen::clear_filters() {
    account_.clear();
    group_.reset();
    filter_.text.clear();
    bar_->set_command_text({});
    set_period(Period::All);
}

void TradeJournalScreen::fill_account_menu() {
    account_menu_->clear();
    const auto add = [this](const QString& name, const QString& id) {
        QAction* action = account_menu_->addAction(name);
        action->setCheckable(true);
        action->setChecked(id == account_);
        connect(action, &QAction::triggered, this, [this, id]() {
            account_ = id;
            filters_changed();
        });
    };
    add(tr("All accounts"), {});
    account_menu_->addSeparator();
    const auto names = account_names();
    QMap<QString, QString> sorted;
    for (auto it = names.cbegin(); it != names.cend(); ++it)
        sorted.insert(it.value() + QLatin1Char('\n') + it.key(), it.key());
    for (auto it = sorted.cbegin(); it != sorted.cend(); ++it)
        add(names.value(it.value()), it.value());
}

void TradeJournalScreen::fill_currency_menu() {
    currency_menu_->clear();
    if (!book_)
        return;
    for (const QString& code : currencies(of_account(book_->trades))) {
        QAction* action = currency_menu_->addAction(code);
        action->setCheckable(true);
        action->setChecked(code == shown_currency_);
        connect(action, &QAction::triggered, this, [this, code]() {
            currency_ = code;
            filters_changed();
        });
    }
}

// ── What the user adds and takes out ─────────────────────────────────────────

void TradeJournalScreen::fill_import_menu() {
    import_menu_->clear();
    connect(import_menu_->addAction(tr("Trade history of a broker (CSV, Excel)…")), &QAction::triggered, this,
            &TradeJournalScreen::run_import);
    connect(import_menu_->addAction(tr("One execution by hand…")), &QAction::triggered, this, [this]() {
        Fill draft;
        draft.account_id = account_.startsWith(QLatin1String("paper:")) ? QString() : account_;
        draft.account_name = account_names().value(draft.account_id);
        enter_fill(draft, false,
                   tr("An execution the terminal cannot know of: from a broker without a list of executions, a bonus "
                      "issue, a transfer."));
    });
    const auto imports = TradeJournalService::instance().imports();
    if (imports.isEmpty())
        return;
    import_menu_->addSeparator();
    QMenu* back = import_menu_->addMenu(tr("Take an import back"));
    for (const auto& import : imports) {
        QAction* action = back->addAction(tr("%1 · %2 · %3 executions")
                                              .arg(fmt::date_time(import.at_ms / 1000), import.account_name)
                                              .arg(import.fills));
        action->setProperty(core::agent::kAgentRiskProperty, "delete");
        const QString source = import.source;
        const int fills = import.fills;
        connect(action, &QAction::triggered, this, [this, source, fills]() {
            if (QMessageBox::question(this, tr("Take an import back"),
                                      tr("Remove the %1 executions of this import? Your notes are kept and come back "
                                         "if you import them again.")
                                          .arg(fills)) == QMessageBox::Yes)
                take_back(source);
        });
    }
}

void TradeJournalScreen::run_import() {
    JournalImportDialog dialog(this);
    if (dialog.exec() != QDialog::Accepted)
        return;
    set_ledger(Ledger::Live);
    clear_filters();
    const QString source = dialog.source();
    status_->show_notice(
        tr("%1 executions imported").arg(dialog.imported()), tr("UNDO"), [this, source]() { take_back(source); }, 15000,
        StatusBar::Tone::Ok);
}

void TradeJournalScreen::take_back(const QString& source) {
    const auto removed = TradeJournalService::instance().remove_import(source);
    if (removed.is_err())
        status_->show_notice(tr("The import could not be taken back: %1").arg(QString::fromStdString(removed.error())),
                             {}, {}, 12000, StatusBar::Tone::Danger);
    else
        status_->show_notice(tr("The import was taken back"));
}

void TradeJournalScreen::enter_fill(const Fill& draft, bool fixed, const QString& about) {
    JournalFillDialog dialog(draft, fixed, about, this);
    if (dialog.exec() == QDialog::Accepted)
        status_->show_notice(tr("Execution added"));
}

void TradeJournalScreen::export_table(bool of_trades) {
    JournalTable table;
    if (of_trades) {
        table = trades_table(shown_);
    } else {
        QSet<int> used; // a fill can belong to two trades
        for (const Trade& t : std::as_const(shown_)) {
            for (const Leg& leg : t.legs)
                used.insert(leg.fill);
        }
        QList<int> order = used.values();
        std::sort(order.begin(), order.end());
        QVector<Fill> fills;
        QVector<FillCost> costs;
        for (const int i : std::as_const(order)) {
            fills.append(book_->fills.at(i));
            costs.append(book_->costs.at(i));
        }
        table = fills_table(fills, costs);
    }
    if (table.rows.isEmpty()) {
        status_->show_notice(tr("There is nothing to export here"), {}, {}, 7000, StatusBar::Tone::Warn);
        return;
    }
    if (ui::ChartExport::save_csv(table.headers, table.rows,
                                  of_trades ? QStringLiteral("journal_trades") : QStringLiteral("journal_executions"),
                                  this))
        status_->show_notice(tr("%1 rows written").arg(table.rows.size()), {}, {}, 7000, StatusBar::Tone::Ok);
}

void TradeJournalScreen::open_symbol(const QString& screen, const QString& symbol, const QString& exchange) {
    QVariantMap where{{QStringLiteral("screen_id"), screen}, {QStringLiteral("symbol"), symbol}};
    if (screen == QLatin1String("crypto_trading")) {
        where.insert(QStringLiteral("asset_class"), QStringLiteral("crypto"));
    } else if (screen == QLatin1String("equity_trading")) {
        where.insert(QStringLiteral("exchange"), exchange);
    } else { // these know shares by their Yahoo names
        where.insert(QStringLiteral("symbol"), equity::research_ticker_for(symbol, exchange));
    }
    EventBus::instance().publish(QStringLiteral("nav.open_symbol"), where);
}

// ── State, sections, language ────────────────────────────────────────────────

void TradeJournalScreen::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange) {
        retranslate();
        show_book();
    }
    QWidget::changeEvent(event);
}

void TradeJournalScreen::flush_pending_state() {
    trades_->flush();
}

QVariantMap TradeJournalScreen::save_state() const {
    return {{QStringLiteral("ledger"), ledger_ == Ledger::Live ? QStringLiteral("live") : QStringLiteral("paper")},
            {QStringLiteral("account"), account_},
            {QStringLiteral("currency"), currency_},
            {QStringLiteral("period"), QString::fromLatin1(chip_of(filter_.period).key)},
            {QStringLiteral("from"), filter_.from.toString(Qt::ISODate)},
            {QStringLiteral("to"), filter_.to.toString(Qt::ISODate)},
            {QStringLiteral("text"), filter_.text},
            {QStringLiteral("tab"), tab_keys().at(tabs_->currentIndex())},
            {QStringLiteral("grouping"), static_cast<int>(reports_->grouping())},
            {QStringLiteral("execution_by"), static_cast<int>(execution_->grouping())},
            {QStringLiteral("selected"), trades_->selected()}};
}

void TradeJournalScreen::restore_state(const QVariantMap& state) {
    const auto text = [&state](const char* key) { return state.value(QLatin1String(key)).toString(); };
    ledger_ = text("ledger") == QLatin1String("paper") ? Ledger::Paper : Ledger::Live;
    account_ = text("account");
    currency_ = text("currency");
    for (const PeriodChip& c : kPeriods) {
        if (text("period") == QLatin1String(c.key))
            filter_.period = c.period;
    }
    {
        const QSignalBlocker quiet_from(from_);
        const QSignalBlocker quiet_to(to_);
        if (const QDate from = QDate::fromString(text("from"), Qt::ISODate); from.isValid())
            from_->setDate(from);
        if (const QDate to = QDate::fromString(text("to"), Qt::ISODate); to.isValid())
            to_->setDate(to);
        take_range();
    }
    filter_.text = text("text");
    bar_->set_command_text(filter_.text);
    reports_->set_grouping(static_cast<GroupBy>(state.value(QStringLiteral("grouping")).toInt()));
    execution_->set_grouping(static_cast<ExecutionBy>(state.value(QStringLiteral("execution_by")).toInt()));
    tabs_->setCurrentIndex(std::max(0, static_cast<int>(tab_keys().indexOf(text("tab")))));
    trades_->select(text("selected"));
    show_book();
    stale_ = true;
    bring_up_to_date();
}

bool TradeJournalScreen::open_section(const QString& section, const QString& focus) {
    QString key = section.trimmed().toLower();
    if (key.startsWith(QLatin1String("tab:")))
        key = key.mid(4);
    if (!focus.trimmed().isEmpty()) {
        bar_->set_command_text(focus.trimmed());
        set_text(focus);
    }
    if (key.isEmpty())
        return true;
    if (key == QLatin1String("import")) {
        QTimer::singleShot(0, this, &TradeJournalScreen::run_import);
        return true;
    }
    const int tab = static_cast<int>(tab_keys().indexOf(key));
    if (tab < 0)
        return false;
    tabs_->setCurrentIndex(tab);
    return true;
}

// ── Search box rows (core/command/CommandRegistry.h; screens/common/CommandRows.h) ──
namespace {

QList<command::CommandItem> tj_command_rows() {
    namespace rows = command_rows;
    const QString where = TradeJournalScreen::tr("Trade Journal");
    const auto row = [&where](const char* section, const QString& title, const QStringList& keywords) {
        return rows::section(QStringLiteral("trade_journal"), QString::fromLatin1(section), title, keywords, where);
    };
    return {
        row("trades", TradeJournalScreen::tr("My trades and notes"),
            {QStringLiteral("journal"), QStringLiteral("executions"), QStringLiteral("fills"),
             QStringLiteral("trade notes"), QStringLiteral("tradebook"), QStringLiteral("setups")}),
        row("calendar", TradeJournalScreen::tr("Result of each day"),
            {QStringLiteral("p&l calendar"), QStringLiteral("daily p&l"), QStringLiteral("trading calendar")}),
        row("reports", TradeJournalScreen::tr("Results by setup, symbol, weekday"),
            {QStringLiteral("win rate"), QStringLiteral("expectancy"), QStringLiteral("profit factor"),
             QStringLiteral("statistics"), QStringLiteral("charges"), QStringLiteral("stt"),
             QStringLiteral("brokerage")}),
        row("execution", TradeJournalScreen::tr("Slippage of my orders"),
            {QStringLiteral("slippage"), QStringLiteral("execution quality"), QStringLiteral("arrival price")}),
        row("curve", TradeJournalScreen::tr("Running result and drawdown"),
            {QStringLiteral("equity curve"), QStringLiteral("drawdown")}),
        row("import", TradeJournalScreen::tr("Import a broker's trade history"),
            {QStringLiteral("tradebook csv"), QStringLiteral("console"), QStringLiteral("import trades")}),
    };
}

void tj_install_commands() {
    command_rows::install(QStringLiteral("trade_journal"), &tj_command_rows);
}

} // namespace

Q_COREAPP_STARTUP_FUNCTION(tj_install_commands)

} // namespace fincept::screens
