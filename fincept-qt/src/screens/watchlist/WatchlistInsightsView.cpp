#include "screens/watchlist/WatchlistInsightsView.h"

#include "core/instrument/QuoteMeaning.h"
#include "core/instrument/VenueSymbols.h"
#include "ui/charts/RangeRows.h"
#include "ui/charts/ScatterChart.h"
#include "ui/charts/TimeSeriesChart.h"
#include "ui/formatting/DateFormat.h"
#include "ui/formatting/FormatWidgets.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/InsightList.h"
#include "ui/widgets/KpiStrip.h"
#include "ui/widgets/PanelHeader.h"
#include "ui/widgets/StatTile.h"

#include <QDateTime>
#include <QEvent>
#include <QFontMetricsF>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QResizeEvent>
#include <QScrollArea>
#include <QTimeZone>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::screens {

namespace fmt = fincept::ui::formatting;
namespace an = fincept::services::analytics;

namespace {

constexpr int kWivRoomy = 1180;  ///< from this width on the rows carry company names and a second figure
constexpr double kWivWidest = 6; ///< normal days at the ends of the moves' axis

QString wiv_sheet() {
    return QStringLiteral("#wivRoot{background:%1;}#wivCard{background:%2;border:1px solid %3;}"
                          "QScrollArea#wivScroll{background:transparent;border:none;}"
                          "QWidget#wivScrollBody{background:transparent;}"
                          "QLabel#wivNote{color:%4;background:transparent;font-size:%5px;}")
        .arg(ui::colors::BG_BASE(), ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM(), ui::colors::TEXT_TERTIARY())
        .arg(ui::fonts::px(-4));
}

QScrollArea* wiv_scroll(QWidget* parent, QWidget* body) {
    auto* scroll = new QScrollArea(parent);
    scroll->setObjectName(QStringLiteral("wivScroll"));
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    body->setObjectName(QStringLiteral("wivScrollBody"));
    scroll->setWidget(body);
    return scroll;
}

/// How many rows fit at their normal height. A longer list would push the axis they share out of sight; the
/// largest come first, and the table has them all.
int wiv_fitting(const ui::RangeRows* rows) {
    const double row = std::max(22.0, std::ceil(QFontMetricsF(ui::chart_style::font(-2)).height() + 8));
    const double around = rows->minimumSizeHint().height() - row * std::max(1, static_cast<int>(rows->rows().size()));
    return std::max(2, static_cast<int>((rows->height() - around) / row));
}

/// Everything the correlations depend on: the bars, and which sessions are still running.
size_t wiv_key(const QVector<an::ListMember>& members) {
    size_t key = 0;
    for (const an::ListMember& m : members) {
        const bool running = m.quoted && m.quote.market_state == QLatin1String("REGULAR");
        key = qHashMulti(key, m.symbol, m.bars.size(), running ? m.quote.market_date : QString());
        if (!m.bars.isEmpty())
            key = qHashMulti(key, m.bars.first().timestamp, m.bars.first().close, m.bars.last().timestamp,
                             m.bars.last().close);
    }
    return key;
}

/// A yield's move is told in basis points: a percent of a percentage says nothing.
QString wiv_move(const an::ListMember& m) {
    return core::instrument::is_yield(m.symbol) ? fmt::bp(m.quote.change * 100) : fmt::pct(m.quote.change_pct);
}

} // namespace

