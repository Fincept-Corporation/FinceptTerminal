#pragma once
// DerivStressPanel — why a stress scenario gains or loses: every scenario as a bar made of its parts (price,
// curvature, volatility, time and rates, rest), the selected one as a waterfall that builds up its result,
// and what stands out. The worst scenario is selected until the user picks another by its bar.
//
// The parts are Taylor terms at today's Greeks of the position; what they leave is shown as the rest. A plain
// widget: it is handed the stress results of the page. The figures come from services/options/StressSplit.
// While hidden it only keeps what it is given.

#include "services/options/StressSplit.h"

#include <QString>
#include <QVector>
#include <QWidget>

class QFrame;
class QGridLayout;
class QLabel;

namespace fincept::ui {
class BarChart;
class InsightList;
class PanelHeader;
} // namespace fincept::ui

namespace fincept::screens::deriv {

class DerivStressPanel : public QWidget {
    Q_OBJECT
  public:
    explicit DerivStressPanel(QWidget* parent = nullptr);

    /// One revalued scenario; `result` is its profit or loss against today's value (NaN = not computed).
    struct Result {
        QString name{};
        services::options::scenario::Shock shock{};
        double result = 0;
    };
    /// `greeks` of the whole position before any shock. A row without a shock is left out.
    void set_results(const services::options::stress::Greeks& greeks, double spot, const QString& currency,
                     const QVector<Result>& results);

  protected:
    void changeEvent(QEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;
    void showEvent(QShowEvent* e) override;

  private:
    void retranslate();
    /// The readings stand beside the charts, or under them on a narrow page.
    void place_cards();
    void render();
    void render_all();
    void render_selected();
    void render_readings();
    int selected() const;
    QString part_name(services::options::stress::Part p) const;
    QString shock_text(const services::options::scenario::Shock& s) const;
    QString amount(double v) const; ///< without its sign: the words around it say which way

    QVector<services::options::stress::Case> cases_;
    QString currency_ = QStringLiteral("USD");
    QString picked_; ///< name of the scenario the user picked; empty = the worst
    bool dirty_ = true;

    QGridLayout* grid_ = nullptr;
    int columns_ = 0;
    QFrame* all_card_ = nullptr;
    QFrame* one_card_ = nullptr;
    QFrame* readings_card_ = nullptr;
    ui::PanelHeader* all_header_ = nullptr;
    ui::BarChart* all_ = nullptr;
    ui::PanelHeader* one_header_ = nullptr;
    QLabel* one_note_ = nullptr; ///< the shock of that scenario
    ui::BarChart* one_ = nullptr;
    ui::PanelHeader* readings_header_ = nullptr;
    ui::InsightList* readings_ = nullptr;
};

} // namespace fincept::screens::deriv
