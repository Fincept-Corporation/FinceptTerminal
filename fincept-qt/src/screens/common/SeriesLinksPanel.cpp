#include "screens/common/SeriesLinksPanel.h"

#include "ui/charts/MatrixHeatmap.h"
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
#include <QFrame>
#include <QHBoxLayout>
#include <QResizeEvent>
#include <QScrollArea>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::screens {

namespace fmt = fincept::ui::formatting;
namespace an = fincept::services::analytics;

namespace {

QString slp_sheet() {
    return QStringLiteral("#slpRoot{background:%1;}#slpCard{background:%2;border:1px solid %3;}"
                          "QScrollArea#slpScroll{background:transparent;border:none;}"
                          "QWidget#slpScrollBody{background:transparent;}")
        .arg(ui::colors::BG_BASE(), ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM());
}

QString slp_corr(double r) {
    return fmt::signed_number(r, 2);
}

QString slp_short(const QString& name, int most) {
    return name.size() <= most ? name : name.left(most - 1).trimmed() + QStringLiteral("…");
}

/// Decimals that show a value of this size with two significant digits.
int slp_decimals(double size) {
    return size > 0 && std::isfinite(size) ? std::clamp(1 - static_cast<int>(std::floor(std::log10(size))), 0, 6) : 2;
}

/// 0.0237 → 0.02: a round amount of the usual size.
double slp_round_amount(double size) {
    if (!(size > 0) || !std::isfinite(size))
        return 1;
    const double unit = std::pow(10.0, std::floor(std::log10(size)));
    return std::max(1.0, std::round(size / unit)) * unit;
}

} // namespace

SeriesLinksPanel::SeriesLinksPanel(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("slpRoot"));
    setAttribute(Qt::WA_StyledBackground, true);
    setStyleSheet(slp_sheet()); // the only sheet, before any child exists

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(4, 4, 4, 4);
    root->setSpacing(4);
    tiles_ = new ui::KpiStrip(this);
    for (const char* key : {"same", "shift", "lately", "rests", "independent"})
        tiles_->add_tile(QString::fromLatin1(key), QString());
    root->addWidget(tiles_);

    columns_ = new QHBoxLayout;
    columns_->setSpacing(4);
    root->addLayout(columns_, 1);
    const auto card = [this](ui::PanelHeader** header, QVBoxLayout** inner) {
        auto* frame = new QFrame(this);
        frame->setObjectName(QStringLiteral("slpCard"));
        auto* v = new QVBoxLayout(frame);
        v->setContentsMargins(1, 1, 1, 1);
        v->setSpacing(0);
        *header = new ui::PanelHeader(QString(), frame);
        (*header)->badge_label()->setMinimumWidth(1); // long names are cut, they must not widen the screen
        v->addWidget(*header);
        *inner = v;
        return frame;
    };

    QVBoxLayout* inner = nullptr;
    auto* left = new QVBoxLayout;
    left->setSpacing(4);
    columns_->addLayout(left, 2);
    matrix_card_ = card(&matrix_header_, &inner);
    left->addWidget(matrix_card_, 3);
    matrix_ = new ui::MatrixHeatmap(this);
    matrix_->set_diverging_scale(-1, 1);
    matrix_->set_value_formatter(slp_corr);
    inner->addWidget(matrix_, 1);
    connect(matrix_, &ui::MatrixHeatmap::cell_clicked, this, [this](int r, int c) {
        if (r != c)
            show_pair(r, c);
    });
    readings_card_ = card(&readings_header_, &inner);
    left->addWidget(readings_card_, 3);
    auto* scroll = new QScrollArea(this);
    scroll->setObjectName(QStringLiteral("slpScroll"));
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* body = new QWidget;
    body->setObjectName(QStringLiteral("slpScrollBody"));
    auto* bl = new QVBoxLayout(body);
    bl->setContentsMargins(0, 2, 0, 2);
    readings_ = new ui::InsightList(body);
    bl->addWidget(readings_);
    bl->addStretch(1);
    scroll->setWidget(body);
    inner->addWidget(scroll, 1);

    auto* right = new QVBoxLayout;
    right->setSpacing(4);
    columns_->addLayout(right, 3);
    auto* upper = new QHBoxLayout;
    upper->setSpacing(4);
    right->addLayout(upper, 3);
    upper->addWidget(card(&scatter_header_, &inner), 4);
    scatter_ = new ui::ScatterChart(this);
    scatter_->set_center(0, 0);
    inner->addWidget(scatter_, 1);
    upper->addWidget(card(&shifts_header_, &inner), 3);
    shifts_ = new ui::TimeSeriesChart(this);
    shifts_->set_x_is_time(false);
    shifts_->set_show_mode_buttons(false);
    shifts_->set_zoom_enabled(false);
    shifts_->set_show_legend(false);
    shifts_->set_value_formatter(ui::TimeSeriesChart::Axis::Left, slp_corr);
    inner->addWidget(shifts_, 1);

    right->addWidget(card(&lately_header_, &inner), 2);
    lately_ = new ui::TimeSeriesChart(this);
    lately_->set_utc(true);
    lately_->set_show_mode_buttons(false);
    lately_->set_show_legend(false);
    lately_->set_value_formatter(ui::TimeSeriesChart::Axis::Left, slp_corr);
    lately_->set_time_formatter([this](double x) { return period_text(x); });
    inner->addWidget(lately_, 1);

    fmt::on_format_changed(this, [this]() { render(); });
    retranslate();
}

