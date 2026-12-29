#include "screens/derivatives/DerivStressPanel.h"

#include "ui/charts/BarChart.h"
#include "ui/formatting/FormatWidgets.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/InsightList.h"
#include "ui/widgets/PanelHeader.h"

#include <QEvent>
#include <QFontMetrics>
#include <QFrame>
#include <QGridLayout>
#include <QLabel>
#include <QScrollArea>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::screens::deriv {

namespace fmt = fincept::ui::formatting;
namespace colors = fincept::ui::colors;
namespace ss = fincept::services::options::stress;
using fincept::services::options::scenario::Shock;

namespace {

QString dstr_sheet() {
    return QStringLiteral("#dstrCard{background:%1;border:1px solid %2;}"
                          "QScrollArea#dstrScroll{background:transparent;border:none;}"
                          "QWidget#dstrBody{background:transparent;}"
                          "QLabel#dstrNote{color:%3;background:transparent;font-size:%4px;}")
        .arg(colors::BG_SURFACE(), colors::BORDER_DIM(), colors::TEXT_TERTIARY())
        .arg(ui::fonts::px(-3));
}

bool dstr_is_shock(const Shock& s) {
    return s.spot_pct != 0 || s.vol_pts != 0 || s.rate_bp != 0 || s.days > 0;
}

} // namespace

DerivStressPanel::DerivStressPanel(QWidget* parent) : QWidget(parent) {
    setStyleSheet(dstr_sheet()); // the only sheet, before any child exists

    grid_ = new QGridLayout(this);
    grid_->setContentsMargins(0, 0, 0, 0);
    grid_->setSpacing(4);
    const auto card = [this](ui::PanelHeader** header, QVBoxLayout** inner) {
        auto* frame = new QFrame(this);
        frame->setObjectName(QStringLiteral("dstrCard"));
        auto* v = new QVBoxLayout(frame);
        v->setContentsMargins(1, 1, 1, 1);
        v->setSpacing(0);
        *header = new ui::PanelHeader(QString(), frame);
        v->addWidget(*header);
        *inner = v;
        return frame;
    };
    const auto scroller = [](QWidget* in, QWidget* content) {
        auto* area = new QScrollArea(in);
        area->setObjectName(QStringLiteral("dstrScroll"));
        area->setWidgetResizable(true);
        area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        area->setWidget(content);
        return area;
    };
    const auto axis = [this](double v) { return fmt::axis_money(v, currency_); };

    QVBoxLayout* inner = nullptr;
    all_card_ = card(&all_header_, &inner);
    all_ = new ui::BarChart;
    all_->set_orientation(Qt::Horizontal);
    all_->set_mode(ui::BarChart::Mode::Stacked);
    all_->set_show_legend(true);
    all_->set_value_formatter(axis);
    all_->setContentsMargins(6, 4, 12, 0); // the last label of the axis is centred on the edge of the plot
    inner->addWidget(scroller(this, all_), 1);
    connect(all_, &ui::BarChart::bar_clicked, this, [this](int, int category) {
        if (category < 0 || category >= cases_.size())
            return;
        picked_ = cases_.at(category).name;
        render();
    });

    one_card_ = card(&one_header_, &inner);
    one_note_ = new QLabel(this);
    one_note_->setObjectName(QStringLiteral("dstrNote"));
    one_note_->setTextFormat(Qt::PlainText);
    one_note_->setWordWrap(true);
    one_note_->setContentsMargins(12, 5, 12, 0);
    inner->addWidget(one_note_);
    one_ = new ui::BarChart(this);
    one_->set_mode(ui::BarChart::Mode::Waterfall);
    one_->set_show_values(true);
    one_->set_value_formatter(axis);
    inner->addWidget(one_, 1);

    readings_card_ = card(&readings_header_, &inner);
    auto* body = new QWidget;
    body->setObjectName(QStringLiteral("dstrBody"));
    auto* lines = new QVBoxLayout(body);
    lines->setContentsMargins(0, 2, 0, 2);
    readings_ = new ui::InsightList(body);
    lines->addWidget(readings_);
    lines->addStretch(1);
    inner->addWidget(scroller(this, body), 1);

    fmt::on_format_changed(this, [this]() { render(); });
    // The series carry colours of the theme that was active when they were set.
    connect(&ui::ThemeManager::instance(), &ui::ThemeManager::appearance_settled, this, [this]() { render(); });
    place_cards();
    retranslate();
}

