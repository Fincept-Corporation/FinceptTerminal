#include "screens/calendars/CalendarScoreboards.h"

#include "core/instrument/VenueSymbols.h"
#include "ui/charts/BarChart.h"
#include "ui/charts/DistributionChart.h"
#include "ui/charts/RangeRows.h"
#include "ui/formatting/DateFormat.h"
#include "ui/formatting/FormatWidgets.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/InsightList.h"
#include "ui/widgets/KpiStrip.h"
#include "ui/widgets/PanelHeader.h"
#include "ui/widgets/StatTile.h"

#include <QEvent>
#include <QFontMetrics>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QResizeEvent>
#include <QScrollArea>
#include <QTableWidget>
#include <QTimeZone>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::screens {

namespace fmt = fincept::ui::formatting;
namespace eq = fincept::services::equity;

namespace {

/// Surprises beyond this are drawn at the edge of the picture: one of +400 % would flatten the rest.
constexpr double kCsbEdge = 50;
constexpr int kCsbMinSpread = 8; ///< percentages behind a picture of how they are spread
constexpr int kCsbMinShare = 5;  ///< reports behind a share in percent
constexpr int kCsbNarrow = 760;  ///< width below which the cards stand in one column

QString csb_sheet() {
    return QStringLiteral(
               "#csbRoot{background:%1;}#csbCard{background:%2;border:1px solid %3;}"
               "QScrollArea#csbScroll{background:transparent;border:none;}"
               "QWidget#csbScrollBody{background:transparent;}"
               "QTableWidget#csbTable{background:%2;alternate-background-color:%1;color:%4;border:none;"
               "font-size:%5px;}QTableWidget#csbTable::item{padding:2px 8px;}"
               "#csbTable QHeaderView::section{background:%2;color:%6;border:none;border-bottom:1px solid %3;"
               "padding:4px 8px;font-size:%7px;font-weight:700;}")
        .arg(ui::colors::BG_BASE(), ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM(), ui::colors::TEXT_PRIMARY(),
             ui::fonts::px(-3), ui::colors::TEXT_TERTIARY(), ui::fonts::px(-4));
}

QFrame* csb_card(QWidget* parent, ui::PanelHeader** header, QVBoxLayout** inner) {
    auto* frame = new QFrame(parent);
    frame->setObjectName(QStringLiteral("csbCard"));
    *inner = new QVBoxLayout(frame);
    (*inner)->setContentsMargins(1, 1, 1, 1);
    (*inner)->setSpacing(0);
    *header = new ui::PanelHeader(QString(), frame);
    (*header)->badge_label()->setMinimumWidth(1); // the first thing to give way in a narrow card
    (*inner)->addWidget(*header);
    return frame;
}

/// `content` in a transparent scroll area that only scrolls down.
QScrollArea* csb_scrolled(QWidget* parent, QWidget* content) {
    auto* scroll = new QScrollArea(parent);
    scroll->setObjectName(QStringLiteral("csbScroll"));
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* body = new QWidget;
    body->setObjectName(QStringLiteral("csbScrollBody"));
    auto* v = new QVBoxLayout(body);
    v->setContentsMargins(0, 2, 0, 2);
    v->addWidget(content);
    v->addStretch(1);
    scroll->setWidget(body);
    return scroll;
}

QString csb_symbol(const QString& symbol) {
    const QString d = core::instrument::display_symbol(symbol);
    return d.isEmpty() ? symbol : d;
}

QString csb_pct(double v) {
    return fmt::pct(v, std::abs(v) < 9.95 ? 1 : 0);
}

/// A value of an economic release: the source gives no unit, so only its own digits are shown.
QString csb_value(double v) {
    return fmt::quantity(v, 3);
}

QString csb_difference(double v) {
    return v > 0 ? QLatin1Char('+') + csb_value(v) : csb_value(v);
}

QString csb_day(const QDate& d) {
    return fmt::axis_label_daily(QDateTime(d, QTime(0, 0), QTimeZone::UTC).toSecsSinceEpoch(), qint64{30} * 86400);
}

void csb_say(QVector<ui::Insight>* out, double weight, const QString& headline, const QString& detail) {
    ui::Insight i;
    i.weight = weight;
    i.headline = headline;
    i.detail = detail;
    out->append(i);
}

} // namespace

