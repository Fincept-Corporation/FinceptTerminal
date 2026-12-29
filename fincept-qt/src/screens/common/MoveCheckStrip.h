#pragma once
// MoveCheckStrip — "is this move normal?" for one name, in the width of a detail pane (about 320 px): the
// latest move measured in the name's own normal days and set among the moves of its past year, the volume
// against an average day, the distance from the yearly high and the year's worst fall.
//
// Shared by the detail panes of Markets and Watchlist. A plain widget: it is handed the year of daily bars
// and the quote the pane already holds and fetches nothing. The figures come from
// services/analytics/NormalDay.

#include "services/analytics/NormalDay.h"

#include <QDateTime>
#include <QVector>
#include <QWidget>

class QGridLayout;
class QLabel;

namespace fincept::ui {
class DistributionChart;
}

namespace fincept::screens {

class MoveCheckStrip : public QWidget {
    Q_OBJECT
  public:
    explicit MoveCheckStrip(QWidget* parent = nullptr);

    /// Another name is shown: nothing is known about it yet.
    void clear();
    /// A year of daily bars; empty = there are none.
    void set_bars(const QVector<services::HistoryPoint>& bars);
    /// `usable` = delivered and not an old copy. `now_utc` decides whether the session is still running.
    void set_quote(const services::QuoteData& quote, bool usable,
                   const QDateTime& now_utc = QDateTime::currentDateTimeUtc());

  protected:
    void changeEvent(QEvent* e) override;

  private:
    enum Row { Rank, Volume, High, Fall, kRows };

    void retranslate();
    void render();
    void set_row(Row row, const QString& text, const QString& tip = {});

    services::analytics::DailySeries series_;
    bool has_bars_ = false; ///< delivered, though they may be empty
    services::QuoteData quote_;
    bool usable_ = false;
    QDateTime now_;

    QLabel* title_ = nullptr;
    QLabel* verdict_ = nullptr;
    QLabel* basis_ = nullptr;
    QLabel* year_caption_ = nullptr;
    ui::DistributionChart* year_ = nullptr;
    QLabel* caption_[kRows] = {};
    QLabel* text_[kRows] = {};
};

} // namespace fincept::screens
