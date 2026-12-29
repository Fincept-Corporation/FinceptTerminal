#pragma once
// JournalTypes — the trade journal's plain data: fills, what they cost, the trades made of them and
// the user's notes. Qt Core only.

#include "trading/TradingTypes.h"
#include "trading/charges/TradeCharges.h"

#include <QCoreApplication>
#include <QDate>
#include <QDateTime>
#include <QString>
#include <QStringList>
#include <QTimeZone>
#include <QVector>

#include <cmath>
#include <limits>
#include <optional>

namespace fincept::services::journal {

inline constexpr double kNoValue = std::numeric_limits<double>::quiet_NaN();

/// tr() for the journal's texts outside of widgets.
struct JournalText {
    Q_DECLARE_TR_FUNCTIONS(TradeJournal)
};

/// One execution.
struct Fill {
    qint64 id = 0; ///< its row in the journal; 0 = not kept there (the paper engine's)
    QString key;   ///< the fill within its account (JournalKeys.h)
    QString account_id;
    QString account_name; ///< as the account was called when it was recorded
    QString broker_id;
    bool paper = false;
    QString fill_id; ///< the exchange's or the broker's number; may be empty
    QString order_id;
    QString symbol;
    QString exchange;
    QString product; ///< MIS, CNC, NRML, MTF, CO or BO; empty when not known (an imported file)
    bool buy = true;
    double quantity = 0;
    double price = 0;
    /// What one point of price is worth for one unit of quantity, in `currency`; 0 = not known
    /// (trading::charges::point_value()).
    double multiplier = 1;
    std::optional<double> charges; ///< as reported, in `currency`
    QString currency;              ///< of the result, major unit ("GBP" for a share quoted in pence)
    qint64 time_ms = 0;
    bool time_known = true; ///< false: only the day is
    int utc_offset_s = 0;   ///< of the exchange's clock at that time
    QString source;         ///< kFromBroker, kFromPaper, kByHand, kAtExpiry or kFromFile + a number
};

inline const QString kFromBroker = QStringLiteral("broker");
inline const QString kFromPaper = QStringLiteral("paper"); ///< the terminal's own paper trading
inline const QString kByHand = QStringLiteral("manual");
inline const QString kAtExpiry = QStringLiteral("expiry"); ///< a contract settled on its last day
inline const QString kFromFile = QStringLiteral("import:");

/// The calendar date of `time_ms` on a clock `utc_offset_s` ahead of UTC.
inline QDate journal_day(qint64 time_ms, int utc_offset_s) {
    return QDateTime::fromMSecsSinceEpoch(time_ms, QTimeZone::fromSecondsAheadOfUtc(utc_offset_s)).date();
}
inline QTime journal_clock(qint64 time_ms, int utc_offset_s) {
    return QDateTime::fromMSecsSinceEpoch(time_ms, QTimeZone::fromSecondsAheadOfUtc(utc_offset_s)).time();
}
inline QDate day_of(const Fill& fill) {
    return journal_day(fill.time_ms, fill.utc_offset_s);
}

/// What a fill cost.
struct FillCost {
    enum class Kind {
        Reported,  ///< the broker said so
        Estimated, ///< from the rates of its day and the brokerage plan
        Unknown,   ///< neither; `total` is 0
    };
    Kind kind = Kind::Unknown;
    double total = 0;
    trading::charges::Charges items; ///< of an estimate
};

/// The part of a fill that belongs to a trade.
struct Leg {
    int fill = -1; ///< index in the fills the trades were made of
    double quantity = 0;
    bool entry = true;
};

enum class TradeState {
    Open,
    Closed,
    /// Shares were sold that the journal never saw bought: the result cannot be known.
    EntryMissing,
};

/// The user's words about a trade, and his plan for it.
struct Note {
    QString setup;
    QStringList tags;
    std::optional<double> stop; ///< planned
    std::optional<double> target;
    int rating = 0; ///< 1..5, 0 = none
    QString text;

    bool is_empty() const {
        return setup.isEmpty() && tags.isEmpty() && !stop && !target && rating == 0 && text.trimmed().isEmpty();
    }
    bool operator==(const Note& other) const = default;
};

/// From flat to flat in one instrument, account and product.
struct Trade {
    QString key; ///< of the fill that opened it: its note is kept under this
    QString account_id;
    QString account_name;
    QString broker_id;
    bool paper = false;
    QString symbol;
    QString exchange;
    std::optional<trading::ProductType> product; ///< only where the broker keeps positions apart by it
    QString currency;
    double multiplier = 1; ///< 0 = not known, and with it neither are the results
    TradeState state = TradeState::Open;
    bool is_long = true;
    QVector<Leg> legs; ///< in the order of time

    double entry_quantity = 0;
    double exit_quantity = 0;
    double max_quantity = 0; ///< the largest size held
    double open_quantity = 0;
    double avg_entry = kNoValue;
    double avg_exit = kNoValue;
    qint64 opened_ms = 0;
    qint64 closed_ms = 0; ///< the last exit so far; 0 = none yet
    int utc_offset_s = 0;
    bool times_known = true;
    QDate expiry; ///< of a contract whose name says it

    /// What has been closed so far (all of it, for a closed trade), with its share of the entry's
    /// costs. kNoValue where it cannot be known.
    double gross = kNoValue;
    double charges = 0;
    double net = kNoValue;
    bool charges_estimated = false;
    bool charges_missing = false;           ///< some fill's costs are not known and count as 0
    trading::charges::Charges charge_items; ///< of the estimated part
    /// How much better or worse than the market at the moment its orders were sent; a cost is negative.
    /// Over `slippage_fills` of its executions (JournalExecution.h); kNoValue when that is none.
    double slippage = kNoValue;
    int slippage_fills = 0;

    Note note;
    QString note_key;                 ///< where `note` was found, if not under `key` (attach_notes())
    std::optional<double> r_multiple; ///< net result in units of the money the planned stop put at risk

    bool has_result() const { return state == TradeState::Closed && std::isfinite(net); }
    QDate open_day() const { return journal_day(opened_ms, utc_offset_s); }
    QDate close_day() const { return closed_ms > 0 ? journal_day(closed_ms, utc_offset_s) : QDate(); }
};

} // namespace fincept::services::journal
