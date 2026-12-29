// src/screens/equity_research/EquityStrengthPanel.cpp
#include "screens/equity_research/EquityStrengthPanel.h"

#include "screens/equity_research/EquityResearchUi.h"
#include "ui/charts/BarChart.h"
#include "ui/charts/TimeSeriesChart.h"
#include "ui/formatting/DateFormat.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/ThemeHelpers.h"

#include <QDateTime>
#include <QEvent>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLocale>
#include <QTableWidget>
#include <QTimeZone>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace fincept::screens {

namespace {

namespace sp_fmt = fincept::ui::formatting;
namespace sp_tm = services::equity::tmath;

constexpr int kSpYears = 20;   ///< seasons over the last twenty years
constexpr int kSpMinYears = 5; ///< under this the averages say nothing

} // namespace

EquityStrengthPanel::EquityStrengthPanel(QWidget* parent) : QWidget(parent) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(6);

    QVBoxLayout* body = nullptr;
    auto* top = er_ui::panel(QString(), &body, &strength_title_, this);
    strength_ = new ui::TimeSeriesChart(top);
    strength_->setMinimumHeight(ui::metrics::height(240));
    strength_->set_transparent_background(true);
    strength_->set_show_legend(true);
    strength_->set_utc(true);
    strength_->set_time_formatter([](double x) { return sp_fmt::bar_date(static_cast<qint64>(x / 1000.0)); });
    strength_->set_value_formatter(ui::TimeSeriesChart::Axis::Left, [](double v) { return sp_fmt::number(v, 0); });
    strength_->set_value_mode(ui::TimeSeriesChart::ValueMode::Rebased100);
    strength_->set_range_presets({QStringLiteral("6M"), QStringLiteral("1Y"), QStringLiteral("3Y"),
                                  QStringLiteral("5Y"), QStringLiteral("MAX")});
    body->addWidget(strength_);
    root->addWidget(top);

    auto* bottom = er_ui::panel(QString(), &body, &season_title_, this);
    auto* row = new QHBoxLayout;
    row->setSpacing(8);
    season_chart_ = new ui::BarChart(bottom);
    season_chart_->set_signed_colors(true);
    season_chart_->set_show_values(true);
    season_chart_->setMinimumHeight(ui::metrics::height(240));
    season_chart_->set_value_formatter([](double v) { return sp_fmt::fraction_pct(v, 1, true); });
    row->addWidget(season_chart_, 3);
    season_table_ = new QTableWidget(0, 6, bottom);
    season_table_->setObjectName(QStringLiteral("erTable"));
    season_table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    season_table_->setSelectionMode(QAbstractItemView::NoSelection);
    season_table_->setAlternatingRowColors(true);
    season_table_->verticalHeader()->hide();
    season_table_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    ui::metrics::follow_row_height(season_table_, 22);
    row->addWidget(season_table_, 2);
    body->addLayout(row);
    season_note_ = new QLabel(bottom);
    season_note_->setObjectName(QStringLiteral("erNote"));
    season_note_->setWordWrap(true);
    body->addWidget(season_note_);
    root->addWidget(bottom);
    render();
}

void EquityStrengthPanel::set_data(const QString& symbol, const Bars& share, const Benchmark& index,
                                   const Benchmark& sector) {
    symbol_ = symbol;
    share_ = share;
    index_ = index;
    sector_ = sector;
    render();
}

void EquityStrengthPanel::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange)
        render();
    QWidget::changeEvent(event);
}

void EquityStrengthPanel::render() {
    strength_title_->setText(tr("RELATIVE STRENGTH (PRICE ÷ BENCHMARK, 100 AT THE LEFT)"));
    render_strength();
    render_seasons();
}

