#include "screens/common/SeriesContextPanel.h"

#include "ui/charts/BarChart.h"
#include "ui/charts/RangeRows.h"
#include "ui/charts/TimeSeriesChart.h"
#include "ui/formatting/DateFormat.h"
#include "ui/formatting/FormatWidgets.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/InsightList.h"
#include "ui/widgets/KpiStrip.h"
#include "ui/widgets/PanelHeader.h"
#include "ui/widgets/StatTile.h"

#include <QButtonGroup>
#include <QComboBox>
#include <QDateTime>
#include <QEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QPushButton>
#include <QResizeEvent>
#include <QScopedValueRollback>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <utility>

namespace fincept::screens {

namespace fmt = fincept::ui::formatting;
namespace an = fincept::services::analytics;

namespace {

QString scp_sheet() {
    return QStringLiteral("#scpRoot{background:%1;}#scpCard{background:%2;border:1px solid %3;}"
                          "QScrollArea#scpScroll{background:transparent;border:none;}"
                          "QWidget#scpScrollBody{background:transparent;}")
               .arg(ui::colors::BG_BASE(), ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM()) +
           QStringLiteral("QPushButton#scpToggle{background:transparent;color:%1;border:1px solid %2;padding:1px 9px;"
                          "font-family:%3;font-size:%4px;font-weight:600;}"
                          "QPushButton#scpToggle:hover{color:%5;border-color:%6;}"
                          "QPushButton#scpToggle:checked{color:%7;border-color:%7;background:%8;}"
                          "QPushButton#scpToggle:disabled{color:%9;}")
               .arg(ui::colors::TEXT_SECONDARY(), ui::colors::BORDER_DIM(), QString(ui::fonts::DATA_FAMILY))
               .arg(ui::fonts::px(-4))
               .arg(ui::colors::TEXT_PRIMARY(), ui::colors::BORDER_MED(), ui::colors::AMBER(), ui::colors::ACCENT_BG(),
                    ui::colors::TEXT_DIM()) +
           QStringLiteral("QComboBox#scpPicker{background:transparent;color:%1;border:1px solid %2;padding:1px 6px;"
                          "font-family:%3;font-size:%4px;font-weight:600;}"
                          "QComboBox#scpPicker::drop-down{border:none;width:16px;}"
                          // The sides in the colour behind them, not transparent: Qt squares off a corner next to a
                          // transparent edge, and the triangle would be a bar.
                          "QComboBox#scpPicker::down-arrow{image:none;width:0;height:0;border-left:4px solid %8;"
                          "border-right:4px solid %8;border-top:5px solid %1;margin-right:6px;}"
                          "QComboBox#scpPicker QAbstractItemView{background:%5;color:%1;border:1px solid %6;"
                          "selection-background-color:%7;}")
               .arg(ui::colors::TEXT_PRIMARY(), ui::colors::BORDER_DIM(), QString(ui::fonts::DATA_FAMILY))
               .arg(ui::fonts::px(-4))
               .arg(ui::colors::BG_RAISED(), ui::colors::BORDER_MED(), ui::colors::BG_HOVER(),
                    ui::colors::BG_SURFACE());
}

/// As many decimals as the source itself gives (4.1, not 4.10), within what suits the size.
int scp_decimals(const QVector<QPointF>& points) {
    double size = 0;
    int needed = 0;
    for (qsizetype i = std::max<qsizetype>(0, points.size() - 60); i < points.size(); ++i) {
        const double v = std::abs(points.at(i).y());
        size = std::max(size, v);
        double x = v;
        int d = 0;
        while (d < 6 && std::abs(x - std::round(x)) > 1e-6 * std::max(1.0, x)) {
            x *= 10;
            ++d;
        }
        needed = std::max(needed, d);
    }
    const int most = size >= 10000 ? 0 : size >= 1000 ? 1 : size >= 1 ? 2 : size >= 0.01 ? 4 : 6;
    return std::min(needed, most);
}

/// "Above 99%" must not become "above 100%" by rounding, nor may a low rank become 0.
QString scp_share(double rank) {
    return fmt::pct(std::clamp(std::floor(rank + 1e-9), 1.0, 99.0), 0, false);
}

QString scp_window_code(int years) {
    return years == 0 ? QStringLiteral("ALL") : QStringLiteral("%1Y").arg(years);
}

/// Which turning points get their date written beside them: the biggest ones, as long as the names
/// stay clear of each other and of the edges. The others keep their mark and their tooltip.
QVector<bool> scp_named(const an::SeriesStanding& w, double latest, double to) {
    const auto n = w.turns.size();
    QVector<bool> named(n, false);
    QVector<double> size(n);
    for (qsizetype i = 0; i < n; ++i) {
        const double v = w.turns.at(i).value;
        const double before = i > 0 ? std::abs(v - w.turns.at(i - 1).value) : std::numeric_limits<double>::infinity();
        const double after = std::abs(v - (i + 1 < n                        ? w.turns.at(i + 1).value
                                           : std::isfinite(w.pending.value) ? w.pending.value
                                                                            : latest));
        size[i] = std::min(before, after);
    }
    QVector<qsizetype> order(n);
    std::iota(order.begin(), order.end(), qsizetype(0));
    std::stable_sort(order.begin(), order.end(), [&size](qsizetype a, qsizetype b) { return size.at(a) > size.at(b); });
    const double range = to - w.from;
    int left = 8;
    for (qsizetype i : std::as_const(order)) {
        const an::TurningPoint& p = w.turns.at(i);
        bool free = left > 0 && p.x > w.from + 0.05 * range && p.x < to - 0.05 * range;
        for (qsizetype k = 0; k < n && free; ++k)
            free = !named.at(k) || w.turns.at(k).high != p.high || std::abs(w.turns.at(k).x - p.x) > 0.11 * range;
        named[i] = free;
        left -= free ? 1 : 0;
    }
    return named;
}

} // namespace

SeriesContextPanel::SeriesContextPanel(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("scpRoot"));
    setAttribute(Qt::WA_StyledBackground, true);
    setStyleSheet(scp_sheet()); // the only sheet, before any child exists

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(4, 4, 4, 4);
    root->setSpacing(4);
    tiles_ = new ui::KpiStrip(this);
    for (const char* key : {"latest", "year", "pace", "turn", "range", "season"})
        tiles_->add_tile(QString::fromLatin1(key), QString());
    root->addWidget(tiles_);