WatchlistInsightsView::WatchlistInsightsView(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("wivRoot"));
    setAttribute(Qt::WA_StyledBackground, true);
    setStyleSheet(wiv_sheet()); // the only sheet, before any child exists

    // A low window scrolls: a card squeezed to nothing would be a card gone missing.
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    auto* page = new QWidget;
    outer->addWidget(wiv_scroll(this, page));
    auto* root = new QVBoxLayout(page);
    root->setContentsMargins(4, 4, 4, 4);
    root->setSpacing(4);

    tiles_ = new ui::KpiStrip(page);
    for (const char* key : {"median", "leader", "unusual", "furthest", "average", "independent"})
        tiles_->add_tile(QString::fromLatin1(key), QString());
    root->addWidget(tiles_);

    const auto card = [page](ui::PanelHeader** header, QVBoxLayout** inner) {
        auto* frame = new QFrame(page);
        frame->setObjectName(QStringLiteral("wivCard"));
        auto* v = new QVBoxLayout(frame);
        v->setContentsMargins(1, 1, 1, 1);
        v->setSpacing(0);
        *header = new ui::PanelHeader(QString(), frame);
        (*header)->badge_label()->setMinimumWidth(1); // a long note is cut before it widens the page
        v->addWidget(*header);
        *inner = v;
        return frame;
    };
    QVBoxLayout* inner = nullptr;

    auto* upper = new QHBoxLayout;
    upper->setSpacing(4);
    root->addLayout(upper, 5);
    QFrame* map_card = card(&map_header_, &inner);
    map_card->setMinimumHeight(340); // heights are set here: a chart's own wish would make the page scroll
    upper->addWidget(map_card, 3);
    map_ = new ui::ScatterChart(map_card);
    map_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Ignored);
    map_->set_center(0, 0);
    map_->set_color_clamp(3);
    map_->set_max_labels(40);
    const auto points = [](double v) { return fmt::pp(v, 0); };
    map_->set_axis_formatters(points, points);
    map_->setContentsMargins(0, 0, 16, 0); // half of the last tick's label reaches past the plot
    path_note_ = new QLabel(map_header_);
    path_note_->setObjectName(QStringLiteral("wivNote"));
    map_header_->add_control(path_note_);
    inner->addWidget(map_, 1);
    connect(map_, &ui::ScatterChart::point_clicked, this, &WatchlistInsightsView::select);
    connect(map_, &ui::ScatterChart::point_double_clicked, this, &WatchlistInsightsView::symbol_activated);

    auto* side = new QVBoxLayout;
    side->setSpacing(4);
    upper->addLayout(side, 2);
    side->addWidget(card(&readings_header_, &inner), 1);
    auto* said = new QWidget;
    auto* sl = new QVBoxLayout(said);
    sl->setContentsMargins(0, 2, 0, 2);
    readings_ = new ui::InsightList(said);
    sl->addWidget(readings_);
    sl->addStretch(1);
    QScrollArea* reading = wiv_scroll(page, said);
    // Its content must not decide how tall the page is.
    reading->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Ignored);
    inner->addWidget(reading, 1);
    connect(readings_, &ui::InsightList::link_clicked, this, &WatchlistInsightsView::select);

    const auto range_rows = [this](QVBoxLayout* into) {
        auto* rows = new ui::RangeRows;
        rows->set_scale(ui::RangeRows::Scale::Shared);
        rows->setMinimumHeight(110); // the rows follow the room there is, not the other way round
        rows->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Ignored);
        rows->installEventFilter(this);
        into->addWidget(rows, 1);
        connect(rows, &ui::RangeRows::row_clicked, this, &WatchlistInsightsView::select);
        return rows;
    };
    side->addWidget(card(&moves_header_, &inner), 1);
    moves_ = range_rows(inner);
    moves_->set_reference(0);
    moves_->set_value_formatter([](double v) { return fmt::signed_number(v, 0); });
    connect(moves_, &ui::RangeRows::row_double_clicked, this, &WatchlistInsightsView::symbol_activated);

    auto* lower = new QHBoxLayout;
    lower->setSpacing(4);
    root->addLayout(lower, 2);
    QFrame* history_card = card(&history_header_, &inner);
    history_card->setMinimumHeight(190);
    lower->addWidget(history_card, 3);
    history_ = new ui::TimeSeriesChart(history_card);
    history_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Ignored);
    history_->set_show_legend(false);
    history_->set_show_mode_buttons(false);
    history_->set_zoom_enabled(false); // the wheel belongs to the page
    history_->set_transparent_background(true);
    history_->set_utc(true); // points are days, not moments
    history_->set_value_formatter(ui::TimeSeriesChart::Axis::Left, [](double v) { return fmt::number(v, 2); });
    history_->set_time_formatter([](double ms) {
        return fmt::calendar_date(QDateTime::fromMSecsSinceEpoch(static_cast<qint64>(ms), QTimeZone::UTC).date());
    });
    inner->addWidget(history_, 1);

    lower->addWidget(card(&pairs_header_, &inner), 2);
    pairs_ = range_rows(inner);
    pairs_->set_value_formatter([](double v) { return fmt::number(v, 1); });

    fmt::on_format_changed(this, [this]() { render(); });
    retranslate();
}

