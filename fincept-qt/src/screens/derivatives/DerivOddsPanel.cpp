#include "screens/derivatives/DerivOddsPanel.h"

#include "screens/derivatives/DerivDensityChart.h"
#include "ui/charts/RangeRows.h"
#include "ui/formatting/DateFormat.h"
#include "ui/formatting/FormatWidgets.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/InsightList.h"
#include "ui/widgets/KpiStrip.h"
#include "ui/widgets/PanelHeader.h"
#include "ui/widgets/StatTile.h"

#include <QDoubleSpinBox>
#include <QEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::screens::deriv {

namespace fmt = fincept::ui::formatting;
namespace im = fincept::services::options::implied;
namespace mk = fincept::services::options::market;
namespace colors = fincept::ui::colors;

namespace {

constexpr double kDopRoughFit = 0.03; // volatility error from which a fit is no longer the market's smile

QString dop_sheet() {
    return QStringLiteral("#dopCard{background:%1;border:1px solid %2;}"
                          "QScrollArea#dopScroll{background:transparent;border:none;}"
                          "QWidget#dopBody{background:transparent;}"
                          "QLabel#dopLabel{color:%3;background:transparent;font-size:%4px;}"
                          "QLabel#dopNote{color:%5;background:transparent;font-size:%4px;padding:2px 12px 8px 12px;}")
        .arg(colors::BG_SURFACE(), colors::BORDER_DIM(), colors::TEXT_SECONDARY(), ui::fonts::px(-3),
             colors::TEXT_TERTIARY());
}

QString dop_chance(double v) {
    return fmt::fraction_pct(v, 1, false);
}

QString dop_times(double v) {
    return std::isfinite(v) ? fmt::number(v, 1) + QStringLiteral("x") : fmt::placeholder();
}

} // namespace

DerivOddsPanel::DerivOddsPanel(QWidget* parent) : QWidget(parent) {
    setStyleSheet(dop_sheet()); // the only sheet, before any child exists

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(4);
    tiles_ = new ui::KpiStrip(this);
    tiles_->set_min_tile_width(170);
    for (const char* key : {"half", "most", "below", "falls", "rises"})
        tiles_->add_tile(QString::fromLatin1(key), QString());
    root->addWidget(tiles_);

    auto* row = new QHBoxLayout;
    row->setSpacing(4);
    root->addLayout(row, 1);
    const auto card = [this](ui::PanelHeader** header, QVBoxLayout** inner) {
        auto* frame = new QFrame(this);
        frame->setObjectName(QStringLiteral("dopCard"));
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
        area->setObjectName(QStringLiteral("dopScroll"));
        area->setWidgetResizable(true);
        area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        content->setObjectName(QStringLiteral("dopBody"));
        area->setWidget(content);
        return area;
    };

    QVBoxLayout* inner = nullptr;
    row->addWidget(card(&curve_header_, &inner), 5);
    level_label_ = new QLabel(curve_header_);
    level_label_->setObjectName(QStringLiteral("dopLabel"));
    curve_header_->add_control(level_label_);
    level_edit_ = new QDoubleSpinBox(curve_header_);
    level_edit_->setRange(0, 1e8);
    level_edit_->setSpecialValueText(QStringLiteral("\u2014")); // no price yet
    level_edit_->setGroupSeparatorShown(true);
    level_label_->setBuddy(level_edit_);
    curve_header_->add_control(level_edit_);
    connect(level_edit_, &QDoubleSpinBox::valueChanged, this, &DerivOddsPanel::set_level);
    curve_ = new DerivDensityChart(this);
    curve_->set_value_formatter([this](double v) { return price_text(v); });
    connect(curve_, &DerivDensityChart::level_picked, this, &DerivOddsPanel::set_level);
    inner->addWidget(curve_, 1);
    note_ = new QLabel(this);
    note_->setObjectName(QStringLiteral("dopNote"));
    note_->setTextFormat(Qt::PlainText);
    note_->setWordWrap(true);
    inner->addWidget(note_);

    auto* side = new QVBoxLayout;
    side->setSpacing(4);
    row->addLayout(side, 4);
    side->addWidget(card(&expiries_header_, &inner), 3);
    rows_ = new ui::RangeRows;
    rows_->set_scale(ui::RangeRows::Scale::Shared);
    rows_->set_value_formatter([this](double v) { return price_text(v); });
    inner->addWidget(scroller(this, rows_), 1);
    connect(rows_, &ui::RangeRows::row_clicked, this, [this](const QString& id) {
        const int picked = id.toInt();
        if (picked == index_)
            return;
        set_expiry(picked);
        emit expiry_selected(picked);
    });
    side->addWidget(card(&readings_header_, &inner), 2);
    auto* body = new QWidget;
    auto* lines = new QVBoxLayout(body);
    lines->setContentsMargins(0, 2, 0, 2);
    readings_ = new ui::InsightList(body);
    lines->addWidget(readings_);
    lines->addStretch(1);
    inner->addWidget(scroller(this, body), 1);

    fmt::on_format_changed(this, [this]() { refresh(false); });
    retranslate();
}

