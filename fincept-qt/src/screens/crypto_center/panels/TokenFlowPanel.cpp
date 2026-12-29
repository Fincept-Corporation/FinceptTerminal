#include "screens/crypto_center/panels/TokenFlowPanel.h"

#include "ui/charts/RangeRows.h"
#include "ui/formatting/FormatWidgets.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/InsightList.h"
#include "ui/widgets/PanelHeader.h"

#include <QEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QScrollArea>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::screens::panels {

namespace fmt = fincept::ui::formatting;
namespace colors = fincept::ui::colors;
namespace wallet = fincept::wallet;

namespace {

QString tfp_sheet() {
    return QStringLiteral("#tfpCard{background:%1;border:1px solid %2;}"
                          "QScrollArea#tfpScroll{background:transparent;border:none;}"
                          "QWidget#tfpBody{background:transparent;}"
                          "QLabel#tfpNote{color:%3;background:transparent;font-size:%4px;padding:2px 12px 6px 12px;}")
        .arg(colors::BG_SURFACE(), colors::BORDER_DIM(), colors::TEXT_TERTIARY(), ui::fonts::px(-3));
}

/// A number of tokens: large ones short, small ones with the digits that matter.
QString tfp_amount(double v) {
    v = std::abs(v);
    return v >= 1e6 ? fmt::compact(v) : fmt::quantity(v, v >= 1000 ? 0 : v >= 1 ? 2 : 6);
}

QString tfp_usd(double v) {
    return fmt::money(std::abs(v), QStringLiteral("USD"));
}

} // namespace

TokenFlowPanel::TokenFlowPanel(QWidget* parent) : QWidget(parent) {
    setStyleSheet(tfp_sheet()); // the only sheet, before any child exists

    auto* row = new QHBoxLayout(this);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(4);
    const auto card = [this](ui::PanelHeader** header, QVBoxLayout** inner) {
        auto* frame = new QFrame(this);
        frame->setObjectName(QStringLiteral("tfpCard"));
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
        area->setObjectName(QStringLiteral("tfpScroll"));
        area->setWidgetResizable(true);
        area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        area->setWidget(content);
        return area;
    };

    QVBoxLayout* inner = nullptr;
    row->addWidget(card(&flows_header_, &inner), 5);
    flows_ = new ui::RangeRows;
    flows_->set_scale(ui::RangeRows::Scale::Shared);
    flows_->set_axis_range(-100, 100);
    flows_->set_reference(0);
    flows_->set_value_formatter([](double v) { return fmt::pct(std::abs(v), 0, false); });
    inner->addWidget(scroller(this, flows_), 1);
    note_ = new QLabel(this);
    note_->setObjectName(QStringLiteral("tfpNote"));
    note_->setTextFormat(Qt::PlainText);
    note_->setWordWrap(true);
    inner->addWidget(note_);

    row->addWidget(card(&readings_header_, &inner), 4);
    auto* body = new QWidget;
    body->setObjectName(QStringLiteral("tfpBody"));
    auto* lines = new QVBoxLayout(body);
    lines->setContentsMargins(0, 2, 0, 2);
    readings_ = new ui::InsightList(body);
    lines->addWidget(readings_);
    lines->addStretch(1);
    inner->addWidget(scroller(this, body), 1);

    fmt::on_format_changed(this, [this]() { render(); });
    retranslate();
}

void TokenFlowPanel::set_activity(const QVector<wallet::ParsedActivity>& activity,
                                  const QHash<QString, wallet::TokenNow>& now) {
    listed_ = static_cast<int>(activity.size());
    read_ = wallet::token_flows(activity, now);
    render();
}

QString TokenFlowPanel::span_text() const {
    const double hours = double(read_.to_ms - read_.from_ms) / 3'600'000;
    if (hours >= 48)
        return tr("%1 days").arg(static_cast<int>(hours / 24));
    if (hours >= 2)
        return tr("%1 hours").arg(static_cast<int>(hours));
    return tr("%1 min").arg(std::max(1, static_cast<int>(hours * 60)));
}

