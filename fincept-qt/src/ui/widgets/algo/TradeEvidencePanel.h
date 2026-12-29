// src/ui/widgets/algo/TradeEvidencePanel.h
#pragma once
// TradeEvidencePanel — what a set of closed trades proves, for any report that has one: is this an
// edge or luck, does it hang on a few trades, what would a stop at every distance have made of it,
// which exits and which side earn the money, and how much more cost can it carry.
//
//   auto* evidence = new ui::algo::TradeEvidencePanel(pages);
//   evidence->set_trades(outcomes, years, QStringLiteral("USD"));
//
// A plain view of services/analytics/TradeSetStats.h: it is handed trades and never asks for any.
// Work is done only while it is visible (a set that arrives earlier is drawn when it is shown).

#include "services/analytics/TradeSetStats.h"

#include <QString>
#include <QVector>
#include <QWidget>

class QFrame;
class QGridLayout;

namespace fincept::ui {
class BarChart;
class InsightList;
class KpiStrip;
class PanelHeader;
class RangeRows;
class ScatterChart;
class TimeSeriesChart;
} // namespace fincept::ui

namespace fincept::ui::algo {

class TradeEvidencePanel : public QWidget {
    Q_OBJECT
  public:
    explicit TradeEvidencePanel(QWidget* parent = nullptr);

    /// Closed trades in the order they were closed; `years` = length of the period they come from
    /// (NaN = not known), `currency` = ISO code of their money.
    void set_trades(const QVector<services::analytics::trades::TradeOutcome>& trades, double years,
                    const QString& currency);
    void clear();

  signals:
    /// A trade was clicked in the picture: its index in the vector handed over.
    void trade_clicked(int index);

  protected:
    void changeEvent(QEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;
    void showEvent(QShowEvent* e) override;

  private:
    void build();
    void place_cards();
    void retranslate();
    void render();
    void render_tiles();
    void render_scatter();
    void render_stops();
    void render_best();
    void render_groups();
    void render_course();
    void render_readings();
    QString money(double v) const;
    QString exit_name(const QString& key) const;
    QString sentence(const services::analytics::trades::TradeFact& fact, QString* basis) const;

    QVector<services::analytics::trades::TradeOutcome> trades_;
    double years_ = services::analytics::kNoStat;
    QString currency_;
    services::analytics::trades::TradeEvidence evidence_;
    bool stale_ = false; ///< trades_ changed while hidden

    QGridLayout* grid_ = nullptr;
    QVector<QFrame*> cards_; ///< in reading order
    int columns_ = 0;
    KpiStrip* tiles_ = nullptr;
    PanelHeader* scatter_header_ = nullptr;
    ScatterChart* scatter_ = nullptr;
    PanelHeader* stops_header_ = nullptr;
    TimeSeriesChart* stops_ = nullptr;
    int stops_total_ = -1;
    PanelHeader* readings_header_ = nullptr;
    InsightList* readings_ = nullptr;
    PanelHeader* best_header_ = nullptr;
    BarChart* best_ = nullptr;
    PanelHeader* groups_header_ = nullptr;
    RangeRows* groups_ = nullptr;
    PanelHeader* course_header_ = nullptr;
    RangeRows* course_ = nullptr;
};

} // namespace fincept::ui::algo
