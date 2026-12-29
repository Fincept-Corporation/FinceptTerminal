// src/screens/ai_quant_lab/SignalChurnView.h
#pragma once
// SignalChurnView — how much a ranking signal churns, below the ranking of a prediction run.
//
//   readings  share of the top group that stays from day to day against chance, what trading it
//             costs a year, who came in and who fell out on the last day
//   after     what is left of the group after 1, 2, 5, 10 and 20 days, and the cost of trading it at
//             that pace: how often is it worth bringing up to date?
//   map       name by day: strong = among the best of that day
//
// It is handed the result of the run (its scores by date and instrument) and fetches nothing. The
// figures come from services/ai_quant_lab/SignalChurn.

#include "services/ai_quant_lab/SignalChurn.h"

#include <QJsonObject>
#include <QString>
#include <QWidget>

class QBoxLayout;

namespace fincept::ui {
class InsightList;
class MatrixHeatmap;
class RangeRows;
} // namespace fincept::ui

namespace fincept::screens {

class SignalChurnView : public QWidget {
    Q_OBJECT
  public:
    explicit SignalChurnView(QWidget* parent = nullptr);

    /// The payload of "predict": predictions[{date, instrument, score}] and prediction_count.
    void set_result(const QJsonObject& payload);

  protected:
    void changeEvent(QEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;

  private:
    void retranslate();
    void render();
    void render_after();
    void render_map();
    void render_readings();
    QString sentence(const services::quant::ChurnFact& f, QString* basis) const;

    services::quant::SignalChurn churn_;

    QBoxLayout* halves_ = nullptr; ///< (readings over after) | map; under each other on a narrow page
    ui::InsightList* readings_ = nullptr;
    ui::RangeRows* after_ = nullptr;
    ui::MatrixHeatmap* map_ = nullptr;
};

} // namespace fincept::screens
