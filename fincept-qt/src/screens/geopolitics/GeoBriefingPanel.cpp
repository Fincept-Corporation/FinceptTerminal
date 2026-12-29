#include "screens/geopolitics/GeoBriefingPanel.h"

#include "ui/charts/BarChart.h"
#include "ui/charts/RangeRows.h"
#include "ui/formatting/DateFormat.h"
#include "ui/formatting/FormatWidgets.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/InsightList.h"
#include "ui/widgets/KpiStrip.h"
#include "ui/widgets/PanelHeader.h"
#include "ui/widgets/StatTile.h"
#include "ui/widgets/map/GeoBaseMap.h"

#include <QEvent>
#include <QFrame>
#include <QGridLayout>
#include <QResizeEvent>
#include <QScrollArea>
#include <QTimeZone>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::screens {

namespace fmt = fincept::ui::formatting;
namespace geo = fincept::services::geo;
using geo::EventNature;

namespace {

constexpr int kGbpWide = 1000;  ///< from this width on the three cards stand in one row
constexpr int kGbpReports = 20; ///< reports behind a statement about their sources
constexpr double kGbpOneSource = 0.4;
constexpr double kGbpByLuck = 0.05; ///< a change that luck alone gives less often than this is called one

QString gbp_sheet() {
    return QStringLiteral("#gbpRoot{background:%1;}#gbpCard{background:%2;border:1px solid %3;}"
                          "QScrollArea#gbpScroll{background:transparent;border:none;}"
                          "QWidget#gbpScrollBody{background:transparent;}")
        .arg(ui::colors::BG_BASE(), ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM());
}

/// What the ships that pass a strait mostly carry.
QString gbp_cargo(const QString& strait) {
    struct Row {
        const char* name;
        const char* cargo;
    };
    static constexpr Row kRows[] = {
        {"Strait of Hormuz", QT_TRANSLATE_NOOP("fincept::screens::GeoBriefingPanel", "oil, gas")},
        {"Strait of Malacca", QT_TRANSLATE_NOOP("fincept::screens::GeoBriefingPanel", "oil, containers")},
        {"Singapore Strait", QT_TRANSLATE_NOOP("fincept::screens::GeoBriefingPanel", "oil, containers")},
        {"Suez Canal", QT_TRANSLATE_NOOP("fincept::screens::GeoBriefingPanel", "containers, oil, gas")},
        {"Bab el-Mandeb", QT_TRANSLATE_NOOP("fincept::screens::GeoBriefingPanel", "containers, oil, gas")},
        {"Panama Canal", QT_TRANSLATE_NOOP("fincept::screens::GeoBriefingPanel", "containers, gas, grain")},
        {"Bosporus", QT_TRANSLATE_NOOP("fincept::screens::GeoBriefingPanel", "grain, oil")},
        {"Danish Straits", QT_TRANSLATE_NOOP("fincept::screens::GeoBriefingPanel", "oil")},
        {"Cape of Good Hope", QT_TRANSLATE_NOOP("fincept::screens::GeoBriefingPanel", "the way round Suez")},
        {"Strait of Gibraltar", QT_TRANSLATE_NOOP("fincept::screens::GeoBriefingPanel", "containers, oil, gas")},
        {"Dover Strait", QT_TRANSLATE_NOOP("fincept::screens::GeoBriefingPanel", "containers")},
        {"Taiwan Strait", QT_TRANSLATE_NOOP("fincept::screens::GeoBriefingPanel", "containers")},
        {"Lombok Strait", QT_TRANSLATE_NOOP("fincept::screens::GeoBriefingPanel", "coal, ore")},
        {"Korea Strait", QT_TRANSLATE_NOOP("fincept::screens::GeoBriefingPanel", "containers, oil")},
    };
    for (const Row& r : kRows)
        if (strait == QLatin1String(r.name))
            return GeoBriefingPanel::tr(r.cargo);
    return {};
}

QString gbp_km(double km) {
    return GeoBriefingPanel::tr("%1 km").arg(fmt::number(km, 0));
}

} // namespace

