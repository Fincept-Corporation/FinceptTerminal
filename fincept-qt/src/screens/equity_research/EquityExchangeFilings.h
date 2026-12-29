// src/screens/equity_research/EquityExchangeFilings.h
//
// What a company listed outside the US and India published at its own exchange: date, type and title,
// the document in the web browser. Stands in the Filings tab where a US company has its SEC panels and
// takes that tab's stylesheet. Data: scripts/exchange_filings.py latest, through the hub topic
// `econ:exchange_filings:filings_<symbol>`, held only while the panel is on screen.
#pragma once

#include "services/equity/EquityResearchModels.h"
#include "services/equity/ExchangeFilings.h"

#include <QString>
#include <QWidget>

class QComboBox;
class QLabel;
class QPushButton;
class QTableWidget;

namespace fincept::services {
struct EconomicsResult;
}

namespace fincept::screens {

class EquityExchangeFilings : public QWidget {
    Q_OBJECT
  public:
    explicit EquityExchangeFilings(QWidget* parent = nullptr);
    /// A share listed outside the US and India, by its symbol.
    static bool covers(const QString& symbol);
    void set_symbol(const QString& symbol);
    void refresh();

  signals:
    void link_requested(const QString& url); ///< open this address in the web browser

  protected:
    void showEvent(QShowEvent* e) override;
    void hideEvent(QHideEvent* e) override;
    void changeEvent(QEvent* e) override;

  private:
    void build_ui();
    void retranslate();
    /// Names the script call, with the company's name where the register is searched by it.
    void set_topic(const QString& company);
    void subscribe();
    void on_info(const services::equity::StockInfo& info);
    void on_no_info();
    void take(const services::EconomicsResult& answer);
    /// The types the list holds, with their numbers; the chosen one stays chosen.
    void fill_types();
    void fill_table();
    void render();
    QString url_at(int row) const;

    QString symbol_;
    QString topic_;
    bool by_name_ = false; ///< London and Madrid: topic_ waits for the company's name
    bool answered_ = false;
    QString error_; ///< the last request failed; what was there before stays on show
    services::equity::ExchangeFilings filings_;

    QLabel* title_lbl_ = nullptr;
    QLabel* meta_lbl_ = nullptr;
    QLabel* status_lbl_ = nullptr;
    QPushButton* site_btn_ = nullptr;
    QPushButton* retry_btn_ = nullptr;
    QLabel* links_lbl_ = nullptr; ///< no list: the home regulator and exchange of the listing
    QWidget* body_ = nullptr;
    QComboBox* type_combo_ = nullptr;
    QLabel* count_lbl_ = nullptr;
    QTableWidget* table_ = nullptr;
    QLabel* source_lbl_ = nullptr;
    QLabel* notes_lbl_ = nullptr;
};

} // namespace fincept::screens