void DerivStressPanel::place_cards() {
    const int columns = width() >= 140 * QFontMetrics(ui::fonts::font(-3)).averageCharWidth() ? 3 : 2;
    if (columns == columns_)
        return;
    columns_ = columns;
    for (QFrame* c : {all_card_, one_card_, readings_card_})
        grid_->removeWidget(c);
    grid_->addWidget(all_card_, 0, 0);
    grid_->addWidget(one_card_, 0, 1);
    if (columns == 3)
        grid_->addWidget(readings_card_, 0, 2);
    else
        grid_->addWidget(readings_card_, 1, 0, 1, 2);
    grid_->setColumnStretch(0, 10);
    grid_->setColumnStretch(1, columns == 3 ? 9 : 10);
    grid_->setColumnStretch(2, columns == 3 ? 8 : 0);
    grid_->setRowStretch(0, 5);
    grid_->setRowStretch(1, columns == 3 ? 0 : 3);
}

void DerivStressPanel::set_results(const ss::Greeks& greeks, double spot, const QString& currency,
                                   const QVector<Result>& results) {
    currency_ = currency;
    cases_.clear();
    for (const Result& r : results) {
        if (!dstr_is_shock(r.shock) || !std::isfinite(r.result))
            continue;
        ss::Case c;
        c.name = r.name;
        c.shock = r.shock;
        c.parts = ss::split(greeks, spot, r.shock, r.result);
        cases_.append(c);
    }
    const bool known =
        std::any_of(cases_.cbegin(), cases_.cend(), [this](const ss::Case& c) { return c.name == picked_; });
    if (!known)
        picked_.clear(); // renamed or removed
    render();
}

int DerivStressPanel::selected() const {
    for (int i = 0; i < cases_.size(); ++i) {
        if (!picked_.isEmpty() && cases_.at(i).name == picked_)
            return i;
    }
    return ss::worst_case(cases_);
}

QString DerivStressPanel::part_name(ss::Part p) const {
    switch (p) {
        case ss::Part::Price:
            return tr("Price");
        case ss::Part::Curvature:
            return tr("Curvature");
        case ss::Part::Volatility:
            return tr("Volatility");
        case ss::Part::Time:
            return tr("Time");
        case ss::Part::Rates:
            return tr("Rates");
        case ss::Part::Rest:
            break;
    }
    return tr("Rest");
}

QString DerivStressPanel::shock_text(const Shock& s) const {
    QStringList parts;
    if (s.spot_pct != 0)
        parts << tr("price %1").arg(fmt::pct(s.spot_pct, s.spot_pct == std::floor(s.spot_pct) ? 0 : 1));
    if (s.vol_pts != 0)
        parts << tr("volatility %1").arg(fmt::pp(s.vol_pts, s.vol_pts == std::floor(s.vol_pts) ? 0 : 1));
    if (s.rate_bp != 0)
        parts << tr("rates %1").arg(fmt::bp(s.rate_bp));
    if (s.days > 0)
        parts << tr("%1 d later").arg(fmt::number(s.days, 0));
    return parts.join(QStringLiteral(", "));
}

QString DerivStressPanel::amount(double v) const {
    v = std::abs(v);
    return v >= 1e6 ? fmt::money(v, currency_, fmt::Compact::FromSettings)
                    : fmt::money(v, currency_, fmt::Compact::None, 0);
}

void DerivStressPanel::render() {
    dirty_ = true;
    if (!isVisible())
        return;
    dirty_ = false;
    render_all();
    render_selected();
    render_readings();
}

void DerivStressPanel::render_all() {
    using ss::Part;
    QStringList names;
    QVector<double> price, curvature, volatility, carry, rest;
    for (const ss::Case& c : std::as_const(cases_)) {
        names << c.name;
        price << c.parts.of(Part::Price);
        curvature << c.parts.of(Part::Curvature);
        volatility << c.parts.of(Part::Volatility);
        carry << c.parts.of(Part::Time) + c.parts.of(Part::Rates);
        rest << c.parts.of(Part::Rest);
    }
    all_->set_categories(names);
    all_->set_series(cases_.isEmpty()
                         ? QVector<ui::BarSeries>{}
                         : QVector<ui::BarSeries>{{part_name(Part::Price), price, colors::chart_color(0)},
                                                  {part_name(Part::Curvature), curvature, colors::chart_color(1)},
                                                  {part_name(Part::Volatility), volatility, colors::chart_color(2)},
                                                  {tr("Time, rates"), carry, colors::chart_color(3)},
                                                  {part_name(Part::Rest), rest, QColor(colors::TEXT_DIM())}});
    all_->set_state(cases_.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready,
                    tr("Add a scenario with a shock to see what it is made of."));
    // Room for every name; a long list scrolls.
    all_->setMinimumHeight(static_cast<int>(cases_.size()) * (QFontMetrics(ui::fonts::font(-3)).height() + 6) + 60);
    all_header_->set_badge(cases_.isEmpty() ? QString() : tr("click a bar"));
}