QString WatchlistInsightsView::why_empty(const QString& otherwise) const {
    return failed_ > 0 ? tr("Not enough prices could be loaded.") : otherwise;
}

void WatchlistInsightsView::set_members(const QVector<an::ListMember>& members, int waiting, int failed) {
    members_ = members;
    waiting_ = waiting;
    failed_ = failed;
    // "RELIANCE" on two exchanges needs its suffix here; alone it does not.
    label_.clear();
    QHash<QString, int> seen;
    for (const an::ListMember& m : members) {
        QString shown = core::instrument::display_symbol(m.symbol);
        if (shown.size() > 14 && m.symbol.startsWith(QLatin1Char('^')))
            shown = m.symbol.mid(1); // "VIX", not "CBOE Volatility Index": this names a dot and a row
        label_.insert(m.symbol, shown.isEmpty() ? m.symbol : shown);
        ++seen[label_.value(m.symbol)];
    }
    for (auto it = label_.begin(); it != label_.end(); ++it) {
        if (seen.value(it.value()) > 1)
            it.value() = it.key();
    }
    state_ = an::list_state(members);
    const size_t key = wiv_key(members);
    if (key != together_key_ || members.isEmpty()) {
        together_ = an::list_together(members);
        together_key_ = key;
    }
    render();
}

void WatchlistInsightsView::set_selected(const QString& symbol) {
    if (selected_ == symbol)
        return;
    selected_ = symbol;
    render_map();
}

void WatchlistInsightsView::select(const QString& symbol) {
    set_selected(symbol);
    emit symbol_selected(symbol);
}

QString WatchlistInsightsView::label(const QString& symbol) const {
    return label_.value(symbol, symbol);
}

QString WatchlistInsightsView::labels(const QStringList& symbols) const {
    QStringList out;
    for (const QString& s : symbols)
        out.append(label(s));
    return out.join(QStringLiteral(", "));
}

void WatchlistInsightsView::render() {
    render_tiles();
    render_map();
    render_moves();
    render_history();
    render_pairs();
    render_readings();
}

void WatchlistInsightsView::render_tiles() {
    using Tone = ui::StatTile::Tone;
    const auto set = [this](const char* key, const QString& value, const QString& sub, Tone tone = Tone::Neutral) {
        ui::StatTile* t = tiles_->tile(QString::fromLatin1(key));
        t->set_value(value.isEmpty() ? fmt::placeholder() : value);
        t->set_sub_label(sub);
        t->set_tone(tone);
    };
    const bool ranked = std::isfinite(state_.median_3m);
    set("median", fmt::pct(state_.median_3m, 1),
        ranked ? tr("1 month: %1").arg(fmt::pct(state_.median_1m, 1)) : QString(),
        !ranked || state_.median_3m == 0 ? Tone::Neutral
        : state_.median_3m > 0           ? Tone::Positive
                                         : Tone::Negative);
    const an::ListName* first = nullptr;
    const an::ListName* furthest = nullptr;
    for (const an::ListName& n : std::as_const(state_.names)) {
        if (std::isfinite(n.ahead_3m) && (!first || n.ahead_3m > first->ahead_3m))
            first = &n;
        if (n.today.known() && (!furthest || std::abs(n.today.times) > std::abs(furthest->today.times)))
            furthest = &n;
    }
    set("leader", first ? label(first->symbol) : QString(),
        first ? tr("%1 ahead").arg(fmt::pp(first->ahead_3m, 1, false)) : QString());
    set("unusual", state_.judged > 0 ? QString::number(state_.unusual) : QString(),
        state_.judged > 0 && std::isfinite(state_.expected) ? tr("average day: %1").arg(fmt::number(state_.expected, 1))
                                                            : QString(),
        state_.busy() ? Tone::Warning : Tone::Neutral);
    set("furthest", furthest ? label(furthest->symbol) : QString(),
        !furthest                  ? QString()
        : furthest->today.move < 0 ? tr("down %1 x normal").arg(fmt::number(-furthest->today.times, 1))
                                   : tr("up %1 x normal").arg(fmt::number(furthest->today.times, 1)));
    const bool related = std::isfinite(together_.average);
    set("average", fmt::number(together_.average, 2),
        std::isfinite(together_.usual) ? tr("past year: %1").arg(fmt::number(together_.usual, 2)) : QString());
    set("independent", related ? fmt::number(together_.independent, 1) : QString(),
        related ? tr("of %1 names").arg(together_.names) : QString());
}