void TokenFlowPanel::render() {
    dirty_ = true;
    if (!isVisible())
        return;
    dirty_ = false;
    QVector<ui::RangeRow> rows;
    for (const wallet::TokenFlow& t : std::as_const(read_.tokens)) {
        ui::RangeRow r;
        r.label = t.symbol;
        r.box_low = std::min(0.0, 100 * t.lean());
        r.box_high = std::max(0.0, 100 * t.lean());
        r.current = 100 * t.lean();
        r.tone = t.net() > 0   ? ui::RangeRow::Tone::Up
                 : t.net() < 0 ? ui::RangeRow::Tone::Down
                               : ui::RangeRow::Tone::Neutral;
        r.value_text = (t.net() > 0   ? QStringLiteral("+")
                        : t.net() < 0 ? QStringLiteral("-")
                                      : QString()) +
                       tfp_amount(t.net());
        r.note = std::isfinite(t.net_usd()) ? tfp_usd(t.net_usd()) : tr("no price");
        r.details.append({tr("Came in"), tr("%1 (transactions: %2)").arg(tfp_amount(t.in)).arg(t.times_in)});
        r.details.append({tr("Left"), tr("%1 (transactions: %2)").arg(tfp_amount(t.out)).arg(t.times_out)});
        if (std::isfinite(t.now.held))
            r.details.append({tr("Held now"), tfp_amount(t.now.held)});
        rows.append(r);
    }
    flows_->set_rows(rows);
    flows_->set_state(rows.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready,
                      listed_ == 0       ? tr("The flows follow with the list of transactions.")
                      : read_.unread > 0 ? tr("None of these transactions names a token and an amount. Without a "
                                              "Helius API key in Settings none ever does.")
                                         : tr("No recorded transaction moved a token."));
    flows_header_->set_badge(rows.isEmpty() ? QString()
                             : read_.to_ms > read_.from_ms
                                 ? tr("transactions: %1, over %2").arg(read_.counted).arg(span_text())
                                 : tr("transactions: %1").arg(read_.counted));
    note_->setVisible(!rows.isEmpty());
    render_readings();
}

void TokenFlowPanel::render_readings() {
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
    // Tokens can only be compared by their value; the ones without a price are in the list.
    const wallet::TokenFlow* most_in = nullptr;
    const wallet::TokenFlow* most_out = nullptr;
    for (const wallet::TokenFlow& t : std::as_const(read_.tokens)) {
        const double usd = t.net_usd();
        if (usd > 0 && (!most_in || usd > most_in->net_usd()))
            most_in = &t;
        if (usd < 0 && (!most_out || usd < most_out->net_usd()))
            most_out = &t;
    }
    if (most_in) {
        const double part = most_in->share_of_held();
        add(4, Tone::Up,
            tr("Most came in by value: %1 %2, worth %3 today.")
                .arg(tfp_amount(most_in->net()), most_in->symbol, tfp_usd(most_in->net_usd())),
            std::isfinite(part)
                ? tr("That is %1 of what the wallet holds of it now.").arg(fmt::fraction_pct(part, 0, false))
                : QString());
    }
    if (most_out)
        add(3, Tone::Down,
            tr("Most left by value: %1 %2, worth %3 today.")
                .arg(tfp_amount(most_out->net()), most_out->symbol, tfp_usd(most_out->net_usd())),
            most_out->now.held > 0 ? tr("The wallet still holds %1.").arg(tfp_amount(most_out->now.held)) : QString());
    if (read_.received_usd > 0 || read_.sent_usd > 0)
        add(2, Tone::Neutral,
            tr("Transfers without the swaps: %1 received, %2 sent.")
                .arg(tfp_usd(read_.received_usd), tfp_usd(read_.sent_usd)),
            read_.transfers_without_price > 0
                ? tr("At today's prices. Transfers of tokens without a price, not included: %1.")
                      .arg(read_.transfers_without_price)
                : tr("At today's prices."));
    if (read_.unread > 0 && read_.counted > 0)
        add(1, Tone::Caution, tr("Without token details: %1 of %2 transactions.").arg(read_.unread).arg(listed_),
            tr("They are missing from the figures above."));
    readings_->set_insights(out);
    readings_->set_empty_text(tr("The readings need transactions of tokens that have a price."));
}

void TokenFlowPanel::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    if (dirty_)
        render();
}

void TokenFlowPanel::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(e);
}

void TokenFlowPanel::retranslate() {
    flows_header_->set_title(tr("What came in and what left"));
    readings_header_->set_title(tr("What stands out"));
    flows_->set_headings(tr("Token"), tr("Only left … only came in"), tr("Net"), tr("Worth today"));
    flows_->set_range_names(QString(), tr("Balance of both"));
    note_->setText(
        tr("A swap counts as one token leaving and another coming in. Only the first movement of a transaction is "
           "recorded, amounts are rounded, and network fees are not included."));
    flows_->setAccessibleName(tr("Net flow of every token"));
    readings_->setAccessibleName(tr("What stands out"));
    render();
}

} // namespace fincept::screens::panels