// ── Input ────────────────────────────────────────────────────────────────────

void SeriesLinksPanel::set_series(const QVector<an::ContextSeries>& series) {
    series_ = series.mid(0, kMostSeries);
    left_out_ = static_cast<int>(series.size() - series_.size());
    QStringList names;
    for (const an::ContextSeries& s : std::as_const(series_))
        names.append(s.name.isEmpty() ? s.id : s.name);
    names_ = an::distinct_names(names);
    links_ = an::series_links(series_, double(QDateTime::currentMSecsSinceEpoch()));
    const auto clearest = std::max_element(
        links_.links.cbegin(), links_.links.cend(),
        [](const an::SeriesLink& x, const an::SeriesLink& y) { return x.clearness() < y.clearness(); });
    show_pair(clearest == links_.links.cend() ? 0 : clearest->a, clearest == links_.links.cend() ? 1 : clearest->b);
}

void SeriesLinksPanel::show_pair(int a, int b) {
    pair_ = an::series_link_detail(series_, a, b, double(QDateTime::currentMSecsSinceEpoch()));
    render();
}

// ── Text ─────────────────────────────────────────────────────────────────────

QString SeriesLinksPanel::name(int series) const {
    return slp_short(names_.value(series), 40);
}

QString SeriesLinksPanel::steps_text(int n) const {
    // The codes of the chart presets: no word that would need a plural.
    static constexpr char kCode[] = {'D', 'W', 'M', 'Q', 'H', 'Y'};
    return QString::number(n) + QLatin1Char(kCode[static_cast<int>(pair_.link.step)]);
}

QString SeriesLinksPanel::period_text(double x) const {
    const QDate d = an::series_date(x);
    switch (pair_.link.step) {
        case an::LinkStep::Day:
        case an::LinkStep::Week:
            return fmt::calendar_date(d);
        case an::LinkStep::Month:
            return fmt::axis_label_daily(static_cast<qint64>(std::floor(x / 1000)), 2LL * 365 * 86400);
        case an::LinkStep::Quarter:
            return tr("Q%1 %2").arg((d.month() + 2) / 3).arg(d.year());
        case an::LinkStep::HalfYear:
            return tr("H%1 %2").arg(d.month() <= 6 ? 1 : 2).arg(d.year());
        case an::LinkStep::Year:
            break;
    }
    return QString::number(d.year());
}

QString SeriesLinksPanel::change_text(double v, an::ChangeIn in, int decimals) const {
    if (!std::isfinite(v))
        return fmt::placeholder();
    switch (in) {
        case an::ChangeIn::Percent:
            return fmt::pct(v, decimals);
        case an::ChangeIn::Points:
            return fmt::pp(v, decimals);
        case an::ChangeIn::BasisPoints:
            return fmt::bp(v, decimals);
        case an::ChangeIn::OwnUnit:
            break;
    }
    if (std::abs(v) >= 1e5)
        return (v > 0 ? QStringLiteral("+") : QString()) + fmt::compact(v);
    return fmt::signed_number(v, decimals);
}

QString SeriesLinksPanel::changes_word() const {
    switch (pair_.link.step) {
        case an::LinkStep::Day:
            return tr("daily changes");
        case an::LinkStep::Week:
            return tr("weekly changes");
        case an::LinkStep::Month:
            return tr("monthly changes");
        case an::LinkStep::Quarter:
            return tr("quarterly changes");
        case an::LinkStep::HalfYear:
            return tr("half-yearly changes");
        case an::LinkStep::Year:
            break;
    }
    return tr("yearly changes");
}

