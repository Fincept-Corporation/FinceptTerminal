#pragma once
#include "screens/dashboard/widgets/BaseWidget.h"

#include <QHash>
#include <QString>
#include <QStringList>

namespace fincept::screens::widgets {

class CurrencyStrengthView;

/// Currency strength tile (type id "currency_strength"): the latest session's move of each currency of the
/// FX cross matrix against all the others at once (CurrencyStrengthView). Reads the same quotes as the
/// "fx_matrix" tile: every currency's USD leg (FxRateService::usd_leg_symbol) from the hub.
class CurrencyStrengthWidget : public BaseWidget {
    Q_OBJECT
  public:
    explicit CurrencyStrengthWidget(QWidget* parent = nullptr);

  protected:
    void showEvent(QShowEvent* e) override;
    void hideEvent(QHideEvent* e) override;
    void on_topic_errors_changed() override;
    void retranslateUi() override;

  private:
    QStringList currencies() const;
    void subscribe_all();
    void render();

    CurrencyStrengthView* view_ = nullptr;
    QHash<QString, double> change_; ///< currency → today's change of its USD leg, percent
    bool hub_active_ = false;
};

} // namespace fincept::screens::widgets
