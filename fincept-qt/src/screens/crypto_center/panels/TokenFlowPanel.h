#pragma once
// TokenFlowPanel — which tokens came into the wallet and which left it over the recorded transactions: one line
// per token from "only left" to "only came in", the net amount and what it is worth today, and what stands out.
//
// A plain widget: it is handed the transactions the ACTIVITY tab lists and fetches nothing. The figures come
// from services/wallet/WalletInsight. While hidden it only keeps what it is given.

#include "services/wallet/WalletInsight.h"

#include <QHash>
#include <QString>
#include <QVector>
#include <QWidget>

class QLabel;

namespace fincept::ui {
class InsightList;
class PanelHeader;
class RangeRows;
} // namespace fincept::ui

namespace fincept::screens::panels {

class TokenFlowPanel : public QWidget {
    Q_OBJECT
  public:
    explicit TokenFlowPanel(QWidget* parent = nullptr);

    /// `now`: what is held of each token and its price, by symbol (tokens_now()); may be empty.
    void set_activity(const QVector<fincept::wallet::ParsedActivity>& activity,
                      const QHash<QString, fincept::wallet::TokenNow>& now);

  protected:
    void changeEvent(QEvent* e) override;
    void showEvent(QShowEvent* e) override;

  private:
    void retranslate();
    void render();
    void render_readings();
    QString span_text() const;

    fincept::wallet::FlowRead read_;
    int listed_ = 0; ///< transactions given
    bool dirty_ = true;

    ui::PanelHeader* flows_header_ = nullptr;
    ui::RangeRows* flows_ = nullptr;
    QLabel* note_ = nullptr;
    ui::PanelHeader* readings_header_ = nullptr;
    ui::InsightList* readings_ = nullptr;
};

} // namespace fincept::screens::panels
