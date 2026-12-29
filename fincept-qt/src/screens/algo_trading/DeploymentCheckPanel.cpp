#include "screens/algo_trading/DeploymentCheckPanel.h"

#include "ui/charts/FanChart.h"
#include "ui/charts/RangeRows.h"
#include "ui/formatting/DateFormat.h"
#include "ui/formatting/FormatWidgets.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/InsightList.h"
#include "ui/widgets/KpiStrip.h"
#include "ui/widgets/PanelHeader.h"
#include "ui/widgets/StatTile.h"
#include "ui/widgets/ThemeHelpers.h"

#include <QEvent>
#include <QFontMetrics>
#include <QFrame>
#include <QGridLayout>
#include <QResizeEvent>
#include <QScrollArea>
#include <QShowEvent>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::screens {

namespace fmt = fincept::ui::formatting;
namespace ck = fincept::services::algo::check;

namespace {

constexpr int kDchpWide = 640; // two cards in a row from this width on

QString dchp_sheet() {
    return QStringLiteral("#dchpRoot{background:%1;}#dchpCard{background:%2;border:1px solid %3;}"
                          "QScrollArea#dchpScroll{background:transparent;border:none;}"
                          "QWidget#dchpBody{background:transparent;}")
        .arg(ui::colors::BG_BASE(), ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM());
}

QString dchp_share(double fraction) {
    return fmt::pct(fraction * 100, 0, false);
}

QString dchp_bps(double bps) {
    return fmt::pct(bps / 100, 3); // the ticket and the cost model speak of percent
}

/// "25", "fewer than 1" of 100 cases.
QString dchp_cases(double luck) {
    return luck < 0.01 ? DeploymentCheckPanel::tr("fewer than 1") : fmt::number(std::round(luck * 100), 0);
}

} // namespace

DeploymentCheckPanel::DeploymentCheckPanel(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("dchpRoot"));
    setAttribute(Qt::WA_StyledBackground, true);
    setStyleSheet(dchp_sheet()); // the only sheet, before any child exists
    build();
    fmt::on_format_changed(this, [this]() { render(); });
    retranslate();
}

void DeploymentCheckPanel::build() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    // For content that asks for the height of all it holds: it scrolls inside its card.
    const auto scrolling = [this](QWidget* content) {
        auto* area = new QScrollArea(this);
        area->setObjectName(QStringLiteral("dchpScroll"));
        area->setWidgetResizable(true);
        area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        area->setWidget(content);
        content->setAutoFillBackground(false); // the colour of the card shows
        return area;
    };
    auto* body = new QWidget;
    body->setObjectName(QStringLiteral("dchpBody"));
    auto* column = new QVBoxLayout(body);
    column->setContentsMargins(4, 4, 4, 4);
    column->setSpacing(4);

    tiles_ = new ui::KpiStrip(body);
    for (const char* key : {"trades", "wins", "average", "slip"})
        tiles_->add_tile(QString::fromLatin1(key), QString())->set_compact(true);
    tiles_->set_min_tile_width(ui::metrics::width(128));
    column->addWidget(tiles_);
    grid_ = new QGridLayout;
    grid_->setSpacing(4);
    column->addLayout(grid_, 1);

    // Cards take their size from the grid alone: the detail pane is narrow and short.
    const auto card = [this, body](ui::PanelHeader** header, QWidget* content) {
        auto* frame = new QFrame(body);
        frame->setObjectName(QStringLiteral("dchpCard"));
        frame->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
        auto* v = new QVBoxLayout(frame);
        v->setContentsMargins(1, 1, 1, 1);
        v->setSpacing(0);
        *header = new ui::PanelHeader(QString(), frame);
        (*header)->setMinimumWidth(1);
        v->addWidget(*header);
        content->setMinimumSize(80, 80);
        v->addWidget(content, 1);
        cards_.append(frame);
    };

    cone_ = new ui::FanChart(this);
    cone_->set_value_formatter([](double v) { return fmt::pct(v, 0); });
    cone_->set_x_formatter([](double v) { return QString::number(std::llround(v)); });
    card(&cone_header_, cone_);

    readings_ = new ui::InsightList(this);
    card(&readings_header_, scrolling(readings_));

    measures_ = new ui::RangeRows(this);
    card(&measures_header_, scrolling(measures_));

    root->addWidget(scrolling(body));
    place_cards();
}

