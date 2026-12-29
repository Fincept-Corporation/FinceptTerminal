// src/screens/equity_research/EquityIncomeFlowPanel.cpp
#include "screens/equity_research/EquityIncomeFlowPanel.h"

#include "ui/charts/BarChart.h"
#include "ui/charts/SankeyChart.h"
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
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QStringList>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::screens {

namespace fmt = fincept::ui::formatting;
namespace eq = fincept::services::equity;
using eq::FlowLine;

namespace {

constexpr int kEiflMaxPeriods = 9;

QString eifl_sheet() {
    using namespace fincept::ui;
    return QStringLiteral("#eiflRoot,QWidget#eiflBody{background:%1;}"
                          "QWidget#eiflBar{background:%2;border:1px solid %3;}"
                          "QFrame#eiflCard{background:%2;border:1px solid %3;}"
                          "QScrollArea#eiflScroll,QWidget#eiflTable{background:transparent;border:none;}"
                          "QLabel{background:transparent;}")
               .arg(colors::BG_BASE(), colors::BG_SURFACE(), colors::BORDER_DIM()) +
           QStringLiteral("QLabel#eiflKey,QLabel#eiflHead,QLabel#eiflNote{color:%1;font-size:%2px;}"
                          "QLabel#eiflName{color:%3;font-size:%4px;}"
                          "QLabel#eiflCell{color:%3;font-size:%4px;font-weight:600;}")
               .arg(colors::TEXT_TERTIARY(), fonts::px(-3), colors::TEXT_PRIMARY(), fonts::px(-2)) +
           QStringLiteral("QPushButton#eiflPeriod{background:transparent;color:%1;border:1px solid transparent;"
                          "padding:3px 9px;font-size:%2px;font-weight:600;}"
                          "QPushButton#eiflPeriod:hover{color:%3;background:%4;}"
                          "QPushButton#eiflPeriod:checked{color:%5;border:1px solid %5;}")
               .arg(colors::TEXT_SECONDARY(), fonts::px(-3), colors::TEXT_PRIMARY(), colors::BG_HOVER(),
                    colors::AMBER());
}

QString eifl_pct(double fraction) {
    return fmt::fraction_pct(fraction, 1, false);
}
QString eifl_change(double fraction) {
    return fmt::fraction_pct(fraction, 1);
}

/// New ÷ old − 1; NaN without a positive base.
double eifl_growth(double now, double before) {
    return before > 0 ? now / before - 1 : std::nan("");
}

} // namespace

EquityIncomeFlowPanel::EquityIncomeFlowPanel(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("eiflRoot"));
    setAttribute(Qt::WA_StyledBackground, true);
    setStyleSheet(eifl_sheet()); // the only sheet, before any child exists

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(4, 4, 4, 4);
    root->setSpacing(4);

    bar_ = new QWidget(this);
    bar_->setObjectName(QStringLiteral("eiflBar"));
    bar_->setAttribute(Qt::WA_StyledBackground, true);
    auto* bl = new QHBoxLayout(bar_);
    bl->setContentsMargins(12, 4, 12, 4);
    bl->setSpacing(4);
    bar_label_ = new QLabel(bar_);
    bar_label_->setObjectName(QStringLiteral("eiflKey"));
    bl->addWidget(bar_label_);
    bl->addSpacing(6);
    bar_buttons_ = new QHBoxLayout;
    bar_buttons_->setSpacing(2);
    bl->addLayout(bar_buttons_);
    bl->addStretch(1);
    against_ = new QLabel(bar_);
    against_->setObjectName(QStringLiteral("eiflKey"));
    bl->addWidget(against_);
    root->addWidget(bar_);

    // In a short or narrow tab the cards keep a readable size and the page scrolls.
    auto* scroll = new QScrollArea(this);
    scroll->setObjectName(QStringLiteral("eiflScroll"));
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* body = new QWidget;
    body->setObjectName(QStringLiteral("eiflBody"));
    cards_ = new QBoxLayout(QBoxLayout::LeftToRight, body);
    cards_->setContentsMargins(0, 0, 0, 0);
    cards_->setSpacing(4);
    scroll->setWidget(body);
    root->addWidget(scroll, 1);

    const auto card = [body](ui::PanelHeader** header, QVBoxLayout** inner) {
        auto* frame = new QFrame(body);
        frame->setObjectName(QStringLiteral("eiflCard"));
        auto* v = new QVBoxLayout(frame);
        v->setContentsMargins(1, 1, 1, 1);
        v->setSpacing(0);
        *header = new ui::PanelHeader(QString(), frame);
        v->addWidget(*header);
        *inner = v;
        return frame;
    };

    QVBoxLayout* inner = nullptr;
    cards_->addWidget(card(&flow_header_, &inner), 5);
    flow_chart_ = new ui::SankeyChart(body);
    flow_chart_->setContentsMargins(12, 6, 10, 4);
    flow_chart_->installEventFilter(this);
    inner->addWidget(flow_chart_, 1);
    flow_note_ = new QLabel(body);
    flow_note_->setObjectName(QStringLiteral("eiflNote"));
    flow_note_->setWordWrap(true);
    flow_note_->setContentsMargins(12, 2, 12, 8);
    inner->addWidget(flow_note_);

    side_ = new QBoxLayout(QBoxLayout::TopToBottom);
    side_->setSpacing(4);
    cards_->addLayout(side_, 3);
    side_->addWidget(card(&share_header_, &inner), 3);
    share_chart_ = new ui::BarChart(body);
    share_chart_->set_mode(ui::BarChart::Mode::Waterfall);
    share_chart_->set_show_values(true);
    share_chart_->setContentsMargins(8, 6, 8, 2);
    share_chart_->set_value_formatter([](double v) { return fmt::fraction_pct(v, 1); });
    inner->addWidget(share_chart_, 1);
    share_note_ = new QLabel(body);
    share_note_->setObjectName(QStringLiteral("eiflNote"));
    share_note_->setWordWrap(true);
    share_note_->setContentsMargins(12, 2, 12, 2);
    inner->addWidget(share_note_);
    share_table_ = new QWidget(body);
    share_table_->setObjectName(QStringLiteral("eiflTable"));
    auto* grid = new QGridLayout(share_table_);
    grid->setContentsMargins(12, 4, 12, 10);
    grid->setHorizontalSpacing(14);
    grid->setVerticalSpacing(3);
    grid->setColumnStretch(0, 1);
    const auto label = [this](const char* name, Qt::Alignment align) {
        auto* l = new QLabel(share_table_);
        l->setObjectName(QString::fromLatin1(name));
        l->setAlignment(align | Qt::AlignVCenter);
        return l;
    };
    for (int c = 0; c < 3; ++c)
        grid->addWidget(heads_[c] = label("eiflHead", Qt::AlignRight), 0, c + 1);
    for (int r = 0; r < kFactors; ++r) {
        grid->addWidget(names_[r] = label("eiflName", Qt::AlignLeft), r + 1, 0);
        for (int c = 0; c < 3; ++c)
            grid->addWidget(cells_[r][c] = label("eiflCell", Qt::AlignRight), r + 1, c + 1);
    }
    inner->addWidget(share_table_);

    side_->addWidget(card(&readings_header_, &inner), 2);
    readings_ = new ui::InsightList(body);
    inner->addWidget(readings_);
    inner->addStretch(1);

    fit();
    connect(&ui::ThemeManager::instance(), &ui::ThemeManager::appearance_settled, this, [this]() {
        fit();
        place_notes();
    });
    fmt::on_format_changed(this, [this]() { render(); });
    retranslate();
}

