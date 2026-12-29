// src/screens/equity_research/EquityPriceBehaviourPanel.cpp
#include "screens/equity_research/EquityPriceBehaviourPanel.h"

#include "ui/charts/DistributionChart.h"
#include "ui/charts/PriceProfileChart.h"
#include "ui/charts/RangeRows.h"
#include "ui/charts/TimeSeriesChart.h"
#include "ui/formatting/DateFormat.h"
#include "ui/formatting/FormatWidgets.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"
#include "ui/theme/ThemeManager.h"
#include "ui/widgets/InsightList.h"
#include "ui/widgets/PanelHeader.h"
#include "ui/widgets/ThemeHelpers.h"

#include <QEvent>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

#include <cmath>
#include <utility>

namespace fincept::screens {

namespace fmt = fincept::ui::formatting;
namespace eq = fincept::services::equity;

namespace {

constexpr int kEpbGap = 6; ///< as between the other panels of the tab
constexpr int kEpbRowPx = 22;

QString epb_sheet() {
    using namespace fincept::ui;
    return QStringLiteral("#epbRoot{background:%1;}"
                          "QFrame#epbCard{background:%2;border:1px solid %3;}"
                          "QLabel{background:transparent;}"
                          "QLabel#epbNote{color:%4;font-size:%5px;}")
               .arg(colors::BG_BASE(), colors::BG_SURFACE(), colors::BORDER_DIM(), colors::TEXT_TERTIARY(),
                    fonts::px(-3)) +
           QStringLiteral("QPushButton#epbYears{background:transparent;color:%1;border:1px solid transparent;"
                          "padding:3px 9px;font-size:%2px;font-weight:600;}"
                          "QPushButton#epbYears:hover{color:%3;background:%4;}"
                          "QPushButton#epbYears:checked{color:%5;border:1px solid %5;}")
               .arg(colors::TEXT_SECONDARY(), fonts::px(-3), colors::TEXT_PRIMARY(), colors::BG_HOVER(),
                    colors::AMBER()) +
           QStringLiteral("QTableWidget#epbTable{background:%1;color:%2;border:none;font-size:%3px;gridline-color:%4;}"
                          "QTableWidget#epbTable::item{border-bottom:1px solid %4;padding:0 6px;}"
                          "QTableWidget#epbTable QHeaderView::section{background:%1;color:%5;border:none;"
                          "border-bottom:1px solid %4;padding:2px 6px;font-size:%6px;font-weight:700;}")
               .arg(colors::BG_SURFACE(), colors::TEXT_PRIMARY(), fonts::px(-3), colors::BORDER_DIM(),
                    colors::TEXT_TERTIARY(), fonts::px(-4));
}

QString epb_pct(double fraction, int decimals = 1) {
    return fmt::fraction_pct(fraction, decimals, false);
}
/// 0..100 without a sign.
QString epb_share(double percent) {
    return fmt::pct(percent, 0, false);
}
double epb_ms(qint64 secs) {
    return static_cast<double>(secs) * 1000.0;
}

} // namespace

EquityPriceBehaviourPanel::EquityPriceBehaviourPanel(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("epbRoot"));
    setAttribute(Qt::WA_StyledBackground, true);
    setStyleSheet(epb_sheet()); // the only sheet, before any child exists

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(kEpbGap);

    const auto card = [this](ui::PanelHeader** header, QVBoxLayout** inner) {
        auto* frame = new QFrame(this);
        frame->setObjectName(QStringLiteral("epbCard"));
        auto* v = new QVBoxLayout(frame);
        v->setContentsMargins(1, 1, 1, 1);
        v->setSpacing(0);
        *header = new ui::PanelHeader(QString(), frame);
        v->addWidget(*header);
        *inner = v;
        return frame;
    };
    const auto note = [this]() {
        auto* l = new QLabel(this);
        l->setObjectName(QStringLiteral("epbNote"));
        l->setWordWrap(true);
        l->setContentsMargins(12, 4, 12, 9);
        return l;
    };

