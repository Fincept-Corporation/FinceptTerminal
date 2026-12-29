#pragma once
// PortfolioDayView — what moved a portfolio in the latest session: the contribution of every holding in
// percentage points of the book's value at the previous close, building up to the day's return, and what
// could not be counted. The content of the "portfolio_day" tile (PortfolioDayWidget).
//
// A plain widget: it is handed the summary the portfolio service values anyway and fetches nothing. The
// figures come from services/portfolio/PortfolioDay.

#include "services/portfolio/PortfolioDay.h"

#include <QWidget>

class QLabel;

namespace fincept::ui {
class BarChart;
class KpiStrip;
} // namespace fincept::ui

namespace fincept::screens::widgets {

class PortfolioDayView : public QWidget {
    Q_OBJECT
  public:
    explicit PortfolioDayView(QWidget* parent = nullptr);

    void set_summary(const portfolio::PortfolioSummary& summary);
    /// Another portfolio: nothing is known about it yet.
    void clear();

  signals:
    void symbol_activated(const QString& symbol);

  protected:
    void changeEvent(QEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;

  private:
    void retranslate();
    void render();
    void render_figures(const portfolio::BookDay& day);
    void render_bars(const portfolio::BookDay& day);
    /// Lines of the waterfall there is room for, the total not counted.
    int lines() const;

    portfolio::PortfolioSummary summary_;
    bool has_summary_ = false;
    QStringList bar_symbols_; ///< by category; empty = the line of the others

    ui::KpiStrip* tiles_ = nullptr;
    ui::BarChart* bars_ = nullptr;
    QLabel* note_ = nullptr;
};

} // namespace fincept::screens::widgets