/// Sizes that follow the font.
void EquityIncomeFlowPanel::fit() {
    flow_chart_->setMinimumHeight(ui::metrics::width(360));
    share_chart_->setMinimumHeight(ui::metrics::width(170));
}

void EquityIncomeFlowPanel::set_statements(const QVector<Period>& periods, eq::IncomeLayout layout,
                                           const QString& currency, int selected) {
    periods_ = periods;
    layout_ = layout;
    currency_ = currency;
    selected_ = selected >= 0 && selected < periods_.size() ? selected : static_cast<int>(periods_.size()) - 1;
    build_periods();
    render();
}

void EquityIncomeFlowPanel::set_selected(int index) {
    if (index < 0 || index >= periods_.size() || index == selected_)
        return;
    selected_ = index;
    render();
}

void EquityIncomeFlowPanel::build_periods() {
    for (QPushButton* b : std::as_const(buttons_)) {
        bar_buttons_->removeWidget(b);
        b->hide();
        b->deleteLater(); // not at once: this may run inside the click of one of them
    }
    buttons_.clear();
    // The latest ones: a long history would push the bar wider than the tab.
    const int first = std::max(0, static_cast<int>(periods_.size()) - kEiflMaxPeriods);
    for (int i = first; i < periods_.size(); ++i) {
        auto* b = new QPushButton(periods_.at(i).label, bar_);
        b->setObjectName(QStringLiteral("eiflPeriod"));
        b->setCheckable(true);
        b->setCursor(Qt::PointingHandCursor);
        b->setToolTip(periods_.at(i).about);
        b->setProperty("period", i);
        connect(b, &QPushButton::clicked, this, [this, i]() {
            set_selected(i);
            for (QPushButton* other : std::as_const(buttons_))
                other->setChecked(other->property("period").toInt() == selected_);
            emit period_selected(i);
        });
        bar_buttons_->addWidget(b);
        buttons_.append(b);
    }
}

