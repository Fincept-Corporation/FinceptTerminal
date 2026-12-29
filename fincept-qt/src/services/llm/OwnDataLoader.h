#pragma once
// OwnDataLoader.h — reads a portfolio or watchlist for a message to an AI model.
//
// A portfolio comes valued from PortfolioService (the figures the Portfolio tab shows), a
// watchlist from the database with its quotes from MarketDataService. What has no price in time
// goes out without one, and says so (OwnDataTable.h).
//
// GUI thread only.

#include "services/llm/OwnDataTable.h"

#include <QDateTime>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>

class QObject;

namespace fincept::ai_chat {

/// What was read. Kept as data, so that it can be laid out again for a model with less room.
struct OwnData {
    enum class Kind { Portfolio, Watchlist };

    Kind kind = Kind::Portfolio;
    QString id;
    QString name;
    QDateTime read_at;                ///< when it was valued / read, local time
    portfolio::PortfolioSummary book; ///< Portfolio
    QVector<WatchedSymbol> watchlist; ///< Watchlist, in the user's order
    QStringList not_looked_up;        ///< symbols of a very long watchlist after those
    QString error;                    ///< why nothing could be read, for the user; empty when it could

    bool ok() const { return read_at.isValid() && error.isEmpty(); }

    /// Read more than five minutes ago: prices have moved, so read it again before sending it.
    bool is_old(const QDateTime& now = QDateTime::currentDateTime()) const { return read_at.secsTo(now) > 5 * 60; }

    OwnDataTable table(qsizetype max_chars) const {
        return kind == Kind::Portfolio ? portfolio_table(book, read_at, max_chars)
                                       : watchlist_table(name, watchlist, read_at, max_chars, not_looked_up);
    }
};

using OwnDataCallback = std::function<void(const OwnData& data)>;

/// Read it and call `done` exactly once, later on the event loop and within about 20 seconds.
/// Never after `ctx` is gone. `fresh`: do not take a portfolio valued minutes ago.
void load_own_data(OwnData::Kind kind, const QString& id, const QString& name, QObject* ctx, OwnDataCallback done,
                   bool fresh = false);

} // namespace fincept::ai_chat
