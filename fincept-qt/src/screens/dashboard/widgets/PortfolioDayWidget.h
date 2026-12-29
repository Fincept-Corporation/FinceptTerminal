#pragma once
#include "screens/dashboard/widgets/PortfolioTileBase.h"
#include "services/markets/MarketDataTypes.h"

#include <QHash>
#include <QStringList>

class QTimer;

namespace fincept::screens::widgets {

class PortfolioDayView;

/// "What moved my portfolio" tile (type id "portfolio_day"): the contribution of every holding to the
/// latest session's return of the selected portfolio (PortfolioDayView). PortfolioService values the book
/// when the tile is shown (load_summary → summary_loaded); from then on the quotes of its holdings on the
/// hub (market:quote:<SYM>) set the pace, at the exchange rates of that summary. A click on a bar opens
/// the holding in Equity Research. Config: {"portfolio_id": "<id>"}.
class PortfolioDayWidget : public PortfolioTileBase {
    Q_OBJECT
  public:
    explicit PortfolioDayWidget(const QJsonObject& cfg = {}, QWidget* parent = nullptr);

  protected:
    void on_portfolio_selected() override;
    void showEvent(QShowEvent* e) override;
    void hideEvent(QHideEvent* e) override;
    void retranslateUi() override;

  private:
    /// Listens to the quotes of the summary's holdings; nothing to do while they are the same ones.
    void subscribe_quotes();
    void show_day();

    PortfolioDayView* view_ = nullptr;
    QTimer* settle_ = nullptr;              ///< single shot, started by a quote: one calculation for a burst of them
    portfolio::PortfolioSummary summary_{}; ///< as the service valued it
    QHash<QString, services::QuoteData> quotes_{}; ///< the hub's last quote by holding, with its fetch time
    QStringList topics_{};
    bool have_summary_ = false;
    bool hub_active_ = false;
};

} // namespace fincept::screens::widgets
