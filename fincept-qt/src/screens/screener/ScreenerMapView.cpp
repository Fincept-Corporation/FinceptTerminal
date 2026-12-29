#include "screens/screener/ScreenerMapView.h"

#include "core/i18n/CatalogTexts.h"
#include "core/instrument/VenueSymbols.h"
#include "screens/screener/ScreenerResultsModel.h"
#include "services/screener/ScreenerMoney.h"
#include "ui/charts/RangeRows.h"
#include "ui/charts/ScatterChart.h"
#include "ui/formatting/FormatWidgets.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/InsightList.h"
#include "ui/widgets/KpiStrip.h"
#include "ui/widgets/PanelHeader.h"
#include "ui/widgets/StatTile.h"

#include <QComboBox>
#include <QEvent>
#include <QFontMetricsF>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QResizeEvent>
#include <QScrollArea>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::screens {

namespace fmt = fincept::ui::formatting;
namespace sm = fincept::services::screen_map;

namespace {

constexpr int kSmvRoomy = 1180; ///< from this width on the rows carry company names as well
constexpr int kSmvColours = 4;  ///< sectors told apart by colour; the others are grey

QString smv_sheet() {
    return QStringLiteral(
               "#smvRoot{background:%1;}#smvCard{background:%2;border:1px solid %3;}"
               "QScrollArea#smvScroll{background:transparent;border:none;}"
               "QWidget#smvScrollBody{background:transparent;}"
               "QLabel#smvPick{color:%4;background:transparent;font-size:%7px;}"
               "QComboBox#smvAxis{background:%2;color:%5;border:1px solid %6;padding:1px 6px;font-size:%7px;}")
        .arg(ui::colors::BG_BASE(), ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM(), ui::colors::TEXT_TERTIARY(),
             ui::colors::TEXT_PRIMARY(), ui::colors::BORDER_MED())
        .arg(ui::fonts::px(-3));
}

QString smv_label(const QString& symbol) {
    const QString d = core::instrument::display_symbol(symbol);
    return d.isEmpty() ? symbol : d;
}

/// "EPS Growth % (TTM YoY)" without the fine print, for sentences and narrow columns.
QString smv_short(const QString& label) {
    const qsizetype at = label.indexOf(QLatin1String(" ("));
    return at > 0 ? label.left(at) : label;
}

/// ">= 25" as a person writes it.
QString smv_criterion(const QString& said) {
    QString s = said;
    return s.replace(QLatin1String(">="), QStringLiteral("≥")).replace(QLatin1String("<="), QStringLiteral("≤"));
}

/// How many rows fit at their normal height, so that the axis they share stays in sight.
int smv_fitting(const ui::RangeRows* rows) {
    const double row = std::max(22.0, std::ceil(QFontMetricsF(ui::chart_style::font(-2)).height() + 8));
    const double around = rows->minimumSizeHint().height() - row * std::max(1, static_cast<int>(rows->rows().size()));
    return std::max(2, static_cast<int>((rows->height() - around) / row));
}

} // namespace

