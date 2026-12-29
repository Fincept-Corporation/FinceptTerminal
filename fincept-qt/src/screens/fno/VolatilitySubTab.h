#pragma once
// VolatilitySubTab — what the options of the chain on screen say about the moves to come.
//
//   ┌ IV · RANK · PERCENTILE · EXPECTED MOVE · ONE DAY · SKEW · NET GAMMA · GAMMA FLIP ┐
//   ├ smile of this expiry (skew)          │ volatility by expiry ───────────────────┤
//   └ gamma of the open contracts by strike │ a year of implied and realised volatility ┘
//
// Reads the Chain tab's chain (hub, or the free delayed one), `option:term:*` for an Indian broker's other expiries,
// the volatility indices the exchanges publish (`market:history:*`) and services/options/OptionHistory for every
// other underlying. Subscriptions follow its visibility.

#include "screens/fno/FnoChainState.h"
#include "services/options/OptionChainTypes.h"
#include "services/options/OptionDays.h"

#include <QEvent>
#include <QPair>
#include <QString>
#include <QVector>
#include <QWidget>

class QLabel;
class QPushButton;
class QStackedWidget;

namespace fincept::ui {
class EmptyState;
class KpiStrip;
class LoadingSkeleton;
class TimeSeriesChart;
} // namespace fincept::ui

namespace fincept::screens::fno {

class VolatilitySubTab : public QWidget {
    Q_OBJECT
  public:
    explicit VolatilitySubTab(QWidget* parent = nullptr);
    ~VolatilitySubTab() override;

    /// The Chain tab's state and its free delayed chain, relayed by FnoScreen (see OISubTab).
    void set_chain_status(FnoChainStatus status, const QString& reason);
    void set_external_chain(const fincept::services::options::OptionChain& chain);

  signals:
    void open_chain_requested();

  protected:
    void showEvent(QShowEvent* e) override;
    void hideEvent(QHideEvent* e) override;
    void changeEvent(QEvent* e) override;

  private:
    void setup_ui();
    void retranslate();
    void update_body();
    void apply_chain(const fincept::services::options::OptionChain& chain);
    /// Everything this view listens to, for the underlying on screen.
    void subscribe();
    /// Another underlying: its volatility by expiry and its past year.
    void open_underlying();
    void read_history();
    void read_gauge();

    void render();
    void render_tiles();
    void render_smile();
    void render_term();
    void render_gamma();
    void render_history();
    void render_history_bar();
    void on_history_button();

    bool is_us() const;
    /// "NSE", "BSE", "US": whose days the history holds.
    QString exchange() const;
    double years_left() const;
    /// Today's volatility 30 days ahead and the days before it.
    double volatility_now(QVector<double>* earlier) const;

    fincept::services::options::OptionChain chain_;
    fincept::services::options::VolatilityTerm term_;
    QString term_problem_;
    fincept::services::options::volatility::GammaProfile gamma_;
    int gamma_expiries_ = 1; ///< that the gamma covers

    QString underlying_; ///< the series the term and the history are of: "<source>:<underlying>"
    fincept::services::options::history::PublishedVolatility published_;
    QVector<QPair<qint64, double>> gauge_, index_;
    QVector<fincept::OptionDay> days_;

    FnoChainStatus chain_status_ = FnoChainStatus::Loading;
    QString chain_reason_;

    QStackedWidget* body_ = nullptr;
    QWidget* content_ = nullptr;
    fincept::ui::LoadingSkeleton* skeleton_ = nullptr;
    fincept::ui::EmptyState* no_chain_ = nullptr;
    fincept::ui::KpiStrip* tiles_ = nullptr;
    fincept::ui::TimeSeriesChart* smile_ = nullptr;
    fincept::ui::TimeSeriesChart* by_expiry_ = nullptr;
    fincept::ui::TimeSeriesChart* gamma_chart_ = nullptr;
    fincept::ui::TimeSeriesChart* year_ = nullptr;
    int gamma_pane_ = 0;
    QLabel* gamma_note_ = nullptr;
    QLabel* history_note_ = nullptr;
    QPushButton* history_btn_ = nullptr;
};

} // namespace fincept::screens::fno
