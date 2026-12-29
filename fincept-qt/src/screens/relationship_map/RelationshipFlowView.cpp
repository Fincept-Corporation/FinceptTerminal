#include "screens/relationship_map/RelationshipFlowView.h"

#include "screens/relationship_map/RelationshipGraphModel.h"
#include "ui/charts/BarChart.h"
#include "ui/formatting/DateFormat.h"
#include "ui/formatting/FormatWidgets.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/PanelHeader.h"

#include <QButtonGroup>
#include <QEvent>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QResizeEvent>
#include <QStringList>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <utility>

namespace fincept::relmap {

namespace fmt = fincept::ui::formatting;

namespace {

constexpr int kRfvThree = 1150; ///< width from which the insiders have a card of their own
constexpr int kRfvTall = 380;   ///< card height from which the second chart of the year fits

QString rfv_sheet() {
    return QStringLiteral(
               "#rfvRoot{background:%1;}#rfvCard{background:%2;border:1px solid %3;}"
               "QLabel#rfvCaption{color:%4;background:transparent;font-size:%5px;padding:4px 12px;}"
               "QPushButton#rfvToggle{background:transparent;color:%4;border:1px solid %3;padding:1px 8px;"
               "font-size:%5px;font-weight:600;}"
               "QPushButton#rfvToggle:hover{color:%6;}QPushButton#rfvToggle:checked{color:%7;border-color:%7;}")
        .arg(ui::colors::BG_BASE(), ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM(), ui::colors::TEXT_SECONDARY(),
             ui::fonts::px(-4), ui::colors::TEXT_PRIMARY(), ui::colors::AMBER());
}

QString rfv_compact(double v) {
    return fmt::compact(v, fmt::Compact::FromSettings);
}

QString rfv_shares(double v) {
    return v > 0 ? QLatin1Char('+') + rfv_compact(v) : rfv_compact(v);
}

QString rfv_span(const QDate& first, const QDate& last) {
    return first == last ? fmt::calendar_date(first)
                         : QObject::tr("%1 to %2").arg(fmt::calendar_date(first), fmt::calendar_date(last));
}

/// A line from zero to `value`, drawn on one axis with the others.
ui::RangeRow rfv_row(const QString& id, const QString& label, double value, const QString& text) {
    ui::RangeRow r;
    r.id = id;
    r.label = label;
    r.low = std::min(0.0, value);
    r.high = std::max(0.0, value);
    r.current = value;
    r.tone = value > 0 ? ui::RangeRow::Tone::Up : ui::RangeRow::Tone::Down;
    r.value_text = text;
    return r;
}

/// The `most` largest of `rows` (largest buyer first, largest seller last), in their order. Both ends
/// are always among them: the one insider who bought must not vanish behind larger sales.
QVector<ui::RangeRow> rfv_largest(const QVector<ui::RangeRow>& rows, int most) {
    if (rows.size() <= most)
        return rows;
    const int last = static_cast<int>(rows.size()) - 1;
    const auto rank = [&rows, last](int i) {
        const double v = rows.at(i).current;
        return (i == 0 && v > 0) || (i == last && v < 0) ? std::numeric_limits<double>::infinity() : std::abs(v);
    };
    QVector<int> order(rows.size());
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&rank](int x, int y) { return rank(x) > rank(y); });
    order.resize(most);
    std::sort(order.begin(), order.end());
    QVector<ui::RangeRow> out;
    for (int i : std::as_const(order))
        out.append(rows.at(i));
    return out;
}

} // namespace