// ── Earnings ─────────────────────────────────────────────────────────────────

EarningsScoreboard::EarningsScoreboard(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("csbRoot"));
    setAttribute(Qt::WA_StyledBackground, true);
    setStyleSheet(csb_sheet()); // the only sheet, before any child exists
    setMinimumSize(420, 260);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(4);
    tiles_ = new ui::KpiStrip(this);
    for (const char* key : {"reported", "beat", "line", "missed", "median"})
        tiles_->add_tile(QString::fromLatin1(key), QString());
    root->addWidget(tiles_);
    grid_ = new QGridLayout;
    grid_->setSpacing(4);
    root->addLayout(grid_, 1);

    QVBoxLayout* inner = nullptr;
    spread_card_ = csb_card(this, &spread_header_, &inner);
    spread_ = new ui::DistributionChart(this);
    spread_->set_signed_colors(true);
    spread_->set_show_percent(false);
    spread_->set_value_formatter([](double v) { return fmt::pct(v, 0); });
    inner->addWidget(spread_, 1);

    largest_card_ = csb_card(this, &largest_header_, &inner);
    largest_ = new ui::RangeRows(this);
    largest_->set_scale(ui::RangeRows::Scale::Shared);
    largest_->set_reference(0);
    largest_->set_value_formatter([](double v) { return fmt::pct(v, 0); });
    inner->addWidget(largest_, 1);
    connect(largest_, &ui::RangeRows::row_double_clicked, this, &EarningsScoreboard::symbol_activated);

    days_card_ = csb_card(this, &days_header_, &inner);
    days_ = new ui::BarChart(this);
    days_->set_mode(ui::BarChart::Mode::Stacked);
    days_->set_show_values(true);
    // Reports are counted in whole numbers; ticks between them stay blank.
    days_->set_value_formatter(
        [](double v) { return std::abs(v - std::round(v)) < 1e-9 ? fmt::number(v, 0) : QString(); });
    inner->addWidget(days_, 1);

    readings_card_ = csb_card(this, &readings_header_, &inner);
    readings_ = new ui::InsightList;
    inner->addWidget(csb_scrolled(this, readings_), 1);

    fmt::on_format_changed(this, [this]() { render(); });
    // The day bars hold theme colours.
    connect(&ui::ThemeManager::instance(), &ui::ThemeManager::appearance_settled, this, [this]() { render_days(); });
    retranslate();
}

void EarningsScoreboard::set_reports(const QVector<eq::ReportRow>& reports, const CalendarPageInfo& page) {
    reports_ = reports;
    page_ = page;
    score_ = eq::earnings_score(reports);
    arrange();
    layout()->activate(); // the card's height decides how many lines fit
    render();
}

QString EarningsScoreboard::missing() const {
    if (reports_.isEmpty())
        return tr("No reports on this page.");
    if (score_.judged() + score_.no_estimate == 0)
        return tr("None of these companies has reported yet. Choose earlier dates to see results.");
    if (score_.small_estimates > 0)
        return tr("Every estimate on this page is below %1 per share: no percentage means anything there.")
            .arg(fmt::number(eq::kSmallEstimate, 2));
    return tr("None of the reports has an estimate to compare with.");
}

void EarningsScoreboard::render() {
    render_tiles();
    render_spread();
    render_largest();
    render_days();
    render_readings();
}

void EarningsScoreboard::render_tiles() {
    const eq::EarningsScore& s = score_;
    const auto set = [this](const char* key, const QString& value, const QString& sub) {
        ui::StatTile* t = tiles_->tile(QString::fromLatin1(key));
        t->set_value(value);
        t->set_sub_label(sub);
    };
    // A share of one or two reports would look like more than it is: then the count itself.
    const bool enough = s.judged() >= kCsbMinShare;
    const auto part = [&](const char* key, int n) {
        set(key,
            s.judged() == 0 ? fmt::placeholder()
            : enough        ? fmt::pct(100.0 * n / s.judged(), 0, false)
                            : QString::number(n),
            s.judged() == 0 ? QString()
            : enough        ? tr("%1 of %2").arg(n).arg(s.judged())
                            : tr("of %1: too few for a share").arg(s.judged()));
    };
    set("reported", QString::number(s.judged() + s.no_estimate), tr("of %1 on this page").arg(s.companies));
    part("beat", s.beat);
    part("line", s.in_line);
    part("missed", s.missed);
    set("median", std::isfinite(s.median) ? csb_pct(s.median) : fmt::placeholder(),
        std::isfinite(s.q1) ? tr("half: %1 to %2").arg(csb_pct(s.q1), csb_pct(s.q3)) : QString());
}