    QVBoxLayout* inner = nullptr;
    root->addWidget(card(&title_, &inner));
    inner->setContentsMargins(1, 1, 1, 0); // the strip's own rule is the lower edge
    title_->controls_layout()->setSpacing(2);
    for (const int years : {3, 5, 10, 0}) {
        auto* b = new QPushButton(title_);
        b->setObjectName(QStringLiteral("epbYears"));
        b->setCheckable(true);
        b->setChecked(years == years_);
        b->setCursor(Qt::PointingHandCursor);
        b->setProperty("years", years);
        connect(b, &QPushButton::clicked, this, [this, years]() { set_years(years); });
        title_->add_control(b);
        buttons_.append(b);
    }

    top_ = new QBoxLayout(QBoxLayout::LeftToRight);
    top_->setSpacing(kEpbGap);
    root->addLayout(top_);
    top_->addWidget(card(&readings_header_, &inner), 2);
    readings_ = new ui::InsightList(this);
    inner->addWidget(readings_);
    inner->addStretch(1);

    top_->addWidget(card(&falls_header_, &inner), 3);
    falls_ = new ui::TimeSeriesChart(this);
    falls_->set_transparent_background(true);
    falls_->set_show_legend(false);
    falls_->set_utc(true);
    falls_->set_time_formatter([](double x) { return fmt::bar_date(static_cast<qint64>(x / 1000.0)); });
    falls_->set_value_formatter(ui::TimeSeriesChart::Axis::Left, [](double v) { return epb_pct(v, 0); });
    inner->addWidget(falls_);
    falls_table_ = new QTableWidget(0, 7, this);
    falls_table_->setObjectName(QStringLiteral("epbTable"));
    falls_table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    falls_table_->setSelectionMode(QAbstractItemView::NoSelection);
    falls_table_->setFocusPolicy(Qt::NoFocus);
    falls_table_->setShowGrid(false);
    falls_table_->setFrameShape(QFrame::NoFrame);
    falls_table_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    falls_table_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    falls_table_->verticalHeader()->hide();
    falls_table_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    falls_table_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    falls_table_->horizontalHeader()->setHighlightSections(false);
    ui::metrics::follow_row_height(falls_table_, kEpbRowPx);
    inner->addWidget(falls_table_);
    falls_note_ = note();
    inner->addWidget(falls_note_);
    inner->addStretch(1);

    bottom_ = new QGridLayout;
    bottom_->setSpacing(kEpbGap);
    root->addLayout(bottom_);
    cards_.append(card(&volatility_header_, &inner));
    volatility_ = new ui::RangeRows(this);
    volatility_->set_scale(ui::RangeRows::Scale::Shared);
    volatility_->set_value_formatter([](double v) { return epb_pct(v, 0); });
    volatility_->setContentsMargins(2, 2, 2, 2);
    inner->addWidget(volatility_);
    volatility_note_ = note();
    inner->addWidget(volatility_note_);
    inner->addStretch(1);

    cards_.append(card(&moves_header_, &inner));
    moves_ = new ui::DistributionChart(this);
    moves_->set_signed_colors(true);
    moves_->set_normal_overlay(true);
    moves_->set_value_formatter([](double v) { return epb_pct(v, 1); });
    moves_->setContentsMargins(8, 6, 8, 2);
    inner->addWidget(moves_);
    moves_note_ = note();
    inner->addWidget(moves_note_);
    inner->addStretch(1);

    cards_.append(card(&volume_header_, &inner));
    volume_ = new ui::PriceProfileChart(this);
    volume_->set_value_formatter([this](double v) { return price_text(v); });
    volume_->set_volume_formatter([](double v) { return fmt::volume(v); });
    volume_->setContentsMargins(8, 6, 8, 2);
    inner->addWidget(volume_);
    volume_note_ = note();
    inner->addWidget(volume_note_);
    inner->addStretch(1);

    fit();
    place_cards();
    connect(&ui::ThemeManager::instance(), &ui::ThemeManager::appearance_settled, this, [this]() {
        fit();
        render_falls(); // the table's colours are the theme's
    });
    fmt::on_format_changed(this, [this]() { render(); });
    retranslate();
}

