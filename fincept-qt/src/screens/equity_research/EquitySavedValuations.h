// src/screens/equity_research/EquitySavedValuations.h
//
// Valuation tab → SAVED VALUATIONS: the valuations of this company the user has kept, dated and
// named, with their assumptions. One goes back into the model, two are set side by side with what
// each assumption does to the value, and any go to Excel with live formulas.
#pragma once

#include "services/equity/ValuationLibrary.h"

#include <QVector>
#include <QWidget>

#include <functional>
#include <limits>

class QLabel;
class QPushButton;
class QTableWidget;

namespace fincept::screens {

class EquitySavedValuations : public QWidget {
    Q_OBJECT
  public:
    using SavedValuation = services::equity::SavedValuation;

    /// `current` gives the model on screen as it is now.
    explicit EquitySavedValuations(std::function<SavedValuation()> current, QWidget* parent = nullptr);

    void set_symbol(const QString& symbol);
    /// Today's price in `currency`, for the UPSIDE NOW column; NaN when it is not known.
    void set_price(double price, const QString& currency);
    /// An assumption as it reads: "$1.2B", "8.00%", "yes"; a dash when it is not known.
    static QString assumption_text(double value, services::equity::valuation::Unit unit, const QString& currency);
    /// The line under the list; empty = the usual one.
    void show_note(const QString& text, bool warn = false);

  signals:
    /// `factor`: how many of today's shares one share of that day has become through splits; NaN
    /// when that is not known.
    void load_requested(const fincept::services::equity::SavedValuation& valuation, double factor);

  protected:
    void changeEvent(QEvent* e) override;

  private:
    /// The company's splits, without which an old value per share cannot be set beside today's price.
    enum class Splits { NotAsked, Loading, Known, Failed };

    void retranslate();
    void reload();
    void render();
    /// Only the column that follows the price.
    void render_upside_now();
    void update_buttons();
    void ask_for_splits();
    double split_factor(const SavedValuation& v) const;
    QVector<SavedValuation> selected() const;
    void request_load(const SavedValuation& v);
    void save_current();
    void compare();
    void rename();
    void remove();
    void export_excel();
    /// Name and note of a valuation; false when the user cancelled.
    bool ask_name(const QString& title, QString& name, QString& note);
    void compare_dialog(const SavedValuation& first, const SavedValuation& second);

    std::function<SavedValuation()> current_;
    QString symbol_;
    double price_ = std::numeric_limits<double>::quiet_NaN();
    QString price_currency_;
    QVector<SavedValuation> rows_; ///< newest first, as in the table
    Splits splits_state_ = Splits::NotAsked;
    QVector<services::equity::SplitEvent> splits_;
    qint64 load_waiting_ = 0; ///< id of the valuation to load once the splits are known

    QPushButton* save_btn_ = nullptr;
    QPushButton* load_btn_ = nullptr;
    QPushButton* compare_btn_ = nullptr;
    QPushButton* rename_btn_ = nullptr;
    QPushButton* delete_btn_ = nullptr;
    QPushButton* export_btn_ = nullptr;
    QTableWidget* table_ = nullptr;
    QLabel* note_ = nullptr;
};

} // namespace fincept::screens
