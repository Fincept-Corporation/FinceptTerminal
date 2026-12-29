#include "screens/dashboard/widgets/PortfolioDayView.h"

#include "core/instrument/VenueSymbols.h"
#include "ui/charts/BarChart.h"
#include "ui/formatting/FormatWidgets.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/KpiStrip.h"
#include "ui/widgets/StatTile.h"

#include <QEvent>
#include <QFontMetricsF>
#include <QLabel>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace fincept::screens::widgets {

namespace {

namespace fmt = fincept::ui::formatting;

constexpr int kPdvMostLines = 14;

QString pdv_label(const QString& symbol) {
    const QString d = core::instrument::display_symbol(symbol);
    return d.isEmpty() ? symbol : d;
}

/// The first few of a list, and how many more there are.
QString pdv_some(const QStringList& all) {
    return all.size() <= 3 ? all.join(QStringLiteral(", "))
                           : QStringLiteral("%1 +%2").arg(all.first(3).join(QStringLiteral(", "))).arg(all.size() - 3);
}

ui::StatTile::Tone pdv_tone(double v) {
    return v > 0 ? ui::StatTile::Tone::Positive : v < 0 ? ui::StatTile::Tone::Negative : ui::StatTile::Tone::Neutral;
}

} // namespace

PortfolioDayView::PortfolioDayView(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("pdvRoot"));
    setStyleSheet(
        QStringLiteral("QLabel#pdvNote{color:%1;background:transparent;font-size:%2px;padding:0 6px 2px 6px;}")
            .arg(ui::colors::TEXT_TERTIARY())
            .arg(ui::fonts::px(-4))); // the only sheet, before any child exists
    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(2);
    tiles_ = new ui::KpiStrip(this);
    tiles_->set_spacing(4);
    tiles_->set_min_tile_width(76); // three abreast in the narrowest tile
    for (const char* key : {"day", "largest", "count"})
        tiles_->add_tile(QString::fromLatin1(key), QString())->set_compact(true);
    v->addWidget(tiles_);
    bars_ = new ui::BarChart(this);
    bars_->set_orientation(Qt::Horizontal);
    bars_->set_mode(ui::BarChart::Mode::Waterfall);
    bars_->set_value_formatter([](double p) { return fmt::pp(p, 2); });
    v->addWidget(bars_, 1);
    connect(bars_, &ui::BarChart::bar_clicked, this, [this](int, int category) {
        const QString symbol = bar_symbols_.value(category);
        if (!symbol.isEmpty())
            emit symbol_activated(symbol);
    });
    note_ = new QLabel(this);
    note_->setObjectName(QStringLiteral("pdvNote"));
    note_->setTextFormat(Qt::PlainText);
    note_->setWordWrap(true);
    v->addWidget(note_);

    fmt::on_format_changed(this, [this]() { render(); });
    retranslate();
}

void PortfolioDayView::set_summary(const portfolio::PortfolioSummary& summary) {
    summary_ = summary;
    has_summary_ = true;
    render();
}

void PortfolioDayView::clear() {
    summary_ = {};
    has_summary_ = false;
    render();
}

int PortfolioDayView::lines() const {
    const double line = QFontMetricsF(ui::chart_style::font(-3)).height() + 4;
    const double axis = QFontMetricsF(ui::chart_style::axis_font()).height() + 12;
    return std::clamp(static_cast<int>((bars_->height() - axis) / line) - 1, 2, kPdvMostLines);
}

void PortfolioDayView::render() {
    // The note first: only with it in place does the chart have the height its lines are counted for.
    render_figures(portfolio::book_day(summary_, kPdvMostLines));
    layout()->activate();
    render_bars(portfolio::book_day(summary_, lines()));
}

