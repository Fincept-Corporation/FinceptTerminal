// src/screens/equity_research/EquityFairValuePanel.cpp
#include "screens/equity_research/EquityFairValuePanel.h"

#include "ui/charts/RangeRows.h"
#include "ui/formatting/FormatWidgets.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"
#include "ui/theme/ThemeManager.h"
#include "ui/widgets/InsightList.h"
#include "ui/widgets/PanelHeader.h"
#include "ui/widgets/ThemeHelpers.h"

#include <QEvent>
#include <QFontMetricsF>
#include <QFrame>
#include <QLabel>
#include <QPair>
#include <QStringList>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::screens {

namespace fmt = fincept::ui::formatting;
namespace eq = fincept::services::equity;
using RowKind = eq::FairValueRow::Kind;

namespace {

QString efv_sheet() {
    using namespace fincept::ui;
    return QStringLiteral("#efvRoot{background:transparent;}"
                          "QFrame#efvCard{background:%1;border:1px solid %2;}"
                          "QLabel{background:transparent;}"
                          "QLabel#efvNote{color:%3;font-size:%4px;}")
        .arg(colors::BG_SURFACE(), colors::BORDER_DIM(), colors::TEXT_TERTIARY(), fonts::px(-3));
}

QString efv_pct(double fraction) {
    return fmt::fraction_pct(fraction, 1, false);
}

/// Made from a price multiple of the peers or of the company's own past.
bool efv_from_multiple(RowKind kind) {
    return kind != RowKind::Model && kind != RowKind::Targets && kind != RowKind::YearRange;
}

bool efv_of_peers(RowKind kind) {
    return kind == RowKind::PeerEarnings || kind == RowKind::PeerForward || kind == RowKind::PeerEbitda ||
           kind == RowKind::PeerBook;
}

} // namespace

EquityFairValuePanel::EquityFairValuePanel(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("efvRoot"));
    setStyleSheet(efv_sheet()); // the only sheet, before any child exists

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    cards_ = new QBoxLayout(QBoxLayout::LeftToRight);
    cards_->setSpacing(6);
    root->addLayout(cards_);

    const auto card = [this](ui::PanelHeader** header, QVBoxLayout** inner) {
        auto* frame = new QFrame(this);
        frame->setObjectName(QStringLiteral("efvCard"));
        auto* v = new QVBoxLayout(frame);
        v->setContentsMargins(1, 1, 1, 1);
        v->setSpacing(0);
        *header = new ui::PanelHeader(QString(), frame);
        v->addWidget(*header);
        *inner = v;
        return frame;
    };

    QVBoxLayout* inner = nullptr;
    cards_->addWidget(card(&header_, &inner), 5);
    ranges_ = new ui::RangeRows(this);
    ranges_->set_scale(ui::RangeRows::Scale::Shared);
    ranges_->set_value_formatter([this](double v) { return price_text(v); });
    ranges_->setContentsMargins(2, 4, 2, 2);
    inner->addWidget(ranges_);
    note_ = new QLabel(this);
    note_->setObjectName(QStringLiteral("efvNote"));
    note_->setWordWrap(true);
    note_->setContentsMargins(12, 4, 12, 4);
    inner->addWidget(note_);
    left_out_ = new QLabel(this);
    left_out_->setObjectName(QStringLiteral("efvNote"));
    left_out_->setTextFormat(Qt::PlainText);
    left_out_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed); // one line, never a reason to be wider
    left_out_->setContentsMargins(12, 0, 12, 9);
    left_out_->installEventFilter(this);
    ranges_->installEventFilter(this);
    inner->addWidget(left_out_);
    inner->addStretch(1);

    cards_->addWidget(card(&readings_header_, &inner), 3);
    readings_ = new ui::InsightList(this);
    inner->addWidget(readings_);
    inner->addStretch(1);

    connect(&ui::ThemeManager::instance(), &ui::ThemeManager::appearance_settled, this, [this]() { render(); });
    fmt::on_format_changed(this, [this]() { render(); });
    retranslate();
}

void EquityFairValuePanel::set_inputs(const eq::FairValueInputs& in, const QString& model) {
    inputs_ = in;
    model_ = model;
    stale_ = true;
    refresh();
}

