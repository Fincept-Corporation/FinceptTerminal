// src/screens/ai_quant_lab/ViewShiftView.h
#pragma once
// ViewShiftView — what the views of a Black-Litterman run changed, above its weights.
//
//   readings  the asset that moved most, one that moved without a view on it, the weight that changed
//             most, what fell out of the mix
//   returns   expected return of every asset before and after the views
//   weights   its weight in the mix, beside the one the run started from
//
// It is handed the result of the run and fetches nothing. The figures come from
// services/ai_quant_lab/ViewShift.

#include "services/ai_quant_lab/ViewShift.h"

#include <QJsonObject>
#include <QString>
#include <QWidget>

class QBoxLayout;

namespace fincept::ui {
class InsightList;
class RangeRows;
} // namespace fincept::ui

namespace fincept::screens {

class ViewShiftView : public QWidget {
    Q_OBJECT
  public:
    explicit ViewShiftView(QWidget* parent = nullptr);

    /// The payload of "black_litterman": equilibrium_returns, posterior_returns and weights by asset,
    /// views_incorporated, and where the script sends them market_weights and views.
    void set_result(const QJsonObject& payload);

  protected:
    void changeEvent(QEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;

  private:
    void retranslate();
    void render();
    QString sentence(const services::quant::ViewFact& f, QString* basis) const;

    services::quant::ViewShift shift_;

    QBoxLayout* parts_ = nullptr; ///< readings | returns | weights; under each other on a narrow page
    ui::InsightList* readings_ = nullptr;
    ui::RangeRows* returns_ = nullptr;
    ui::RangeRows* weights_ = nullptr;
};

} // namespace fincept::screens
