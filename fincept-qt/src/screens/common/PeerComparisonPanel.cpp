#include "screens/common/PeerComparisonPanel.h"

#include "ui/charts/FanChart.h"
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

#include <QComboBox>
#include <QDateTime>
#include <QEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QScrollArea>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::screens {

namespace fmt = fincept::ui::formatting;
namespace an = fincept::services::analytics;

namespace {

QString pcp_sheet() {
    return QStringLiteral("#pcpRoot{background:%1;}#pcpCard{background:%2;border:1px solid %3;}"
                          "QScrollArea#pcpScroll{background:transparent;border:none;}"
                          "QWidget#pcpScrollBody{background:transparent;}")
               .arg(ui::colors::BG_BASE(), ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM()) +
           QStringLiteral(
               "QLabel#pcpNote{color:%1;font-family:%2;font-size:%3px;padding:4px 10px;border-top:1px solid %4;}")
               .arg(ui::colors::TEXT_SECONDARY(), QString(ui::fonts::DATA_FAMILY))
               .arg(ui::fonts::px(-4))
               .arg(ui::colors::BORDER_DIM()) +
           QStringLiteral("QComboBox#pcpPicker{background:transparent;color:%1;border:1px solid %2;padding:1px 6px;"
                          "font-family:%3;font-size:%4px;font-weight:600;}"
                          "QComboBox#pcpPicker::drop-down{border:none;width:16px;}"
                          // The sides in the colour behind them: next to a transparent edge Qt draws a bar.
                          "QComboBox#pcpPicker::down-arrow{image:none;width:0;height:0;border-left:4px solid %8;"
                          "border-right:4px solid %8;border-top:5px solid %1;margin-right:6px;}"
                          "QComboBox#pcpPicker QAbstractItemView{background:%5;color:%1;border:1px solid %6;"
                          "selection-background-color:%7;}")
               .arg(ui::colors::TEXT_PRIMARY(), ui::colors::BORDER_DIM(), QString(ui::fonts::DATA_FAMILY))
               .arg(ui::fonts::px(-4))
               .arg(ui::colors::BG_RAISED(), ui::colors::BORDER_MED(), ui::colors::BG_HOVER(),
                    ui::colors::BG_SURFACE());
}

/// 2015-07-01 -> 2015.5: whole years are what the axis of the spread counts in.
double pcp_year(double x_ms) {
    const QDate d = an::series_date(x_ms);
    return d.year() + (d.month() - 1) / 12.0;
}

} // namespace

