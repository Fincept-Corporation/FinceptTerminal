#include "SurfaceGridPanel.h"

#include "SurfaceScale.h"
#include "ui/charts/MatrixHeatmap.h"
#include "ui/charts/RangeRows.h"
#include "ui/charts/TimeSeriesChart.h"
#include "ui/formatting/FormatWidgets.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/InsightList.h"
#include "ui/widgets/KpiStrip.h"
#include "ui/widgets/PanelHeader.h"
#include "ui/widgets/StatTile.h"
#include "ui/widgets/ThemeHelpers.h"

#include <QEvent>
#include <QFontMetrics>
#include <QFrame>
#include <QGridLayout>
#include <QResizeEvent>
#include <QScrollArea>
#include <QShowEvent>
#include <QStackedWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::surface {

namespace fmt = fincept::ui::formatting;
namespace grd = fincept::services::analytics::grid;

namespace {

constexpr int kSgpWide = 640; // two cards in a row from this width on
constexpr int kSgpFew = 8;    // so many things are named, more are counted

QString sgp_sheet() {
    return QStringLiteral("#sgpRoot{background:%1;}#sgpCard{background:%2;border:1px solid %3;}"
                          "QScrollArea#sgpScroll{background:transparent;border:none;}"
                          "QWidget#sgpBody{background:transparent;}")
        .arg(ui::colors::BG_BASE(), ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM());
}

QStringList sgp_names(const std::vector<std::string>& labels) {
    QStringList out;
    for (const std::string& s : labels)
        out.append(QString::fromStdString(s));
    return out;
}

/// "SPREAD bp" -> "bp"; empty when the name has no unit.
QString sgp_unit(const QString& value) {
    const QString last = value.section(QLatin1Char(' '), -1);
    static const QStringList kSgpUnits{QStringLiteral("%"), QStringLiteral("bp"), QStringLiteral("$"),
                                       QStringLiteral("$/bbl")};
    return kSgpUnits.contains(last) ? last : QString();
}

} // namespace

SurfaceGridInput surface_grid_input(const std::vector<std::vector<float>>& grid, const std::string& x_label,
                                    const std::string& y_label, const std::string& z_label, bool diverging,
                                    const std::vector<std::string>& col_labels,
                                    const std::vector<std::string>& row_labels) {
    SurfaceGridInput in;
    in.grid.z.reserve(static_cast<qsizetype>(grid.size()));
    for (const std::vector<float>& row : grid)
        in.grid.z.append(QVector<double>(row.begin(), row.end()));
    in.grid.rows = sgp_names(row_labels);
    in.grid.columns = sgp_names(col_labels);
    in.row_axis = QString::fromStdString(z_label);
    in.column_axis = QString::fromStdString(x_label);
    in.value = QString::fromStdString(y_label);
    in.diverging = diverging;
    return in;
}

SurfaceGridPanel::SurfaceGridPanel(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("sgpRoot"));
    setAttribute(Qt::WA_StyledBackground, true);
    setStyleSheet(sgp_sheet()); // the only sheet, before any child exists
    build();
    fmt::on_format_changed(this, [this]() { render(); });
    retranslate();
}