QString EquityIncomeFlowPanel::label_of(int period) const {
    return period >= 0 && period < periods_.size() ? periods_.at(period).label : QString();
}

QString EquityIncomeFlowPanel::of_hundred(double fraction) const {
    return fmt::money(100 * fraction, currency_);
}

void EquityIncomeFlowPanel::render() {
    const bool any = selected_ >= 0 && selected_ < periods_.size();
    const int before = any ? periods_.at(selected_).year_ago : -1;
    now_ = any ? eq::income_lines(periods_.at(selected_).lines, layout_) : eq::IncomeLines();
    year_ago_ = before >= 0 && before < periods_.size() ? eq::income_lines(periods_.at(before).lines, layout_)
                                                        : eq::IncomeLines();
    flow_ = eq::income_flow(now_, year_ago_);
    for (QPushButton* b : std::as_const(buttons_))
        b->setChecked(b->property("period").toInt() == selected_);
    against_->setText(!any         ? QString()
                      : before < 0 ? tr("a year earlier: not on file")
                                   : tr("compared with %1").arg(label_of(before)));
    render_flow();
    render_per_share();
    render_readings();
}

void EquityIncomeFlowPanel::render_flow() {
    flow_header_->set_title(tr("Where each %1 of revenue goes").arg(fmt::money(100, currency_, fmt::Compact::None, 0)));
    flow_header_->set_badge(label_of(selected_));
    const QString ccy = currency_;
    flow_chart_->set_value_formatter([ccy](double v) { return fmt::money(v, ccy, fmt::Compact::FromSettings); });
    place_notes();
    using Status = eq::IncomeFlow::Status;
    const bool ok = flow_.status == Status::Ok;
    flow_chart_->set_state(ok ? ui::PaintedChart::Ready : ui::PaintedChart::Empty,
                           periods_.isEmpty()                  ? tr("No income statement on file.")
                           : flow_.status == Status::NoRevenue ? tr("No revenue is reported for this period.")
                                                               : tr("The net income of this period is not reported."));
    const int before = selected_ >= 0 && selected_ < periods_.size() ? periods_.at(selected_).year_ago : -1;
    QString note =
        before >= 0
            ? tr("Amount, part of revenue and its change against %1 in percentage points.").arg(label_of(before))
            : tr("Amount and part of revenue.");
    if (flow_.find(FlowLine::NetLoss) >= 0)
        note += QLatin1Char(' ') +
                tr("The net loss is what revenue did not cover: money the company had before or raised.");
    flow_note_->setText(note);
    flow_note_->setVisible(ok);
}

