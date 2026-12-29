#include "screens/alt_investments/AltInsightViews.h"

#include "ui/charts/BarChart.h"
#include "ui/charts/RangeRows.h"
#include "ui/formatting/FormatWidgets.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/KpiStrip.h"
#include "ui/widgets/StatTile.h"

#include <QAbstractButton>
#include <QButtonGroup>
#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::screens::alt {

namespace fmt = fincept::ui::formatting;
namespace sa = fincept::services::alt;

namespace {

QString aiv_sheet() {
    return QStringLiteral(
               "#aivRoot{background:transparent;}"
               "QLabel#aivCaption{color:%1;background:transparent;font-size:%2px;padding:2px 0;}"
               "QPushButton#aivToggle{background:transparent;color:%1;border:1px solid %3;padding:1px 8px;"
               "font-size:%2px;font-weight:600;}"
               "QPushButton#aivToggle:hover{color:%4;}QPushButton#aivToggle:checked{color:%5;border-color:%5;}")
        .arg(ui::colors::TEXT_SECONDARY())
        .arg(ui::fonts::px(-3))
        .arg(ui::colors::BORDER_DIM(), ui::colors::TEXT_PRIMARY(), ui::colors::AMBER());
}

QLabel* aiv_caption(QWidget* parent) {
    auto* l = new QLabel(parent);
    l->setObjectName(QStringLiteral("aivCaption"));
    l->setTextFormat(Qt::PlainText);
    l->setWordWrap(true);
    return l;
}

QString aiv_share(double percent) {
    return fmt::pct(percent, 1, false);
}

} // namespace

// ── Fund book ────────────────────────────────────────────────────────────────

BookValueView::BookValueView(std::function<QString(const QString&)> strategy_name, QWidget* parent)
    : QWidget(parent), strategy_name_(std::move(strategy_name)) {
    setObjectName(QStringLiteral("aivRoot"));
    setStyleSheet(aiv_sheet()); // the only sheet, before any child exists

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(4);
    auto* top = new QHBoxLayout;
    top->setSpacing(4);
    caption_ = aiv_caption(this);
    top->addWidget(caption_, 1);
    currencies_ = new QHBoxLayout;
    currencies_->setSpacing(4);
    currency_buttons_ = new QButtonGroup(this);
    top->addLayout(currencies_);
    root->addLayout(top);

    auto* pair = new QHBoxLayout;
    pair->setSpacing(10);
    const auto rows = [this, pair]() {
        auto* r = new ui::RangeRows(this);
        r->set_scale(ui::RangeRows::Scale::Shared);
        r->set_value_formatter([](double v) { return fmt::ratio(v, 2); });
        pair->addWidget(r, 1, Qt::AlignTop);
        return r;
    };
    strategies_ = rows();
    vintages_ = rows();
    root->addLayout(pair);

    connect(currency_buttons_, &QButtonGroup::idClicked, this, [this](int id) {
        shown_ = id;
        render();
    });
    fmt::on_format_changed(this, [this]() { render(); });
    render();
}

void BookValueView::set_book(const QVector<sa::BookValue>& books) {
    const QString before = shown_ < books_.size() ? books_.at(shown_).currency : QString();
    books_ = books;
    shown_ = 0;
    for (int i = 0; i < books_.size(); ++i) {
        if (books_.at(i).currency == before)
            shown_ = i;
    }
    const auto old = currency_buttons_->buttons();
    for (QAbstractButton* b : old) {
        currency_buttons_->removeButton(b);
        b->deleteLater();
    }
    // Funds of different currencies are never added together.
    for (int i = 0; books_.size() > 1 && i < books_.size(); ++i) {
        auto* b = new QPushButton(books_.at(i).currency, this);
        b->setObjectName(QStringLiteral("aivToggle"));
        b->setCheckable(true);
        b->setCursor(Qt::PointingHandCursor);
        currency_buttons_->addButton(b, i);
        currencies_->addWidget(b);
    }
    render();
}