void WatchlistInsightsView::render_map() {
    QString path;
    QVector<ui::ScatterPoint> points;
    int quarter[2][2] = {{0, 0}, {0, 0}}; // [ahead over one month][ahead over three]
    for (int i = 0; i < state_.names.size(); ++i) {
        const an::ListName& n = state_.names.at(i);
        if (n.place == an::ListPlace::None)
            continue;
        ++quarter[n.ahead_1m > 0 ? 1 : 0][n.ahead_3m > 0 ? 1 : 0];
        ui::ScatterPoint p;
        p.id = n.symbol;
        p.label = label(n.symbol);
        p.x = n.ahead_3m;
        p.y = n.ahead_1m;
        p.value = n.today.known() ? n.today.times : 0;
        p.emphasis = n.symbol == selected_;
        // One path at a time: those of a whole list are a ball of wool.
        if (p.emphasis && !n.trail.isEmpty()) {
            p.trail = n.trail;
            path = p.label;
        }
        if (!n.name.isEmpty() && n.name != p.label)
            p.details.append({tr("Name"), n.name});
        p.details.append({tr("Return, 3 months"), fmt::pct(n.three_months, 1)});
        p.details.append({tr("Return, 1 month"), fmt::pct(n.one_month, 1)});
        if (n.today.known())
            p.details.append({tr("Latest move"), wiv_move(members_.at(i))});
        points.append(p);
    }
    map_->set_points(points);
    const auto corner = [](const QString& name, int n) { return QStringLiteral("%1 · %2").arg(name).arg(n); };
    map_->set_quadrants(corner(tr("Improving"), quarter[1][0]), corner(tr("Leading"), quarter[1][1]),
                        corner(tr("Lagging"), quarter[0][0]), corner(tr("Fading"), quarter[0][1]));
    if (points.isEmpty() && waiting_ > 0)
        map_->set_state(ui::PaintedChart::Loading, tr("Loading a year of prices."));
    else
        map_->set_state(points.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready,
                        why_empty(tr("Who is ahead takes at least three names with three months of prices.")));

    QStringList notes;
    QStringList why; // for the tooltip: who is not on the map
    if (!points.isEmpty()) {
        notes.append(QString::number(points.size()));
        fmt::CurrencyMix mix;
        for (const an::ListMember& m : std::as_const(members_))
            mix.add(m.quote.currency);
        if (mix.mixed())
            notes.append(tr("each in its own currency"));
        const int short_history = std::max(0, state_.unplaced - waiting_ - failed_);
        const int gauges = static_cast<int>(state_.names.size()) - state_.placed - state_.unplaced;
        if (short_history + gauges > 0)
            notes.append(tr("not placed: %1").arg(short_history + gauges));
        if (short_history > 0)
            why.append(tr("Less than three months of prices, or none lately: %1").arg(short_history));
        if (gauges > 0)
            why.append(tr("Yields and volatility gauges, which nobody earns a return on: %1").arg(gauges));
        if (failed_ > 0)
            notes.append(tr("without prices: %1").arg(failed_));
        if (waiting_ > 0)
            notes.append(tr("loading: %1").arg(waiting_));
    }
    // The narrow page has room for two; the rest is in the tooltip.
    map_header_->set_badge((roomy_ ? notes : notes.mid(0, 2)).join(QStringLiteral("  ·  ")));
    map_header_->badge_label()->setToolTip((notes + why).join(QLatin1Char('\n')));
    path_note_->setText(path.isEmpty() ? tr("Click a name for its past six weeks")
                                       : tr("Line: %1, the past six weeks").arg(path));
    path_note_->setVisible(roomy_ && !points.isEmpty());
}

