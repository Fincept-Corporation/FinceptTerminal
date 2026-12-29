// src/screens/ai_quant_lab/ViewShiftView.cpp
#include "screens/ai_quant_lab/ViewShiftView.h"

#include "ui/charts/RangeRows.h"
#include "ui/formatting/FormatWidgets.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/widgets/InsightList.h"
#include "ui/widgets/ThemeHelpers.h"

#include <QBoxLayout>
#include <QEvent>
#include <QResizeEvent>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::screens {

namespace fmt = fincept::ui::formatting;
using services::quant::AssetShift;
using services::quant::ViewFact;

namespace {

constexpr int kVsvWide = 1000; // from here on the three parts stand side by side
constexpr int kVsvRows = 12;   // assets listed

QString vsv_pct(double fraction, int decimals = 1) {
    return fmt::fraction_pct(fraction, decimals, false);
}

QMap<QString, double> vsv_map(const QJsonValue& value) {
    QMap<QString, double> out;
    const QJsonObject o = value.toObject();
    for (auto it = o.constBegin(); it != o.constEnd(); ++it) {
        if (it->isDouble())
            out.insert(it.key(), it->toDouble());
    }
    return out;
}

} // namespace

ViewShiftView::ViewShiftView(QWidget* parent) : QWidget(parent) {
    parts_ = new QBoxLayout(QBoxLayout::TopToBottom, this);
    parts_->setContentsMargins(0, 0, 0, 0);
    parts_->setSpacing(10);
    readings_ = new ui::InsightList(this);
    parts_->addWidget(readings_, 1);
    returns_ = new ui::RangeRows(this);
    returns_->set_scale(ui::RangeRows::Scale::Shared);
    returns_->set_value_formatter([](double v) { return fmt::pct(v, 1, false); });
    parts_->addWidget(returns_, 1);
    weights_ = new ui::RangeRows(this);
    weights_->set_scale(ui::RangeRows::Scale::Shared);
    weights_->set_value_formatter([](double v) { return fmt::pct(v, 0, false); });
    parts_->addWidget(weights_, 1);
    fmt::on_format_changed(this, [this]() { render(); });
    retranslate();
}

void ViewShiftView::set_result(const QJsonObject& payload) {
    shift_ = services::quant::view_shift(
        vsv_map(payload.value(QStringLiteral("equilibrium_returns"))),
        vsv_map(payload.value(QStringLiteral("posterior_returns"))), vsv_map(payload.value(QStringLiteral("weights"))),
        vsv_map(payload.value(QStringLiteral("market_weights"))), vsv_map(payload.value(QStringLiteral("views"))),
        payload.value(QStringLiteral("views_incorporated")).toInt());
    render();
}

void ViewShiftView::render() {
    QVector<ui::RangeRow> returns;
    QVector<ui::RangeRow> weights;
    double most = 0;
    for (const AssetShift& a : std::as_const(shift_.assets)) {
        if (returns.size() >= kVsvRows)
            break;
        ui::RangeRow r;
        r.label = a.asset;
        r.low = 100 * std::min(a.prior, a.posterior);
        r.high = 100 * std::max(a.prior, a.posterior);
        r.current = 100 * a.posterior;
        r.tone = std::abs(a.shift()) < 0.0005 ? ui::RangeRow::Tone::Neutral
                 : a.shift() > 0              ? ui::RangeRow::Tone::Up
                                              : ui::RangeRow::Tone::Down;
        r.value_text = vsv_pct(a.posterior);
        r.note = fmt::pp(100 * a.shift(), 1);
        if (std::isfinite(a.view))
            r.details.append({tr("Your view"), vsv_pct(a.view)});
        returns.append(r);
        if (!std::isfinite(a.weight))
            continue;
        ui::RangeRow w;
        w.label = a.asset;
        w.box_low = 0;
        w.box_high = 100 * a.weight;
        w.current = 100 * a.market_weight;
        w.value_text = vsv_pct(a.weight, 0);
        if (std::isfinite(a.market_weight)) {
            w.note = fmt::pp(100 * (a.weight - a.market_weight), 0);
            w.details.append({tr("Before the views"), vsv_pct(a.market_weight, 0)});
        }
        most = std::max({most, w.box_high, std::isfinite(w.current) ? w.current : 0.0});
        weights.append(w);
    }
    returns_->set_rows(returns);
    weights_->set_axis_range(0, 1.04 * std::max(1.0, most));
    weights_->set_rows(weights);
    returns_->setVisible(!returns.isEmpty());
    weights_->setVisible(!weights.isEmpty());

    using Kind = ViewFact::Kind;
    QVector<ui::Insight> out;
    const QVector<ViewFact> facts = services::quant::view_facts(shift_);
    for (const ViewFact& f : facts) {
        ui::Insight i;
        i.weight = f.weight;
        i.headline = sentence(f, &i.detail);
        if (f.kind == Kind::Moved || f.kind == Kind::MovedUnasked || f.kind == Kind::Spilled) {
            const double up = f.kind == Kind::Spilled ? f.a : f.b - f.a;
            i.tone = up > 0 ? ui::Insight::Tone::Up : ui::Insight::Tone::Down;
        } else if (f.kind == Kind::NoView || f.kind == Kind::Narrower) {
            i.tone = ui::Insight::Tone::Caution;
        }
        out.append(i);
    }
    readings_->set_insights(out);
    readings_->set_empty_text(tr("The run did not report its returns before and after the views."));
}

