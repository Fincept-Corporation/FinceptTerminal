// src/screens/economics/panels/BisPanel.h
// BIS (Bank for International Settlements) — SDMX API, no API key required.
// 8 statistical domains: policy rates, exchange rates, credit, debt service, property and consumer prices.
// Script: bis_data.py
#pragma once

#include "screens/economics/panels/EconPanelBase.h"

#include <QComboBox>
#include <QLineEdit>

namespace fincept::screens {

class BisPanel : public EconPanelBase {
    Q_OBJECT
  public:
    explicit BisPanel(QWidget* parent = nullptr);
    void activate() override;

  protected:
    void build_controls(QHBoxLayout* thl) override;
    void on_fetch() override;
    void on_result(const QString& request_id, const services::EconomicsResult& result) override;
    void changeEvent(QEvent* event) override;

  private:
    void on_dataset_changed(int index);
    void retranslateUi() override;

    QComboBox* dataset_combo_ = nullptr;
    QLineEdit* country_input_ = nullptr;
    QString country_default_; ///< what the dataset filled in: replaced with the next dataset's
    QLineEdit* start_input_ = nullptr;
    QLineEdit* end_input_ = nullptr;

    // Cached for retranslateUi
    QLabel* dataset_lbl_ = nullptr;
    QLabel* country_lbl_ = nullptr;
    QLabel* from_lbl_ = nullptr;
    QLabel* to_lbl_ = nullptr;
};

} // namespace fincept::screens
