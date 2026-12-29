#pragma once
// ExchangeOptionsService — what the exchanges outside the US and India list: the option
// underlyings and the futures of a country, from the exchanges' own free data
// (scripts/derivatives/exchange_options.py). It also tells the option pages which symbols are asked
// there instead of at the US feeds; the chains themselves come from FreeOptionChainService.
//
//   * The script runs as a child process (PythonRunner); callbacks run on the GUI thread and are
//     dropped after cancel() or when `ctx` is destroyed.
//   * Underlyings: kept for a day, and saved to <cache>/derivatives/, so that a remembered symbol
//     without a market suffix ("TEO") is known again at the next start.
//   * Futures: kept for ten minutes (the exchanges publish them once a day, Moscow 15 minutes late).
// GUI thread only.

#include "services/options/ExchangeOptions.h"

#include <QHash>
#include <QObject>
#include <QPointer>

#include <functional>
#include <memory>

namespace fincept::services::options {

class ExchangeOptionsService : public QObject {
    Q_OBJECT
  public:
    using UnderlyingsPtr = std::shared_ptr<const exchange::UnderlyingList>;
    using FuturesPtr = std::shared_ptr<const exchange::FuturesList>;
    /// Never null; ok() is false with a plain sentence in `message`.
    using UnderlyingsCallback = std::function<void(const UnderlyingsPtr&)>;
    using FuturesCallback = std::function<void(const FuturesPtr&)>;

    static ExchangeOptionsService& instance();

    /// The user's own country when its exchange is asked here; empty for India, the US, the global
    /// view and countries the script does not know.
    static QString home_country();
    /// Whose exchange has the options of `symbol` (the home country for an empty one); empty = the US feeds.
    QString country_of(const QString& symbol);

    quint64 underlyings(const QString& country, QObject* ctx, UnderlyingsCallback cb);
    quint64 futures(const QString& country, bool force, QObject* ctx, FuturesCallback cb);
    void cancel(quint64 request_id);

    /// The list in memory or saved earlier, whatever its age; null when there is none.
    UnderlyingsPtr underlyings_now(const QString& country);

    /// How old the prices of a chain are: "delayed" for the US feeds, else as the script says it
    /// ("end of day of 2026-12-24").
    static QString delay_text(const market::FreeChain& chain);
    /// The script's words in the user's language: "end of day of 2026-12-24", "15 min".
    static QString delay_text(const QString& delay);
    /// What its contracts are valued at: "bid/ask mids", "settlement prices" or "last trades".
    static QString price_text(const market::FreeChain& chain);

  private:
    ExchangeOptionsService();

    /// What one run of the script gave.
    struct Answer {
        QByteArray json;
        QString failure; ///< why it did not run, else empty
    };
    struct Waiter {
        quint64 id = 0;
        QPointer<QObject> ctx;
        std::function<void(const Answer&)> done;
    };
    /// Runs `command country`, once for everybody who asks meanwhile.
    quint64 ask(const QString& command, const QString& country, QObject* ctx, std::function<void(const Answer&)> done);
    /// `done` on the next turn of the event loop, for an answer already held.
    quint64 later(QObject* ctx, std::function<void()> done);

    template <class List>
    struct Held {
        std::shared_ptr<const List> list;
        QDateTime at; ///< invalid for a saved copy
    };
    QHash<QString, QVector<Waiter>> waiting_;                    ///< by "command country"
    QHash<QString, Held<exchange::UnderlyingList>> underlyings_; ///< by country, like futures_
    QHash<QString, Held<exchange::FuturesList>> futures_;
    quint64 next_id_ = 0;
};

} // namespace fincept::services::options