QString ViewShiftView::sentence(const ViewFact& f, QString* basis) const {
    using Kind = ViewFact::Kind;
    const QString name = f.names.value(0);
    switch (f.kind) {
        case Kind::NoView:
            *basis = tr("A view counts from a confidence above zero.");
            return tr("The views changed nothing: these are the returns the market weights imply.");
        case Kind::Moved:
            *basis = tr("Expected return a year, the risk-free rate included.");
            return tr("The views move %1 most: from %2 to %3.").arg(name, vsv_pct(f.a), vsv_pct(f.b));
        case Kind::MovedUnasked:
            *basis = tr("What is said about one asset counts for those that move with it.");
            return tr("The views move %1 most, without a view on it: from %2 to %3.")
                .arg(name, vsv_pct(f.a), vsv_pct(f.b));
        case Kind::Spilled:
            *basis = tr("What is said about one asset counts for those that move with it.");
            return tr("Moved without a view on it: %1, %2.").arg(name, fmt::pp(100 * f.a, 1));
        case Kind::WeightGrew:
            *basis = tr("Against the weight the run started from.");
            return tr("%1 grows from %2 to %3 of the mix.").arg(name, vsv_pct(f.a, 0), vsv_pct(f.b, 0));
        case Kind::WeightShrank:
            *basis = tr("Against the weight the run started from.");
            return tr("%1 shrinks from %2 to %3 of the mix.").arg(name, vsv_pct(f.a, 0), vsv_pct(f.b, 0));
        case Kind::Narrower:
            *basis = tr("Before the views it was as wide as %1 of them.").arg(fmt::number(f.a, 1));
            return tr("The mix is as narrow as %1 equal holdings.").arg(fmt::number(f.b, 1));
        case Kind::LeftOut:
            *basis = tr("Weight below %1.").arg(vsv_pct(0.005));
            return tr("Left out of the mix: %1.").arg(f.names.mid(0, 6).join(QStringLiteral(", ")));
    }
    return {};
}

void ViewShiftView::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    parts_->setDirection(width() >= ui::metrics::width(kVsvWide) ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
}

void ViewShiftView::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(e);
}

void ViewShiftView::retranslate() {
    readings_->setAccessibleName(tr("What the views changed"));
    returns_->setAccessibleName(tr("Expected return of each asset before and after the views"));
    weights_->setAccessibleName(tr("Weight of each asset beside the one before the views"));
    returns_->set_headings(tr("Asset"), tr("Return before … after"), tr("After"), tr("Change"));
    returns_->set_range_names(tr("Before and after"), {});
    returns_->set_value_name(tr("After"));
    weights_->set_headings(tr("Asset"), tr("Weight, dot: before"), tr("Weight"), tr("Change"));
    weights_->set_value_name(tr("Weight"));
    render();
}

} // namespace fincept::screens