// ── Drawing ──────────────────────────────────────────────────────────────────

void SeriesLinksPanel::render() {
    render_matrix();
    render_tiles();
    render_scatter();
    render_shifts();
    render_lately();
    render_readings();
}

void SeriesLinksPanel::render_matrix() {
    const bool list = series_.size() >= 3;
    matrix_card_->setVisible(list);
    columns_->setStretch(0, list ? 2 : 1); // without a matrix the readings alone need less width
    // The columns bear the numbers of the rows: names on end would take the height that the cells need.
    matrix_->set_cluster(series_.size() >= 5 && std::isfinite(links_.independent));
    matrix_->set_matrix(names_, names_, links_.matrix);
    const QVector<int> order = matrix_->row_order();
    QStringList rows = names_;
    QStringList columns = names_;
    for (int i = 0; i < order.size(); ++i) {
        const int series = order.at(i);
        rows[series] = QStringLiteral("%1 %2").arg(i + 1).arg(slp_short(names_.at(series), 18));
        columns[series] = QString::number(i + 1);
    }
    matrix_->set_matrix(rows, columns, links_.matrix);
    matrix_header_->set_badge(
        left_out_ > 0 ? tr("the first %1 of %2; click a pair").arg(series_.size()).arg(series_.size() + left_out_)
                      : tr("click a pair"));
    matrix_->set_state(series_.size() >= 3 ? ui::PaintedChart::Ready : ui::PaintedChart::Empty,
                       tr("Needs three series."));
}

void SeriesLinksPanel::render_tiles() {
    using Tone = ui::StatTile::Tone;
    for (int i = 0; i < tiles_->count(); ++i) {
        tiles_->tile(i)->set_value(fmt::placeholder());
        tiles_->tile(i)->set_sub_label(QString());
        tiles_->tile(i)->set_tone(Tone::Neutral);
    }
    const auto tile = [this](const char* key) { return tiles_->tile(QString::fromLatin1(key)); };
    tile("independent")->setVisible(series_.size() >= 3);
    if (std::isfinite(links_.independent) && series_.size() >= 3) {
        tile("independent")->set_value(fmt::number(links_.independent, 1));
        tile("independent")->set_sub_label(tr("of %1 series").arg(series_.size()));
    }
    const an::SeriesLink& l = pair_.link;
    if (l.a < 0)
        return;
    tile("rests")->set_value(fmt::number(l.pairs, 0));
    tile("rests")->set_sub_label(changes_word());
    if (!l.usable()) {
        tile("same")->set_sub_label(tr("needs 24 changes"));
        return;
    }
    tile("same")->set_value(slp_corr(l.corr));
    tile("same")->set_sub_label(tr("chance reaches %1").arg(fmt::number(l.noise, 2)));
    tile("shift")->set_value(pair_.link.lead == 0 ? tr("None") : steps_text(std::abs(pair_.link.lead)));
    tile("shift")->set_sub_label(
        pair_.link.lead == 0
            ? tr("of %1 shifts tried").arg(pair_.lags.lag.size())
            : tr("%1, first: %2").arg(slp_corr(l.lead_corr), slp_short(names_.value(pair_.leader), 14)));
    if (!pair_.rolling.isEmpty()) {
        tile("lately")->set_value(slp_corr(pair_.rolling.last().y()));
        tile("lately")->set_sub_label(tr("last %1").arg(steps_text(pair_.window)));
    } else {
        tile("lately")->set_sub_label(tr("history too short"));
    }
}

