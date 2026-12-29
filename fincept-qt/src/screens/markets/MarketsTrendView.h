#pragma once
// MarketsTrendView — the Markets screen's TREND page: where every symbol of the panels stands
// against its own 50- and 200-day average and its 52-week range, and what that says about the list
// as a whole.
//
//   tiles     share above the 200- and the 50-day average, names near a yearly high / low, today
//   map       one mark per name: long-term distance across, short-term distance up, coloured by
//             today's move. The four quarters are uptrend, pullback, recovery and downtrend
//   readings  what stands out, in sentences
//   moves     how today's moves are spread (on a page tall enough for it)
//   groups    where the names of each panel sit in their 52-week range; a click keeps one panel
//             bright on the map
//
// A plain widget: it is handed the quotes the screen already holds (set_members) and fetches
// nothing. The figures come from services/analytics/MarketInternals.

#include "services/analytics/MarketInternals.h"

#include <QStringList>
#include <QVector>
#include <QWidget>

class QFrame;

namespace fincept::ui {
class DistributionChart;
class InsightList;
class KpiStrip;
class PanelHeader;
class RangeRows;
class ScatterChart;
} // namespace fincept::ui

namespace fincept::screens {

class MarketsTrendView : public QWidget {
    Q_OBJECT
  public:
    explicit MarketsTrendView(QWidget* parent = nullptr);

    /// Every panel symbol with its quote, panels in reading order; a symbol on several panels once.
    void set_members(const QVector<services::analytics::InternalsMember>& members);
    /// The figures behind the page, one row per name (CSV); the panel kept bright, when one is.
    void export_table(QStringList* headers, QVector<QStringList>* rows) const;

  signals:
    void symbol_selected(const QString& symbol);
    void symbol_activated(const QString& symbol);

  protected:
    void changeEvent(QEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;

  private:
    void retranslate();
    void render();
    void render_tiles();
    void render_map();
    void render_moves();
    void render_groups();
    void render_readings();
    QString sentence(const services::analytics::InternalsFact& f, QString* basis) const;

    services::analytics::Internals internals_;
    QString focus_;    ///< panel kept bright on the map; empty = all
    QString selected_; ///< the name clicked last, ringed on the map

    ui::KpiStrip* tiles_ = nullptr;
    ui::PanelHeader* map_header_ = nullptr;
    ui::ScatterChart* map_ = nullptr;
    ui::PanelHeader* readings_header_ = nullptr;
    ui::InsightList* readings_ = nullptr;
    QFrame* moves_card_ = nullptr;
    ui::PanelHeader* moves_header_ = nullptr;
    ui::DistributionChart* moves_ = nullptr;
    ui::PanelHeader* groups_header_ = nullptr;
    ui::RangeRows* groups_ = nullptr;
};

} // namespace fincept::screens