void DeploymentCheckPanel::place_cards() {
    const int columns = width() >= kDchpWide ? 2 : 1;
    if (columns == columns_)
        return;
    columns_ = columns;
    // cards_: 0 cone, 1 readings, 2 measures. In a narrow pane the words come first.
    static constexpr int kDchpTwo[3][3] = {{0, 0, 1}, {0, 1, 1}, {1, 0, 2}};
    static constexpr int kDchpOne[3][3] = {{1, 0, 1}, {0, 0, 1}, {2, 0, 1}};
    const auto& place = columns == 2 ? kDchpTwo : kDchpOne;
    const int line = QFontMetrics(ui::fonts::font()).height();
    for (int i = 0; i < 3; ++i) {
        const bool measures = i == (columns == 2 ? 1 : 2);
        const bool used = i < (columns == 2 ? 2 : 3);
        grid_->setRowMinimumHeight(i, !used ? 0 : measures ? line * 10 : line * 11);
        grid_->setRowStretch(i, !used ? 0 : measures ? 2 : 3);
        grid_->setColumnStretch(i, i < columns ? 1 : 0);
    }
    for (int i = 0; i < 3; ++i) {
        grid_->removeWidget(cards_.at(i));
        grid_->addWidget(cards_.at(i), place[i][0], place[i][1], 1, place[i][2]);
    }
}

void DeploymentCheckPanel::set_data(const DeploymentCheckData& data) {
    data_ = data;
    loading_ = false;
    refresh();
}

void DeploymentCheckPanel::set_loading() {
    data_ = {};
    loading_ = true;
    refresh();
}

void DeploymentCheckPanel::refresh() {
    stale_ = !isVisible(); // behind another tab: when it is opened
    if (stale_)
        return;
    check_ = loading_ ? ck::DeploymentCheck{} : ck::check_deployment(data_.input);
    render();
}

void DeploymentCheckPanel::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    if (stale_)
        refresh();
}

void DeploymentCheckPanel::render() {
    render_tiles();
    render_cone();
    render_measures();
    render_readings();
}

void DeploymentCheckPanel::render_tiles() {
    using Tone = ui::StatTile::Tone;
    const auto put = [this](const char* key, const QString& value, const QString& sub, Tone tone = Tone::Neutral) {
        ui::StatTile* t = tiles_->tile(QString::fromLatin1(key));
        t->set_value(value);
        t->set_sub_label(sub);
        t->set_tone(tone);
    };
    const QString none = fmt::placeholder();
    if (loading_) {
        for (int i = 0; i < tiles_->count(); ++i) {
            tiles_->tile(i)->set_value(none);
            tiles_->tile(i)->set_sub_label(QString());
            tiles_->tile(i)->set_tone(Tone::Neutral);
        }
        return;
    }
    // Warning = further from the backtest than luck explains; not a judgement of the direction.
    const auto tone = [this](const ck::Measure& m) {
        return m.known() && m.luck <= check_.limit ? Tone::Warning : Tone::Neutral;
    };
    const ck::BacktestRecord& b = data_.input.backtest;
    const int n = static_cast<int>(check_.trips.size());
    const auto tested = [](const QString& figure) { return tr("backtest %1").arg(figure); };
    put("trades", QString::number(n), b.trades > 0 ? tested(QString::number(b.trades)) : tr("no backtest"),
        tone(check_.pace));
    put("wins", n > 0 ? dchp_share(double(check_.wins) / n) : none,
        b.trades > 0 ? tested(dchp_share(double(b.wins) / b.trades)) : QString(), tone(check_.win_rate));
    put("average", fmt::pct(check_.average), std::isfinite(b.average) ? tested(fmt::pct(b.average)) : QString(),
        tone(check_.average_trade));
    if (data_.input.paper)
        put("slip", none, tr("paper fills"));
    else
        put("slip", dchp_bps(check_.slip.average),
            std::isfinite(data_.input.assumed_slippage) ? tr("assumed %1").arg(dchp_bps(data_.input.assumed_slippage))
                                                        : QString(),
            tone(check_.slippage_cost));
}