GeoBriefingPanel::GeoBriefingPanel(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("gbpRoot"));
    setAttribute(Qt::WA_StyledBackground, true);
    setStyleSheet(gbp_sheet()); // the only sheet, before any child exists
    for (const auto& s : ui::map::maritime_chokepoints())
        straits_.append({s.name, s.lat, s.lng});

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(4, 4, 4, 4);
    root->setSpacing(4);
    tiles_ = new ui::KpiStrip(this);
    for (const char* key : {"incidents", "violent", "half", "lane", "pace"})
        tiles_->add_tile(QString::fromLatin1(key), QString());
    root->addWidget(tiles_);
    grid_ = new QGridLayout;
    grid_->setSpacing(4);
    root->addLayout(grid_, 1);

    const auto card = [this](ui::PanelHeader** header, QWidget* content) {
        auto* frame = new QFrame(this);
        frame->setObjectName(QStringLiteral("gbpCard"));
        auto* v = new QVBoxLayout(frame);
        v->setContentsMargins(1, 1, 1, 1);
        v->setSpacing(0);
        *header = new ui::PanelHeader(QString(), frame);
        (*header)->badge_label()->setMinimumWidth(1); // the first thing to give way in a narrow card
        v->addWidget(*header);
        v->addWidget(content, 1);
        return frame;
    };
    const auto scrolled = [this](QWidget* content) {
        auto* scroll = new QScrollArea(this);
        scroll->setObjectName(QStringLiteral("gbpScroll"));
        scroll->setWidgetResizable(true);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        auto* body = new QWidget;
        body->setObjectName(QStringLiteral("gbpScrollBody"));
        auto* v = new QVBoxLayout(body);
        v->setContentsMargins(0, 2, 0, 2);
        v->addWidget(content);
        v->addStretch(1);
        scroll->setWidget(body);
        return scroll;
    };

    lanes_ = new ui::RangeRows(this);
    lanes_->set_scale(ui::RangeRows::Scale::Shared);
    lanes_->set_value_formatter([](double v) { return fmt::number(v, 0); });
    lanes_card_ = card(&lanes_header_, lanes_);
    connect(lanes_, &ui::RangeRows::row_clicked, this, &GeoBriefingPanel::open_lane);

    time_ = new ui::BarChart(this);
    time_->set_mode(ui::BarChart::Mode::Stacked);
    // Incidents are counted in whole numbers; ticks between them stay blank.
    time_->set_value_formatter(
        [](double v) { return std::abs(v - std::round(v)) < 1e-9 ? fmt::number(v, 0) : QString(); });
    time_card_ = card(&time_header_, time_);

    readings_ = new ui::InsightList;
    readings_card_ = card(&readings_header_, scrolled(readings_));
    connect(readings_, &ui::InsightList::link_clicked, this, &GeoBriefingPanel::open_lane);

    fmt::on_format_changed(this, [this]() { refresh(); }); // the clock may be another one
    // The bars hold colours of the theme.
    connect(&ui::ThemeManager::instance(), &ui::ThemeManager::appearance_settled, this, [this]() { render_time(); });
    retranslate();
}

void GeoBriefingPanel::set_events(const QVector<geo::NewsEvent>& events) {
    events_.clear();
    events_.reserve(events.size());
    for (const geo::NewsEvent& e : events) {
        geo::BriefEvent b;
        b.category = e.event_category;
        b.country = e.country;
        b.city = e.city;
        b.source = e.source;
        if (e.has_coords) {
            b.lat = e.latitude;
            b.lon = e.longitude;
        }
        b.when = geo::event_time(e.extracted_date.isEmpty() ? e.created_at : e.extracted_date);
        events_.append(b);
    }
    brief_ = {}; // its indexes belong to the page before; retranslate() may draw it while hidden
    fresh_ = false;
    if (isVisible())
        refresh();
}

void GeoBriefingPanel::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    if (!fresh_)
        refresh();
}

void GeoBriefingPanel::refresh() {
    const QDateTime now = fmt::to_display_zone(QDateTime::currentDateTimeUtc());
    brief_ = geo::brief_events(events_, straits_, qint64(now.offsetFromUtc()) * 1000);
    fresh_ = true;
    render();
}

void GeoBriefingPanel::open_lane(const QString& id) {
    const int lane = id.toInt();
    if (lane >= 0 && lane < straits_.size())
        emit place_requested(straits_.at(lane).lat, straits_.at(lane).lon);
}

QString GeoBriefingPanel::described(int incident) const {
    const geo::BriefEvent& e = events_.at(brief_.incidents.at(incident).event);
    QString kind = e.category;
    if (kind.endsWith(QLatin1String("_unclassified")))
        kind.chop(13);
    QStringList words{geo::pretty_category(kind)};
    for (const QString& place : {e.city, e.country})
        if (!place.isEmpty() && place.compare(QLatin1String("null"), Qt::CaseInsensitive) != 0)
            words.append(place);
    return words.join(QStringLiteral(", "));
}

