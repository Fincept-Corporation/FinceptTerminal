// src/screens/equity_research/EquityIncomeFlowPanel.h
//
// Equity Research → Financials → INCOME FLOW: where each unit of revenue goes.
//
//   periods   one button per period on file; the same selection as on the other sections
//   flow      revenue to net income as bands: amount, part of revenue, change against a year earlier.
//             A loss is money in that pays for the costs revenue does not cover
//   per share what drove the growth of earnings per share: revenue, net margin, number of shares
//   readings  what stands out, in sentences
//
// A plain widget: it is handed the statement columns the tab already holds (set_statements) and
// fetches nothing. The figures come from services/equity/IncomeFlow.
#pragma once

#include "services/equity/IncomeFlow.h"

#include <QJsonObject>
#include <QString>
#include <QVector>
#include <QWidget>

class QBoxLayout;
class QHBoxLayout;
class QLabel;
class QPushButton;

namespace fincept::ui {
class BarChart;
class InsightList;
class PanelHeader;
class SankeyChart;
} // namespace fincept::ui

namespace fincept::screens {

class EquityIncomeFlowPanel : public QWidget {
    Q_OBJECT
  public:
    struct Period {
        QString label{};     ///< "FY2025", "LTM Q1 FY26"
        QString about{};     ///< "Fiscal year ended 30 September 2025"
        QJsonObject lines{}; ///< the income statement of the period, by yfinance line name
        int year_ago = -1;   ///< index of the same period a year earlier; −1 = not on file
    };

    explicit EquityIncomeFlowPanel(QWidget* parent = nullptr);

    /// Periods oldest first, amounts in `currency` (major ISO code, empty = not known).
    void set_statements(const QVector<Period>& periods, services::equity::IncomeLayout layout, const QString& currency,
                        int selected);
    void set_selected(int index);

  signals:
    void period_selected(int index);

  protected:
    void changeEvent(QEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;
    bool eventFilter(QObject* watched, QEvent* e) override;

  private:
    enum Factor { kRevenue, kMargin, kShares, kPerShare, kFactors };

    void build_periods();
    void fit();
    void retranslate();
    void render();
    void render_flow();
    void render_per_share();
    void render_readings();
    /// The node texts beside the amount, as long as there is room for them.
    void place_notes();
    QString line_text(services::equity::FlowLine line, bool inflow) const;
    QString sentence(const services::equity::IncomeFact& f, QString* basis) const;
    QString label_of(int period) const;
    /// 100 units of the currency, or a part of them: "$26.90".
    QString of_hundred(double fraction) const;

    QVector<Period> periods_;
    services::equity::IncomeLayout layout_ = services::equity::IncomeLayout::Company;
    QString currency_;
    int selected_ = -1;
    services::equity::IncomeLines now_;
    services::equity::IncomeLines year_ago_;
    services::equity::IncomeFlow flow_;

    QWidget* bar_ = nullptr;
    QLabel* bar_label_ = nullptr;
    QHBoxLayout* bar_buttons_ = nullptr;
    QVector<QPushButton*> buttons_;
    QLabel* against_ = nullptr;
    QBoxLayout* cards_ = nullptr;
    QBoxLayout* side_ = nullptr;
    ui::PanelHeader* flow_header_ = nullptr;
    ui::SankeyChart* flow_chart_ = nullptr;
    QLabel* flow_note_ = nullptr;
    ui::PanelHeader* share_header_ = nullptr;
    ui::BarChart* share_chart_ = nullptr;
    QLabel* share_note_ = nullptr;
    QWidget* share_table_ = nullptr;
    QLabel* heads_[3] = {nullptr, nullptr, nullptr}; ///< a year earlier, now, change
    QLabel* names_[kFactors] = {};
    QLabel* cells_[kFactors][3] = {};
    ui::PanelHeader* readings_header_ = nullptr;
    ui::InsightList* readings_ = nullptr;
};

} // namespace fincept::screens