void EquityIncomeFlowPanel::place_notes() {
    QVector<ui::SankeyNode> nodes;
    QVector<ui::SankeyLink> links;
    int last = 1;
    for (const eq::FlowNode& n : std::as_const(flow_.nodes))
        last = std::max(last, n.column);
    QVector<bool> flows_on(flow_.nodes.size(), false);
    for (const eq::FlowLink& l : std::as_const(flow_.links))
        flows_on[l.from] = true;
    // The chart writes the amount and, where the column has room for all of it, the note. So the
    // longest form that fits is handed over: first for the last column, whose texts take their room
    // from the others.
    const QFontMetricsF label_font(ui::chart_style::font(-3, QFont::DemiBold));
    const QFontMetricsF note_font(ui::chart_style::font(-4));
    const qreal width = flow_chart_->contentsRect().width();
    const auto text_width = [&](const eq::FlowNode& n, const QString& note) {
        return note_font.horizontalAdvance(flow_chart_->format_value(n.amount) + QStringLiteral("  ") + note);
    };
    const auto forms = [](const eq::FlowNode& n, bool sum) {
        const double change = n.share - n.prior_share;
        const double growth = eifl_growth(n.amount, n.prior);
        if (n.line == FlowLine::Revenue)
            return QStringList{std::isfinite(growth) ? eifl_change(growth) : QString()};
        const QString share = eifl_pct(n.share);
        // A sum of costs fans out into its parts, so the band leaving it climbs under a longer text.
        // The parts beside it carry the changes.
        return !sum && std::abs(change) >= 0.0005
                   ? QStringList{share + QStringLiteral("  ") + fmt::pp(100 * change, 1), share}
                   : QStringList{share};
    };
    const auto pick = [&](const eq::FlowNode& n, qreal room, bool sum = false) {
        const QStringList all = forms(n, sum);
        for (const QString& form : all) {
            if (text_width(n, form) <= room)
                return form;
        }
        return QString();
    };
    const qreal widest = width * 0.3;
    qreal margin = 0;
    for (const eq::FlowNode& n : std::as_const(flow_.nodes)) {
        if (n.column == last)
            margin = std::max({margin, label_font.horizontalAdvance(line_text(n.line, n.inflow)),
                               text_width(n, pick(n, widest - 8))});
    }
    margin = std::min(margin + 11, widest);
    const qreal step = (width - 19 - margin) / last;
    for (int i = 0; i < flow_.nodes.size(); ++i) {
        const eq::FlowNode& n = flow_.nodes.at(i);
        ui::SankeyNode s;
        s.label = line_text(n.line, n.inflow);
        if (n.line == FlowLine::CreditAndOther && !n.inflow && n.column < last &&
            label_font.horizontalAdvance(s.label) > step - 25)
            s.label = tr("Credit losses etc."); // whole rather than cut
        s.column = n.column;
        switch (n.line) {
            case FlowLine::Revenue:
                s.role = ui::ChartColorRole::Accent;
                break;
            case FlowLine::GrossProfit:
            case FlowLine::OperatingIncome:
            case FlowLine::PretaxIncome:
            case FlowLine::NetIncome:
            case FlowLine::NetInterest:
                s.role = ui::ChartColorRole::Positive;
                break;
            case FlowLine::InterestReceived:
            case FlowLine::Premiums:
                s.role = ui::ChartColorRole::Info;
                break;
            case FlowLine::NetLoss:
                s.role = ui::ChartColorRole::Negative;
                break;
            default:
                s.role = n.inflow ? ui::ChartColorRole::Info : ui::ChartColorRole::Negative;
                break;
        }
        s.note = pick(n,
                      n.column == last ? margin - 7
                      : flows_on.at(i) ? step - 10
                                       : step - 25,
                      flows_on.at(i) && n.line == FlowLine::OperatingCosts);
        nodes.append(s);
    }
    links.reserve(flow_.links.size());
    for (const eq::FlowLink& l : std::as_const(flow_.links))
        links.append({l.from, l.to, l.amount});
    flow_chart_->set_flow(nodes, links);
}

bool EquityIncomeFlowPanel::eventFilter(QObject* watched, QEvent* e) {
    if (watched == flow_chart_ && e->type() == QEvent::Resize)
        place_notes();
    return QWidget::eventFilter(watched, e);
}

void EquityIncomeFlowPanel::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    // Wide: the flow beside the rest. Narrower: the flow over the full width, the rest under it, and
    // under each other in a really narrow tab.
    const bool beside = width() >= ui::metrics::width(1000);
    const bool pair = !beside && width() >= ui::metrics::width(700);
    const auto cards = beside ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom;
    const auto side = pair ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom;
    if (cards_->direction() != cards)
        cards_->setDirection(cards);
    if (side_->direction() != side)
        side_->setDirection(side);
}

