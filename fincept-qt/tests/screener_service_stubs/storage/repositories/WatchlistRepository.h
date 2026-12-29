#pragma once
// TEST STUB for tst_screener_service: there are no watchlists.

#include "core/result/Result.h"

#include <QString>
#include <QVector>

namespace fincept {

struct Watchlist {
    QString id;
    QString name;
};

struct WatchlistStock {
    QString symbol;
};

class WatchlistRepository {
  public:
    static WatchlistRepository& instance() {
        static WatchlistRepository r;
        return r;
    }
    Result<QVector<Watchlist>> list_all() { return Result<QVector<Watchlist>>::ok({}); }
    Result<Watchlist> create(const QString&) { return Result<Watchlist>::err("not in this test"); }
    Result<Watchlist> get(const QString&) { return Result<Watchlist>::err("not in this test"); }
    Result<QVector<WatchlistStock>> get_stocks(const QString&) { return Result<QVector<WatchlistStock>>::ok({}); }
    Result<void> add_stock(const QString&, const QString&, const QString&) {
        return Result<void>::err("not in this test");
    }
};

} // namespace fincept