void SeriesLinksPanel::render_scatter() {
    const an::SeriesLinkDetail& d = pair_;
    QVector<ui::ScatterPoint> points;
    const qsizetype n = d.x.size();
    // Decimals that tell one grid line from the next: an extreme change widens the axis.
    const auto decimals = [](const QVector<double>& v) {
        const auto [lo, hi] = std::minmax_element(v.cbegin(), v.cend());
        return v.isEmpty() ? 2 : slp_decimals((*hi - *lo) / 8);
    };
    const int dx = decimals(d.leader_change);
    const int dy = decimals(d.follower_change);
    points.reserve(n);
    for (qsizetype i = 0; i < n; ++i) {
        ui::ScatterPoint p;
        p.id = QString::number(i);
        p.label = period_text(d.x.at(i));
        p.x = d.leader_change.at(i);
        p.y = d.follower_change.at(i);
        // Is the present like the past? The latest stretch in colour over everything before it. Named are
        // the last change and the one that drives size and rank apart.
        const bool extreme = d.link.swayed && i == d.largest;
        p.muted = d.window > 0 && i < n - d.window && !extreme;
        p.emphasis = extreme || i == n - 1;
        points.append(p);
    }
    scatter_->set_max_labels(d.link.swayed ? 2 : 1);
    scatter_->set_fit_line(d.link.related() && !d.link.swayed); // one extreme change would tilt it
    scatter_->set_axis_formatters([this, in = d.leader_in, dx](double v) { return change_text(v, in, dx); },
                                  [this, in = d.follower_in, dy](double v) { return change_text(v, in, dy); });
    const QString later = d.link.lead == 0 ? QString() : tr(", %1 later").arg(steps_text(std::abs(d.link.lead)));
    scatter_->set_axis_titles(slp_short(names_.value(d.leader), 34), slp_short(names_.value(d.follower), 34) + later);
    scatter_->set_points(points);
    scatter_->set_state(points.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready,
                        series_.size() < 2
                            ? tr("Two series are needed.")
                            : tr("Needs 24 changes that both series have at the same time; levels are not compared."));
    scatter_header_->set_badge(d.window > 0 && n > d.window ? tr("colour: last %1").arg(steps_text(d.window))
                                                            : QString());
}

void SeriesLinksPanel::render_shifts() {
    using Chart = ui::TimeSeriesChart;
    const an::SeriesLinkDetail& d = pair_;
    shifts_->clear();
    shifts_->clear_annotations();
    const auto n = d.lags.lag.size();
    if (n < 3) {
        shifts_header_->set_badge(QString());
        shifts_->set_state(Chart::State::Empty, tr("Follows with 24 common changes."));
        return;
    }
    Chart::SeriesSpec bars;
    bars.name = tr("Correlation");
    bars.style = Chart::Style::Bars;
    bars.baseline = 0;
    bars.color = Chart::ColorRole::Info;
    Chart::SeriesSpec best = bars;
    best.name = tr("At the shift used");
    best.color = Chart::ColorRole::Accent;
    double widest = d.link.best_noise;
    // An empty step at either end, or the outer bars would be cut in half.
    const double first = d.lags.lag.first() - 1;
    const double last = d.lags.lag.last() + 1;
    bars.points.append({first, an::kNoStat});
    best.points.append({first, an::kNoStat});
    for (qsizetype i = 0; i < n; ++i) {
        const double r = d.lags.corr.at(i);
        const bool used = d.lags.lag.at(i) == d.link.lead;
        bars.points.append({double(d.lags.lag.at(i)), used ? an::kNoStat : r});
        best.points.append({double(d.lags.lag.at(i)), used ? r : an::kNoStat});
        if (std::isfinite(r))
            widest = std::max(widest, std::abs(r));
    }
    bars.points.append({last, an::kNoStat});
    best.points.append({last, an::kNoStat});
    shifts_->add_series(bars);
    shifts_->add_series(best);
    shifts_->add_hline(d.link.best_noise, tr("chance"), Chart::ColorRole::Muted);
    shifts_->add_hline(-d.link.best_noise, QString(), Chart::ColorRole::Muted);
    const double edge = std::min(1.05, 1.15 * widest);
    shifts_->set_y_range(0, Chart::Axis::Left, -edge, edge);
    const QString a = slp_short(names_.value(d.link.a), 16);
    const QString b = slp_short(names_.value(d.link.b), 16);
    shifts_->set_tick_time_formatter(
        [this](double x) { return x == 0 ? QStringLiteral("0") : steps_text(static_cast<int>(std::abs(x))); });
    shifts_->set_time_formatter([this, a, b](double x) {
        const int k = static_cast<int>(std::lround(x));
        return k == 0 ? tr("At the same time") : tr("%1 first, by %2").arg(k > 0 ? b : a, steps_text(std::abs(k)));
    });
    shifts_->set_title(QStringLiteral("◂ %1   |   %2 ▸").arg(a, b));
    shifts_->set_state(Chart::State::Ready);
    shifts_header_->set_badge(QString());
}

