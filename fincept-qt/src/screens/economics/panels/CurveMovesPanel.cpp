// src/screens/economics/panels/CurveMovesPanel.cpp
#include "screens/economics/panels/CurveMovesPanel.h"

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

#include <QEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QScrollArea>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::screens {

namespace fmt = fincept::ui::formatting;
namespace an = fincept::services::analytics;

namespace {

QString cmp_sheet() {
    return QStringLiteral("#cmpRoot{background:%1;}#cmpCard{background:%2;border:1px solid %3;}"
                          "QScrollArea#cmpScroll{background:transparent;border:none;}"
                          "QWidget#cmpScrollBody{background:transparent;}")
        .arg(ui::colors::BG_BASE(), ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM());
}

QString cmp_yield(double percent) {
    return std::isfinite(percent) ? fmt::pct(percent, 2, false) : fmt::placeholder();
}

QString cmp_bp(double bp) {
    return std::isfinite(bp) ? fmt::bp(bp) : fmt::placeholder();
}

} // namespace

CurveMovesPanel::CurveMovesPanel(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("cmpRoot"));
    setAttribute(Qt::WA_StyledBackground, true);
    setStyleSheet(cmp_sheet()); // the only sheet, before any child exists

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(4, 4, 4, 4);
    root->setSpacing(4);
    tiles_ = new ui::KpiStrip(this);
    for (const char* key : {"y2", "y10", "y30", "s210", "s3m10", "bend"})
        tiles_->add_tile(QString::fromLatin1(key), QString());
    root->addWidget(tiles_);

    const auto card = [this](ui::PanelHeader** header, QVBoxLayout** inner) {
        auto* frame = new QFrame(this);
        frame->setObjectName(QStringLiteral("cmpCard"));
        auto* v = new QVBoxLayout(frame);
        v->setContentsMargins(1, 1, 1, 1);
        v->setSpacing(0);
        *header = new ui::PanelHeader(QString(), frame);
        v->addWidget(*header);
        *inner = v;
        return frame;
    };
    auto* body = new QHBoxLayout;
    body->setSpacing(4);
    root->addLayout(body, 1);
    auto* left = new QVBoxLayout;
    left->setSpacing(4);
    body->addLayout(left, 3);
    auto* right = new QVBoxLayout;
    right->setSpacing(4);
    body->addLayout(right, 2);

    QVBoxLayout* inner = nullptr;
    left->addWidget(card(&curves_header_, &inner), 5);
    curves_ = new ui::TimeSeriesChart(this);
    curves_->set_x_is_time(false);
    curves_->set_zoom_enabled(false);
    curves_->set_transparent_background(true);
    curves_->set_value_formatter(ui::TimeSeriesChart::Axis::Left, [](double v) { return fmt::pct(v, 2, false); });
    // The maturities stand at equal distances: on a scale of years the short ones would lie on each other.
    const auto tenor = [this](double x) {
        const int i = static_cast<int>(std::lround(x));
        return std::abs(x - i) < 1e-6 && i >= 0 && i < history_.years.size() ? tenor_name(i) : QString();
    };
    curves_->set_time_formatter(tenor);
    curves_->set_tick_time_formatter(tenor);
    inner->addWidget(curves_, 1);

    auto* lower = new QHBoxLayout;
    lower->setSpacing(4);
    left->addLayout(lower, 4);
    lower->addWidget(card(&steepness_header_, &inner), 3);
    steepness_ = new ui::TimeSeriesChart(this);
    steepness_->set_utc(true);
    steepness_->set_transparent_background(true);
    steepness_->set_value_formatter(ui::TimeSeriesChart::Axis::Left, [](double v) { return fmt::bp(v); });
    inner->addWidget(steepness_, 1);
    lower->addWidget(card(&change_header_, &inner), 2);
    change_ = new ui::BarChart(this);
    change_->set_value_formatter([](double v) { return fmt::bp(v); });
    inner->addWidget(change_, 1);

    right->addWidget(card(&readings_header_, &inner), 3);
    auto* scroll = new QScrollArea(this);
    scroll->setObjectName(QStringLiteral("cmpScroll"));
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* list = new QWidget;
    list->setObjectName(QStringLiteral("cmpScrollBody"));
    auto* ll = new QVBoxLayout(list);
    ll->setContentsMargins(0, 2, 0, 2);
    readings_ = new ui::InsightList(list);
    ll->addWidget(readings_);
    ll->addStretch(1);
    scroll->setWidget(list);
    inner->addWidget(scroll, 1);

    right->addWidget(card(&ranges_header_, &inner), 4);
    ranges_ = new ui::RangeRows(this);
    inner->addWidget(ranges_, 1);

    fmt::on_format_changed(this, [this]() { render(); });
    // The bars hold theme colours.
    connect(&ui::ThemeManager::instance(), &ui::ThemeManager::appearance_settled, this, [this]() { render_change(); });
    retranslate();
}

