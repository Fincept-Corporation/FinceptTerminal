#pragma once
// AllocationPanel — how the wallet is spread: every holding with a price as a part of the whole, the share of
// the largest one, and what is left out because nobody knows its price or who made it.
//
// A plain widget: it is handed the balance and the prices the holdings table has and fetches nothing. The
// figures come from services/wallet/WalletInsight. While hidden it only keeps what it is given.

#include "services/wallet/WalletInsight.h"

#include <QHash>
#include <QString>
#include <QWidget>

namespace fincept::ui {
class DonutChart;
class InsightList;
class PanelHeader;
} // namespace fincept::ui

namespace fincept::screens::panels {

class AllocationPanel : public QWidget {
    Q_OBJECT
  public:
    explicit AllocationPanel(QWidget* parent = nullptr);

    /// `price_usd` by mint, as HoldingsTable keeps it.
    void set_holdings(const fincept::wallet::WalletBalance& balance, const QHash<QString, double>& price_usd);

  protected:
    void changeEvent(QEvent* e) override;
    void showEvent(QShowEvent* e) override;

  private:
    void retranslate();
    /// Prices arrive one token at a time: draws once for all that come together.
    void render_soon();
    void render();
    void render_readings(const fincept::wallet::Allocation& a);

    fincept::wallet::WalletBalance balance_;
    QHash<QString, double> price_usd_;
    bool dirty_ = true;
    bool queued_ = false;

    ui::PanelHeader* parts_header_ = nullptr;
    ui::DonutChart* parts_ = nullptr;
    ui::PanelHeader* readings_header_ = nullptr;
    ui::InsightList* readings_ = nullptr;
};

} // namespace fincept::screens::panels
