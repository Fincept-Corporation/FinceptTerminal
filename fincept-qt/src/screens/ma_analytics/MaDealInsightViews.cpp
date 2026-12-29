#include "screens/ma_analytics/MaDealInsightViews.h"

#include "core/i18n/CatalogTexts.h"
#include "ui/charts/BarChart.h"
#include "ui/charts/RangeRows.h"
#include "ui/formatting/FormatWidgets.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/InsightList.h"
#include "ui/widgets/KpiStrip.h"
#include "ui/widgets/PanelHeader.h"
#include "ui/widgets/StatTile.h"

#include <QButtonGroup>
#include <QEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollArea>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <functional>
#include <utility>

namespace fincept::screens {

namespace fmt = fincept::ui::formatting;
namespace ma = fincept::services::ma;

namespace {

constexpr int kMdiNarrow = 720; ///< width below which the readings go under the bridge

QString mdi_sheet() {
    return QStringLiteral(
               "#mdiRoot{background:%1;}#mdiCard{background:%2;border:1px solid %3;}"
               "QLabel#mdiCaption{color:%4;background:transparent;font-size:%5px;padding:4px 12px;}"
               "QScrollArea#mdiScroll,QWidget#mdiScrollBody{background:transparent;border:none;}"
               "QPushButton#mdiToggle{background:transparent;color:%4;border:1px solid %3;padding:1px 8px;"
               "font-size:%5px;font-weight:600;}"
               "QPushButton#mdiToggle:hover{color:%6;}QPushButton#mdiToggle:checked{color:%7;border-color:%7;}")
        .arg(ui::colors::BG_BASE(), ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM(), ui::colors::TEXT_SECONDARY(),
             ui::fonts::px(-4), ui::colors::TEXT_PRIMARY(), ui::colors::AMBER());
}

QString mdi_multiple(double v) {
    return fmt::ratio(v, 1);
}

/// The middle half, "half: 18.3% to 44.5%"; while there are too few deals for one, how many there are.
QString mdi_basis(const ma::PaidSpread& s, const std::function<QString(double)>& text) {
    return std::isfinite(s.q1) ? QObject::tr("half: %1 to %2").arg(text(s.q1), text(s.q3))
                               : QObject::tr("deals: %1").arg(s.deals);
}

/// `id` makes the line clickable.
ui::RangeRow mdi_row(const ma::PaidGroup& group, const ma::PaidSpread& s, const QString& label,
                     const std::function<QString(double)>& text, const QString& id = {}) {
    ui::RangeRow r;
    r.id = id;
    r.label = label;
    r.low = s.q1;
    r.high = s.q3;
    r.current = s.median;
    r.tone = group.name.isEmpty() ? ui::RangeRow::Tone::Accent : ui::RangeRow::Tone::Neutral;
    r.value_text = text(s.median);
    r.note = QString::number(s.deals);
    if (s.deals > 1) {
        r.details.append({QObject::tr("Lowest"), text(s.low)});
        r.details.append({QObject::tr("Highest"), text(s.high)});
    }
    if (s.deals > 0 && s.deals < ma::kMinMiddleHalf)
        r.details.append({QObject::tr("Middle half"), QObject::tr("too few deals")});
    return r;
}

} // namespace

// ── Leveraged buyout ─────────────────────────────────────────────────────────

LboBridgeView::LboBridgeView(QWidget* parent) : QWidget(parent) {
    box_ = new QBoxLayout(QBoxLayout::LeftToRight, this);
    box_->setContentsMargins(0, 0, 0, 0);
    box_->setSpacing(8);
    chart_ = new ui::BarChart(this);
    chart_->set_mode(ui::BarChart::Mode::Waterfall);
    chart_->set_show_values(true);
    chart_->setMinimumHeight(240);
    box_->addWidget(chart_, 3);
    readings_ = new ui::InsightList(this);
    box_->addWidget(readings_, 2);
    fmt::on_format_changed(this, [this]() { render(); });
    render();
}

void LboBridgeView::set_bridge(const ma::LboBridge& bridge, const QString& currency) {
    bridge_ = bridge;
    currency_ = currency;
    render();
}

void LboBridgeView::render() {
    const ma::LboBridge& b = bridge_;
    const QString currency = currency_.isEmpty() ? fmt::display_currency() : currency_;
    const auto money = [currency](double v) { return fmt::money(v, currency, fmt::Compact::FromSettings); };

    chart_->setAccessibleName(tr("Where the gain of the buyout comes from"));
    readings_->setAccessibleName(tr("What the gain depends on"));
    QStringList names;
    QVector<double> parts;
    if (b.ok) {
        names = {b.growth < 0 ? tr("EBITDA decline") : tr("EBITDA growth"),
                 b.multiple > 0   ? tr("Higher multiple")
                 : b.multiple < 0 ? tr("Lower multiple")
                                  : tr("Same multiple"),
                 b.debt < 0 ? tr("More debt") : tr("Debt paid down")};
        parts = {b.growth, b.multiple, b.debt};
        if (b.lenders > 0) {
            names.append(tr("Borne by lenders"));
            parts.append(b.lenders);
        }
    }
    chart_->set_value_formatter(money);
    chart_->set_data(names, parts);
    chart_->set_waterfall_total(true, b.gain() < 0 ? tr("Loss") : tr("Gain"));
    chart_->set_state(b.ok ? ui::PaintedChart::Ready : ui::PaintedChart::Empty,
                      tr("The result has no figures to split the gain."));

    QVector<ui::Insight> found;
    const auto say = [&found](double weight, ui::Insight::Tone tone, const QString& headline, const QString& detail) {
        ui::Insight i;
        i.weight = weight;
        i.tone = tone;
        i.headline = headline;
        i.detail = detail;
        found.append(i);
    };
    using Tone = ui::Insight::Tone;
    if (b.ok && b.lenders > 0) {
        say(9, Tone::Bad, tr("The sale does not repay the debt: %1 stay open.").arg(money(b.lenders)),
            tr("The equity of %1 is lost.").arg(money(b.equity_in)));
    }
    // Nothing to compare when the multiple is the same, or the equity is lost either way.
    if (b.ok && b.years > 0 && std::abs(b.flat_irr - b.irr) >= 0.05) {
        // The part of the return that rests on what a buyer will pay, not on the company.
        const bool leans = b.multiple > 0 && b.irr >= b.target_irr && b.flat_irr < b.target_irr;
        say(8, leans ? Tone::Caution : Tone::Neutral,
            tr("Sold at the multiple paid (%1), the equity returns %2 a year, not %3.")
                .arg(mdi_multiple(b.entry_multiple), fmt::pct(b.flat_irr, 1, false), fmt::pct(b.irr, 1, false)),
            tr("The money comes back %1 instead of %2.").arg(fmt::ratio(b.flat_moic, 2), fmt::ratio(b.moic, 2)));
    }
    if (b.ok && b.break_even_multiple > 0) {
        say(7, Tone::Neutral,
            tr("The equity loses money below an exit multiple of %1.").arg(mdi_multiple(b.break_even_multiple)),
            std::isfinite(b.target_multiple) ? tr("Assumed: %1. The target of %2 a year needs %3.")
                                                   .arg(mdi_multiple(b.exit_multiple), fmt::pct(b.target_irr, 0, false),
                                                        mdi_multiple(b.target_multiple))
                                             : tr("Assumed: %1.").arg(mdi_multiple(b.exit_multiple)));
    }
    readings_->set_insights(found);
    readings_->setVisible(!found.isEmpty());
}

void LboBridgeView::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        render();
    QWidget::changeEvent(e);
}