// ── Data in ──────────────────────────────────────────────────────────────────

void DerivOddsPanel::set_chain(const mk::FreeChain& chain) {
    const bool other = chain.symbol != chain_.symbol;
    chain_ = chain;
    decimals_ = chain.spot >= 200 ? 0 : chain.spot >= 20 ? 1 : 2;
    if (other || !std::isfinite(level_)) {
        const double unit = std::pow(10.0, decimals_);
        level_ = std::isfinite(chain.spot) ? std::round(chain.spot * unit) / unit : im::kNoChance;
    }
    index_ = std::clamp(index_, 0, std::max(0, static_cast<int>(chain.expiries.size()) - 1));
    refresh(true);
}

void DerivOddsPanel::set_expiry(int index) {
    if (index == index_)
        return;
    index_ = index;
    refresh(false);
}

void DerivOddsPanel::set_level(double price) {
    const double unit = std::pow(10.0, decimals_);
    const double rounded = std::isfinite(price) && price > 0 ? std::round(price * unit) / unit : im::kNoChance;
    if (rounded == level_)
        return;
    level_ = rounded;
    refresh(false);
}

// ── Working out and drawing ──────────────────────────────────────────────────

void DerivOddsPanel::refresh(bool chain_changed) {
    stale_ = stale_ || chain_changed;
    dirty_ = true;
    if (!isVisible())
        return;
    if (std::exchange(stale_, false))
        work_out();
    dirty_ = false;
    render();
}

void DerivOddsPanel::work_out() {
    expiries_.clear();
    expiries_.reserve(chain_.expiries.size());
    for (const mk::FreeExpiry& x : std::as_const(chain_.expiries)) {
        Expiry e;
        e.date = x.date;
        e.days = x.days;
        e.slice = im::Slice{x.svi.params, x.forward, x.years, x.k_lo, x.k_hi};
        e.problem = !x.svi.ok                          ? Problem::NoFit
                    : !(x.svi.rmse_vol < kDopRoughFit) ? Problem::RoughFit
                    : !x.butterfly.ok                  ? Problem::Contradicts
                    : !e.slice.usable()                ? Problem::OneSided
                                                       : Problem::None;
        e.at = x.forward * std::exp(x.butterfly.worst_k);
        if (e.problem == Problem::None)
            e.outlook = im::outlook(e.slice);
        if (e.outlook.below_strikes + e.outlook.above_strikes > 0.5)
            e.problem = Problem::FewStrikes;
        expiries_.append(e);
    }
}

const DerivOddsPanel::Expiry* DerivOddsPanel::current() const {
    if (index_ < 0 || index_ >= expiries_.size() || expiries_.at(index_).problem != Problem::None)
        return nullptr;
    return &expiries_.at(index_);
}

QString DerivOddsPanel::price_text(double v) const {
    return fmt::number(v, decimals_);
}

QString DerivOddsPanel::problem_text(const Expiry& x) const {
    switch (x.problem) {
        case Problem::NoFit:
            return tr("Too few clean quotes for a smile of this expiry.");
        case Problem::RoughFit:
            return tr("The quotes of this expiry follow no smooth smile, so they give no reliable chances.");
        case Problem::Contradicts:
            return tr("The quotes of this expiry contradict each other near %1: they would give a negative chance.")
                .arg(price_text(x.at));
        case Problem::OneSided:
            return tr("The quoted strikes of this expiry do not reach both sides of the price.");
        case Problem::FewStrikes:
            return tr("The quoted strikes of this expiry, %1 to %2, hold less than half of the chance.")
                .arg(price_text(x.slice.lowest()), price_text(x.slice.highest()));
        case Problem::None:
            break;
    }
    return {};
}

