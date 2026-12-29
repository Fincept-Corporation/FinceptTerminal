#pragma once
// Stand-in: the paper books a test puts in.
#include "trading/TradingTypes.h"

#include <QHash>
#include <QVector>

namespace fincept::trading {

struct PaperBooks {
    QVector<PtPortfolio> portfolios;
    QHash<QString, QVector<PtTrade>> trades;
    QHash<QString, QVector<PtOrder>> orders;
};
inline PaperBooks& paper_books() {
    static PaperBooks books;
    return books;
}
inline QVector<PtPortfolio> pt_list_portfolios(const QString& = {}) {
    return paper_books().portfolios;
}
inline QVector<PtTrade> pt_get_trades(const QString& id, int64_t = 100) {
    return paper_books().trades.value(id);
}
inline QVector<PtOrder> pt_get_orders(const QString& id, const QString& = {}) {
    return paper_books().orders.value(id);
}

} // namespace fincept::trading