void CurveMovesPanel::set_rows(const QJsonArray& rows) {
    history_ = an::curve_history(rows);
    render();
}

QString CurveMovesPanel::tenor_name(int tenor) const {
    const double y = history_.years.value(tenor);
    return y < 1 ? tr("%1M").arg(std::lround(y * 12)) : tr("%1Y").arg(std::lround(y));
}

int CurveMovesPanel::day_back(int days) const {
    return history_.days.isEmpty() ? -1 : an::day_on_or_before(history_, history_.days.last().date.addDays(-days));
}

void CurveMovesPanel::render() {
    render_tiles();
    render_curves();
    render_change();
    render_steepness();
    render_ranges();
    render_readings();
}

void CurveMovesPanel::render_tiles() {
    const int last = static_cast<int>(history_.days.size()) - 1;
    const int month = day_back(30);
    const auto yield_tile = [&](const char* key, double years) {
        ui::StatTile* t = tiles_->tile(QString::fromLatin1(key));
        const double now = an::yield_at(history_, last, years);
        const double move = (now - an::yield_at(history_, month, years)) * 100;
        t->set_value(cmp_yield(now));
        t->set_sub_label(std::isfinite(move) ? tr("%1 in a month").arg(fmt::bp(move)) : QString());
    };
    yield_tile("y2", 2);
    yield_tile("y10", 10);
    yield_tile("y30", 30);
    const auto spread_tile = [&](const char* key, double long_years, double short_years) {
        const an::SpreadReading r = an::read_spread(an::curve_spread(history_, long_years, short_years));
        ui::StatTile* t = tiles_->tile(QString::fromLatin1(key));
        t->set_value(cmp_bp(r.now));
        t->set_sub_label(r.days == 0 ? QString() : r.inverted ? tr("inverted") : tr("not inverted"));
        t->set_tone(r.inverted ? ui::StatTile::Tone::Warning : ui::StatTile::Tone::Neutral);
    };
    spread_tile("s210", 10, 2);
    spread_tile("s3m10", 10, 0.25);
    const double bend =
        (2 * an::yield_at(history_, last, 5) - an::yield_at(history_, last, 2) - an::yield_at(history_, last, 10)) *
        100;
    ui::StatTile* t = tiles_->tile(QStringLiteral("bend"));
    t->set_value(cmp_bp(bend));
    t->set_sub_label(!std::isfinite(bend) ? QString() : bend < 0 ? tr("dips at 5 years") : tr("bulges at 5 years"));
}

void CurveMovesPanel::render_curves() {
    curves_->clear();
    if (!history_.usable()) {
        curves_->set_state(ui::ChartState::Empty, tr("No yields to draw."));
        curves_header_->set_badge(QString());
        return;
    }
    const int last = static_cast<int>(history_.days.size()) - 1;
    struct Then {
        int day;
        QString name;
    };
    const QVector<Then> shown{{day_back(360), tr("A year ago")},
                              {day_back(91), tr("3 months ago")},
                              {day_back(30), tr("A month ago")},
                              {last, tr("Now")}};
    // Room at both ends: the name of the last maturity would be left out. No crosshair stops there.
    curves_->add_series({.points = {{-0.4, qQNaN()}, {double(history_.years.size()) - 0.6, qQNaN()}},
                         .color = ui::ChartColorRole::Muted,
                         .show_in_legend = false,
                         .show_in_tooltip = false});
    int slot = 0;
    for (const Then& c : shown) {
        const int color = slot++;
        if (c.day < 0)
            continue;
        QVector<QPointF> points;
        for (int i = 0; i < history_.years.size(); ++i) {
            const double y = history_.days.at(c.day).yields.at(i);
            if (std::isfinite(y))
                points.append({double(i), y});
        }
        ui::TimeSeriesChart::SeriesSpec s;
        s.name = c.name;
        s.points = points;
        const bool now = c.day == last;
        s.color = now ? ui::ChartColorRole::Accent : ui::ChartColorRole::Palette;
        s.palette_index = now ? -1 : color + 1;
        s.line_width = now ? 2.5 : 1.25;
        s.dashed = color == 0;
        curves_->add_series(s);
    }
    curves_->set_state(ui::ChartState::Ready);
    curves_header_->set_badge(fmt::calendar_date(history_.days.last().date));
}

