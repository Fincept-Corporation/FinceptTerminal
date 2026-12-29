#pragma once
// ExchangeListings — the lists of shares and funds of the exchanges in the user's country, kept on this
// computer: names in the local script, codes and each share's own board lot, without asking anybody.
//
// Producer of `market:listings:<VENUE>` (payload ExchangeListingBookPtr; ids of MarketSessions). It
// follows the lists of the user's country itself: each is fetched once a day by
// scripts/exchange_listings.py, and the last one is read from the disk at the start. Nothing is loaded
// for the US and India, whose shares the terminal knows from elsewhere. An exchange that lets no program
// have its list ("not_available") simply has none here: everything below then finds nothing.
//
// find(), rules_for() and search() may be called from any thread and never wait for a source; the rest
// belongs to the GUI thread.

#include "datahub/Producer.h"
#include "services/markets/ExchangeListingBook.h"

#include <QHash>
#include <QMutex>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include <optional>

namespace fincept::services {

class ExchangeListings : public QObject, public fincept::datahub::Producer {
    Q_OBJECT
  public:
    static ExchangeListings& instance();

    /// Register the producer, load the lists of the user's country and follow a change of it. Idempotent.
    void ensure_registered_with_hub();

    /// By Yahoo symbol ("0700.HK"); nothing while the list is not here, or for a symbol of another country.
    std::optional<ExchangeListing> find(const QString& symbol) const;
    /// What VenueRules.h needs to know of `symbol` (or a bare code with its exchange): its own lot, price
    /// step, kind and tax where the list states them, else just the symbol.
    core::market::Listing rules_for(const QString& symbol, const QString& exchange = {}) const;
    /// search_listings() in the lists of the user's country.
    QVector<ListingHit> search(const QString& text, int limit) const;

    QStringList topic_patterns() const override;
    void refresh(const QStringList& topics) override;
    int max_requests_per_sec() const override { return 1; }

  private:
    ExchangeListings() = default;
    Q_DISABLE_COPY(ExchangeListings)

    void follow_home_venues();
    void read_saved(const QString& venue);
    void fetch(const QString& venue);
    void keep(const ExchangeListingBookPtr& book);

    bool registered_ = false;
    QStringList home_venues_;
    QSet<QString> read_; ///< venues whose saved list was looked for
    QSet<QString> busy_; ///< venues with an answer under way

    mutable QMutex mutex_;                         ///< guards the two below
    QHash<QString, ExchangeListingBookPtr> books_; ///< by venue, of the user's country only
    QStringList well_known_;                       ///< its large caps, best known first
};

} // namespace fincept::services
