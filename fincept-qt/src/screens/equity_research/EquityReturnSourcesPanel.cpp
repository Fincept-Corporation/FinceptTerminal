// src/screens/equity_research/EquityReturnSourcesPanel.cpp
#include "screens/equity_research/EquityReturnSourcesPanel.h"

#include "ui/charts/BarChart.h"
#include "ui/formatting/CurrencyTable.h"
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
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::screens {

namespace fmt = fincept::ui::formatting;
namespace eq = fincept::services::equity;
using Split = eq::ReturnWindow::Split;

namespace {

QString ers_sheet() {
    using namespace fincept::ui;
    return QStringLiteral("#ersRoot,QWidget#ersTable{background:transparent;}"
                          "QFrame#ersCard{background:%1;border:1px solid %2;}"
                          "QLabel{background:transparent;}"
                          "QLabel#ersNote,QLabel#ersHead{color:%3;font-size:%4px;}"
                          "QLabel#ersName{color:%5;font-size:%6px;}"
                          "QLabel#ersCell{color:%5;font-size:%6px;font-weight:600;}")
               .arg(colors::BG_SURFACE(), colors::BORDER_DIM(), colors::TEXT_TERTIARY(), fonts::px(-3),
                    colors::TEXT_PRIMARY(), fonts::px(-2)) +
           QStringLiteral("QPushButton#ersYears{background:transparent;color:%1;border:1px solid transparent;"
                          "padding:3px 9px;font-size:%2px;font-weight:600;}"
                          "QPushButton#ersYears:hover{color:%3;background:%4;}"
                          "QPushButton#ersYears:checked{color:%5;border:1px solid %5;}"
                          "QPushButton#ersYears:disabled{color:%6;}")
               .arg(colors::TEXT_SECONDARY(), fonts::px(-3), colors::TEXT_PRIMARY(), colors::BG_HOVER(),
                    colors::AMBER(), colors::TEXT_DIM());
}

} // namespace

EquityReturnSourcesPanel::EquityReturnSourcesPanel(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("ersRoot"));
    setStyleSheet(ers_sheet()); // the only sheet, before any child exists

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    cards_ = new QBoxLayout(QBoxLayout::LeftToRight);
    cards_->setSpacing(6);
    root->addLayout(cards_);

    const auto card = [this](ui::PanelHeader** header, QVBoxLayout** inner) {
        auto* frame = new QFrame(this);
        frame->setObjectName(QStringLiteral("ersCard"));
        auto* v = new QVBoxLayout(frame);
        v->setContentsMargins(1, 1, 1, 1);
        v->setSpacing(0);
        *header = new ui::PanelHeader(QString(), frame);
        v->addWidget(*header);
        *inner = v;
        return frame;
    };
    const auto label = [this](const char* name, QWidget* parent, Qt::Alignment align = Qt::AlignLeft) {
        auto* l = new QLabel(parent ? parent : this);
        l->setObjectName(QString::fromLatin1(name));
        l->setAlignment(align | Qt::AlignVCenter);
        return l;
    };

    QVBoxLayout* inner = nullptr;
    cards_->addWidget(card(&sources_header_, &inner), 1);
    sources_header_->controls_layout()->setSpacing(2);
    for (const int years : {1, 3, 5, 10}) {
        auto* b = new QPushButton(sources_header_);
        b->setObjectName(QStringLiteral("ersYears"));
        b->setCheckable(true);
        b->setCursor(Qt::PointingHandCursor);
        b->setProperty("years", years);
        connect(b, &QPushButton::clicked, this, [this, years]() { set_years(years); });
        sources_header_->add_control(b);
        buttons_.append(b);
    }
    sources_chart_ = new ui::BarChart(this);
    sources_chart_->set_mode(ui::BarChart::Mode::Waterfall);
    sources_chart_->set_show_values(true);
    sources_chart_->setContentsMargins(8, 6, 8, 2);
    sources_chart_->set_value_formatter([](double v) { return fmt::fraction_pct(v, 1); });
    inner->addWidget(sources_chart_);
    sources_note_ = label("ersNote", nullptr);
    sources_note_->setWordWrap(true);
    sources_note_->setContentsMargins(12, 2, 12, 2);
    inner->addWidget(sources_note_);
    table_ = new QWidget(this);
    table_->setObjectName(QStringLiteral("ersTable"));
    auto* grid = new QGridLayout(table_);
    grid->setContentsMargins(12, 4, 12, 10);
    grid->setHorizontalSpacing(14);
    grid->setVerticalSpacing(3);
    grid->setColumnStretch(0, 1);
    for (int c = 0; c < 3; ++c)
        grid->addWidget(heads_[c] = label("ersHead", table_, Qt::AlignRight), 0, c + 1);
    for (int r = 0; r < kRows; ++r) {
        grid->addWidget(names_[r] = label("ersName", table_), r + 1, 0);
        for (int c = 0; c < 3; ++c)
            grid->addWidget(cells_[r][c] = label("ersCell", table_, Qt::AlignRight), r + 1, c + 1);
    }
    inner->addWidget(table_);
    inner->addStretch(1);

    cards_->addWidget(card(&years_header_, &inner), 1);
    years_chart_ = new ui::BarChart(this);
    years_chart_->set_show_values(true);
    years_chart_->setContentsMargins(8, 6, 8, 2);
    years_chart_->set_value_formatter([](double v) { return fmt::fraction_pct(v, 0); }); // two labels side by side
    inner->addWidget(years_chart_);
    years_note_ = label("ersNote", nullptr);
    years_note_->setWordWrap(true);
    years_note_->setContentsMargins(12, 2, 12, 2);
    inner->addWidget(years_note_);
    readings_ = new ui::InsightList(this);
    inner->addWidget(readings_);
    inner->addStretch(1);

    fit();
    connect(&ui::ThemeManager::instance(), &ui::ThemeManager::appearance_settled, this, [this]() { fit(); });
    fmt::on_format_changed(this, [this]() { render(); });
    retranslate();
}