void GeoBriefingPanel::render() {
    render_tiles();
    render_lanes();
    render_time();
    render_readings();
}

void GeoBriefingPanel::render_tiles() {
    const geo::EventBrief& b = brief_;
    const auto set = [this](const char* key, const QString& value, const QString& sub) {
        ui::StatTile* t = tiles_->tile(QString::fromLatin1(key));
        t->set_value(value);
        t->set_sub_label(sub);
    };
    const int n = static_cast<int>(b.incidents.size());
    set("incidents", n > 0 ? fmt::number(n, 0) : fmt::placeholder(),
        n > 0 ? tr("from %1 reports").arg(fmt::number(b.reports, 0)) : QString());
    set("violent", n > 0 ? fmt::pct(100.0 * b.violent() / n, 0, false) : fmt::placeholder(),
        n > 0 ? tr("%1 of %2").arg(b.violent()).arg(n) : QString());
    set("lane",
        n == 0              ? fmt::placeholder()
        : b.lanes.isEmpty() ? tr("None near")
                            : straits_.at(b.lanes.first().lane).name,
        n == 0              ? QString()
        : b.lanes.isEmpty() ? tr("within %1").arg(gbp_km(geo::kLaneRadiusKm))
                            : tr("within %1: %2").arg(gbp_km(geo::kLaneRadiusKm)).arg(b.lanes.first().incidents));
    int hit = 0;
    for (const geo::CountryShare& c : b.countries)
        hit += c.violent > 0 ? 1 : 0;
    set("half", b.half_in > 0 ? QString::number(b.half_in) : fmt::placeholder(),
        b.half_in > 0 ? tr("countries hit: %1").arg(hit) : QString());
    const bool judged = std::isfinite(b.by_luck);
    set("pace",
        !judged                   ? fmt::placeholder()
        : b.by_luck >= 0.5        ? tr("Steady")
        : b.by_luck >= kGbpByLuck ? tr("Unclear")
        : b.later > b.earlier     ? tr("Faster")
                                  : tr("Slower"),
        judged ? tr("%1, then %2").arg(b.earlier).arg(b.later) : tr("too few to say"));
}

void GeoBriefingPanel::render_lanes() {
    QVector<ui::RangeRow> rows;
    for (const geo::LaneRisk& l : std::as_const(brief_.lanes)) {
        ui::RangeRow r;
        r.id = QString::number(l.lane);
        r.label = straits_.at(l.lane).name;
        r.sublabel = gbp_cargo(r.label);
        r.box_low = 0;
        r.box_high = l.incidents;
        r.value_text = QString::number(l.incidents);
        r.note = gbp_km(l.nearest_km);
        r.details.append({tr("Nearest"), described(l.nearest)});
        if (l.latest.isValid())
            r.details.append({tr("Latest"), fmt::date_time(l.latest)});
        rows.append(r);
    }
    lanes_->set_axis_range(0, rows.isEmpty() ? 1 : std::max(1, brief_.lanes.first().incidents));
    lanes_->set_rows(rows);
    lanes_->set_state(rows.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready,
                      brief_.incidents.isEmpty()
                          ? tr("No events loaded.")
                          : tr("No violent incident on this page lies within %1 of a major strait or canal.")
                                .arg(gbp_km(geo::kLaneRadiusKm)));
    lanes_header_->set_badge(rows.isEmpty() ? QString() : tr("within %1").arg(gbp_km(geo::kLaneRadiusKm)));
}