    auto* row = new QHBoxLayout;
    row->setSpacing(4);
    root->addLayout(row, 1);
    const auto card = [this](ui::PanelHeader** header, QVBoxLayout** inner) {
        auto* frame = new QFrame(this);
        frame->setObjectName(QStringLiteral("scpCard"));
        auto* v = new QVBoxLayout(frame);
        v->setContentsMargins(1, 1, 1, 1);
        v->setSpacing(0);
        *header = new ui::PanelHeader(QString(), frame);
        v->addWidget(*header);
        *inner = v;
        return frame;
    };
    const auto scrolling = [this](QVBoxLayout* into, QVBoxLayout** body_layout) {
        auto* scroll = new QScrollArea(this);
        scroll->setObjectName(QStringLiteral("scpScroll"));
        scroll->setWidgetResizable(true);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        auto* body = new QWidget;
        body->setObjectName(QStringLiteral("scpScrollBody"));
        *body_layout = new QVBoxLayout(body);
        (*body_layout)->setContentsMargins(0, 2, 0, 2);
        (*body_layout)->setSpacing(0);
        scroll->setWidget(body);
        into->addWidget(scroll, 1);
        return body;
    };

    // Left: the chart, and under it the season where there is one.
    auto* left = new QVBoxLayout;
    left->setSpacing(4);
    row->addLayout(left, 3);
    QVBoxLayout* inner = nullptr;
    left->addWidget(card(&chart_header_, &inner), 5);
    picker_ = new QComboBox(this);
    picker_->setObjectName(QStringLiteral("scpPicker"));
    picker_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    picker_->setMinimumContentsLength(22);
    picker_->hide();
    connect(picker_, &QComboBox::activated, this, [this](int i) {
        if (i < 0 || i >= series_.size() || i == at_)
            return;
        at_ = i;
        analyse();
        emit series_picked(series_.at(i).id);
    });
    chart_header_->add_control(picker_);
    auto* measures = new QButtonGroup(this);
    const auto toggle = [&](bool change) {
        auto* b = new QPushButton(this);
        b->setObjectName(QStringLiteral("scpToggle"));
        b->setCheckable(true);
        b->setCursor(Qt::PointingHandCursor);
        measures->addButton(b);
        chart_header_->add_control(b);
        connect(b, &QPushButton::clicked, this, [this, change]() { show_measure(change); });
        return b;
    };
    level_btn_ = toggle(false);
    change_btn_ = toggle(true);
    chart_ = new ui::TimeSeriesChart(this);
    chart_->set_utc(true); // a period starts on its first day everywhere
    chart_->set_show_mode_buttons(false);
    chart_->set_time_formatter([this](double x) { return period_text(x); });
    connect(chart_, &ui::TimeSeriesChart::range_preset_selected, this, [this](const QString& preset) {
        for (const an::SeriesStanding& s : shown().windows) {
            if (preset.startsWith(scp_window_code(s.years)))
                years_ = s.years;
        }
        render_chart();
    });
    connect(chart_, &ui::TimeSeriesChart::series_visibility_changed, this, [this](int series, bool visible) {
        for (const QPair<int, int>& band : std::as_const(band_twin_)) {
            if (band.first == series)
                chart_->set_series_visible(band.second, visible);
        }
    });
    inner->addWidget(chart_, 1);
    // Room above and below for the names of the turning points, until somebody zooms in.
    connect(chart_, &ui::TimeSeriesChart::range_changed, this, [this](double, double) {
        if (!drawing_)
            chart_->set_y_range(0, ui::TimeSeriesChart::Axis::Left, an::kNoStat, an::kNoStat);
    });
    // A long name may be cut; it must not widen the screen.
    chart_header_->badge_label()->setMinimumWidth(1);

    season_card_ = card(&season_header_, &inner);
    left->addWidget(season_card_, 2);
    season_ = new ui::BarChart(this);
    season_->set_show_values(true);
    inner->addWidget(season_, 1);
    season_card_->hide();

    // Right: the sentences, and under them the windows.
    auto* side = new QVBoxLayout;
    side->setSpacing(4);
    row->addLayout(side, 2);
    readings_card_ = card(&readings_header_, &inner);
    side->addWidget(readings_card_, 4);
    QVBoxLayout* body = nullptr;
    readings_ = new ui::InsightList(scrolling(inner, &body));
    readings_->set_max_items(7);
    body->addWidget(readings_);
    body->addStretch(1);

    side->addWidget(card(&ranges_header_, &inner), 5);
    QWidget* host = scrolling(inner, &ranges_body_);
    level_ranges_ = new ui::RangeRows(host);
    change_ranges_ = new ui::RangeRows(host);
    for (ui::RangeRows* r : {level_ranges_, change_ranges_}) {
        r->set_scale(ui::RangeRows::Scale::Shared);
        ranges_body_->addWidget(r, 1);
        connect(r, &ui::RangeRows::row_clicked, this, [this, r](const QString& id) {
            years_ = id.toInt();
            show_measure(r == change_ranges_);
        });
    }
    ranges_body_->addStretch(0);

    fmt::on_format_changed(this, [this]() { render(); });
    connect(&ui::ThemeManager::instance(), &ui::ThemeManager::theme_changed, this, [this]() { render_season(); });
    retranslate();
}

// ── Input ────────────────────────────────────────────────────────────────────

