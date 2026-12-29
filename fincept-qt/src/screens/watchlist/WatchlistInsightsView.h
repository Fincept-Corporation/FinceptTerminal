#pragma once
// WatchlistInsightsView — the Watchlist screen's INSIGHTS page: which names lead the list, which of the
// latest moves are out of the ordinary, and how diversified the list really is.
//
//   tiles     two for each of the three questions
//   map       every name's return against the list's median, over three months across and over the last
//             one up; the selected name shows the path of its past six weeks
//   readings  what stands out, in sentences
//   moves     the latest move of each name in its own normal days, inside the range of its own year
//   history   the average correlation of the list through the year
//   pairs     the names that move most alike, inside the range of their own year
//
// A plain widget: it is handed the bars and quotes the screen already holds (set_members) and fetches
// nothing. The figures come from services/analytics/ListDynamics.

#include "services/analytics/ListDynamics.h"

#include <QHash>
#include <QVector>
#include <QWidget>

class QLabel;

namespace fincept::ui {
class InsightList;
class KpiStrip;
class PanelHeader;
class RangeRows;
class ScatterChart;
class TimeSeriesChart;
} // namespace fincept::ui

namespace fincept::screens {

class WatchlistInsightsView : public QWidget {
    Q_OBJECT
  public:
    explicit WatchlistInsightsView(QWidget* parent = nullptr);

    /// The names of the list in display order. `waiting` = those whose bars are still on their way,
    /// `failed` = those whose bars could not be loaded.
    void set_members(const QVector<services::analytics::ListMember>& members, int waiting, int failed = 0);
    /// The screen's current symbol: ringed on the map, with its path.
    void set_selected(const QString& symbol);

  signals:
    void symbol_selected(const QString& symbol);
    void symbol_activated(const QString& symbol);

  protected:
    void changeEvent(QEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;
    bool eventFilter(QObject* watched, QEvent* e) override;

  private:
    void retranslate();
    void render();
    void render_tiles();
    void render_map();
    void render_moves();
    void render_history();
    void render_pairs();
    void render_readings();
    void select(const QString& symbol);
    /// Why a chart is empty: `otherwise`, unless prices are missing.
    QString why_empty(const QString& otherwise) const;
    QString label(const QString& symbol) const;
    QString labels(const QStringList& symbols) const;
    QString sentence(const services::analytics::ListFact& f, QString* basis) const;

    QVector<services::analytics::ListMember> members_;
    QHash<QString, QString> label_; ///< symbol → what the page calls it
    int waiting_ = 0;
    int failed_ = 0;
    services::analytics::ListState state_;
    services::analytics::ListTogether together_;
    size_t together_key_ = 0; ///< of the bars `together_` was measured on
    QString selected_;
    bool roomy_ = true; ///< wide enough for company names and a second figure per row

    ui::KpiStrip* tiles_ = nullptr;
    ui::PanelHeader* map_header_ = nullptr;
    QLabel* path_note_ = nullptr; ///< whose path the line on the map is
    ui::ScatterChart* map_ = nullptr;
    ui::PanelHeader* readings_header_ = nullptr;
    ui::InsightList* readings_ = nullptr;
    ui::PanelHeader* moves_header_ = nullptr;
    ui::RangeRows* moves_ = nullptr;
    ui::PanelHeader* history_header_ = nullptr;
    ui::TimeSeriesChart* history_ = nullptr;
    ui::PanelHeader* pairs_header_ = nullptr;
    ui::RangeRows* pairs_ = nullptr;
};

} // namespace fincept::screens
