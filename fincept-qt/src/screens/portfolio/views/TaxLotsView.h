// src/screens/portfolio/views/TaxLotsView.h
#pragma once
#include "screens/portfolio/PortfolioTypes.h"
#include "services/portfolio/PortfolioLots.h"

#include <QWidget>

#include <optional>

class QComboBox;
class QPushButton;
class QTabWidget;
class QTableWidget;
class QTableWidgetItem;

namespace fincept::ui {
class BarChart;
class KpiStrip;
} // namespace fincept::ui

namespace fincept::screens::pfmt {
class HoldingRulePicker;
class PortfolioNoticeBar;
class TaxYearPicker;
} // namespace fincept::screens::pfmt

namespace fincept::screens {

/// TAX LOTS — open tax lots and realised gains from the ledger replay: an estimate, and
/// labelled as one.
///
/// The relief method and the long-term rule default to the portfolio's settings and can be
/// changed here to compare (what-if; saved only by "USE FOR THIS PORTFOLIO"). The first day of
/// the tax year is kept as soon as it is picked: it only sorts the gains into years. Realised
/// gains split short / long term and by tax year, with a stacked bar per year; the CSV export
/// holds what the selected year shows.
class TaxLotsView : public QWidget {
    Q_OBJECT
  public:
    explicit TaxLotsView(QWidget* parent = nullptr);

    void set_data(const portfolio::PortfolioSummary& summary, const QString& currency);

  protected:
    void changeEvent(QEvent* event) override;

  private:
    void build_ui();
    /// Method, long-term rule and tax year as stored for the portfolio on display.
    void load_choices();
    void fill_years();
    void recompute();
    void render();
    void render_open_lots();
    void render_realised();
    void export_csv();
    portfolio::LotMethod selected_method() const;
    /// The tax year picked in the filter; nullopt: all of them.
    std::optional<int> selected_year() const;
    /// "LONG", "SHORT", or a dash with the reason where neither can be said.
    QTableWidgetItem* term_item(bool long_term, bool known) const;
    /// `item`, or a dash with the reason when the lot's purchase date is not known.
    static QTableWidgetItem* if_dated(bool known, QTableWidgetItem* item);
    /// A dash in these tiles: the rule in use makes no difference between terms.
    void no_term_split(const QStringList& tiles);

    pfmt::PortfolioNoticeBar* notice_ = nullptr;
    QComboBox* method_cb_ = nullptr;
    pfmt::HoldingRulePicker* rule_ = nullptr;
    pfmt::TaxYearPicker* year_start_ = nullptr;
    QComboBox* year_cb_ = nullptr;
    QPushButton* apply_btn_ = nullptr;
    QPushButton* export_btn_ = nullptr;
    ui::KpiStrip* kpis_ = nullptr;
    QTabWidget* tabs_ = nullptr;
    QTableWidget* open_table_ = nullptr;
    QTableWidget* realised_table_ = nullptr;
    ui::BarChart* year_chart_ = nullptr;

    portfolio::PortfolioSummary summary_;
    portfolio::LedgerResult ledger_;
    portfolio::TaxRules rules_; ///< as stored; the pickers may differ
    QString ledger_for_;        ///< portfolio id + method + rule the ledger was replayed for
    bool has_data_ = false;
};

} // namespace fincept::screens