void SurfaceGridPanel::build() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    // For content that asks for the height of all it holds: it scrolls inside its card.
    const auto scrolling = [this](QWidget* content) {
        auto* area = new QScrollArea(this);
        area->setObjectName(QStringLiteral("sgpScroll"));
        area->setWidgetResizable(true);
        area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        area->setWidget(content);
        content->setAutoFillBackground(false); // the colour of the card shows
        return area;
    };
    auto* body = new QWidget;
    body->setObjectName(QStringLiteral("sgpBody"));
    auto* column = new QVBoxLayout(body);
    column->setContentsMargins(4, 4, 4, 4);
    column->setSpacing(4);
    tiles_ = new ui::KpiStrip(body);
    for (const char* key : {"highest", "lowest", "step", "middle", "picked"})
        tiles_->add_tile(QString::fromLatin1(key), QString())->set_compact(true);
    tiles_->set_min_tile_width(ui::metrics::width(128));
    column->addWidget(tiles_);
    grid_ = new QGridLayout;
    grid_->setSpacing(4);
    column->addLayout(grid_, 1);

    // Cards take their size from the grid alone, so the panel never gets wider than the screen.
    const auto card = [this, body](ui::PanelHeader** header, QWidget* content) {
        auto* frame = new QFrame(body);
        frame->setObjectName(QStringLiteral("sgpCard"));
        frame->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
        auto* v = new QVBoxLayout(frame);
        v->setContentsMargins(1, 1, 1, 1);
        v->setSpacing(0);
        *header = new ui::PanelHeader(QString(), frame);
        (*header)->setMinimumWidth(1);
        v->addWidget(*header);
        content->setMinimumSize(80, 80);
        v->addWidget(content, 1);
        cards_.append(frame);
    };
    map_ = new ui::MatrixHeatmap(this);
    map_->set_value_formatter([this](double v) { return text(v); });
    connect(map_, &ui::MatrixHeatmap::cell_clicked, this, &SurfaceGridPanel::pick);
    card(&map_header_, map_);
    readings_ = new ui::InsightList(this);
    card(&readings_header_, scrolling(readings_));

    for (Slice* s : {&across_, &down_}) {
        const bool across = s == &across_;
        s->line = new ui::TimeSeriesChart(this);
        s->line->set_x_is_time(false);
        s->line->set_zoom_enabled(false);
        s->line->set_transparent_background(true);
        s->line->set_value_formatter(ui::TimeSeriesChart::Axis::Left, [this](double v) { return text(v); });
        const auto name = [this, across](double x) {
            const Axis& axis = across ? reading_.columns : reading_.rows;
            const int k = static_cast<int>(std::lround(x));
            return std::abs(x - k) < 1e-6 && k >= 0 && k < axis.size() ? axis.names.at(axis.rising(k)) : QString();
        };
        s->line->set_time_formatter(name);
        s->line->set_tick_time_formatter(name);
        s->bars = new ui::RangeRows(this);
        s->bars->set_scale(ui::RangeRows::Scale::Shared);
        s->bars->set_value_formatter([this](double v) { return text(v); });
        connect(s->bars, &ui::RangeRows::row_clicked, this, [this, across](const QString& id) {
            pick(across ? picked_.row : id.toInt(), across ? id.toInt() : picked_.column);
        });
        s->stack = new QStackedWidget(this);
        s->stack->setObjectName(QStringLiteral("sgpBody"));
        s->stack->addWidget(s->line);
        s->stack->addWidget(scrolling(s->bars));
        card(&s->header, s->stack);
    }
    root->addWidget(scrolling(body));
    place_cards();
}

void SurfaceGridPanel::place_cards() {
    const int columns = width() >= kSgpWide ? 2 : 1;
    const bool across = reading_.columns.size() != 1;
    const bool down = reading_.rows.size() != 1;
    const bool one = across != down;
    cards_.at(2)->setVisible(across || !down);
    cards_.at(3)->setVisible(down || !across);
    if (columns == columns_ && one == one_slice_)
        return;
    columns_ = columns;
    one_slice_ = one;
    // cards_: 0 map, 1 readings, 2 and 3 the slices.
    const int row_height = QFontMetrics(ui::fonts::font()).height() * 11;
    for (int i = 0; i < 4; ++i) {
        const bool used = i < (columns == 2 ? 2 : one ? 3 : 4);
        grid_->setRowMinimumHeight(i, used ? row_height : 0);
        grid_->setRowStretch(i, used ? 1 : 0);
        grid_->setColumnStretch(i, i < columns ? 1 : 0);
    }
    for (int i = 0; i < 4; ++i) {
        grid_->removeWidget(cards_.at(i));
        if (one && i >= 2) // the one that is left gets the row
            grid_->addWidget(cards_.at(i), columns == 2 ? 1 : 2, 0, 1, columns);
        else
            grid_->addWidget(cards_.at(i), i / columns, i % columns);
    }
}

void SurfaceGridPanel::set_input(const SurfaceGridInput& in) {
    const bool same = in.grid.rows == in_.grid.rows && in.grid.columns == in_.grid.columns && in.value == in_.value;
    in_ = in;
    if (!same || !std::isfinite(in_.grid.at(picked_.row, picked_.column)))
        picked_ = {};
    refresh();
}