void SeriesLinksPanel::render_lately() {
    using Chart = ui::TimeSeriesChart;
    const an::SeriesLinkDetail& d = pair_;
    lately_->clear();
    lately_->clear_annotations();
    if (d.rolling.isEmpty()) {
        lately_header_->set_badge(QString());
        lately_->set_state(Chart::State::Empty, tr("Too short a history to say whether the link lasts."));
        return;
    }
    Chart::SeriesSpec line;
    line.name = tr("Correlation, %1 at a time").arg(steps_text(d.window));
    line.points = d.rolling;
    line.color = Chart::ColorRole::Accent;
    lately_->add_series(line);
    // What chance alone reaches in one window, both ways: a shaded floor and ceiling around zero.
    Chart::SeriesSpec chance;
    chance.name = tr("Chance");
    chance.style = Chart::Style::Area;
    chance.color = Chart::ColorRole::Muted;
    chance.line_width = 1;
    chance.points = {{d.rolling.first().x(), d.rolling_noise}, {d.rolling.last().x(), d.rolling_noise}};
    chance.baseline = -d.rolling_noise;
    chance.show_in_tooltip = false;
    lately_->add_series(chance);
    lately_->add_hline(0, QString(), Chart::ColorRole::Muted);
    lately_->set_y_range(0, Chart::Axis::Left, -1.05, 1.05);
    lately_->set_state(Chart::State::Ready);
    lately_header_->set_badge(tr("%1 at a time, shaded: within chance").arg(steps_text(d.window)));
}

QString SeriesLinksPanel::sentence(const an::LinkFact& f, QString* basis) const {
    using Kind = an::LinkFact::Kind;
    const an::SeriesLinkDetail& d = pair_;
    const QString a = name(d.link.a);
    const QString b = name(d.link.b);
    const auto rests = [&]() {
        QString s = tr("%1 %2; chance alone reaches %3.")
                        .arg(fmt::number(d.link.pairs, 0), changes_word(), fmt::number(d.link.noise, 2));
        if (d.link.a_deseasoned || d.link.b_deseasoned)
            s += QLatin1Char(' ') + tr("The usual season is taken out.");
        return s;
    };
    switch (f.kind) {
        case Kind::TooFew:
            *basis = tr("A correlation needs 24 changes in common. Levels are not compared: any two series that grow "
                        "look related.");
            return tr("Too few changes in common: %1.").arg(f.n);
        case Kind::Together:
            *basis = rests() + QLatin1Char(' ') + tr("Moving together is no proof that one causes the other.");
            return tr("Same direction: %1 and %2, %3.").arg(a, b, slp_corr(f.a));
        case Kind::Against:
            *basis =
                rests() + QLatin1Char(' ') + tr("Moving against each other is no proof that one causes the other.");
            return tr("Opposite directions: %1 and %2, %3.").arg(a, b, slp_corr(f.a));
        case Kind::Unrelated:
            *basis = rests();
            return tr("No link beyond chance: %1 and %2, %3.").arg(a, b, slp_corr(f.a));
        case Kind::Leads:
            *basis = rests() + QLatin1Char(' ') +
                     tr("With %1 shifts to choose from, one of a hundred unrelated pairs reaches %2.")
                         .arg(d.lags.lag.size())
                         .arg(fmt::number(d.link.best_noise, 2));
            return tr("First to move: %1, %2 before %3 (%4; at the same time %5).")
                .arg(name(d.leader), steps_text(f.n), name(d.follower), slp_corr(f.a), slp_corr(f.b));
        case Kind::Extremes:
            *basis =
                tr("The largest: %1. The figures here go by rank, where no single change counts for more than another.")
                    .arg(period_text(d.x.value(f.n)));
            return (std::abs(f.a) > std::abs(f.b) ? tr("A few extreme changes look like a closer link: %1 by size.")
                                                  : tr("A few extreme changes blur the link: %1 by size."))
                .arg(slp_corr(f.a));
        case Kind::Elsewhere:
            *basis = tr("At the same time %1. Click the pair for the details.").arg(slp_corr(f.b));
            return tr("Another lead: %1 first, %2 before %3 (%4).")
                .arg(name(f.first), steps_text(f.n), name(f.then), slp_corr(f.a));
        case Kind::Response: {
            const double amount = slp_round_amount(an::stdev(d.leader_change));
            const double answer = f.a * amount;
            *basis = tr("Fitted line, R² %1: an average of the past, not a forecast.").arg(fmt::number(f.b, 2));
            return tr("Average response: %1 in %2 per %3 in %4.")
                .arg(change_text(answer, d.follower_in, slp_decimals(std::abs(answer))), name(d.follower),
                     change_text(amount, d.leader_in, slp_decimals(amount) > 0 ? slp_decimals(amount) - 1 : 0),
                     name(d.leader));
        }
        case Kind::Fading: {
            const bool turned = f.a * f.b < 0 && std::abs(f.a) >= d.rolling_noise;
            *basis = tr("In so short a stretch chance alone reaches %1.").arg(fmt::number(d.rolling_noise, 2));
            return (turned ? tr("The link has turned: %1 over the last %2, %3 over everything.")
                           : tr("The link has faded: %1 over the last %2, %3 over everything."))
                .arg(slp_corr(f.a), steps_text(f.n), slp_corr(f.b));
        }
        case Kind::Lasting:
            *basis = tr("The latest stretch: %1.").arg(slp_corr(f.b));
            return tr("A lasting link: the same sign in %1 of all stretches of %2.")
                .arg(fmt::pct(std::floor(100 * f.a), 0, false), steps_text(f.n));
        case Kind::OneTheme:
            *basis = tr("Counted from the whole matrix: the more alike the changes, the fewer.");
            return tr("Worth about %1 independent series, out of %2.").arg(fmt::number(f.a, 1)).arg(f.n);
    }
    return {};
}

