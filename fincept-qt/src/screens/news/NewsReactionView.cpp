#include "screens/news/NewsReactionView.h"

#include "core/instrument/VenueSymbols.h"
#include "core/market/MarketSessions.h"
#include "ui/charts/RangeRows.h"
#include "ui/charts/ScatterChart.h"
#include "ui/formatting/DateFormat.h"
#include "ui/formatting/FormatWidgets.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/InsightList.h"
#include "ui/widgets/KpiStrip.h"
#include "ui/widgets/PanelHeader.h"
#include "ui/widgets/StatTile.h"

#include <QButtonGroup>
#include <QDateTime>
#include <QEvent>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollArea>
#include <QShowEvent>
#include <QStringList>
#include <QVBoxLayout>

#include <cmath>
#include <utility>

namespace fincept::screens {

namespace fmt = fincept::ui::formatting;
namespace na = fincept::services::news_analytics;

namespace {

/// From this height on the page stacks its cards and shows the tiles; below it is a strip.
constexpr int kNrvTall = 540;
/// Widths below which the card of names (strip) and one of the tiles (page) give way.
constexpr int kNrvThreeCards = 960;
constexpr int kNrvAllTiles = 1080;
/// Headlines an event type needs for a line of its own.
constexpr int kNrvMinGroup = 3;

QString nrv_sheet() {
    return QStringLiteral("#nrvRoot{background:%1;}#nrvCard{background:%2;border:1px solid %3;}"
                          "QScrollArea#nrvScroll{background:transparent;border:none;}"
                          "QWidget#nrvScrollBody{background:transparent;}"
                          "QPushButton#nrvHorizon{background:transparent;color:%4;border:1px solid %3;padding:1px 8px;"
                          "font-size:%8px;font-weight:600;}"
                          "QPushButton#nrvHorizon:hover{color:%5;}"
                          "QPushButton#nrvHorizon:checked{color:%6;border-color:%6;}"
                          "QPushButton#nrvHorizon:disabled{color:%7;}")
        .arg(ui::colors::BG_BASE(), ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM(), ui::colors::TEXT_SECONDARY(),
             ui::colors::TEXT_PRIMARY(), ui::colors::AMBER(), ui::colors::TEXT_DIM(), ui::fonts::px(-4));
}

QString nrv_share(double percent) {
    return std::isfinite(percent) ? fmt::pct(percent, 0, false) : fmt::placeholder();
}

QString nrv_symbol(const QString& symbol) {
    const QString d = core::instrument::display_symbol(symbol);
    return d.isEmpty() ? symbol : d;
}

} // namespace

NewsReactionView::NewsReactionView(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("nrvRoot"));
    setAttribute(Qt::WA_StyledBackground, true);
    setStyleSheet(nrv_sheet()); // the only sheet, before any child exists
    // Cards give way when it is narrow (arrange); their widths added up must not hold the strip open.
    setMinimumSize(420, 220);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(4, 4, 4, 4);
    root->setSpacing(4);
    tiles_ = new ui::KpiStrip(this);
    for (const char* key : {"pattern", "size", "count", "out"})
        tiles_->add_tile(QString::fromLatin1(key), QString());
    root->addWidget(tiles_);
    grid_ = new QGridLayout;
    grid_->setSpacing(4);
    root->addLayout(grid_, 1);

    const auto card = [this](QFrame** frame, ui::PanelHeader** header) {
        *frame = new QFrame(this);
        (*frame)->setObjectName(QStringLiteral("nrvCard"));
        auto* v = new QVBoxLayout(*frame);
        v->setContentsMargins(1, 1, 1, 1);
        v->setSpacing(0);
        *header = new ui::PanelHeader(QString(), *frame);
        (*header)->badge_label()->setMinimumWidth(1); // the first thing to give way in a narrow card
        v->addWidget(*header);
        return v;
    };

