#include "screens/dashboard/widgets/CurrencyStrengthView.h"

#include "ui/charts/BarChart.h"
#include "ui/formatting/FormatWidgets.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"

#include <QEvent>
#include <QLabel>
#include <QVBoxLayout>

#include <utility>

namespace fincept::screens::widgets {

namespace {
namespace fmt = fincept::ui::formatting;
}

CurrencyStrengthView::CurrencyStrengthView(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("csvRoot"));
    setStyleSheet(
        QStringLiteral("QLabel#csvNote{color:%1;background:transparent;font-size:%2px;padding:0 6px 2px 6px;}")
            .arg(ui::colors::TEXT_TERTIARY())
            .arg(ui::fonts::px(-4))); // the only sheet, before any child exists
    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(2);
    bars_ = new ui::BarChart(this);
    bars_->set_orientation(Qt::Horizontal);
    bars_->set_signed_colors(true);
    bars_->set_show_values(true);
    bars_->set_value_formatter([](double p) { return fmt::pct(p, 2); });
    v->addWidget(bars_, 1);
    note_ = new QLabel(this);
    note_->setObjectName(QStringLiteral("csvNote"));
    note_->setTextFormat(Qt::PlainText);
    note_->setWordWrap(true);
    v->addWidget(note_);
    fmt::on_format_changed(this, [this]() { render(); });
    render();
}

void CurrencyStrengthView::set_board(const services::CurrencyBoard& board) {
    board_ = board;
    render();
}

void CurrencyStrengthView::render() {
    bars_->setAccessibleName(tr("Currency strength"));
    QStringList codes;
    QVector<double> strength;
    for (const services::CurrencyStrength& c : std::as_const(board_.currencies)) {
        codes.append(c.code);
        strength.append(c.percent);
    }
    bars_->set_data(codes, strength, tr("Average move against the others"));
    bars_->set_state(codes.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready,
                     tr("Needs the quotes of three currencies."));
    QStringList notes;
    if (!codes.isEmpty()) {
        notes.append(tr("Latest session, average move against each of the others"));
        if (board_.widest > 0)
            notes.append(tr("widest gap: %1 against %2, %3").arg(codes.first(), codes.last(), fmt::pct(board_.widest)));
    }
    if (!board_.missing.isEmpty())
        notes.append(tr("no quote: %1").arg(board_.missing.join(QStringLiteral(", "))));
    note_->setText(notes.join(QStringLiteral("  ·  ")));
    note_->setVisible(!notes.isEmpty());
}

void CurrencyStrengthView::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        render();
    QWidget::changeEvent(e);
}

} // namespace fincept::screens::widgets
