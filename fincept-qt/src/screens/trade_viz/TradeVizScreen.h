#pragma once
#include "screens/common/ISectionLinked.h"
#include "screens/common/IStatefulScreen.h"

#include <QComboBox>
#include <QEvent>
#include <QHash>
#include <QHideEvent>
#include <QJsonArray>
#include <QLabel>
#include <QList>
#include <QPointer>
#include <QPushButton>
#include <QShowEvent>
#include <QString>
#include <QTableWidget>
#include <QTimer>
#include <QToolButton>
#include <QVector>
#include <QWidget>

class QStackedWidget;

namespace fincept::services {
struct EconomicsResult;
}

namespace fincept::ui {
class EmptyState;
class LoadingSkeleton;
} // namespace fincept::ui

namespace fincept::screens {

class TradeDependencePanel;

/// One bilateral trade partner of the selected reporting country. Values are USD millions.
struct TradePartner {
    QString name;
    QString code;         // short label drawn on the chord (ISO3 for live data)
    double imports = 0.0; // reporter's imports FROM this partner
    double exports = 0.0; // reporter's exports TO this partner
    double total() const { return imports + exports; }
    double balance() const { return exports - imports; }
};

/// Trade Flow visualization.
/// Chord diagram showing bilateral trade flows + partner ranking table. Data is the
/// reporter's annual merchandise trade by partner from UN Comtrade (via
/// EconomicsService); a copy of the US figures of 2024 is shown only when the
/// live fetch for that selection is unavailable.
class TradeVizScreen : public QWidget, public IStatefulScreen, public ISectionLinked {
    Q_OBJECT
  public:
    explicit TradeVizScreen(QWidget* parent = nullptr);

    /// ISectionLinked — "country:<reporter>" (label "CN", name "China" or UN code "156"): picks that
    /// reporting country in its combo, as the user's pick does (loads its UN Comtrade flows).
    /// "" + focus = the same with focus as the reporter.
    bool open_section(const QString& section, const QString& focus) override;

    // IStatefulScreen — persists the filter combo selections
    // (country/order/period/year).
    QVariantMap save_state() const override;
    void restore_state(const QVariantMap& state) override;
    QString state_key() const override { return "trade_viz"; }

  protected:
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    void changeEvent(QEvent* event) override;

  private:
    void setup_ui();
    void retranslateUi();

    // ── Sub-builders ─────────────────────────────────────────────────────────
    QWidget* build_tab_bar();
    QWidget* build_filter_bar();
    QWidget* build_partner_table();

    // ── Data ─────────────────────────────────────────────────────────────────
    // Fetch the selected country/year (both flows) — a no-op when that dataset is
    // already shown or in flight. Cache-aware: EconomicsService answers repeats locally.
    // `automatic` (first show / a selection restored while hidden) passes the app-wide
    // AutoLoadGate; a country / year the user picks starts at once.
    void refresh_data(bool automatic = false);
    /// Starts both flows of loading_key_ (the gate slot, if any, is already held).
    void issue_fetch(int code, const QString& year);
    /// Stops the load in flight (EconomicsService::cancel for both flows) and frees the gate.
    void cancel_fetch();
    void release_gate();
    /// Designed states over the chord + table: a failure (plain sentence, RETRY, the raw
    /// text behind DETAILS) and "no records for this year" (TRY <previous year>).
    void show_failure(const QString& title, const QString& message, const QString& details);
    void show_no_records(const QString& title);
    void on_econ_result(const QString& request_id, const fincept::services::EconomicsResult& result);
    // Show `all` (any order) as the current dataset and repaint chord + table.
    // `stored_copy` marks the figures kept in the app: labelled above the table
    // as well as on the chord, and never exported as if it were data.
    void set_dataset(const QVector<TradePartner>& all, const QString& note, bool stored_copy = false);
    // No dataset to draw (loading / error / empty): clear both views and tell the user why.
    void show_message(const QString& note, const QString& message);
    // The US figures for 2024 kept in the app, shown only when UN Comtrade cannot be reached for them.
    void show_stored_copy(const QString& why);
    // Re-sort the current dataset by the "Order by" filter and repaint chord + table.
    void rebuild_views();
    void export_csv();
    void update_clock();

    // ── Widgets ──────────────────────────────────────────────────────────────
    QTableWidget* partner_table_ = nullptr;
    QLabel* clock_label_ = nullptr;
    QComboBox* country_combo_ = nullptr;
    QComboBox* order_combo_ = nullptr;
    QComboBox* period_combo_ = nullptr;
    QComboBox* year_combo_ = nullptr;
    QToolButton* prev_year_btn_ = nullptr;
    QToolButton* next_year_btn_ = nullptr;
    QPushButton* export_btn_ = nullptr;
    QPushButton* dependence_btn_ = nullptr;

    // Text-bearing widgets cached for retranslateUi.
    QList<QLabel*> tab_labels_; // Table (the active view)
    QLabel* flow_title_ = nullptr;
    QLabel* browse_label_ = nullptr;
    QLabel* order_caption_ = nullptr;
    QLabel* period_caption_ = nullptr;
    QPointer<QWidget> chord_widget_; // chord diagram (painter text re-rendered on update())

    // ── Dataset state ────────────────────────────────────────────────────────
    QVector<TradePartner> partners_;       // current dataset, all partners (views show the top 15)
    QVector<TradePartner> shown_;          // partners_ sorted by "Order by", capped at 15 — what is drawn
    QString shown_key_;                    // "<un code>_<year>" the dataset belongs to
    QString loading_key_;                  // key of the request in flight (empty when idle)
    QHash<QString, QJsonArray> flow_rows_; // "X" / "M" rows received for loading_key_
    QString dataset_note_;                 // provenance line for the chord widget + table
    bool stored_copy_ = false;             // current dataset is the copy kept in the app
    QLabel* source_note_ = nullptr;        // provenance line above the partner table
    QString empty_message_;                // chord centre text while partners_ is empty
    QStackedWidget* body_stack_ = nullptr; // 0 views_, 1 loading skeleton, 2 designed state
    QStackedWidget* views_ = nullptr;      // the dataset: 0 chord + table, 1 dependence_
    TradeDependencePanel* dependence_ = nullptr;
    void feed_dependence();
    fincept::ui::LoadingSkeleton* loading_ = nullptr;
    fincept::ui::EmptyState* state_ = nullptr;
    QString state_action_;                 // what the state's primary button does: "retry" | "prev_year"
    quint64 gate_ticket_ = 0;              // AutoLoadGate ticket of an automatic load (0 = none)

    // ── Timers ───────────────────────────────────────────────────────────────
    QTimer* clock_timer_ = nullptr;
};

} // namespace fincept::screens
