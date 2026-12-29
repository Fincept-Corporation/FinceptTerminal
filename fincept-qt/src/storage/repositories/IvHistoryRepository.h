#pragma once
// IvHistoryRepository — option figures by trading day (migration v073).
//
//   iv_history_expiry   ATM IV per underlying and expiry. Written by OptionChainService whenever a
//                       chain has one (the last value of the trading day stays) and by
//                       OptionHistory. Read by FnoHeaderBar's IV percentile, which compares
//                       expiries with a similar time left (services/options/IvPercentile.h).
//   option_daily        volatility, volume and open interest per underlying, all expiries
//                       together. Written and read by services/options/OptionHistory.

#include "storage/repositories/BaseRepository.h"

#include <QString>
#include <QStringList>

#include <limits>

namespace fincept {

struct IvHistoryRow {
    QString underlying;
    QString expiry_iso; ///< yyyy-MM-dd
    QString date_iso;   ///< the trading day, yyyy-MM-dd
    double days_left = 0;
    double atm_iv = 0; ///< decimal
};

/// The options of one underlying on one trading day; NaN = not known.
struct OptionDay {
    static constexpr double kUnknown = std::numeric_limits<double>::quiet_NaN();

    QString exchange; ///< "NSE", "BSE", "US"
    QString underlying;
    QString date_iso;
    double spot = kUnknown;
    double call_volume = kUnknown; ///< volume and open interest in shares
    double put_volume = kUnknown;
    double call_oi = kUnknown;
    double put_oi = kUnknown;
    double iv = kUnknown; ///< decimal
    double hv = kUnknown;
};

class IvHistoryRepository : public BaseRepository<IvHistoryRow> {
  public:
    static IvHistoryRepository& instance();

    /// Last write wins per (underlying, expiry, date).
    Result<void> upsert(const IvHistoryRow& row);

    /// Every expiry's rows of `underlying` from `since_iso` (inclusive) on, by date.
    Result<QVector<IvHistoryRow>> get_window(const QString& underlying, const QString& since_iso);

    /// In one transaction. A figure that is not known leaves a stored one alone.
    Result<void> save_days(const QVector<OptionDay>& days, const QVector<IvHistoryRow>& by_expiry = {});

    /// The days of `underlying` from `since_iso` (inclusive) on, by date.
    Result<QVector<OptionDay>> get_days(const QString& exchange, const QString& underlying, const QString& since_iso);

    /// The days from `since_iso` on for which anything of `exchange` is stored.
    Result<QStringList> stored_days(const QString& exchange, const QString& since_iso);

  private:
    IvHistoryRepository() = default;
    static IvHistoryRow map_row(QSqlQuery& q);
};

} // namespace fincept