void DerivStressPanel::render_selected() {
    const int at = selected();
    if (at < 0) {
        one_header_->set_title(tr("One scenario"));
        one_header_->set_badge(QString());
        one_header_->setToolTip(QString());
        one_note_->hide();
        one_->clear();
        one_->set_state(ui::PaintedChart::Empty, tr("No scenario has a shock."));
        return;
    }
    const ss::Case& c = cases_.at(at);
    QStringList names;
    QVector<double> parts;
    for (int i = 0; i < ss::kParts; ++i) {
        const auto p = static_cast<ss::Part>(i);
        // A shock that is not there has no part: no empty columns.
        if (c.parts.value[i] == 0 && p != ss::Part::Rest)
            continue;
        names << part_name(p);
        parts << c.parts.value[i];
    }
    one_->set_data(names, parts, c.name);
    one_->set_waterfall_total(true, tr("Result"));
    one_->set_state(ui::PaintedChart::Ready);
    // The names are the user's own and can be long; the header would push the card wider.
    one_header_->set_title(c.name.size() > 30 ? c.name.left(29) + QStringLiteral("\u2026") : c.name);
    one_header_->setToolTip(c.name);
    one_note_->setText(shock_text(c.shock));
    one_note_->show();
    const QString outcome =
        c.parts.result < 0 ? tr("loses %1").arg(amount(c.parts.result)) : tr("gains %1").arg(amount(c.parts.result));
    one_header_->set_badge(outcome);
    one_->setAccessibleDescription(QStringLiteral("%1: %2").arg(c.name, outcome));
}

void DerivStressPanel::render_readings() {
    using Kind = ss::Fact::Kind;
    using Tone = ui::Insight::Tone;
    QVector<ui::Insight> out;
    const QVector<ss::Fact> said = ss::facts(cases_, selected());
    for (const ss::Fact& f : said) {
        ui::Insight i;
        i.weight = f.weight;
        const QString part = part_name(f.part);
        const double result = f.index >= 0 ? cases_.at(f.index).parts.result : 0;
        const bool loses = result < 0;
        switch (f.kind) {
            case Kind::MainDriver:
                i.tone = loses ? Tone::Down : Tone::Up;
                i.headline = loses ? tr("Largest part of the loss: %1, %2.").arg(part, amount(f.a))
                                   : tr("Largest part of the gain: %1, %2.").arg(part, amount(f.a));
                if (f.part == ss::Part::Curvature)
                    i.detail =
                        tr("Curvature (gamma): the exposure to the price itself grows or shrinks as the price moves.");
                break;
            case Kind::Offset:
                i.headline = loses ? tr("Working against the loss: %1, %2.").arg(part, amount(f.a))
                                   : tr("Working against the gain: %1, %2.").arg(part, amount(f.a));
                i.detail = loses ? tr("Without it the loss would be %1.").arg(amount(result - f.a))
                                 : tr("Without it the gain would be %1.").arg(amount(result - f.a));
                break;
            case Kind::Unexplained:
                i.tone = Tone::Caution;
                i.headline = tr("The Greeks leave %1 unexplained, %2 of all parts.")
                                 .arg(amount(f.a), fmt::fraction_pct(f.b, 0, false));
                i.detail =
                    tr("They are today's, and change on a move this large. The result is revalued and holds; the parts "
                       "are a rough guide.");
                break;
            case Kind::Worst:
                i.tone = Tone::Down;
                i.headline = tr("Worst of %1 scenarios: %2, a loss of %3.")
                                 .arg(cases_.size())
                                 .arg(cases_.at(f.index).name, amount(f.a));
                break;
            case Kind::NoLoss:
                i.tone = Tone::Up;
                i.headline = tr("None of these %1 scenarios loses. The smallest gain: %2, %3.")
                                 .arg(cases_.size())
                                 .arg(cases_.at(f.index).name, amount(f.a));
                i.detail = tr("Scenarios that are not listed can.");
                break;
            case Kind::SameDriver:
                i.headline =
                    tr("The same part decides most of them: %1, in %2 of %3 scenarios.").arg(part).arg(f.n).arg(f.m);
                break;
        }
        out.append(i);
    }
    readings_->set_insights(out);
    readings_->set_empty_text(tr("The readings follow with the stress results."));
}

void DerivStressPanel::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    place_cards();
}

void DerivStressPanel::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    if (dirty_)
        render();
}

void DerivStressPanel::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(e);
}

void DerivStressPanel::retranslate() {
    all_header_->set_title(tr("What each scenario is made of"));
    readings_header_->set_title(tr("What stands out"));
    all_->setAccessibleName(tr("Parts of every stress scenario"));
    one_->setAccessibleName(tr("Parts of the selected scenario"));
    readings_->setAccessibleName(tr("What stands out"));
    render();
}

} // namespace fincept::screens::deriv
