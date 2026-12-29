#pragma once
// ExchangeListingBook — an exchange's own list of its shares and funds (scripts/exchange_listings.py),
// to look a symbol up in and to search.
//
// The search compares folded spellings, so accents, letter case, full-width forms and simplified or
// traditional characters do not matter: "turk hava" finds TÜRK HAVA YOLLARI, 腾讯 finds 騰訊控股.
//
// Qt Core only. A book does not change once it is read: any thread may use it. Tests:
// tst_exchange_listings.

#include "core/market/VenueRules.h"

#include <QByteArray>
#include <QDate>
#include <QDateTime>
#include <QHash>
#include <QMetaType>
#include <QString>
#include <QStringList>
#include <QVector>

#include <memory>
#include <optional>

namespace fincept::services {

/// One share or fund. What the exchange's list does not state is empty.
struct ExchangeListing {
    QString symbol;     ///< Yahoo form: "0700.HK"
    QString code;       ///< as the exchange writes it: "700"
    QString name;       ///< English; empty in Korea and for part of Shanghai
    QString name_local; ///< 騰訊控股
    QString kind;       ///< "share", "preferred", "receipt", "reit", "fund", "warrant", "other"
    QString isin;
    QString currency;
    QString sector;
    double lot = 0;                 ///< shares in a board lot; 0 = not stated
    double step = 0;                ///< smallest price difference; 0 = not stated
    std::optional<bool> stamp;      ///< trades are taxed
    std::optional<bool> short_sale; ///< may be sold short

    /// For the checks and costs of VenueRules.h.
    core::market::Listing rules() const;
};

struct ListingHit {
    /// Best first.
    enum class Match : quint8 { Code, Name, Start, WordStart, Inside };
    ExchangeListing listing;
    Match match = Match::Inside;
    bool local_name = false; ///< found by its local name

    /// The name it was found by, else the English one, else the local one.
    QString name() const;
};

class ExchangeListingBook;
using ExchangeListingBookPtr = std::shared_ptr<const ExchangeListingBook>;

class ExchangeListingBook {
  public:
    QString venue; ///< MarketSessions venue id
    QDate as_of;   ///< the day the list is for
    QDateTime fetched_at;
    QString source;
    QString source_url;
    QStringList notes;  ///< what the list leaves out, in English
    bool stale = false; ///< the source did not answer; this is its last list

    const QVector<ExchangeListing>& rows() const { return rows_; }
    /// By Yahoo symbol, any letter case; nullptr when it is not on the list.
    const ExchangeListing* find(const QString& symbol) const;

    /// The script's answer. Null when it holds no list: `error` then gets the script's own sentence.
    static ExchangeListingBookPtr read(const QByteArray& json, QString* error = nullptr);

  private:
    friend QVector<ListingHit> search_listings(const QVector<ExchangeListingBookPtr>& books, const QString& text,
                                               int limit, const QStringList& well_known);
    struct Folded {
        QString name;
        QString local;
    };
    QVector<ExchangeListing> rows_;
    QVector<Folded> folded_; ///< parallel to rows_
    QHash<QString, int> by_symbol_;
};

/// The spelling names are compared in: letters without accents, lower case, simplified characters,
/// single blanks for everything that is no letter or digit.
QString fold_listing_name(const QString& text);

/// The shares and funds `text` can mean, best first: a code, a symbol or an ISIN; the whole name; the
/// beginning of a code or a name; of a word in it; a part of it. Among equals the ones in `well_known`
/// (symbols, best known first) lead, then shares, then short names.
QVector<ListingHit> search_listings(const QVector<ExchangeListingBookPtr>& books, const QString& text, int limit,
                                    const QStringList& well_known = {});

} // namespace fincept::services

Q_DECLARE_METATYPE(fincept::services::ExchangeListingBookPtr)