void EquityFairValuePanel::refresh() {
    if (!stale_ || !isVisible())
        return;
    stale_ = false;
    data_ = eq::fair_value_ranges(inputs_);
    render();
}

void EquityFairValuePanel::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    refresh();
}

QString EquityFairValuePanel::price_text(double v) const {
    return fmt::price_with_symbol(v, {inputs_.info.currency});
}

QString EquityFairValuePanel::label_of(RowKind kind) const {
    switch (kind) {
        case RowKind::Model:
            return tr("Model");
        case RowKind::PeerEarnings:
            return tr("Peers' P/E");
        case RowKind::PeerForward:
            return tr("Peers' forward P/E");
        case RowKind::PeerEbitda:
            return tr("Peers' EV/EBITDA");
        case RowKind::PeerBook:
            return tr("Peers' P/B");
        case RowKind::OwnEarnings:
            return tr("Own past P/E");
        case RowKind::OwnEbitda:
            return tr("Own past EV/EBITDA");
        case RowKind::OwnBook:
            return tr("Own past P/B");
        case RowKind::Targets:
            return tr("Analysts' targets");
        case RowKind::YearRange:
            return tr("Traded in 52 weeks");
    }
    return {};
}

QString EquityFairValuePanel::count_of(const eq::FairValueRow& row) const {
    if (row.n <= 0)
        return {};
    if (row.kind == RowKind::Model)
        return row.n > 1 ? tr("%1 cases").arg(row.n) : tr("1 case");
    if (row.kind == RowKind::Targets)
        return row.n > 1 ? tr("%1 analysts").arg(row.n) : tr("1 analyst");
    if (row.kind == RowKind::YearRange)
        return tr("%1 days").arg(row.n);
    return (efv_of_peers(row.kind) ? tr("%1 peers") : tr("%1 weeks")).arg(row.n);
}

QString EquityFairValuePanel::reason_of(const eq::FairValueGap& gap) const {
    using Reason = eq::FairValueGap::Reason;
    switch (gap.reason) {
        case Reason::NotOnFile:
            return gap.kind == RowKind::Model     ? tr("its inputs are not on file")
                   : gap.kind == RowKind::Targets ? tr("none on file")
                                                  : tr("not on file");
        case Reason::NoValue:
            return tr("no value above zero");
        case Reason::NoRate:
            return tr("no exchange rate yet");
        case Reason::Loss:
            return tr("the company earns nothing");
        case Reason::LossExpected:
            return tr("no earnings are expected");
        case Reason::NoEbitda:
            return tr("its EBITDA is not above zero");
        case Reason::NoBook:
            return tr("its book value is not above zero");
        case Reason::NoPeers:
            return tr("no peers on file");
        case Reason::FewPeers:
            return gap.n > 0 ? tr("peers with a figure: %1, needed: %2").arg(gap.n).arg(eq::kFairValueMinPeers)
                             : tr("no peers with a figure");
        case Reason::NoPast:
            return tr("no history on file");
        case Reason::ShortPast:
            return tr("weeks with a figure: %1, needed: %2").arg(gap.n).arg(eq::kFairValueMinWeeks);
        case Reason::OldClose:
            return tr("the last close does not fit the price");
        case Reason::AllDebt:
            return tr("the debt takes all of it");
    }
    return {};
}

void EquityFairValuePanel::render() {
    render_rows();
    render_notes();
    render_readings();
}