/// Sizes that follow the font. Fixed ones: the panel stands in a page that scrolls, and a layout with
/// wrapped texts does not make a chart smaller than it asks to be.
void EquityPriceBehaviourPanel::fit() {
    falls_->setFixedHeight(ui::metrics::height(230));
    for (QWidget* w :
         {static_cast<QWidget*>(volatility_), static_cast<QWidget*>(moves_), static_cast<QWidget*>(volume_)})
        w->setFixedHeight(ui::metrics::height(216));
    falls_table_->horizontalHeader()->setFixedHeight(ui::metrics::height(24));
    falls_table_->setFixedHeight(ui::metrics::height(24) + falls_table_->rowCount() * ui::metrics::height(kEpbRowPx) +
                                 2);
}

void EquityPriceBehaviourPanel::place_cards() {
    const int w = width();
    // Beside each other only while the table of the falls has room for its dates.
    const auto way = w >= ui::metrics::width(980) ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom;
    if (top_->direction() != way)
        top_->setDirection(way);
    const int columns = w >= ui::metrics::width(1080) ? 3 : w >= ui::metrics::width(680) ? 2 : 1;
    if (columns == columns_)
        return;
    columns_ = columns;
    for (QWidget* c : std::as_const(cards_))
        bottom_->removeWidget(c);
    for (int i = 0; i < cards_.size(); ++i) {
        const bool alone = columns == 2 && i == cards_.size() - 1; // the volume takes the whole second row
        bottom_->addWidget(cards_.at(i), i / columns, i % columns, 1, alone ? 2 : 1);
    }
    for (int c = 0; c < 3; ++c)
        bottom_->setColumnStretch(c, c < columns ? 1 : 0);
}

void EquityPriceBehaviourPanel::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    place_cards();
}

void EquityPriceBehaviourPanel::set_prices(const QString& symbol, const Bars& daily, const QString& currency) {
    const auto same_days = [this, &daily]() {
        return daily.size() == bars_.size() &&
               (daily.size() == 0 ||
                (daily.time.first() == bars_.time.first() && daily.time.last() == bars_.time.last() &&
                 daily.close.last() == bars_.close.last() && daily.high.last() == bars_.high.last() &&
                 daily.low.last() == bars_.low.last() && daily.volume.last() == bars_.volume.last()));
    };
    if (symbol == symbol_ && currency == currency_ && same_days())
        return; // the tab renders again for reasons that do not concern the prices
    symbol_ = symbol;
    currency_ = currency;
    bars_ = daily;
    stale_ = true;
    refresh();
}

void EquityPriceBehaviourPanel::set_years(int years) {
    for (QPushButton* b : std::as_const(buttons_))
        b->setChecked(b->property("years").toInt() == years);
    if (years == years_)
        return;
    years_ = years;
    stale_ = true;
    refresh();
}

void EquityPriceBehaviourPanel::refresh() {
    if (!stale_ || !isVisible())
        return;
    stale_ = false;
    data_ = eq::price_behaviour(bars_, years_);
    render();
}

void EquityPriceBehaviourPanel::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    refresh();
}

QString EquityPriceBehaviourPanel::price_text(double v) const {
    return fmt::price_with_symbol(v, {currency_});
}

void EquityPriceBehaviourPanel::render() {
    title_->set_badge(data_.days > 0
                          ? tr("%1 days, %2 to %3")
                                .arg(fmt::number(data_.days, 0), fmt::bar_date(data_.from), fmt::bar_date(data_.to))
                          : QString());
    render_falls();
    render_volatility();
    render_moves();
    render_volume();
    render_readings();
}