void EquityIncomeFlowPanel::render_per_share() {
    using Status = eq::EpsDrivers::Status;
    const bool any = selected_ >= 0 && selected_ < periods_.size();
    const int before = any ? periods_.at(selected_).year_ago : -1;
    const eq::EpsDrivers d = eq::eps_drivers(now_, year_ago_);
    share_header_->set_badge(before >= 0 ? tr("%1 against %2").arg(label_of(selected_), label_of(before)) : QString());
    QString why;
    switch (d.status) {
        case Status::Ok:
            break;
        case Status::NotReported:
            why = !any         ? tr("No income statement on file.")
                  : before < 0 ? tr("The same period a year earlier is not on file.")
                               : tr("Needs revenue, net income and the number of shares of both periods.");
            break;
        case Status::Loss:
            why = tr("%1 was a loss: there is no growth rate to split.").arg(label_of(selected_));
            break;
        case Status::LossBefore:
            why = tr("%1 was a loss: there is no growth rate to split.").arg(label_of(before));
            break;
        case Status::ShareBreak:
            why = tr("The number of shares went from %1 to %2. That looks like a stock split the older accounts do not "
                     "reflect, so earnings per share cannot be compared.")
                      .arg(fmt::compact(d.prior_shares), fmt::compact(d.shares));
            break;
    }
    if (d.status == Status::Ok) {
        share_chart_->set_waterfall_total(true, tr("Together"));
        share_chart_->set_data({tr("Revenue"), tr("Net margin"), tr("Share count")},
                               {d.from_revenue, d.from_margin, d.from_shares});
        share_chart_->set_state(ui::PaintedChart::Ready);
    } else {
        share_chart_->clear();
        share_chart_->set_state(ui::PaintedChart::Empty, why);
    }
    // The three multiply each other. After a large growth a part is far larger than its own change.
    const bool large = d.status == Status::Ok && d.growth > 1;
    share_note_->setText(large
                             ? tr("%1 kept %2 of its revenue as net income. The three effects multiply each other, so "
                                  "after such growth each part is larger than its own change below.")
                                   .arg(label_of(before), eifl_pct(d.prior_margin))
                             : QString());
    share_note_->setVisible(large);
    share_table_->setVisible(any);

    heads_[0]->setText(label_of(before));
    heads_[1]->setText(label_of(selected_));
    heads_[2]->setText(tr("Change"));
    const auto row = [this](Factor f, const QString& was, const QString& is, const QString& change) {
        cells_[f][0]->setText(was);
        cells_[f][1]->setText(is);
        cells_[f][2]->setText(change);
    };
    const auto money = [this](double v) { return fmt::money(v, currency_, fmt::Compact::FromSettings); };
    const auto count = [](double v) { return std::isfinite(v) ? fmt::compact(v) : fmt::placeholder(); };
    const auto each = [this](double v) { return fmt::price_with_symbol(v, {currency_, 2}); };
    row(kRevenue, money(d.prior_revenue), money(d.revenue), eifl_change(eifl_growth(d.revenue, d.prior_revenue)));
    row(kMargin, eifl_pct(d.prior_margin), eifl_pct(d.margin), fmt::pp(100 * (d.margin - d.prior_margin), 1));
    row(kShares, count(d.prior_shares), count(d.shares), eifl_change(eifl_growth(d.shares, d.prior_shares)));
    row(kPerShare, each(d.prior_eps), each(d.eps), d.status == Status::Ok ? eifl_change(d.growth) : fmt::placeholder());
}