    QVBoxLayout* inner = card(&marks_card_, &marks_header_);
    auto* group = new QButtonGroup(this);
    const auto button = [&](Horizon h) {
        auto* b = new QPushButton(marks_header_);
        b->setObjectName(QStringLiteral("nrvHorizon"));
        b->setCheckable(true);
        b->setCursor(Qt::PointingHandCursor);
        group->addButton(b);
        marks_header_->add_control(b);
        connect(b, &QPushButton::clicked, this, [this, h]() {
            horizon_picked_ = true;
            horizon_ = h;
            render();
        });
        return b;
    };
    hour_button_ = button(Horizon::Hour);
    day_button_ = button(Horizon::Day);
    marks_ = new ui::ScatterChart(this);
    marks_->set_center(0, 0);
    marks_->set_symmetric(true);
    marks_->set_axis_formatters([](double v) { return fmt::signed_number(v, 1); },
                                [](double v) { return fmt::pct(v, 1); });
    inner->addWidget(marks_, 1);
    connect(marks_, &ui::ScatterChart::point_clicked, this, [this](const QString& id) {
        for (const na::HeadlineMove& m : std::as_const(reaction_.moves)) {
            if (headlines_.at(m.index).text == id) {
                emit moment_clicked(headlines_.at(m.index).input.ts);
                return;
            }
        }
    });

    inner = card(&evidence_card_, &evidence_header_);
    evidence_ = new ui::RangeRows(this);
    evidence_->set_scale(ui::RangeRows::Scale::Shared);
    evidence_->set_axis_range(0, 100);
    evidence_->set_value_formatter([](double v) { return fmt::pct(v, 0, false); });
    inner->addWidget(evidence_, 0);
    connect(evidence_, &ui::RangeRows::row_clicked, this, [this](const QString& id) {
        const QString event = id.mid(1); // "*" = all, "=" + event type
        const bool same = focused_ && event == focus_;
        focused_ = id.startsWith(QLatin1Char('=')) && !same;
        focus_ = focused_ ? event : QString();
        render_marks();
    });
    auto* scroll = new QScrollArea(this);
    scroll->setObjectName(QStringLiteral("nrvScroll"));
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* body = new QWidget;
    body->setObjectName(QStringLiteral("nrvScrollBody"));
    auto* bl = new QVBoxLayout(body);
    bl->setContentsMargins(0, 2, 0, 2);
    readings_ = new ui::InsightList(body);
    bl->addWidget(readings_);
    bl->addStretch(1);
    scroll->setWidget(body);
    inner->addWidget(scroll, 1);

    inner = card(&names_card_, &names_header_);
    name_marks_ = new ui::ScatterChart(this);
    name_marks_->set_center(0, 0);
    name_marks_->set_symmetric(true);
    name_marks_->set_axis_formatters([](double v) { return fmt::signed_number(v, 1); },
                                     [](double v) { return fmt::pct(v, 1); });
    inner->addWidget(name_marks_, 1);
    connect(name_marks_, &ui::ScatterChart::point_clicked, this, &NewsReactionView::symbol_clicked);

    fmt::on_format_changed(this, [this]() { render(); });
    // The lines' height follows the font.
    connect(&ui::ThemeManager::instance(), &ui::ThemeManager::appearance_settled, this,
            [this]() { render_evidence(); });
    arrange();
    retranslate();
}

// ── Data ─────────────────────────────────────────────────────────────────────

void NewsReactionView::set_headlines(const QString& symbol, const QVector<Headline>& headlines, int undated) {
    if (symbol != symbol_) {
        horizon_picked_ = false;
        focused_ = false;
        focus_.clear();
    }
    symbol_ = symbol;
    headlines_ = headlines;
    undated_ = undated;
    refresh();
}

void NewsReactionView::set_prices(const QString& symbol, const QVector<services::HistoryPoint>& points, int bar_seconds,
                                  qint64 now) {
    prices_of_ = symbol;
    points_ = points;
    bar_seconds_ = bar_seconds;
    now_ = now;
    refresh();
}

void NewsReactionView::set_names(const QVector<Name>& names, qint64 window_secs) {
    names_ = names;
    names_window_ = window_secs;
    if (isVisible())
        render_names();
    else
        stale_ = true;
}

void NewsReactionView::refresh() {
    stale_ = !isVisible();
    if (stale_)
        reaction_ = {}; // its indexes are those of the headlines before
    else
        recompute();
}

void NewsReactionView::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    if (stale_)
        refresh();
}