void SurfaceGridPanel::refresh() {
    stale_ = !isVisible(); // behind another view: when it is opened
    if (stale_)
        return;
    reading_ = grd::read_grid(in_.grid);
    if (!picked_.valid())
        picked_ = reading_.highest;
    unit_ = sgp_unit(in_.value);
    // Enough decimals to tell a twentieth of the range apart.
    decimals_ = surface_decimals((reading_.highest.value - reading_.lowest.value) / 20, 0);
    place_cards();
    render();
}

void SurfaceGridPanel::pick(int row, int column) {
    const double v = in_.grid.at(row, column);
    if (!std::isfinite(v))
        return;
    picked_ = {row, column, v};
    render_tiles();
    render_slice(true);
    render_slice(false);
}

void SurfaceGridPanel::render() {
    picked_.value = in_.grid.at(picked_.row, picked_.column);
    render_tiles();
    render_map();
    render_slice(true);
    render_slice(false);
    render_readings();
}

QString SurfaceGridPanel::text(double v) const {
    if (unit_ == QLatin1String("%"))
        return fmt::pct(v, decimals_, false);
    if (unit_ == QLatin1String("bp"))
        return fmt::bp(v, decimals_, false);
    if (unit_.startsWith(QLatin1Char('$')))
        return fmt::money(v, QStringLiteral("USD"), fmt::Compact::None, std::max(2, decimals_));
    return fmt::number(v, decimals_);
}

QString SurfaceGridPanel::change_text(double v) const {
    if (unit_ == QLatin1String("%"))
        return fmt::pp(v, decimals_);
    if (unit_ == QLatin1String("bp"))
        return fmt::bp(v, decimals_);
    if (unit_.startsWith(QLatin1Char('$')))
        return fmt::signed_money(v, QStringLiteral("USD"), fmt::Compact::None, std::max(2, decimals_));
    return fmt::signed_number(v, decimals_);
}

QString SurfaceGridPanel::row_name(int row) const {
    const QString name = reading_.rows.names.value(row);
    return in_.grid.rows.isEmpty() ? tr("%1 %2").arg(in_.row_axis, name) : name;
}

QString SurfaceGridPanel::column_name(int column) const {
    const QString name = reading_.columns.names.value(column);
    return in_.grid.columns.isEmpty() ? tr("%1 %2").arg(in_.column_axis, name) : name;
}

QString SurfaceGridPanel::cell_name(const Cell& c) const {
    return tr("%1, %2").arg(row_name(c.row), column_name(c.column));
}

void SurfaceGridPanel::render_tiles() {
    const auto put = [this](const char* key, const QString& value, const QString& sub) {
        ui::StatTile* t = tiles_->tile(QString::fromLatin1(key));
        t->set_value(value);
        t->set_sub_label(sub);
    };
    const QString none = fmt::placeholder();
    const auto end = [&](const char* key, const Cell& c, int same) {
        put(key, c.valid() ? text(c.value) : none,
            !c.valid() ? QString()
            : same > 1 ? tr("cells: %1").arg(same)
                       : cell_name(c));
    };
    end("highest", reading_.highest, reading_.at_highest);
    end("lowest", reading_.lowest, reading_.at_lowest);
    end("picked", picked_, 1);
    const grd::Step& s = reading_.step;
    if (!s.valid()) {
        put("step", none, reading_.filled > 1 ? tr("no axis has an order") : QString());
    } else {
        const bool across = s.from.row == s.to.row;
        put("step", change_text(s.change()),
            across
                ? tr("%1 to %2 at %3").arg(column_name(s.from.column), column_name(s.to.column), row_name(s.from.row))
                : tr("%1 to %2 at %3").arg(row_name(s.from.row), row_name(s.to.row), column_name(s.from.column)));
    }
    put("middle", reading_.filled > 0 ? text(reading_.median) : none,
        reading_.filled > 0 ? tr("half are higher") : QString());
}