/// Sizes that follow the font. Fixed ones: the panel stands in a page that scrolls, and a layout with
/// wrapped texts does not make a chart smaller than it asks to be.
void EquityReturnSourcesPanel::fit() {
    sources_chart_->setFixedHeight(ui::metrics::height(226));
    years_chart_->setFixedHeight(ui::metrics::height(196));
}

void EquityReturnSourcesPanel::set_inputs(const eq::ReturnInputs& in, const QString& currency) {
    inputs_ = in;
    currency_ = currency;
    stale_ = true;
    refresh();
}

void EquityReturnSourcesPanel::refresh() {
    if (!stale_ || !isVisible())
        return;
    stale_ = false;
    windows_ = eq::return_windows(inputs_);
    render();
}

void EquityReturnSourcesPanel::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    refresh();
}

void EquityReturnSourcesPanel::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    const auto way = width() < ui::metrics::width(780) ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight;
    if (cards_->direction() != way)
        cards_->setDirection(way);
}

void EquityReturnSourcesPanel::set_years(int years) {
    years_ = years;
    render_sources();
}

const eq::ReturnWindow* EquityReturnSourcesPanel::shown() const {
    const eq::ReturnWindow* best = nullptr;
    for (const eq::ReturnWindow& w : windows_) {
        if (w.years <= years_)
            best = &w;
    }
    return best;
}

QString EquityReturnSourcesPanel::years_label(int years) const {
    return tr("%1Y").arg(years);
}

void EquityReturnSourcesPanel::render() {
    render_years();
    render_sources();
    render_readings();
}

void EquityReturnSourcesPanel::render_years() {
    QStringList categories;
    ui::BarSeries price;
    ui::BarSeries total;
    price.name = tr("Price alone");
    total.name = tr("With dividends");
    bool unknown = false;
    for (const eq::ReturnWindow& w : std::as_const(windows_)) {
        categories << years_label(w.years);
        price.values << w.price_year;
        total.values << w.total_year;
        unknown = unknown || !std::isfinite(w.total_year);
    }
    years_chart_->set_categories(categories);
    years_chart_->set_series({price, total});
    years_chart_->set_state(windows_.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready,
                            tr("Needs a year of prices."));
    years_note_->setText(unknown
                             ? tr("Per year. The price source does not count the dividends paid, so there is no return "
                                  "with them.")
                             : tr("Per year. Dividends reinvested on their ex-dates, before tax."));
    years_note_->setVisible(!windows_.isEmpty());
}