void SeriesContextPanel::set_series(const QVector<an::ContextSeries>& series, const QString& selected) {
    const QString before = this->selected();
    series_ = series;
    at_ = series_.isEmpty() ? -1 : 0;
    for (const QString& wanted : {before, selected}) { // the last match wins
        for (int i = 0; i < series_.size() && !wanted.isEmpty(); ++i) {
            if (series_.at(i).id == wanted)
                at_ = i;
        }
    }
    {
        const QSignalBlocker quiet(picker_);
        picker_->clear();
        for (const an::ContextSeries& s : std::as_const(series_))
            picker_->addItem(s.name.isEmpty() ? s.id : s.name);
        picker_->setCurrentIndex(at_);
    }
    picker_->setVisible(series_.size() > 1);
    analyse();
}

void SeriesContextPanel::set_empty_text(const QString& text) {
    empty_text_ = text;
    if (!context_.usable())
        render();
}

void SeriesContextPanel::set_tiles_visible(bool on) {
    tiles_->setVisible(on);
}

QString SeriesContextPanel::selected() const {
    return at_ >= 0 && at_ < series_.size() ? series_.at(at_).id : QString();
}

void SeriesContextPanel::analyse() {
    context_ = at_ < 0 ? an::SeriesContext()
                       : an::series_context(series_.at(at_), double(QDateTime::currentMSecsSinceEpoch()));
    level_decimals_ = scp_decimals(context_.level.points);
    if (at_ >= 0 && series_.at(at_).kind == an::SeriesKind::Percent)
        level_decimals_ = std::min(level_decimals_, 2);
    double widest = 0;
    if (const an::SeriesStanding* s = context_.year.headline())
        widest = std::max(std::abs(s->low), std::abs(s->high));
    change_decimals_ = widest >= 100 ? 0 : widest >= 10 ? 1 : 2;
    change_shown_ = context_.lead_with_change;
    const an::SeriesStanding* first = context_.lead().headline();
    years_ = first ? first->years : 0;
    render();
}

void SeriesContextPanel::show_measure(bool change) {
    change_shown_ = change && context_.year.points.size() >= 2;
    if (!shown().window(years_)) { // the change starts a year later: a window may be too long for it
        const an::SeriesStanding* s = shown().headline();
        years_ = s ? s->years : 0;
    }
    render_chart();
}

const an::SeriesMeasure& SeriesContextPanel::shown() const {
    return change_shown_ ? context_.year : context_.level;
}

const an::SeriesStanding* SeriesContextPanel::shown_window() const {
    return shown().window(years_);
}

// ── Text ─────────────────────────────────────────────────────────────────────

QString SeriesContextPanel::level_text(double v) const {
    if (!std::isfinite(v))
        return fmt::placeholder();
    const an::SeriesKind kind = at_ >= 0 ? series_.at(at_).kind : an::SeriesKind::Level;
    if (kind == an::SeriesKind::Percent)
        return fmt::pct(v, level_decimals_, false);
    if (kind == an::SeriesKind::BasisPoints)
        return fmt::bp(v, level_decimals_, false);
    return std::abs(v) >= 1e6 ? fmt::compact(v) : fmt::number(v, level_decimals_);
}

QString SeriesContextPanel::change_text(double v) const {
    if (!std::isfinite(v))
        return fmt::placeholder();
    switch (context_.change_in) {
        case an::ChangeIn::Percent:
            return fmt::pct(v, change_decimals_);
        case an::ChangeIn::Points:
            return fmt::pp(v, 2);
        case an::ChangeIn::BasisPoints:
            return fmt::bp(v);
        case an::ChangeIn::OwnUnit:
            break;
    }
    if (std::abs(v) >= 1e6)
        return (v > 0 ? QStringLiteral("+") : QString()) + fmt::compact(v);
    return fmt::signed_number(v, level_decimals_);
}

QString SeriesContextPanel::measure_text(double v, bool change) const {
    return change ? change_text(v) : level_text(v);
}

QString SeriesContextPanel::size_text(double v, bool change) const {
    if (!std::isfinite(v))
        return fmt::placeholder();
    const double size = std::abs(v);
    switch (context_.change_in) {
        case an::ChangeIn::Percent:
            return change ? fmt::pp(size, change_decimals_, false) : level_text(size);
        case an::ChangeIn::Points:
            return fmt::pp(size, 2, false);
        case an::ChangeIn::BasisPoints:
            return fmt::bp(size, 0, false);
        case an::ChangeIn::OwnUnit:
            break;
    }
    return level_text(size);
}

QString SeriesContextPanel::axis_text(double v, double range, bool change) const {
    // About twelve ticks fit the tallest chart.
    const int needed = range > 0 ? std::clamp(static_cast<int>(std::ceil(-std::log10(range / 12))), 0, 6) : 0;
    const an::SeriesKind kind = at_ >= 0 ? series_.at(at_).kind : an::SeriesKind::Level;
    if (needed <= (change ? change_decimals_ : level_decimals_) || std::abs(v) >= 1e6)
        return measure_text(v, change);
    if (change && context_.change_in == an::ChangeIn::Percent)
        return fmt::pct(v, needed);
    if (change && context_.change_in == an::ChangeIn::Points)
        return fmt::pp(v, needed);
    if (!change && kind == an::SeriesKind::Percent)
        return fmt::pct(v, needed, false);
    return change ? fmt::signed_number(v, needed) : fmt::number(v, needed);
}

QString SeriesContextPanel::period_text(double x) const {
    if (!std::isfinite(x))
        return fmt::placeholder();
    const QDate d = an::series_date(x);
    constexpr qint64 kTwoYears = 2LL * 365 * 86400; // the span at which an axis writes month and year
    switch (context_.pace) {
        case an::SeriesPace::Monthly:
            return fmt::axis_label_daily(static_cast<qint64>(std::floor(x / 1000)), kTwoYears);
        case an::SeriesPace::Quarterly:
            return tr("Q%1 %2").arg((d.month() + 2) / 3).arg(d.year());
        case an::SeriesPace::HalfYearly:
            return tr("H%1 %2").arg(d.month() <= 6 ? 1 : 2).arg(d.year());
        case an::SeriesPace::Yearly:
            return QString::number(d.year());
        case an::SeriesPace::Daily:
        case an::SeriesPace::Weekly:
        case an::SeriesPace::Unknown:
            break;
    }
    return fmt::calendar_date(d);
}

