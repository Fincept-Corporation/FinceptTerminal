#pragma once
// AkSnapshot — an AkShare result read as a snapshot: many names, each with its move of the day and,
// where the table has them, its size, the money that came in or left, its volume against the usual,
// its place in the day's range and (for a sector) how many of its members rise. Summed up into what
// such a table is opened for: how broad the move is, who leads, where the money goes.
//
// Pure (Qt Core only), unit-tested by tests/tst_ak_snapshot.cpp. Moves and shares are PERCENT. Sizes
// and flows keep the source's unit, which its header does not always name (CNY here, 100 million CNY
// there): they are only compared with each other, within one table.

#include <QJsonArray>
#include <QJsonValue>
#include <QString>
#include <QStringList>
#include <QVector>

#include <limits>

namespace fincept::services::akshare {

inline constexpr double kNoFigure = std::numeric_limits<double>::quiet_NaN();

/// Which column is what; -1 = the table has none.
struct SnapshotColumns {
    int name = -1;
    int code = -1;
    /// The move the table is about: of the day, or of the period a ranking was asked for. Never one of
    /// several periods ("60日涨跌幅") nor that of a sector's best share.
    int change = -1;
    int market_value = -1;
    int money_traded = -1;
    int flow = -1;         ///< net money in (+) or out (-)
    int volume_ratio = -1; ///< volume against its usual at this time of the day, 1 = usual
    int rising = -1;       ///< members of a sector that rise / fall
    int falling = -1;
    int last = -1;
    int high = -1;
    int low = -1;
};
SnapshotColumns snapshot_columns(const QStringList& headers);

/// The number in a cell: a JSON number, or a text such as "1,234.5", "-0.52%", "12.3亿". NaN for
/// anything else ("-", "", null).
double snapshot_number(const QJsonValue& cell);

/// False for tables whose rows overlap: indices share their members and a share belongs to several
/// concepts, so a sum of their sizes counts the same shares many times.
bool snapshot_sizes_add_up(const QString& endpoint);

struct SnapshotRow {
    int source = -1; ///< row of the table
    QString name{};
    QString code{};
    double change = kNoFigure;
    double size = kNoFigure;
    double flow = kNoFigure;
    double volume_ratio = kNoFigure;
    double breadth = kNoFigure;   ///< share of its members that rise
    double day_place = kNoFigure; ///< 0 = at the low of the day, 100 = at the high
};

struct Snapshot {
    enum class Size { None, MarketValue, MoneyTraded };

    /// False: the table is no list of moves (no such column, fewer than 8 names, or one name again
    /// and again: a history).
    bool usable = false;
    Size size = Size::None;
    int with_flow = 0;
    int with_volume_ratio = 0;
    int with_breadth = 0;
    int with_day_place = 0;

    QVector<SnapshotRow> rows{}; ///< the names with a move, in the table's order
    int without_move = 0;        ///< suspended, not traded yet
    int up = 0;
    int down = 0;
    int flat = 0;
    int far_up = 0; ///< up 9.9 % or more
    int far_down = 0;
    double median = kNoFigure;
    double q1 = kNoFigure;
    double q3 = kNoFigure;
    double weighted = kNoFigure; ///< mean move weighted by market value
    double top_ten = kNoFigure;  ///< share of the ten largest in the size of all
    int money_in = 0;            ///< names with more money in than out
    int money_out = 0;
    int near_high = 0; ///< in the upper fifth of the day's range
    int near_low = 0;

    double share_up() const { return rows.isEmpty() ? kNoFigure : 100.0 * up / double(rows.size()); }
    double share_down() const { return rows.isEmpty() ? kNoFigure : 100.0 * down / double(rows.size()); }
};
/// `additive`: see snapshot_sizes_add_up(); false leaves the size out.
Snapshot read_snapshot(const QJsonArray& rows, const QStringList& columns, bool additive = true);

/// A fact about the snapshot, ready to be put into words; `weight` orders them, highest first.
struct SnapshotFact {
    enum class Kind {
        BroadRise, ///< a = share up, b = median, n of m up
        BroadFall, ///< a = share down, b = median, n of m down
        NoSide,    ///< a = share up, b = median
        LargeLead, ///< a = weighted by market value, b = median: the large names do better
        LargeLag,
        FarMoves,     ///< n up 9.9 % or more, m down as much
        MoneyIn,      ///< n of m with more money in than out, names = the largest inflows
        RiseSold,     ///< n rise while money leaves, names = where most of it leaves
        FallBought,   ///< n fall while money comes in, names = where most of it comes in
        Busy,         ///< n at three times their usual volume or more, m of them rising, names
        StrongFinish, ///< a = share in the upper fifth of the day's range, b = in the lower fifth
        WeakFinish,   ///< the same
        Concentrated, ///< a = share of the ten largest
    };
    Kind kind = Kind::NoSide;
    double weight = 0;
    double a = kNoFigure;
    double b = kNoFigure;
    int n = 0;
    int m = 0;
    QStringList names{};
};
QVector<SnapshotFact> snapshot_facts(const Snapshot& s);

} // namespace fincept::services::akshare