void DeploymentCheckPanel::render_cone() {
    const ck::BacktestRecord& b = data_.input.backtest;
    cone_->clear();
    QString why;
    if (loading_)
        why = tr("Loading fills…");
    else if (b.trades <= 0)
        why = tr("No saved backtest to compare with.");
    else if (!data_.input.same_instrument)
        why = tr("The backtest was on the underlying: results per trade do not compare.");
    else if (b.trades < ck::kEnoughTrades)
        why = tr("The backtest has too few trades to say what to expect.");
    else if (!std::isfinite(b.average) || !std::isfinite(b.sd))
        why = tr("The saved backtest does not hold its average trade. Run it once more to see this picture.");
    if (!why.isEmpty()) {
        cone_->set_state(ui::PaintedChart::Empty, why);
        return;
    }
    // At least twenty trades wide, so that the first ones do not fill the picture.
    const int n = std::max(static_cast<int>(check_.trips.size()), 20);
    QVector<double> x;
    QVector<double> middle;
    ui::FanBand wide{5, 95, {}, {}};
    ui::FanBand half{25, 75, {}, {}};
    for (int k = 0; k <= n; ++k) {
        const double spread = ck::cone_width(k, b);
        const double at = k * b.average;
        x.append(k);
        middle.append(at);
        wide.lower.append(at - 1.6448536 * spread);
        wide.upper.append(at + 1.6448536 * spread);
        half.lower.append(at - 0.6744898 * spread);
        half.upper.append(at + 0.6744898 * spread);
    }
    cone_->set_fan(x, {wide, half}, middle);
    QVector<double> path{0};
    for (const ck::ClosedTrade& t : std::as_const(check_.trips))
        path.append(path.last() + t.ret_pct);
    cone_->add_line(path, tr("this deployment"));
    cone_->set_state(ui::PaintedChart::Ready);
}

