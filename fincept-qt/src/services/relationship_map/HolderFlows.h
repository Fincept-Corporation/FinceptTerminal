#pragma once
// HolderFlows — who added to a position in the company and who cut it, what insiders did in the open
// market, and how much of the year's move was the market's.
//
// Pure (Qt Core only), unit-tested by tests/tst_holder_flows.cpp. Inputs are the structs of
// RelationshipMapData.h with their units: a holder's percentage and change_percent are PERCENT, the
// returns of a CorrelationSet fractions. Everything returned here is in PERCENT, shares or the
// currency named beside it.
//
// Institutions and funds are two views of the same shares (a fund's holding is also in its manager's
// report): each list is summed on its own, never together.

#include "screens/relationship_map/RelationshipMapData.h"

#include <QDate>
#include <QString>
#include <QVector>

#include <limits>

namespace fincept::relmap {

inline constexpr double kNoFlow = std::numeric_limits<double>::quiet_NaN();

// ── Holders ──────────────────────────────────────────────────────────────────

/// One holder whose position changed since its previous report.
struct HolderFlow {
    int index = 0;               ///< into the list handed in
    double moved = 0;            ///< shares bought (> 0) or sold
    double of_company = kNoFlow; ///< the same in percent of all shares; NaN when the holding's share is not known
};

struct HolderFlows {
    int holders = 0;   ///< with a position
    int unchanged = 0; ///< no change, or none reported: the source does not tell the two apart
    int buyers = 0;
    int sellers = 0;
    double bought = 0;            ///< shares
    double sold = 0;              ///< shares, positive
    double bought_of_company = 0; ///< percent of all shares, over the holders where it is known
    double sold_of_company = 0;
    double held = 0;      ///< percent of the company the list holds together
    QDate first_report{}; ///< the reports are of different days
    QDate last_report{};
    QVector<HolderFlow> rows; ///< the largest buyer first, the largest seller last
    double net() const { return bought - sold; }
    double net_of_company() const { return bought_of_company - sold_of_company; }
};
/// shares moved = shares × change / (100 + change): what the position is now minus what it was.
HolderFlows holder_flows(const QVector<InstitutionalHolder>& holders);

// ── Insiders ─────────────────────────────────────────────────────────────────

/// One insider's open-market purchases and sales added up.
struct InsiderFlow {
    QString name{};
    QString position{};
    int trades = 0;
    double shares = 0;      ///< bought minus sold
    double value = kNoFlow; ///< the same in `InsiderFlows::currency`; NaN without one
    QDate last{};
};

struct InsiderFlows {
    /// Currency of the amounts. Empty when one trade has no amount or no currency, or when there are
    /// two currencies: then only shares are added up.
    QString currency{};
    int trades = 0;   ///< purchases and sales in the open market
    int left_out = 0; ///< grants, gifts, option exercises: no decision to buy or sell at the market
    int buyers = 0;   ///< insiders who bought more than they sold
    int sellers = 0;
    double bought_shares = 0;
    double sold_shares = 0;  ///< positive
    double bought = kNoFlow; ///< in `currency`
    double sold = kNoFlow;
    QDate first{}; ///< days of the first and the last of `trades`
    QDate last{};
    QVector<InsiderFlow> rows; ///< the largest net buyer first, the largest net seller last
};
/// `since`: older trades are ignored (invalid = none are).
InsiderFlows insider_flows(const QVector<RelInsiderTrade>& trades, const QDate& since = {});

// ── The year's move ──────────────────────────────────────────────────────────

/// The company's total return of the window split into the market's part (beta × index return), what
/// its sector did beyond the market, and the rest, its own. The parts add up to the total. An
/// estimate: it takes one beta for the whole year.
struct MoveSplit {
    bool ok = false;
    int days = 0; ///< daily returns behind it
    QString index{};
    QString index_name{};
    QString sector{}; ///< empty = no sector fund, or one that moves like the index itself
    QString sector_name{};
    double total = kNoFlow; ///< percent
    double market = kNoFlow;
    double sector_part = kNoFlow; ///< NaN without a sector
    double own = kNoFlow;
    double beta = kNoFlow;
    double index_return = kNoFlow;  ///< percent
    double sector_return = kNoFlow; ///< percent
    // How much of the day-to-day movement (variance) each explains, percent of all of it.
    double market_explains = kNoFlow;
    double sector_explains = kNoFlow; ///< on top of the market
    double own_explains = kNoFlow;
};
/// Daily returns of the company a split needs: a shorter history covers another time than the index.
inline constexpr int kMinMoveDays = 200;
MoveSplit move_split(const CorrelationSet& set, int min_days = kMinMoveDays);

} // namespace fincept::relmap