void EarningsScoreboard::render_spread() {
    QVector<double> shown;
    int beyond = 0;
    for (int at : std::as_const(score_.by_surprise)) {
        const double v = score_.rows.at(at).surprise;
        beyond += std::abs(v) > kCsbEdge ? 1 : 0;
        shown.append(std::clamp(v, -kCsbEdge, kCsbEdge));
    }
    const bool enough = shown.size() >= kCsbMinSpread;
    spread_->clear_markers();
    if (enough) {
        const auto [lo, hi] = std::minmax_element(shown.cbegin(), shown.cend());
        spread_->set_samples(shown, std::clamp(static_cast<int>(std::lround((*hi - *lo) / 5)), 5, 20));
        spread_->add_marker(std::clamp(score_.median, -kCsbEdge, kCsbEdge), tr("Median"),
                            ui::DistributionChart::MarkerRole::Median);
    } else {
        spread_->set_samples({});
    }
    spread_->set_state(
        enough ? ui::PaintedChart::Ready : ui::PaintedChart::Empty,
        score_.measured > 0
            ? tr("Needs %1 reports with a percentage; this page has %2.").arg(kCsbMinSpread).arg(score_.measured)
            : missing());
    spread_header_->set_badge(enough && beyond > 0 ? tr("beyond %1: %2").arg(fmt::pct(kCsbEdge, 0, false)).arg(beyond)
                                                   : QString());
}

void EarningsScoreboard::render_largest() {
    // As many as fit, the most surprising first, then in order of the surprise.
    const int line = QFontMetrics(ui::fonts::font(-2)).height() + 8;
    const int most =
        std::clamp((largest_card_->height() - ui::PanelHeader::strip_height() - 2 * line - 6) / line, 4, 12);
    QVector<int> picked = score_.by_surprise;
    std::stable_sort(picked.begin(), picked.end(), [this](int a, int b) {
        return std::abs(score_.rows.at(a).surprise) > std::abs(score_.rows.at(b).surprise);
    });
    if (picked.size() > most)
        picked.resize(most);
    std::stable_sort(picked.begin(), picked.end(),
                     [this](int a, int b) { return score_.rows.at(a).surprise > score_.rows.at(b).surprise; });

    // One surprise of several hundred percent would flatten all others: beyond 100 % the dot stands at the edge.
    double lo = 0;
    double hi = 0;
    for (int at : std::as_const(picked)) {
        lo = std::max(-100.0, std::min(lo, score_.rows.at(at).surprise));
        hi = std::min(100.0, std::max(hi, score_.rows.at(at).surprise));
    }
    QVector<ui::RangeRow> rows;
    for (int at : std::as_const(picked)) {
        const eq::ReportScore& s = score_.rows.at(at);
        const eq::ReportRow& r = reports_.at(s.index);
        const double drawn = std::clamp(s.surprise, lo, hi);
        ui::RangeRow row;
        row.id = r.symbol;
        row.label = r.symbol.isEmpty() ? r.company : csb_symbol(r.symbol);
        row.sublabel = r.symbol.isEmpty() ? QString() : r.company;
        row.low = std::min(0.0, drawn);
        row.high = std::max(0.0, drawn);
        row.current = drawn;
        row.tone = s.outcome == eq::ReportOutcome::Beat     ? ui::RangeRow::Tone::Up
                   : s.outcome == eq::ReportOutcome::Missed ? ui::RangeRow::Tone::Down
                                                            : ui::RangeRow::Tone::Neutral;
        row.value_text = csb_pct(s.surprise);
        // Whole numbers where a share earns hundreds (yen, won).
        const auto eps = [](double v) { return fmt::number(v, std::abs(v) >= 100 ? 0 : 2); };
        row.note = QStringLiteral("%1 → %2").arg(eps(r.estimate), eps(r.actual));
        if (!r.company.isEmpty())
            row.details.append({tr("Company"), r.company});
        row.details.append({tr("Estimate per share"), eps(r.estimate)});
        row.details.append({tr("Reported per share"), eps(r.actual)});
        if (r.day.isValid())
            row.details.append({tr("Day"), fmt::calendar_date(r.day)});
        rows.append(row);
    }
    const double pad = std::max(1.0, (hi - lo) * 0.04);
    largest_->set_axis_range(lo < 0 ? lo - pad : 0, hi + pad);
    largest_->set_rows(rows);
    largest_->set_state(rows.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready, missing());
}