QString SeriesContextPanel::window_text(const an::SeriesStanding& s) const {
    if (s.years == 1)
        return tr("the past year");
    return s.years > 1 ? tr("the past %1 years").arg(s.years) : tr("everything since %1").arg(period_text(s.from));
}

QString SeriesContextPanel::slot_text(int slot, bool abbreviated) const {
    if (context_.season.parts == 4)
        return tr("Q%1").arg(slot + 1);
    const QLocale locale = fmt::FormatSettings::instance().locale();
    return locale.standaloneMonthName(slot + 1, abbreviated ? QLocale::ShortFormat : QLocale::LongFormat);
}

/// The heading in one or two words; it compares the pace of now with that of the year.
QString SeriesContextPanel::pace_word() const {
    const an::SeriesHeading& h = context_.heading;
    if (h.basis == an::SeriesHeading::Basis::None)
        return {};
    if (!h.notable())
        return tr("Steady");
    const bool short_pace = h.basis == an::SeriesHeading::Basis::ShortPace;
    const double before = short_pace ? h.year : h.year_earlier;
    const double now = short_pace ? h.recent : h.year;
    if (before >= 0 && now < 0)
        return tr("Turning down");
    if (before < 0 && now > 0)
        return tr("Turning up");
    if (now < 0)
        return h.gap < 0 ? tr("Falling faster") : tr("Falling slower");
    return h.gap > 0 ? tr("Speeding up") : tr("Slowing");
}

// ── Drawing ──────────────────────────────────────────────────────────────────

void SeriesContextPanel::render() {
    render_tiles();
    render_chart();
    render_ranges();
    render_season();
    render_readings();
}

void SeriesContextPanel::render_tiles() {
    using Tone = ui::StatTile::Tone;
    for (int i = 0; i < tiles_->count(); ++i) {
        ui::StatTile* t = tiles_->tile(i);
        t->set_value(fmt::placeholder());
        t->set_sub_label(QString());
        t->set_tone(Tone::Neutral);
    }
    const an::SeriesContext& c = context_;
    const auto tile = [this](const char* key) { return tiles_->tile(QString::fromLatin1(key)); };
    tile("pace")->set_label(tr("LAST 3 MONTHS"));
    tile("range")->set_label(tr("HIGHEST"));
    if (!c.usable())
        return;

    ui::StatTile* t = tile("latest");
    t->set_value(level_text(c.latest));
    t->set_sub_label(period_text(c.latest_x));
    t->set_tone(c.overdue ? Tone::Warning : Tone::Neutral);

    t = tile("year");
    if (std::isfinite(c.year.latest)) {
        t->set_value(change_text(c.year.latest));
        const an::SeriesStanding* s = c.year.headline();
        t->set_sub_label(!s             ? tr("short history")
                         : s->years > 0 ? tr("above %1 of %2").arg(scp_share(s->rank), scp_window_code(s->years))
                                        : tr("above %1 of all").arg(scp_share(s->rank)));
    } else {
        t->set_sub_label(tr("no year before"));
    }

    const an::SeriesHeading& h = c.heading;
    t = tile("pace");
    switch (h.basis) {
        case an::SeriesHeading::Basis::ShortPace:
            t->set_label(h.annualised ? tr("3-MONTH PACE") : tr("LAST 3 MONTHS"));
            t->set_value(change_text(h.annualised ? h.recent_yearly : h.recent));
            t->set_sub_label(h.annualised ? tr("a year · %1").arg(pace_word()) : pace_word());
            break;
        case an::SeriesHeading::Basis::YearlyShift:
            t->set_label(h.months == 12 ? tr("THE YEAR BEFORE") : tr("3 MONTHS EARLIER"));
            t->set_value(change_text(h.year_earlier));
            t->set_sub_label(pace_word());
            break;
        case an::SeriesHeading::Basis::None:
            t->set_sub_label(tr("needs a year"));
            break;
    }

    const bool change = c.lead_with_change;
    if (const an::SeriesStanding* s = c.lead().headline()) {
        t = tile("turn");
        if (s->turns.isEmpty()) {
            t->set_value(tr("None"));
            t->set_sub_label(window_text(*s));
        } else {
            const an::TurningPoint& p = s->turns.last();
            t->set_value(period_text(p.x));
            t->set_sub_label((p.high ? tr("high at %1") : tr("low at %1")).arg(measure_text(p.value, change)));
        }
        t = tile("range");
        t->set_label(s->years > 0 ? tr("HIGHEST, %1").arg(scp_window_code(s->years)) : tr("HIGHEST OF ALL"));
        t->set_value(measure_text(s->high, change));
        t->set_sub_label(tr("lowest %1").arg(measure_text(s->low, change)));
    } else {
        tile("turn")->set_sub_label(tr("needs 8 values"));
        tile("range")->set_sub_label(tr("needs 8 values"));
    }

    const an::SeriesSeason& season = c.season;
    t = tile("season");
    switch (season.verdict) {
        case an::SeriesSeason::Verdict::Present: {
            const an::Effect& next = season.by_slot.at(season.next_slot);
            t->set_value(change_text(next.median));
            t->set_sub_label(tr("usual for %1").arg(slot_text(season.next_slot, true)));
            break;
        }
        case an::SeriesSeason::Verdict::None:
            t->set_value(tr("None"));
            t->set_sub_label(tr("%1 years tested").arg(season.years));
            break;
        case an::SeriesSeason::Verdict::TooShort:
            t->set_sub_label(tr("needs 5 years"));
            break;
        case an::SeriesSeason::Verdict::NotTested:
            t->set_sub_label(series_.at(at_).adjustment == an::SeasonAdjustment::Adjusted ? tr("already adjusted")
                                                                                          : tr("no monthly data"));
            break;
    }
}