void WatchlistInsightsView::render_moves() {
    QVector<int> order;
    for (int i = 0; i < state_.names.size(); ++i) {
        if (state_.names.at(i).today.known())
            order.append(i);
    }
    const auto size = [this](int i) { return std::abs(state_.names.at(i).today.times); };
    std::stable_sort(order.begin(), order.end(), [&size](int a, int b) { return size(a) > size(b); });
    order.resize(std::min(static_cast<int>(order.size()), wiv_fitting(moves_)));

    // One axis for all, in normal days. A crash after a quiet spell can be 20 of them: its dot stays at the
    // end of the axis and the figure next to it says how far out it is.
    const double widest = order.isEmpty() ? 0 : size(order.first());
    const double end = std::clamp(std::ceil(widest), 3.0, kWivWidest);
    const auto inside = [end](double v) { return std::clamp(v, -end, end); };
    QVector<ui::RangeRow> rows;
    for (int i : std::as_const(order)) {
        const an::ListName& n = state_.names.at(i);
        const an::UsualMoves& u = n.usual;
        ui::RangeRow r;
        r.id = n.symbol;
        r.label = label(n.symbol);
        if (roomy_ && n.name != r.label)
            r.sublabel = n.name;
        r.low = inside(u.p05 / u.normal);
        r.high = inside(u.p95 / u.normal);
        r.box_low = inside(u.p25 / u.normal);
        r.box_high = inside(u.p75 / u.normal);
        r.current = inside(n.today.times);
        const bool unusual = std::abs(n.today.times) > an::kOutOfLine;
        r.tone = !unusual           ? ui::RangeRow::Tone::Neutral
                 : n.today.move > 0 ? ui::RangeRow::Tone::Up
                                    : ui::RangeRow::Tone::Down;
        r.value_text = wiv_move(members_.at(i));
        if (roomy_)
            r.note = fmt::number(std::abs(n.today.times), 1);
        r.format = [](double v) { return fmt::signed_number(v, 1); };
        r.details.append({tr("In normal days"), fmt::signed_number(n.today.times, 1)});
        r.details.append({tr("A normal day"), fmt::pct(u.normal, 2, false)});
        if (n.today.place > 0)
            r.details.append(
                {n.today.move < 0 ? tr("Larger falls in the past year") : tr("Larger rises in the past year"),
                 QString::number(n.today.place - 1)});
        rows.append(r);
    }
    moves_->set_headings(tr("Name"), tr("Past year"), tr("Move"), roomy_ ? tr("x normal") : QString());
    moves_->set_axis_range(-end, end);
    moves_->set_rows(rows);
    if (rows.isEmpty() && waiting_ > 0)
        moves_->set_state(ui::PaintedChart::Loading, tr("Loading a year of prices."));
    else
        moves_->set_state(rows.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready,
                          why_empty(tr("Needs a quote and 30 earlier trading days of a name.")));
    moves_header_->set_badge(state_.judged > rows.size() ? tr("%1 of %2").arg(rows.size()).arg(state_.judged)
                             : rows.isEmpty()            ? QString()
                                                         : QString::number(rows.size()));
}

