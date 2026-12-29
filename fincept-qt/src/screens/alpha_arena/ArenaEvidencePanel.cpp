#include "screens/alpha_arena/ArenaEvidencePanel.h"

#include "ui/charts/RangeRows.h"
#include "ui/charts/TimeSeriesChart.h"
#include "ui/formatting/DateFormat.h"
#include "ui/formatting/FormatWidgets.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/InsightList.h"
#include "ui/widgets/KpiStrip.h"
#include "ui/widgets/PanelHeader.h"
#include "ui/widgets/StatTile.h"
#include "ui/widgets/ThemeHelpers.h"

#include <QDateTime>
#include <QEvent>
#include <QFontMetrics>
#include <QFrame>
#include <QGridLayout>
#include <QScrollArea>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::screens::alpha_arena {

namespace fmt = fincept::ui::formatting;
namespace ar = fincept::arena;

namespace {

QString aep_sheet() {
    return QStringLiteral("#aepRoot{background:%1;}#aepCard{background:%2;border:1px solid %3;}"
                          "QScrollArea#aepScroll{background:transparent;border:none;}"
                          "QWidget#aepBody{background:transparent;}")
        .arg(ui::colors::BG_BASE(), ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM());
}

/// How often luck does it. Never 0 % or 100 %: those are roundings.
QString aep_luck(double p) {
    if (!std::isfinite(p))
        return fmt::placeholder();
    if (p > 0.99)
        return QStringLiteral("> 99%");
    if (p < 0.01)
        return QStringLiteral("< 1%");
    return fmt::pct(p * 100, 0, false);
}

/// "1", "2.5": cases of 100.
QString aep_of_100(double p) {
    return fmt::quantity(p * 100, 1);
}

} // namespace

ArenaEvidencePanel::ArenaEvidencePanel(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("aepRoot"));
    setAttribute(Qt::WA_StyledBackground, true);
    setStyleSheet(aep_sheet()); // the only sheet, before any child exists
    build();
    fmt::on_format_changed(this, [this]() { render(); });
    retranslate();
}

void ArenaEvidencePanel::build() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    // For content that asks for the height of all it holds: it scrolls inside its card.
    const auto scrolling = [this](QWidget* content) {
        auto* area = new QScrollArea(this);
        area->setObjectName(QStringLiteral("aepScroll"));
        area->setWidgetResizable(true);
        area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        area->setWidget(content);
        content->setAutoFillBackground(false); // the colour of the card shows
        return area;
    };
    auto* body = new QWidget;
    body->setObjectName(QStringLiteral("aepBody"));
    auto* column = new QVBoxLayout(body);
    column->setContentsMargins(4, 4, 4, 4);
    column->setSpacing(4);

    tiles_ = new ui::KpiStrip(body);
    for (const char* key : {"holding", "ahead", "luck", "best", "fees"})
        tiles_->add_tile(QString::fromLatin1(key), QString())->set_compact(true);
    tiles_->set_min_tile_width(ui::metrics::width(128));
    column->addWidget(tiles_);

    auto* grid = new QGridLayout;
    grid->setSpacing(4);
    column->addLayout(grid, 1);
    const int row_height = QFontMetrics(ui::fonts::font()).height() * 12;
    for (int i = 0; i < 2; ++i) {
        grid->setRowMinimumHeight(i, row_height);
        grid->setRowStretch(i, i == 0 ? 3 : 2); // the curves and the text use height, a row per model does not
        grid->setColumnStretch(i, 1);
    }
    // Cards take their size from the grid alone; the panel sits beside the leaderboard and must not
    // push it aside.
    const auto card = [body, grid](int r, int c, ui::PanelHeader** header, QWidget* content) {
        auto* frame = new QFrame(body);
        frame->setObjectName(QStringLiteral("aepCard"));
        frame->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
        auto* v = new QVBoxLayout(frame);
        v->setContentsMargins(1, 1, 1, 1);
        v->setSpacing(0);
        *header = new ui::PanelHeader(QString(), frame);
        (*header)->setMinimumWidth(1);
        v->addWidget(*header);
        content->setMinimumSize(80, 80);
        v->addWidget(content, 1);
        grid->addWidget(frame, r, c);
    };

    lead_ = new ui::TimeSeriesChart(this);
    lead_->set_transparent_background(true);
    lead_->set_value_formatter(ui::TimeSeriesChart::Axis::Left, [](double v) { return fmt::pp(v, 1); });
    card(0, 0, &lead_header_, lead_);

    luck_ = new ui::RangeRows(this);
    luck_->set_scale(ui::RangeRows::Scale::Shared);
    luck_->set_reference(0);
    luck_->set_value_formatter([](double v) { return fmt::pp(v, 1); });
    connect(luck_, &ui::RangeRows::row_clicked, this, &ArenaEvidencePanel::model_clicked);
    card(1, 0, &luck_header_, scrolling(luck_));

    readings_ = new ui::InsightList(this);
    card(0, 1, &readings_header_, scrolling(readings_));

    fees_ = new ui::RangeRows(this);
    fees_->set_scale(ui::RangeRows::Scale::Shared);
    fees_->set_value_formatter([](double v) { return fmt::pct(v, 1, false); });
    connect(fees_, &ui::RangeRows::row_clicked, this, &ArenaEvidencePanel::model_clicked);
    card(1, 1, &fees_header_, scrolling(fees_));

    root->addWidget(scrolling(body));
}

