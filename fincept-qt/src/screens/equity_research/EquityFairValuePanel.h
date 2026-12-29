// src/screens/equity_research/EquityFairValuePanel.h
//
// Equity Research → Valuation: every estimate of what the share is worth on one price axis, with
// today's price running through all of them.
//
//   ranges    the model of the page, the peers' multiples, the company's own past multiples, the
//             analysts' targets, and where the share traded in 52 weeks, each with the number of values
//             it is made of
//   left out  every source that is missing or cannot be compared, with the reason
//   readings  what the estimates say together, in sentences
//
// A plain widget: it is handed what the tab already holds (set_inputs), works on it only while it is
// shown, and fetches nothing. The figures come from services/equity/FairValueRanges.
#pragma once

#include "services/equity/FairValueRanges.h"

#include <QString>
#include <QWidget>

class QBoxLayout;
class QLabel;

namespace fincept::ui {
class InsightList;
class PanelHeader;
class RangeRows;
} // namespace fincept::ui

namespace fincept::screens {

class EquityFairValuePanel : public QWidget {
    Q_OBJECT
  public:
    explicit EquityFairValuePanel(QWidget* parent = nullptr);

    /// `model`: the name of the model on the page, for the user. The currency is that of the quote.
    void set_inputs(const services::equity::FairValueInputs& in, const QString& model);

  protected:
    void changeEvent(QEvent* e) override;
    void showEvent(QShowEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;
    bool eventFilter(QObject* watched, QEvent* e) override;

  private:
    /// Works the estimates out when there are newer inputs and somebody can see them.
    void refresh();
    void retranslate();
    void render();
    void render_rows();
    void render_notes();
    void render_readings();
    /// Cuts the line of the sources left out to its width; the whole text is its tooltip then.
    void fit_left_out();
    QString label_of(services::equity::FairValueRow::Kind kind) const;
    /// How many values a range is made of: "12 peers". Empty when that is not known.
    QString count_of(const services::equity::FairValueRow& row) const;
    QString reason_of(const services::equity::FairValueGap& gap) const;
    QString sentence(const services::equity::FairValueFact& f, QString* basis) const;
    QString price_text(double v) const;

    services::equity::FairValueInputs inputs_;
    QString model_;
    bool stale_ = false;
    services::equity::FairValueRanges data_;

    QBoxLayout* cards_ = nullptr;
    ui::PanelHeader* header_ = nullptr;
    ui::RangeRows* ranges_ = nullptr;
    QLabel* note_ = nullptr;
    QLabel* left_out_ = nullptr;
    QString left_out_text_;
    ui::PanelHeader* readings_header_ = nullptr;
    ui::InsightList* readings_ = nullptr;
};

} // namespace fincept::screens
