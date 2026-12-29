// src/screens/equity_research/EquitySurprisePanel.cpp
#include "screens/equity_research/EquitySurprisePanel.h"

#include "ui/charts/ScatterChart.h"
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
#include <QLabel>
#include <QStringList>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::screens {

namespace fmt = fincept::ui::formatting;
namespace eq = fincept::services::equity;

namespace {

QString esp_sheet() {
    using namespace fincept::ui;
    return QStringLiteral("#espRoot{background:transparent;}"
                          "QFrame#espCard{background:%1;border:1px solid %2;}"
                          "QLabel{background:transparent;}"
                          "QLabel#espNote{color:%3;font-size:%4px;}")
        .arg(colors::BG_SURFACE(), colors::BORDER_DIM(), colors::TEXT_TERTIARY(), fonts::px(-3));
}

} // namespace

EquitySurprisePanel::EquitySurprisePanel(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("espRoot"));
    setStyleSheet(esp_sheet()); // the only sheet, before any child exists

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    cards_ = new QBoxLayout(QBoxLayout::LeftToRight);
    cards_->setSpacing(6);
    root->addLayout(cards_);

    const auto card = [this](ui::PanelHeader** header, QVBoxLayout** inner) {
        auto* frame = new QFrame(this);
        frame->setObjectName(QStringLiteral("espCard"));
        auto* v = new QVBoxLayout(frame);
        v->setContentsMargins(1, 1, 1, 1);
        v->setSpacing(0);
        *header = new ui::PanelHeader(QString(), frame);
        v->addWidget(*header);
        *inner = v;
        return frame;
    };

    QVBoxLayout* inner = nullptr;
    cards_->addWidget(card(&map_header_, &inner), 3);
    map_ = new ui::ScatterChart(this);
    map_->set_center(0, 0);
    map_->set_symmetric(true);
    map_->set_max_labels(7);
    map_->set_axis_formatters([](double v) { return fmt::pct(v, 0); },
                              [](double v) { return fmt::fraction_pct(v, 0); });
    map_->setContentsMargins(8, 6, 10, 4);
    inner->addWidget(map_);
    map_note_ = new QLabel(this);
    map_note_->setObjectName(QStringLiteral("espNote"));
    map_note_->setWordWrap(true);
    map_note_->setContentsMargins(12, 2, 12, 9);
    inner->addWidget(map_note_);
    inner->addStretch(1);

    cards_->addWidget(card(&readings_header_, &inner), 2);
    readings_ = new ui::InsightList(this);
    inner->addWidget(readings_);
    inner->addStretch(1);

    fit();
    connect(&ui::ThemeManager::instance(), &ui::ThemeManager::appearance_settled, this, [this]() { fit(); });
    fmt::on_format_changed(this, [this]() { render(); });
    retranslate();
}

/// The height follows the font; a fixed one, since the panel stands in a page that scrolls.
void EquitySurprisePanel::fit() {
    map_->setFixedHeight(ui::metrics::height(300));
}

void EquitySurprisePanel::set_data(const Bars& daily, const Bars& index, const QString& index_name,
                                   const QVector<eq::EarningsEvent>& reports) {
    daily_ = daily;
    index_ = index;
    index_name_ = index_name;
    reports_ = reports;
    stale_ = true;
    refresh();
}

void EquitySurprisePanel::refresh() {
    if (!stale_ || !isVisible())
        return;
    stale_ = false;
    data_ = eq::surprise_reaction(daily_, index_, reports_);
    render();
}

void EquitySurprisePanel::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    refresh();
}

void EquitySurprisePanel::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    const auto way = width() < ui::metrics::width(820) ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight;
    if (cards_->direction() != way)
        cards_->setDirection(way);
}

void EquitySurprisePanel::render() {
    render_map();
    render_readings();
}