void NewsReactionView::recompute() {
    QVector<na::HeadlineInput> inputs;
    inputs.reserve(headlines_.size());
    for (const Headline& h : std::as_const(headlines_))
        inputs.append(h.input);
    const qint64 now = now_ > 0 ? now_ : QDateTime::currentSecsSinceEpoch();
    const bool priced = !symbol_.isEmpty() && prices_of_ == symbol_;
    const QVector<na::ReactionBar> bars =
        priced ? na::reaction_bars(points_, bar_seconds_, core::market::venue_for_symbol(symbol_), now)
               : QVector<na::ReactionBar>();
    reaction_ = na::headline_reaction(inputs, bars, priced ? bar_seconds_ : 0, now);
    sync_horizon();
    render();
}

void NewsReactionView::sync_horizon() {
    if (!reaction_.hour.possible && reaction_.day.possible) {
        horizon_ = Horizon::Day;
    } else if (!horizon_picked_) {
        const bool day = reaction_.day.all.headlines > 2 * reaction_.hour.all.headlines;
        horizon_ = day ? Horizon::Day : Horizon::Hour;
    }
}

const na::HorizonReading& NewsReactionView::reading() const {
    return horizon_ == Horizon::Hour ? reaction_.hour : reaction_.day;
}

QString NewsReactionView::missing() const {
    if (symbol_.isEmpty())
        return tr("Filter the feed by one symbol to see what its price did after each headline.");
    const QString name = nrv_symbol(symbol_);
    if (headlines_.isEmpty())
        return undated_ > 0 ? tr("The headlines about %1 in this range carry no publication time.").arg(name)
                            : tr("No headline about %1 in this time range.").arg(name);
    if (prices_of_ != symbol_)
        return tr("Waiting for the prices of %1.").arg(name);
    if (reading().all.headlines > 0)
        return {};
    if (points_.isEmpty())
        return tr("No price history for %1.").arg(name);
    if (reaction_.coarse > 0 && !reaction_.hour.possible)
        return tr("This time range loads daily prices, and they cannot tell what moved before a headline from what "
                  "moved after it. Choose 7D or less.");
    if (reading().pending > 0)
        return horizon_ == Horizon::Hour ? tr("The hour after these headlines is not over yet.")
                                         : tr("The trading day after these headlines is not over yet.");
    return tr("None of these headlines can be measured: %1.").arg(left_out());
}

QString NewsReactionView::left_out() const {
    QStringList parts;
    const auto add = [&parts](const QString& text, int n) {
        if (n > 0)
            parts.append(text.arg(n));
    };
    add(tr("undated %1"), reaction_.undated + undated_);
    add(tr("tone not scored %1"), reaction_.unscored);
    add(tr("older than the prices %1"), reaction_.without_price);
    add(tr("no price just before %1"), reaction_.coarse);
    add(horizon_ == Horizon::Hour ? tr("hour not over yet %1") : tr("day not over yet %1"), reading().pending);
    add(tr("too close to the market's close %1"), reading().cut_short);
    return parts.join(QStringLiteral(", "));
}

// ── Drawing ──────────────────────────────────────────────────────────────────

void NewsReactionView::render() {
    hour_button_->setChecked(horizon_ == Horizon::Hour);
    day_button_->setChecked(horizon_ == Horizon::Day);
    hour_button_->setEnabled(reaction_.hour.possible || !reaction_.day.possible);
    hour_button_->setToolTip(
        hour_button_->isEnabled()
            ? tr("From the last price before a headline to the first price at least an hour after it")
            : tr("This time range loads daily prices. Choose 7D or less for the hour after a headline."));
    render_tiles();
    render_marks();
    render_evidence();
    render_readings();
    render_names();
}