void CurveMovesPanel::render_change() {
    const int last = static_cast<int>(history_.days.size()) - 1;
    const an::CurveMove month = an::curve_move(history_, day_back(30), last);
    const an::CurveMove quarter = an::curve_move(history_, day_back(91), last);
    QStringList names;
    for (int i = 0; i < history_.years.size(); ++i)
        names.append(tenor_name(i));
    QVector<ui::BarSeries> series;
    if (!quarter.change.isEmpty())
        series.append({tr("3 months"), quarter.change, ui::colors::chart_color(1)});
    if (!month.change.isEmpty())
        series.append({tr("1 month"), month.change, QColor(ui::colors::AMBER())});
    change_->set_categories(names);
    change_->set_series(series);
    change_->set_state(series.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready,
                       tr("Needs a month of yields."));
}

void CurveMovesPanel::render_steepness() {
    steepness_->clear();
    steepness_->clear_annotations();
    const struct {
        double long_years;
        double short_years;
        QString name;
        bool main;
    } lines[] = {{10, 0.25, tr("10Y less 3M"), false}, {10, 2, tr("10Y less 2Y"), true}};
    bool any = false;
    for (const auto& l : lines) {
        const QVector<QPointF> points = an::curve_spread(history_, l.long_years, l.short_years);
        if (points.size() < 2)
            continue;
        any = true;
        ui::TimeSeriesChart::SeriesSpec s;
        s.name = l.name;
        s.points = points;
        s.color = l.main ? ui::ChartColorRole::Accent : ui::ChartColorRole::Palette;
        s.palette_index = l.main ? -1 : 1;
        s.line_width = l.main ? 2.0 : 1.5;
        steepness_->add_series(s);
    }
    if (any)
        steepness_->add_hline(0, tr("inverted below"), ui::ChartColorRole::Muted);
    steepness_->set_state(any ? ui::ChartState::Ready : ui::ChartState::Empty, tr("Needs several days of yields."));
}

void CurveMovesPanel::render_ranges() {
    QVector<ui::RangeRow> rows;
    const auto row = [&rows](const QString& name, QVector<double> values, double now, const QString& text,
                             const std::function<QString(double)>& format) {
        values.erase(std::remove_if(values.begin(), values.end(), [](double v) { return !std::isfinite(v); }),
                     values.end());
        if (values.size() < 20 || !std::isfinite(now))
            return;
        std::sort(values.begin(), values.end());
        const auto at = [&values](double q) {
            return values.at(static_cast<qsizetype>(std::lround(q * double(values.size() - 1))));
        };
        ui::RangeRow r;
        r.id = name;
        r.label = name;
        r.low = values.first();
        r.high = values.last();
        r.box_low = at(0.25);
        r.box_high = at(0.75);
        r.mid = at(0.5);
        r.current = now;
        r.tone = ui::RangeRow::Tone::Accent;
        r.value_text = text;
        const auto below = std::count_if(values.cbegin(), values.cend(), [now](double v) { return v < now; });
        r.note = fmt::pct(100.0 * double(below) / double(values.size()), 0, false);
        r.format = format;
        rows.append(r);
    };
    const int last = static_cast<int>(history_.days.size()) - 1;
    for (int t = 0; t < history_.years.size(); ++t) {
        QVector<double> values;
        values.reserve(history_.days.size());
        for (const an::CurveDay& d : std::as_const(history_.days))
            values.append(d.yields.at(t));
        const double now = last >= 0 ? history_.days.at(last).yields.at(t) : an::kNoYield;
        row(tenor_name(t), values, now, cmp_yield(now), cmp_yield);
    }
    ranges_->set_rows(rows);
    ranges_->set_state(rows.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready,
                       tr("Needs 20 days of yields."));
    ranges_header_->set_badge(
        history_.days.isEmpty() ? QString() : tr("since %1").arg(fmt::calendar_date(history_.days.first().date)));
}