void EquityFairValuePanel::render_rows() {
    using Tone = ui::RangeRow::Tone;
    const bool any = !data_.rows.isEmpty();
    header_->set_badge(any ? tr("price now %1").arg(price_text(data_.price)) : QString());
    // The chart gives the names about a third of its width and leaves a muted text out that does not
    // fit whole: the longest form that does is handed over. The count is in the tooltip as well.
    const QFontMetricsF name_font(ui::chart_style::font(-2, QFont::DemiBold));
    const QFontMetricsF muted_font(ui::chart_style::font(-4));
    const qreal room = 0.36 * (ranges_->contentsRect().width() - 20) - 2;
    QVector<ui::RangeRow> rows;
    for (const eq::FairValueRow& x : std::as_const(data_.rows)) {
        ui::RangeRow r;
        r.label = label_of(x.kind);
        r.low = x.low;
        r.high = x.high;
        r.box_low = x.box_low;
        r.box_high = x.box_high;
        if (x.is_estimate()) {
            r.current = x.mid;
            r.tone = x.gap > 0 ? Tone::Up : x.gap < 0 ? Tone::Down : Tone::Neutral;
            r.value_text = fmt::fraction_pct(x.gap, 0);
            r.note = price_text(x.mid);
            r.details.append({x.kind == RowKind::Model     ? tr("Base case")
                              : x.kind == RowKind::Targets ? tr("Mean target")
                                                           : tr("At the median"),
                              price_text(x.mid)});
        }
        const QString count = count_of(x);
        QString what = x.kind == RowKind::Model ? model_ : QString();
        if (efv_from_multiple(x.kind)) {
            what = fmt::ratio(x.multiple, 1);
            r.details.append({efv_of_peers(x.kind) ? tr("Median of the peers") : tr("Median of its past"), what});
            r.details.append({tr("The company now"), fmt::ratio(x.own, 1)});
        }
        if (!count.isEmpty())
            r.details.append({tr("Made of"), count});
        const QString full = what.isEmpty() ? count : count.isEmpty() ? what : what + QStringLiteral(", ") + count;
        const qreal left = room - name_font.horizontalAdvance(r.label) - 6;
        r.sublabel = muted_font.horizontalAdvance(full) <= left ? full : what;
        rows.append(r);
    }
    ranges_->set_rows(rows);
    ranges_->set_axis_range(data_.axis_low, data_.axis_high);
    ranges_->set_reference(any ? data_.price : std::nan(""));
    ranges_->set_state(any ? ui::PaintedChart::Ready : ui::PaintedChart::Empty,
                       tr("The estimates follow when the profile and the statements are here."));
    // Rows a little further apart than the list needs, so that the bars can be told from the grid.
    const int shown = any ? std::max(2, static_cast<int>(rows.size())) : 5;
    ranges_->setFixedHeight(ui::metrics::height(30 * shown + 46));
}

void EquityFairValuePanel::render_notes() {
    QStringList note;
    if (!data_.rows.isEmpty()) {
        const auto any_of = [this](auto test) { return std::any_of(data_.rows.cbegin(), data_.rows.cend(), test); };
        note << tr("Dot: the middle one of each.") << tr("Line: lowest to highest.");
        if (any_of([](const eq::FairValueRow& r) { return std::isfinite(r.box_low); }))
            note << tr("Bar: the middle half.");
        note << tr("Dashed: the price now.");
        if (any_of([this](const eq::FairValueRow& r) { return r.mid > data_.axis_high; }))
            note << tr("A dot at the right edge lies beyond the axis.");
    }
    note_->setText(note.join(QLatin1Char(' ')));
    note_->setVisible(!note.isEmpty());

    // "Left out: Peers' P/E, Own past P/E (the company earns nothing); Analysts' targets (none on file)"
    QVector<QPair<QString, QStringList>> groups;
    for (const eq::FairValueGap& gap : std::as_const(data_.left_out)) {
        const QString reason = reason_of(gap);
        const auto same = std::find_if(groups.begin(), groups.end(),
                                       [&reason](const QPair<QString, QStringList>& g) { return g.first == reason; });
        if (same == groups.end())
            groups.append({reason, {label_of(gap.kind)}});
        else
            same->second.append(label_of(gap.kind));
    }
    QStringList parts;
    for (const auto& group : std::as_const(groups))
        parts << tr("%1 (%2)").arg(group.second.join(QStringLiteral(", ")), group.first);
    left_out_text_ = parts.isEmpty() ? QString() : tr("Left out: %1").arg(parts.join(QStringLiteral("; ")));
    left_out_->setVisible(!left_out_text_.isEmpty());
    note_->setContentsMargins(12, 4, 12, left_out_text_.isEmpty() ? 9 : 4);
    left_out_->setAccessibleDescription(left_out_text_);
    fit_left_out();
}