PeerComparisonPanel::PeerComparisonPanel(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("pcpRoot"));
    setAttribute(Qt::WA_StyledBackground, true);
    setStyleSheet(pcp_sheet()); // the only sheet, before any child exists

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(4, 4, 4, 4);
    root->setSpacing(4);
    tiles_ = new ui::KpiStrip(this);
    for (const char* key : {"high", "low", "middle", "own", "width"})
        tiles_->add_tile(QString::fromLatin1(key), QString());
    root->addWidget(tiles_);

    auto* columns = new QHBoxLayout;
    columns->setSpacing(4);
    root->addLayout(columns, 1);
    const auto card = [this](ui::PanelHeader** header, QVBoxLayout** inner) {
        auto* frame = new QFrame(this);
        frame->setObjectName(QStringLiteral("pcpCard"));
        auto* v = new QVBoxLayout(frame);
        v->setContentsMargins(1, 1, 1, 1);
        v->setSpacing(0);
        *header = new ui::PanelHeader(QString(), frame);
        (*header)->badge_label()->setMinimumWidth(1); // may be cut, must not widen the screen
        v->addWidget(*header);
        *inner = v;
        return frame;
    };
    const auto scrolling = [this](QWidget* body) {
        auto* scroll = new QScrollArea(this);
        scroll->setObjectName(QStringLiteral("pcpScroll"));
        scroll->setWidgetResizable(true);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        body->setObjectName(QStringLiteral("pcpScrollBody"));
        scroll->setWidget(body);
        return scroll;
    };

    QVBoxLayout* inner = nullptr;
    columns->addWidget(card(&rows_header_, &inner), 5);
    picker_ = new QComboBox(this);
    picker_->setObjectName(QStringLiteral("pcpPicker"));
    picker_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    picker_->setMinimumContentsLength(16);
    connect(picker_, &QComboBox::activated, this, [this](int i) { pick(picker_->itemData(i).toInt()); });
    rows_header_->add_control(picker_);
    rows_ = new ui::RangeRows;
    rows_->set_scale(ui::RangeRows::Scale::Shared);
    connect(rows_, &ui::RangeRows::row_clicked, this, [this](const QString& id) { pick(id.toInt()); });
    inner->addWidget(scrolling(rows_), 1);
    note_ = new QLabel(this);
    note_->setObjectName(QStringLiteral("pcpNote"));
    note_->setTextFormat(Qt::PlainText);
    note_->setWordWrap(true);
    inner->addWidget(note_);

    auto* right = new QVBoxLayout;
    right->setSpacing(4);
    columns->addLayout(right, 6);
    right->addWidget(card(&readings_header_, &inner), 1);
    auto* body = new QWidget;
    auto* body_layout = new QVBoxLayout(body);
    body_layout->setContentsMargins(0, 2, 0, 2);
    readings_ = new ui::InsightList(body);
    body_layout->addWidget(readings_);
    body_layout->addStretch(1);
    inner->addWidget(scrolling(body), 1);
    auto* charts = new QHBoxLayout;
    charts->setSpacing(4);
    right->addLayout(charts, 1);
    charts->addWidget(card(&spread_header_, &inner), 1);
    spread_ = new ui::FanChart(this);
    spread_->set_x_formatter([this](double x) {
        const int month = static_cast<int>(std::lround((x - std::floor(x)) * 12));
        return month == 0 || month == 12
                   ? QString::number(std::lround(x))
                   : period_text(an::series_ms(QDate(static_cast<int>(std::floor(x)), month + 1, 1)));
    });
    spread_->set_value_formatter([this](double v) { return axis_text(v); });
    inner->addWidget(spread_, 1);
    charts->addWidget(card(&scatter_header_, &inner), 1);
    scatter_ = new ui::ScatterChart(this);
    scatter_->set_axis_formatters([this](double v) { return axis_text(v); }, [this](double v) { return axis_text(v); });
    scatter_->set_max_labels(6);
    connect(scatter_, &ui::ScatterChart::point_clicked, this, [this](const QString& id) { pick(id.toInt()); });
    inner->addWidget(scatter_, 1);

    fmt::on_format_changed(this, [this]() { render(); });
    retranslate();
}

// ── Input ────────────────────────────────────────────────────────────────────

void PeerComparisonPanel::set_peers(const an::PeerList& list, int picked) {
    list_ = list;
    picked_ = picked >= 0 && picked < list_.series.size() ? picked : -1;
    for (int i = 0; i < list_.series.size() && !wanted_.isEmpty(); ++i) {
        if (list_.series.at(i).name == wanted_)
            picked_ = i;
    }
    stale_ = true;
    if (isVisible())
        compute(); // else showEvent() does
}

void PeerComparisonPanel::pick(int series) {
    if (series < 0 || series >= list_.series.size() || series == picked_)
        return;
    picked_ = series;
    wanted_ = list_.series.at(series).name;
    render();
}

void PeerComparisonPanel::compute() {
    stale_ = false;
    cmp_ =
        an::compare_peers(list_.series, list_.kind, list_.projected_from, double(QDateTime::currentMSecsSinceEpoch()));
    choose_scale();
    {
        const QSignalBlocker quiet(picker_);
        picker_->clear();
        QVector<QPair<QString, int>> all;
        for (const an::PeerRow& r : std::as_const(cmp_.rows))
            all.append({name(r.series), r.series});
        std::sort(all.begin(), all.end(),
                  [](const auto& a, const auto& b) { return a.first.localeAwareCompare(b.first) < 0; });
        for (const auto& one : std::as_const(all))
            picker_->addItem(one.first, one.second);
    }
    picker_->setVisible(cmp_.rows.size() > 8);
    render();
}