void SurfaceGridPanel::render_map() {
    if (in_.diverging)
        map_->set_diverging_scale();
    else
        map_->set_sequential_scale();
    map_->set_matrix(reading_.rows.names, reading_.columns.names, in_.grid.z);
    map_->set_state(reading_.filled > 0 ? ui::PaintedChart::Ready : ui::PaintedChart::Empty,
                    tr("This surface has no value to show."));
    map_header_->set_badge(reading_.filled > 0 ? tr("click a cell") : QString());
}

void SurfaceGridPanel::render_slice(bool across) {
    const Slice& s = across ? across_ : down_;
    const Axis& axis = across ? reading_.columns : reading_.rows;
    const Axis& other = across ? reading_.rows : reading_.columns;
    const auto value = [&](int at) { return across ? in_.grid.at(picked_.row, at) : in_.grid.at(at, picked_.column); };
    const int here = across ? picked_.column : picked_.row;
    s.header->set_title(tr("Along %1").arg(across ? in_.column_axis : in_.row_axis));
    s.header->set_badge(picked_.valid() ? tr("at %1").arg(across ? row_name(picked_.row) : column_name(picked_.column))
                                        : QString());
    s.stack->setCurrentIndex(axis.ordered ? 0 : 1);
    s.line->clear();
    if (axis.ordered && picked_.valid()) {
        // How it usually runs: only where the lines can be compared.
        if (other.size() >= 3 && (other.ordered || (across ? in_.grid.rows : in_.grid.columns).isEmpty())) {
            const QVector<double> middle = across ? grd::median_row(in_.grid) : grd::median_column(in_.grid);
            QVector<QPointF> points;
            for (int k = 0; k < axis.size(); ++k)
                points.append({double(k), middle.at(axis.rising(k))});
            s.line->add_series(
                {.name = tr("middle of all"), .points = points, .color = ui::ChartColorRole::Muted, .dashed = true});
        }
        // Room at both ends: the first and the last name and a point picked there would be cut. A line of its own,
        // because the crosshair would stop at these points.
        s.line->add_series({.points = {{-0.4, grd::kNoCell}, {axis.size() - 0.6, grd::kNoCell}},
                            .color = ui::ChartColorRole::Muted,
                            .show_in_legend = false,
                            .show_in_tooltip = false});
        QVector<QPointF> points;
        for (int k = 0; k < axis.size(); ++k)
            points.append({double(k), value(axis.rising(k))});
        const int line = s.line->add_series({.name = across ? row_name(picked_.row) : column_name(picked_.column),
                                             .points = points,
                                             .color = ui::ChartColorRole::Accent,
                                             .line_width = 2.0});
        s.line->add_marker({.x = double(axis.rising(here)), // its own inverse
                            .series = line,
                            .tooltip = tr("%1: %2").arg(cell_name(picked_), text(picked_.value)),
                            .color = ui::ChartColorRole::Accent});
    }
    s.line->set_state(picked_.valid() ? ui::ChartState::Ready : ui::ChartState::Empty,
                      tr("This surface has no value to show."));
    QVector<ui::RangeRow> rows;
    for (int i = 0; !axis.ordered && i < axis.size(); ++i) {
        const double v = value(i);
        if (!std::isfinite(v))
            continue;
        ui::RangeRow r;
        r.id = QString::number(i);
        r.label = across ? column_name(i) : row_name(i);
        r.low = r.box_low = std::min(0.0, v);
        r.high = r.box_high = std::max(0.0, v);
        r.value_text = text(v);
        r.tone = i == here ? ui::RangeRow::Tone::Accent : ui::RangeRow::Tone::Neutral;
        rows.append(r);
    }
    s.bars->set_reference(0);
    s.bars->set_rows(rows);
    s.bars->set_state(rows.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready,
                      tr("This surface has no value to show."));
}

QString SurfaceGridPanel::who(const QVector<Shape>& shapes, Shape shape, bool across) const {
    const Axis& lines = across ? reading_.rows : reading_.columns;
    const bool things = !lines.ordered && !(across ? in_.grid.rows : in_.grid.columns).isEmpty();
    const auto n = shapes.count(shape);
    if (!things || shapes.size() > kSgpFew)
        return QString::number(n);
    QStringList names;
    for (int i = 0; i < shapes.size(); ++i) {
        if (shapes.at(i) == shape)
            names.append(across ? row_name(i) : column_name(i));
    }
    return names.join(QStringLiteral(", "));
}

