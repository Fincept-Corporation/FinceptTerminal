// src/screens/equity_research/EquityReturnSourcesPanel.h
//
// Equity Research → Overview, under the price chart: what a holder earned, and where it came from.
//
//   a year    the return per year over 1, 3, 5 and 10 years, with the price alone and with dividends
//   sources   one of these periods taken apart: earnings growth, change of the multiple, dividends
//   readings  what stands out, in sentences
//
// A plain widget: it is handed what the tab already holds (set_inputs), works on it only while it is
// shown, and fetches nothing. The figures come from services/equity/ReturnSources.
#pragma once

#include "services/equity/ReturnSources.h"

#include <QString>
#include <QVector>
#include <QWidget>

class QBoxLayout;
class QLabel;
class QPushButton;

namespace fincept::ui {
class BarChart;
class InsightList;
class PanelHeader;
} // namespace fincept::ui

namespace fincept::screens {

class EquityReturnSourcesPanel : public QWidget {
    Q_OBJECT
  public:
    explicit EquityReturnSourcesPanel(QWidget* parent = nullptr);

    /// `currency` as quoted ("GBp"); the earnings are in its major unit.
    void set_inputs(const services::equity::ReturnInputs& in, const QString& currency);

  protected:
    void changeEvent(QEvent* e) override;
    void showEvent(QShowEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;

  private:
    enum Row { kPrice, kEarnings, kMultiple, kRows };

    /// Works the returns out when there are newer inputs and somebody can see them.
    void refresh();
    void set_years(int years);
    void fit();
    void retranslate();
    void render();
    void render_years();
    void render_sources();
    void render_readings();
    /// The window the buttons point at, or the longest shorter one there is.
    const services::equity::ReturnWindow* shown() const;
    QString why_not_split(services::equity::ReturnWindow::Split split) const;
    QString sentence(const services::equity::ReturnFact& f) const;
    QString years_label(int years) const;

    services::equity::ReturnInputs inputs_;
    QString currency_;
    int years_ = 5;
    bool stale_ = false;
    QVector<services::equity::ReturnWindow> windows_;

    QBoxLayout* cards_ = nullptr;
    ui::PanelHeader* years_header_ = nullptr;
    ui::BarChart* years_chart_ = nullptr;
    QLabel* years_note_ = nullptr;
    ui::InsightList* readings_ = nullptr;
    ui::PanelHeader* sources_header_ = nullptr;
    QVector<QPushButton*> buttons_;
    ui::BarChart* sources_chart_ = nullptr;
    QLabel* sources_note_ = nullptr;
    QWidget* table_ = nullptr;
    QLabel* heads_[3] = {nullptr, nullptr, nullptr}; ///< then, now, change
    QLabel* names_[kRows] = {};
    QLabel* cells_[kRows][3] = {};
};

} // namespace fincept::screens