void PeerComparisonPanel::choose_scale() {
    log_ = false;
    lo_ = hi_ = 0;
    decimals_ = 1;
    if (!cmp_.usable())
        return;
    log_ = cmp_.by_ratio && cmp_.rows.first().value >= 100 * cmp_.rows.last().value;
    const double size = std::max(std::abs(cmp_.upper), std::abs(cmp_.lower));
    decimals_ = size >= 100 ? 0 : size >= 1 ? 1 : 2;
    // One country at 300 % would press the other 180 together: the axis ends two and a half widths of the
    // middle half beyond it, dots further out stay at its edge, and the note says so.
    if (log_ || cmp_.rows.size() < 12)
        return;
    double least = cmp_.rows.last().value;
    double most = cmp_.rows.first().value;
    for (const an::PeerRow& r : std::as_const(cmp_.rows)) {
        least = std::isfinite(r.low) ? std::min(least, r.low) : least;
        most = std::isfinite(r.high) ? std::max(most, r.high) : most;
    }
    const double reach = 2.5 * (cmp_.upper - cmp_.lower);
    const double lo = std::max(least, cmp_.lower - reach);
    const double hi = std::min(most, cmp_.upper + reach);
    if (hi > lo && most - least > 1.6 * (hi - lo)) {
        lo_ = lo;
        hi_ = hi;
    }
}

// ── Text ─────────────────────────────────────────────────────────────────────

double PeerComparisonPanel::scaled(double v) const {
    return !log_ ? v : v > 0 ? std::log10(v) : an::kNoStat;
}

QString PeerComparisonPanel::value_text(double v) const {
    if (!std::isfinite(v))
        return fmt::placeholder();
    switch (list_.kind) {
        case an::SeriesKind::Percent:
            return fmt::pct(v, decimals_, false);
        case an::SeriesKind::BasisPoints:
            return fmt::bp(v, 0, false);
        case an::SeriesKind::Points:
        case an::SeriesKind::Level:
            break;
    }
    const double size = std::abs(v);
    if (size >= 1e5)
        return fmt::compact(v);
    return fmt::number(v, size >= 100 ? 0 : size >= 1 || size == 0 ? decimals_ : 3);
}

QString PeerComparisonPanel::axis_text(double v) const {
    return value_text(log_ ? std::pow(10.0, v) : v);
}

QString PeerComparisonPanel::change_text(double v) const {
    if (!std::isfinite(v))
        return fmt::placeholder();
    switch (cmp_.in) {
        case an::ChangeIn::Percent:
            return fmt::pct(v, 1);
        case an::ChangeIn::Points:
            return fmt::pp(v, std::max(1, decimals_));
        case an::ChangeIn::BasisPoints:
            return fmt::bp(v, 0);
        case an::ChangeIn::OwnUnit:
            break;
    }
    return (v > 0 ? QStringLiteral("+") : QString()) + value_text(v);
}

QString PeerComparisonPanel::width_text(double v) const {
    if (!std::isfinite(v))
        return fmt::placeholder();
    if (cmp_.by_ratio)
        return tr("%1×").arg(fmt::number(v, v >= 100 ? 0 : 1));
    if (list_.kind == an::SeriesKind::Percent)
        return fmt::pp(v, 1, false);
    return value_text(v);
}

QString PeerComparisonPanel::period_text(double x) const {
    const QDate d = an::series_date(x);
    switch (cmp_.pace) {
        case an::SeriesPace::Daily:
        case an::SeriesPace::Weekly:
        case an::SeriesPace::Monthly:
            return fmt::axis_label_daily(static_cast<qint64>(std::floor(x / 1000)), 2LL * 365 * 86400);
        case an::SeriesPace::Quarterly:
            return tr("Q%1 %2").arg((d.month() + 2) / 3).arg(d.year());
        case an::SeriesPace::HalfYearly:
            return tr("H%1 %2").arg(d.month() <= 6 ? 1 : 2).arg(d.year());
        case an::SeriesPace::Yearly:
        case an::SeriesPace::Unknown:
            break;
    }
    return QString::number(d.year());
}

