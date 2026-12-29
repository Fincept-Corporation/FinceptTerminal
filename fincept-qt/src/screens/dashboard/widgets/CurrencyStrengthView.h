#pragma once
// CurrencyStrengthView — which currency was strong and which weak in the latest session, each against all
// the others at once. The content of the "currency_strength" tile (CurrencyStrengthWidget).
//
// A plain widget that is handed the board (services/markets/CurrencyStrength) and fetches nothing.

#include "services/markets/CurrencyStrength.h"

#include <QWidget>

class QLabel;

namespace fincept::ui {
class BarChart;
}

namespace fincept::screens::widgets {

class CurrencyStrengthView : public QWidget {
    Q_OBJECT
  public:
    explicit CurrencyStrengthView(QWidget* parent = nullptr);

    void set_board(const services::CurrencyBoard& board);

  protected:
    void changeEvent(QEvent* e) override;

  private:
    void render();

    services::CurrencyBoard board_;
    ui::BarChart* bars_ = nullptr;
    QLabel* note_ = nullptr;
};

} // namespace fincept::screens::widgets
