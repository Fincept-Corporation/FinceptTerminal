// src/screens/economics/panels/CountryPanel.h
// One country at a glance: policy rate, inflation, growth, jobs, yields and debt from its own central bank and
// statistics office. Opens on the user's country.
// Script: country_macro.py  |  No API key required.
#pragma once

#include "screens/economics/panels/EconPanelBase.h"

class QComboBox;

namespace fincept::screens {

class CountryPanel : public EconPanelBase {
    Q_OBJECT
  public:
    explicit CountryPanel(QWidget* parent = nullptr);
    void activate() override {}

  protected:
    void build_controls(QHBoxLayout* thl) override;
    void on_fetch() override;
    void on_result(const QString& request_id, const services::EconomicsResult& result) override;

  private:
    void retranslateUi() override;
    void fill_views();
    void show_overview(const QJsonObject& data);
    void show_indicator(const QJsonObject& data, const QString& id);
    void show_curve(const QJsonObject& data);

    QComboBox* country_combo_ = nullptr;
    QComboBox* view_combo_ = nullptr;
    QLabel* country_lbl_ = nullptr;
    QLabel* view_lbl_ = nullptr;
};

} // namespace fincept::screens