void SeriesContextPanel::render_chart() {
    using Chart = ui::TimeSeriesChart;
    using Role = Chart::ColorRole;
    const an::SeriesContext& c = context_;
    const an::SeriesMeasure& m = shown();
    const bool change = change_shown_;
    level_btn_->setChecked(!change && c.usable());
    change_btn_->setChecked(change);
    level_btn_->setEnabled(c.usable());
    change_btn_->setEnabled(c.year.points.size() >= 2);

    const QScopedValueRollback<bool> drawing(drawing_, true);
    chart_->clear();
    chart_->clear_annotations();
    chart_->set_y_range(0, Chart::Axis::Left, an::kNoStat, an::kNoStat);
    if (m.points.size() < 2) {
        chart_->set_range_presets({});
        chart_->set_title(QString());
        chart_header_->set_badge(QString());
        chart_->set_state(Chart::State::Empty, c.usable() ? tr("One value is no series yet.")
                                               : !empty_text_.isEmpty()
                                                   ? empty_text_
                                                   : tr("The chart follows when a dated series is loaded."));
        return;
    }
    const an::ContextSeries& s = series_.at(at_);
    chart_header_->set_badge(series_.size() > 1 ? QString() : s.name);
    chart_header_->badge_label()->setToolTip(s.name);
    chart_->set_title(change ? tr("Change on the year") : s.unit);
    chart_->set_export_name(s.name.isEmpty() ? s.id : s.name);
    const auto text = [this, change](double v) { return measure_text(v, change); };
    const an::SeriesStanding* w = shown_window();
    const bool projected = !change && !c.ahead.isEmpty();
    // With projections the presets of the chart would count back from their end: the window is cut here.
    const QVector<QPointF> points = projected && w ? m.points.mid(m.points.size() - w->n) : m.points;
    double low = std::numeric_limits<double>::infinity();
    double high = -low;
    for (const QVector<QPointF>& part : {points, projected ? c.ahead : QVector<QPointF>()}) {
        for (const QPointF& p : part) {
            if (w && p.x() < w->from)
                continue;
            low = std::min(low, p.y());
            high = std::max(high, p.y());
        }
    }
    const double range = high - low;
    if (w && !w->turns.isEmpty())
        chart_->set_y_range(0, Chart::Axis::Left, low - 0.12 * range, high + 0.12 * range);
    chart_->set_value_formatter(Chart::Axis::Left,
                                [this, change, range](double v) { return axis_text(v, range, change); });

    // The window's usual range first, so that the line is drawn over it: the middle half as a field,
    // the 5th and 95th percentile as its outer edges.
    const auto edge = [&](double level, const QString& name, Role color, bool dashed) {
        Chart::SeriesSpec e;
        e.name = name;
        e.points = {{w->from, level}, {c.latest_x, level}};
        e.color = color;
        e.dashed = dashed;
        e.line_width = 1;
        e.show_in_legend = !name.isEmpty();
        e.show_in_tooltip = false;
        return e;
    };
    band_twin_ = {};
    if (w && w->q95 > w->q05) {
        const int top = chart_->add_series(edge(w->q95, tr("5–95% of values"), Role::Muted, true));
        band_twin_.append({top, chart_->add_series(edge(w->q05, QString(), Role::Muted, true))});
        Chart::SeriesSpec half = edge(w->q75, tr("Middle half"), Role::Info, false);
        half.style = Chart::Style::Area;
        half.baseline = w->q25;
        const int field = chart_->add_series(half);
        band_twin_.append({field, chart_->add_series(edge(w->q25, QString(), Role::Info, false))});
    }
    Chart::SeriesSpec line;
    line.name = change ? tr("Change on the year") : (s.name.isEmpty() ? tr("Value") : s.name);
    line.points = points;
    line.color = Role::Accent;
    line.show_in_legend = false;
    const int main = chart_->add_series(line);
    if (projected) {
        Chart::SeriesSpec ahead;
        ahead.name = tr("Projected");
        ahead.points = c.ahead;
        ahead.points.prepend(m.points.last());
        ahead.color = Role::Muted;
        ahead.dashed = true;
        chart_->add_series(ahead);
    }
    if (w) {
        const double to = projected ? c.ahead.last().x() : c.latest_x;
        const QVector<bool> named = scp_named(*w, m.latest, to);
        const qint64 span = static_cast<qint64>((to - w->from) / 1000);
        for (qsizetype i = 0; i < w->turns.size(); ++i) {
            const an::TurningPoint& p = w->turns.at(i);
            Chart::MarkerSpec mark;
            mark.x = p.x;
            mark.series = main;
            // The triangle above a high and below a low; no trade is meant, hence the plain colour.
            mark.kind = p.high ? Chart::MarkerKind::Sell : Chart::MarkerKind::Buy;
            mark.color = Role::Text;
            // Days are written as months over a long window; the tooltip has the full date.
            const bool days = c.pace == an::SeriesPace::Daily || c.pace == an::SeriesPace::Weekly;
            if (named.at(i))
                mark.label = days ? fmt::axis_label_daily(static_cast<qint64>(std::floor(p.x / 1000)),
                                                          std::min<qint64>(span, 63072000))
                                  : period_text(p.x);
            mark.tooltip = (p.high ? tr("High of %1: %2") : tr("Low of %1: %2")).arg(period_text(p.x), text(p.value));
            chart_->add_marker(mark);
        }
    }
    if (std::isfinite(m.latest))
        chart_->add_hline(m.latest, QString(), Role::Accent);

    // "10Y+" is no code the chart knows, so it shows all it was given: the window and what is projected.
    const auto code = [projected](int years) {
        return projected && years > 0 ? scp_window_code(years) + QLatin1Char('+') : scp_window_code(years);
    };
    QStringList presets;
    for (const an::SeriesStanding& other : m.windows)
        presets.append(code(other.years));
    chart_->set_range_presets(presets);
    chart_->set_active_preset(w ? code(w->years) : QString());
    chart_->set_state(Chart::State::Ready);
}