ScreenerMapView::ScreenerMapView(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("smvRoot"));
    setAttribute(Qt::WA_StyledBackground, true);
    setStyleSheet(smv_sheet()); // the only sheet, before any child exists

    // A low window scrolls: a card squeezed to nothing would be a card gone missing.
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    const auto scroll = [this](QWidget* body) {
        auto* area = new QScrollArea(this);
        area->setObjectName(QStringLiteral("smvScroll"));
        area->setWidgetResizable(true);
        area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        body->setObjectName(QStringLiteral("smvScrollBody"));
        area->setWidget(body);
        return area;
    };
    auto* page = new QWidget;
    outer->addWidget(scroll(page));
    auto* root = new QVBoxLayout(page);
    root->setContentsMargins(4, 4, 4, 4);
    root->setSpacing(4);

    tiles_ = new ui::KpiStrip(page);
    for (const char* key : {"shown", "across", "up", "together", "sector"})
        tiles_->add_tile(QString::fromLatin1(key), QString());
    root->addWidget(tiles_);

    const auto card = [page](ui::PanelHeader** header, QVBoxLayout** inner) {
        auto* frame = new QFrame(page);
        frame->setObjectName(QStringLiteral("smvCard"));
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
    auto* row = new QHBoxLayout;
    row->setSpacing(4);
    root->addLayout(row, 1);

    QFrame* map_card = card(&map_header_, &inner);
    map_card->setMinimumHeight(480); // heights are set here: a chart's own wish would make the page scroll
    row->addWidget(map_card, 3);
    auto* pickers = new QHBoxLayout;
    pickers->setContentsMargins(12, 6, 12, 0);
    pickers->setSpacing(6);
    for (int a = 0; a < 2; ++a) {
        pick_label_[a] = new QLabel(map_card);
        pick_label_[a]->setObjectName(QStringLiteral("smvPick"));
        pick_[a] = new QComboBox(map_card);
        pick_[a]->setObjectName(QStringLiteral("smvAxis"));
        pick_[a]->setMinimumWidth(90);
        pick_[a]->setMaximumWidth(260);
        pick_[a]->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        pickers->addWidget(pick_label_[a]);
        pickers->addWidget(pick_[a], 1);
        pickers->addSpacing(a == 0 ? 8 : 0);
        connect(pick_[a], &QComboBox::currentIndexChanged, this, [this, a]() { pick_axis(a); });
    }
    pickers->addStretch(0);
    inner->addLayout(pickers);
    map_ = new ui::ScatterChart(map_card);
    map_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Ignored);
    map_->setContentsMargins(0, 0, 16, 0); // half of the last tick's label reaches past the plot
    map_->set_max_labels(40);
    inner->addWidget(map_, 1);
    connect(map_, &ui::ScatterChart::point_clicked, this, &ScreenerMapView::select);
    connect(map_, &ui::ScatterChart::point_double_clicked, this, &ScreenerMapView::symbol_activated);

    auto* side = new QVBoxLayout;
    side->setSpacing(4);
    row->addLayout(side, 2);
    const auto ranks = [this](QVBoxLayout* into) {
        auto* rows = new ui::RangeRows;
        rows->set_scale(ui::RangeRows::Scale::Shared);
        rows->set_axis_range(0, 100);
        rows->set_reference(50);
        rows->set_value_formatter([](double v) { return fmt::number(v, 0); });
        rows->setMinimumHeight(110); // the rows follow the room there is, not the other way round
        rows->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Ignored);
        rows->installEventFilter(this);
        into->addWidget(rows, 1);
        return rows;
    };
    side->addWidget(card(&standing_header_, &inner), 5);
    standing_ = ranks(inner);
    side->addWidget(card(&overall_header_, &inner), 5);
    overall_rows_ = ranks(inner);
    connect(overall_rows_, &ui::RangeRows::row_clicked, this, &ScreenerMapView::select);
    connect(overall_rows_, &ui::RangeRows::row_double_clicked, this, &ScreenerMapView::symbol_activated);

    readings_card_ = card(&readings_header_, &inner);
    side->addWidget(readings_card_, 4);
    auto* said = new QWidget;
    auto* sl = new QVBoxLayout(said);
    sl->setContentsMargins(0, 2, 0, 2);
    readings_ = new ui::InsightList(said);
    sl->addWidget(readings_);
    sl->addStretch(1);
    QScrollArea* reading = scroll(said);
    reading->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Ignored); // its text does not decide the page's height
    reading->setMinimumHeight(90);
    inner->addWidget(reading, 1);
    connect(readings_, &ui::InsightList::link_clicked, this, &ScreenerMapView::select);

    fmt::on_format_changed(this, [this]() { render(); });
    retranslate();
}

// ── Data ─────────────────────────────────────────────────────────────────────

QVector<sm::Metric> ScreenerMapView::base_metrics() const {
    QVector<sm::Metric> out;
    const auto add = [&out](const char* id, const QString& label, const char* unit) {
        sm::Metric m;
        m.id = QString::fromLatin1(id);
        m.label = label;
        m.unit = QString::fromLatin1(unit);
        out.append(m);
    };
    add("pe", tr("P/E (TTM)"), "ratio");
    add("change_pct", tr("Change %"), "pct");
    add("market_cap", tr("Market Cap"), "mcap");
    add("beta", tr("Beta"), "ratio");
    add("forward_pe", tr("Forward P/E"), "ratio");
    add("volume", tr("Volume"), "shares");
    add("avg_volume_3m", tr("Avg Volume (3M)"), "shares");
    add("price", tr("Price"), "price");
    return out;
}