QString PeerComparisonPanel::name(int series, int most) const {
    const QString n = series >= 0 && series < list_.series.size() ? list_.series.at(series).name : QString();
    return n.size() <= most ? n : n.left(most - 1).trimmed() + QStringLiteral("…");
}

QString PeerComparisonPanel::names(const QVector<int>& series, int most) const {
    QStringList out;
    for (const int s : series.mid(0, most))
        out.append(name(s, 28));
    return out.join(QStringLiteral(", ")) + (series.size() > most ? QStringLiteral(", …") : QString());
}

// ── Drawing ──────────────────────────────────────────────────────────────────

void PeerComparisonPanel::render() {
    {
        const QSignalBlocker quiet(picker_);
        picker_->setCurrentIndex(picker_->findData(picked_));
    }
    render_tiles();
    render_rows();
    render_note();
    render_spread();
    render_scatter();
    render_readings();
}

void PeerComparisonPanel::render_tiles() {
    const auto set = [this](const char* key, const QString& value, const QString& sub) {
        ui::StatTile* t = tiles_->tile(QString::fromLatin1(key));
        t->set_value(value);
        t->set_sub_label(sub);
    };
    const QString none = fmt::placeholder();
    if (!cmp_.usable()) {
        for (const char* key : {"high", "low", "middle", "own", "width"})
            set(key, none, QString());
        return;
    }
    const an::PeerRow& first = cmp_.rows.first();
    const an::PeerRow& last = cmp_.rows.last();
    set("high", value_text(first.value), name(first.series, 24));
    set("low", value_text(last.value), name(last.series, 24));
    set("middle", value_text(cmp_.middle), tr("half lie above"));
    const an::PeerRow* own = cmp_.row_of(picked_);
    if (own)
        set("own", value_text(own->value),
            own->rank > 0 ? tr("%1: rank %2 of %3").arg(name(picked_, 14)).arg(own->rank).arg(cmp_.rows.size())
                          : name(picked_, 24));
    else
        set("own", none, tr("click a row"));
    set("width", width_text(cmp_.width),
        std::isfinite(cmp_.width_then) ? tr("%1: %2").arg(period_text(cmp_.then), width_text(cmp_.width_then))
                                       : tr("history too short"));
}

const an::PeerRow* PeerComparisonPanel::world_row() const {
    for (const an::PeerRow& g : cmp_.groups) {
        if (name(g.series).compare(QLatin1String("World"), Qt::CaseInsensitive) == 0)
            return &g;
    }
    return nullptr;
}

void PeerComparisonPanel::render_rows() {
    QVector<ui::RangeRow> rows;
    const auto row_for = [this](const an::PeerRow& r) {
        ui::RangeRow row;
        row.id = QString::number(r.series);
        row.label = QStringLiteral("%1  %2").arg(r.rank).arg(name(r.series));
        row.low = scaled(r.low);
        row.high = scaled(r.high);
        row.mid = scaled(r.middle);
        row.current = scaled(r.value);
        row.tone = r.series == picked_ ? ui::RangeRow::Tone::Accent : ui::RangeRow::Tone::Neutral;
        row.value_text = value_text(r.value);
        row.note = change_text(r.change);
        if (r.rank_before > 0)
            row.details.append({tr("Rank in %1").arg(period_text(an::series_ms(an::series_date(cmp_.at).addYears(-5)))),
                                tr("%1, now %2").arg(r.rank_before).arg(r.rank_among)});
        if (std::isfinite(r.newest))
            row.details.append({tr("Newest: %1").arg(period_text(r.newest_x)), value_text(r.newest)});
        return row;
    };
    if (cmp_.usable()) {
        // In a long list the picked one stands on top as well: nobody has to look for it.
        const an::PeerRow* own = cmp_.row_of(picked_);
        if (own && own->rank > 0 && cmp_.rows.size() > 12)
            rows.append(row_for(*own));
        for (const an::PeerRow& r : std::as_const(cmp_.rows))
            rows.append(row_for(r));
    }
    rows_->set_value_formatter([this](double v) { return axis_text(v); });
    // Without a name on the line, which would lie on the first dots: the note says what it is.
    const an::PeerRow* world = world_row();
    rows_->set_reference(rows.isEmpty() ? an::kNoStat : scaled(world ? world->value : cmp_.middle));
    const double none = an::kNoStat;
    rows_->set_axis_range(hi_ > lo_ ? lo_ : none, hi_ > lo_ ? hi_ : none);
    rows_->set_headings(list_.countries ? tr("Country") : tr("Series"), tr("Own ten years"),
                        rows.isEmpty() ? QString() : period_text(cmp_.at), tr("On the year"));
    rows_->set_rows(rows);
    rows_->set_state(rows.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready,
                     tr("Needs three series with a figure for the same period."));
    QString badge;
    if (!rows.isEmpty()) {
        badge = (list_.countries ? tr("%1 · countries: %2") : tr("%1 · series: %2"))
                    .arg(period_text(cmp_.at))
                    .arg(cmp_.rows.size());
        if (list_.kind != an::SeriesKind::Percent && !list_.unit.isEmpty())
            badge = list_.unit + QStringLiteral(" · ") + badge;
    }
    rows_header_->set_badge(badge);
}