void SeriesContextPanel::render_ranges() {
    const an::SeriesContext& c = context_;
    const auto fill = [this](ui::RangeRows* view, const an::SeriesMeasure& m, bool change) {
        QVector<ui::RangeRow> rows;
        if (std::isfinite(m.latest)) {
            for (const an::SeriesStanding& s : m.windows) {
                ui::RangeRow r;
                r.id = QString::number(s.years);
                r.label = s.years == 0 ? tr("All") : s.years == 1 ? tr("1 year") : tr("%1 years").arg(s.years);
                if (!narrow_ranges_)
                    r.sublabel = fmt::number(s.n, 0);
                r.low = s.q05;
                r.high = s.q95;
                r.box_low = s.q25;
                r.box_high = s.q75;
                r.mid = s.q50;
                r.current = m.latest;
                r.tone = ui::RangeRow::Tone::Accent;
                r.value_text = m.latest >= s.high && s.high > s.low  ? tr("highest")
                               : m.latest <= s.low && s.high > s.low ? tr("lowest")
                                                                     : scp_share(s.rank);
                const QString z = std::isfinite(s.z) ? fmt::signed_number(s.z, 1) : fmt::placeholder();
                if (!narrow_ranges_)
                    r.note = z;
                r.details.append({tr("Values"), tr("%1 since %2").arg(fmt::number(s.n, 0), period_text(s.from))});
                r.details.append({tr("Highest"),
                                  QStringLiteral("%1 (%2)").arg(measure_text(s.high, change), period_text(s.high_x))});
                r.details.append(
                    {tr("Lowest"), QStringLiteral("%1 (%2)").arg(measure_text(s.low, change), period_text(s.low_x))});
                r.details.append({tr("Standard deviations from the mean"), z});
                rows.append(r);
            }
        }
        view->set_rows(rows);
        // Six-digit ticks would run into each other on so short an axis.
        view->set_value_formatter([this, change](double v) {
            return !change && std::abs(v) >= 1e4 ? fmt::compact(v) : measure_text(v, change);
        });
        view->set_headings(change ? tr("On the year") : tr("Level"), tr("Usual range (5–95%)"), tr("Above"),
                           narrow_ranges_ ? QString() : tr("Std. dev."));
        view->setVisible(!rows.isEmpty());
        return !rows.isEmpty();
    };
    const bool level = fill(level_ranges_, c.level, false);
    const bool change = fill(change_ranges_, c.year, true);
    if (!level && !change) {
        level_ranges_->setVisible(true);
        level_ranges_->set_state(ui::PaintedChart::Empty, tr("Needs 8 dated values to say what is usual."));
    } else {
        level_ranges_->set_state(ui::PaintedChart::Ready);
    }
    change_ranges_->set_state(ui::PaintedChart::Ready);
    // Rows may spread a little in a tall panel; past that the space stays empty below them.
    for (ui::RangeRows* r : {level_ranges_, change_ranges_})
        r->setMaximumHeight(r->minimumSizeHint().height() * 7 / 5);
    // What says more stands first.
    ui::RangeRows* first = c.lead_with_change ? change_ranges_ : level_ranges_;
    if (ranges_body_->indexOf(first) != 0) {
        ranges_body_->removeWidget(first);
        ranges_body_->insertWidget(0, first, 1);
    }
}

/// The readings take the height they need, the ranges the rest.
void SeriesContextPanel::fit_side() {
    const int width = std::max(120, readings_card_->width() - 12);
    const int needed = readings_->heightForWidth(width) + readings_header_->minimumHeight() + 12;
    readings_card_->setMaximumHeight(std::max(needed, 90));
    const bool narrow = readings_card_->width() < 360;
    if (narrow != narrow_ranges_) {
        narrow_ranges_ = narrow;
        render_ranges();
    }
}

void SeriesContextPanel::render_season() {
    const an::SeriesSeason& s = context_.season;
    const bool shown = s.verdict == an::SeriesSeason::Verdict::Present;
    season_card_->setVisible(shown);
    if (!shown)
        return;
    QStringList names;
    ui::BarSeries usual{s.parts == 4 ? tr("Usual change in the quarter") : tr("Usual change in the month"),
                        {},
                        QColor(ui::colors::INFO())};
    double widest = 0;
    for (const an::Effect& e : s.by_slot)
        widest = std::max(widest, std::abs(e.median));
    for (int i = 0; i < s.parts; ++i) {
        names.append(i == s.next_slot ? QStringLiteral("▸ ") + slot_text(i, true) : slot_text(i, true));
        usual.values.append(s.by_slot.at(i).median);
    }
    // One decimal is enough for a bar, unless all of them are small.
    const bool percent = context_.change_in == an::ChangeIn::Percent;
    season_->set_value_formatter(
        [this, percent, widest](double v) { return percent && widest >= 2 ? fmt::pct(v, 1) : change_text(v); });
    season_->set_categories(names);
    season_->set_series({usual});
    season_header_->set_badge(tr("median of %1 years, ▸ comes next").arg(s.years));
}