void BookValueView::render() {
    const sa::BookValue b = shown_ < books_.size() ? books_.at(shown_) : sa::BookValue();
    if (QAbstractButton* button = currency_buttons_->button(shown_))
        button->setChecked(true);
    const auto money = [&b](double v) { return fmt::money(v, b.currency, fmt::Compact::FromSettings); };

    const auto row = [&](const sa::FundGroup& g, const QString& label, bool whole) {
        ui::RangeRow r;
        r.label = label;
        if (!whole)
            r.sublabel = tr("funds: %1").arg(g.funds);
        r.low = 0;
        r.high = g.multiple();
        r.box_low = 0;
        r.box_high = g.paid_back();
        r.current = g.multiple();
        // Red only where less is there than was paid in.
        r.tone = g.gain() < 0 ? ui::RangeRow::Tone::Down
                 : whole      ? ui::RangeRow::Tone::Accent
                              : ui::RangeRow::Tone::Neutral;
        r.value_text = fmt::ratio(g.multiple(), 2);
        r.note = fmt::signed_money(g.gain(), b.currency, fmt::Compact::FromSettings);
        r.details = {{tr("Paid in"), money(g.paid_in)},
                     {tr("Paid back"), money(g.distributed)},
                     {tr("Still held (NAV)"), money(g.nav)},
                     {tr("Funds"), QString::number(g.funds)}};
        return r;
    };
    const QString not_given = tr("Not given");
    double most = 1;
    const auto fill = [&](ui::RangeRows* view, const QVector<sa::FundGroup>& groups, bool strategies) {
        QVector<ui::RangeRow> rows;
        if (b.all.funds > 0)
            rows.append(row(b.all, tr("Whole book"), true));
        for (const sa::FundGroup& g : groups) {
            const QString name = g.key.isEmpty() ? not_given : strategies ? strategy_name_(g.key) : g.key;
            rows.append(row(g, name, false));
            most = std::max(most, g.multiple());
        }
        view->set_rows(rows);
        view->set_state(rows.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready,
                        tr("No fund with money paid in and a NAV statement."));
        view->set_reference(b.all.multiple()); // through the dot of the first line, "Whole book"
        view->set_range_names(tr("Value per unit paid in"), tr("Of it paid back"));
    };
    fill(strategies_, b.by_strategy, true);
    fill(vintages_, b.by_vintage, false);
    vintages_->setVisible(b.all.funds > 0); // one reason is enough when nothing counts
    // One axis for both, so that a length means the same on either side.
    for (ui::RangeRows* view : {strategies_, vintages_})
        view->set_axis_range(0, most * 1.05);
    const QString track = tr("Thick: paid back");
    strategies_->set_headings(tr("Strategy"), track, tr("Value"), tr("Gain"));
    vintages_->set_headings(tr("Vintage"), track, tr("Value"), tr("Gain"));
    strategies_->setAccessibleName(tr("Value per unit paid in, by strategy"));
    vintages_->setAccessibleName(tr("Value per unit paid in, by vintage"));

    QString text = tr("Value: paid back plus NAV, per unit paid in. Young funds normally stand below 1.00: fees come "
                      "first, value later.");
    if (b.unvalued > 0)
        text += QLatin1Char(' ') +
                tr("Left out, no NAV statement: %1, with %2 paid in (enter a NAV of 0 for a closed one).")
                    .arg(b.unvalued)
                    .arg(money(b.unvalued_paid_in));
    if (b.not_called > 0)
        text += QLatin1Char(' ') + tr("Nothing paid in yet: %1.").arg(b.not_called);
    caption_->setText(text);
}

void BookValueView::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        render();
    QWidget::changeEvent(e);
}

// ── Property ─────────────────────────────────────────────────────────────────

OccupancyView::OccupancyView(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("aivRoot"));
    setStyleSheet(aiv_sheet()); // the only sheet, before any child exists

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(4);
    tiles_ = new ui::KpiStrip(this);
    for (const char* key : {"needed", "cushion", "fall"})
        tiles_->add_tile(QString::fromLatin1(key), QString());
    root->addWidget(tiles_);
    caption_ = aiv_caption(this);
    root->addWidget(caption_);
    chart_ = new ui::BarChart(this);
    chart_->set_mode(ui::BarChart::Mode::Stacked);
    chart_->set_show_values(true);
    chart_->set_show_legend(true);
    chart_->set_value_formatter([](double v) { return fmt::pct(v, 0, false); });
    chart_->setMinimumHeight(220);
    root->addWidget(chart_, 1);

    fmt::on_format_changed(this, [this]() { render(); });
    // Bars hold the theme's colours.
    connect(&ui::ThemeManager::instance(), &ui::ThemeManager::appearance_settled, this, [this]() { render(); });
    render();
}

