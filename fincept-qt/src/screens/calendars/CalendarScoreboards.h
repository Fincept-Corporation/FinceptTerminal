#pragma once
// CalendarScoreboards — what the loaded page of a calendar says as a whole, beside its table.
//
//   EarningsScoreboard   which companies beat, met or missed their estimates: the share, how far
//                        from the estimate, the largest surprises, day by day with what is to come
//   ReleaseScoreboard    which economic releases came in away from the consensus, seen against the
//                        change that was expected, and which earlier values were revised. No green
//                        or red: a higher number is good for some releases and bad for others
//
// Plain widgets: they are handed the rows on screen and fetch nothing. The figures come from
// services/equity/CalendarScore.

#include "services/equity/CalendarScore.h"

#include <QDate>
#include <QString>
#include <QVector>
#include <QWidget>

class QFrame;
class QGridLayout;
class QTableWidget;

namespace fincept::ui {
class BarChart;
class DistributionChart;
class InsightList;
class KpiStrip;
class PanelHeader;
class RangeRows;
} // namespace fincept::ui

namespace fincept::screens {

/// Which part of the calendar the rows are.
struct CalendarPageInfo {
    QDate from{};
    QDate to{};
    int events = 0;   ///< on the page, before the filters above the table
    int total = 0;    ///< in the whole range; 0 = not known
    QString filter{}; ///< the filter in force, for the reader ("only my names", "US"); empty = none
};

class EarningsScoreboard : public QWidget {
    Q_OBJECT
  public:
    explicit EarningsScoreboard(QWidget* parent = nullptr);

    void set_reports(const QVector<services::equity::ReportRow>& reports, const CalendarPageInfo& page);

  signals:
    void symbol_activated(const QString& symbol);

  protected:
    void changeEvent(QEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;

  private:
    void retranslate();
    void arrange();
    void render();
    void render_tiles();
    void render_spread();
    void render_largest();
    void render_days();
    void render_readings();
    /// Why there is no surprise to show; empty when there is one.
    QString missing() const;

    QVector<services::equity::ReportRow> reports_;
    CalendarPageInfo page_;
    services::equity::EarningsScore score_;
    int layout_ = -1;

    ui::KpiStrip* tiles_ = nullptr;
    QGridLayout* grid_ = nullptr;
    QFrame* spread_card_ = nullptr;
    QFrame* largest_card_ = nullptr;
    QFrame* days_card_ = nullptr;
    QFrame* readings_card_ = nullptr;
    ui::PanelHeader* spread_header_ = nullptr;
    ui::PanelHeader* largest_header_ = nullptr;
    ui::PanelHeader* days_header_ = nullptr;
    ui::PanelHeader* readings_header_ = nullptr;
    ui::DistributionChart* spread_ = nullptr;
    ui::RangeRows* largest_ = nullptr;
    ui::BarChart* days_ = nullptr;
    ui::InsightList* readings_ = nullptr;
};

class ReleaseScoreboard : public QWidget {
    Q_OBJECT
  public:
    explicit ReleaseScoreboard(QWidget* parent = nullptr);

    void set_releases(const QVector<services::equity::ReleaseRow>& releases, const CalendarPageInfo& page);

  protected:
    void changeEvent(QEvent* e) override;

  private:
    void retranslate();
    void render();
    QString name_of(const services::equity::ReleaseRow& r) const;

    QVector<services::equity::ReleaseRow> releases_;
    CalendarPageInfo page_;
    services::equity::ReleaseScore score_;

    ui::KpiStrip* tiles_ = nullptr;
    ui::PanelHeader* gaps_header_ = nullptr;
    ui::PanelHeader* revisions_header_ = nullptr;
    ui::PanelHeader* readings_header_ = nullptr;
    ui::RangeRows* gaps_ = nullptr;
    QTableWidget* revisions_ = nullptr;
    ui::InsightList* readings_ = nullptr;
};

} // namespace fincept::screens