QString SeriesContextPanel::sentence(const an::ContextFact& f, QString* basis) const {
    using Kind = an::ContextFact::Kind;
    const an::SeriesContext& c = context_;
    const bool change = c.lead_with_change;
    const an::SeriesMeasure& lead = c.lead();
    const an::SeriesStanding* w = lead.window(f.years);
    const QString window = w ? window_text(*w) : QString();
    const QString now = measure_text(lead.latest, change);
    const auto standing_basis = [&](const QString& last_time) {
        QString b = tr("%1 values; %2 standard deviations from their mean.")
                        .arg(fmt::number(f.n, 0), fmt::signed_number(f.b, 1));
        if (!last_time.isEmpty())
            b = last_time + QLatin1Char(' ') + b;
        if (change)
            b += QLatin1Char(' ') + tr("The level itself keeps moving one way, so its rank says little.");
        return b;
    };
    switch (f.kind) {
        case Kind::TooFew:
            *basis = tr("Ranks and turning points need 8.");
            return tr("Too few values to say what is usual: %1.").arg(f.n);
        case Kind::High: {
            if (!std::isfinite(f.x)) {
                *basis = standing_basis({});
                return change ? tr("The change on the year, %1, is the highest on record.").arg(now)
                              : tr("At %1, the highest on record.").arg(now);
            }
            // Worth saying only when it is a while ago.
            const bool long_ago = c.latest_x - f.x > 2 * 365.25 * 86400000.0;
            *basis = standing_basis(long_ago ? tr("The highest since %1.").arg(period_text(f.x)) : QString());
            return change ? tr("High: the change on the year, %1, is above %2 of %3.").arg(now, scp_share(f.a), window)
                          : tr("High: %1 is above %2 of %3.").arg(now, scp_share(f.a), window);
        }
        case Kind::Low: {
            if (!std::isfinite(f.x)) {
                *basis = standing_basis({});
                return change ? tr("The change on the year, %1, is the lowest on record.").arg(now)
                              : tr("At %1, the lowest on record.").arg(now);
            }
            const bool long_ago = c.latest_x - f.x > 2 * 365.25 * 86400000.0;
            *basis = standing_basis(long_ago ? tr("The lowest since %1.").arg(period_text(f.x)) : QString());
            return change ? tr("Low: the change on the year, %1, is below %2 of %3.")
                                .arg(now, scp_share(100 - f.a), window)
                          : tr("Low: %1 is below %2 of %3.").arg(now, scp_share(100 - f.a), window);
        }
        case Kind::Middle:
            *basis = standing_basis({});
            return change ? tr("Nothing unusual: the change on the year, %1, is above %2 of %3.")
                                .arg(now, scp_share(f.a), window)
                          : tr("Nothing unusual: %1 is above %2 of %3.").arg(now, scp_share(f.a), window);
        case Kind::HighNowLowLong:
            *basis = tr("Which of the two counts depends on how long you look ahead.");
            return tr("High for the past year (above %1), yet low for %2 (below %3).")
                .arg(scp_share(f.a), window, scp_share(100 - f.b));
        case Kind::LowNowHighLong:
            *basis = tr("Which of the two counts depends on how long you look ahead.");
            return tr("Low for the past year (below %1), yet high for %2 (above %3).")
                .arg(scp_share(100 - f.a), window, scp_share(f.b));
        case Kind::BigYearMove: {
            const an::SeriesStanding* y = c.year.window(f.years);
            const QString span = y ? window_text(*y) : QString();
            *basis = tr("%1 changes on the year.").arg(fmt::number(f.n, 0));
            return f.a >= 50 ? tr("An unusual year: a change of %1, above %2 of %3.")
                                   .arg(change_text(f.value), scp_share(f.a), span)
                             : tr("An unusual year: a change of %1, below %2 of %3.")
                                   .arg(change_text(f.value), scp_share(100 - f.a), span);
        }
        case Kind::Speeding: {
            const an::SeriesHeading& h = c.heading;
            const QString usual = tr("The gap between the two is larger than usual: half of the time it is under %1.")
                                      .arg(size_text(h.usual_gap, true));
            if (h.basis == an::SeriesHeading::Basis::YearlyShift) {
                *basis = h.months == 12 ? usual
                                        : tr("Both compare with a year earlier, so the season drops out.") +
                                              QLatin1Char(' ') + usual;
                return h.months == 12 ? tr("%1: %2 in the latest year after %3 in the one before.")
                                            .arg(pace_word(), change_text(h.year), change_text(h.year_earlier))
                                      : tr("%1: %2 on the year now, %3 three months earlier.")
                                            .arg(pace_word(), change_text(h.year), change_text(h.year_earlier));
            }
            *basis = usual;
            return h.annualised ? tr("%1: the last 3 months ran at %2 a year, the last 12 at %3.")
                                      .arg(pace_word(), change_text(h.recent_yearly), change_text(h.year))
                                : tr("%1: %2 in the last 3 months, %3 in the last 12.")
                                      .arg(pace_word(), change_text(h.recent), change_text(h.year));
        }
        case Kind::TurnedDown:
        case Kind::TurnedUp: {
            const bool high = f.kind == Kind::TurnedDown;
            *basis = w ? tr("A turn counts from a move of %1, one standard deviation of %2.")
                             .arg(size_text(w->sd, change), window)
                       : QString();
            if (w && std::isfinite(w->pending.x) && w->pending.x > f.x && w->pending.x < c.latest_x) {
                *basis = (high ? tr("Lowest since: %1 (%2).") : tr("Highest since: %1 (%2)."))
                             .arg(measure_text(w->pending.value, change), period_text(w->pending.x)) +
                         QLatin1Char(' ') + *basis;
            }
            const QString when = period_text(f.x);
            const QString then = measure_text(f.value, change);
            if (change)
                return high ? tr("The change on the year has come down from %1 (%2) to %3.").arg(then, when, now)
                            : tr("The change on the year has come up from %1 (%2) to %3.").arg(then, when, now);
            return high ? tr("Down from its high of %1 (%2) to %3.").arg(then, when, now)
                        : tr("Up from its low of %1 (%2) to %3.").arg(then, when, now);
        }
        case Kind::SeasonAhead: {
            const an::Effect& e = c.season.by_slot.at(f.n);
            *basis = (e.median >= 0 ? tr("It rose in %1 of %2 years.").arg(e.up).arg(e.n)
                                    : tr("It fell in %1 of %2 years.").arg(e.n - e.up).arg(e.n)) +
                     QLatin1Char(' ') +
                     (c.season.parts == 4 ? tr("The calendar explains %1 of the changes from quarter to quarter.")
                                          : tr("The calendar explains %1 of the changes from month to month."))
                         .arg(scp_share(100 * c.season.explained));
            const QString slot = slot_text(f.n, false);
            const QString usual = change_text(f.value);
            // A mean less than two standard errors from zero has no direction.
            if (!(std::abs(e.t) >= 2))
                return tr("The season is quiet next: %1 usually brings %2.").arg(slot, usual);
            return f.value >= 0 ? tr("The season points up next: %1 usually brings %2.").arg(slot, usual)
                                : tr("The season points down next: %1 usually brings %2.").arg(slot, usual);
        }
        case Kind::NoSeason:
            *basis = tr("%1 changes in %2 years: the months differ no more than chance allows.")
                         .arg(fmt::number(f.n, 0))
                         .arg(f.years);
            return tr("No season found, so months can be compared as they are.");
        case Kind::UnusualStep: {
            const an::SeriesStep& s = c.step;
            const QString when = period_text(c.latest_x);
            *basis = tr("Compared with %1 earlier steps; %2 of them were less unusual.")
                         .arg(fmt::number(f.n, 0), scp_share(f.a));
            return s.same_slot ? tr("Out of season (%1): %2, where %3 is usual.")
                                     .arg(when, change_text(s.change), change_text(s.usual))
                               : tr("An unusual last step (%1): %2, where %3 is usual.")
                                     .arg(when, change_text(s.change), change_text(s.usual));
        }
        case Kind::Overdue:
            *basis = tr("That period ended %1 days ago. The series may have ended or been replaced.")
                         .arg(fmt::number(f.a, 0));
            return tr("Nothing newer than %1.").arg(period_text(c.latest_x));
    }
    return {};
}

