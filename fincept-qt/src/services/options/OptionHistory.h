#pragma once
// OptionHistory — a year of option volatility, volume and open interest per underlying, one row per trading day
// (table option_daily), and where it is loaded from. All sources are public and need no key:
//
//   NSE, BSE   the exchange's own archive of closing prices: one file per day for all underlyings. A year of NSE is
//              some 350 MB, so it is loaded only when the user asks for it; afterwards the days since the last visit
//              follow by themselves.
//   US         the dataset "post-no-preference/options" on DoltHub: implied and realised volatility of stocks and
//              ETFs, one request per symbol.
//
// The volatility of an Indian underlying is that of an at-the-money option with 30 days left, worked out from the
// closing prices the way it is for a chain on screen (OptionDays.h).
//
// GUI thread only; files are read and rows written on a worker.

#include "services/options/OptionDays.h"

#include <QDate>
#include <QHash>
#include <QObject>
#include <QSet>
#include <QString>
#include <QVector>

#include <atomic>
#include <memory>

namespace fincept::services::options {

class OptionHistory : public QObject {
    Q_OBJECT
  public:
    static OptionHistory& instance();

    /// The stored days of the past year, by date, realised volatility filled in where prices allow it.
    /// `exchange`: "NSE", "BSE" or "US".
    QVector<OptionDay> year_of(const QString& exchange, const QString& underlying) const;

    /// Loads the year of a US stock or ETF unless it is there; asked for once a day, or `again`. The dataset takes up
    /// to a minute.
    void load_us(const QString& symbol, bool again = false);
    bool loading_us(const QString& symbol) const { return asked_.contains(symbol); }

    /// Loads the closing prices of the last `months` months, those of missing days only, newest first.
    void load_sessions(const QString& exchange, int months);
    /// The same for the days since the last one stored; nothing when none is.
    void keep_current(const QString& exchange);
    void stop();

    /// What load_sessions() has done so far; total 0 = it is not running.
    struct Progress {
        QString exchange;
        int done = 0;
        int total = 0;
    };
    const Progress& progress() const { return progress_; }

    /// Of the last `months` months: trading days that are not stored, and what loading them takes.
    struct Missing {
        int days = 0;
        double megabytes = 0;
    };
    Missing missing(const QString& exchange, int months) const;

    /// Why the last load of this US symbol, or of this exchange, ended early; empty when it did not.
    QString problem(const QString& what) const { return problems_.value(what); }

  signals:
    /// Days were stored: of one underlying, or of all of an exchange (`underlying` empty). Also after a failed load.
    void changed(const QString& exchange, const QString& underlying);
    void progress_changed();

  private:
    OptionHistory() = default;

    void load_days(const QString& exchange, const QVector<QDate>& days);
    void next_batch();
    void finish(const QString& problem);

    QSet<QString> asked_; ///< US symbols on their way
    QHash<QString, QString> problems_;
    QHash<QString, QDate> tried_; ///< US symbol, or exchange -> the day it was last asked for without the user

    Progress progress_;
    QVector<QDate> queue_;
    std::shared_ptr<std::atomic<bool>> cancel_;
};

} // namespace fincept::services::options