QString EquityReturnSourcesPanel::why_not_split(Split split) const {
    switch (split) {
        case Split::Ok:
            break;
        case Split::NotOnFile:
            return tr(
                "The earnings on file do not cover the start of this period, so the change of the price is not split.");
        case Split::LossNow:
            return tr("The last twelve months were a loss: there is no multiple to compare.");
        case Split::LossThen:
            return tr("The twelve months before the start were a loss: there is no multiple to compare.");
        case Split::NearZero:
            return tr("Earnings were or are next to nothing: a split of the price would say nothing.");
        case Split::Currency:
            return tr("The earnings are not known to be in the currency of the price: a change of the exchange rate "
                      "would look like one of the multiple.");
        case Split::BeforeSplit:
            return tr("The earnings on file mix figures from before and after a share split.");
    }
    return {};
}

void EquityReturnSourcesPanel::render_sources() {
    const eq::ReturnWindow* w = shown();
    for (QPushButton* b : std::as_const(buttons_)) {
        const int years = b->property("years").toInt();
        const bool there = std::any_of(windows_.cbegin(), windows_.cend(),
                                       [years](const eq::ReturnWindow& x) { return x.years == years; });
        b->setEnabled(there);
        b->setChecked(w && w->years == years);
    }
    table_->setVisible(w);
    if (!w) {
        sources_note_->hide();
        sources_chart_->clear();
        sources_chart_->set_state(ui::PaintedChart::Empty, tr("Needs a year of prices."));
        return;
    }
    const bool split = w->split == Split::Ok;
    const bool paid = w->dividends > 0;
    QStringList categories;
    QVector<double> values;
    if (split) {
        categories << tr("Earnings") << tr("Multiple");
        values << w->from_earnings << w->from_multiple;
    } else {
        categories << tr("Price");
        values << w->price;
    }
    if (paid) {
        categories << tr("Dividends");
        values << w->dividends;
    }
    // One bar needs no sum beside it.
    sources_chart_->set_waterfall_total(values.size() > 1, paid ? tr("Together") : tr("Price"));
    sources_chart_->set_data(categories, values);
    sources_chart_->set_state(ui::PaintedChart::Ready);
    // Earnings and multiple multiply each other: after a large rise a part exceeds its own change.
    sources_note_->setText(
        split && w->price > 1
            ? tr("Earnings and multiple multiply each other, so after such a rise each part is larger "
                 "than its own change below.")
            : why_not_split(w->split));
    sources_note_->setVisible(!sources_note_->text().isEmpty());

    const QString major = fmt::major_currency(currency_);
    heads_[0]->setText(fmt::bar_date(w->from));
    heads_[1]->setText(fmt::bar_date(w->to));
    const auto row = [this](Row r, const QString& then, const QString& now, double change) {
        cells_[r][0]->setText(then);
        cells_[r][1]->setText(now);
        cells_[r][2]->setText(fmt::fraction_pct(change, 1));
    };
    const auto change = [](double then, double now) { return then > 0 && now > 0 ? now / then - 1 : std::nan(""); };
    row(kPrice, fmt::price_with_symbol(w->close_then, {currency_}), fmt::price_with_symbol(w->close_now, {currency_}),
        w->price);
    row(kEarnings, fmt::price_with_symbol(w->eps_then, {major, 2}), fmt::price_with_symbol(w->eps_now, {major, 2}),
        change(w->eps_then, w->eps_now));
    row(kMultiple, fmt::ratio(w->pe_then, 1), fmt::ratio(w->pe_now, 1), change(w->pe_then, w->pe_now));
    for (const Row r : {kEarnings, kMultiple}) {
        const bool known = w->split != Split::Currency && w->split != Split::BeforeSplit;
        names_[r]->setVisible(known);
        for (QLabel* cell : cells_[r])
            cell->setVisible(known);
    }
}