void EquityPriceBehaviourPanel::render_falls() {
    falls_->clear();
    falls_->set_export_name(symbol_ + QStringLiteral("_falls"));
    falls_table_->setRowCount(0);
    falls_header_->set_badge(std::isfinite(data_.now_under) ? tr("now %1").arg(epb_pct(data_.now_under)) : QString());
    falls_note_->setVisible(data_.time.size() >= 2);
    falls_table_->setVisible(!data_.falls.isEmpty());
    if (data_.time.size() < 2) {
        falls_->set_state(ui::TimeSeriesChart::State::Empty, tr("Needs a price history."));
        return;
    }
    ui::TimeSeriesChart::SeriesSpec s;
    s.name = tr("Below the highest close");
    s.xs.reserve(data_.time.size());
    for (const qint64 t : std::as_const(data_.time))
        s.xs.append(epb_ms(t));
    s.ys = data_.under;
    s.style = ui::TimeSeriesChart::Style::Area;
    s.color = ui::ChartColorRole::Negative;
    s.baseline = 0.0;
    s.rebase = false;
    s.line_width = 1.2;
    s.formatter = [](double v) { return epb_pct(v); };
    const int id = falls_->add_series(s);
    double deepest = 0;
    for (const double u : std::as_const(data_.under))
        deepest = u < deepest ? u : deepest; // a gap is not deeper
    if (deepest < 0)
        falls_->set_y_range(0, ui::TimeSeriesChart::Axis::Left, deepest * 1.08, -deepest * 0.06); // room for "0%"

    falls_table_->setRowCount(static_cast<int>(data_.falls.size()));
    for (int i = 0; i < data_.falls.size(); ++i) {
        const eq::PriceFall& f = data_.falls.at(i);
        const QString number = QString::number(i + 1);
        if (f.low >= data_.from)
            falls_->add_marker(
                epb_ms(f.low), id, ui::ChartMarkerKind::Custom, number,
                tr("%1 from %2 to %3").arg(epb_pct(f.depth), fmt::bar_date(f.high), fmt::bar_date(f.low)));
        const QString cells[] = {number,
                                 fmt::bar_date(f.high),
                                 fmt::bar_date(f.low),
                                 epb_pct(f.depth),
                                 fmt::number(f.days_down, 0),
                                 f.open() ? tr("%1 so far").arg(fmt::number(f.days_back, 0))
                                          : fmt::number(f.days_back, 0),
                                 f.open() ? tr("not yet") : fmt::bar_date(f.regained)};
        for (int c = 0; c < 7; ++c) {
            auto* item = new QTableWidgetItem(cells[c]);
            item->setTextAlignment((c == 0 ? Qt::AlignLeft : Qt::AlignRight) | Qt::AlignVCenter);
            if (c == 3)
                item->setForeground(QColor(ui::colors::NEGATIVE()));
            else if (c == 0 || (f.open() && c >= 5))
                item->setForeground(QColor(ui::colors::TEXT_SECONDARY()));
            falls_table_->setItem(i, c, item);
        }
    }
    fit(); // the table is as high as its rows
    falls_->set_state(ui::TimeSeriesChart::State::Ready);
}

void EquityPriceBehaviourPanel::render_volatility() {
    QVector<ui::RangeRow> rows;
    for (const auto& c : std::as_const(data_.cone)) {
        ui::RangeRow r;
        r.label = tr("%1 days").arg(c.horizon);
        r.low = c.p05;
        r.high = c.p95;
        r.box_low = c.p25;
        r.box_high = c.p75;
        r.mid = c.p50;
        r.current = c.current;
        r.tone = c.rank >= 80 ? ui::RangeRow::Tone::Caution : ui::RangeRow::Tone::Accent;
        r.value_text = epb_pct(c.current, 0);
        r.note = std::isfinite(c.rank) ? epb_share(c.rank) : QString();
        r.details.append({tr("Higher than"), tr("%1 of all such stretches").arg(epb_share(c.rank))});
        rows.append(r);
    }
    volatility_->set_rows(rows);
    volatility_->set_state(rows.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready,
                           tr("Needs about 40 days of prices."));
    volatility_note_->setVisible(!rows.isEmpty());
}

