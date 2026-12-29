// src/screens/trade_journal/TradeJournalScreen.h
#pragma once
// TRADE JOURNAL — every execution of the user's broker accounts, recorded by TradeJournalService, and
// the trades made of them: a list with notes, a calendar, breakdowns, what the executions lost against
// the market, and the running result. Live and paper trades are two books, never one (a second panel
// shows them side by side); amounts in different currencies are never added.

#include "screens/common/ISectionLinked.h"
#include "screens/common/IStatefulScreen.h"
#include "services/trade_journal/JournalStats.h"
#include "services/trade_journal/TradeJournalService.h"

#include <QDate>
#include <QSet>
#include <QTimer>
#include <QVector>
#include <QWidget>

#include <optional>

class QDateEdit;
class QLabel;
class QMenu;
class QPushButton;
class QStackedWidget;
class QTabBar;

namespace fincept::ui {
class EmptyState;
class KpiStrip;
class ScreenCommandBar;
class ScreenStatusBar;
} // namespace fincept::ui

namespace fincept::screens {

class JournalCalendarView;
class JournalCurveView;
class JournalExecutionView;
class JournalReportsView;
class JournalTradesView;

class TradeJournalScreen : public QWidget, public IStatefulScreen, public ISectionLinked {
    Q_OBJECT
  public:
    explicit TradeJournalScreen(QWidget* parent = nullptr);

    void restore_state(const QVariantMap& state) override;
    QVariantMap save_state() const override;
    QString state_key() const override { return QStringLiteral("trade_journal"); }
    void flush_pending_state() override;

    /// ISectionLinked — "trades" | "calendar" | "reports" | "execution" | "curve" | "import" (also
    /// "tab:<key>"); `focus` = what to filter by (a symbol, a setup, "#tag").
    bool open_section(const QString& section, const QString& focus) override;

  public slots:
    /// F5: read the brokers' lists now, and make the book anew.
    void refresh();

  protected:
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    void changeEvent(QEvent* event) override;

  private:
    using Ledger = services::TradeJournalService::Ledger;
    struct GroupFilter {
        services::journal::GroupBy by = services::journal::GroupBy::Setup;
        QString key;
    };
    /// What the button of the empty page does.
    enum class Offer { TryAgain, ShowAll, Import, OpenTrading };

    void build_bars();
    void build_views();
    void retranslate();

    /// Asks for the book again if it changed and somebody is looking.
    void bring_up_to_date();
    /// Everything on screen, out of the book there is.
    void show_book();
    /// The chosen view with what it is to show, or why there is nothing.
    void show_page();
    void show_figures();
    void show_empty();
    void show_recording();
    void show_chips();
    QVector<services::journal::Trade> of_account(const QVector<services::journal::Trade>& trades) const;
    /// Those the filters let through, but of this period.
    QVector<services::journal::Trade> matching(const QVector<services::journal::Trade>& trades,
                                               services::journal::Period period) const;
    QHash<QString, QString> account_names() const;

    void set_ledger(Ledger ledger);
    void set_period(services::journal::Period period);
    /// The days in the two fields, whichever way round they are.
    void take_range();
    void set_text(const QString& text);
    void filters_changed();
    void clear_filters();

    void fill_account_menu();
    void fill_currency_menu();
    void fill_import_menu();
    void export_table(bool trades);
    void run_import();
    void take_back(const QString& source);
    void enter_fill(const services::journal::Fill& draft, bool fixed, const QString& about);
    void open_symbol(const QString& screen, const QString& symbol, const QString& exchange);

    Ledger ledger_ = Ledger::Live;
    QString account_;  ///< empty = all of them
    QString currency_; ///< as chosen; empty = the one with the most trades
    QString shown_currency_;
    services::journal::Filter filter_;
    std::optional<GroupFilter> group_;
    bool stale_ = true;                           ///< the book changed while the screen was hidden
    services::TradeJournalService::BookPtr book_; ///< the one on screen; null before the first
    QVector<services::journal::Trade> shown_;     ///< the trades that match all of the above
    QSet<QWidget*> up_to_date_;                   ///< the views that have been given them
    Offer offer_ = Offer::Import;

    ui::ScreenCommandBar* bar_ = nullptr;
    QMenu* account_menu_ = nullptr;
    QMenu* currency_menu_ = nullptr;
    QMenu* import_menu_ = nullptr;
    QMenu* export_menu_ = nullptr;
    QPushButton* financial_year_ = nullptr;
    QPushButton* group_button_ = nullptr; ///< there while the trades of one group are shown
    QWidget* range_ = nullptr;
    QDateEdit* from_ = nullptr;
    QDateEdit* to_ = nullptr;
    QTimer text_timer_;

    ui::KpiStrip* figures_ = nullptr;
    QLabel* left_out_ = nullptr;
    QTabBar* tabs_ = nullptr;
    QStackedWidget* pages_ = nullptr;
    QVector<QWidget*> views_; ///< in the order of the tabs
    JournalTradesView* trades_ = nullptr;
    JournalCalendarView* calendar_ = nullptr;
    JournalReportsView* reports_ = nullptr;
    JournalExecutionView* execution_ = nullptr;
    JournalCurveView* curve_ = nullptr;
    ui::EmptyState* empty_ = nullptr;
    ui::ScreenStatusBar* status_ = nullptr;
};

} // namespace fincept::screens