void EquitySurprisePanel::render_map() {
    map_header_->set_badge(data_.points.isEmpty() ? QString()
                                                  : tr("reports: %1").arg(fmt::number(data_.points.size(), 0)));
    map_->set_groups({tr("Price went the way of the surprise"), tr("Price went against it")});
    map_->set_axis_titles(tr("Surprise: earnings per share against the estimate"),
                          data_.against_index ? tr("Move of the price, less the index") : tr("Move of the price"));
    QVector<ui::ScatterPoint> points;
    bool beyond = false;
    for (int i = 0; i < data_.points.size(); ++i) {
        const eq::SurprisePoint& x = data_.points.at(i);
        ui::ScatterPoint p;
        p.label = fmt::calendar_date(x.day);
        p.x = std::clamp(x.surprise, -data_.surprise_limit, data_.surprise_limit);
        p.y = x.move;
        p.group = x.surprise * x.move >= 0 ? 0 : 1;
        p.muted = p.x != x.surprise;
        beyond = beyond || p.muted;
        p.emphasis = i + 1 == data_.points.size();
        if (p.emphasis)
            p.label = tr("%1, the latest").arg(p.label);
        p.details.append({tr("Surprise"), fmt::pct(x.surprise, 1)});
        points.append(p);
    }
    map_->set_points(points);
    const auto corner = [](const QString& name, int count) { return name.arg(count); };
    const bool any = data_.counted() > 0;
    map_->set_quadrants(any ? corner(tr("Miss, price up: %1"), data_.misses - data_.misses_down) : QString(),
                        any ? corner(tr("Beat, price up: %1"), data_.beats_up) : QString(),
                        any ? corner(tr("Miss, price down: %1"), data_.misses_down) : QString(),
                        any ? corner(tr("Beat, price down: %1"), data_.beats - data_.beats_up) : QString());
    map_->set_state(points.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready,
                    data_.left_out > 0 ? tr("No report with both an estimate and its day on file.")
                                       : tr("Needs reports with an estimate, and the prices around them."));

    QStringList note;
    note << (data_.against_index
                 ? tr("From the close before the report day to the close after it, less the move of the %1.")
                       .arg(index_name_)
                 : tr("From the close before the report day to the close after it."));
    if (beyond)
        note << tr("Grey: a surprise beyond the axis, set at its edge.");
    if (data_.left_out > 0)
        note << tr("Left out, since their day is not on file: %1.").arg(data_.left_out);
    map_note_->setText(note.join(QLatin1Char(' ')));
    map_note_->setVisible(!points.isEmpty());
}

QString EquitySurprisePanel::sentence(const eq::SurpriseFact& f, QString* basis) const {
    using Kind = eq::SurpriseFact::Kind;
    const auto move = [](double v) { return fmt::fraction_pct(v, 1); };
    switch (f.kind) {
        case Kind::Follows:
            *basis = tr("Without any link about %1 would. Chance alone gives as many in %2 of cases.")
                         .arg(fmt::number(f.a, 0), fmt::fraction_pct(f.b, f.b < 0.01 ? 1 : 0, false));
            return tr("The price went the way of the surprise after %1 of %2 reports.").arg(f.n).arg(f.m);
        case Kind::NoLink:
            *basis = std::isfinite(f.a) ? tr("Without any link about %1 would agree.").arg(fmt::number(f.a, 0))
                                        : tr("The price went the same way after all of them, so nothing can be told.");
            return tr("No clear link between surprise and direction: %1 of %2 reports agree.").arg(f.n).arg(f.m);
        case Kind::OneWay:
            *basis = tr("With every surprise on one side there is nothing to compare it with.");
            return (f.a > 0 ? tr("Every report beat the estimate. The price rose after %1 of %2.")
                            : tr("Every report missed the estimate. The price rose after %1 of %2."))
                .arg(f.n)
                .arg(f.m);
        case Kind::AfterBoth:
            *basis = tr("Beats: %1. Misses: %2.").arg(data_.beats).arg(data_.misses);
            return tr("Median move after a beat %1, after a miss %2.").arg(move(f.a), move(f.b));
        case Kind::AfterBeat:
            *basis = tr("Fewer than three misses are on file.");
            return tr("Median move after a beat: %1.").arg(move(f.a));
        case Kind::AfterMiss:
            *basis = tr("Fewer than three beats are on file.");
            return tr("Median move after a miss: %1.").arg(move(f.b));
        case Kind::Size:
            *basis = tr("Any other two trading days: %1. Medians.").arg(fmt::fraction_pct(f.b, 1, false));
            return tr("A report moves the price by %1 one way or the other, %2 times as much as other days.")
                .arg(fmt::fraction_pct(f.a, 1, false), fmt::number(f.a / f.b, 1));
    }
    return {};
}

void EquitySurprisePanel::render_readings() {
    using Kind = eq::SurpriseFact::Kind;
    QVector<ui::Insight> out;
    const QVector<eq::SurpriseFact> facts = eq::surprise_facts(data_);
    for (const eq::SurpriseFact& f : facts) {
        ui::Insight i;
        i.weight = f.weight;
        i.headline = sentence(f, &i.detail);
        if (f.kind == Kind::Size && f.a >= 3 * f.b)
            i.tone = ui::Insight::Tone::Caution;
        out.append(i);
    }
    readings_->set_insights(out);
    readings_->set_empty_text(data_.points.isEmpty()
                                  ? tr("The readings follow with the reports.")
                                  : tr("Fewer than eight reports: too few to tell a pattern from chance."));
}

void EquitySurprisePanel::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(e);
}

void EquitySurprisePanel::retranslate() {
    map_header_->set_title(tr("Does the price follow the surprise?"));
    readings_header_->set_title(tr("What stands out"));
    map_->setAccessibleName(tr("Surprise in the earnings against the move of the price"));
    readings_->setAccessibleName(tr("What stands out"));
    render();
}

} // namespace fincept::screens
