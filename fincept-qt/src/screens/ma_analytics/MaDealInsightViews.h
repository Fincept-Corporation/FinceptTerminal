#pragma once
// MaDealInsightViews — two pictures over results the M&A tab already has.
//
//   LboBridgeView   where the gain of a leveraged buyout comes from: EBITDA growth, the change of the
//                   multiple, debt paid down; and what is left of it at the multiple that was paid
//   DealPricesView  premium and EV / EBITDA paid in the deal database, by industry or by year
//
// Plain widgets: they are handed data and fetch nothing. The figures come from
// services/ma_analytics/DealInsights.

#include "services/ma_analytics/DealInsights.h"

#include <QWidget>

class QBoxLayout;
class QFrame;
class QLabel;
class QPushButton;

namespace fincept::ui {
class BarChart;
class InsightList;
class KpiStrip;
class PanelHeader;
class RangeRows;
} // namespace fincept::ui

namespace fincept::screens {

class LboBridgeView : public QWidget {
    Q_OBJECT
  public:
    explicit LboBridgeView(QWidget* parent = nullptr);

    /// `currency` of the model's amounts; empty = the display currency.
    void set_bridge(const services::ma::LboBridge& bridge, const QString& currency = {});

  protected:
    void changeEvent(QEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;

  private:
    void render();

    services::ma::LboBridge bridge_;
    QString currency_;
    QBoxLayout* box_ = nullptr;
    ui::BarChart* chart_ = nullptr;
    ui::InsightList* readings_ = nullptr;
};

class DealPricesView : public QWidget {
    Q_OBJECT
  public:
    explicit DealPricesView(QWidget* parent = nullptr);

    void set_deals(const QVector<services::ma::PaidDeal>& deals);

  signals:
    void industry_clicked(const QString& industry);

  protected:
    void changeEvent(QEvent* e) override;

  private:
    void retranslate();
    void render();

    services::ma::PricesPaid paid_;
    bool by_year_ = false;

    ui::KpiStrip* tiles_ = nullptr;
    ui::PanelHeader* header_ = nullptr;
    QPushButton* industry_btn_ = nullptr;
    QPushButton* year_btn_ = nullptr;
    QLabel* caption_ = nullptr;
    ui::RangeRows* premiums_ = nullptr;
    ui::RangeRows* multiples_ = nullptr;
};

} // namespace fincept::screens
