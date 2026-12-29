#pragma once
// SurfaceReadView — the READ view of Surface Analytics: what the surface on screen means. It shows the page that
// suits it (SurfaceReading): the yield curve and option odds pages of Economics and Derivatives, how much a
// basket diversifies, or the general reading of a grid. Over sample values it shows none of them, only that
// there is nothing to read and how to get real data.
//
// Pages are built when they are first needed. The view is handed everything and fetches nothing.

#include "SurfaceBasketPanel.h"
#include "SurfaceGridPanel.h"

#include <QJsonArray>
#include <QString>
#include <QWidget>

class QLabel;
class QStackedWidget;

namespace fincept::screens {
class CurveMovesPanel;
}
namespace fincept::screens::deriv {
class DerivOddsPanel;
}
namespace fincept::services::options::market {
struct FreeChain;
}

namespace fincept::surface {

class SurfaceReadView : public QWidget {
    Q_OBJECT
  public:
    explicit SurfaceReadView(QWidget* parent = nullptr);

    /// Made-up values are on screen. `how`: how to get real ones, in the screen's words.
    void show_sample(const QString& how);
    void show_grid(const SurfaceGridInput& in);
    /// `rows`: yield_curve_rows(). `approximate`: worked out from futures, not a cash curve.
    void show_curve(const QJsonArray& rows, bool approximate);
    void show_odds(const services::options::market::FreeChain& chain);
    void show_basket(const SurfaceBasketInput& in);

  protected:
    void changeEvent(QEvent* e) override;

  private:
    void retranslate();

    QString odds_symbol_;
    QStackedWidget* pages_ = nullptr;
    QWidget* sample_ = nullptr;
    QLabel* sample_title_ = nullptr;
    QLabel* sample_why_ = nullptr;
    QLabel* sample_how_ = nullptr;
    SurfaceGridPanel* grid_ = nullptr;
    QWidget* curve_page_ = nullptr;
    QLabel* curve_note_ = nullptr;
    screens::CurveMovesPanel* curve_ = nullptr;
    QWidget* odds_page_ = nullptr;
    screens::deriv::DerivOddsPanel* odds_ = nullptr;
    SurfaceBasketPanel* basket_ = nullptr;
};

} // namespace fincept::surface