QString SurfaceGridPanel::along_sentence(bool across, QString* basis) const {
    const grd::Along& a = across ? reading_.across : reading_.down;
    const Axis& axis = across ? reading_.columns : reading_.rows;
    const Axis& lines = across ? reading_.rows : reading_.columns;
    const QString name = across ? in_.column_axis : in_.row_axis;
    const auto place = [&](int at) { return across ? column_name(at) : row_name(at); };
    const QString from = place(axis.rising(0));
    const QString to = place(axis.rising(axis.size() - 1));
    const bool things = !lines.ordered && !(across ? in_.grid.rows : in_.grid.columns).isEmpty();
    const bool agree = 2 * a.with_common >= a.lines;

    QStringList more;
    if (agree && (!things || a.lines == 1)) {
        // What that means in numbers, on the line in the middle.
        const QVector<double> middle = across ? grd::median_row(in_.grid) : grd::median_column(in_.grid);
        int first = -1;
        int last = -1;
        for (int k = 0; k < axis.size(); ++k) {
            if (!std::isfinite(middle.at(axis.rising(k))))
                continue;
            first = first < 0 ? axis.rising(k) : first;
            last = axis.rising(k);
        }
        const bool one = a.lines == 1;
        if (first >= 0 && a.turn >= 0)
            more.append(
                (one ? tr("%1 at %2, %3 at %4, %5 at %6.") : tr("The middle line: %1 at %2, %3 at %4, %5 at %6."))
                    .arg(text(middle.at(first)), place(first), text(middle.at(a.turn)), place(a.turn),
                         text(middle.at(last)), place(last)));
        else if (first >= 0)
            more.append((one ? tr("From %1 to %2.") : tr("The middle line goes from %1 to %2."))
                            .arg(text(middle.at(first)), text(middle.at(last))));
    }
    const std::pair<Shape, QString> others[] = {{Shape::Rises, tr("Rising: %1.")},
                                                {Shape::Falls, tr("Falling: %1.")},
                                                {Shape::Hump, tr("Highest in the middle: %1.")},
                                                {Shape::Dip, tr("Lowest in the middle: %1.")},
                                                {Shape::Uneven, tr("Up and down: %1.")},
                                                {Shape::Flat, tr("Hardly changing: %1.")}};
    for (const auto& [shape, words] : others) {
        if (a.shapes.contains(shape) && (!agree || shape != a.common))
            more.append(words.arg(who(a.shapes, shape, across)));
    }
    *basis = more.join(QLatin1Char(' '));
    if (!agree)
        return tr("Along %1 the lines run in different ways.").arg(name);

    // Which of the lines do it: "(STRIKE: 15 of 17)", "(CL, HO)", nothing for a single one.
    const QString share =
        a.lines == 1 ? QString()
        : things && a.shapes.size() <= kSgpFew
            ? tr(" (%1)").arg(who(a.shapes, a.common, across))
            : tr(" (%1: %2 of %3)").arg(across ? in_.row_axis : in_.column_axis).arg(a.with_common).arg(a.lines);
    switch (a.common) {
        case Shape::Rises:
            return tr("Along %1 it rises from %2 to %3%4.").arg(name, from, to, share);
        case Shape::Falls:
            return tr("Along %1 it falls from %2 to %3%4.").arg(name, from, to, share);
        case Shape::Hump:
            return tr("Along %1 it is highest in the middle, near %2%3.").arg(name, place(a.turn), share);
        case Shape::Dip:
            return tr("Along %1 it is lowest in the middle, near %2%3.").arg(name, place(a.turn), share);
        case Shape::Flat:
            return tr("Along %1 it hardly changes%2.").arg(name, share);
        case Shape::Uneven:
            return tr("Along %1 it goes up and down%2.").arg(name, share);
        case Shape::Unknown:
            break;
    }
    return {};
}