void NewsReactionView::render_tiles() {
    const na::HorizonReading& r = reading();
    const na::ReactionRecord& a = r.all;
    const auto set = [this](const char* key, const QString& value, const QString& sub) {
        ui::StatTile* t = tiles_->tile(QString::fromLatin1(key));
        t->set_value(value);
        t->set_sub_label(sub);
    };
    // The verdict is the headline: a bare "59 %" beside a bare "50 %" would read as a pattern where
    // there is none.
    using Verdict = na::ReactionVerdict;
    const auto verdict = [](Verdict v, const QString& above, const QString& below, const QString& chance) {
        return v == Verdict::Above    ? above
               : v == Verdict::Below  ? below
               : v == Verdict::Chance ? chance
                                      : tr("Too few");
    };
    set("pattern",
        a.directed > 0 ? verdict(a.direction, tr("With the tone"), tr("Against the tone"), tr("None"))
                       : fmt::placeholder(),
        a.directed == 0 ? QString()
        : a.direction == Verdict::TooFew
            ? (horizon_ == Horizon::Hour ? tr("separate hours: %1, needed: %2") : tr("separate days: %1, needed: %2"))
                  .arg(a.episodes)
                  .arg(na::kMinEpisodes)
            : tr("%1 follow it; by chance %2 to %3")
                  .arg(nrv_share(a.share), nrv_share(a.chance_low), nrv_share(a.chance_high)));
    const QString times = fmt::ratio(a.size, 1);
    set("size",
        std::isfinite(a.size) ? verdict(a.extent, tr("Larger"), tr("Smaller"), tr("Ordinary")) : fmt::placeholder(),
        std::isfinite(a.size)
            ? (horizon_ == Horizon::Hour ? tr("%1 an ordinary hour (%2)") : tr("%1 an ordinary day (%2)"))
                  .arg(times, fmt::pct(r.usual, 2, false))
            : QString());
    set("count", QString::number(a.headlines),
        a.headlines > 0 ? tr("with a clear tone: %1").arg(a.directed) : QString());
    const int in_range = reaction_.headlines + undated_;
    set("out", QString::number(in_range - a.headlines),
        in_range > 0 ? tr("of %1 in this range").arg(in_range) : QString());
    tiles_->tile(QStringLiteral("out"))->set_tooltip_text(left_out());
}

void NewsReactionView::render_marks() {
    QVector<ui::ScatterPoint> points;
    int corner[2][2] = {{0, 0}, {0, 0}}; // [price up][tone good]
    for (const na::HeadlineMove& m : std::as_const(reaction_.moves)) {
        const double move = horizon_ == Horizon::Hour ? m.hour : m.day;
        if (!std::isfinite(move))
            continue;
        const Headline& h = headlines_.at(m.index);
        ui::ScatterPoint p;
        p.id = h.text;
        p.x = h.input.tone;
        p.y = move;
        p.group = m.closed ? 1 : 0;
        p.muted = m.tone_sign == 0 || (focused_ && h.input.event_type != focus_);
        if (!p.muted && move != 0)
            ++corner[move > 0 ? 1 : 0][m.tone_sign > 0 ? 1 : 0];
        p.details.append({tr("When"), fmt::date_time(h.input.ts)});
        p.details.append({tr("About"), event_name(h.input.event_type)});
        p.details.append({m.closed ? tr("Measured from the last close") : tr("Measured from"),
                          QStringLiteral("%1 · %2").arg(fmt::price(m.base, fmt::instrument_for_symbol(symbol_)),
                                                        fmt::date_time(m.base_time))});
        points.append(p);
    }
    marks_->set_points(points);
    // In a strip the marks need the corners for themselves.
    const auto with = [this](int n) { return tall_ ? tr("With the tone · %1").arg(n) : QString(); };
    const auto against = [this](int n) { return tall_ ? tr("Against the tone · %1").arg(n) : QString(); };
    marks_->set_quadrants(against(corner[1][0]), with(corner[1][1]), with(corner[0][0]), against(corner[0][1]));
    marks_->set_axis_titles(tr("Tone of the headline"),
                            horizon_ == Horizon::Hour ? tr("Move over one hour") : tr("Move over one trading day"));
    marks_->set_state(points.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready, missing());
    QString badge = symbol_.isEmpty() ? QString() : nrv_symbol(symbol_);
    if (focused_)
        badge += QStringLiteral("  ·  ") + event_name(focus_);
    marks_header_->set_badge(badge);
}