void ArenaEvidencePanel::set_data(const ArenaEvidenceInput& in) {
    coins_ = in.coins;
    capital_ = in.capital;
    // Three missed rounds are a pause; the models' funding stood still then as well.
    holding_ = ar::holding_curve(in.rounds, in.coins, in.capital, in.costs, 3'000LL * std::max(1, in.cadence_seconds));
    rows_.clear();
    models_ = 0;
    for (const ar::ArenaTrack& t : in.tracks) {
        rows_.append(ar::against_holding(t, holding_, in.capital));
        models_ += std::isfinite(rows_.last().lead) ? 1 : 0;
    }
    std::stable_sort(rows_.begin(), rows_.end(), [](const ar::AgainstHolding& a, const ar::AgainstHolding& b) {
        const bool known = std::isfinite(a.lead);
        return known != std::isfinite(b.lead) ? known : known && a.lead > b.lead;
    });
    render();
}

void ArenaEvidencePanel::render() {
    render_tiles();
    render_lead();
    render_luck();
    render_fees();
    render_readings();
}

void ArenaEvidencePanel::render_tiles() {
    using Tone = ui::StatTile::Tone;
    const auto put = [this](const char* key, const QString& value, const QString& sub, Tone tone = Tone::Neutral) {
        ui::StatTile* t = tiles_->tile(QString::fromLatin1(key));
        t->set_value(value);
        t->set_sub_label(sub);
        t->set_tone(tone);
    };
    const auto signed_tone = [](double v) { return v > 0 ? Tone::Positive : v < 0 ? Tone::Negative : Tone::Neutral; };
    if (models_ == 0) {
        for (int i = 0; i < tiles_->count(); ++i) {
            tiles_->tile(i)->set_value(fmt::placeholder());
            tiles_->tile(i)->set_sub_label(QString());
            tiles_->tile(i)->set_tone(Tone::Neutral);
        }
        return;
    }
    const double hold = (holding_.equity.last() / capital_ - 1) * 100;
    put("holding", fmt::pct(hold), coins_.join(QStringLiteral(", ")), signed_tone(hold));
    const double limit = ar::luck_limit(models_);
    int ahead = 0;
    int proven = 0;
    bool judged = false;
    const ar::AgainstHolding* dear = nullptr;
    for (const ar::AgainstHolding& a : std::as_const(rows_)) {
        if (!std::isfinite(a.lead))
            continue;
        ahead += a.lead > 0 ? 1 : 0;
        judged = judged || std::isfinite(a.luck);
        proven += a.luck <= limit ? 1 : 0;
        if (!dear || a.fees > dear->fees)
            dear = &a;
    }
    put("ahead", tr("%1 of %2").arg(ahead).arg(models_), tr("of holding"));
    put("luck", judged ? tr("%1 of %2").arg(proven).arg(models_) : fmt::placeholder(),
        judged ? tr("luck < %1 in 100").arg(aep_of_100(limit)) : tr("too few rounds"));
    const ar::AgainstHolding& best = rows_.first();
    put("best", fmt::pp(best.lead, 1), best.name, signed_tone(best.lead));
    if (dear)
        put("fees", fmt::pct(dear->fees, 1, false), dear->name);
}

void ArenaEvidencePanel::render_lead() {
    lead_->clear();
    for (const ar::AgainstHolding& a : std::as_const(rows_)) {
        if (a.lead_curve.size() < 2)
            continue;
        QVector<double> x;
        x.reserve(a.ts.size());
        for (const qint64 t : a.ts)
            x.append(double(t));
        const QColor own(a.color_hex);
        lead_->add_series({.name = a.name,
                           .xs = x,
                           .ys = a.lead_curve,
                           .color = own.isValid() ? ui::ChartColorRole::Custom : ui::ChartColorRole::Auto,
                           .custom_color = own});
    }
    if (lead_->series_ids().isEmpty()) {
        lead_->set_state(ui::ChartState::Empty, holding_.coins.isEmpty()
                                                    ? tr("Needs a round with a price for every coin.")
                                                    : tr("Needs two settled rounds."));
        return;
    }
    lead_->add_hline(0, tr("holding the coins"), ui::ChartColorRole::Text);
    lead_->set_state(ui::ChartState::Ready);
}

void ArenaEvidencePanel::render_luck() {
    using Tone = ui::RangeRow::Tone;
    const double limit = ar::luck_limit(models_);
    QVector<ui::RangeRow> rows;
    for (const ar::AgainstHolding& a : std::as_const(rows_)) {
        if (!std::isfinite(a.lead))
            continue;
        ui::RangeRow r;
        r.id = a.id;
        r.label = a.name;
        r.current = a.lead;
        if (std::isfinite(a.error)) {
            r.low = r.box_low = a.lead - 2 * a.error;
            r.high = r.box_high = a.lead + 2 * a.error;
        }
        r.tone = a.luck <= limit ? Tone::Accent : 1 - a.luck <= limit ? Tone::Caution : Tone::Neutral;
        r.value_text = fmt::pp(a.lead, 1);
        r.note = aep_luck(a.luck);
        r.details = {{tr("Result"), fmt::pct(a.result)},
                     {tr("Holding, same rounds"), fmt::pct(a.holding)},
                     {tr("Rounds"), QString::number(a.rounds)}};
        if (std::isfinite(a.sharpe_error))
            r.details.append(
                {tr("Sharpe per round"), tr("%1 ± %2").arg(fmt::number(a.sharpe, 3), fmt::number(a.sharpe_error, 3))});
        rows.append(r);
    }
    luck_->set_rows(rows);
    luck_->set_state(rows.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready, tr("No settled round yet."));
}

void ArenaEvidencePanel::render_fees() {
    QVector<ui::RangeRow> rows;
    QVector<ar::AgainstHolding> by_fees = rows_;
    std::stable_sort(by_fees.begin(), by_fees.end(),
                     [](const ar::AgainstHolding& a, const ar::AgainstHolding& b) { return a.fees > b.fees; });
    double most = 0;
    for (const ar::AgainstHolding& a : std::as_const(by_fees)) {
        ui::RangeRow r;
        r.id = a.id;
        r.label = a.name;
        r.low = r.box_low = 0;
        r.high = r.box_high = a.fees;
        r.value_text = fmt::pct(a.fees, 2, false);
        r.note = fmt::ratio(a.turnover, 1);
        r.details = {{tr("Orders filled"), QString::number(a.orders)}};
        rows.append(r);
        most = std::max(most, a.fees);
    }
    fees_->set_rows(rows);
    fees_->set_axis_range(0, most > 0 ? most * 1.05 : 1);
    fees_->set_state(rows.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready, tr("No models yet."));
}

QString ArenaEvidencePanel::sentence(const ar::ArenaFact& f, QString* basis) const {
    using Kind = ar::ArenaFact::Kind;
    const QString limit = aep_of_100(ar::luck_limit(f.m));
    const QString bar =
        f.m > 1 ? tr("With %1 models one looks good by luck, so it counts from below %2 in 100 on.").arg(f.m).arg(limit)
                : tr("It counts from below %1 in 100 on.").arg(limit);
    const QString cases = f.b < 0.01 ? tr("fewer than 1") : fmt::number(std::round(f.b * 100), 0);
    switch (f.kind) {
        case Kind::TooEarly:
            *basis = tr("Rounds so far: %1; a judgement needs 20.").arg(f.n);
            return tr("Too early to tell skill from luck.");
        case Kind::Ahead:
            *basis = tr("Holding: equal parts of %1, bought in the first round with the same fee and slippage, funding "
                        "included.")
                         .arg(coins_.join(QStringLiteral(", ")));
            return tr("Ahead of simply holding the coins: %1 of %2 models.").arg(f.n).arg(f.m);
        case Kind::BeyondLuck:
            *basis = bar;
            return tr("%1 is ahead by more than luck explains: luck alone would do it in %2 of 100 cases.")
                .arg(f.name, cases);
        case Kind::NoneBeyond:
            *basis = bar;
            return tr("No model is ahead by more than luck explains. Closest: %1, luck alone would do it in %2 of 100 "
                      "cases.")
                .arg(f.name, cases);
        case Kind::WorseForSure:
            return tr("%1 does worse than holding, and not by bad luck: %2.").arg(f.name, fmt::pp(f.a, 1));
        case Kind::FeesHeavy:
            *basis = tr("Its orders add up to %1 times the capital; slippage comes on top.").arg(fmt::number(f.b, 0));
            return tr("%1 has paid %2 of its capital in fees.").arg(f.name, fmt::pct(f.a, 1, false));
        case Kind::MostlyMarket:
            *basis = tr("Per 1% move of the coins it moves %1.").arg(fmt::pct(f.a));
            return tr("The result of %1 is mostly the market's: the coins explain %2 of its movement.")
                .arg(f.name, fmt::pct(f.b * 100, 0, false));
    }
    return {};
}

void ArenaEvidencePanel::render_readings() {
    using Kind = ar::ArenaFact::Kind;
    using Tone = ui::Insight::Tone;
    QVector<ui::Insight> out;
    const QVector<ar::ArenaFact> facts = ar::arena_facts(rows_);
    for (const ar::ArenaFact& f : facts) {
        ui::Insight i;
        i.weight = f.weight;
        i.headline = sentence(f, &i.detail);
        i.tone = f.kind == Kind::BeyondLuck                                ? Tone::Good
                 : f.kind == Kind::WorseForSure                            ? Tone::Bad
                 : f.kind == Kind::NoneBeyond || f.kind == Kind::FeesHeavy ? Tone::Caution
                                                                           : Tone::Neutral;
        out.append(i);
    }
    readings_->set_insights(out);
    readings_->set_empty_text(tr("The readings follow after the first settled round."));
}

void ArenaEvidencePanel::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(e);
}

