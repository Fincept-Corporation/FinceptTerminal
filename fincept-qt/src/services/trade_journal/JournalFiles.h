#pragma once
// JournalFiles — a broker's trade history read from the rows of its file, and the journal written as
// rows for a spreadsheet.
//
// READING
//   Columns are found by their names wherever they are (Zerodha Console's tradebook, and the exports of
//   other brokers with the usual names); a column whose content does not fit its name is passed over.
//   Needed are a symbol, a size, a price (or the value), the side (or a signed size) and a date.
//   Everything that was not understood is listed with the reason: nothing is guessed in silence.
//   Contracts get the app's names ("NIFTY29DEC2625000CE") when the file tells their expiry.
//
// Pure (Qt Core); covered by tests/tst_journal_files.cpp.

#include "services/trade_journal/JournalFills.h"

#include <QPair>
#include <QString>
#include <QStringList>
#include <QVector>

namespace fincept::services::journal {

using TextRows = QVector<QVector<QString>>;

enum class DateOrder { Detect, DayFirst, MonthFirst };

struct ImportSettings {
    FillOwner owner;
    QString exchange;         ///< of rows that do not name one ("NSE")
    int utc_offset_s = 19800; ///< the clock of times on exchanges the app does not know
    DateOrder dates = DateOrder::Detect;
    bool day_first = true; ///< what 04/05/2026 means when nothing in the file decides it
    QString source;        ///< kFromFile + a number
};

struct ImportPreview {
    QString problem; ///< why nothing can be read; empty = something was
    /// What each column was taken for ("symbol", "side", …) and its name in the file.
    QVector<QPair<QString, QString>> columns;
    QVector<Fill> fills; ///< in the order of time, with keys

    struct Skipped {
        int line = 0; ///< in the file, from 1
        QString reason;
        QString text;
    };
    QVector<Skipped> skipped;
    int repeated = 0;             ///< rows that stand in the file twice
    bool day_first = true;        ///< how dates like 04/05/2026 were read
    bool dates_ambiguous = false; ///< they could be meant either way
    int without_time = 0;         ///< fills of which only the day is known
};

ImportPreview read_trade_history(const TextRows& rows, const ImportSettings& settings);

struct JournalTable {
    QStringList headers;
    QVector<QStringList> rows;
};
/// Every fill with what it cost. read_trade_history() reads it back.
JournalTable fills_table(const QVector<Fill>& fills, const QVector<FillCost>& costs);
JournalTable trades_table(const QVector<Trade>& trades);

} // namespace fincept::services::journal