QString NewsReactionView::event_name(const QString& type) {
    if (type == QLatin1String("EARNINGS"))
        return tr("Earnings");
    if (type == QLatin1String("RATING"))
        return tr("Analyst ratings");
    if (type == QLatin1String("M&A"))
        return tr("Deals");
    if (type == QLatin1String("CORPORATE"))
        return tr("Company news");
    if (type == QLatin1String("RATES"))
        return tr("Interest rates");
    if (type == QLatin1String("MACRO"))
        return tr("Economy");
    if (type == QLatin1String("POLICY"))
        return tr("Policy");
    if (type == QLatin1String("LEGAL"))
        return tr("Legal");
    return type.isEmpty() ? tr("Other") : type;
}

void NewsReactionView::render_evidence() {
    const na::HorizonReading& r = reading();
    QVector<ui::RangeRow> rows;
    const auto add = [&](const na::ReactionRecord& a, const QString& id, const QString& label, int judged) {
        ui::RangeRow row;
        row.id = id;
        row.label = label;
        row.low = a.chance_low;
        row.high = a.chance_high;
        row.current = a.share;
        const bool stands_out = a.direction == na::ReactionVerdict::Above || a.direction == na::ReactionVerdict::Below;
        row.tone = stands_out ? ui::RangeRow::Tone::Accent : ui::RangeRow::Tone::Neutral;
        row.value_text = nrv_share(a.share);
        row.note = std::isfinite(a.size) ? fmt::ratio(a.size, 1) : fmt::placeholder();
        row.details.append({tr("Went with the tone"), tr("%1 of %2").arg(a.with_tone).arg(a.directed)});
        row.details.append({tr("By chance"), nrv_share(a.chance)});
        row.details.append(
            {horizon_ == Horizon::Hour ? tr("Separate hours") : tr("Separate days"), QString::number(a.episodes)});
        row.details.append({tr("Neutral tone, not counted"), QString::number(a.headlines - a.directed)});
        if (std::isfinite(a.by_luck))
            row.details.append({judged > 1 ? tr("Luck does that to one of the kinds") : tr("Luck alone does as well"),
                                odds(a.by_luck)});
        if (judged > 1)
            row.details.append({tr("Range"), tr("widened, because %1 kinds are judged side by side").arg(judged)});
        rows.append(row);
    };
    if (r.all.directed > 0)
        add(r.all, QStringLiteral("*"), tr("All headlines"), 1);
    const int most = tall_ ? 7 : 5;
    for (const na::ReactionRecord& a : r.by_event) {
        if (a.directed >= kNrvMinGroup && rows.size() < most)
            add(a, QLatin1Char('=') + a.event_type, event_name(a.event_type), r.judged_types);
    }
    evidence_->set_rows(rows);
    evidence_->setFixedHeight(evidence_->minimumSizeHint().height());
    evidence_->setVisible(!rows.isEmpty());
}

QString NewsReactionView::odds(double by_luck) {
    if (!(by_luck >= 0.001))
        return tr("less than 1 time in %1").arg(fmt::number(1000, 0));
    if (by_luck >= 0.95)
        return tr("nearly every time");
    if (by_luck >= 0.15)
        return tr("about %1 times in 10").arg(std::lround(10 * by_luck));
    const double one_in = 1 / by_luck;
    const double step = one_in < 20 ? 1 : one_in < 100 ? 5 : 50;
    return tr("about 1 time in %1").arg(fmt::number(step * std::round(one_in / step), 0));
}