void GeoBriefingPanel::render_time() {
    const geo::EventBrief& b = brief_;
    const int n = static_cast<int>(b.bin_start.size());
    QStringList names;
    for (int i = 0; i < n; ++i) {
        const QDateTime& t = b.bin_start.at(i);
        const bool day = b.bin_ms >= 86'400'000 || i == 0 || fmt::to_display_zone(t).time() == QTime(0, 0);
        const qint64 span = day ? 30 * 86400 : 86400;
        names.append(b.dates_only ? fmt::axis_label_daily(t.toSecsSinceEpoch(), span) : fmt::axis_label(t, span));
    }
    // The colours of the map's pins, calmer for whole bars.
    const auto color = [](const char* category) {
        return ui::colors::tint_color(ui::colors::legible_color(geo::category_color(QString::fromLatin1(category))),
                                      0.75);
    };
    struct Part {
        EventNature nature;
        QString name;
        QColor color;
    };
    const Part parts[] = {{EventNature::Violence, tr("Violence"), color("armed_conflict")},
                          {EventNature::Unrest, tr("Protest, unrest"), color("protests")},
                          {EventNature::Politics, tr("Politics"), color("strategic")},
                          {EventNature::Other, tr("Other"), QColor(ui::colors::TEXT_TERTIARY())}};
    QVector<ui::BarSeries> series;
    for (const Part& p : parts) {
        ui::BarSeries s;
        s.name = p.name;
        s.color = p.color;
        for (int v : b.bins[static_cast<size_t>(p.nature)])
            s.values.append(v);
        if (std::any_of(s.values.cbegin(), s.values.cend(), [](double v) { return v > 0; }))
            series.append(s);
    }
    time_->set_categories(names);
    time_->set_series(series);
    const bool enough = n >= 2 && !series.isEmpty();
    time_->set_state(enough ? ui::PaintedChart::Ready : ui::PaintedChart::Empty,
                     b.incidents.isEmpty() ? tr("No events loaded.")
                     : n == 1              ? tr("All of these events carry the same time.")
                                           : tr("These events carry no dates."));
    const int hours = static_cast<int>(b.bin_ms / 3'600'000);
    time_header_->set_badge(!enough        ? QString()
                            : hours == 1   ? tr("per hour")
                            : hours < 24   ? tr("per %1 hours").arg(hours)
                            : hours == 24  ? tr("per day")
                            : hours == 168 ? tr("per week")
                            : hours == 672 ? tr("per four weeks")
                                           : tr("per year"));
}

void GeoBriefingPanel::render_readings() {
    using Tone = ui::Insight::Tone;
    const geo::EventBrief& b = brief_;
    QVector<ui::Insight> found;
    const auto say = [&found](double weight, Tone tone, const QString& headline, const QString& detail,
                              const QString& link = {}) {
        ui::Insight i;
        i.weight = weight;
        i.tone = tone;
        i.headline = headline;
        i.detail = detail;
        i.link = link;
        found.append(i);
    };
    const int n = static_cast<int>(b.incidents.size());
    if (n > 0 && !b.lanes.isEmpty()) {
        const geo::LaneRisk& l = b.lanes.first();
        const QString name = straits_.at(l.lane).name;
        const QString cargo = gbp_cargo(name);
        QStringList basis{tr("Nearest: %1, %2 away.").arg(described(l.nearest), gbp_km(l.nearest_km))};
        if (!cargo.isEmpty())
            basis.append(tr("Passing there: %1.").arg(cargo));
        say(5, Tone::Caution,
            tr("%1: violent incidents within %2: %3.").arg(name, gbp_km(geo::kLaneRadiusKm)).arg(l.incidents),
            basis.join(QLatin1Char(' ')), QString::number(l.lane));
    } else if (n > 0) {
        say(2, Tone::Neutral, tr("No violent incident near a major strait or canal."),
            tr("Looked within %1 of %2 of them.").arg(gbp_km(geo::kLaneRadiusKm)).arg(straits_.size()));
    }
    if (std::isfinite(b.by_luck)) {
        const QString luck =
            (b.by_luck < 0.01 ? tr("Luck alone gives a change this large in less than 1 of 100 cases.")
                              : tr("Luck alone gives a change this large in %1 of 100 cases; convincing below %2.")
                                    .arg(fmt::number(100 * b.by_luck, 0), fmt::number(100 * kGbpByLuck, 0))) +
            QLatin1Char(' ') +
            tr("First and second half of the time since %1.")
                .arg(b.dates_only ? fmt::calendar_date(b.from.date()) : fmt::date_time(b.from));
        if (b.by_luck < kGbpByLuck)
            say(4.5, b.later > b.earlier ? Tone::Caution : Tone::Neutral,
                b.later > b.earlier ? tr("The violence picks up: %1 incidents, then %2.").arg(b.earlier).arg(b.later)
                                    : tr("The violence eases: %1 incidents, then %2.").arg(b.earlier).arg(b.later),
                luck);
        else
            say(3, Tone::Neutral,
                b.by_luck >= 0.5
                    ? tr("The pace holds: %1 violent incidents, then %2.").arg(b.earlier).arg(b.later)
                    : tr("No proven change of pace: %1 violent incidents, then %2.").arg(b.earlier).arg(b.later),
                luck);
    }
    if (b.violent() >= 5 && b.half_in > 0) {
        QStringList names;
        for (int i = 0; i < std::min(b.half_in, 4); ++i)
            names.append(QStringLiteral("%1 (%2)").arg(b.countries.at(i).country).arg(b.countries.at(i).violent));
        if (b.half_in > 4)
            names.append(tr("%1 more").arg(b.half_in - 4));
        const bool all = b.countries.size() == 1 || b.countries.at(1).violent == 0;
        say(4, Tone::Neutral,
            all ? tr("All of the violence is in one country: %1.").arg(b.countries.first().country)
                : tr("Half of the violence: %1.").arg(names.join(QStringLiteral(", "))),
            tr("Violent incidents on this page: %1.").arg(b.violent()));
    }
    if (n > 0 && b.reports > n) {
        say(3.5, Tone::Neutral, tr("%1 reports describe %2 separate incidents.").arg(b.reports).arg(n),
            b.most_reported >= 0 ? tr("Same day, place and kind count once. Most reported: %1, by %2 of them.")
                                       .arg(described(b.most_reported))
                                       .arg(b.incidents.at(b.most_reported).reports)
                                 : tr("Same day, place and kind count once."));
    }
    if (b.reports >= kGbpReports && b.top_source_share >= kGbpOneSource)
        say(2.5, Tone::Caution,
            tr("One source writes %1 of the reports: %2.")
                .arg(fmt::pct(100 * b.top_source_share, 0, false), b.top_source),
            tr("What it covers and what it leaves out shapes this page."));
    if (b.unplaced > 0)
        say(1, Tone::Neutral, tr("Violent incidents without a known town: %1.").arg(b.unplaced),
            tr("They are counted by country, but not near a strait."));
    readings_->set_max_items(8);
    readings_->set_insights(found);
}