void EarningsScoreboard::render_days() {
    struct Part {
        QString name;
        QColor color;
        int eq::ReportDay::*count;
    };
    // What is to come steps back behind the results.
    const Part parts[] = {
        {tr("Beat"), QColor(ui::colors::POSITIVE()), &eq::ReportDay::beat},
        {tr("In line"), QColor(ui::colors::TEXT_TERTIARY()), &eq::ReportDay::in_line},
        {tr("Missed"), QColor(ui::colors::NEGATIVE()), &eq::ReportDay::missed},
        {tr("To come"), ui::colors::tint_color(ui::colors::chart_color(1), 0.55), &eq::ReportDay::waiting},
    };
    QStringList names;
    for (const eq::ReportDay& d : std::as_const(score_.days))
        names.append(csb_day(d.day));
    QVector<ui::BarSeries> series;
    for (const Part& part : parts) {
        ui::BarSeries one{part.name, {}, part.color};
        bool any = false;
        for (const eq::ReportDay& d : std::as_const(score_.days)) {
            one.values.append(d.*part.count);
            any = any || d.*part.count > 0;
        }
        if (any)
            series.append(one);
    }
    days_->set_categories(names);
    days_->set_series(series);
    days_->set_show_legend(!series.isEmpty());
    days_->set_state(series.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready,
                     tr("No reports on this page."));
}

void EarningsScoreboard::render_readings() {
    const eq::EarningsScore& s = score_;
    QVector<ui::Insight> out;
    if (page_.events > 0) {
        const QString span = tr("%1 to %2").arg(fmt::calendar_date(page_.from), fmt::calendar_date(page_.to));
        const QString filter =
            page_.filter.isEmpty() ? QString() : QLatin1Char(' ') + tr("Filter: %1.").arg(page_.filter);
        if (page_.total > page_.events)
            csb_say(&out, 10,
                    tr("One page, not the season: %1 of the %2 events from %3.")
                        .arg(page_.events)
                        .arg(page_.total)
                        .arg(span),
                    tr("The shares are of this page only; the other pages can differ.") + filter);
        else
            csb_say(&out, 10, tr("These are all events from %1, not the season.").arg(span),
                    tr("Which companies report on a few days is not a sample of all.") + filter);
    }
    // The tiles have the counts; a reading only says what they do not.
    if (s.judged() > 0)
        csb_say(
            &out, 9, tr("A miss says more than a beat."),
            tr("Estimates are often lowered before the report, so in an ordinary quarter most companies beat them."));
    if (s.waiting > 0) {
        const auto fewer = [](const eq::ReportDay& x, const eq::ReportDay& y) { return x.waiting < y.waiting; };
        const auto busiest = std::max_element(s.days.cbegin(), s.days.cend(), fewer);
        const bool alone = busiest != s.days.cend() &&
                           std::count_if(s.days.cbegin(), s.days.cend(),
                                         [&](const eq::ReportDay& d) { return d.waiting == busiest->waiting; }) == 1;
        if (alone)
            csb_say(&out, 8, tr("The busiest day still to come: %1.").arg(fmt::calendar_date(busiest->day)), QString());
    }
    if (s.small_estimates > 0)
        csb_say(&out, 7, tr("Without a percentage: %1.").arg(s.small_estimates),
                tr("Their estimate is below %1 per share, where a cent is a large percentage. They count as beat or "
                   "missed by the difference, and are left out of the median and the pictures.")
                    .arg(fmt::number(eq::kSmallEstimate, 2)));
    if (s.no_estimate > 0)
        csb_say(&out, 6, tr("Reported without an estimate to compare with: %1.").arg(s.no_estimate), QString());
    readings_->set_insights(out);
    readings_->set_empty_text(tr("Load a page of the calendar first."));
}