void LboBridgeView::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    const auto wanted = width() < kMdiNarrow ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight;
    if (box_->direction() != wanted)
        box_->setDirection(wanted);
}

// ── Prices paid ──────────────────────────────────────────────────────────────

DealPricesView::DealPricesView(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("mdiRoot"));
    setAttribute(Qt::WA_StyledBackground, true);
    setStyleSheet(mdi_sheet()); // the only sheet, before any child exists
    setMinimumSize(420, 240);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(4);
    tiles_ = new ui::KpiStrip(this);
    for (const char* key : {"premium", "multiple", "counted", "out"})
        tiles_->add_tile(QString::fromLatin1(key), QString());
    root->addWidget(tiles_);

    auto* card = new QFrame(this);
    card->setObjectName(QStringLiteral("mdiCard"));
    auto* v = new QVBoxLayout(card);
    v->setContentsMargins(1, 1, 1, 1);
    v->setSpacing(0);
    header_ = new ui::PanelHeader(QString(), card);
    auto* group = new QButtonGroup(this);
    const auto toggle = [&](bool by_year) {
        auto* b = new QPushButton(header_);
        b->setObjectName(QStringLiteral("mdiToggle"));
        b->setCheckable(true);
        b->setChecked(by_year == by_year_);
        b->setCursor(Qt::PointingHandCursor);
        group->addButton(b);
        header_->add_control(b);
        connect(b, &QPushButton::clicked, this, [this, by_year]() {
            by_year_ = by_year;
            render();
        });
        return b;
    };
    industry_btn_ = toggle(false);
    year_btn_ = toggle(true);
    v->addWidget(header_);
    caption_ = new QLabel(card);
    caption_->setObjectName(QStringLiteral("mdiCaption"));
    caption_->setTextFormat(Qt::PlainText);
    caption_->setWordWrap(true);
    v->addWidget(caption_);

    auto* scroll = new QScrollArea(card);
    scroll->setObjectName(QStringLiteral("mdiScroll"));
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* body = new QWidget;
    body->setObjectName(QStringLiteral("mdiScrollBody"));
    // Side by side with the same lines in the same order: each industry reads across.
    auto* pair = new QHBoxLayout(body);
    pair->setContentsMargins(0, 2, 0, 2);
    pair->setSpacing(4);
    const auto rows = [&](const std::function<QString(double)>& text) {
        auto* r = new ui::RangeRows(body);
        r->set_scale(ui::RangeRows::Scale::Shared);
        r->set_value_formatter(text);
        pair->addWidget(r, 1);
        connect(r, &ui::RangeRows::row_clicked, this, &DealPricesView::industry_clicked); // years have no id
        return r;
    };
    premiums_ = rows([](double x) { return fmt::pct(x, 0, false); });
    multiples_ = rows([](double x) { return fmt::ratio(x, 0); });
    scroll->setWidget(body);
    v->addWidget(scroll, 1);
    root->addWidget(card, 1);

    fmt::on_format_changed(this, [this]() { render(); });
    retranslate();
}

