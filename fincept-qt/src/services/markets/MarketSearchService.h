#pragma once

#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QString>

namespace fincept::services {

/// Symbol/asset search proxy for screen-side search-as-you-type UIs.
///
/// Wraps the `/market/search` REST endpoint so screens never call `HttpClient`
/// directly. Callers pass a `request_id` (typically the current query string)
/// so they can ignore stale responses without subclassing the service.
///
/// Shares and funds of the user's own country come first, from its exchanges' lists
/// (ExchangeListings): at once and without a connection. For users in mainland China and
/// Hong Kong the source of the Chinese prices is asked next to the endpoint: it knows
/// Chinese names, and answers where the endpoint cannot be reached.
///
/// The service is intentionally thin — it is the seam, not the cache. Hot
/// search-as-you-type widgets should debounce client-side before calling.
class MarketSearchService : public QObject {
    Q_OBJECT

  public:
    struct Item {
        QString symbol;
        QString name;
        QString exchange; ///< Optional — empty when not provided by the source.
        QString type;     ///< Optional — e.g. "stock", "etf", "index". Empty when not provided.
        QString country;  ///< Optional — ISO/short country code. Empty when not provided.
        /// Yahoo Finance form of the listing (RELIANCE.NS, 0700.HK, BRK-B) — what a yfinance quote
        /// needs; `symbol` is the bare listing code. Taken from the backend's `yf_symbol`, else
        /// derived from `exchange`/`country`. Never empty: listings on an exchange the terminal has
        /// no prices for are left out.
        QString yf_symbol;
    };

    static MarketSearchService& instance();

    /// Fire a search. `type` is optional (e.g. "stock"); pass empty to omit.
    /// `request_id` is echoed back in `results_ready` so the caller can
    /// discard out-of-order responses. Limit is clamped to [1, 50] (the API's maximum).
    void search(const QString& query, const QString& type, int limit, const QString& request_id);

  signals:
    /// Outside the US and India up to three times for one request, as the sources answer. Each list
    /// replaces the one before; an empty one is the last. search_failed() only when nothing was found.
    void results_ready(const QString& request_id, const QString& query, const QList<Item>& items);
    void search_failed(const QString& request_id, const QString& query, const QString& reason);

  private:
    MarketSearchService();
    Q_DISABLE_COPY(MarketSearchService)
};

} // namespace fincept::services

Q_DECLARE_METATYPE(fincept::services::MarketSearchService::Item)