void EarningsScoreboard::arrange() {
    // Nothing reported yet: only the days to come and what is known about them.
    const bool results = score_.judged() > 0;
    const bool narrow = width() < kCsbNarrow;
    const int wanted = (results ? 2 : 0) + (narrow ? 1 : 0);
    if (wanted == layout_)
        return;
    layout_ = wanted;
    const QVector<QFrame*> cards{spread_card_, largest_card_, days_card_, readings_card_};
    for (QFrame* f : cards)
        grid_->removeWidget(f);
    spread_card_->setVisible(results && !narrow);
    largest_card_->setVisible(results);
    if (results) {
        if (!narrow)
            grid_->addWidget(spread_card_, 0, 0);
        grid_->addWidget(largest_card_, 0, narrow ? 0 : 1);
    }
    const int row = results ? 1 : 0;
    grid_->addWidget(days_card_, row, 0);
    grid_->addWidget(readings_card_, narrow ? row + 1 : row, narrow ? 0 : 1);
    grid_->setColumnStretch(0, 1);
    grid_->setColumnStretch(1, narrow ? 0 : 1);
    for (int r = 0; r < 3; ++r)
        grid_->setRowStretch(r, r <= (narrow ? row + 1 : row) ? 1 : 0);
}

void EarningsScoreboard::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    arrange();
    layout()->activate(); // the card's new height decides how many lines fit
    render_largest();
}

void EarningsScoreboard::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(e);
}

void EarningsScoreboard::retranslate() {
    const auto tile = [this](const char* key, const QString& label, const QString& tip) {
        ui::StatTile* t = tiles_->tile(QString::fromLatin1(key));
        t->set_label(label);
        t->set_tooltip_text(tip);
    };
    tile("reported", tr("REPORTED"),
         tr("Companies with a result. A report listed twice, as announcement and as call, counts once."));
    tile("beat", tr("BEAT"), tr("Earnings per share more than 1% above the analysts' estimate."));
    tile("line", tr("IN LINE"),
         tr("Earnings per share within 1% of the estimate, or within half a cent of a very small one."));
    tile("missed", tr("MISSED"), tr("Earnings per share more than 1% below the estimate."));
    tile("median", tr("MEDIAN SURPRISE"),
         tr("Half of the reports did better against their estimate, half worse. Tiny estimates are left out."));
    spread_header_->set_title(tr("How far from the estimate"));
    largest_header_->set_title(tr("Largest surprises"));
    days_header_->set_title(tr("Day by day"));
    readings_header_->set_title(tr("How to read this page"));
    largest_->set_headings(tr("Company"), tr("Miss … beat"), tr("Surprise"), tr("Estimate → actual"));
    largest_->set_range_names(tr("From the estimate to the result"), QString());
    spread_->setAccessibleName(tr("How far the results are from the estimates"));
    largest_->setAccessibleName(tr("Largest surprises"));
    days_->setAccessibleName(tr("Beats, misses and reports to come by day"));
    readings_->setAccessibleName(tr("How to read this page"));
    render();
}

// ── Economic releases ────────────────────────────────────────────────────────

