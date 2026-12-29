#pragma once
// WatchlistAlertDialog — list / add / edit / delete the alerts of one symbol, or list /
// edit / delete those of all symbols, on a watchlist or not. Non-modal; edits go straight
// to WatchlistAlertService.

#include "services/markets/MarketDataTypes.h"
#include "storage/repositories/WatchlistRepository.h"

#include <QDialog>
#include <QVector>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QTableWidget;
class QWidget;

namespace fincept::screens {

class WatchlistAlertDialog : public QDialog {
    Q_OBJECT
  public:
    /// `quote` (may be null) seeds sensible default thresholds. An empty `symbol` shows the
    /// alerts of all symbols.
    WatchlistAlertDialog(const QString& symbol, const QString& watchlist_id, const services::QuoteData* quote,
                         QWidget* parent = nullptr);

    /// "Watching", "Off", or since when and why the alert is not being checked.
    static QString state_text(const WatchlistAlert& alert);

  private:
    void build_ui();
    void reload();
    /// The STATUS cells and the line above the table: what changes while the alerts stay the same.
    void refresh_states();
    void start_edit(const WatchlistAlert& a);
    void edit_selected();
    void delete_selected();
    void on_kind_changed();
    void save_editor();
    void use_quote(const QString& symbol, const services::QuoteData* quote);
    QVector<WatchlistAlert> shown_alerts() const;
    qint64 selected_id() const;
    void refresh_theme();

    bool all_symbols() const { return symbol_.isEmpty(); }

    QString symbol_;
    QString watchlist_id_;
    double last_price_ = 0;
    int price_digits_ = 2;
    WatchlistAlert editing_;
    QString error_; ///< why the last change was not made; empty after one that was

    QLabel* title_ = nullptr;
    QLabel* status_ = nullptr;
    QTableWidget* table_ = nullptr;
    QPushButton* add_btn_ = nullptr;
    QPushButton* edit_btn_ = nullptr;
    QPushButton* delete_btn_ = nullptr;
    QWidget* editor_ = nullptr;
    QLabel* editor_symbol_ = nullptr;
    QComboBox* kind_ = nullptr;
    QLabel* threshold_label_ = nullptr;
    QDoubleSpinBox* threshold_ = nullptr;
    QLabel* ma_label_ = nullptr;
    QComboBox* ma_period_ = nullptr;
    QCheckBox* repeat_ = nullptr;
    QCheckBox* enabled_ = nullptr;
    QLineEdit* note_ = nullptr;
    QPushButton* save_btn_ = nullptr;
    QPushButton* cancel_btn_ = nullptr;
};

} // namespace fincept::screens