void ScreenerMapView::set_result(const QVector<services::ScreenerRow>& rows, const services::ScreenerResult& about) {
    rows_ = rows;
    about_ = about;
    listed_ = static_cast<int>(about.rows.size());
    about_.rows.clear();
    rebuild();
}

void ScreenerMapView::rebuild() {
    metrics_ = sm::metrics_of(rows_, base_metrics(), about_.columns, about_.criteria_text);
    // The columns of the answer come with the script's English names.
    for (sm::Metric& m : metrics_)
        for (const services::ScreenerColumn& c : std::as_const(about_.columns))
            if (c.id == m.id)
                m.label = i18n::catalog_text(c.label);
    overall_ = sm::overall(rows_, metrics_);

    // The user's metrics while the result has them, else the first two criteria that judge.
    const auto index_of = [this](const QString& id) {
        for (int i = 0; i < metrics_.size(); ++i) {
            if (metrics_.at(i).id == id)
                return i;
        }
        return -1;
    };
    int use[2] = {index_of(picked_[0]), index_of(picked_[1])};
    const auto next = [this](int skip) {
        for (const bool judged : {true, false}) {
            for (int i = 0; i < metrics_.size(); ++i) {
                if (i != skip && (metrics_.at(i).judges() || !judged))
                    return i;
            }
        }
        return skip;
    };
    if (use[0] < 0)
        use[0] = next(use[1]);
    if (use[1] < 0)
        use[1] = next(use[0]);

    filling_ = true;
    for (int a = 0; a < 2; ++a) {
        pick_[a]->clear();
        for (const sm::Metric& m : std::as_const(metrics_))
            pick_[a]->addItem(m.label, m.id);
        pick_[a]->setCurrentIndex(use[a]);
        pick_[a]->setEnabled(!metrics_.isEmpty());
        axis_[a] = use[a] >= 0 ? sm::axis_of(rows_, metrics_.at(use[a])) : sm::Axis();
    }
    filling_ = false;

    // The largest sectors have a colour, in the order of their names: turning a page keeps their colours
    // as long as they stay the largest.
    coloured_.clear();
    const auto sectors = sm::sectors_of(rows_);
    for (int i = 0; i < sectors.size() && i < kSmvColours; ++i)
        coloured_.append(sectors.at(i).first);
    coloured_.sort();

    if (!row_of(selected_))
        selected_ = !overall_.rows.isEmpty() ? overall_.rows.first().symbol
                    : rows_.isEmpty()        ? QString()
                                             : rows_.first().symbol;
    render();
}

void ScreenerMapView::pick_axis(int axis) {
    const int i = pick_[axis]->currentIndex();
    if (filling_ || i < 0 || i >= metrics_.size())
        return;
    picked_[axis] = metrics_.at(i).id;
    axis_[axis] = sm::axis_of(rows_, metrics_.at(i));
    render_tiles();
    render_map();
    render_readings();
}

const services::ScreenerRow* ScreenerMapView::row_of(const QString& symbol) const {
    for (const services::ScreenerRow& r : rows_) {
        if (r.symbol == symbol)
            return &r;
    }
    return nullptr;
}

void ScreenerMapView::set_selected(const QString& symbol) {
    if (symbol == selected_ || !row_of(symbol))
        return;
    selected_ = symbol;
    render_map();
    render_standing();
}

void ScreenerMapView::select(const QString& symbol) {
    set_selected(symbol);
    emit symbol_selected(symbol);
}

// ── Texts ────────────────────────────────────────────────────────────────────

QString ScreenerMapView::figure(double v, const sm::Metric& m, const QString& currency) const {
    const QString text = screener_format::by_unit(v, m.unit);
    return std::isfinite(v) && !currency.isEmpty() ? text + QLatin1Char(' ') + currency : text;
}

QString ScreenerMapView::tick(const sm::Axis& axis, double place) const {
    double v = axis.figure(place);
    if (axis.log) { // a tick at 10 to the 10.5th is 31.6B, not 31.62B
        const double digits = std::pow(10.0, std::floor(std::log10(v)) - 2);
        v = std::round(v / digits) * digits;
    }
    const QString& unit = axis.metric.unit;
    QString text;
    if (unit == QLatin1String("pct"))
        text = fmt::pct(v, std::abs(v) < 10 && v != std::round(v) ? 1 : 0, false);
    else if (services::screener_money::is_money(unit))
        text = fmt::axis_money(v, axis.currency);
    else if (unit == QLatin1String("shares"))
        text = fmt::compact(v, fmt::Compact::FromSettings, QString(), 0);
    else
        text = fmt::number(v, std::abs(v) < 10 && v != std::round(v) ? 1 : 0);
    const int edge = axis.edge(place);
    return edge > 0 ? QStringLiteral("> ") + text : edge < 0 ? QStringLiteral("< ") + text : text;
}

