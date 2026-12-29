#include "screens/crypto_center/panels/AllocationPanel.h"

#include "ui/charts/DonutChart.h"
#include "ui/formatting/FormatWidgets.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/InsightList.h"
#include "ui/widgets/PanelHeader.h"

#include <QEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QMetaObject>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::screens::panels {

namespace fmt = fincept::ui::formatting;
namespace colors = fincept::ui::colors;
namespace wallet = fincept::wallet;

namespace {

QString alp_sheet() {
    return QStringLiteral("#alpCard{background:%1;border:1px solid %2;}")
        .arg(colors::BG_SURFACE(), colors::BORDER_DIM());
}

} // namespace

AllocationPanel::AllocationPanel(QWidget* parent) : QWidget(parent) {
    setStyleSheet(alp_sheet()); // the only sheet, before any child exists

    auto* row = new QHBoxLayout(this);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(4);
    const auto card = [this](ui::PanelHeader** header, QVBoxLayout** inner) {
        auto* frame = new QFrame(this);
        frame->setObjectName(QStringLiteral("alpCard"));
        auto* v = new QVBoxLayout(frame);
        v->setContentsMargins(1, 1, 1, 1);
        v->setSpacing(0);
        *header = new ui::PanelHeader(QString(), frame);
        v->addWidget(*header);
        *inner = v;
        return frame;
    };
    QVBoxLayout* inner = nullptr;
    row->addWidget(card(&parts_header_, &inner), 5);
    parts_ = new ui::DonutChart(this);
    parts_->setMinimumHeight(200);
    parts_->setContentsMargins(8, 8, 8, 8);
    parts_->set_max_slices(7);
    parts_->set_value_formatter([](double v) { return fmt::money(v, QStringLiteral("USD")); });
    inner->addWidget(parts_, 1);

    row->addWidget(card(&readings_header_, &inner), 4);
    readings_ = new ui::InsightList(this);
    inner->addWidget(readings_);
    inner->addStretch(1);

    fmt::on_format_changed(this, [this]() { render(); });
    retranslate();
}

void AllocationPanel::set_holdings(const wallet::WalletBalance& balance, const QHash<QString, double>& price_usd) {
    balance_ = balance;
    price_usd_ = price_usd;
    render_soon();
}

void AllocationPanel::render_soon() {
    if (queued_)
        return;
    queued_ = true;
    QMetaObject::invokeMethod(
        this,
        [this]() {
            queued_ = false;
            render();
        },
        Qt::QueuedConnection);
}

void AllocationPanel::render() {
    dirty_ = true;
    if (!isVisible())
        return;
    dirty_ = false;
    const wallet::Allocation a = wallet::allocation(balance_, price_usd_);

    // In an order that prices do not change, so that a token keeps its colour; the chart sorts by size itself.
    QVector<wallet::HoldingShare> holdings = a.holdings;
    std::sort(holdings.begin(), holdings.end(), [](const wallet::HoldingShare& x, const wallet::HoldingShare& y) {
        return x.symbol != y.symbol ? x.symbol < y.symbol : x.mint < y.mint;
    });
    QVector<ui::DonutSlice> slices;
    for (const wallet::HoldingShare& h : std::as_const(holdings)) {
        ui::DonutSlice s;
        s.id = h.mint;
        s.label = h.symbol;
        s.value = h.usd;
        slices.append(s);
    }
    const bool any = a.usd > 0;
    parts_->set_slices(any ? slices : QVector<ui::DonutSlice>{});
    if (any)
        parts_->set_center_text(a.holdings.first().symbol, fmt::fraction_pct(a.holdings.first().share, 0, false));
    parts_->set_state(any ? ui::PaintedChart::Ready : ui::PaintedChart::Empty,
                      a.without_price.isEmpty() ? tr("Nothing to show: the wallet is empty or not connected.")
                                                : tr("No holding has a price yet."));
    QStringList said;
    for (const wallet::HoldingShare& h : a.holdings)
        said << QStringLiteral("%1: %2").arg(h.symbol, fmt::fraction_pct(h.share, 1, false));
    parts_->setAccessibleDescription(said.join(QLatin1Char('\n')));
    parts_header_->set_badge(any ? fmt::money(a.usd, QStringLiteral("USD")) : QString());
    render_readings(a);
}

void AllocationPanel::render_readings(const wallet::Allocation& a) {
    using Tone = ui::Insight::Tone;
    QVector<ui::Insight> out;
    const auto add = [&out](double weight, Tone tone, const QString& headline, const QString& detail) {
        ui::Insight i;
        i.weight = weight;
        i.tone = tone;
        i.headline = headline;
        i.detail = detail;
        out.append(i);
    };
    if (a.usd > 0) {
        const wallet::HoldingShare& top = a.holdings.first();
        add(4, top.share >= 0.5 && !top.dollar ? Tone::Caution : Tone::Neutral,
            tr("Largest holding: %1, %2 of the wallet.").arg(top.symbol, fmt::fraction_pct(top.share, 1, false)),
            top.dollar
                ? tr("It is made to stay at one dollar.")
                : tr("If it falls by 10%, the wallet loses %1.").arg(fmt::fraction_pct(0.1 * top.share, 1, false)));
        if (a.dollar_share > (top.dollar ? top.share : 0))
            add(3.5, Tone::Neutral,
                tr("In tokens made to stay at one dollar: %1.").arg(fmt::fraction_pct(a.dollar_share, 1, false)),
                tr("USDC and USDT. The rest moves with its own prices."));
        if (a.holdings.size() >= 3)
            add(3, Tone::Neutral,
                tr("Spread as widely as %1 equal holdings would be.").arg(fmt::number(a.effective(), 1)),
                tr("Holdings with a price: %1.").arg(a.holdings.size()));
    }
    if (!a.without_price.isEmpty())
        add(2, Tone::Caution,
            tr("Left out, without a price: %1.").arg(a.without_price.mid(0, 8).join(QStringLiteral(", "))),
            a.without_price.size() > 8
                ? tr("And %1 more. The shares of the others look larger than they are.").arg(a.without_price.size() - 8)
                : tr("The shares of the others look larger than they are."));
    if (a.unknown > 0)
        add(1, Tone::Neutral, tr("Left out, not on the verified list: %1.").arg(a.unknown),
            tr("Anybody can make a token and set its price by trading with themselves."));
    readings_->set_insights(out);
    readings_->set_empty_text(tr("The readings follow with the holdings and their prices."));
}

void AllocationPanel::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    if (dirty_)
        render();
}

void AllocationPanel::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(e);
}

void AllocationPanel::retranslate() {
    parts_header_->set_title(tr("Allocation"));
    readings_header_->set_title(tr("What stands out"));
    parts_->set_other_label(tr("Other"));
    parts_->setAccessibleName(tr("Allocation of the wallet"));
    readings_->setAccessibleName(tr("What stands out"));
    render();
}

} // namespace fincept::screens::panels