ReleaseScoreboard::ReleaseScoreboard(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("csbRoot"));
    setAttribute(Qt::WA_StyledBackground, true);
    setStyleSheet(csb_sheet()); // the only sheet, before any child exists
    setMinimumSize(420, 260);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(4);
    tiles_ = new ui::KpiStrip(this);
    for (const char* key : {"released", "above", "same", "below", "revised"})
        tiles_->add_tile(QString::fromLatin1(key), QString());
    root->addWidget(tiles_);
    auto* row = new QHBoxLayout;
    row->setSpacing(4);
    root->addLayout(row, 1);

    QVBoxLayout* inner = nullptr;
    row->addWidget(csb_card(this, &gaps_header_, &inner), 3);
    gaps_ = new ui::RangeRows;
    gaps_->set_value_formatter([](double v) { return csb_value(v); });
    inner->addWidget(csb_scrolled(this, gaps_), 1);

    auto* side = new QVBoxLayout;
    side->setSpacing(4);
    row->addLayout(side, 2);
    side->addWidget(csb_card(this, &revisions_header_, &inner), 3);
    revisions_ = new QTableWidget(this);
    revisions_->setObjectName(QStringLiteral("csbTable"));
    revisions_->setColumnCount(4);
    revisions_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    revisions_->setSelectionMode(QAbstractItemView::NoSelection);
    revisions_->setFocusPolicy(Qt::TabFocus);
    revisions_->setShowGrid(false);
    revisions_->setAlternatingRowColors(true);
    revisions_->setWordWrap(false);
    revisions_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    revisions_->verticalHeader()->hide();
    revisions_->horizontalHeader()->setHighlightSections(false);
    inner->addWidget(revisions_, 1);
    side->addWidget(csb_card(this, &readings_header_, &inner), 3);
    readings_ = new ui::InsightList;
    inner->addWidget(csb_scrolled(this, readings_), 1);

    fmt::on_format_changed(this, [this]() { render(); });
    retranslate();
}

void ReleaseScoreboard::set_releases(const QVector<eq::ReleaseRow>& releases, const CalendarPageInfo& page) {
    releases_ = releases;
    page_ = page;
    score_ = eq::release_score(releases);
    render();
}

QString ReleaseScoreboard::name_of(const eq::ReleaseRow& r) const {
    return r.period.isEmpty() ? r.event : QStringLiteral("%1 (%2)").arg(r.event, r.period);
}

void ReleaseScoreboard::render() {
    const eq::ReleaseScore& s = score_;
    const auto set = [this](const char* key, const QString& value, const QString& sub) {
        ui::StatTile* t = tiles_->tile(QString::fromLatin1(key));
        t->set_value(value);
        t->set_sub_label(sub);
    };
    const QString of = tr("of %1 compared").arg(s.compared);
    const auto count = [&s](int n) { return s.compared > 0 ? QString::number(n) : fmt::placeholder(); };
    set("released", QString::number(s.released), tr("of %1 on this page").arg(s.releases));
    set("above", count(s.above), of);
    set("same", count(s.as_expected), of);
    set("below", count(s.below), of);
    set("revised", QString::number(s.revised_up + s.revised_down),
        tr("up %1, down %2").arg(s.revised_up).arg(s.revised_down));

    QVector<ui::RangeRow> rows;
    for (const eq::ReleaseScoreRow& g : s.gaps) {
        const eq::ReleaseRow& r = releases_.at(g.index);
        ui::RangeRow row;
        row.label = name_of(r);
        row.sublabel = r.region;
        if (std::isfinite(r.prior)) {
            row.low = std::min(r.prior, r.consensus);
            row.high = std::max(r.prior, r.consensus);
            row.details.append({tr("Value before"), csb_value(r.prior)});
        }
        row.box_low = std::min(r.consensus, r.actual);
        row.box_high = std::max(r.consensus, r.actual);
        row.current = r.actual;
        row.tone = g.gap == 0 ? ui::RangeRow::Tone::Neutral : ui::RangeRow::Tone::Accent;
        row.value_text = csb_value(r.actual);
        row.note = g.gap == 0 ? tr("as expected") : csb_difference(g.gap);
        row.details.append({tr("Consensus"), csb_value(r.consensus)});
        if (r.at.isValid())
            row.details.append({tr("Released"), fmt::date_time(r.at)});
        rows.append(row);
    }
    gaps_->set_rows(rows);
    gaps_->set_state(rows.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready,
                     s.releases == 0   ? tr("No releases with figures on this page.")
                     : s.released == 0 ? tr("None of these releases is out yet. Choose earlier dates to see results.")
                                       : tr("None of the releases has a consensus to compare with."));

    revisions_->verticalHeader()->setDefaultSectionSize(QFontMetrics(ui::fonts::font(-3)).height() + 8);
    revisions_->setRowCount(static_cast<int>(s.revisions.size()));
    for (int i = 0; i < s.revisions.size(); ++i) {
        const eq::ReleaseRow& r = releases_.at(s.revisions.at(i).index);
        const QString name = r.region.isEmpty() ? name_of(r) : QStringLiteral("%1  %2").arg(r.region, name_of(r));
        const QString cells[] = {name, csb_value(r.revised_from), csb_value(r.prior),
                                 csb_difference(s.revisions.at(i).revision)};
        for (int c = 0; c < 4; ++c) {
            auto* item = new QTableWidgetItem(cells[c]);
            item->setTextAlignment((c == 0 ? Qt::AlignLeft : Qt::AlignRight) | Qt::AlignVCenter);
            if (c == 0)
                item->setToolTip(name);
            revisions_->setItem(i, c, item);
        }
    }
    revisions_header_->set_badge(s.revisions.isEmpty() ? tr("none on this page") : QString::number(s.revisions.size()));

    QVector<ui::Insight> out;
    if (page_.events > 0) {
        const QString span = tr("%1 to %2").arg(fmt::calendar_date(page_.from), fmt::calendar_date(page_.to));
        const QString filter = page_.filter.isEmpty() ? QString() : tr("Filter: %1.").arg(page_.filter);
        csb_say(
            &out, 10,
            page_.total > page_.events
                ? tr("One page of several: %1 of the %2 events from %3.").arg(page_.events).arg(page_.total).arg(span)
                : tr("All events from %1.").arg(span),
            filter);
    }
    if (s.compared > 0) {
        csb_say(&out, 9, tr("Higher is not better by itself."),
                tr("For unemployment, claims or prices it is the other way round, so nothing here is green or red."));
        csb_say(&out, 8, tr("Listed by time, not by size."),
                tr("The calendar does not name the unit of a release, so the differences of two releases cannot be "
                   "compared."));
    }
    readings_->set_insights(out);
    readings_->set_empty_text(tr("Load a page of the calendar first."));
}

