// src/screens/equity_research/EquityFinancialsCompare.h
//
// Financials → COMPARE: the statements or ratios of a second company next to the first one's, period
// by period. The basis (annual, quarterly, TTM) and the units (reported, common size, YoY) are the
// ones of the header. Fiscal years are paired by their nearest ends and both ends are written over
// the columns; amounts stay in each company's own currency unless the user asks for one.
#pragma once

#include "screens/equity_research/EquityFinancialsCommon.h"
#include "screens/equity_research/EquityStatementCompare.h"

#include <QStringList>
#include <QVector>
#include <QWidget>

class QCheckBox;
class QComboBox;
class QLabel;
class QPushButton;
class QTableWidget;

namespace fincept::screens {

namespace er_ui {
class Segmented;
}

class FinComparePage : public QWidget {
    Q_OBJECT
  public:
    explicit FinComparePage(QWidget* parent = nullptr);

    void set_data(const FinBundlePtr& bundle, const FinViewState& vs);
    void set_other(const FinBundlePtr& other);
    /// While the other company loads, or why it did not.
    void show_status(const QString& text, bool warn);
    /// Offered in the list: the peers of the company.
    void set_suggestions(const QStringList& symbols);
    /// What stands under the table: currencies, fiscal years, what is missing.
    QString note() const;
    /// The table on show as plain numbers in full units, each column with its currency.
    void export_rows(QStringList& headers, QVector<QStringList>& rows) const;

  signals:
    /// A ticker or a name, as the user typed it.
    void company_requested(const QString& text);

  protected:
    void changeEvent(QEvent* e) override;

  private:
    void build_ui();
    void retranslate();
    void render();
    void request();
    bool ready() const { return bundle_ && other_ && other_->symbol != bundle_->symbol; }
    fin_compare::Comparison comparison() const;
    /// "USD" of a bundle's statements.
    static QString currency_of(const FinBundlePtr& bundle);
    QString note_text(bool converted, double rate) const;

    FinBundlePtr bundle_;
    FinBundlePtr other_;
    FinViewState vs_;
    QString status_;
    bool status_warn_ = false;
    bool asked_ = false; ///< a request is on its way out

    QLabel* against_lbl_ = nullptr;
    QComboBox* company_ = nullptr;
    QPushButton* go_btn_ = nullptr;
    er_ui::Segmented* what_seg_ = nullptr;
    QCheckBox* convert_check_ = nullptr;
    FinPanel panel_;
    QTableWidget* table_ = nullptr;
    QLabel* note_ = nullptr;
};

} // namespace fincept::screens