QString ScreenerMapView::axis_title(const sm::Axis& axis) const {
    QString title = axis.metric.label;
    if (!axis.currency.isEmpty())
        title += QStringLiteral(", ") + axis.currency;
    return axis.log ? tr("%1 (log scale)").arg(title) : title;
}

// ── Rendering ────────────────────────────────────────────────────────────────

void ScreenerMapView::render() {
    render_tiles();
    render_map();
    render_standing();
    render_overall();
    render_readings();
}

void ScreenerMapView::render_tiles() {
    const auto set = [this](const char* key, const QString& label, const QString& value, const QString& sub,
                            const QString& tip) {
        ui::StatTile* t = tiles_->tile(QString::fromLatin1(key));
        t->set_label(label.toUpper());
        t->set_value(value.isEmpty() ? fmt::placeholder() : value);
        t->set_sub_label(sub);
        t->set_tooltip_text(tip);
    };
    const int n = static_cast<int>(rows_.size());
    const auto count = [](int v) { return fmt::number(v, 0); };
    QString sorted_by = about_.sort_field;
    for (const sm::Metric& m : std::as_const(metrics_)) {
        if (m.id == about_.sort_field)
            sorted_by = m.label;
    }
    const bool part = about_.total > listed_;
    set("shown",
        n < listed_                    ? tr("Filtered")
        : part && !sorted_by.isEmpty() ? tr("By %1").arg(smv_short(sorted_by))
                                       : tr("Results"),
        n == 0        ? QString()
        : n < listed_ ? count(n)
        : part        ? QStringLiteral("%1–%2").arg(count(about_.offset + 1), count(about_.offset + n))
                      : count(n),
        n == 0        ? QString()
        : n < listed_ ? tr("of %1 results").arg(count(listed_))
        : part        ? tr("of %1 results").arg(count(about_.total))
                      : tr("every match"),
        part ? tr("One page of the answer in the order of its sorting, not a random sample of it. Medians and ranks "
                  "are those of the rows shown.")
             : tr("Medians and ranks are those of the rows shown."));

    const char* keys[2] = {"across", "up"};
    for (int a = 0; a < 2; ++a) {
        const sm::Axis& x = axis_[a];
        set(keys[a], x.metric.label.isEmpty() ? tr("Median") : smv_short(x.metric.label),
            std::isfinite(x.median) ? screener_format::by_unit(x.median, x.metric.unit) : QString(),
            x.shown == 0           ? QString()
            : x.currency.isEmpty() ? tr("median of %1 names").arg(x.shown)
                                   : tr("median of %1 in %2").arg(x.shown).arg(x.currency),
            tr("%1: half of the rows shown lie above it, half below. The lines on the map are the two medians.")
                .arg(x.metric.label));
    }
    int pairs = 0;
    const double rho = sm::rank_correlation(rows_, axis_[0].metric, axis_[1].metric, &pairs);
    set("together", tr("Rise together"), std::isfinite(rho) ? fmt::signed_number(rho, 2) : QString(),
        std::isfinite(rho) ? tr("rank correlation") : tr("needs 20 names"),
        tr("How far the two metrics on the map rise together across the rows shown: +1 = always, 0 = unrelated, -1 = "
           "one "
           "falls as the other rises. Ranks are compared, so one extreme figure cannot bend it."));
    const auto sectors = sm::sectors_of(rows_);
    set("sector", tr("Largest sector"),
        sectors.isEmpty() ? QString() : tr("%1 of %2").arg(sectors.first().second).arg(n),
        sectors.isEmpty() ? tr("not reported") : i18n::catalog_text(sectors.first().first),
        tr("The sector most of the rows shown belong to."));
}