QString EquityIncomeFlowPanel::line_text(FlowLine line, bool inflow) const {
    switch (line) {
        case FlowLine::Revenue:
            return layout_ == eq::IncomeLayout::Company ? tr("Revenue") : tr("Total revenue");
        case FlowLine::GrossProfit:
            return tr("Gross profit");
        case FlowLine::OperatingIncome:
            return tr("Operating income");
        case FlowLine::PretaxIncome:
            return tr("Profit before tax");
        case FlowLine::NetIncome:
            return tr("Net income");
        case FlowLine::InterestReceived:
            return tr("Interest received");
        case FlowLine::NetInterest:
            return tr("Net interest income");
        case FlowLine::OtherRevenue:
            return !inflow                                ? tr("Trading and other losses")
                   : layout_ == eq::IncomeLayout::Insurer ? tr("Other revenue")
                                                          : tr("Fees and other income");
        case FlowLine::Premiums:
            return tr("Premiums earned");
        case FlowLine::InvestmentIncome:
            return inflow ? tr("Investment income") : tr("Investment losses");
        case FlowLine::CostOfRevenue:
            return tr("Cost of revenue");
        case FlowLine::OperatingCosts:
            return inflow ? tr("Other operating income") : tr("Operating costs");
        case FlowLine::Research:
            return tr("Research and development");
        case FlowLine::SellingAdmin:
            return tr("Selling, general, admin");
        case FlowLine::Selling:
            return tr("Selling and marketing");
        case FlowLine::Admin:
            return tr("General and admin");
        case FlowLine::Depreciation:
            return tr("Depreciation");
        case FlowLine::OtherOperating:
            return inflow ? tr("Other operating income") : tr("Other operating costs");
        case FlowLine::InterestExpense:
            return tr("Interest expense");
        case FlowLine::InterestIncome:
            return inflow ? tr("Interest income") : tr("Interest costs");
        case FlowLine::OneOff:
            return inflow ? tr("One-off gains") : tr("One-off charges");
        case FlowLine::NonOperating:
            return inflow ? tr("Interest and other income") : tr("Interest and other costs");
        case FlowLine::OtherNonOperating:
            return inflow ? tr("Other income") : tr("Other costs");
        case FlowLine::Tax:
            return inflow ? tr("Tax credit") : tr("Tax");
        case FlowLine::TaxAndOther:
            return inflow ? tr("Tax credit and other") : tr("Tax and other");
        case FlowLine::Preferred:
            return tr("Preferred dividends");
        case FlowLine::AfterTax:
            return inflow ? tr("Other items after tax") : tr("Minorities and other");
        case FlowLine::InterestPaid:
            return tr("Interest paid");
        case FlowLine::CreditLosses:
            return inflow ? tr("Credit losses released") : tr("Credit losses");
        case FlowLine::Staff:
            return tr("Staff");
        case FlowLine::Premises:
            return tr("Premises and equipment");
        case FlowLine::OutsideServices:
            return tr("Outside services");
        case FlowLine::Marketing:
            return tr("Marketing");
        case FlowLine::CreditAndOther:
            return inflow ? tr("Other income") : tr("Credit losses and other");
        case FlowLine::Claims:
            return tr("Claims and benefits");
        case FlowLine::ClaimsHandling:
            return tr("Claims handling");
        case FlowLine::OtherInsurerCosts:
            return inflow ? tr("Other income") : tr("Underwriting and other");
        case FlowLine::OtherBankCosts:
            return inflow ? tr("Other income") : tr("Other running costs");
        case FlowLine::AllCosts:
            return inflow ? tr("Other income") : tr("All costs");
        case FlowLine::NetLoss:
            return tr("Net loss");
    }
    return {};
}