RelationshipFlowView::RelationshipFlowView(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("rfvRoot"));
    setAttribute(Qt::WA_StyledBackground, true);
    setStyleSheet(rfv_sheet()); // the only sheet, before any child exists
    // The cards give way when it is narrow; their widths added up must not hold the page open.
    setMinimumSize(360, 160);

    auto* root = new QHBoxLayout(this);
    root->setContentsMargins(4, 4, 4, 4);
    root->setSpacing(4);
    const auto card = [this, root](QFrame** frame, ui::PanelHeader** header, QLabel** caption, int stretch) {
        *frame = new QFrame(this);
        (*frame)->setObjectName(QStringLiteral("rfvCard"));
        auto* v = new QVBoxLayout(*frame);
        v->setContentsMargins(1, 1, 1, 1);
        v->setSpacing(0);
        *header = new ui::PanelHeader(QString(), *frame);
        v->addWidget(*header);
        *caption = new QLabel(*frame);
        (*caption)->setObjectName(QStringLiteral("rfvCaption"));
        (*caption)->setTextFormat(Qt::PlainText);
        (*caption)->setWordWrap(true);
        v->addWidget(*caption);
        root->addWidget(*frame, stretch);
        return v;
    };
    const auto rows_in = [this](QVBoxLayout* v) {
        auto* r = new ui::RangeRows(this);
        r->set_scale(ui::RangeRows::Scale::Shared);
        r->set_reference(0);
        v->addWidget(r, 1);
        return r;
    };

    QVBoxLayout* inner = card(&first_card_, &first_header_, &first_caption_, 5);
    auto* group = new QButtonGroup(this);
    const auto toggle = [&](List list) {
        auto* b = new QPushButton(first_header_);
        b->setObjectName(QStringLiteral("rfvToggle"));
        b->setCheckable(true);
        b->setCursor(Qt::PointingHandCursor);
        group->addButton(b);
        first_header_->add_control(b);
        connect(b, &QPushButton::clicked, this, [this, list]() { pick(list); });
        return b;
    };
    institutions_btn_ = toggle(List::Institutions);
    funds_btn_ = toggle(List::Funds);
    insiders_btn_ = toggle(List::Insiders);
    first_rows_ = rows_in(inner);
    connect(first_rows_, &ui::RangeRows::row_clicked, this,
            [this](const QString& name) { emit holder_clicked(name, list_ == List::Funds); }); // insiders have no id

    inner = card(&insiders_card_, &insiders_header_, &insiders_caption_, 4);
    insider_rows_ = rows_in(inner);

    inner = card(&year_card_, &year_header_, &year_caption_, 4);
    year_header_->badge_label()->setMinimumWidth(1); // the first thing to give way in a narrow card
    bridge_ = new ui::BarChart(this);
    bridge_->set_mode(ui::BarChart::Mode::Waterfall);
    bridge_->set_show_values(true);
    bridge_->set_value_formatter([](double v) { return fmt::pct(v, 0); });
    inner->addWidget(bridge_, 3);
    explains_ = new ui::BarChart(this);
    explains_->set_mode(ui::BarChart::Mode::Stacked);
    explains_->set_orientation(Qt::Horizontal);
    explains_->set_show_values(true);
    explains_->set_value_formatter([](double v) { return fmt::pct(v, 0, false); });
    inner->addWidget(explains_, 1);

    fmt::on_format_changed(this, [this]() { render(); });
    // Bars hold theme colours, and the number of lines follows the font.
    connect(&ui::ThemeManager::instance(), &ui::ThemeManager::appearance_settled, this, [this]() { render(); });
    retranslate();
}

void RelationshipFlowView::set_data(const RelationshipData& data) {
    data_ = data;
    institutions_ = holder_flows(data.institutional_holders);
    funds_ = holder_flows(data.mutualfund_holders);
    const QDate today = data.fetched_at.isValid() ? data.fetched_at.date() : QDate::currentDate();
    insiders_ = insider_flows(data.insider_trades, today.addYears(-1));
    year_ = move_split(data.correlation);
    // Start with a list that has something in it.
    if (!picked_)
        list_ = institutions_.rows.isEmpty() && !funds_.rows.isEmpty() ? List::Funds : List::Institutions;
    render();
}

bool RelationshipFlowView::has_content() const {
    return !institutions_.rows.isEmpty() || !funds_.rows.isEmpty() || insiders_.trades > 0 || year_.ok;
}

void RelationshipFlowView::pick(List list) {
    list_ = list;
    picked_ = true;
    render();
}