void PeerComparisonPanel::render_note() {
    QStringList lines;
    QStringList full;
    const auto say = [&](const QString& text, const QVector<int>& who) {
        if (who.isEmpty())
            return;
        lines.append(text.arg(names(who, 4)));
        full.append(text.arg(names(who, 1000)));
    };
    if (cmp_.usable()) {
        QVector<int> groups;
        for (const an::PeerRow& g : std::as_const(cmp_.groups))
            groups.append(g.series);
        say(list_.countries ? tr("Not ranked, groups of countries: %1") : tr("Not ranked, the whole: %1"), groups);
        say(tr("No figure for %1: %2").arg(period_text(cmp_.at), QStringLiteral("%1")), cmp_.missing);
        QStringList scale{world_row() ? tr("Dashed line: the world.") : tr("Dashed line: the middle one.")};
        if (hi_ > lo_)
            scale.append(tr("Dots at the edge lie beyond the scale."));
        if (std::isfinite(list_.projected_from))
            scale.append(tr("Projections do not count."));
        lines.append(scale.join(QLatin1Char(' ')));
    }
    note_->setText(lines.join(QLatin1Char('\n')));
    note_->setToolTip(full.join(QStringLiteral("\n\n")));
    note_->setVisible(!lines.isEmpty());
}

void PeerComparisonPanel::render_spread() {
    spread_->clear();
    if (!cmp_.usable() || cmp_.spread.size() < 3) {
        spread_->set_state(ui::PaintedChart::Empty, tr("Needs figures of the same series from five years before."));
        spread_header_->set_badge(QString());
        return;
    }
    QVector<double> x;
    ui::FanBand band;
    band.lower_pct = cmp_.full_range ? 0 : 25;
    band.upper_pct = cmp_.full_range ? 100 : 75;
    QVector<double> middle;
    for (const an::PeerSpread& s : std::as_const(cmp_.spread)) {
        x.append(pcp_year(s.x));
        band.lower.append(scaled(s.low));
        band.upper.append(scaled(s.high));
        middle.append(scaled(s.middle));
    }
    spread_->set_fan(x, {band}, middle);
    if (picked_ >= 0) {
        QHash<int, double> own; // by month: of days the last one of each
        an::ContextSeries s;
        s.points = list_.series.at(picked_).points;
        s.projected_from = list_.projected_from;
        const QVector<QPointF> points = an::reported_part(s, double(QDateTime::currentMSecsSinceEpoch()));
        const auto key = [](double ms) {
            const QDate d = an::series_date(ms);
            return d.year() * 12 + d.month();
        };
        for (const QPointF& p : points)
            own.insert(key(p.x()), p.y());
        QVector<double> line;
        for (const an::PeerSpread& at : std::as_const(cmp_.spread))
            line.append(scaled(own.value(key(at.x), an::kNoStat)));
        spread_->add_line(line, name(picked_, 24), ui::ChartColorRole::Accent);
    }
    spread_->set_state(ui::PaintedChart::Ready);
    spread_header_->set_badge(cmp_.full_range ? tr("lowest to highest, the same %1").arg(cmp_.spread_series)
                                              : tr("middle half of the same %1").arg(cmp_.spread_series));
}

