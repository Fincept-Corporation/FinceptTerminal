#pragma once
// LeaderboardCards — dense terminal-style agent board (QTableWidget rows, one
// per agent). Click a row to select (filters the panel grid); per-row action
// icons: halt/resume toggle and kill (close positions + halt).
#include <QColor>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QWidget>

#include <optional>

class QTableWidget;

namespace fincept::screens::alpha_arena {

struct AgentCardData {
    QString agent_id, name, status; // status: active|halted_user|halted_circuit
    QColor color;
    double equity = 0, pnl_pct = 0;
    std::optional<double> upnl; // nullopt = not known ("—")
    /// The competition is not running: open positions are valued at its last settled round ("≈").
    bool as_of_last_round = false;
    double max_dd_pct = 0;      // see ArenaMetrics.h for the conventions
    double sharpe = 0;          // per round
    double sharpe_error = 0;
    bool sharpe_stands_out = false; // further from zero than luck usually gets: only then coloured
    bool sharpe_valid = false;  // "—" until enough rounds exist
    int sharpe_returns = 0;     // per-round returns behind the estimate (tooltip)
    int open_positions = 0;
    qint64 tokens = 0;
    /// Coins without a current price: equity and uPnL are as of an earlier one ("≈").
    QStringList not_current;
};

class LeaderboardCards : public QWidget {
    Q_OBJECT
  public:
    explicit LeaderboardCards(QWidget* parent = nullptr);
    void set_data(QVector<AgentCardData> cards); // caller sorts by equity desc
    /// Halt / resume / kill only act on the engine's ACTIVE competition; a past
    /// one shows its board without them.
    void set_controls_enabled(bool on);
    QString selected_agent() const { return selected_; }
  signals:
    void agent_selected(QString agent_id); // empty = deselected
    void halt_requested(QString agent_id);
    void resume_requested(QString agent_id);
    void kill_requested(QString agent_id); // close positions & halt one model
  private:
    void rebuild();
    QVector<AgentCardData> cards_;
    QString selected_;
    bool controls_enabled_ = true;
    /// Columns are fitted to their content after a fill, not while it runs
    /// (no ResizeToContents header: rebuild() runs on every marks tick). Re-fit
    /// when the number of rows changes or the font changed.
    int fitted_rows_ = -1;
    bool refit_ = true;
    QTableWidget* table_ = nullptr;
};

} // namespace fincept::screens::alpha_arena
