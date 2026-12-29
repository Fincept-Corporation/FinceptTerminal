// src/screens/economics/panels/CftcPanel.h
// CFTC (Commodity Futures Trading Commission) — Commitments of Traders reports.
// No API key required. Covers 40+ futures markets: commodities, FX, indices, crypto.
// Script: cftc_data.py
#pragma once

#include "screens/economics/panels/EconPanelBase.h"

#include <QComboBox>
#include <QLabel>

namespace fincept::screens {

class CftcPanel : public EconPanelBase {
    Q_OBJECT
  public:
    explicit CftcPanel(QWidget* parent = nullptr);
    void activate() override;

  protected:
    LoadPolicy load_policy() const override;
    QJsonValue page_payload(int page) const override;
    bool restore_page(int page, const QJsonValue& payload) override;
    void build_controls(QHBoxLayout* thl) override;
    void on_fetch() override;
    void on_result(const QString& request_id, const services::EconomicsResult& result) override;
    void changeEvent(QEvent* event) override;

  private:
    void show_sentiment(const QJsonObject& sentiment);
    /// The words of the sentiment page from last_sentiment_ (again after a language change).
    void fill_sentiment();
    /// Built the first time the sentiment view is shown (or restored), not with the panel.
    void build_sentiment_widget();
    void retranslateUi() override;

    QComboBox* market_combo_ = nullptr;
    QComboBox* report_type_combo_ = nullptr;
    QComboBox* view_combo_ = nullptr;

    /// One side of the sentiment page: a trader class of the report under its own name.
    struct SideCard {
        QLabel* title = nullptr;
        QLabel* bias = nullptr;
        QLabel* net = nullptr;
        QLabel* desc = nullptr;
    };
    void fill_side(const SideCard& card, const QJsonObject& position, const QString& previous_report);

    // Sentiment view widgets
    QWidget* sentiment_widget_ = nullptr;
    QLabel* sent_market_lbl_ = nullptr;
    QLabel* sent_date_lbl_ = nullptr;
    QLabel* sent_oi_lbl_ = nullptr;
    QLabel* sent_oi_trend_ = nullptr;
    SideCard hedgers_;
    SideCard speculators_;

    // Index of the sentiment page inside EconPanelBase's shared content stack
    // (-1 until build_sentiment_widget() registers it).
    int sentiment_page_ = -1;
    QJsonObject last_sentiment_; ///< the answer on the sentiment page (remembered by the results pane)

    // Cached for retranslateUi — toolbar labels
    QLabel* market_lbl_ = nullptr;
    QLabel* report_lbl_ = nullptr;
    QLabel* view_lbl_ = nullptr;

    // Cached for retranslateUi — sentiment widget static labels
    QLabel* sent_title_lbl_ = nullptr;
    QLabel* sent_oi_caption_ = nullptr;
    QLabel* sent_oi_trend_caption_ = nullptr;
};

} // namespace fincept::screens