void WatchlistInsightsView::render_history() {
    history_->clear();
    const qsizetype n = together_.past.size();
    if (n < 2) {
        history_header_->set_badge(QString());
        if (waiting_ > 0)
            history_->set_state(ui::ChartState::Loading, tr("Loading a year of prices."));
        else
            history_->set_state(ui::ChartState::Empty,
                                together_.names < 2
                                    ? why_empty(tr("Needs two names that traded on the same days for three months."))
                                    : tr("The past of this figure takes more than three months of prices."));
        return;
    }
    ui::TimeSeriesChart::SeriesSpec line;
    line.name = tr("Average correlation");
    line.xs.reserve(n);
    for (const QDate& d : std::as_const(together_.day))
        line.xs.append(double(QDateTime(d, QTime(0, 0), QTimeZone::UTC).toMSecsSinceEpoch()));
    line.ys = together_.past;
    line.color = ui::ChartColorRole::Accent;
    line.line_width = 1.8;
    history_->add_series(line);
    if (std::isfinite(together_.usual))
        history_->add_hline(together_.usual, tr("Median %1").arg(fmt::number(together_.usual, 2)));
    // From zero on: a curve cut out of its scale would turn every ripple into a wave. The top lies a little
    // above a round figure, whose label then has room.
    const auto [lo, hi] = std::minmax_element(together_.past.cbegin(), together_.past.cend());
    const double top = std::clamp(std::ceil(*hi * 11) / 10, 0.5, 1.0);
    history_->set_y_range(0, ui::TimeSeriesChart::Axis::Left, std::min(0.0, *lo * 1.1), top * 1.06);
    history_->set_state(ui::ChartState::Ready);
    history_header_->set_badge(together_.apart ? tr("a minimum: some markets close hours apart")
                                               : tr("daily moves, 90 days at a time"));
}

void WatchlistInsightsView::render_pairs() {
    QVector<ui::RangeRow> rows;
    double lowest = 0;
    const int fitting = wiv_fitting(pairs_);
    for (const an::ListPair& pair : std::as_const(together_.closest)) {
        if (rows.size() == fitting)
            break;
        ui::RangeRow r;
        r.id = pair.a;
        r.label = QStringLiteral("%1 – %2").arg(label(pair.a), label(pair.b));
        r.low = pair.low;
        r.high = pair.high;
        r.box_low = pair.q1;
        r.box_high = pair.q3;
        r.current = pair.now;
        r.tone = ui::RangeRow::Tone::Accent;
        r.value_text = fmt::number(pair.now, 2);
        r.note = std::isfinite(pair.mid) ? fmt::number(pair.mid, 2) : QString();
        r.format = [](double v) { return fmt::number(v, 2); };
        lowest = std::min({lowest, pair.now, std::isfinite(pair.low) ? pair.low : 0.0});
        rows.append(r);
    }
    pairs_->set_axis_range(lowest < -0.5 ? -1 : lowest < 0 ? -0.5 : 0, 1);
    pairs_->set_rows(rows);
    if (rows.isEmpty() && waiting_ > 0)
        pairs_->set_state(ui::PaintedChart::Loading, tr("Loading a year of prices."));
    else
        pairs_->set_state(rows.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready,
                          why_empty(tr("Needs two names that traded on the same days for three months.")));
    pairs_header_->set_badge(together_.pairs > rows.size()
                                 ? tr("%1 of %2").arg(rows.size()).arg(fmt::number(together_.pairs, 0))
                                 : QString());
}