void DeploymentCheckPanel::render_measures() {
    using Tone = ui::RangeRow::Tone;
    QVector<ui::RangeRow> rows;
    const auto add = [&](const QString& label, const ck::Measure& m, double scale,
                         const ui::PaintedChart::Formatter& text) {
        if (!std::isfinite(m.now) || !std::isfinite(m.expected))
            return;
        ui::RangeRow r;
        r.id = r.label = label;
        if (m.known()) { // without a range a dot would have no place to stand
            r.mid = m.expected * scale;
            r.current = m.now * scale;
            r.low = r.box_low = m.low * scale;
            r.high = r.box_high = m.high * scale;
            r.tone = m.luck <= check_.limit ? Tone::Caution : Tone::Neutral;
            r.details = {{tr("By luck"), tr("%1 of 100 cases").arg(dchp_cases(m.luck))}};
        }
        r.format = text;
        r.value_text = text(m.now * scale);
        r.note = text(m.expected * scale);
        rows.append(r);
    };
    const ui::PaintedChart::Formatter whole = [](double v) { return fmt::pct(v, 0, false); };
    const ui::PaintedChart::Formatter result = [](double v) { return fmt::pct(v, 2); };
    const ui::PaintedChart::Formatter count = [](double v) { return fmt::number(v, 0); };
    const ui::PaintedChart::Formatter slip = [](double v) { return dchp_bps(v); };
    if (!loading_) {
        add(tr("Win rate"), check_.win_rate, 100, whole);
        add(tr("Average trade"), check_.average_trade, 1, result);
        add(tr("Trades in this time"), check_.pace, 1, count);
        add(tr("Slippage"), check_.slippage_cost, 1, slip);
    }
    measures_->set_rows(rows);
    measures_->set_state(rows.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready,
                         loading_ ? tr("Loading fills…") : tr("Nothing to compare yet."));
    const bool dated = data_.tested_from > 0 && data_.tested_to > data_.tested_from;
    measures_header_->set_badge(data_.tested_on.isEmpty() ? QString()
                                : dated                   ? tr("backtest: %1, %2 to %3")
                                              .arg(data_.tested_on,
                                                   fmt::date(data_.tested_from / 1'000, fmt::DateStyle::Short),
                                                   fmt::date(data_.tested_to / 1'000, fmt::DateStyle::Short))
                                        : tr("backtest: %1").arg(data_.tested_on));
}

QString DeploymentCheckPanel::sentence(const ck::CheckFact& f, QString* basis) const {
    using Kind = ck::CheckFact::Kind;
    const QString by_luck = tr("Luck alone does that in %1 of 100 cases.").arg(dchp_cases(f.luck));
    switch (f.kind) {
        case Kind::NoBacktest:
            *basis = tr("Run one in the builder and save the strategy.");
            return tr("This strategy has no saved backtest to compare with.");
        case Kind::TooFew:
            *basis = tr("Ten are needed; before that almost everything can be luck.");
            return tr("Too early to compare results; closed trades so far: %1.").arg(f.n);
        case Kind::InLine:
            *basis = tr("Measures compared: %1. One counts as unusual when luck does it in fewer than %2 of 100 cases.")
                         .arg(f.n)
                         .arg(fmt::quantity(check_.limit * 100, 1));
            return tr("In line with its backtest: nothing is further off than luck explains.");
        case Kind::WinsOff:
            *basis = by_luck;
            return (f.n > 0 ? tr("It wins more often than in the backtest: %1 instead of %2.")
                            : tr("It wins less often than in the backtest: %1 instead of %2."))
                .arg(dchp_share(f.a), dchp_share(f.b));
        case Kind::AverageOff:
            *basis = by_luck;
            return (f.n > 0 ? tr("The average trade is better than in the backtest: %1 instead of %2.")
                            : tr("The average trade is worse than in the backtest: %1 instead of %2."))
                .arg(fmt::pct(f.a), fmt::pct(f.b));
        case Kind::PaceOff:
            *basis = by_luck + QLatin1Char(' ') +
                     tr("Pauses count as time and trades come in bunches, so this is the weakest sign.");
            return (f.n > 0 ? tr("It trades more often than in the backtest: %1 closed trades instead of about %2.")
                            : tr("It trades less often than in the backtest: %1 closed trades instead of about %2."))
                .arg(fmt::number(f.a, 0), fmt::number(f.b, 0));
        case Kind::SlippageWorse:
            *basis = tr("Per fill, against the price at the signal. %1").arg(by_luck);
            return tr("Fills cost more than the backtest assumed: %1 instead of %2.").arg(dchp_bps(f.a), dchp_bps(f.b));
        case Kind::PaperFills:
            *basis = tr("Paper fills use the slippage the cost model assumes.");
            return tr("What fills really cost cannot be seen in paper trading.");
        case Kind::ThinBacktest:
            *basis = tr("Ten are needed. A longer period in the builder gives more.");
            return tr("The backtest is no yardstick for the average trade; closed trades in it: %1.").arg(f.n);
        case Kind::AverageMissing:
            *basis = tr("Run the backtest once more to compare results per trade.");
            return tr("The saved backtest does not hold its average trade.");
        case Kind::OtherInstrument:
            *basis = tr("Win rate and pace still compare.");
            return tr("The backtest was on the underlying, this trades a contract on it.");
    }
    return {};
}

void DeploymentCheckPanel::render_readings() {
    using Kind = ck::CheckFact::Kind;
    using Tone = ui::Insight::Tone;
    QVector<ui::Insight> out;
    for (const ck::CheckFact& f : std::as_const(check_.facts)) {
        ui::Insight i;
        i.weight = f.weight;
        i.headline = sentence(f, &i.detail);
        switch (f.kind) {
            case Kind::InLine:
                i.tone = Tone::Good;
                break;
            case Kind::WinsOff:
            case Kind::AverageOff:
            case Kind::PaceOff:
            case Kind::SlippageWorse:
                i.tone = Tone::Caution;
                break;
            case Kind::NoBacktest:
            case Kind::TooFew:
            case Kind::PaperFills:
            case Kind::ThinBacktest:
            case Kind::AverageMissing:
            case Kind::OtherInstrument:
                break;
        }
        out.append(i);
    }
    if (!loading_ && !data_.tested_on.isEmpty() && data_.tested_on != data_.runs_on && data_.input.same_instrument) {
        ui::Insight i;
        i.weight = 9.5;
        i.tone = Tone::Caution;
        i.headline = tr("The backtest was run on %1, this deployment runs on %2.").arg(data_.tested_on, data_.runs_on);
        i.detail = tr("Part of any difference comes from that.");
        out.append(i);
    }
    readings_->set_insights(out);
    readings_->set_empty_text(loading_ ? tr("Loading fills…") : tr("Nothing to compare yet."));
}

void DeploymentCheckPanel::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    place_cards();
}

void DeploymentCheckPanel::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(e);
}

void DeploymentCheckPanel::retranslate() {
    const auto tile = [this](const char* key, const QString& label, const QString& tip) {
        ui::StatTile* t = tiles_->tile(QString::fromLatin1(key));
        t->set_label(label);
        t->set_tooltip_text(tip);
    };
    tile("trades", tr("CLOSED TRADES"),
         tr("Positions opened and closed again; one closed in several fills counts once."));
    tile("wins", tr("WIN RATE"), tr("Closed trades with a profit after costs."));
    tile("average", tr("AVERAGE TRADE"), tr("Net result in percent of the entry value."));
    tile("slip", tr("SLIPPAGE PER FILL"), tr("Fill price against the price at the signal; positive = worse."));
    cone_header_->set_title(tr("Against its backtest"));
    readings_header_->set_title(tr("What stands out"));
    measures_header_->set_title(tr("What luck allows"));
    measures_->set_headings(tr("Measure"), tr("Luck allows (bar), now (dot)"), tr("Now"), tr("Backtest"));
    measures_->set_range_names(tr("Luck allows"), tr("19 of 20 lucky ones"));
    cone_->setAccessibleName(tr("Sum of the trade results against the range the backtest leads to expect"));
    readings_->setAccessibleName(tr("What stands out against the backtest"));
    measures_->setAccessibleName(tr("Measures of this deployment with the range luck allows"));
    render();
}

} // namespace fincept::screens
