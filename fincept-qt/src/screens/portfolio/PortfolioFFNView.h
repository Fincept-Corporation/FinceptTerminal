// src/screens/portfolio/PortfolioFFNView.h
#pragma once
#include "screens/portfolio/PortfolioTypes.h"
#include "services/portfolio/PortfolioAnalyticsService.h"

#include <QHash>
#include <QJsonObject>
#include <QJsonValue>
#include <QLabel>
#include <QPushButton>
#include <QSet>
#include <QStackedWidget>
#include <QTabWidget>
#include <QTableWidget>
#include <QVector>
#include <QWidget>

#include <functional>

namespace fincept::ui {
class AutoLoadPane;
class BarChart;
class EmptyState;
class KpiStrip;
class TimeSeriesChart;
} // namespace fincept::ui

namespace fincept::screens {

class PortfolioSharedRun;

/// FFN (Financial Functions) analytics view with 6 sub-tabs: OVERVIEW,
/// BENCHMARK, OPTIMISATION, REBASED, DRAWDOWNS, ROLLING. One ffn_analysis.py run
/// fills all six (PortfolioSharedRun: whichever tab is shown first starts it on
/// first show — class B, free, local Python + a 1-year price download — the
/// others join it or open on its result). Results are remembered per portfolio
/// and holdings ("as of") and refreshed quietly when older than
/// kPortfolioScriptMaxAgeS. Python goes through PortfolioAnalyticsService (D1/P6).
class PortfolioFFNView : public QWidget {
    Q_OBJECT
  public:
    explicit PortfolioFFNView(QWidget* parent = nullptr);
    ~PortfolioFFNView() override;

    void set_data(const portfolio::PortfolioSummary& summary, const QString& currency);

    /// The benchmark's daily levels: the BENCHMARK tiles show its last year at once. Every
    /// comparison waits for the ffn run, which measures book and benchmark over the same days.
    void set_benchmark(const portfolio::MarketAnalytics& analytics);

  signals:
    void back_requested();
    /// The empty-book state's BUY action.
    void add_position_requested();

  protected:
    void changeEvent(QEvent* event) override;

  private:
    /// One result tab: its AutoLoadPane, and the empty-book state beside it.
    struct ResultTab {
        QStackedWidget* stack = nullptr; ///< pane | empty-book state
        ui::AutoLoadPane* pane = nullptr;
        ui::EmptyState* empty = nullptr; ///< created on first need
        std::function<QString()> empty_text;
        std::function<void()> render; ///< draws ffn_data_ into the tab
    };

    void build_ui();
    void retranslateUi();
    /// Table items and built series carry their colours: re-render the visible tab
    /// after an appearance change, the others on their next show.
    void on_appearance_settled();
    void rerender_if_stale(ResultTab& tab);

    ResultTab& new_tab(ResultTab& tab, QWidget* parent, int shape, std::function<void()> render);
    void set_empty_book(bool empty);
    void on_tab_changed(int index);
    ResultTab* tab_for_index(int index);
    ui::AutoLoadPane* current_pane();

    // Per-tab renderers — read ffn_data_
    void update_overview();
    void update_benchmark();
    void update_bench_strip(); ///< the benchmark's own figures: from the run, until it lands from the local levels
    void update_optimization();
    void update_rebased();
    void update_drawdowns();
    void update_rolling();

    void launch_ffn(quint64 run_id);
    /// The BENCHMARK tab's remembered result; empty until a run has landed for this book.
    QJsonObject benchmark_result() const;
    QString benchmark_info_text() const;
    QString optimization_note_text() const;

    // ── Header ────────────────────────────────────────────────────────────────
    QPushButton* back_btn_ = nullptr;
    QPushButton* run_btn_ = nullptr;
    QLabel* status_label_ = nullptr; ///< "as of …" of the tab on screen
    QLabel* title_label_ = nullptr;

    // ── Tab container ─────────────────────────────────────────────────────────
    QTabWidget* tabs_ = nullptr;
    ResultTab overview_tab_;
    ResultTab benchmark_tab_;
    ResultTab optimization_tab_;
    ResultTab rebased_tab_;
    ResultTab drawdowns_tab_;
    ResultTab rolling_tab_;

    // Section headers — kept so retranslateUi can refresh them after a language
    // switch without rebuilding the entire view.
    QLabel* overview_hdr_ = nullptr;
    QLabel* benchmark_hdr_ = nullptr;
    QLabel* optimization_hdr_ = nullptr;
    QLabel* weights_hdr_ = nullptr;
    QLabel* stats_hdr_ = nullptr;
    QLabel* opt_note_ = nullptr; ///< what a past year says about weights computed from it

    // ── Overview tab ──────────────────────────────────────────────────────────
    ui::KpiStrip* overview_kpis_ = nullptr;
    QTableWidget* overview_table_ = nullptr;

    // ── Benchmark tab ─────────────────────────────────────────────────────────
    ui::KpiStrip* bench_kpis_ = nullptr; ///< the benchmark alone, see update_bench_strip()
    QTableWidget* benchmark_table_ = nullptr;
    QLabel* benchmark_info_label_ = nullptr;

    // ── Optimisation tab ──────────────────────────────────────────────────────
    ui::BarChart* opt_bars_ = nullptr;
    QTableWidget* opt_weights_table_ = nullptr;
    QTableWidget* opt_stats_table_ = nullptr;

    // ── Rebased / drawdowns / rolling tabs ────────────────────────────────────
    ui::TimeSeriesChart* rebased_chart_ = nullptr;
    ui::TimeSeriesChart* drawdowns_chart_ = nullptr;
    QStackedWidget* rolling_content_ = nullptr; ///< chart | "needs two holdings"
    ui::TimeSeriesChart* rolling_chart_ = nullptr;
    ui::EmptyState* rolling_empty_ = nullptr;

    // ── Runs ──────────────────────────────────────────────────────────────────
    PortfolioSharedRun* shared_ = nullptr;
    QHash<quint64, services::AnalyticsRequest> requests_; ///< shared-run id -> script request
    QSet<ui::AutoLoadPane*> theme_stale_;

    // ── State ─────────────────────────────────────────────────────────────────
    portfolio::PortfolioSummary summary_;
    QString currency_;
    QJsonObject ffn_data_;             // the ffn_analysis.py result being rendered
    portfolio::MarketAnalytics analytics_; ///< benchmark levels, via set_benchmark()
    QString benchmark_symbol_;             ///< the default of the user's currency until set_data()
    bool has_data_ = false;
    bool empty_book_ = false;
};

} // namespace fincept::screens