void SeriesContextPanel::render_readings() {
    using Kind = an::ContextFact::Kind;
    using Tone = ui::Insight::Tone;
    QVector<ui::Insight> out;
    const QVector<an::ContextFact> facts = an::context_facts(context_);
    for (const an::ContextFact& f : facts) {
        ui::Insight i;
        i.weight = f.weight;
        i.headline = sentence(f, &i.detail);
        switch (f.kind) {
            case Kind::Overdue:
            case Kind::UnusualStep:
            case Kind::TooFew:
                i.tone = Tone::Caution;
                break;
            case Kind::TurnedDown:
                i.tone = Tone::Down;
                break;
            case Kind::TurnedUp:
                i.tone = Tone::Up;
                break;
            case Kind::Speeding: {
                const an::SeriesHeading& h = context_.heading;
                i.tone =
                    (h.basis == an::SeriesHeading::Basis::ShortPace ? h.recent : h.gap) >= 0 ? Tone::Up : Tone::Down;
                break;
            }
            case Kind::BigYearMove:
                i.tone = f.value >= 0 ? Tone::Up : Tone::Down;
                break;
            case Kind::SeasonAhead:
                if (std::abs(context_.season.by_slot.at(f.n).t) >= 2)
                    i.tone = f.value >= 0 ? Tone::Up : Tone::Down;
                break;
            case Kind::High:
            case Kind::Low:
            case Kind::Middle:
            case Kind::HighNowLowLong:
            case Kind::LowNowHighLong:
            case Kind::NoSeason:
                break;
        }
        out.append(i);
    }
    readings_->set_insights(out);
    readings_->set_empty_text(empty_text_.isEmpty() ? tr("The readings follow when a dated series is loaded.")
                                                    : empty_text_);
    fit_side();
}

// ── Language ─────────────────────────────────────────────────────────────────

void SeriesContextPanel::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(e);
}

void SeriesContextPanel::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    fit_side();
}

void SeriesContextPanel::retranslate() {
    const auto tile = [this](const char* key, const QString& label, const QString& tip) {
        ui::StatTile* t = tiles_->tile(QString::fromLatin1(key));
        t->set_label(label);
        t->set_tooltip_text(tip);
    };
    tile("latest", tr("LATEST"), tr("The latest reported value. Projections never count as the latest."));
    tile("year", tr("ON THE YEAR"),
         tr("Change on the same period a year before. Percentages change in percentage points, levels in percent."));
    tile("pace", tr("LAST 3 MONTHS"),
         tr("The pace of the last months against that of the year. Data with a season is compared through its yearly "
            "change, because three months would show the calendar, not the trend."));
    tile("turn", tr("LAST TURN"),
         tr("The last high or low that was followed by a move of at least one standard deviation the other way."));
    tile("range", tr("HIGHEST"), tr("The two ends of the window that the readings speak of."));
    tile("season", tr("SEASON AHEAD"),
         tr("What the next month or quarter usually brings, when the calendar moves this series by more than chance."));
    chart_header_->set_title(tr("Against its past"));
    season_header_->set_title(tr("Usual year"));
    readings_header_->set_title(tr("What stands out"));
    ranges_header_->set_title(tr("High or low?"));
    level_btn_->setText(tr("LEVEL"));
    change_btn_->setText(tr("ON THE YEAR"));
    level_btn_->setToolTip(tr("Show the values as reported"));
    change_btn_->setToolTip(tr("Show the change on the same period a year before"));
    picker_->setAccessibleName(tr("Series"));
    chart_->setAccessibleName(tr("The series with its usual range and turning points"));
    season_->setAccessibleName(tr("Usual change by month or quarter"));
    readings_->setAccessibleName(tr("What stands out"));
    level_ranges_->setAccessibleName(tr("The level against earlier years"));
    change_ranges_->setAccessibleName(tr("The change on the year against earlier years"));
    for (ui::RangeRows* r : {level_ranges_, change_ranges_})
        r->set_range_names(tr("5–95% of values"), tr("Middle half"));
    render();
}

} // namespace fincept::screens