void PeerComparisonPanel::render_scatter() {
    QVector<ui::ScatterPoint> points;
    int beyond = 0;
    const an::PeerRow* climb = nullptr;
    const an::PeerRow* drop = nullptr;
    for (const an::PeerRow& r : std::as_const(cmp_.rows)) {
        if (r.climbed() > (climb ? climb->climbed() : 0))
            climb = &r;
        if (r.climbed() < (drop ? drop->climbed() : 0))
            drop = &r;
    }
    for (const an::PeerRow& r : std::as_const(cmp_.rows)) {
        ui::ScatterPoint p;
        p.x = scaled(r.before);
        p.y = scaled(r.value);
        if (!std::isfinite(p.x) || !std::isfinite(p.y))
            continue;
        const bool own = r.series == picked_;
        const auto outside = [this](double v) { return v < lo_ || v > hi_; };
        if (!own && hi_ > lo_ && (outside(p.x) || outside(p.y))) {
            ++beyond;
            continue;
        }
        p.id = QString::number(r.series);
        p.label = name(r.series, 18);
        p.emphasis = own;
        // Of a crowd only the ones worth a look have a name; the others answer the mouse.
        p.muted = !own && &r != climb && &r != drop && cmp_.rows.size() > 12;
        points.append(p);
    }
    const bool some = points.size() >= 3;
    const QString then =
        std::isfinite(cmp_.at) ? period_text(an::series_ms(an::series_date(cmp_.at).addYears(-5))) : QString();
    scatter_->set_identity_line(true, tr("unchanged"));
    scatter_->set_axis_titles(then, std::isfinite(cmp_.at) ? period_text(cmp_.at) : QString());
    scatter_->set_points(some ? points : QVector<ui::ScatterPoint>());
    scatter_->set_state(some ? ui::PaintedChart::Ready : ui::PaintedChart::Empty,
                        tr("Needs three series with figures from five years before."));
    scatter_header_->set_badge(!some        ? QString()
                               : beyond > 0 ? tr("beyond the scale: %1").arg(beyond)
                                            : tr("above the line: risen"));
}