void RelationshipFlowView::render() {
    const bool own_card = width() >= kRfvThree;
    if (own_card && list_ == List::Insiders)
        list_ = List::Institutions;
    insiders_card_->setVisible(own_card);
    insiders_btn_->setVisible(!own_card);
    layout()->activate(); // the cards' size decides how many lines fit
    institutions_btn_->setChecked(list_ == List::Institutions);
    funds_btn_->setChecked(list_ == List::Funds);
    insiders_btn_->setChecked(list_ == List::Insiders);
    first_header_->set_title(list_ == List::Insiders ? tr("Insiders") : tr("Holders"));

    show_page(list_ == List::Insiders ? insider_page() : holder_page(list_ == List::Funds), first_card_, first_caption_,
              first_rows_);
    if (own_card)
        show_page(insider_page(), insiders_card_, insiders_caption_, insider_rows_);
    render_year();
}

void RelationshipFlowView::show_page(const Page& page, const QFrame* card, QLabel* caption, ui::RangeRows* chart) {
    caption->setText(page.about);
    caption->setVisible(!page.about.isEmpty());
    const int line = QFontMetrics(ui::fonts::font(-2)).height() + 8;
    const auto room = [card, caption, line]() {
        const int text = caption->heightForWidth(std::max(120, card->width() - 2));
        // Below the header and the caption: the column titles, the net, the lines, the axis.
        return std::clamp((card->height() - ui::PanelHeader::strip_height() - text - 3 * line) / line, 3, 25);
    };
    int fit = room();
    const int all = static_cast<int>(page.rows.size());
    if (all > fit) { // the lines on show do not add up to the net
        caption->setText(page.about + QLatin1Char(' ') + tr("Shown: the largest, %1 of %2.").arg(fit).arg(all));
        if (room() < fit) {
            fit = room();
            caption->setText(page.about + QLatin1Char(' ') + tr("Shown: the largest, %1 of %2.").arg(fit).arg(all));
        }
    }
    chart->set_value_formatter(page.axis);
    chart->set_headings(page.first, tr("Sold … bought"), page.value, page.note);
    QVector<ui::RangeRow> rows = rfv_largest(page.rows, fit);
    if (all > 1)
        rows.prepend(page.net);
    chart->set_rows(rows);
    chart->set_state(!rows.isEmpty() ? ui::PaintedChart::Ready
                     : page.loading  ? ui::PaintedChart::Loading
                                     : ui::PaintedChart::Empty,
                     page.missing);
}

QString RelationshipFlowView::not_here(const char* section, bool* loading) const {
    const RelSectionState state = data_.section(QString::fromLatin1(section)).state;
    if (loading)
        *loading = state == RelSectionState::Loading;
    if (state == RelSectionState::Loading)
        return tr("Loading…");
    return section_failed(state) ? tr("This did not load. The tab of its own has RETRY.") : QString();
}

QVector<QStringList> RelationshipFlowView::export_rows() const {
    QVector<QStringList> out;
    if (list_ == List::Insiders) {
        if (insiders_.rows.isEmpty())
            return out;
        out.append({tr("Insider"), tr("Position"), tr("Trades"), tr("Net shares"), tr("Net"), tr("Currency")});
        for (const InsiderFlow& i : insiders_.rows)
            out.append({i.name, i.position, QString::number(i.trades), fmt::export_number(i.shares),
                        fmt::export_number(i.value), insiders_.currency});
        return out;
    }
    const bool funds = list_ == List::Funds;
    const HolderFlows& f = funds ? funds_ : institutions_;
    const QVector<InstitutionalHolder>& list = funds ? data_.mutualfund_holders : data_.institutional_holders;
    if (f.rows.isEmpty())
        return out;
    out.append({tr("Holder"), tr("Shares"), tr("Of company") + QStringLiteral(" (%)")});
    for (const HolderFlow& flow : f.rows)
        out.append({list.at(flow.index).name, fmt::export_number(flow.moved), fmt::export_number(flow.of_company)});
    return out;
}