void EquityStrengthPanel::render_strength() {
    strength_->clear();
    strength_->set_export_name(symbol_ + QStringLiteral("_relative_strength"));
    int palette = 0;
    bool any = false;
    for (const Benchmark* b : {&index_, &sector_}) {
        ++palette;
        const auto line = sp_tm::relative_strength(share_, b->bars, 0);
        if (line.time.size() < 2)
            continue;
        ui::TimeSeriesChart::SeriesSpec s;
        s.name = tr("vs %1").arg(b->name);
        s.color = b == &index_ ? ui::ChartColorRole::Accent : ui::ChartColorRole::Palette;
        s.palette_index = palette;
        s.xs.reserve(line.time.size());
        for (const qint64 t : line.time)
            s.xs << static_cast<double>(t) * 1000.0;
        s.ys = line.value;
        strength_->add_series(s);
        any = true;
    }
    if (!any) {
        strength_->set_state(ui::TimeSeriesChart::State::Empty,
                             share_.size() < 2 ? tr("No price history yet")
                             : index_.name.isEmpty() && sector_.name.isEmpty()
                                 ? tr("No index or sector is known to measure it against")
                                 : tr("The prices it is measured against are not here yet"));
        return;
    }
    strength_->set_state(ui::TimeSeriesChart::State::Ready);
    if (strength_->active_preset().isEmpty())
        strength_->set_active_preset(QStringLiteral("1Y"));
}

void EquityStrengthPanel::render_seasons() {
    const auto s = sp_tm::seasonality(share_, kSpYears);
    int years = 0;
    for (const auto& m : s.months)
        years = std::max(years, m.years);
    season_table_->setHorizontalHeaderLabels(
        {tr("MONTH"), tr("AVERAGE"), tr("MEDIAN"), tr("ROSE"), tr("WORST"), tr("BEST")});
    season_table_->setAccessibleName(tr("Change by calendar month"));
    if (years < kSpMinYears) {
        season_title_->setText(tr("SEASONALITY"));
        season_table_->setRowCount(0);
        season_chart_->clear();
        season_chart_->set_state(
            ui::PaintedChart::Empty,
            tr("Fewer than %1 years of prices: too few to compare calendar months").arg(kSpMinYears));
        season_note_->clear();
        return;
    }
    season_title_->setText(tr("SEASONALITY, %1 TO %2").arg(s.first_year).arg(s.last_year));
    const int now = QDateTime::fromSecsSinceEpoch(share_.time.last(), QTimeZone::UTC).date().month();
    const QLocale locale;
    QStringList names;
    QVector<double> means;
    season_table_->setRowCount(12);
    for (int i = 0; i < 12; ++i) {
        const auto& m = s.months[i];
        names << locale.standaloneMonthName(i + 1, QLocale::ShortFormat);
        means << m.mean;
        const auto cell = [&](int column, const QString& text, double sign = 0.0) {
            auto* it = new QTableWidgetItem(text);
            it->setTextAlignment((column == 0 ? Qt::AlignLeft : Qt::AlignRight) | Qt::AlignVCenter);
            if (std::isfinite(sign) && sign != 0.0)
                it->setForeground(QColor(sign > 0.0 ? ui::colors::POSITIVE() : ui::colors::NEGATIVE()));
            if (i + 1 == now) { // the month that is running
                QFont f = season_table_->font();
                f.setBold(true);
                it->setFont(f);
            }
            season_table_->setItem(i, column, it);
        };
        const auto pct = [](double v) {
            return std::isfinite(v) ? sp_fmt::fraction_pct(v, 1, true) : sp_fmt::placeholder();
        };
        cell(0, locale.standaloneMonthName(i + 1, QLocale::LongFormat));
        cell(1, pct(m.mean), m.mean);
        cell(2, pct(m.median), m.median);
        cell(3, m.years > 0 ? tr("%1 of %2").arg(m.up).arg(m.years) : sp_fmt::placeholder());
        cell(4, pct(m.worst), m.worst);
        cell(5, pct(m.best), m.best);
    }
    season_table_->setFixedHeight(season_table_->horizontalHeader()->height() + ui::metrics::height(22) * 12 + 4);
    season_chart_->set_data(names, means, tr("Average change"));
    season_chart_->set_state(ui::PaintedChart::Ready);
    season_note_->setText(
        tr("From the last close of the month before to the month's own last close, adjusted for splits, "
           "without dividends. The month that is running does not count. With at most %1 readings a "
           "month these are rough averages of the past, not a forecast.")
            .arg(years));
}

} // namespace fincept::screens