QString WatchlistInsightsView::sentence(const an::ListFact& f, QString* basis) const {
    using Kind = an::ListFact::Kind;
    switch (f.kind) {
        case Kind::BusyDay:
        case Kind::LivelyDay:
        case Kind::CalmDay:
            *basis = tr("Moves of more than twice a name's own normal day; on an average day of the past year: %1.")
                         .arg(fmt::number(f.a, 1));
            return (f.kind == Kind::BusyDay ? tr("An unusual day for this list. Out of the ordinary: %1 of %2 names.")
                    : f.kind == Kind::LivelyDay
                        ? tr("A livelier day than most. Out of the ordinary: %1 of %2 names.")
                        : tr("An ordinary day for this list. Out of the ordinary: %1 of %2 names."))
                .arg(f.n)
                .arg(f.m);
        case Kind::FurthestOut: {
            QString move = fmt::pct(f.a);
            for (const an::ListMember& m : members_) {
                if (m.symbol == f.names.value(0))
                    move = wiv_move(m);
            }
            *basis = (f.a < 0 ? tr("%1 times its normal day. Larger falls in the past year: %2.")
                              : tr("%1 times its normal day. Larger rises in the past year: %2."))
                         .arg(fmt::number(std::abs(f.b), 1))
                         .arg(f.n);
            return tr("Furthest from its normal day: %1, %2.").arg(labels(f.names), move);
        }
        case Kind::Leaders:
            *basis = tr("Strongest first. Ahead in both: %1 of %2 names.").arg(f.n).arg(f.m);
            return tr("Ahead of the list over three months and over the last one: %1.").arg(labels(f.names));
        case Kind::Fading:
            *basis = tr("Clearly ahead of the median over three months, clearly behind it over the last one.");
            return tr("A strong quarter, a weak month: %1.").arg(labels(f.names));
        case Kind::Improving:
            *basis = tr("Clearly behind the median over three months, clearly ahead of it over the last one.");
            return tr("A weak quarter, a strong month: %1.").arg(labels(f.names));
        case Kind::Spread:
            *basis = together_.apart ? tr("Held in equal risk shares. Rather fewer: markets that close hours apart "
                                          "look less related than they are.")
                                     : tr("Held in equal risk shares, from the daily moves of the last 90 days.");
            return tr("These %1 names spread risk like %2 unrelated ones.").arg(f.n).arg(fmt::number(f.a, 1));
        case Kind::Closer:
            *basis = tr("Average correlation %1, against a median of %2.")
                         .arg(fmt::number(f.a, 2), fmt::number(together_.usual, 2));
            return tr("The names move together more than on %1 of the past year's days.").arg(fmt::pct(f.b, 0, false));
        case Kind::Looser:
            *basis = tr("Average correlation %1, against a median of %2.")
                         .arg(fmt::number(f.a, 2), fmt::number(together_.usual, 2));
            return tr("The names move together less than on %1 of the past year's days.").arg(fmt::pct(f.b, 0, false));
        case Kind::NearlyOne:
            *basis = tr("Pairs with a correlation of 0.8 or more: %1 of %2.").arg(f.n).arg(fmt::number(f.m, 0));
            return tr("Close to one position: %1, correlation %2.").arg(labels(f.names), fmt::number(f.a, 2));
        case Kind::OnItsOwn:
            *basis = tr("Average correlation with the other names: %1.").arg(fmt::number(f.a, 2));
            return tr("Moves most on its own: %1.").arg(labels(f.names));
    }
    return {};
}

void WatchlistInsightsView::render_readings() {
    using Kind = an::ListFact::Kind;
    using Tone = ui::Insight::Tone;
    QVector<ui::Insight> out;
    const QVector<an::ListFact> facts = an::list_facts(state_, together_);
    for (const an::ListFact& f : facts) {
        ui::Insight i;
        i.weight = f.weight;
        i.headline = sentence(f, &i.detail);
        i.link = f.names.value(0);
        switch (f.kind) {
            case Kind::BusyDay:
            case Kind::Closer:
            case Kind::NearlyOne:
            case Kind::Fading:
                i.tone = Tone::Caution;
                break;
            case Kind::FurthestOut:
                i.tone = f.a > 0 ? Tone::Up : Tone::Down;
                break;
            case Kind::Leaders:
            case Kind::Improving:
                i.tone = Tone::Up;
                break;
            case Kind::LivelyDay:
            case Kind::CalmDay:
            case Kind::Spread:
            case Kind::Looser:
            case Kind::OnItsOwn:
                break;
        }
        out.append(i);
    }
    if (failed_ > 0) {
        ui::Insight i;
        i.weight = 1000; // first: it limits everything below
        i.tone = Tone::Caution;
        i.headline = tr("The year of prices could not be loaded for %1 of %2 names.").arg(failed_).arg(members_.size());
        i.detail = tr("What is said here leaves them out.");
        out.append(i);
    }
    readings_->set_insights(out);
    readings_->set_empty_text(
        waiting_ > 0          ? tr("The readings follow when the prices are in.")
        : members_.size() < 3 ? tr("Nothing stands out. With three names or more they are compared with each other.")
                              : tr("Nothing stands out."));
}