void PortfolioDayView::render_figures(const portfolio::BookDay& day) {
    const QString ccy = summary_.base_currency;
    const auto compact = fmt::Compact::FromSettings;
    const auto tile = [this](const char* key, const QString& value, const QString& sub, ui::StatTile::Tone tone) {
        ui::StatTile* t = tiles_->tile(QString::fromLatin1(key));
        t->set_value(value.isEmpty() ? fmt::placeholder() : value);
        t->set_sub_label(sub);
        t->set_tone(tone);
    };
    using Tone = ui::StatTile::Tone;
    tile("day", day.valid() ? fmt::pct(day.points) : QString(),
         day.valid() ? fmt::signed_money(day.amount, ccy, compact) : QString(),
         day.valid() ? pdv_tone(day.points) : Tone::Neutral);
    tile("largest", day.largest.isEmpty() ? QString() : pdv_label(day.largest),
         day.largest.isEmpty() ? QString() : fmt::pp(day.largest_points, 2), Tone::Neutral);
    tiles_->tile(QStringLiteral("largest"))
        ->set_tooltip_text(
            day.largest.isEmpty()
                ? QString()
                : tr("The holding that moved the portfolio most: %1 of all movement, gains and losses alike.")
                      .arg(fmt::pct(day.carried, 0, false)));
    tile("count", day.valid() ? QStringLiteral("%1 / %2").arg(day.up).arg(day.down) : QString(),
         day.valid() ? tr("flat: %1").arg(day.flat) : QString(), Tone::Neutral);

    // What the figures leave out stands under them; how they are made, in the tooltip.
    QStringList notes;
    if (!day.unpriced.isEmpty())
        notes.append(tr("No quote, not counted: %1").arg(pdv_some(day.unpriced)));
    if (!day.no_rate.isEmpty())
        notes.append(tr("No exchange rate, not counted: %1").arg(pdv_some(day.no_rate)));
    if (day.earlier > 0)
        notes.append(tr("From an earlier session: %1").arg(day.earlier));
    if (day.foreign)
        notes.append(tr("Without currency moves"));
    note_->setText(notes.join(QStringLiteral("  ·  ")));
    note_->setToolTip(day.foreign
                          ? tr("Prices at the previous close and now are converted at today's exchange rate, so "
                               "what the currencies did since then is not in these figures.")
                          : QString());
    note_->setVisible(!notes.isEmpty());
}

void PortfolioDayView::render_bars(const portfolio::BookDay& day) {
    // One line per holding, best first, the small ones together between gains and losses. The figure
    // stands with the name, in one column; the chart gives them a third of its width, and where that is
    // too little the name is cut, not the figure.
    const QFontMetricsF fm(ui::chart_style::font(-3));
    const auto titled = [&](const QString& name, double p) {
        const QString figure = QLatin1Char(' ') + fmt::signed_number(p, 2).rightJustified(5);
        const double room = bars_->width() * 0.35 - 12 - fm.horizontalAdvance(figure);
        return fm.elidedText(name, Qt::ElideRight, std::max(20.0, room)) + figure;
    };
    QStringList names;
    QVector<double> points;
    bar_symbols_.clear();
    const auto line = [&](const QString& name, double p, const QString& symbol) {
        names.append(titled(name, p));
        points.append(p);
        bar_symbols_.append(symbol);
    };
    bool folded = day.others == 0;
    const auto fold = [&]() {
        line(tr("%1 more").arg(day.others), day.others_points, QString());
        folded = true;
    };
    for (const portfolio::DayMover& m : day.movers) {
        if (!folded && m.points < 0)
            fold();
        line(pdv_label(m.symbol), m.points, m.symbol);
    }
    if (!folded)
        fold();
    bars_->set_data(names, points, tr("Contribution"));
    bars_->set_waterfall_total(true, titled(tr("Total"), day.points));
    if (!has_summary_)
        bars_->set_state(ui::PaintedChart::Loading, tr("Valuing the portfolio."));
    else
        bars_->set_state(day.valid() ? ui::PaintedChart::Ready : ui::PaintedChart::Empty,
                         summary_.holdings.isEmpty() ? tr("This portfolio has no holdings.")
                                                     : tr("No holding has a quote and an exchange rate yet."));
}

void PortfolioDayView::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    if (has_summary_)
        render(); // the names and the number of lines follow the size
}

void PortfolioDayView::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(e);
}

void PortfolioDayView::retranslate() {
    tiles_->tile(QStringLiteral("day"))->set_label(tr("DAY"));
    tiles_->tile(QStringLiteral("day"))
        ->set_tooltip_text(
            tr("Change of the valued holdings since the previous close of each market. The bars split it: "
               "each holding's change in percentage points of what all were worth then."));
    tiles_->tile(QStringLiteral("largest"))->set_label(tr("LARGEST"));
    tiles_->tile(QStringLiteral("count"))->set_label(tr("UP / DOWN"));
    bars_->setAccessibleName(tr("Contribution of each holding to the day"));
    render();
}

} // namespace fincept::screens::widgets