void EquityPriceBehaviourPanel::render_moves() {
    const auto& t = data_.tail;
    moves_->set_samples(data_.moves);
    moves_->clear_markers();
    if (std::isfinite(t.q01))
        moves_->add_marker(t.q01, tr("1 in 100"), ui::DistributionChart::MarkerRole::CVaR);
    if (std::isfinite(t.q05))
        moves_->add_marker(t.q05, tr("1 in 20"), ui::DistributionChart::MarkerRole::VaR);
    const bool ok = t.n > 0 && t.worst < t.best;
    moves_->set_state(ok ? ui::PaintedChart::Ready : ui::PaintedChart::Empty, tr("Needs 20 daily changes."));
    moves_note_->setText(
        tr("Line: a normal distribution of the same spread. Changes beyond three standard deviations: %1, "
           "where it would have %2.")
            .arg(fmt::number(t.beyond_3sd, 0), fmt::number(t.expected_beyond_3sd, t.expected_beyond_3sd < 10 ? 1 : 0)));
    moves_note_->setVisible(ok && std::isfinite(t.normal_q05));
}

void EquityPriceBehaviourPanel::render_volume() {
    const auto& p = data_.profile;
    volume_->clear();
    QVector<ui::ProfileRow> rows;
    rows.reserve(p.bins.size());
    for (const auto& b : p.bins)
        rows.append({b.low, b.high, b.up, b.down});
    volume_->set_prices(data_.year_close, data_.year_from > 0 ? fmt::bar_date(data_.year_from) : QString(),
                        data_.to > 0 ? fmt::bar_date(data_.to) : QString());
    volume_->set_profile(rows, p.busiest, p.value_first, p.value_last);
    volume_->add_level(data_.last, tr("Last"), ui::ChartColorRole::Text);
    volume_->set_state(rows.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready,
                       data_.days > 0 ? tr("No volume is reported for %1.").arg(symbol_)
                                      : tr("Needs a price history."));
    volume_note_->setText(tr("Shaded: the prices around the busiest one that hold 70% of the volume. A day's volume is "
                             "spread evenly over its range."));
    volume_note_->setVisible(!rows.isEmpty());
}

QString EquityPriceBehaviourPanel::sentence(const eq::PriceFact& f, QString* basis) const {
    using Kind = eq::PriceFact::Kind;
    const auto lower_on = [&]() { return tr("Lower on %1 of the days looked at.").arg(epb_share(f.b)); };
    const auto range = [&]() {
        return tr("%1 to %2; most volume at %3.")
            .arg(price_text(f.a), price_text(f.b), price_text(data_.profile.busiest_price()));
    };
    switch (f.kind) {
        case Kind::AtHigh:
            *basis = tr("%1, the highest on file.").arg(price_text(data_.high));
            return tr("At its highest close.");
        case Kind::BelowHigh:
            *basis = tr("The high was %1 on %2. It stood closer to its high on %3 of the days.")
                         .arg(price_text(data_.high), fmt::bar_date(data_.high_time), epb_share(f.b));
            return tr("%1 below its highest close.").arg(epb_pct(-f.a));
        case Kind::Recovery:
            *basis = tr("Counted from the high. The longest took %1 days; still open: %2.")
                         .arg(fmt::number(data_.longest, 0))
                         .arg(f.m);
            return tr("Falls of %1 or more: %2.").arg(epb_pct(f.a, 0)).arg(f.n) + QLatin1Char(' ') +
                   (std::isfinite(f.b) ? tr("Half of them were made up within %1 days.").arg(fmt::number(f.b, 0))
                                       : tr("Fewer than half of them were made up."));
        case Kind::Calm:
            *basis = tr("Higher on %1 of the days looked at.").arg(epb_share(100 - f.b));
            return tr("Calm now: the volatility of the last 20 days is %1 a year.").arg(epb_pct(f.a, 0));
        case Kind::Usual:
            *basis = lower_on();
            return tr("Neither calm nor wild: the volatility of the last 20 days is %1 a year.").arg(epb_pct(f.a, 0));
        case Kind::Wild:
            *basis = lower_on();
            return tr("Wild now: the volatility of the last 20 days is %1 a year.").arg(epb_pct(f.a, 0));
        case Kind::Tail:
            *basis = (std::isfinite(f.b) ? tr("One day in 100: %1 or more.").arg(epb_pct(-f.b)) + QLatin1Char(' ')
                                         : QString()) +
                     tr("Worst day: %1 on %2.").arg(epb_pct(data_.tail.worst), fmt::bar_date(data_.worst_day));
            return tr("One day in 20 brings a loss of %1 or more.").arg(epb_pct(-f.a));
        case Kind::AboveValue:
            *basis = range();
            return tr("The price is above the range that holds 70% of the last year's volume.");
        case Kind::InsideValue:
            *basis = range();
            return tr("The price is inside the range that holds 70% of the last year's volume.");
        case Kind::BelowValue:
            *basis = range();
            return tr("The price is below the range that holds 70% of the last year's volume.");
    }
    return {};
}

