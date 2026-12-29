// src/screens/economics/panels/AkShareChinaPanel.h
// AkShare China macroeconomic data — no API key required.
// Script: akshare_economics_china.py
// Working commands: cpi, ppi, gdp, pmi
// The source names its columns in Chinese; ChinaMacroAnswer.h puts them into words.
#pragma once

#include "screens/economics/panels/EconPanelBase.h"

#include <QComboBox>

namespace fincept::screens {

class AkShareChinaPanel : public EconPanelBase {
    Q_OBJECT
  public:
    explicit AkShareChinaPanel(QWidget* parent = nullptr);
    void activate() override;

  protected:
    void build_controls(QHBoxLayout* thl) override;
    void on_fetch() override;
    void on_result(const QString& request_id, const services::EconomicsResult& result) override;
    void changeEvent(QEvent* event) override;

  private:
    void retranslateUi() override;

    QComboBox* series_combo_ = nullptr;

    // Cached for retranslateUi
    QLabel* series_lbl_ = nullptr;
};

} // namespace fincept::screens