void ArenaEvidencePanel::retranslate() {
    const auto tile = [this](const char* key, const QString& label, const QString& tip) {
        ui::StatTile* t = tiles_->tile(QString::fromLatin1(key));
        t->set_label(label);
        t->set_tooltip_text(tip);
    };
    tile("holding", tr("HOLDING THE COINS"),
         tr("Equal parts of the competition's coins for the whole capital, bought in the first round and left alone: "
            "the same "
            "fee, slippage and funding as the models, no leverage."));
    tile("ahead", tr("MODELS AHEAD"), tr("Models whose result is better than holding over the same rounds."));
    tile("luck", tr("BEYOND LUCK"),
         tr("Models whose lead luck alone would hardly ever produce, given the ups and downs of their rounds."));
    tile("best", tr("BEST LEAD"), tr("In percentage points of the starting capital."));
    tile("fees", tr("HIGHEST FEES"), tr("Fees paid, in percent of the starting capital."));
    lead_header_->set_title(tr("Lead over holding"));
    luck_header_->set_title(tr("Lead, or luck?"));
    readings_header_->set_title(tr("What stands out"));
    fees_header_->set_title(tr("What the trading cost"));
    lead_->setAccessibleName(tr("Lead of each model over holding the coins, in percentage points"));
    luck_->setAccessibleName(tr("Lead of each model with its margin of error"));
    readings_->setAccessibleName(tr("What stands out in this competition"));
    fees_->setAccessibleName(tr("Fees and turnover of each model"));
    luck_->set_headings(tr("Model"), tr("Lead and margin"), tr("Lead"), tr("By luck"));
    luck_->set_range_names(tr("Margin, two errors"), tr("Margin, two errors"));
    fees_->set_headings(tr("Model"), tr("Fees, of capital"), tr("Fees"), tr("Turnover"));
    fees_->set_range_names(tr("Fees"), tr("Fees"));
    render();
}

} // namespace fincept::screens::alpha_arena