void ScreenerMapView::render_map() {
    const sm::Axis& x = axis_[0];
    const sm::Axis& y = axis_[1];
    QVector<ui::ScatterPoint> points;
    int grey = 0;
    int off = 0;
    int wanted = 0;
    const int want_x = x.metric.wanted;
    const int want_y = y.metric.wanted;
    for (const services::ScreenerRow& r : std::as_const(rows_)) {
        ui::ScatterPoint p;
        p.x = x.place(r);
        p.y = y.place(r);
        if (!std::isfinite(p.x) || !std::isfinite(p.y)) {
            ++off;
            continue;
        }
        p.id = r.symbol;
        p.label = smv_label(r.symbol);
        p.group = static_cast<int>(coloured_.indexOf(r.sector));
        p.emphasis = r.symbol == selected_;
        p.muted = p.group < 0 && !p.emphasis;
        if (p.group < 0 && p.emphasis)
            p.value = 0; // the neutral middle of the scale: the selected one is ringed, not a fifth colour
        grey += p.group < 0 ? 1 : 0;
        if (want_x * (x.figure(p.x) - x.median) > 0 && want_y * (y.figure(p.y) - y.median) > 0)
            ++wanted;
        if (!r.name.isEmpty())
            p.details.append({tr("Name"), r.name});
        if (p.group < 0 && !r.sector.isEmpty())
            p.details.append({tr("Sector"), i18n::catalog_text(r.sector)});
        for (const sm::Axis* a : {&x, &y}) {
            if (a->edge(a == &x ? p.x : p.y) != 0)
                p.details.append({tr("%1, exactly").arg(a->metric.label),
                                  figure(sm::value_of(r, a->metric.id), a->metric, a->currency)});
        }
        points.append(p);
    }
    QStringList groups;
    for (const QString& sector : std::as_const(coloured_))
        groups.append(i18n::catalog_text(sector));
    map_->set_groups(groups);
    map_->set_axis_titles(axis_title(x), axis_title(y));
    map_->set_axis_formatters([this](double v) { return tick(axis_[0], v); },
                              [this](double v) { return tick(axis_[1], v); });
    const auto line = [](const sm::Axis& a) { return a.log ? std::log10(a.median) : a.median; };
    map_->set_center(line(x), line(y));
    // The one corner with a meaning of its own is where both criteria are better than the median.
    QString corner[4];
    if (want_x != 0 && want_y != 0 && std::isfinite(x.median) && std::isfinite(y.median))
        corner[(want_y > 0 ? 0 : 2) + (want_x > 0 ? 1 : 0)] = tr("Better on both · %1").arg(wanted);
    map_->set_quadrants(corner[0], corner[1], corner[2], corner[3]);
    map_->set_points(points);
    map_->set_state(points.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready,
                    rows_.isEmpty()       ? tr("Run a screen to see its results here.")
                    : metrics_.size() < 2 ? tr("Needs two metrics that at least ten of the results report.")
                                          : tr("None of the results reports both metrics."));

    QStringList notes;
    if (!points.isEmpty()) {
        notes.append(QString::number(points.size()));
        const int foreign = x.foreign + y.foreign;
        if (foreign > 0)
            notes.append(tr("off the map, other currency: %1").arg(foreign));
        if (off > foreign)
            notes.append(tr("not reported: %1").arg(off - foreign));
        if (grey > 0)
            notes.append(tr("grey, other sectors: %1").arg(grey));
    }
    map_header_->set_badge(notes.join(QStringLiteral("  ·  ")));
    map_header_->badge_label()->setToolTip(notes.join(QLatin1Char('\n')));
}

void ScreenerMapView::render_standing() {
    QVector<ui::RangeRow> rows;
    const QVector<sm::Standing> standings = sm::standings(rows_, metrics_, selected_);
    const int fitting = smv_fitting(standing_);
    for (const sm::Standing& s : standings) {
        if (rows.size() == fitting)
            break;
        ui::RangeRow r;
        r.label = roomy_ ? s.metric.label : smv_short(s.metric.label);
        r.sublabel = smv_criterion(s.metric.criterion);
        const bool ranked = std::isfinite(s.rank);
        if (ranked) {
            r.low = 0;
            r.box_low = 25;
            r.box_high = 75;
            r.high = 100;
        }
        r.current = s.rank;
        r.tone = s.metric.wanted != 0 ? ui::RangeRow::Tone::Accent : ui::RangeRow::Tone::Neutral;
        r.value_text = figure(s.value, s.metric, s.currency);
        r.note = std::isfinite(s.median) ? screener_format::by_unit(s.median, s.metric.unit) : QString();
        if (ranked)
            r.details.append({s.metric.wanted != 0 ? tr("Better than") : tr("Higher than"),
                              tr("%1 of the %2 results").arg(fmt::pct(s.rank, 0, false)).arg(s.among)});
        else
            r.details.append(
                {tr("Rank"), std::isfinite(s.value) ? tr("too few in this currency") : tr("not reported")});
        rows.append(r);
    }
    standing_->set_rows(rows);
    standing_->set_state(rows.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready,
                         rows_.isEmpty()                  ? QString()
                         : rows_.size() < sm::kFewestRows ? tr("A rank takes at least ten results.")
                                                          : tr("Pick a company on the map or in the table."));
    standing_header_->set_title(rows.isEmpty() ? tr("Against the other results")
                                               : tr("%1 against the other results").arg(smv_label(selected_)));
}