void SeriesLinksPanel::render_readings() {
    using Kind = an::LinkFact::Kind;
    using Tone = ui::Insight::Tone;
    QVector<ui::Insight> out;
    const QVector<an::LinkFact> facts = an::link_facts(pair_, links_);
    for (const an::LinkFact& f : facts) {
        ui::Insight i;
        i.weight = f.weight;
        i.headline = sentence(f, &i.detail);
        const bool caution = f.kind == Kind::Fading || f.kind == Kind::TooFew || f.kind == Kind::Extremes;
        i.tone = caution ? Tone::Caution : Tone::Neutral;
        out.append(i);
    }
    readings_->set_insights(out);
    readings_->set_empty_text(tr("The readings follow with two dated series."));
    fit_readings();
}

/// The readings take the height they need, the matrix the rest.
void SeriesLinksPanel::fit_readings() {
    if (matrix_card_->isHidden()) {
        readings_card_->setMaximumHeight(QWIDGETSIZE_MAX);
        return;
    }
    const int needed =
        readings_->heightForWidth(std::max(120, readings_card_->width() - 12)) + readings_header_->minimumHeight() + 12;
    readings_card_->setMaximumHeight(std::max(needed, 90));
}

void SeriesLinksPanel::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    fit_readings();
}

// ── Language ─────────────────────────────────────────────────────────────────

void SeriesLinksPanel::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(e);
}

void SeriesLinksPanel::retranslate() {
    const auto tile = [this](const char* key, const QString& label, const QString& tip) {
        ui::StatTile* t = tiles_->tile(QString::fromLatin1(key));
        t->set_label(label);
        t->set_tooltip_text(tip);
    };
    tile("same", tr("AT THE SAME TIME"),
         tr("Correlation of the changes by rank: +1 always together, 0 unrelated, −1 always opposite. Changes, not "
            "levels; by rank, so that no single month decides."));
    tile("shift", tr("LEAD"),
         tr("How long one of the two moves before the other, where that is clearer than chance allows."));
    tile("lately", tr("LATELY"), tr("The same correlation over the latest stretch only."));
    tile("rests", tr("RESTS ON"), tr("Changes that both series have, at the spacing of the coarser one."));
    tile("independent", tr("INDEPENDENT"),
         tr("How many series without a common theme would be worth as much as these."));
    matrix_header_->set_title(tr("Every pair"));
    readings_header_->set_title(tr("What stands out"));
    scatter_header_->set_title(tr("Change against change"));
    shifts_header_->set_title(tr("Which moves first?"));
    lately_header_->set_title(tr("Does the link last?"));
    matrix_->setAccessibleName(tr("Correlation of every pair"));
    readings_->setAccessibleName(tr("What stands out"));
    scatter_->setAccessibleName(tr("Changes of the two series against each other"));
    shifts_->setAccessibleName(tr("Correlation at every shift"));
    lately_->setAccessibleName(tr("Correlation through time"));
    render();
}

} // namespace fincept::screens