void DealPricesView::set_deals(const QVector<ma::PaidDeal>& deals) {
    paid_ = ma::prices_paid(deals);
    render();
}

void DealPricesView::render() {
    const ma::PricesPaid& p = paid_;
    const auto percent = [](double x) { return fmt::pct(x, 1, false); };
    industry_btn_->setChecked(!by_year_);
    year_btn_->setChecked(by_year_);

    const auto tile = [this](const char* key, const QString& value, const QString& sub) {
        ui::StatTile* t = tiles_->tile(QString::fromLatin1(key));
        t->set_value(value);
        t->set_sub_label(sub);
    };
    tile("premium", percent(p.all.premium.median), mdi_basis(p.all.premium, percent));
    tile("multiple", mdi_multiple(p.all.ev_ebitda.median), mdi_basis(p.all.ev_ebitda, mdi_multiple));
    tile("counted", QString::number(p.all.deals), tr("of %1 listed").arg(p.listed));
    tile("out", QString::number(p.unverified + p.called_off),
         tr("unverified %1, called off %2").arg(p.unverified).arg(p.called_off));

    // Blank fields, each said once and only where there are any.
    QStringList blank;
    const auto note = [&blank](int n, const QString& text) {
        if (n > 0)
            blank.append(text.arg(n));
    };
    note(p.no_premium, tr("no premium given: %1"));
    note(p.no_multiple, tr("no EV / EBITDA given: %1"));
    note(p.no_earnings, tr("EV / EBITDA of zero or less: %1"));
    QString text = tr("Dot: median. Line: the middle half of the deals, from %1 deals on.").arg(ma::kMinMiddleHalf);
    if (!blank.isEmpty())
        text += QLatin1Char(' ') + tr("Left out, not counted as 0: %1.").arg(blank.join(QStringLiteral("; ")));
    if (by_year_ && p.no_year > 0)
        text += QLatin1Char(' ') + tr("No date given, so only in All deals: %1.").arg(p.no_year);
    if (!by_year_ && p.no_industry > 0)
        text += QLatin1Char(' ') + tr("No industry given, so only in All deals: %1.").arg(p.no_industry);
    caption_->setText(text);
    caption_->setVisible(p.all.deals > 0);

    const QVector<ma::PaidGroup>& groups = by_year_ ? p.by_year : p.by_industry;
    QVector<ui::RangeRow> premiums;
    QVector<ui::RangeRow> multiples;
    if (p.all.deals > 0) {
        premiums.append(mdi_row(p.all, p.all.premium, tr("All deals"), percent));
        multiples.append(mdi_row(p.all, p.all.ev_ebitda, tr("All deals"), mdi_multiple));
        for (const ma::PaidGroup& g : groups) {
            const QString id = by_year_ ? QString() : g.name; // a click filters the deals by industry
            const QString name = by_year_ ? g.name : i18n::catalog_text(g.name);
            premiums.append(mdi_row(g, g.premium, name, percent, id));
            multiples.append(mdi_row(g, g.ev_ebitda, name, mdi_multiple, id));
        }
    }
    const QString first = by_year_ ? tr("Year") : tr("Industry");
    premiums_->set_headings(first, tr("Premium, 1 day"), tr("Median"), tr("Deals"));
    multiples_->set_headings(first, tr("EV / EBITDA"), tr("Median"), tr("Deals"));
    premiums_->set_rows(premiums);
    multiples_->set_rows(multiples);
    const auto why = [&p](const ma::PaidSpread& s, const QString& missing) {
        if (p.all.deals > 0)
            return s.deals > 0 ? QString() : missing;
        if (p.listed == 0)
            return tr("No deals to show.");
        return tr(
            "No verified deal among these. Check one against its filing, then EDIT and save it or MARK it VERIFIED.");
    };
    premiums_->set_state(p.all.premium.deals > 0 ? ui::PaintedChart::Ready : ui::PaintedChart::Empty,
                         why(p.all.premium, tr("None of these deals has a premium.")));
    multiples_->set_state(p.all.ev_ebitda.deals > 0 ? ui::PaintedChart::Ready : ui::PaintedChart::Empty,
                          why(p.all.ev_ebitda, tr("None of these deals has an EV / EBITDA above zero.")));
    // One reason is enough when nothing counts.
    multiples_->setVisible(p.all.deals > 0);
}

void DealPricesView::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(e);
}

void DealPricesView::retranslate() {
    header_->set_title(tr("Prices paid"));
    industry_btn_->setText(tr("BY INDUSTRY"));
    year_btn_->setText(tr("BY YEAR"));
    tiles_->tile(QStringLiteral("premium"))->set_label(tr("MEDIAN PREMIUM"));
    tiles_->tile(QStringLiteral("multiple"))->set_label(tr("MEDIAN EV / EBITDA"));
    tiles_->tile(QStringLiteral("counted"))->set_label(tr("DEALS COUNTED"));
    tiles_->tile(QStringLiteral("out"))->set_label(tr("LEFT OUT"));
    tiles_->tile(QStringLiteral("out"))
        ->set_tooltip_text(tr("Figures read from filings automatically can be wrong until you check them, and nobody "
                              "paid the price of a terminated or withdrawn deal."));
    premiums_->set_range_names(tr("Middle half"), QString());
    multiples_->set_range_names(tr("Middle half"), QString());
    premiums_->setAccessibleName(tr("Premium paid, median and middle half"));
    multiples_->setAccessibleName(tr("EV / EBITDA paid, median and middle half"));
    render();
}

} // namespace fincept::screens