void SurfaceGridPanel::render_readings() {
    using Tone = ui::Insight::Tone;
    QVector<ui::Insight> out;
    const auto say = [&out](double weight, Tone tone, const QString& headline, const QString& detail = {}) {
        if (!headline.isEmpty())
            out.append({.weight = weight, .tone = tone, .headline = headline, .detail = detail});
    };
    if (reading_.odd.valid())
        say(10, Tone::Caution,
            tr("%1 stands out from its neighbours: %2 where they suggest %3.")
                .arg(cell_name(reading_.odd), text(reading_.odd.value), text(reading_.odd_expected)),
            tr("Perhaps a wrong number: check it before using this surface."));
    // Names of things may be quoted in units of their own (currency pairs): then only a unit makes them comparable.
    const bool comparable = !unit_.isEmpty() || (reading_.rows.ordered && reading_.columns.ordered);
    if (std::isfinite(reading_.by_rows) && comparable) {
        const bool columns_first = reading_.by_columns >= reading_.by_rows;
        const QString first = columns_first ? in_.column_axis : in_.row_axis;
        const QString second = columns_first ? in_.row_axis : in_.column_axis;
        const QString most = fmt::pct(100 * std::max(reading_.by_columns, reading_.by_rows), 0, false);
        const QString least = fmt::pct(100 * std::min(reading_.by_columns, reading_.by_rows), 0, false);
        if (std::max(reading_.by_columns, reading_.by_rows) >= 0.6)
            say(8, Tone::Neutral,
                tr("%1 matters most: it explains %2 of all differences, %3 %4.").arg(first, most, second, least));
        else if (reading_.by_columns + reading_.by_rows >= 0.6)
            say(8, Tone::Neutral,
                tr("Both axes matter: %1 explains %2 of all differences, %3 %4.").arg(first, most, second, least));
        else
            say(8, Tone::Neutral,
                tr("Neither axis explains it alone: %1 %2 of all differences, %3 %4.").arg(first, most, second, least),
                tr("The rest lies in how the two go together."));
    }
    for (const bool across : {true, false}) {
        if ((across ? reading_.across : reading_.down).lines == 0)
            continue;
        QString basis;
        const QString headline = along_sentence(across, &basis);
        say(across ? 7 : 6, Tone::Neutral, headline, basis);
    }
    if (reading_.filled > 1 && !reading_.rows.ordered && !reading_.columns.ordered)
        say(3, Tone::Neutral, tr("Neither axis has an order, so nothing is said to rise or fall along it."));
    if (reading_.filled > 0 && reading_.filled < reading_.cells)
        say(2, Tone::Neutral,
            tr("Cells without a value: %1 of %2.").arg(reading_.cells - reading_.filled).arg(reading_.cells),
            tr("They are left out of everything here."));
    readings_->set_insights(out);
    readings_->set_empty_text(tr("This surface has no value to read."));
}

void SurfaceGridPanel::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    place_cards();
}

void SurfaceGridPanel::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    if (stale_)
        refresh();
}

void SurfaceGridPanel::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(e);
}

void SurfaceGridPanel::retranslate() {
    const auto tile = [this](const char* key, const QString& label, const QString& tip) {
        ui::StatTile* t = tiles_->tile(QString::fromLatin1(key));
        t->set_label(label);
        t->set_tooltip_text(tip);
    };
    tile("highest", tr("HIGHEST"), tr("The highest value of the surface and where it stands."));
    tile("lowest", tr("LOWEST"), tr("The lowest value of the surface and where it stands."));
    tile("step", tr("LARGEST STEP"),
         tr("The largest change from one cell to the next, along an axis whose names count something. Where the names "
            "stand unevenly apart, a wide gap makes a large step."));
    tile("middle", tr("MIDDLE VALUE"), tr("Half of the cells are higher, half are lower."));
    tile("picked", tr("PICKED"), tr("The cell picked on the map; the slices go through it."));
    map_header_->set_title(tr("The surface from above"));
    readings_header_->set_title(tr("What stands out"));
    map_->setAccessibleName(tr("The values of the surface as a table of colours"));
    readings_->setAccessibleName(tr("What stands out in this surface"));
    for (const Slice* s : {&across_, &down_}) {
        s->line->setAccessibleName(tr("Slice through the picked cell"));
        s->bars->setAccessibleName(tr("Slice through the picked cell"));
        s->bars->set_range_names(tr("Value"), tr("Value"));
    }
    render();
}

} // namespace fincept::surface