void ScreenerMapView::render_overall() {
    QVector<ui::RangeRow> rows;
    const int fitting = smv_fitting(overall_rows_);
    for (const sm::Overall& o : std::as_const(overall_.rows)) {
        if (rows.size() == fitting)
            break;
        ui::RangeRow r;
        r.id = o.symbol;
        r.label = smv_label(o.symbol);
        const services::ScreenerRow* row = row_of(o.symbol);
        if (roomy_ && row)
            r.sublabel = row->name;
        r.low = o.worst;
        r.high = o.best;
        r.current = o.average;
        // In the better half on every single criterion.
        r.tone = o.worst >= 50 ? ui::RangeRow::Tone::Accent : ui::RangeRow::Tone::Neutral;
        r.value_text = fmt::number(o.average, 0);
        r.note = smv_short(o.weakest);
        rows.append(r);
    }
    overall_rows_->set_rows(rows);
    overall_rows_->set_state(
        rows.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready,
        rows_.isEmpty()                  ? QString()
        : rows_.size() < sm::kFewestRows ? tr("A rank takes at least ten results.")
        : overall_.criteria < 2
            ? tr("Needs two criteria that ask for more or less of something. Size, price and volume do not count.")
            : tr("No row reports every criterion."));
    overall_header_->set_badge(
        rows.isEmpty() ? QString()
        : overall_.incomplete > 0
            ? tr("criteria: %1, equal weight  ·  incomplete: %2").arg(overall_.criteria).arg(overall_.incomplete)
            : tr("criteria: %1, equal weight").arg(overall_.criteria));
}