QString EquityIncomeFlowPanel::sentence(const eq::IncomeFact& f, QString* basis) const {
    using Fact = eq::IncomeFact::Kind;
    const bool operating = f.line == FlowLine::OperatingIncome;
    const QString hundred = fmt::money(100, currency_, fmt::Compact::None, 0);
    switch (f.kind) {
        case Fact::Kept:
            if (std::isfinite(f.b))
                *basis = f.b >= 0 ? tr("A year earlier: %1.").arg(of_hundred(f.b))
                                  : tr("A year earlier: a loss of %1.").arg(of_hundred(-f.b));
            return tr("Of each %1 of revenue, %2 is left as net income.").arg(hundred, of_hundred(f.a));
        case Fact::Lost:
            if (std::isfinite(f.b))
                *basis = f.b >= 0 ? tr("A year earlier: a loss of %1.").arg(of_hundred(f.b))
                                  : tr("A year earlier: a profit of %1.").arg(of_hundred(-f.b));
            return tr("For each %1 of revenue the company lost %2.").arg(hundred, of_hundred(f.a));
        case Fact::CoveredLoss:
            *basis = tr("Operating loss: %1 of revenue. Interest and other income covered it.").arg(eifl_pct(f.a));
            return tr("The profit does not come from the business itself.");
        case Fact::OutsideShare:
            *basis = tr("Interest, gains on investments and other items beside the business.");
            return tr("Not from operations: %1 of the profit before tax.").arg(eifl_pct(f.a));
        case Fact::OutsideCost:
            *basis = tr("From operating income to profit before tax.");
            return tr("Interest and other costs take %1 of the operating income.").arg(eifl_pct(f.a));
        case Fact::CostShift:
            *basis = tr("%1 against a year earlier.").arg(fmt::pp(100 * f.b, 1));
            return tr("Largest shift among the costs: %1, %2 of revenue.").arg(line_text(f.line, false), eifl_pct(f.a));
        case Fact::ExtraRevenue:
            *basis = tr("The average of the year before: %1.").arg(of_hundred(f.b));
            return (operating ? tr("Of each added %1 of revenue, %2 became operating income.")
                              : tr("Of each added %1 of revenue, %2 became profit before tax."))
                .arg(hundred, of_hundred(f.a));
        case Fact::CostsFell:
            *basis = tr("Everything between revenue and that profit, against a year earlier.");
            return tr("Revenue grew %1 while all costs together fell %2.").arg(eifl_pct(f.a), eifl_pct(-f.b));
        case Fact::CostsOutran:
            *basis = tr("The costs grew faster than revenue.");
            if (f.b <= -1)
                return operating ? tr("Revenue grew %1, but operating income became a loss.").arg(eifl_pct(f.a))
                                 : tr("Revenue grew %1, but profit before tax became a loss.").arg(eifl_pct(f.a));
            return (operating ? tr("Revenue grew %1, but operating income fell %2.")
                              : tr("Revenue grew %1, but profit before tax fell %2."))
                .arg(eifl_pct(f.a), eifl_pct(-f.b));
        case Fact::FellFaster:
            *basis = tr("The costs did not fall with revenue.");
            if (f.b <= -1)
                return operating ? tr("Revenue fell %1 and operating income became a loss.").arg(eifl_pct(-f.a))
                                 : tr("Revenue fell %1 and profit before tax became a loss.").arg(eifl_pct(-f.a));
            return (operating ? tr("Revenue fell %1, operating income %2.")
                              : tr("Revenue fell %1, profit before tax %2."))
                .arg(eifl_pct(-f.a), eifl_pct(-f.b));
        case Fact::TaxRate:
            *basis = tr("At the old rate net income would have changed by %1 instead of %2.")
                         .arg(eifl_change(f.c), eifl_change(f.d));
            return (f.a < f.b ? tr("A lower tax rate lifted net income: %1 after %2.")
                              : tr("A higher tax rate held net income back: %1 after %2."))
                .arg(eifl_pct(f.a), eifl_pct(f.b));
    }
    return {};
}

void EquityIncomeFlowPanel::render_readings() {
    using Fact = eq::IncomeFact::Kind;
    using Tone = ui::Insight::Tone;
    QVector<ui::Insight> out;
    const QVector<eq::IncomeFact> facts = eq::income_facts(now_, year_ago_, flow_);
    for (const eq::IncomeFact& f : facts) {
        ui::Insight i;
        i.weight = f.weight;
        i.headline = sentence(f, &i.detail);
        switch (f.kind) {
            case Fact::Kept:
            case Fact::ExtraRevenue:
                i.tone = !std::isfinite(f.b) ? Tone::Neutral : f.a >= f.b ? Tone::Up : Tone::Down;
                break;
            case Fact::Lost:
            case Fact::CostsOutran:
            case Fact::FellFaster:
                i.tone = Tone::Down;
                break;
            case Fact::CostsFell:
                i.tone = Tone::Up;
                break;
            case Fact::CoveredLoss:
            case Fact::OutsideShare:
            case Fact::OutsideCost:
            case Fact::TaxRate:
                i.tone = Tone::Caution;
                break;
            case Fact::CostShift:
                break;
        }
        out.append(i);
    }
    readings_->set_insights(out);
    readings_->set_empty_text(tr("The readings follow when a period with revenue and net income is on file."));
}

void EquityIncomeFlowPanel::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(e);
}

void EquityIncomeFlowPanel::retranslate() {
    bar_label_->setText(tr("Period"));
    share_header_->set_title(tr("What drove earnings per share"));
    readings_header_->set_title(tr("What stands out"));
    names_[kRevenue]->setText(tr("Revenue"));
    names_[kMargin]->setText(tr("Net margin"));
    names_[kShares]->setText(tr("Shares, diluted"));
    names_[kPerShare]->setText(tr("Earnings per share"));
    names_[kPerShare]->setToolTip(
        tr("Net income to ordinary shareholders ÷ average diluted shares, in the currency of the "
           "accounts and per share as the accounts count them."));
    flow_chart_->setAccessibleName(tr("Income flow from revenue to net income"));
    share_chart_->setAccessibleName(tr("What drove earnings per share"));
    readings_->setAccessibleName(tr("What stands out"));
    render();
}

} // namespace fincept::screens
