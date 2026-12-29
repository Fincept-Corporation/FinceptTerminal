#pragma once
// DerivOddsPanel — CHAIN & VOL's ODDS page: where do the option prices say the underlying will be at expiry?
//
//   tiles     the range that holds half of the chance and nine tenths of it, the chance of ending below a
//             price of the user's choice, and how much likelier big falls and rises are priced than in a
//             plain bell curve with the same volatility
//   curve     the chances of the selected expiry; a click chooses the price
//   expiries  the same ranges for every expiry on one price axis; a click selects one
//   readings  what stands out, in sentences
//
// Risk-neutral chances of the fitted smile, between the quoted strikes only; the page says so. A plain
// widget: it is handed the analysed chain and fetches nothing. The figures come from
// services/options/ImpliedDistribution. While hidden it only keeps what it is given.

#include "services/options/DerivMarketData.h"
#include "services/options/ImpliedDistribution.h"

#include <QString>
#include <QVector>
#include <QWidget>

class QDoubleSpinBox;
class QLabel;

namespace fincept::ui {
class InsightList;
class KpiStrip;
class PanelHeader;
class RangeRows;
} // namespace fincept::ui

namespace fincept::screens::deriv {

class DerivDensityChart;

class DerivOddsPanel : public QWidget {
    Q_OBJECT
  public:
    explicit DerivOddsPanel(QWidget* parent = nullptr);

    /// An analysed chain (services::options::market::analyse_chain). Another symbol starts at its own price.
    void set_chain(const services::options::market::FreeChain& chain);
    /// Index into the chain's expiries.
    void set_expiry(int index);
    /// The price the chances are split at.
    void set_level(double price);

  signals:
    /// Another expiry was clicked.
    void expiry_selected(int index);

  protected:
    void changeEvent(QEvent* e) override;
    void showEvent(QShowEvent* e) override;

  private:
    /// Why an expiry has no distribution.
    enum class Problem { None, NoFit, RoughFit, Contradicts, OneSided, FewStrikes };
    struct Expiry {
        QDate date{};
        int days = 0;
        services::options::implied::Slice slice{};
        services::options::implied::Outlook outlook{};
        Problem problem = Problem::NoFit;
        double at = 0; ///< the price where a contradiction lies
    };

    void retranslate();
    void refresh(bool chain_changed);
    void work_out();
    void render();
    void render_tiles(const Expiry* x);
    void render_expiries();
    void render_readings(const Expiry* x);
    const Expiry* current() const;
    QString problem_text(const Expiry& x) const;
    QString price_text(double v) const;

    services::options::market::FreeChain chain_;
    QVector<Expiry> expiries_;
    int index_ = 0;
    double level_ = services::options::implied::kNoChance;
    int decimals_ = 0;  ///< of the prices on the page, from the price of the underlying
    bool stale_ = true; ///< the chain has not been worked out yet
    bool dirty_ = true;

    ui::KpiStrip* tiles_ = nullptr;
    ui::PanelHeader* curve_header_ = nullptr;
    QLabel* level_label_ = nullptr;
    QDoubleSpinBox* level_edit_ = nullptr;
    DerivDensityChart* curve_ = nullptr;
    QLabel* note_ = nullptr;
    ui::PanelHeader* expiries_header_ = nullptr;
    ui::RangeRows* rows_ = nullptr;
    ui::PanelHeader* readings_header_ = nullptr;
    ui::InsightList* readings_ = nullptr;
};

} // namespace fincept::screens::deriv