void DerivOddsPanel::render() {
    const Expiry* x = current();
    const bool listed = index_ >= 0 && index_ < expiries_.size();
    {
        const QSignalBlocker quiet(level_edit_);
        level_edit_->setDecimals(decimals_);
        const double step = std::pow(10.0, std::floor(std::log10(std::max(1.0, chain_.spot) * 0.02)));
        level_edit_->setSingleStep(std::max(step, std::pow(10.0, -decimals_)));
        level_edit_->setValue(std::isfinite(level_) ? level_ : 0);
        level_edit_->setEnabled(x != nullptr);
    }
    curve_header_->set_title(listed ? tr("%1 on %2").arg(chain_.symbol, fmt::calendar_date(expiries_.at(index_).date))
                                    : tr("Price at expiry"));
    const int days = listed ? expiries_.at(index_).days : 0;
    curve_header_->set_badge(!listed    ? QString()
                             : days < 1 ? tr("ends today")
                             : days < 2 ? tr("ends tomorrow")
                                        : tr("in %1 days").arg(days));
    if (x)
        curve_->set_slice(x->slice, chain_.spot, level_);
    else
        curve_->clear();
    curve_->set_state(x ? ui::PaintedChart::Ready : ui::PaintedChart::Empty,
                      listed ? problem_text(expiries_.at(index_)) : tr("The chances follow with the option chain."));
    note_->setText(
        x ? tr("What the option prices imply between the quoted strikes, %1 to %2. These chances include what "
               "buyers pay for protection: they are no forecast.")
                .arg(price_text(x->slice.lowest()), price_text(x->slice.highest()))
          : QString());
    render_tiles(x);
    render_expiries();
    render_readings(x);
}

void DerivOddsPanel::render_tiles(const Expiry* x) {
    const QString none = fmt::placeholder();
    const auto put = [this](const char* key, const QString& value, const QString& sub) {
        ui::StatTile* t = tiles_->tile(QString::fromLatin1(key));
        t->set_value(value);
        t->set_sub_label(sub);
    };
    const double spot = chain_.spot;
    const auto range = [&](const char* key, double from, double to) {
        if (!x || !std::isfinite(from) || !std::isfinite(to)) {
            put(key, none, x ? tr("beyond the strikes") : QString());
            return;
        }
        put(key, tr("%1 to %2").arg(price_text(from), price_text(to)),
            spot > 0 ? tr("%1 to %2").arg(fmt::fraction_pct(from / spot - 1, 1), fmt::fraction_pct(to / spot - 1, 1))
                     : QString());
    };
    range("half", x ? x->outlook.q25 : im::kNoChance, x ? x->outlook.q75 : im::kNoChance);
    range("most", x ? x->outlook.q05 : im::kNoChance, x ? x->outlook.q95 : im::kNoChance);

    const double below = x ? im::chance_below(x->slice, level_) : im::kNoChance;
    tiles_->tile(QStringLiteral("below"))
        ->set_label(std::isfinite(level_) ? tr("ENDS BELOW %1").arg(price_text(level_)) : tr("ENDS BELOW"));
    put("below", std::isfinite(below) ? dop_chance(below) : none,
        !x                      ? QString()
        : !std::isfinite(below) ? tr("beyond the strikes")
                                : tr("above it %1").arg(dop_chance(1 - below)));

    const auto tail = [&](const char* key, const im::Tail& t, bool falls) {
        const QString at = falls ? tr("%1 below %2") : tr("%1 above %2");
        put(key, dop_times(t.times()),
            !x                        ? QString()
            : !std::isfinite(t.price) ? tr("beyond the strikes")
                                      : at.arg(dop_chance(t.implied), price_text(t.price)));
    };
    tail("falls", x ? x->outlook.lower : im::Tail{}, true);
    tail("rises", x ? x->outlook.upper : im::Tail{}, false);
}

void DerivOddsPanel::render_expiries() {
    QVector<ui::RangeRow> rows;
    int left_out = 0;
    for (int i = 0; i < expiries_.size(); ++i) {
        const Expiry& x = expiries_.at(i);
        if (x.problem != Problem::None) {
            ++left_out;
            continue;
        }
        ui::RangeRow r;
        r.id = QString::number(i);
        r.label = fmt::calendar_date(x.date);
        r.sublabel = tr("%1 d").arg(x.days);
        r.low = x.outlook.q05;
        r.high = x.outlook.q95;
        r.box_low = x.outlook.q25;
        r.box_high = x.outlook.q75;
        r.mid = x.outlook.median;
        if (i == index_) {
            r.current = x.outlook.median;
            r.tone = ui::RangeRow::Tone::Accent;
        }
        const double below = im::chance_below(x.slice, level_);
        r.value_text = std::isfinite(below) ? dop_chance(below) : fmt::placeholder();
        r.note = dop_times(x.outlook.lower.times());
        rows.append(r);
    }
    rows_->set_headings(tr("Expiry"), tr("Likely range"),
                        std::isfinite(level_) ? tr("Below %1").arg(price_text(level_)) : tr("Below"), tr("Big falls"));
    rows_->set_reference(chain_.spot, rows.isEmpty() ? QString() : tr("now"));
    rows_->set_rows(rows);
    rows_->set_state(rows.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready,
                     expiries_.isEmpty() ? tr("The expiries follow with the option chain.")
                                         : tr("No expiry of this chain has a clean smile."));
    expiries_header_->set_badge(left_out > 0 ? tr("without a clean smile: %1").arg(left_out) : QString());
}