QString PeerComparisonPanel::sentence(const an::PeerFact& f, QString* basis) const {
    using Kind = an::PeerFact::Kind;
    const QString who = name(f.series);
    const QString then = std::isfinite(cmp_.then) ? period_text(cmp_.then) : QString();
    const QString five = period_text(an::series_ms(an::series_date(cmp_.at).addYears(-5)));
    const bool ratio = cmp_.by_ratio;
    switch (f.kind) {
        case Kind::Place:
            *basis = tr("The middle one: %1. Rank 1 is the highest, not the best.").arg(value_text(f.b));
            return tr("%1: rank %2 of %3, with %4.").arg(who).arg(f.n).arg(f.m).arg(value_text(f.a));
        case Kind::PlaceMoved:
            *basis = tr("Among the %1 with a figure for both years.").arg(f.m);
            return f.n == f.k ? tr("%1: rank %2, as in %3.").arg(who).arg(f.k).arg(five)
                              : tr("%1: from rank %2 in %3 to rank %4.").arg(who).arg(f.n).arg(five).arg(f.k);
        case Kind::Apart:
            *basis = tr("%1 of %2 lie further from the middle than then, more than chance explains.").arg(f.n).arg(f.m);
            return (ratio ? tr("Growing apart: the upper quarter starts at %1 the lower one's end, %3: %2.")
                          : tr("Growing apart: the middle half spans %1, %3: %2."))
                .arg(width_text(f.a), width_text(f.b), then);
        case Kind::Closer:
            *basis = tr("%1 of %2 lie closer to the middle than then, more than chance explains.").arg(f.n).arg(f.m);
            return (ratio ? tr("Coming closer: the upper quarter starts at %1 the lower one's end, %3: %2.")
                          : tr("Coming closer: the middle half spans %1, %3: %2."))
                .arg(width_text(f.a), width_text(f.b), then);
        case Kind::SameWidth:
            *basis = tr("Further from the middle than then: %1 of %2, within chance.").arg(f.n).arg(f.m);
            return tr("No clear trend apart or together: %1 now, %3: %2.").arg(width_text(f.a), width_text(f.b), then);
        case Kind::Width:
            *basis = cmp_.full_range ? tr("Too few for a verdict on growing apart.")
                                     : tr("Amounts spread as everything grows: no verdict on growing apart.");
            return (cmp_.full_range ? tr("From lowest to highest: %1, %3: %2.")
                                    : tr("The middle half spans %1, %3: %2."))
                .arg(width_text(f.a), width_text(f.b), then);
        case Kind::Climb:
            *basis = tr("Among the %1 with a figure for both years.").arg(f.m); // once: see render_readings()
            return tr("Largest climb: %1, from rank %2 in %3 to rank %4.").arg(who).arg(f.n).arg(five).arg(f.k);
        case Kind::Drop:
            *basis = QString();
            return tr("Largest drop: %1, from rank %2 in %3 to rank %4.").arg(who).arg(f.n).arg(five).arg(f.k);
        case Kind::Rise:
            *basis = tr("Now at %1.").arg(value_text(f.b));
            return tr("Largest rise on the year: %1, %2.").arg(who, change_text(f.a));
        case Kind::Fall:
            *basis = tr("Now at %1.").arg(value_text(f.b));
            return tr("Largest fall on the year: %1, %2.").arg(who, change_text(f.a));
    }
    return {};
}

void PeerComparisonPanel::render_readings() {
    QVector<ui::Insight> out;
    const QVector<an::PeerFact> facts = an::peer_facts(cmp_, picked_);
    for (const an::PeerFact& f : facts) {
        ui::Insight i;
        i.weight = f.weight;
        i.headline = sentence(f, &i.detail);
        if (std::any_of(out.cbegin(), out.cend(), [&i](const ui::Insight& o) { return o.detail == i.detail; }))
            i.detail.clear(); // said already
        out.append(i);
    }
    readings_->set_max_items(8);
    readings_->set_insights(out);
    readings_->set_empty_text(tr("The readings follow with three series for the same period."));
}

// ── Events ───────────────────────────────────────────────────────────────────

void PeerComparisonPanel::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    if (stale_)
        compute();
}

void PeerComparisonPanel::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(e);
}

void PeerComparisonPanel::retranslate() {
    const auto tile = [this](const char* key, const QString& label, const QString& tip) {
        ui::StatTile* t = tiles_->tile(QString::fromLatin1(key));
        t->set_label(label);
        t->set_tooltip_text(tip);
    };
    tile("high", tr("HIGHEST"), tr("The highest figure of the common period, groups left out."));
    tile("low", tr("LOWEST"), tr("The lowest figure of the common period, groups left out."));
    tile("middle", tr("MIDDLE"), tr("The median: half of the series lie above it."));
    tile("own", tr("PICKED"), tr("The series picked in the list. Rank 1 is the highest, not the best."));
    tile("width", tr("SPREAD"),
         tr("Width of the middle half of the series; with fewer than eight, from lowest to highest. For amounts: "
            "how many times the upper end is the lower one."));
    rows_header_->set_title(tr("From high to low"));
    readings_header_->set_title(tr("What stands out"));
    spread_header_->set_title(tr("Growing apart?"));
    scatter_header_->set_title(tr("Who moved?"));
    rows_->set_range_names(tr("Own ten years"), QString());
    rows_->setAccessibleName(tr("All series from the highest to the lowest"));
    picker_->setAccessibleName(tr("Pick a series"));
    readings_->setAccessibleName(tr("What stands out"));
    spread_->setAccessibleName(tr("Spread of the series through time"));
    scatter_->setAccessibleName(tr("Figures now against five years before"));
    render();
}

} // namespace fincept::screens