void NewsReactionView::render_readings() {
    using Verdict = na::ReactionVerdict;
    using Tone = ui::Insight::Tone;
    const na::HorizonReading& r = reading();
    const na::ReactionRecord& a = r.all;
    const bool hour = horizon_ == Horizon::Hour;
    QVector<ui::Insight> out;
    const auto say = [&out](double weight, Tone tone, const QString& headline, const QString& detail) {
        ui::Insight i;
        i.weight = weight;
        i.tone = tone;
        i.headline = headline;
        i.detail = detail;
        out.append(i);
    };
    if (a.directed > 0) {
        const QString basis =
            (hour ? tr("%1 of %2 headlines went with their tone; at any other hour the same tones score %3. Separate "
                       "hours: %4; reports of one event count as one.")
                  : tr("%1 of %2 headlines went with their tone; on any other day the same tones score %3. Separate "
                       "trading days: %4; reports of one event count as one."))
                .arg(a.with_tone)
                .arg(a.directed)
                .arg(nrv_share(a.chance))
                .arg(a.episodes);
        switch (a.direction) {
            case Verdict::TooFew:
                say(10, Tone::Neutral, tr("Too few headlines to speak of a pattern."),
                    (hour ? tr("Headlines with a clear tone: %1. Separate hours: %2; a pattern needs at least %3. A "
                               "longer time range holds more.")
                          : tr("Headlines with a clear tone: %1. Separate trading days: %2; a pattern needs at least "
                               "%3. A longer time range holds more."))
                        .arg(a.directed)
                        .arg(a.episodes)
                        .arg(na::kMinEpisodes));
                break;
            case Verdict::Chance:
                say(10, Tone::Neutral, tr("No pattern: luck alone does as well %1.").arg(odds(a.by_luck)), basis);
                break;
            case Verdict::Above:
                say(10, Tone::Caution,
                    tr("The price followed the tone more often than luck explains: luck alone does as well %1.")
                        .arg(odds(a.by_luck)),
                    basis);
                break;
            case Verdict::Below:
                say(10, Tone::Caution,
                    tr("The price went against the tone more often than luck explains: luck alone does as much %1.")
                        .arg(odds(a.by_luck)),
                    basis);
                break;
        }
    }
    if (a.extent == Verdict::Above || a.extent == Verdict::Below) {
        say(9, a.extent == Verdict::Above ? Tone::Caution : Tone::Neutral,
            a.extent == Verdict::Above ? tr("The price moves more after a headline than usual.")
                                       : tr("The price moves less after a headline than usual."),
            tr("Luck alone does as much %1.").arg(odds(a.size_by_luck)));
    }
    // Kinds of headlines that leave the range of chance, judged together.
    for (const na::ReactionRecord& kind : r.by_event) {
        const bool above = kind.direction == Verdict::Above;
        if (!above && kind.direction != Verdict::Below)
            continue;
        say(8, Tone::Caution,
            (above ? tr("%1: the price followed the tone more often than luck explains.")
                   : tr("%1: the price went against the tone more often than luck explains."))
                .arg(event_name(kind.event_type)),
            tr("%1 of %2 went with their tone. Luck alone does that to one of the kinds judged (%3) %4.")
                .arg(kind.with_tone)
                .arg(kind.directed)
                .arg(r.judged_types)
                .arg(odds(kind.by_luck)));
    }
    const QString skipped = left_out();
    if (a.headlines > 0 && !skipped.isEmpty())
        say(1, Tone::Neutral, tr("Left out: %1.").arg(skipped),
            tr("Undated items only say when they were first seen, and tone is measured for English text only."));
    readings_->set_insights(out);
    readings_->set_empty_text(missing());
}

void NewsReactionView::render_names() {
    QVector<ui::ScatterPoint> points;
    int apart = 0;
    int judged = 0;
    for (const Name& n : std::as_const(names_)) {
        if (!std::isfinite(n.tone) || !std::isfinite(n.change))
            continue;
        const na::ToneMatch match = na::tone_match(n.tone, n.scored, n.change);
        ui::ScatterPoint p;
        p.id = n.symbol;
        p.label = nrv_symbol(n.symbol);
        p.x = n.tone;
        p.y = n.change;
        p.group = match == na::ToneMatch::Disagree ? 1 : 0;
        p.emphasis = match == na::ToneMatch::Disagree;
        p.muted = match == na::ToneMatch::Unclear;
        p.details.append({tr("Scored headlines"), QString::number(n.scored)});
        if (p.muted)
            p.details.append({tr("Unclear"), tr("neutral tone, a move below 0.5% or fewer than 3 headlines")});
        apart += p.emphasis ? 1 : 0;
        judged += p.muted ? 0 : 1;
        points.append(p);
    }
    name_marks_->set_points(points);
    name_marks_->set_state(points.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready,
                           names_.isEmpty() ? tr("No symbol is mentioned twice in this time range.")
                                            : tr("Waiting for the quotes of the most mentioned names."));
    const QString window = names_window_ >= qint64{2} * 86400
                               ? tr("Mean tone, last %1 days").arg(fmt::number(double(names_window_) / 86400, 0))
                               : tr("Mean tone, last %1 h").arg(fmt::number(double(names_window_) / 3600, 0));
    name_marks_->set_axis_titles(names_window_ > 0 ? window : tr("Mean tone"), tr("Price today"));
    names_header_->set_badge(points.isEmpty() ? QString() : tr("apart: %1 of %2").arg(apart).arg(judged));
}

