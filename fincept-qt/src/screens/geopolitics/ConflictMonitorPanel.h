// src/screens/geopolitics/ConflictMonitorPanel.h
#pragma once
#include "services/geopolitics/GeopoliticsTypes.h"

#include <QComboBox>
#include <QEvent>
#include <QLabel>
#include <QPushButton>
#include <QSet>
#include <QTableWidget>
#include <QVariantMap>
#include <QVBoxLayout>
#include <QWidget>

class QStackedWidget;

namespace fincept::ui {
class AutoLoadPane;
class EmptyState;
class WorldMapWidget;
} // namespace fincept::ui

namespace fincept::screens {

class GeoBriefingPanel;

/// Shows geopolitical events in a sortable table with category color coding
/// and an interactive world map plotting event locations.
class ConflictMonitorPanel : public QWidget {
    Q_OBJECT
  public:
    explicit ConflictMonitorPanel(QWidget* parent = nullptr);
    /// `fit_map` re-frames the map around the new pins; pass false for background
    /// refreshes so the user's pan/zoom survives.
    void set_events(const QVector<fincept::services::geo::NewsEvent>& events, bool fit_map = true);

    /// Map camera, basemap and layers — persisted with the screen state.
    QVariantMap map_view_state() const;
    void restore_map_view_state(const QVariantMap& state);
    /// Event categories hidden from the map (legend toggles). The table and the
    /// statistics keep every event.
    void set_hidden_categories(const QSet<QString>& categories);
    const QSet<QString>& hidden_categories() const { return hidden_categories_; }
    /// Why the map has no events (signed out, no credits, request failed); empty clears it.
    void set_map_message(const QString& text);

    /// The area under the map: the shared AutoLoadPane (Manual — events cost
    /// credits) around the events table. The screen wires its start / render /
    /// preview; the pane shows the remembered page with its "as of", the
    /// preview of a paid load, a skeleton while loading, or the failure + RETRY.
    fincept::ui::AutoLoadPane* events_pane() const { return events_pane_; }
    /// Shown inside the pane's content when a loaded page has no events.
    fincept::ui::EmptyState* no_match_state() const { return no_match_state_; }
    bool has_events() const { return !events_.isEmpty(); }

  signals:
    /// The map view (pan / zoom / basemap) changed and settled.
    void map_view_changed();

  protected:
    void changeEvent(QEvent* event) override;

  private:
    void build_ui();
    QWidget* build_sidebar();
    QWidget* build_overview_section(QWidget* parent);
    QWidget* build_top_categories_section(QWidget* parent);
    QWidget* build_hotspots_section(QWidget* parent);
    QWidget* build_event_details_section(QWidget* parent);
    QWidget* make_section_header(const QString& text, QWidget* parent);
    QWidget* make_divider(QWidget* parent);
    QWidget* make_stat_tile(const QString& label, QLabel** value_out, QWidget* parent);
    void retranslateUi();

    void update_stats(const QVector<fincept::services::geo::NewsEvent>& events);
    void update_hotspots(const QVector<fincept::services::geo::NewsEvent>& events);
    void update_map(const QVector<fincept::services::geo::NewsEvent>& events, bool fit_map);
    /// The table, the briefing while its button is on, or the no-match state.
    void show_events_page();

    // Map
    fincept::ui::WorldMapWidget* map_widget_ = nullptr;
    QComboBox* map_type_combo_ = nullptr; // basemap selector in the map toolbar
    QVector<fincept::services::geo::NewsEvent> events_; // the page on screen (map re-filters it)
    QSet<QString> hidden_categories_;
    QString map_message_; // set by the screen (errors); a local "nothing mapped" note otherwise

    QTableWidget* events_table_ = nullptr;
    fincept::ui::AutoLoadPane* events_pane_ = nullptr;
    QStackedWidget* table_stack_ = nullptr; // pane content: 0 table, 1 no-match state
    fincept::ui::EmptyState* no_match_state_ = nullptr;
    QPushButton* briefing_btn_ = nullptr;
    GeoBriefingPanel* briefing_ = nullptr;

    // Overview tiles
    QLabel* stat_total_ = nullptr;
    QLabel* stat_mapped_ = nullptr;
    QLabel* stat_countries_ = nullptr;

    // Top categories list
    QVBoxLayout* stats_layout_ = nullptr;

    // Hotspots (top countries) list
    QVBoxLayout* hotspots_layout_ = nullptr;

    // Selected event detail
    QLabel* detail_title_ = nullptr;
    QLabel* detail_category_ = nullptr;
    QLabel* detail_country_ = nullptr;
    QLabel* detail_city_ = nullptr;
    QLabel* detail_date_ = nullptr;
    QLabel* detail_source_ = nullptr;
    QPushButton* detail_open_btn_ = nullptr;
    QWidget* detail_panel_ = nullptr;
    QLabel* empty_state_ = nullptr;
    QString current_url_;

    // Static text widgets (cached for retranslateUi)
    QLabel* hdr_overview_ = nullptr;
    QLabel* hdr_top_categories_ = nullptr;
    QLabel* hdr_hotspots_ = nullptr;
    QLabel* hdr_event_details_ = nullptr;
    QLabel* tile_events_lbl_ = nullptr;
    QLabel* tile_mapped_lbl_ = nullptr;
    QLabel* tile_nations_lbl_ = nullptr;
    QLabel* field_country_lbl_ = nullptr;
    QLabel* field_city_lbl_ = nullptr;
    QLabel* field_date_lbl_ = nullptr;
    QLabel* field_source_lbl_ = nullptr;
};

} // namespace fincept::screens