void GeoBriefingPanel::arrange() {
    const int kind = width() >= kGbpWide ? 1 : 0;
    if (kind == layout_)
        return;
    layout_ = kind;
    for (QFrame* f : {lanes_card_, time_card_, readings_card_})
        grid_->removeWidget(f);
    grid_->addWidget(lanes_card_, 0, 0);
    if (kind == 1) {
        grid_->addWidget(time_card_, 0, 1);
        grid_->addWidget(readings_card_, 0, 2);
    } else {
        grid_->addWidget(time_card_, 1, 0);
        grid_->addWidget(readings_card_, 0, 1, 2, 1);
    }
    for (int c = 0; c < 3; ++c)
        grid_->setColumnStretch(c, c < 2 || kind == 1 ? 1 : 0);
    grid_->setRowStretch(0, 1);
    grid_->setRowStretch(1, kind == 1 ? 0 : 1);
}

void GeoBriefingPanel::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    arrange();
}

void GeoBriefingPanel::retranslate() {
    const auto title = [this](const char* key, const QString& text, const QString& tip) {
        ui::StatTile* t = tiles_->tile(QString::fromLatin1(key));
        t->set_label(text);
        t->set_tooltip_text(tip);
    };
    title("incidents", tr("INCIDENTS"), tr("Reports of the same day, place and kind count as one incident."));
    title("violent", tr("VIOLENT"),
          tr("Armed conflict, terrorism, explosions, political violence and violence against civilians."));
    title("lane", tr("SHIPPING LANE"), tr("The strait or canal with the most violent incidents near it."));
    title("half", tr("HALF OF IT IN"), tr("So few countries hold half of the violent incidents."));
    title("pace", tr("PACE"),
          tr("Violent incidents in the earlier and in the later half of the time covered. Faster or slower only when "
             "luck alone gives such a difference in less than 5 of 100 cases."));
    lanes_header_->set_title(tr("VIOLENCE NEAR SHIPPING LANES"));
    time_header_->set_title(tr("OVER TIME"));
    readings_header_->set_title(tr("WHAT STANDS OUT"));
    lanes_->set_headings(tr("LANE"), tr("INCIDENTS"), tr("COUNT"), tr("NEAREST"));
    lanes_->set_value_name(tr("Incidents"));
    lanes_->setAccessibleName(tr("Violent incidents near straits and canals"));
    time_->setAccessibleName(tr("Incidents over time by kind"));
    readings_->setAccessibleName(tr("What stands out in these events"));
    readings_->set_empty_text(tr("Load a page of events to see what it says as a whole."));
    render();
}

void GeoBriefingPanel::changeEvent(QEvent* e) {
    QWidget::changeEvent(e);
    if (e->type() == QEvent::LanguageChange)
        retranslate();
}

} // namespace fincept::screens
