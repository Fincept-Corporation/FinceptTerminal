#include "screens/fno/MultiStrikeOIChart.h"

#include "screens/fno/FnoFormat.h"
#include "ui/theme/Theme.h"

#include <QBarCategoryAxis>
#include <QBarSet>
#include <QCategoryAxis>
#include <QChart>
#include <QHorizontalBarSeries>

#include <algorithm>
#include <cmath>

namespace fincept::screens::fno {

using fincept::services::options::OptionChain;
using fincept::services::options::OptionChainRow;
using namespace fincept::ui;

namespace {

constexpr int kBarAlpha = 180;

QColor with_alpha(const QString& hex, int alpha) {
    QColor c(hex);
    c.setAlpha(alpha);
    return c;
}

} // namespace

MultiStrikeOIChart::MultiStrikeOIChart(QWidget* parent) : QChartView(parent) {
    setRenderHint(QPainter::Antialiasing, true);

    chart_ = new QChart();
    chart_->setPlotAreaBackgroundVisible(true);
    chart_->setMargins(QMargins(0, 4, 0, 0));
    chart_->setTitle(tr("Open Interest by Strike"));
    chart_->legend()->setVisible(false);
    setChart(chart_);

    ce_set_ = new QBarSet(tr("CE OI"));
    pe_set_ = new QBarSet(tr("PE OI"));
    ce_set_->setBorderColor(Qt::transparent);
    pe_set_->setBorderColor(Qt::transparent);

    ce_series_ = new QHorizontalBarSeries();
    pe_series_ = new QHorizontalBarSeries();
    ce_series_->append(ce_set_);
    pe_series_->append(pe_set_);
    ce_series_->setLabelsVisible(false);
    pe_series_->setLabelsVisible(false);

    chart_->addSeries(ce_series_);
    chart_->addSeries(pe_series_);

    axis_y_ = new QBarCategoryAxis();
    axis_x_ = new QCategoryAxis();
    axis_x_->setLabelsPosition(QCategoryAxis::AxisLabelsPositionOnValue);

    chart_->addAxis(axis_y_, Qt::AlignLeft);
    chart_->addAxis(axis_x_, Qt::AlignBottom);
    ce_series_->attachAxis(axis_y_);
    ce_series_->attachAxis(axis_x_);
    pe_series_->attachAxis(axis_y_);
    pe_series_->attachAxis(axis_x_);

    refresh_theme();
    connect(&ThemeManager::instance(), &ThemeManager::theme_changed, this,
            [this](const ThemeTokens&) { refresh_theme(); });
}

void MultiStrikeOIChart::refresh_theme() {
    chart_->setBackgroundBrush(QColor(colors::BG_BASE()));
    chart_->setPlotAreaBackgroundBrush(QColor(colors::BG_BASE()));
    chart_->setTitleBrush(QColor(colors::TEXT_SECONDARY()));
    chart_->setTitleFont(fonts::font(-2, QFont::Bold));

    ce_set_->setColor(with_alpha(colors::POSITIVE(), kBarAlpha));
    pe_set_->setColor(with_alpha(colors::NEGATIVE(), kBarAlpha));

    const QFont label_font = fonts::font(-3);
    for (QAbstractAxis* axis : {static_cast<QAbstractAxis*>(axis_y_), static_cast<QAbstractAxis*>(axis_x_)}) {
        axis->setLabelsColor(QColor(colors::TEXT_SECONDARY()));
        axis->setLabelsFont(label_font);
        axis->setGridLineColor(QColor(colors::BORDER_DIM()));
        axis->setLinePen(QPen(QColor(colors::BORDER_DIM()), 1));
    }
}

void MultiStrikeOIChart::set_chain(const OptionChain& chain) {
    ce_set_->remove(0, ce_set_->count());
    pe_set_->remove(0, pe_set_->count());
    if (chain.rows.isEmpty())
        return;

    // Find ATM index and clip to strike_window_ either side.
    int atm = 0;
    for (int i = 0; i < chain.rows.size(); ++i) {
        if (chain.rows[i].is_atm) {
            atm = i;
            break;
        }
    }
    const int lo = std::max(0, atm - strike_window_);
    const int hi = std::min<int>(chain.rows.size() - 1, atm + strike_window_);

    QStringList categories;
    categories.reserve(hi - lo + 1);
    double max_oi = 0;
    // The first category is drawn at the bottom: the highest strike ends up on top.
    for (int i = lo; i <= hi; ++i) {
        const OptionChainRow& row = chain.rows[i];
        const QString cat = fincept::services::options::format_strike(row.strike);
        categories.append(cat);
        const double ce = double(row.ce_quote.oi);
        const double pe = double(row.pe_quote.oi);
        // Calls grow to the left of zero, puts to the right.
        ce_set_->append(-ce);
        pe_set_->append(pe);
        max_oi = std::max({max_oi, ce, pe});
    }
    axis_y_->clear();
    axis_y_->append(categories);
    const double side = max_oi > 0 ? max_oi : 1.0;
    const QStringList old_labels = axis_x_->categoriesLabels();
    for (const QString& label : old_labels)
        axis_x_->remove(label);
    axis_x_->setRange(-1.05 * side, 1.05 * side);
    // Both sides count open interest upwards from zero. An axis wants every label once: the space.
    const QString ccy = fno_chain_ccy(chain.broker_id);
    for (const double share : {-1.0, -0.5, 0.0, 0.5, 1.0}) {
        const QString text = fno_fmt_oi(qint64(std::fabs(share) * max_oi), ccy);
        axis_x_->append(share < 0 ? text + QLatin1Char(' ') : text, share * side);
    }
}

void MultiStrikeOIChart::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange)
        retranslateUi();
    QChartView::changeEvent(event);
}

void MultiStrikeOIChart::retranslateUi() {
    if (chart_)
        chart_->setTitle(tr("Open Interest by Strike"));
    if (ce_set_)
        ce_set_->setLabel(tr("CE OI"));
    if (pe_set_)
        pe_set_->setLabel(tr("PE OI"));
}

} // namespace fincept::screens::fno