void CurveMovesPanel::render_readings() {
    using Kind = an::CurveFact::Kind;
    using Move = an::CurveMove::Kind;
    using Tone = ui::Insight::Tone;
    QVector<ui::Insight> out;
    const QVector<an::CurveFact> facts = an::curve_facts(history_);
    for (const an::CurveFact& f : facts) {
        ui::Insight i;
        i.weight = f.weight;
        switch (f.kind) {
            case Kind::Inverted:
                i.tone = Tone::Caution;
                i.headline = tr("The curve is inverted: ten years pay %1 less than two.").arg(fmt::bp(-f.a, 0, false));
                i.detail =
                    (f.day.isValid() ? tr("Since %1.").arg(fmt::calendar_date(f.day)) : tr("On every day shown.")) +
                    QLatin1Char(' ') +
                    tr("Most US recessions since the 1960s followed an inversion, some of them more than a year "
                       "later.");
                break;
            case Kind::Upright:
                i.headline =
                    tr("Ten years pay %1 more than two: the curve is not inverted.").arg(fmt::bp(f.a, 0, false));
                i.detail = f.n > 0 ? tr("Not since %1; inverted on %2 of the %3 days shown.")
                                         .arg(fmt::calendar_date(f.day))
                                         .arg(f.n)
                                         .arg(f.m)
                                   : tr("On none of the %1 days shown was it inverted.").arg(f.m);
                break;
            case Kind::BillsPay:
                i.tone = Tone::Caution;
                i.headline = tr("Three-month bills pay %1 more than ten years.").arg(fmt::bp(-f.a, 0, false));
                i.detail = tr("Waiting is paid better than lending long: the market expects lower rates.");
                break;
            case Kind::MonthMove: {
                const QString ends =
                    tr("2 years %1, 10 years %2 since %3.").arg(fmt::bp(f.a), fmt::bp(f.b), fmt::calendar_date(f.day));
                switch (f.move) {
                    case Move::Little:
                    case Move::Unknown:
                        i.headline = tr("The curve has hardly moved in a month.");
                        break;
                    case Move::Up:
                        i.headline =
                            tr("Yields rose together in the past month: bond prices fell all along the curve.");
                        break;
                    case Move::Down:
                        i.headline =
                            tr("Yields fell together in the past month: bond prices rose all along the curve.");
                        break;
                    case Move::ShortFellMore:
                        i.headline =
                            tr("Short yields fell more than long ones in the past month: the curve grew steeper.");
                        i.tone = Tone::Neutral;
                        break;
                    case Move::LongRoseMore:
                        i.headline =
                            tr("Long yields rose more than short ones in the past month: long bonds lost most.");
                        break;
                    case Move::ShortRoseMore:
                        i.headline =
                            tr("Short yields rose more than long ones in the past month: the curve grew flatter.");
                        break;
                    case Move::LongFellMore:
                        i.headline =
                            tr("Long yields fell more than short ones in the past month: long bonds gained most.");
                        break;
                }
                i.detail = ends;
                break;
            }
            case Kind::HighYield:
                i.headline = tr("The 10-year yield is high for this period: %1, above %2 of the days shown.")
                                 .arg(cmp_yield(f.a), fmt::pct(f.b, 0, false));
                i.detail = tr("Days shown: %1.").arg(f.m);
                break;
            case Kind::LowYield:
                i.headline = tr("The 10-year yield is low for this period: %1, below %2 of the days shown.")
                                 .arg(cmp_yield(f.a), fmt::pct(100 - f.b, 0, false));
                i.detail = tr("Days shown: %1.").arg(f.m);
                break;
            case Kind::BestTenor:
                i.headline = tr("The highest yield is paid for %1: %2.").arg(tenor_name(f.n), cmp_yield(f.a));
                i.detail =
                    tr("A longer bond loses more when yields rise: about 1% of its price per year of duration and "
                       "percentage point.");
                break;
        }
        out.append(i);
    }
    readings_->set_insights(out);
    readings_->set_empty_text(tr("No yields to read."));
}

void CurveMovesPanel::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(e);
}

void CurveMovesPanel::retranslate() {
    const auto tile = [this](const char* key, const QString& label, const QString& tip) {
        ui::StatTile* t = tiles_->tile(QString::fromLatin1(key));
        t->set_label(label);
        t->set_tooltip_text(tip);
    };
    tile("y2", tr("2 YEARS"), tr("Yield of a 2-year Treasury note: mostly what the market expects of the Fed."));
    tile("y10", tr("10 YEARS"), tr("Yield of a 10-year Treasury note: the base for mortgages and company debt."));
    tile("y30", tr("30 YEARS"), tr("Yield of a 30-year Treasury bond."));
    tile("s210", tr("10Y LESS 2Y"),
         tr("Steepness of the curve in basis points (1 bp = 0.01%). Below zero it is inverted."));
    tile("s3m10", tr("10Y LESS 3M"), tr("The same against 3-month bills."));
    tile("bend", tr("BEND AT 5Y"),
         tr("Twice the 5-year yield less the 2- and the 10-year one: how far the middle stands out."));
    curves_header_->set_title(tr("The curve now and then"));
    change_header_->set_title(tr("Change by maturity"));
    steepness_header_->set_title(tr("Steepness"));
    ranges_header_->set_title(tr("High or low?"));
    readings_header_->set_title(tr("What stands out"));
    curves_->setAccessibleName(tr("The yield curve now and then"));
    change_->setAccessibleName(tr("Change of the yields by maturity"));
    steepness_->setAccessibleName(tr("Steepness of the yield curve through time"));
    ranges_->setAccessibleName(tr("Each yield in its range of the past year"));
    readings_->setAccessibleName(tr("What stands out"));
    ranges_->set_headings(tr("Maturity"), tr("Lowest … highest"), tr("Now"), tr("Above"));
    ranges_->set_range_names(tr("Lowest … highest"), tr("Middle half"));
    render();
}

} // namespace fincept::screens
