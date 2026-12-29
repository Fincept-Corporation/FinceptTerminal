// src/screens/portfolio/views/PortfolioFundamentalsView.h
#pragma once
// PortfolioFundamentalsView — FUNDAMENTALS: what the book owns, seen through its holdings.
//
//   tiles      price of the earnings now and next year, margin, growth, debt, dividends, analysts'
//              targets, days to sell
//   map        one mark per company: growth of its sales across, net margin up, size = its weight
//   readings   what stands out, in sentences, each with what it rests on
//   buys       what 100 invested buys of sales, earnings, dividends and book value
//   earners    which holdings earn the book's money, beside what they weigh
//   spread     how the money is spread over yield, margin, growth, debt and targets
//
// A plain widget: it is handed the holdings and the fundamentals the positions table shows and
// fetches nothing. The figures come from services/portfolio/BookFundamentals; all are ratios, so
// no currency is converted.

#include "screens/portfolio/PortfolioTypes.h"
#include "services/markets/MarketDataTypes.h"
#include "services/portfolio/BookFundamentals.h"

#include <QHash>
#include <QString>
#include <QWidget>

class QBoxLayout;
class QScrollArea;

namespace fincept::ui {
class InsightList;
class KpiStrip;
class PanelHeader;
class RangeRows;
class ScatterChart;
} // namespace fincept::ui

namespace fincept::screens {

class PortfolioFundamentalsView : public QWidget {
    Q_OBJECT
  public:
    explicit PortfolioFundamentalsView(QWidget* parent = nullptr);

    /// The holdings and what is known of them so far, by symbol.
    void set_data(const portfolio::PortfolioSummary& summary, const QHash<QString, services::InfoData>& info);
    /// More of it arrived.
    void set_info(const QHash<QString, services::InfoData>& info);

  protected:
    void changeEvent(QEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;

  private:
    void retranslate();
    /// Cards side by side on a wide page, under each other on a narrow one.
    void arrange();
    void recompute();
    void render();
    void render_tiles();
    void render_map();
    void render_readings();
    void render_buys();
    void render_earners();
    void render_spread();
    /// Why there is nothing to show: no holdings, or their figures are on the way.
    /// The companies' figures have not arrived yet.
    bool waiting() const;
    QString waiting_text() const;
    QString sentence(const portfolio::FundamentalFact& f, QString* basis) const;

    portfolio::PortfolioSummary summary_;
    QHash<QString, services::InfoData> info_;
    portfolio::BookFundamentals book_; ///< everything below shows this

    ui::KpiStrip* tiles_ = nullptr;
    QScrollArea* page_ = nullptr;
    QWidget* body_ = nullptr;
    QBoxLayout* top_ = nullptr;    ///< map | readings
    QBoxLayout* bottom_ = nullptr; ///< buys | earners | spread
    ui::PanelHeader* map_header_ = nullptr;
    ui::ScatterChart* map_ = nullptr;
    ui::PanelHeader* readings_header_ = nullptr;
    ui::InsightList* readings_ = nullptr;
    ui::PanelHeader* buys_header_ = nullptr;
    ui::RangeRows* buys_ = nullptr;
    ui::PanelHeader* earners_header_ = nullptr;
    ui::RangeRows* earners_ = nullptr;
    ui::PanelHeader* spread_header_ = nullptr;
    ui::RangeRows* spread_ = nullptr;
};

} // namespace fincept::screens