void OccupancyView::set_plan(const sa::OccupancyPlan& plan) {
    plan_ = plan;
    render();
}

void OccupancyView::render() {
    const bool any = plan_.tightest >= 0;
    const sa::OccupancyYear y = any ? plan_.years.at(plan_.tightest) : sa::OccupancyYear();
    const auto tile = [this](const char* key, const QString& label, const QString& value, const QString& sub,
                             ui::StatTile::Tone tone) {
        ui::StatTile* t = tiles_->tile(QString::fromLatin1(key));
        t->set_label(label);
        t->set_value(value);
        t->set_sub_label(sub);
        t->set_tone(tone);
    };
    using Tone = ui::StatTile::Tone;
    const bool is_short = any && y.cushion() < 0;
    tile("needed", tr("BREAK-EVEN OCCUPANCY"), aiv_share(y.break_even),
         !any                 ? QString()
         : y.break_even > 100 ? tr("year %1: not covered even when full").arg(y.year)
                              : tr("year %1, the tightest").arg(y.year),
         Tone::Neutral);
    tile("cushion", tr("CUSHION"), any ? fmt::pp(y.cushion(), 1, false) : fmt::placeholder(),
         any ? tr("to the %1 assumed").arg(aiv_share(y.planned)) : QString(), is_short ? Tone::Danger : Tone::Neutral);
    tile("fall", tr("INCOME MAY FALL"), any && !is_short ? aiv_share(y.may_fall()) : fmt::placeholder(),
         !any       ? QString()
         : is_short ? tr("the owner adds money already")
                    : tr("before the owner adds money"),
         Tone::Neutral);
    tiles_->setVisible(any);
    caption_->setText(plan_.has_loan ? tr("Covered at break-even: running costs, the capital reserve and debt service. "
                                          "Occupancy is the share of "
                                          "possible income collected, not of floor space.")
                                     : tr("Covered at break-even: running costs and the capital reserve; there is no "
                                          "loan. Occupancy is the share "
                                          "of possible income collected, not of floor space."));
    caption_->setVisible(any);

    QStringList names;
    QVector<double> needed;
    QVector<double> cushion;
    QVector<double> missing;
    QVector<double> empty;
    for (const sa::OccupancyYear& o : std::as_const(plan_.years)) {
        const double until = std::min(o.break_even, 100.0); // a house cannot be more than full
        names.append(tr("Y%1").arg(o.year));
        needed.append(std::min(until, o.planned));
        cushion.append(std::max(0.0, o.planned - until));
        missing.append(std::max(0.0, until - o.planned));
        empty.append(100 - std::max(until, o.planned));
    }
    // Two shades of one colour are the let part; the cushion is what to look at.
    const QColor let = ui::colors::chart_color(1);
    QVector<ui::BarSeries> parts{{tr("Needed to break even"), needed, ui::colors::tint_color(let, 0.35)},
                                 {tr("Cushion"), cushion, let}};
    const auto some = [](const QVector<double>& v) {
        return std::any_of(v.begin(), v.end(), [](double x) { return x > 0; });
    };
    if (some(missing))
        parts.append({tr("Missing"), missing, QColor(ui::colors::NEGATIVE())});
    if (some(empty))
        parts.append({tr("Assumed empty"), empty, QColor(ui::colors::BORDER_MED())});
    chart_->set_categories(names);
    chart_->set_series(any ? parts : QVector<ui::BarSeries>());
    chart_->setAccessibleName(tr("Occupancy needed to break even, by year"));
    chart_->set_state(any ? ui::PaintedChart::Ready : ui::PaintedChart::Empty,
                      tr("The pro forma has no year with income."));
}

void OccupancyView::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        render();
    QWidget::changeEvent(e);
}

} // namespace fincept::screens::alt