void WatchlistInsightsView::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    const bool roomy = width() >= kWivRoomy;
    if (roomy != roomy_) {
        roomy_ = roomy;
        render_map();
        render_moves();
    }
}

bool WatchlistInsightsView::eventFilter(QObject* watched, QEvent* e) {
    if (e->type() == QEvent::Resize) {
        if (watched == moves_ && moves_->rows().size() != std::min(state_.judged, wiv_fitting(moves_)))
            render_moves();
        else if (watched == pairs_ &&
                 pairs_->rows().size() != std::min(static_cast<int>(together_.closest.size()), wiv_fitting(pairs_)))
            render_pairs();
    }
    return QWidget::eventFilter(watched, e);
}

void WatchlistInsightsView::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(e);
}

void WatchlistInsightsView::retranslate() {
    const auto tile = [this](const char* key, const QString& label, const QString& tip) {
        ui::StatTile* t = tiles_->tile(QString::fromLatin1(key));
        t->set_label(label);
        t->set_tooltip_text(tip);
    };
    tile("median", tr("MEDIAN, 3 MONTHS"),
         tr("The list's median return: half of the names did better, half worse. The map is measured from here."));
    tile("leader", tr("FURTHEST AHEAD"), tr("The name furthest ahead of the list's median return over three months."));
    tile("unusual", tr("UNUSUAL MOVES"),
         tr("Names whose latest move is more than twice their own normal day. A normal day is the standard deviation "
            "of the last 60 daily moves, the current session left out."));
    tile("furthest", tr("LARGEST SURPRISE"),
         tr("The latest move that is largest when measured in the name's own normal days."));
    tile("average", tr("AVG CORRELATION"),
         tr("How closely the names move together: 1 = as one, 0 = unrelated. The average of all pairs, daily moves of "
            "the last 90 days."));
    tile("independent", tr("UNRELATED NAMES"),
         tr("How many unrelated names would spread risk as well as this list does, all held in equal risk shares: "
            "names / (1 + (names - 1) x average correlation)."));
    map_header_->set_title(tr("Who leads the list"));
    readings_header_->set_title(tr("What stands out"));
    moves_header_->set_title(tr("Moves against a normal day"));
    history_header_->set_title(tr("Moving together"));
    pairs_header_->set_title(tr("Closest pairs"));
    map_->setAccessibleName(tr("Return against the list's median"));
    readings_->setAccessibleName(tr("What stands out"));
    moves_->setAccessibleName(tr("Latest moves in normal days"));
    history_->setAccessibleName(tr("Average correlation through the past year"));
    pairs_->setAccessibleName(tr("Closest pairs"));
    map_->set_axis_titles(tr("3 months, against the median"), tr("1 month, against the median"));
    map_->set_value_info(tr("Latest move, in normal days"), [](double v) { return fmt::signed_number(v, 1); });
    moves_->set_range_names(tr("90% of the year's days"), tr("Middle half"));
    pairs_->set_headings(tr("Pair"), tr("Past year"), tr("Now"), tr("Median"));
    pairs_->set_range_names(tr("Lowest … highest"), tr("Middle half"));
    render();
}

} // namespace fincept::screens