void DerivOddsPanel::render_readings(const Expiry* x) {
    using Kind = im::OutlookFact::Kind;
    QVector<ui::Insight> out;
    const QVector<im::OutlookFact> facts = x ? im::outlook_facts(x->slice, chain_.spot) : QVector<im::OutlookFact>{};
    for (const im::OutlookFact& f : facts) {
        ui::Insight i;
        i.weight = f.weight;
        switch (f.kind) {
            case Kind::FallAgainstRise:
                i.headline = tr("A fall of %1 or more is priced at %2, a rise of %1 or more at %3.")
                                 .arg(fmt::fraction_pct(f.a, 0, false), dop_chance(f.b), dop_chance(f.c));
                i.detail = tr("From today's price of %1 until the expiry.").arg(fmt::number(chain_.spot, 2));
                break;
            case Kind::FallLikeRise:
                i.headline = tr("Falls and rises of %1 or more are priced about alike: %2 and %3.")
                                 .arg(fmt::fraction_pct(f.a, 0, false), dop_chance(f.b), dop_chance(f.c));
                i.detail = tr("From today's price of %1 until the expiry.").arg(fmt::number(chain_.spot, 2));
                break;
            case Kind::FallDearer:
                i.headline = tr("Big falls cost extra: below %1 the options say %2, a bell curve %3.")
                                 .arg(price_text(f.a), dop_chance(f.b), fmt::fraction_pct(f.c, 0, false));
                i.detail = tr("Usual for stocks and indices, where many buy protection. It is a price, not a warning.");
                break;
            case Kind::FallCheaper:
                i.headline = tr("Big falls are priced low: below %1 the options say %2, a bell curve %3.")
                                 .arg(price_text(f.a), dop_chance(f.b), fmt::fraction_pct(f.c, 0, false));
                i.detail = tr("Unusual for stocks and indices: the demand here is for rises.");
                break;
            case Kind::StrikesEndLow:
                i.headline = tr("%1 of the chance lies below the lowest quoted strike, %2.")
                                 .arg(dop_chance(f.b), price_text(f.a));
                i.detail = tr("How it is spread there is not known.");
                break;
            case Kind::StrikesEndHigh:
                i.headline = tr("%1 of the chance lies above the highest quoted strike, %2.")
                                 .arg(dop_chance(f.b), price_text(f.a));
                i.detail = tr("How it is spread there is not known.");
                break;
        }
        out.append(i);
    }
    readings_->set_insights(out);
    readings_->set_empty_text(expiries_.isEmpty()
                                  ? tr("The readings follow with the option chain.")
                                  : tr("Without a distribution there is nothing to read. Pick another expiry."));
}

void DerivOddsPanel::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    if (dirty_)
        refresh(false);
}

void DerivOddsPanel::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(e);
}

void DerivOddsPanel::retranslate() {
    const auto tile = [this](const char* key, const QString& label, const QString& tip) {
        ui::StatTile* t = tiles_->tile(QString::fromLatin1(key));
        t->set_label(label);
        t->set_tooltip_text(tip);
    };
    tile("half", tr("HALF OF THE CHANCE"),
         tr("As likely as not the price ends in this range; a quarter of the chance lies on either side."));
    tile("most", tr("NINE TENTHS"),
         tr("Nine times in ten the price ends in this range; one twentieth of the chance lies on either side."));
    tile("below", tr("ENDS BELOW"),
         tr("The chance that the price ends below the one you chose. Click the curve or enter a price above it."));
    tile(
        "falls", tr("BIG FALLS"),
        tr("How likely the options price a big fall, as a multiple of a plain bell curve with the same volatility. The "
           "fall is the one to which the bell curve gives 5% (10% when the strikes end before it). Above 1 is usual "
           "for "
           "stocks and indices."));
    tile("rises", tr("BIG RISES"), tr("The same for a big rise."));
    level_label_->setText(tr("Price"));
    level_edit_->setAccessibleName(tr("Price at which the chances are split"));
    expiries_header_->set_title(tr("Every expiry"));
    readings_header_->set_title(tr("What stands out"));
    curve_->setAccessibleName(tr("Chances of the price at expiry"));
    rows_->setAccessibleName(tr("Likely price range by expiry"));
    rows_->set_range_names(tr("Nine tenths of the chance"), tr("Half of the chance"));
    readings_->setAccessibleName(tr("What stands out"));
    refresh(false);
}

} // namespace fincept::screens::deriv