QString EquityReturnSourcesPanel::sentence(const eq::ReturnFact& f) const {
    using Kind = eq::ReturnFact::Kind;
    const eq::ReturnWindow& w = windows_.at(f.window);
    const QString years = years_label(w.years);
    if (f.kind == Kind::Dividends)
        return tr("%1: %2 a year with dividends, %3 without.")
            .arg(years, fmt::fraction_pct(f.a, 1), fmt::fraction_pct(f.b, 1));
    const QString price = fmt::fraction_pct(w.price, 1);
    const QString earnings = fmt::pp(100 * f.a, 1);
    const QString multiple = fmt::pp(100 * f.b, 1);
    switch (f.kind) {
        case Kind::BothUp:
            return tr("%1: price %2, of it %3 from higher earnings and %4 from a higher multiple.")
                .arg(years, price, earnings, multiple);
        case Kind::EarningsUp:
            return tr("%1: price %2. Higher earnings brought %3, a lower multiple %4.")
                .arg(years, price, earnings, multiple);
        case Kind::MultipleUp:
            return tr("%1: price %2 although earnings fell. A higher multiple brought %3.").arg(years, price, multiple);
        case Kind::BothDown:
            return tr("%1: price %2, of it %3 from lower earnings and %4 from a lower multiple.")
                .arg(years, price, earnings, multiple);
        case Kind::EarningsDown:
            return tr("%1: price %2. Lower earnings brought %3, a higher multiple %4.")
                .arg(years, price, earnings, multiple);
        case Kind::MultipleDown:
            return tr("%1: price %2 although earnings grew. A lower multiple brought %3.").arg(years, price, multiple);
        case Kind::Dividends:
            break;
    }
    return {};
}

void EquityReturnSourcesPanel::render_readings() {
    using Kind = eq::ReturnFact::Kind;
    using Tone = ui::Insight::Tone;
    QVector<ui::Insight> out;
    const QVector<eq::ReturnFact> facts = eq::return_facts(windows_);
    for (const eq::ReturnFact& f : facts) {
        ui::Insight i;
        i.weight = f.weight;
        i.headline = sentence(f);
        switch (f.kind) {
            case Kind::BothUp:
            case Kind::EarningsUp:
                i.tone = Tone::Up;
                break;
            case Kind::MultipleUp:
                i.tone = Tone::Caution;
                break;
            case Kind::BothDown:
            case Kind::EarningsDown:
            case Kind::MultipleDown:
                i.tone = Tone::Down;
                break;
            case Kind::Dividends:
                break;
        }
        out.append(i);
    }
    readings_->set_insights(out);
    readings_->set_empty_text(windows_.isEmpty() ? QString()
                                                 : tr("Neither earnings nor dividends on file explain the price."));
}

void EquityReturnSourcesPanel::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(e);
}

void EquityReturnSourcesPanel::retranslate() {
    sources_header_->set_title(tr("What the return came from"));
    years_header_->set_title(tr("Return per year"));
    for (QPushButton* b : std::as_const(buttons_)) {
        const int years = b->property("years").toInt();
        b->setText(years_label(years));
        b->setAccessibleName(tr("Over years: %1").arg(years));
    }
    heads_[2]->setText(tr("Change"));
    names_[kPrice]->setText(tr("Price"));
    names_[kEarnings]->setText(tr("Earnings, 12 months"));
    names_[kEarnings]->setToolTip(
        tr("Per share, as analysts count them: the reports of the twelve months known on that day."));
    names_[kMultiple]->setText(tr("Price ÷ earnings"));
    sources_chart_->setAccessibleName(tr("What the return came from"));
    years_chart_->setAccessibleName(tr("Return per year with and without dividends"));
    readings_->setAccessibleName(tr("What stands out"));
    render();
}

} // namespace fincept::screens