void EquityPriceBehaviourPanel::render_readings() {
    using Kind = eq::PriceFact::Kind;
    using Tone = ui::Insight::Tone;
    QVector<ui::Insight> out;
    const QVector<eq::PriceFact> facts = eq::price_facts(data_);
    for (const eq::PriceFact& f : facts) {
        ui::Insight i;
        i.weight = f.weight;
        i.headline = sentence(f, &i.detail);
        switch (f.kind) {
            case Kind::AtHigh:
            case Kind::AboveValue:
                i.tone = Tone::Up;
                break;
            case Kind::BelowHigh:
            case Kind::BelowValue:
                i.tone = Tone::Down;
                break;
            case Kind::Wild:
                i.tone = Tone::Caution;
                break;
            case Kind::Recovery:
            case Kind::Calm:
            case Kind::Usual:
            case Kind::Tail:
            case Kind::InsideValue:
                break;
        }
        out.append(i);
    }
    readings_->set_insights(out);
    readings_->set_empty_text(data_.days > 0 ? tr("Too few prices, or a price that does not move: nothing to say yet.")
                                             : tr("The readings follow when the price history is here."));
}

void EquityPriceBehaviourPanel::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(e);
}

void EquityPriceBehaviourPanel::retranslate() {
    title_->set_title(tr("How this share moves"));
    falls_note_->setText(
        tr("Closing prices as traded: adjusted for splits, dividends not counted. Days are calendar days."));
    volatility_note_->setText(
        tr("Volatility of daily changes, per year. Line: 90% of all such stretches in the history "
           "chosen above, bar: the middle half."));
    for (QPushButton* b : std::as_const(buttons_)) {
        const int years = b->property("years").toInt();
        b->setText(years > 0 ? tr("%1Y").arg(years) : tr("All"));
        b->setToolTip(years > 0 ? tr("The last %1 years").arg(years) : tr("Every day on file"));
    }
    readings_header_->set_title(tr("What stands out"));
    falls_header_->set_title(tr("Below the highest close"));
    volatility_header_->set_title(tr("Volatility against its own past"));
    moves_header_->set_title(tr("Daily changes"));
    volume_header_->set_title(tr("Volume by price, last year"));
    falls_table_->setHorizontalHeaderLabels(
        {QStringLiteral("#"), tr("High"), tr("Low"), tr("Fall"), tr("Days down"), tr("Days back"), tr("Regained")});
    if (auto* first = falls_table_->horizontalHeaderItem(0))
        first->setTextAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    for (int c = 1; c < 7; ++c) {
        if (auto* h = falls_table_->horizontalHeaderItem(c))
            h->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
    }
    volatility_->set_headings(tr("Last"), tr("Low … high of the past"), tr("Now"), tr("Higher than"));
    volatility_->set_range_names(tr("90% of the past"), tr("Middle half"));
    readings_->setAccessibleName(tr("What stands out"));
    falls_->setAccessibleName(tr("Distance from the highest close over time"));
    falls_table_->setAccessibleName(tr("The five deepest falls"));
    volatility_->setAccessibleName(tr("Volatility against its own past"));
    moves_->setAccessibleName(tr("Distribution of daily changes"));
    volume_->setAccessibleName(tr("Volume by price over the last year"));
    render();
}

} // namespace fincept::screens
