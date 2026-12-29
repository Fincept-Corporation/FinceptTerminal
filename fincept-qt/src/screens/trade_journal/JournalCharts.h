// src/screens/trade_journal/JournalCharts.h
#pragma once
// The Trade Journal's pictures of the trades: the month (JournalCalendarView), a breakdown by setup,
// symbol, weekday … (JournalReportsView), what the executions lost against the market
// (JournalExecutionView) and the running result (JournalCurveView). Each is given trades of one
// currency.

#include "services/trade_journal/JournalStats.h"
#include "services/trade_journal/TradeJournalService.h"
#include "ui/tables/LiveTableModel.h"

#include <QDate>
#include <QHash>
#include <QWidget>

class QComboBox;
class QFrame;
class QLabel;
class QPushButton;
class QStackedWidget;
class QTableView;

namespace fincept::ui {
class BarChart;
class EmptyState;
class HeatmapGrid;
class KeySortProxy;
class PanelHeader;
class TimeSeriesChart;
} // namespace fincept::ui

namespace fincept::screens {

class JournalCalendarView : public QWidget {
    Q_OBJECT
  public:
    explicit JournalCalendarView(QWidget* parent = nullptr);

    /// Of every period: the month on screen is chosen here. `today` on the traded exchanges' clock.
    void show_trades(const QVector<services::journal::Trade>& trades, const QString& currency, const QDate& today);
    void retranslate();
    QDate month() const { return month_; }
    void set_month(const QDate& any_day);

  signals:
    void day_chosen(const QDate& day);

  private:
    void draw();

    QMap<QDate, services::journal::DayResult> days_;
    QString currency_;
    QDate today_;
    QDate month_; ///< its first day
    ui::PanelHeader* header_ = nullptr;
    QPushButton* back_ = nullptr;
    QPushButton* forward_ = nullptr;
    QPushButton* now_ = nullptr;
    QLabel* total_ = nullptr;
    QLabel* weekdays_[7] = {};
    ui::HeatmapGrid* grid_ = nullptr;
};

/// A choice of groups, a bar and a row for each of them, and a line of text.
struct JournalBreakdown {
    QFrame* frame = nullptr;
    ui::PanelHeader* header = nullptr;
    QComboBox* by = nullptr;
    ui::BarChart* bars = nullptr;
    QStringList bar_keys; ///< the groups that have a bar
    QTableView* table = nullptr;
    QLabel* note = nullptr;
};

class JournalReportsView : public QWidget {
    Q_OBJECT
  public:
    explicit JournalReportsView(QWidget* parent = nullptr);

    /// `accounts`: id → name.
    void show_trades(const QVector<services::journal::Trade>& trades, const QString& currency,
                     const QHash<QString, QString>& accounts);
    void retranslate();
    services::journal::GroupBy grouping() const;
    void set_grouping(services::journal::GroupBy by);

  signals:
    /// Show the trades behind this group.
    void group_chosen(fincept::services::journal::GroupBy by, const QString& key);
    void grouping_changed();

  private:
    void draw();
    QVariant cell(const services::journal::Group& group, int column, int role) const;

    QVector<services::journal::Trade> trades_;
    QString currency_;
    QHash<QString, QString> accounts_;
    ui::LiveTableModel<services::journal::Group> groups_;
    ui::KeySortProxy* sorted_ = nullptr;
    JournalBreakdown view_;
};

class JournalExecutionView : public QWidget {
    Q_OBJECT
  public:
    explicit JournalExecutionView(QWidget* parent = nullptr);

    /// `trades` of `book`.
    void show_trades(const services::TradeJournalService::BookPtr& book,
                     const QVector<services::journal::Trade>& trades, const QString& currency);
    void retranslate();
    services::journal::ExecutionBy grouping() const;
    void set_grouping(services::journal::ExecutionBy by);

  signals:
    void grouping_changed();

  private:
    void draw();
    QVariant cell(const services::journal::ExecutionGroup& group, int column, int role) const;

    services::TradeJournalService::BookPtr book_;
    QVector<services::journal::Trade> trades_;
    QString currency_;
    ui::LiveTableModel<services::journal::ExecutionGroup> groups_;
    ui::KeySortProxy* sorted_ = nullptr;
    JournalBreakdown view_;
    QLabel* total_ = nullptr;
    QStackedWidget* pages_ = nullptr;
    ui::EmptyState* nothing_ = nullptr;
};

class JournalCurveView : public QWidget {
    Q_OBJECT
  public:
    explicit JournalCurveView(QWidget* parent = nullptr);

    void show_trades(const QVector<services::journal::Trade>& trades, const QString& currency);
    void retranslate();

  private:
    ui::PanelHeader* header_ = nullptr;
    ui::TimeSeriesChart* chart_ = nullptr;
    int drawdown_pane_ = 0;
};

} // namespace fincept::screens
