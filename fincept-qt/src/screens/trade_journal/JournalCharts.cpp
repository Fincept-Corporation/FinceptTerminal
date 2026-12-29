// src/screens/trade_journal/JournalCharts.cpp
#include "screens/trade_journal/JournalCharts.h"

#include "screens/trade_journal/JournalKit.h"
#include "ui/charts/BarChart.h"
#include "ui/charts/HeatmapGrid.h"
#include "ui/charts/TimeSeriesChart.h"
#include "ui/formatting/DateFormat.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/widgets/EmptyState.h"
#include "ui/widgets/KeySortProxy.h"
#include "ui/widgets/PanelHeader.h"

#include <QAbstractItemModel>
#include <QComboBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLocale>
#include <QPushButton>
#include <QSplitter>
#include <QStackedWidget>
#include <QTableView>
#include <QVBoxLayout>

#include <algorithm>
#include <initializer_list>
#include <utility>

namespace fincept::screens {

using namespace journal_kit;
using namespace services::journal;
namespace fmt = fincept::ui::formatting;

namespace {

constexpr int kBars = 26; // more names than this cannot be read below a chart

QVBoxLayout* page_layout(QWidget* page) {
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(6, 6, 6, 6);
    layout->setSpacing(6);
    return layout;
}

} // namespace

// ── Calendar ─────────────────────────────────────────────────────────────────

JournalCalendarView::JournalCalendarView(QWidget* parent) : QWidget(parent) {
    const Panel panel = make_panel(this);
    header_ = panel.header;
    total_ = make_label("tjValue", panel.frame);
    total_->setWordWrap(false);
    back_ = make_button(QString(QChar(0x2039)), {}, panel.frame);
    now_ = make_button({}, {}, panel.frame);
    forward_ = make_button(QString(QChar(0x203A)), {}, panel.frame);
    for (QWidget* w : std::initializer_list<QWidget*>{total_, back_, now_, forward_})
        header_->add_control(w);
    connect(back_, &QPushButton::clicked, this, [this]() { set_month(month_.addMonths(-1)); });
    connect(forward_, &QPushButton::clicked, this, [this]() { set_month(month_.addMonths(1)); });
    connect(now_, &QPushButton::clicked, this, [this]() { set_month(today_); });

    auto* names = new QHBoxLayout;
    names->setContentsMargins(8, 6, 8, 0);
    names->setSpacing(0);
    for (QLabel*& label : weekdays_) {
        label = make_label("tjKey", panel.frame);
        label->setAlignment(Qt::AlignCenter);
        names->addWidget(label, 1);
    }
    panel.body->addLayout(names);
    grid_ = new ui::HeatmapGrid(panel.frame);
    grid_->setContentsMargins(8, 0, 8, 8);
    grid_->set_columns(7);
    grid_->set_min_cell_size({60, 52});
    connect(grid_, &ui::HeatmapGrid::item_clicked, this, [this](const QString& id) {
        if (const QDate day = QDate::fromString(id, Qt::ISODate); days_.contains(day))
            emit day_chosen(day);
    });
    grid_->set_tooltip_provider([this](const ui::TreemapItem& item) -> QString {
        const QDate day = QDate::fromString(item.id, Qt::ISODate);
        const auto it = days_.constFind(day);
        if (it == days_.cend())
            return {};
        return tr("%1<br><b>%2</b><br>Trades closed: %3, won: %4<br>Click to see them")
            .arg(fmt::calendar_date(day), result_text(it->net, currency_).toHtmlEscaped())
            .arg(it->trades)
            .arg(it->wins);
    });
    panel.body->addWidget(grid_, 1);
    page_layout(this)->addWidget(panel.frame);
    retranslate();
}

void JournalCalendarView::show_trades(const QVector<Trade>& trades, const QString& currency, const QDate& today) {
    days_ = by_day(trades);
    currency_ = currency;
    today_ = today;
    if (!month_.isValid())
        month_ = QDate(today.year(), today.month(), 1);
    draw();
}

void JournalCalendarView::set_month(const QDate& any_day) {
    if (!any_day.isValid())
        return;
    month_ = QDate(any_day.year(), any_day.month(), 1);
    draw();
}

void JournalCalendarView::draw() {
    if (!month_.isValid())
        return;
    header_->set_title(QLocale().toString(month_, QStringLiteral("MMMM yyyy")));
    QVector<ui::TreemapItem> cells;
    for (int blank = 1; blank < month_.dayOfWeek(); ++blank)
        cells.append({{}, {}, {}, {}, 1, kNoValue});
    DayResult sum;
    int won_days = 0;
    int traded_days = 0;
    double largest = 0;
    for (QDate day = month_; day.month() == month_.month(); day = day.addDays(1)) {
        const auto it = days_.constFind(day);
        ui::TreemapItem cell{day.toString(Qt::ISODate), QString::number(day.day()), {}, {}, 1, kNoValue};
        if (it != days_.cend()) {
            cell.sublabel = tr("trades: %1").arg(it->trades);
            cell.value = it->net;
            largest = std::max(largest, std::abs(it->net));
            sum.net += it->net;
            sum.trades += it->trades;
            ++traded_days;
            won_days += it->net > 0 ? 1 : 0;
        }
        cells.append(cell);
    }
    grid_->set_color_clamp(largest > 0 ? largest : 1);
    grid_->set_value_formatter( // it takes values for percentages otherwise
        [currency = currency_](double v) { return fmt::signed_money(v, currency, fmt::Compact::FromSettings); });
    grid_->set_items(cells);
    total_->setText(traded_days == 0 ? tr("no trade closed")
                                     : tr("%1 · %2 trades · %3 of %4 days won")
                                           .arg(result_text(sum.net, currency_))
                                           .arg(sum.trades)
                                           .arg(won_days)
                                           .arg(traded_days));
    set_tone(total_, traded_days == 0 ? Tone::Dim : tone_of(sum.net));
}

void JournalCalendarView::retranslate() {
    back_->setToolTip(tr("The month before"));
    back_->setAccessibleName(tr("Previous month"));
    forward_->setToolTip(tr("The month after"));
    forward_->setAccessibleName(tr("Next month"));
    now_->setText(tr("THIS MONTH"));
    grid_->setAccessibleName(tr("Result of each day"));
    for (int i = 0; i < 7; ++i)
        weekdays_[i]->setText(QLocale().standaloneDayName(i + 1, QLocale::ShortFormat).toUpper());
    draw();
}

// ── Breakdowns ───────────────────────────────────────────────────────────────

namespace {

/// `ways`: what the choice offers; its texts come with retranslate(). `rows`: the table's model.
JournalBreakdown make_breakdown(QWidget* parent, std::initializer_list<int> ways, QAbstractItemModel* rows,
                                const QString& export_name, const QVector<int>& widths) {
    const Panel panel = make_panel(parent);
    JournalBreakdown v;
    v.frame = panel.frame;
    v.header = panel.header;
    v.by = new QComboBox(panel.frame);
    v.by->setObjectName(QStringLiteral("tjField"));
    for (const int way : ways)
        v.by->addItem(QString(), way);
    v.header->add_control(v.by);
    auto* splitter = new QSplitter(Qt::Vertical, panel.frame);
    splitter->setObjectName(QStringLiteral("tjSplitter"));
    splitter->setChildrenCollapsible(false);
    v.bars = new ui::BarChart(splitter);
    v.bars->set_signed_colors(true);
    v.bars->set_show_values(true);
    splitter->addWidget(v.bars);
    v.table = make_table(splitter, rows, export_name, widths);
    v.table->horizontalHeader()->setSortIndicator(-1, Qt::AscendingOrder); // in the order of the groups
    splitter->addWidget(v.table);
    splitter->setStretchFactor(0, 1);
    splitter->setStretchFactor(1, 1);
    panel.body->addWidget(splitter, 1);
    v.note = make_label("tjNote", panel.frame);
    v.note->setContentsMargins(10, 0, 10, 6);
    panel.body->addWidget(v.note);
    return v;
}

/// A bar for each group. Of more than can be read below a chart: the best and the worst when they stand
/// in the order of their results (`by_result`), else the last. Says so, or nothing when all are there.
QString draw_bars(JournalBreakdown& v, QStringList names, QStringList keys, QVector<double> values, bool by_result,
                  const QString& currency, const QString& series) {
    const qsizetype all = values.size();
    if (all > kBars) {
        const qsizetype from = by_result ? kBars / 2 : 0;
        names.remove(from, all - kBars);
        keys.remove(from, all - kBars);
        values.remove(from, all - kBars);
    }
    v.bar_keys = keys;
    v.bars->set_value_formatter([currency](double x) { return fmt::axis_money(x, currency); });
    v.bars->set_data(names, values, series);
    if (all <= kBars)
        return {};
    return by_result ? JournalText::tr("The chart shows the %1 best and the %1 worst of %2.").arg(kBars / 2).arg(all)
                     : JournalText::tr("The chart shows the last %1 of %2.").arg(kBars).arg(all);
}

} // namespace

// ── Reports ──────────────────────────────────────────────────────────────────

namespace {
enum GroupColumn {
    kGroup,
    kTrades,
    kWinRate,
    kGroupNet,
    kGroupGross,
    kGroupCharges,
    kAverageWin,
    kAverageLoss,
    kExpectancy,
    kFactor,
    kAverageR,
    kAverageHeld,
    kGroupColumns
};
} // namespace

JournalReportsView::JournalReportsView(QWidget* parent) : QWidget(parent) {
    groups_.set_key([](const Group& g) { return QStringLiteral("k") + g.key; });
    groups_.set_cell([this](const Group& g, int column, int role) { return cell(g, column, role); });
    groups_.set_headers(QStringList(kGroupColumns, QString()));
    sorted_ = new ui::KeySortProxy(this);
    sorted_->setSourceModel(&groups_);
    sorted_->setSortRole(ui::LiveTableModel<Group>::SortRole);
    view_ = make_breakdown(this,
                           {int(GroupBy::Setup), int(GroupBy::Symbol), int(GroupBy::Side), int(GroupBy::Weekday),
                            int(GroupBy::Hour), int(GroupBy::Product), int(GroupBy::Account), int(GroupBy::Month)},
                           sorted_, QStringLiteral("journal_report"), {30, 9, 10, 13, 13, 14, 14, 14, 15, 12, 9, 12});
    page_layout(this)->addWidget(view_.frame);
    connect(view_.by, &QComboBox::currentIndexChanged, this, [this]() {
        draw();
        emit grouping_changed();
    });
    connect(view_.bars, &ui::BarChart::bar_clicked, this, [this](int, int category) {
        if (category >= 0 && category < view_.bar_keys.size())
            emit group_chosen(grouping(), QString(view_.bar_keys.at(category)));
    });
    connect(view_.table, &QTableView::doubleClicked, this, [this](const QModelIndex& index) {
        if (const Group* g = groups_.row_at(sorted_->mapToSource(index)))
            emit group_chosen(grouping(), QString(g->key));
    });
    retranslate();
}

GroupBy JournalReportsView::grouping() const {
    return static_cast<GroupBy>(view_.by->currentData().toInt());
}

void JournalReportsView::set_grouping(GroupBy by) {
    view_.by->setCurrentIndex(std::max(0, view_.by->findData(static_cast<int>(by))));
}

void JournalReportsView::show_trades(const QVector<Trade>& trades, const QString& currency,
                                     const QHash<QString, QString>& accounts) {
    trades_ = trades;
    currency_ = currency;
    accounts_ = accounts;
    draw();
}

QVariant JournalReportsView::cell(const Group& g, int column, int role) const {
    const Stats& s = g.stats;
    const bool sort = role == ui::LiveTableModel<Group>::SortRole;
    if (role == Qt::TextAlignmentRole)
        return QVariant::fromValue(
            Qt::Alignment((column == kGroup ? Qt::AlignLeft : Qt::AlignRight) | Qt::AlignVCenter));
    if (role == Qt::ForegroundRole)
        return column == kGroupNet     ? tone_color(tone_of(s.net))
               : column == kExpectancy ? tone_color(tone_of(s.expectancy()))
                                       : QVariant();
    if (role != Qt::DisplayRole && !sort)
        return {};
    const auto amount = [sort](double v, bool sign = true) -> QVariant {
        return sort ? QVariant(v) : QVariant(sign ? fmt::signed_number(v) : fmt::number(v));
    };
    switch (column) {
        case kGroup:
            return sort ? QVariant(g.key) : group_text(grouping(), g.key, accounts_);
        case kTrades:
            return sort ? QVariant(s.trades) : QString::number(s.trades);
        case kWinRate: // a share of a handful of trades is not a rate
            if (sort)
                return s.win_rate();
            return s.few() ? tr("%1 of %2").arg(s.wins).arg(s.trades) : fmt::fraction_pct(s.win_rate(), 0, false);
        case kGroupNet:
            return amount(s.net);
        case kGroupGross:
            return amount(s.gross);
        case kGroupCharges:
            return amount(s.charges, false);
        case kAverageWin:
            return amount(s.average_win());
        case kAverageLoss:
            return amount(s.average_loss());
        case kExpectancy:
            return amount(s.expectancy());
        case kFactor:
            return sort ? QVariant(s.profit_factor()) : s.few() ? dash() : fmt::number(s.profit_factor());
        case kAverageR:
            return amount(s.average_r());
        case kAverageHeld:
            return sort ? QVariant(s.average_held_ms()) : held_text(s.average_held_ms());
        default:
            return {};
    }
}

void JournalReportsView::draw() {
    const GroupBy by = grouping();
    const QVector<Group> groups = group_by(trades_, by);
    view_.header->set_title(tr("RESULT BY %1").arg(group_title(by)));
    view_.header->set_badge(QString::number(groups.size()));
    groups_.set_headers({group_title(by).toUpper(), tr("TRADES"), tr("WON"), fmt::header(tr("NET"), currency_),
                         fmt::header(tr("GROSS"), currency_), fmt::header(tr("CHARGES"), currency_),
                         fmt::header(tr("AVG WIN"), currency_), fmt::header(tr("AVG LOSS"), currency_),
                         fmt::header(tr("PER TRADE"), currency_), tr("P. FACTOR"), tr("AVG R"), tr("AVG HELD")});
    groups_.clear(); // the same key means something else in another breakdown
    groups_.upsert(groups);

    QStringList names;
    QStringList keys;
    QVector<double> values;
    for (const Group& g : groups) {
        names << group_text(by, g.key, accounts_);
        keys << g.key;
        values << g.stats.net;
    }
    const bool by_time = by == GroupBy::Weekday || by == GroupBy::Hour || by == GroupBy::Month;
    QStringList notes{draw_bars(view_, names, keys, values, !by_time, currency_, tr("Net result"))};
    if (std::any_of(groups.cbegin(), groups.cend(), [](const Group& g) { return g.stats.few(); }))
        notes << tr("Groups of fewer than %1 trades say more about luck than about you.").arg(kFewTrades);
    notes << tr("Click a bar or double-click a row to see its trades.");
    view_.note->setText(notes.join(QLatin1Char(' ')).simplified());
}

void JournalReportsView::retranslate() {
    view_.by->setAccessibleName(tr("Break the results down by"));
    view_.table->setAccessibleName(tr("Breakdown of the results"));
    view_.bars->setAccessibleName(tr("Net result by group"));
    for (int i = 0; i < view_.by->count(); ++i)
        view_.by->setItemText(i, group_title(static_cast<GroupBy>(view_.by->itemData(i).toInt())));
    draw();
}

// ── Execution ────────────────────────────────────────────────────────────────

namespace {
enum ExecutionColumn {
    kPart,
    kExecutions,
    kOrders,
    kSlipMoney,
    kSlipBasis,
    kSlipPerOrder,
    kSlipWorst,
    kExecutionColumns
};
} // namespace

JournalExecutionView::JournalExecutionView(QWidget* parent) : QWidget(parent) {
    groups_.set_key([](const ExecutionGroup& g) { return QStringLiteral("k") + g.key; });
    groups_.set_cell([this](const ExecutionGroup& g, int column, int role) { return cell(g, column, role); });
    groups_.set_headers(QStringList(kExecutionColumns, QString()));
    sorted_ = new ui::KeySortProxy(this);
    sorted_->setSourceModel(&groups_);
    sorted_->setSortRole(ui::LiveTableModel<ExecutionGroup>::SortRole);
    pages_ = new QStackedWidget(this);
    view_ = make_breakdown(pages_, {int(ExecutionBy::Kind), int(ExecutionBy::Symbol), int(ExecutionBy::Hour)}, sorted_,
                           QStringLiteral("journal_execution"), {30, 14, 10, 14, 15, 16, 18});
    view_.bars->set_show_values(false); // below the zero line they would cover the names; the table has them
    total_ = make_label("tjValue", view_.frame);
    total_->setWordWrap(false);
    view_.header->controls_layout()->insertWidget(0, total_);
    nothing_ = new ui::EmptyState(pages_);
    pages_->addWidget(view_.frame);
    pages_->addWidget(nothing_);
    page_layout(this)->addWidget(pages_);
    connect(view_.by, &QComboBox::currentIndexChanged, this, [this]() {
        draw();
        emit grouping_changed();
    });
    retranslate();
}

ExecutionBy JournalExecutionView::grouping() const {
    return static_cast<ExecutionBy>(view_.by->currentData().toInt());
}

void JournalExecutionView::set_grouping(ExecutionBy by) {
    view_.by->setCurrentIndex(std::max(0, view_.by->findData(static_cast<int>(by))));
}

void JournalExecutionView::show_trades(const services::TradeJournalService::BookPtr& book, const QVector<Trade>& trades,
                                       const QString& currency) {
    book_ = book;
    trades_ = trades;
    currency_ = currency;
    draw();
}

QVariant JournalExecutionView::cell(const ExecutionGroup& g, int column, int role) const {
    const ExecutionStats& s = g.stats;
    const bool sort = role == ui::LiveTableModel<ExecutionGroup>::SortRole;
    if (role == Qt::TextAlignmentRole)
        return QVariant::fromValue(
            Qt::Alignment((column == kPart ? Qt::AlignLeft : Qt::AlignRight) | Qt::AlignVCenter));
    if (role == Qt::ForegroundRole)
        return column == kSlipMoney || column == kSlipBasis ? tone_color(tone_of(s.money)) : QVariant();
    if (role != Qt::DisplayRole && !sort)
        return {};
    const auto amount = [sort](double v) { return sort ? QVariant(v) : QVariant(fmt::signed_number(v)); };
    switch (column) {
        case kPart:
            return sort ? QVariant(g.key) : execution_text(grouping(), g.key);
        case kExecutions:
            return sort ? QVariant(s.measured) : QString::number(s.measured);
        case kOrders:
            return sort ? QVariant(s.orders) : QString::number(s.orders);
        case kSlipMoney:
            return amount(s.money);
        case kSlipBasis:
            return sort ? QVariant(s.basis_points()) : fmt::bp(s.basis_points(), 1);
        case kSlipPerOrder:
            return amount(s.per_order());
        case kSlipWorst:
            return amount(s.worst);
        default:
            return {};
    }
}

void JournalExecutionView::draw() {
    const ExecutionBy by = grouping();
    ExecutionStats all;
    QVector<ExecutionGroup> groups;
    if (book_) {
        all = execution_statistics(trades_, book_->fills, book_->slips);
        groups = execution_by(trades_, book_->fills, book_->slips, by);
    }
    pages_->setCurrentWidget(all.measured > 0 ? static_cast<QWidget*>(view_.frame) : nothing_);
    if (all.measured == 0) {
        nothing_->apply(ui::EmptyState::no_data_spec(tr("No execution to measure"),
                                                     all.waited > 0
                                                         ? tr("The orders sent from here waited for their price.")
                                                         : tr("Only orders sent from this terminal can be measured.")));
        return;
    }
    view_.header->set_title(tr("SLIPPAGE BY %1").arg(execution_title(by)));
    view_.header->set_badge(QString::number(groups.size()));
    total_->setText(tr("%1 · %2 · orders: %3")
                        .arg(result_text(all.money, currency_), fmt::bp(all.basis_points(), 1))
                        .arg(all.orders));
    set_tone(total_, tone_of(all.money));
    groups_.set_headers({execution_title(by).toUpper(), tr("EXECUTIONS"), tr("ORDERS"),
                         fmt::header(tr("SLIPPAGE"), currency_), tr("OF THE VALUE"),
                         fmt::header(tr("PER ORDER"), currency_), fmt::header(tr("WORST ORDER"), currency_)});
    groups_.clear(); // the same key means something else in another breakdown
    groups_.upsert(groups);
    QStringList names;
    QStringList keys;
    QVector<double> values;
    for (const ExecutionGroup& g : std::as_const(groups)) {
        names << execution_text(by, g.key);
        keys << g.key;
        values << g.stats.money;
    }
    QStringList notes{
        draw_bars(view_, names, keys, values, by == ExecutionBy::Symbol, currency_, tr("Slippage")),
        tr("Measured on %1 of %2 executions: those of orders sent from this terminal, against the market's last "
           "price at that moment. What was lost is negative.")
            .arg(all.measured)
            .arg(all.executions)};
    if (all.waited > 0)
        notes
            << tr("Stops and orders for the next session waited for their price and are left out: %1.").arg(all.waited);
    if (all.orders < kFewTrades)
        notes << tr("Fewer than %1 orders say more about chance than about your broker.").arg(kFewTrades);
    if (by == ExecutionBy::Kind && keys.contains(QStringLiteral("limit")))
        notes << tr("Limit orders look better than they are: those that were never filled are missing.");
    view_.note->setText(notes.join(QLatin1Char(' ')).simplified());
}

void JournalExecutionView::retranslate() {
    view_.by->setAccessibleName(tr("Break the slippage down by"));
    view_.table->setAccessibleName(tr("Breakdown of the slippage"));
    view_.bars->setAccessibleName(tr("Slippage by group"));
    for (int i = 0; i < view_.by->count(); ++i)
        view_.by->setItemText(i, execution_title(static_cast<ExecutionBy>(view_.by->itemData(i).toInt())));
    draw();
}

// ── Curve ────────────────────────────────────────────────────────────────────

JournalCurveView::JournalCurveView(QWidget* parent) : QWidget(parent) {
    const Panel panel = make_panel(this);
    header_ = panel.header;
    chart_ = new ui::TimeSeriesChart(panel.frame);
    drawdown_pane_ = chart_->add_pane(0.35);
    chart_->set_range_presets({QStringLiteral("1M"), QStringLiteral("3M"), QStringLiteral("YTD"), QStringLiteral("1Y"),
                               QStringLiteral("ALL")});
    chart_->set_export_name(QStringLiteral("journal_result"));
    panel.body->addWidget(chart_, 1);
    page_layout(this)->addWidget(panel.frame);
    retranslate();
}

void JournalCurveView::show_trades(const QVector<Trade>& trades, const QString& currency) {
    const QVector<CurvePoint> points = curve(trades);
    QVector<QPointF> net;
    QVector<QPointF> gross;
    QVector<QPointF> drawdown;
    if (!points.isEmpty()) { // it starts at nothing, just before the first trade was closed
        const double start = double(points.first().time_ms) - 1;
        net.append({start, 0});
        gross.append({start, 0});
        drawdown.append({start, 0});
    }
    for (const CurvePoint& p : points) {
        net.append({double(p.time_ms), p.net});
        gross.append({double(p.time_ms), p.gross});
        drawdown.append({double(p.time_ms), p.drawdown});
    }
    chart_->clear();
    const auto money = [currency](double v) { return fmt::axis_money(v, currency); };
    const auto exact = [currency](double v) { return result_text(v, currency); };
    using Style = ui::TimeSeriesChart::Style;
    using Role = ui::TimeSeriesChart::ColorRole;
    chart_->add_series(
        {.name = tr("Net result"), .points = net, .style = Style::Baseline, .baseline = 0.0, .formatter = exact});
    chart_->add_series({.name = tr("Before charges"),
                        .points = gross,
                        .style = Style::Line,
                        .color = Role::Muted,
                        .dashed = true,
                        .formatter = exact});
    chart_->add_series({.name = tr("Below the highest point"),
                        .points = drawdown,
                        .style = Style::Area,
                        .pane = drawdown_pane_,
                        .color = Role::Negative,
                        .baseline = 0.0,
                        .formatter = exact});
    chart_->set_value_formatter(ui::TimeSeriesChart::Axis::Left, money);
    chart_->set_value_formatter(ui::TimeSeriesChart::Axis::Left, money, drawdown_pane_);
    chart_->set_state(points.isEmpty() ? ui::ChartState::Empty : ui::ChartState::Ready,
                      points.isEmpty() ? tr("No trade was closed in this period.") : QString());
    header_->set_badge(QString::number(points.size()));
}

void JournalCurveView::retranslate() {
    header_->set_title(tr("RUNNING RESULT"));
    chart_->setAccessibleName(tr("Running result and drawdown"));
}

} // namespace fincept::screens
