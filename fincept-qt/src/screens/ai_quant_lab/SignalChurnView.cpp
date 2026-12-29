// src/screens/ai_quant_lab/SignalChurnView.cpp
#include "screens/ai_quant_lab/SignalChurnView.h"

#include "ui/charts/MatrixHeatmap.h"
#include "ui/charts/RangeRows.h"
#include "ui/formatting/DateFormat.h"
#include "ui/formatting/FormatWidgets.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/widgets/InsightList.h"
#include "ui/widgets/ThemeHelpers.h"

#include <QBoxLayout>
#include <QEvent>
#include <QJsonArray>
#include <QResizeEvent>
#include <QTimeZone>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::screens {

namespace fmt = fincept::ui::formatting;
using services::quant::ChurnFact;
using services::quant::GroupAfter;
using services::quant::NameHistory;

namespace {

constexpr int kScvWide = 1000; // from here on the map stands beside the rest
constexpr int kScvNames = 16;  // rows of the map
constexpr int kScvDates = 60;  // its columns: about three months
constexpr int kScvListed = 6;  // names a sentence holds

QString scv_pct(double fraction, int decimals = 0) {
    return fmt::fraction_pct(fraction, decimals, false);
}

/// "A, B, C and 4 more" without a plural.
QString scv_names(const QStringList& names) {
    const QString some = names.mid(0, kScvListed).join(QStringLiteral(", "));
    const int more = static_cast<int>(names.size()) - kScvListed;
    return more > 0 ? SignalChurnView::tr("%1 (+%2)").arg(some).arg(more) : some;
}

} // namespace

SignalChurnView::SignalChurnView(QWidget* parent) : QWidget(parent) {
    halves_ = new QBoxLayout(QBoxLayout::TopToBottom, this);
    halves_->setContentsMargins(0, 0, 0, 0);
    halves_->setSpacing(8);
    auto* left = new QVBoxLayout;
    left->setSpacing(6);
    halves_->addLayout(left, 5);
    readings_ = new ui::InsightList(this);
    left->addWidget(readings_);
    after_ = new ui::RangeRows(this);
    after_->set_scale(ui::RangeRows::Scale::Shared);
    after_->set_axis_range(0, 100);
    after_->set_value_formatter([](double v) { return fmt::pct(v, 0, false); });
    left->addWidget(after_);
    left->addStretch(1);
    map_ = new ui::MatrixHeatmap(this);
    map_->set_sequential_scale(0, 1); // faint = last of the day, strong = first
    map_->set_show_values(false);
    map_->set_min_cell_size(6);
    map_->set_value_formatter([this](double v) {
        const int n = churn_.names;
        return tr("place %1 of %2").arg(1 + std::lround((1 - v) * (n - 1))).arg(n);
    });
    halves_->addWidget(map_, 6);
    fmt::on_format_changed(this, [this]() { render(); });
    retranslate();
}

void SignalChurnView::set_result(const QJsonObject& payload) {
    const QJsonArray rows = payload.value(QStringLiteral("predictions")).toArray();
    QVector<services::quant::SignalScore> scores;
    scores.reserve(rows.size());
    for (const QJsonValue& v : rows) {
        const QJsonObject o = v.toObject();
        scores.append({QDate::fromString(o.value(QStringLiteral("date")).toString().left(10), Qt::ISODate),
                       o.value(QStringLiteral("instrument")).toString().toUpper(),
                       o.value(QStringLiteral("score")).toDouble(services::quant::kNoChurn)});
    }
    // The script sends the last rows only: the first date may then be cut in two.
    const bool cut = payload.value(QStringLiteral("prediction_count")).toInt() > rows.size();
    churn_ = services::quant::signal_churn(scores, cut);
    render();
}

void SignalChurnView::render() {
    render_readings();
    render_after();
    render_map();
    after_->setVisible(churn_.valid());
    map_->setVisible(churn_.valid());
    const int rows = std::min(static_cast<int>(churn_.history.size()), kScvNames);
    map_->setMinimumHeight(ui::metrics::height(84 + 17 * rows));
}

void SignalChurnView::render_after() {
    QVector<ui::RangeRow> rows;
    for (const GroupAfter& g : std::as_const(churn_.after)) {
        ui::RangeRow r;
        r.label = QString::number(g.days);
        r.box_low = 0;
        r.box_high = 100 * g.kept;
        r.current = 100 * churn_.by_chance;
        r.value_text = scv_pct(g.kept);
        r.note = scv_pct(g.yearly_cost, 1);
        r.details.append({tr("By chance"), scv_pct(churn_.by_chance)});
        r.details.append({tr("Pairs of days compared"), QString::number(g.samples)});
        rows.append(r);
    }
    after_->set_rows(rows);
}

