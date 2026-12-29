#include "SurfaceReadView.h"

#include "screens/derivatives/DerivOddsPanel.h"
#include "screens/economics/panels/CurveMovesPanel.h"
#include "services/options/DerivMarketData.h"
#include "ui/theme/Theme.h"

#include <QEvent>
#include <QLabel>
#include <QStackedWidget>
#include <QVBoxLayout>

#include <cstdlib>

namespace fincept::surface {

namespace {

constexpr int kSrvUsualDays = 30; // the expiry the odds page opens on is the one nearest to this

/// The screen paints every QWidget in its base colour; inside the cards that would leave dark boxes.
QString srv_sheet() {
    return QStringLiteral("#srvRoot{background:%1;}#srvRoot QWidget{background:transparent;}"
                          "#srvRoot QLabel#srvNote{color:%2;font-size:%3px;padding:4px 8px;}"
                          "#srvRoot QLabel#srvTitle{color:%4;font-size:%5px;font-weight:bold;}"
                          "#srvRoot QLabel#srvWhy{color:%6;}#srvRoot QLabel#srvHow{color:%7;}")
        .arg(ui::colors::BG_BASE(), ui::colors::WARNING())
        .arg(ui::fonts::px(-3))
        .arg(ui::colors::TEXT_PRIMARY())
        .arg(ui::fonts::px(3))
        .arg(ui::colors::TEXT_SECONDARY(), ui::colors::INFO());
}

} // namespace

SurfaceReadView::SurfaceReadView(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("srvRoot"));
    setAttribute(Qt::WA_StyledBackground, true);
    setStyleSheet(srv_sheet()); // the only sheet, before any child exists
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    pages_ = new QStackedWidget(this);
    sample_ = new QWidget(pages_);
    auto* lines = new QVBoxLayout(sample_);
    lines->setContentsMargins(24, 24, 24, 24);
    lines->setSpacing(10);
    lines->addStretch(1);
    const auto line = [this, lines](const char* name) {
        auto* label = new QLabel(sample_);
        label->setObjectName(QString::fromLatin1(name));
        label->setAlignment(Qt::AlignCenter);
        label->setTextFormat(Qt::PlainText);
        label->setWordWrap(true); // over the full width, so that nothing is cut
        lines->addWidget(label);
        return label;
    };
    sample_title_ = line("srvTitle");
    sample_why_ = line("srvWhy");
    sample_how_ = line("srvHow");
    lines->addStretch(1);
    pages_->addWidget(sample_);
    root->addWidget(pages_);
    retranslate();
}

void SurfaceReadView::show_sample(const QString& how) {
    sample_how_->setText(how);
    pages_->setCurrentWidget(sample_);
}

void SurfaceReadView::show_grid(const SurfaceGridInput& in) {
    if (!grid_) {
        grid_ = new SurfaceGridPanel(pages_);
        pages_->addWidget(grid_);
    }
    grid_->set_input(in);
    pages_->setCurrentWidget(grid_);
}

void SurfaceReadView::show_curve(const QJsonArray& rows, bool approximate) {
    if (!curve_) {
        curve_page_ = new QWidget(pages_);
        auto* column = new QVBoxLayout(curve_page_);
        column->setContentsMargins(0, 0, 0, 0);
        column->setSpacing(0);
        curve_note_ = new QLabel(curve_page_);
        curve_note_->setObjectName(QStringLiteral("srvNote"));
        curve_note_->setWordWrap(true);
        column->addWidget(curve_note_);
        curve_ = new screens::CurveMovesPanel(curve_page_);
        column->addWidget(curve_, 1);
        pages_->addWidget(curve_page_);
        retranslate();
    }
    curve_note_->setVisible(approximate);
    curve_->set_rows(rows);
    pages_->setCurrentWidget(curve_page_);
}

void SurfaceReadView::retranslate() {
    sample_title_->setText(tr("Sample data: nothing to read here"));
    sample_why_->setText(tr("The values of this surface are made up. A reading of them would mean nothing."));
    if (!curve_note_)
        return;
    curve_note_->setText(
        tr("Approximate yields worked out from Treasury futures and read off at whole years, about 5 to "
           "20 bp off the bonds themselves: a smaller gap between two maturities proves nothing."));
}

void SurfaceReadView::show_odds(const services::options::market::FreeChain& chain) {
    if (!odds_) {
        odds_page_ = new QWidget(pages_);
        auto* column = new QVBoxLayout(odds_page_);
        column->setContentsMargins(4, 4, 4, 4); // as the other pages
        odds_ = new screens::deriv::DerivOddsPanel(odds_page_);
        column->addWidget(odds_);
        pages_->addWidget(odds_page_);
    }
    odds_->set_chain(chain);
    if (odds_symbol_ != chain.symbol && !chain.expiries.isEmpty()) {
        int nearest = 0;
        for (int i = 1; i < chain.expiries.size(); ++i) {
            if (std::abs(chain.expiries.at(i).days - kSrvUsualDays) <
                std::abs(chain.expiries.at(nearest).days - kSrvUsualDays))
                nearest = i;
        }
        odds_symbol_ = chain.symbol;
        odds_->set_expiry(nearest);
    }
    pages_->setCurrentWidget(odds_page_);
}

void SurfaceReadView::show_basket(const SurfaceBasketInput& in) {
    if (!basket_) {
        basket_ = new SurfaceBasketPanel(pages_);
        pages_->addWidget(basket_);
    }
    basket_->set_input(in);
    pages_->setCurrentWidget(basket_);
}

void SurfaceReadView::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(e);
}

} // namespace fincept::surface