void ReleaseScoreboard::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(e);
}

void ReleaseScoreboard::retranslate() {
    const auto tile = [this](const char* key, const QString& label, const QString& tip) {
        ui::StatTile* t = tiles_->tile(QString::fromLatin1(key));
        t->set_label(label);
        t->set_tooltip_text(tip);
    };
    tile("released", tr("RELEASED"), tr("Releases with a figure. Speeches and holidays are not counted."));
    tile("above", tr("ABOVE THE CONSENSUS"),
         tr("Higher than the economists' consensus. Whether that is good depends on the release."));
    tile("same", tr("AS EXPECTED"), tr("Equal to the consensus in the digits that are published."));
    tile("below", tr("BELOW THE CONSENSUS"),
         tr("Lower than the economists' consensus. Whether that is good depends on the release."));
    tile("revised", tr("EARLIER VALUE REVISED"), tr("The value of the period before was changed with this release."));
    gaps_header_->set_title(tr("Released against expected"));
    revisions_header_->set_title(tr("Earlier values that were revised"));
    readings_header_->set_title(tr("How to read this page"));
    gaps_->set_headings(tr("Release"), tr("Expected → actual"), tr("Actual"), tr("Difference"));
    gaps_->set_range_names(tr("Value before … consensus"), tr("Consensus … actual"));
    gaps_->setAccessibleName(tr("Released against expected"));
    revisions_->setAccessibleName(tr("Earlier values that were revised"));
    readings_->setAccessibleName(tr("How to read this page"));
    revisions_->setHorizontalHeaderLabels({tr("RELEASE"), tr("FIRST"), tr("NOW"), tr("CHANGE")});
    for (int c = 0; c < revisions_->columnCount(); ++c) {
        revisions_->horizontalHeader()->setSectionResizeMode(c, c == 0 ? QHeaderView::Stretch
                                                                       : QHeaderView::ResizeToContents);
        revisions_->horizontalHeaderItem(c)->setTextAlignment((c == 0 ? Qt::AlignLeft : Qt::AlignRight) |
                                                              Qt::AlignVCenter);
    }
    render();
}

} // namespace fincept::screens