void SignalChurnView::render_map() {
    const int dates = static_cast<int>(churn_.dates.size());
    const int first = std::max(0, dates - kScvDates);
    QStringList columns;
    for (int d = first; d < dates; ++d) {
        const qint64 secs = QDateTime(churn_.dates.at(d), QTime(0, 0), QTimeZone::UTC).toSecsSinceEpoch();
        columns.append(fmt::axis_label_daily(secs, qint64{30} * 86'400));
    }
    QStringList names;
    QVector<QVector<double>> places;
    for (const NameHistory& h : std::as_const(churn_.history)) {
        if (names.size() >= kScvNames)
            break;
        names.append(h.name);
        places.append(h.place.mid(first));
    }
    map_->set_matrix(names, columns, places);
}

QString SignalChurnView::sentence(const ChurnFact& f, QString* basis) const {
    using Kind = ChurnFact::Kind;
    const int top = churn_.top;
    switch (f.kind) {
        case Kind::Keeps:
            *basis = tr("On %1 days. Chance alone would keep %2; a name stays %3 days on average.")
                         .arg(QString::number(churn_.dates.size()), scv_pct(f.b), fmt::number(f.c, 1));
            return tr("From one day to the next %1 of the top %2 stay.").arg(scv_pct(f.a)).arg(top);
        case Kind::Lottery:
            *basis = tr("On %1 days. Chance alone keeps %2: the ranking starts anew every day.")
                         .arg(QString::number(churn_.dates.size()), scv_pct(f.b));
            return tr("The top %1 change like a lottery: %2 stay to the next day.").arg(top).arg(scv_pct(f.a));
        case Kind::Unclear:
            *basis = tr("On %1 days: too few to tell the ranking from a lottery, which keeps %2.")
                         .arg(QString::number(churn_.dates.size()), scv_pct(f.b));
            return tr("From one day to the next %1 of the top %2 stay.").arg(scv_pct(f.a)).arg(top);
        case Kind::Frozen:
            *basis = tr("On %1 days: one list for nearly all of them.").arg(churn_.dates.size());
            return tr("The ranking hardly moves: %1 of the top %2 stay to the next day.").arg(scv_pct(f.a)).arg(top);
        case Kind::Costs:
            *basis = tr("Assumes %1 for each purchase and sale, all names in equal parts.")
                         .arg(scv_pct(services::quant::kTradeCost, 2));
            return std::isfinite(f.b)
                       ? tr("Traded every day the top %1 cost %2 a year, every %3 days %4.")
                             .arg(QString::number(top), scv_pct(f.a, 1), fmt::number(f.c, 0), scv_pct(f.b, 1))
                       : tr("Traded every day the top %1 cost %2 a year.").arg(QString::number(top), scv_pct(f.a, 1));
        case Kind::Entered:
            *basis = tr("Out: %1.").arg(scv_names(f.more));
            return tr("New in the top %1 on the last day: %2.").arg(QString::number(top), scv_names(f.names));
        case Kind::Regulars:
            *basis = tr("On nine of ten days or more, out of %1.").arg(f.n);
            return tr("Almost always in the top %1: %2.").arg(QString::number(top), scv_names(f.names));
        case Kind::NoOrder:
            *basis = tr("They hold no order and are left out.");
            return tr("Days on which every name has the same score: %1.").arg(f.n);
    }
    return {};
}

void SignalChurnView::render_readings() {
    using Kind = ChurnFact::Kind;
    QVector<ui::Insight> out;
    const QVector<ChurnFact> facts = services::quant::churn_facts(churn_);
    for (const ChurnFact& f : facts) {
        ui::Insight i;
        i.weight = f.weight;
        i.headline = sentence(f, &i.detail);
        if (f.kind == Kind::Lottery || f.kind == Kind::Frozen || f.kind == Kind::NoOrder)
            i.tone = ui::Insight::Tone::Caution;
        out.append(i);
    }
    readings_->set_insights(out);
    readings_->set_empty_text(
        tr("Needs scores of three names on three days: choose a longer window or more instruments."));
}

void SignalChurnView::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    halves_->setDirection(width() >= ui::metrics::width(kScvWide) ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
}

void SignalChurnView::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(e);
}

void SignalChurnView::retranslate() {
    readings_->setAccessibleName(tr("How much the signal churns"));
    after_->setAccessibleName(
        tr("Share of the top group left after some days, and the cost of trading it at that pace"));
    map_->setAccessibleName(tr("Place of each name on each day"));
    after_->set_headings(tr("After days"), tr("Still in the top group, dot: by chance"), tr("Kept"), tr("Cost a year"));
    after_->set_value_name(tr("Kept"));
    render();
}

} // namespace fincept::screens