RelationshipFlowView::Page RelationshipFlowView::holder_page(bool funds) const {
    const HolderFlows& f = funds ? funds_ : institutions_;
    const QVector<InstitutionalHolder>& list = funds ? data_.mutualfund_holders : data_.institutional_holders;
    Page page;
    page.first = tr("Holder");
    page.value = tr("Shares");
    page.note = tr("Of company");
    page.axis = rfv_compact;
    page.missing = f.holders > 0 ? tr("None of these holders reports a change of its position.")
                   : funds       ? tr("No fund holders are listed.")
                                 : tr("No institutional holders are listed.");
    if (const QString why = f.holders == 0 ? not_here(section::kHolders, &page.loading) : QString(); !why.isEmpty())
        page.missing = why;
    if (f.holders > 0) {
        QStringList about{(funds ? tr("Largest funds: %1, together %2 of the company")
                                 : tr("Largest institutions: %1, together %2 of the company"))
                              .arg(f.holders)
                              .arg(fmt::pct(f.held, 1, false))};
        if (f.first_report.isValid())
            about.append(tr("reports of %1").arg(rfv_span(f.first_report, f.last_report)));
        if (f.unchanged > 0)
            about.append(tr("unchanged or not reported: %1").arg(f.unchanged));
        page.about = about.join(QStringLiteral("; ")) + QLatin1Char('.');
    }
    const auto of_company = [](double v) { return std::isfinite(v) ? fmt::pct(v, 2) : fmt::placeholder(); };
    page.net = rfv_row(QString(), tr("Net of all listed"), f.net(), rfv_shares(f.net()));
    page.net.tone = ui::RangeRow::Tone::Accent;
    page.net.note = of_company(f.net_of_company());
    page.net.details = {{tr("Bought"), rfv_compact(f.bought)}, {tr("Sold"), rfv_compact(f.sold)}};
    for (const HolderFlow& flow : f.rows) {
        const InstitutionalHolder& h = list.at(flow.index);
        ui::RangeRow r = rfv_row(h.name, holder_display_name(h.name), flow.moved, rfv_shares(flow.moved));
        r.note = of_company(flow.of_company);
        r.details.append({tr("Position now"), rfv_compact(h.shares)});
        r.details.append({tr("Change of the position"), fmt::pct(h.change_percent, 1)});
        if (!h.date_reported.isEmpty())
            r.details.append(
                {tr("Reported for"), fmt::calendar_date(QDate::fromString(h.date_reported.left(10), Qt::ISODate))});
        page.rows.append(r);
    }
    return page;
}

RelationshipFlowView::Page RelationshipFlowView::insider_page() const {
    const InsiderFlows& f = insiders_;
    const QString currency = f.currency; // empty = amounts cannot be added up: shares
    const auto amount = [currency](double v) {
        return currency.isEmpty() ? rfv_shares(v) : fmt::signed_money(v, currency, fmt::Compact::FromSettings);
    };
    Page page;
    page.first = tr("Insider");
    page.value = currency.isEmpty() ? tr("Net shares") : tr("Net");
    page.note = tr("Trades");
    page.axis = [currency](double v) { return currency.isEmpty() ? rfv_compact(v) : fmt::axis_money(v, currency); };
    page.missing = f.left_out > 0 ? tr("No insider bought or sold in the open market in the past year. Grants, gifts "
                                       "and option exercises: %1.")
                                        .arg(f.left_out)
                                  : tr("No insider trades of the past year are listed.");
    if (f.trades == 0) {
        if (const QString why = not_here(section::kInsiders, &page.loading); !why.isEmpty())
            page.missing = why;
        return page;
    }
    page.about = tr("Open-market trades, %1.").arg(rfv_span(f.first, f.last));
    if (f.left_out > 0)
        page.about += QLatin1Char(' ') + tr("Left out: grants, gifts and option exercises, %1.").arg(f.left_out);
    page.about += QLatin1Char(' ') + tr("A sale can be planned long before; the source does not say.");
    const double net = currency.isEmpty() ? f.bought_shares - f.sold_shares : f.bought - f.sold;
    page.net = rfv_row(QString(), tr("Net of all"), net, amount(net));
    page.net.tone = ui::RangeRow::Tone::Accent;
    page.net.note = QString::number(f.trades);
    for (const InsiderFlow& i : f.rows) {
        const double value = currency.isEmpty() ? i.shares : i.value;
        ui::RangeRow r = rfv_row(QString(), i.name, value, amount(value));
        r.sublabel = i.position;
        r.note = QString::number(i.trades);
        if (!i.position.isEmpty())
            r.details.append({tr("Position"), i.position});
        r.details.append({tr("Shares"), rfv_shares(i.shares)});
        if (i.last.isValid())
            r.details.append({tr("Last trade"), fmt::calendar_date(i.last)});
        page.rows.append(r);
    }
    return page;
}

