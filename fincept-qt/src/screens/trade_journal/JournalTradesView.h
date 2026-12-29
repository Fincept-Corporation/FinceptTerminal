// src/screens/trade_journal/JournalTradesView.h
#pragma once
// JournalTradesView — the list of trades, and beside it the selected one: what it is made of, what is
// missing in it, and the user's plan and notes. Notes save themselves a moment after the last key.

#include "services/trade_journal/TradeJournalService.h"
#include "ui/tables/LiveTableModel.h"

#include <QTimer>
#include <QWidget>

class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QTableView;

namespace fincept::ui {
class KeySortProxy;
class PanelHeader;
} // namespace fincept::ui

namespace fincept::screens {

class JournalTradesView : public QWidget {
    Q_OBJECT
  public:
    using Trade = services::journal::Trade;
    using BookPtr = services::TradeJournalService::BookPtr;

    explicit JournalTradesView(QWidget* parent = nullptr);
    ~JournalTradesView() override;

    /// `trades` of `book`, in one currency.
    void show_trades(const BookPtr& book, const QVector<Trade>& trades);
    /// Write a note that is still waiting for its moment.
    void flush();
    void retranslate();
    QString selected() const { return selected_; }
    /// The trade selected() named in an earlier run, or the first there is. Before show_trades(): the one
    /// to select then.
    void select(const QString& id);

  signals:
    /// `screen`: a screen id; the symbol is the journal's.
    void open_symbol(const QString& screen, const QString& symbol, const QString& exchange);
    void entry_wanted(const fincept::services::journal::Trade& trade);
    void settlement_wanted(const fincept::services::journal::Trade& trade);
    void contract_size_wanted(const fincept::services::journal::Trade& trade);
    void fill_removal_wanted(const fincept::services::journal::Fill& fill);
    void failed(const QString& message);

  protected:
    void hideEvent(QHideEvent* event) override;

  private:
    /// One leg of the selected trade.
    struct LegRow {
        services::journal::Fill fill;
        services::journal::FillCost cost; ///< of the part that belongs to the trade
        services::journal::Slippage slip; ///< the same
        double quantity = 0;
        bool entry = true;
    };

    static QString id_of(const Trade& trade) { return trade.account_id + QLatin1Char('|') + trade.key; }
    QVariant cell(const Trade& trade, int column, int role) const;
    QVariant leg_cell(const LegRow& leg, int column, int role) const;
    QWidget* build_list();
    QWidget* build_detail();
    void context_menu(const QPoint& at);
    void show_selected();
    void fill_note(const Trade* trade);
    void note_edited();
    void review_r();
    const Trade* current() const { return trades_.row_for_key(selected_); }

    BookPtr book_;
    ui::LiveTableModel<Trade> trades_;
    ui::LiveTableModel<LegRow> legs_;
    ui::KeySortProxy* sorted_ = nullptr;
    QTableView* table_ = nullptr;
    QComboBox* which_ = nullptr;
    ui::PanelHeader* list_header_ = nullptr;
    QString selected_;

    QWidget* detail_ = nullptr;
    ui::PanelHeader* detail_header_ = nullptr;
    QLabel* result_ = nullptr;
    QLabel* summary_ = nullptr;
    QLabel* problem_ = nullptr;
    QPushButton* repair_ = nullptr;
    QTableView* legs_table_ = nullptr;
    ui::KeySortProxy* legs_sorted_ = nullptr;

    QPushButton* remove_ = nullptr;

    QLabel* labels_[5] = {};
    QComboBox* setup_ = nullptr;
    QLineEdit* tags_ = nullptr;
    QLineEdit* stop_ = nullptr;
    QLineEdit* target_ = nullptr;
    QComboBox* rating_ = nullptr;
    QPlainTextEdit* text_ = nullptr;
    QLabel* r_ = nullptr;
    QTimer save_timer_;
    std::optional<Trade> edited_; ///< whose note is waiting to be saved
    bool filling_ = false;
};

} // namespace fincept::screens