void ScreenerMapView::render_readings() {
    using Tone = ui::Insight::Tone;
    QVector<ui::Insight> out;
    const auto say = [&out](double weight, Tone tone, const QString& headline, const QString& detail,
                            const QString& link = QString()) {
        ui::Insight i;
        i.weight = weight;
        i.tone = tone;
        i.headline = headline;
        i.detail = detail;
        i.link = link;
        out.append(i);
    };
    const sm::Axis& x = axis_[0];
    const sm::Axis& y = axis_[1];
    const int n = static_cast<int>(rows_.size());

    // Two metrics that hang together, said only when chance alone would not do it (|r| > 2 / √n).
    int pairs = 0;
    const double rho = sm::rank_correlation(rows_, x.metric, y.metric, &pairs);
    if (std::isfinite(rho) && std::abs(rho) >= std::max(0.4, 2 / std::sqrt(double(pairs))) &&
        x.metric.id != y.metric.id) {
        const QString basis =
            tr("Rank correlation %1 over %2 names. It holds for these results; the screen left the others out.")
                .arg(fmt::signed_number(rho, 2))
                .arg(pairs);
        const QString name_x = smv_short(x.metric.label);
        const QString name_y = smv_short(y.metric.label);
        const int pull = x.metric.wanted * y.metric.wanted * (rho > 0 ? 1 : -1);
        if (pull < 0)
            say(60, Tone::Caution,
                tr("The two criteria pull apart: a better %1 comes with a worse %2.").arg(name_x, name_y), basis);
        else if (pull > 0)
            say(55, Tone::Neutral,
                tr("The two criteria pull the same way: a better %1 comes with a better %2.").arg(name_x, name_y),
                basis);
        else
            say(50, Tone::Neutral,
                (rho > 0 ? tr("A higher %1 comes with a higher %2.") : tr("A higher %1 comes with a lower %2."))
                    .arg(name_x, name_y),
                basis);
    }
    const auto sectors = sm::sectors_of(rows_);
    if (n >= sm::kFewestRows && !sectors.isEmpty() && 100 * sectors.first().second >= 40 * n)
        say(52, Tone::Caution,
            tr("One sector stands behind much of this list: %1, %2 of %3 names.")
                .arg(i18n::catalog_text(sectors.first().first))
                .arg(sectors.first().second)
                .arg(n),
            tr("The screen is then as much a choice of sector as of companies."));
    // Names whose figure is off the scale of the map.
    for (const sm::Axis* a : {&x, &y}) {
        if (a->beyond() == 0 || (a == &y && y.metric.id == x.metric.id))
            continue;
        QStringList names;
        QString link;
        for (const services::ScreenerRow& r : std::as_const(rows_)) {
            if (names.size() < 3 && a->edge(a->place(r)) != 0) {
                names.append(QStringLiteral("%1 %2").arg(
                    smv_label(r.symbol), screener_format::by_unit(sm::value_of(r, a->metric.id), a->metric.unit)));
                if (link.isEmpty())
                    link = r.symbol;
            }
        }
        say(40, Tone::Neutral,
            tr("Far from the rest on %1: %2.").arg(smv_short(a->metric.label), names.join(QStringLiteral(", "))),
            tr("Drawn at the edge of the map, so that the others keep their distance. In all: %1.").arg(a->beyond()),
            link);
    }
    // Criteria a good part of the rows does not report.
    QStringList gaps;
    for (const sm::Metric& m : std::as_const(metrics_)) {
        if (m.criterion.isEmpty())
            continue;
        const auto missing = std::count_if(rows_.cbegin(), rows_.cend(), [&m](const services::ScreenerRow& r) {
            return !std::isfinite(sm::value_of(r, m.id));
        });
        if (10 * missing >= n)
            gaps.append(tr("%1 for %2 of %3 names").arg(smv_short(m.label)).arg(missing).arg(n));
    }
    if (!gaps.isEmpty())
        say(35, Tone::Neutral, tr("Not reported: %1.").arg(gaps.join(QStringLiteral(", "))),
            tr("These names are left out wherever that figure counts."));
    readings_->set_insights(out);
    readings_->set_empty_text(rows_.isEmpty() ? QString() : tr("Nothing stands out in these results."));
}

// ── Events and language ──────────────────────────────────────────────────────

void ScreenerMapView::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    const bool roomy = width() >= kSmvRoomy;
    if (roomy != roomy_) {
        roomy_ = roomy;
        render_standing();
        render_overall();
    }
}

bool ScreenerMapView::eventFilter(QObject* watched, QEvent* e) {
    if (e->type() == QEvent::Resize) {
        if (watched == standing_ &&
            standing_->rows().size() != std::min(static_cast<int>(metrics_.size()), smv_fitting(standing_)))
            render_standing();
        else if (watched == overall_rows_ &&
                 overall_rows_->rows().size() !=
                     std::min(static_cast<int>(overall_.rows.size()), smv_fitting(overall_rows_)))
            render_overall();
    }
    return QWidget::eventFilter(watched, e);
}

void ScreenerMapView::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(e);
}

void ScreenerMapView::retranslate() {
    map_header_->set_title(tr("Map of the results"));
    overall_header_->set_title(tr("Strongest on all criteria"));
    readings_header_->set_title(tr("What stands out"));
    pick_label_[0]->setText(tr("Across"));
    pick_label_[1]->setText(tr("Up"));
    pick_[0]->setAccessibleName(tr("Metric across"));
    pick_[1]->setAccessibleName(tr("Metric up"));
    map_->setAccessibleName(tr("Map of the results"));
    standing_->setAccessibleName(tr("The selected company against the other results"));
    overall_rows_->setAccessibleName(tr("Strongest on all criteria"));
    readings_->setAccessibleName(tr("What stands out"));
    standing_->set_headings(tr("Metric"), tr("Ahead of %"), tr("Value"), tr("Median"));
    standing_->set_range_names(tr("All results"), tr("Middle half"));
    overall_rows_->set_headings(tr("Name"), tr("Ahead of %"), tr("Average"), tr("Weakest on"));
    overall_rows_->set_range_names(tr("Weakest … strongest criterion"), QString());
    rebuild(); // the labels of the base metrics
}

} // namespace fincept::screens