// ── Layout, language ─────────────────────────────────────────────────────────

void NewsReactionView::arrange() {
    const bool tall = height() >= kNrvTall;
    const bool narrow = width() < kNrvThreeCards;
    const int wanted = (tall ? 2 : 0) + (narrow ? 1 : 0);
    tiles_->tile(QStringLiteral("out"))->setVisible(width() >= kNrvAllTiles); // the readings say it too
    if (wanted == layout_)
        return;
    layout_ = wanted;
    tall_ = tall;
    for (QFrame* f : {marks_card_, evidence_card_, names_card_})
        grid_->removeWidget(f);
    grid_->addWidget(marks_card_, 0, 0, tall ? 2 : 1, 1);
    grid_->addWidget(evidence_card_, 0, 1);
    if (tall)
        grid_->addWidget(names_card_, 1, 1);
    else if (!narrow)
        grid_->addWidget(names_card_, 0, 2);
    names_card_->setVisible(tall || !narrow);
    grid_->setColumnStretch(0, tall ? 5 : 4);
    grid_->setColumnStretch(1, 4);
    grid_->setColumnStretch(2, tall || narrow ? 0 : 3);
    grid_->setRowStretch(0, tall ? 5 : 1);
    grid_->setRowStretch(1, tall ? 4 : 0);
    tiles_->setVisible(tall);
}

void NewsReactionView::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    const bool before = tall_;
    arrange();
    if (tall_ != before) { // the corner names and the number of lines follow the height
        render_marks();
        render_evidence();
    }
}

void NewsReactionView::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(e);
}

void NewsReactionView::retranslate() {
    const auto tile = [this](const char* key, const QString& label, const QString& tip) {
        ui::StatTile* t = tiles_->tile(QString::fromLatin1(key));
        t->set_label(label);
        t->set_tooltip_text(tip);
    };
    tile("pattern", tr("PATTERN"),
         tr("Whether the price goes the way of a headline's tone more often than the same tones would at any other "
            "moment of "
            "these prices. Headlines with a neutral tone do not count."));
    tile("size", tr("SIZE OF THE MOVE"),
         tr("The median move after a headline against an ordinary one of the same length. Headlines that came while "
            "the market "
            "was closed are compared with ordinary nights."));
    tile("count", tr("MEASURED"),
         tr("Headlines with a price just before and one after. Reports of one event share one move: they count as one "
            "when chance is judged."));
    tile("out", tr("LEFT OUT"), QString());
    marks_header_->set_title(tr("After each headline"));
    evidence_header_->set_title(tr("Pattern or chance"));
    names_header_->set_title(tr("Tone against price"));
    hour_button_->setText(tr("1 HOUR"));
    day_button_->setText(tr("1 DAY"));
    day_button_->setToolTip(
        tr("From the last price before a headline to the same time of the next trading day; to its close "
           "for a headline that came while the market was closed"));
    marks_->set_groups({tr("While trading"), tr("Market closed")});
    name_marks_->set_groups({tr("Tone and price agree"), tr("They disagree")});
    evidence_->set_headings(tr("Headlines"), tr("Went with the tone"), tr("Share"), tr("Size"));
    evidence_->set_range_names(tr("Chance alone, 19 times in 20"), QString());
    marks_->setAccessibleName(tr("Price move after each headline against its tone"));
    evidence_->setAccessibleName(tr("Share of headlines the price went along with, by event type"));
    readings_->setAccessibleName(tr("Pattern or chance"));
    name_marks_->setAccessibleName(tr("Tone against today's price for the most mentioned names"));
    render();
}

} // namespace fincept::screens