void RelationshipFlowView::render_year() {
    const MoveSplit& y = year_;
    const bool sector = std::isfinite(y.sector_part);
    const bool both_charts = y.ok && year_card_->height() >= kRfvTall;
    QStringList names;
    QVector<double> values;
    if (y.ok) {
        names = {tr("Market")};
        values = {y.market};
        if (sector) {
            names.append(tr("Sector"));
            values.append(y.sector_part);
        }
        names.append(tr("Own"));
        values.append(y.own);
    }
    bridge_->set_data(names, values);
    bridge_->set_waterfall_total(true, tr("Year"));
    const QString why = data_.correlation.present ? QString() : not_here(section::kCorrelation);
    bridge_->set_state(y.ok ? ui::PaintedChart::Ready : ui::PaintedChart::Empty,
                       !why.isEmpty()               ? why
                       : !data_.correlation.present ? tr("No price history to compare with an index.")
                       : y.days < kMinMoveDays
                           ? tr("Needs %1 days of prices; %2 are there.").arg(kMinMoveDays).arg(y.days)
                           : tr("No index to compare with."));
    year_header_->set_badge(y.ok ? tr("%1, dividends included").arg(fmt::pct(y.total, 1)) : QString());

    QString about;
    if (y.ok) {
        about = tr("An estimate: beta %1 to %2, which made %3.")
                    .arg(fmt::number(y.beta, 2), y.index_name, fmt::pct(y.index_return, 1));
        if (sector)
            about += QLatin1Char(' ') + tr("Sector: what %1 did beyond the index.").arg(y.sector_name);
        if (!both_charts)
            about += QLatin1Char(' ') +
                     tr("The index explains %1 of the day-to-day moves.").arg(fmt::pct(y.market_explains, 0, false));
    }
    year_caption_->setText(about);
    year_caption_->setVisible(y.ok);

    QVector<ui::BarSeries> parts;
    if (y.ok) {
        parts.append({tr("Market"), {y.market_explains}, ui::colors::chart_color(1)});
        if (sector)
            parts.append({tr("Sector"), {y.sector_explains}, ui::colors::chart_color(3)});
        parts.append({tr("Own"), {y.own_explains}, QColor(ui::colors::TEXT_TERTIARY())});
    }
    explains_->set_categories({tr("Daily moves")});
    explains_->set_series(parts);
    explains_->setVisible(both_charts);
}

void RelationshipFlowView::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    render();
}

void RelationshipFlowView::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(e);
}

void RelationshipFlowView::retranslate() {
    insiders_header_->set_title(tr("Insiders"));
    year_header_->set_title(tr("The year's move"));
    institutions_btn_->setText(tr("INSTITUTIONS"));
    funds_btn_->setText(tr("FUNDS"));
    insiders_btn_->setText(tr("INSIDERS"));
    const QString apart =
        tr("Institutions and funds are not added up: a fund's shares are also in its manager's report.");
    institutions_btn_->setToolTip(apart);
    funds_btn_->setToolTip(apart);
    const QString dividends = tr("The company's return includes dividends, the level of most indexes does not: the "
                                 "market's part is then a little too small and its own a little too large.");
    year_header_->setToolTip(dividends);
    year_caption_->setToolTip(dividends);
    for (ui::RangeRows* r : {first_rows_, insider_rows_})
        r->set_range_names(tr("Sold … bought"), QString());
    first_rows_->setAccessibleName(tr("Who bought and who sold, by size"));
    insider_rows_->setAccessibleName(tr("What each insider bought and sold in the open market"));
    bridge_->setAccessibleName(tr("The year's move split into market, sector and own"));
    explains_->setAccessibleName(tr("What explains the day-to-day moves"));
    render();
}

} // namespace fincept::relmap