void EquityFairValuePanel::fit_left_out() {
    left_out_->ensurePolished(); // the font of the sheet
    const QString shown =
        left_out_->fontMetrics().elidedText(left_out_text_, Qt::ElideRight, left_out_->contentsRect().width());
    if (left_out_->text() != shown)
        left_out_->setText(shown);
    left_out_->setToolTip(shown == left_out_text_ ? QString() : left_out_text_);
}

bool EquityFairValuePanel::eventFilter(QObject* watched, QEvent* e) {
    if (e->type() == QEvent::Resize) {
        if (watched == ranges_)
            render_rows();
        else if (watched == left_out_)
            fit_left_out();
    }
    return QWidget::eventFilter(watched, e);
}

void EquityFairValuePanel::render_readings() {
    QVector<ui::Insight> readings;
    const QVector<eq::FairValueFact> facts = eq::fair_value_facts(data_);
    for (const eq::FairValueFact& f : facts) {
        using Fact = eq::FairValueFact::Kind;
        ui::Insight i;
        i.weight = f.weight;
        i.headline = sentence(f, &i.detail);
        if (f.kind == Fact::Middle)
            i.tone = f.b > 0.02    ? ui::Insight::Tone::Up
                     : f.b < -0.02 ? ui::Insight::Tone::Down
                                   : ui::Insight::Tone::Neutral;
        else if (f.kind == Fact::Apart)
            i.tone = ui::Insight::Tone::Caution;
        readings.append(i);
    }
    readings_->set_insights(readings);
    readings_->set_empty_text(data_.rows.isEmpty() ? tr("The readings follow with the estimates.")
                                                   : tr("Fewer than three estimates: too few to compare."));
}

QString EquityFairValuePanel::sentence(const eq::FairValueFact& f, QString* basis) const {
    using Fact = eq::FairValueFact::Kind;
    switch (f.kind) {
        case Fact::Middle:
            *basis =
                tr("Most rest on the same earnings, book value and price: several that agree are not several proofs.");
            return (f.b >= 0 ? tr("The middle of all estimates (%1) is %2, %3 above the price.")
                             : tr("The middle of all estimates (%1) is %2, %3 below the price."))
                .arg(fmt::number(f.n, 0), price_text(f.a), efv_pct(std::abs(f.b)));
        case Fact::Inside:
            *basis = tr("Ranges wholly above the price: %1. Wholly below it: %2.").arg(f.over).arg(f.under);
            return tr("The price lies inside %1 of %2 ranges.").arg(f.n).arg(f.m);
        case Fact::Apart:
        case Fact::Close:
            *basis = tr("Lowest: %1. Highest: %2.")
                         .arg(label_of(data_.rows.at(f.n).kind), label_of(data_.rows.at(f.m).kind));
            return (f.kind == Fact::Apart ? tr("The answer depends on the method: %1 to %2.")
                                          : tr("The methods lie close together: %1 to %2."))
                .arg(price_text(f.a), price_text(f.b));
        case Fact::Swing:
            *basis = tr("Its BEAR and BULL case against the BASE case.");
            return tr("The model moves by %1 to %2 with its assumptions.")
                .arg(fmt::fraction_pct(f.a, 0), fmt::fraction_pct(f.b, 0));
    }
    return {};
}

void EquityFairValuePanel::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    const auto way = width() < ui::metrics::width(1000) ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight;
    if (cards_->direction() != way)
        cards_->setDirection(way);
}

void EquityFairValuePanel::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(e);
}

void EquityFairValuePanel::retranslate() {
    header_->set_title(tr("What the share is worth, by every estimate on file"));
    readings_header_->set_title(tr("What stands out"));
    ranges_->set_headings(tr("Estimate"), tr("Price per share"), tr("To price"), tr("Middle"));
    ranges_->set_range_names(tr("Lowest to highest"), tr("Middle half"));
    ranges_->set_value_name(tr("Middle against the price"));
    ranges_->setAccessibleName(tr("Estimates of the value of a share against its price"));
    readings_->setAccessibleName(tr("What stands out"));
    render();
}

} // namespace fincept::screens
