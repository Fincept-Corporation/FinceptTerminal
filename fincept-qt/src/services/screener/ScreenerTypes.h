// src/services/screener/ScreenerTypes.h
//
// What a screen asks for and what comes back: plain values, without the service that runs it
// (ScreenerService.h includes this).
#pragma once

#include <QDateTime>
#include <QHash>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <limits>

namespace fincept::services {

/// What to run: one of Yahoo's predefined screens, or a custom criteria document (the `custom`
/// JSON accepted by scripts/screener_data.py: region / exchange / sector / industry / peer_group /
/// filters[{field, op, value}]).
struct ScreenerQuery {
    QString predefined_id; ///< non-empty → predefined screen; criteria/sort are then ignored
    QJsonObject criteria;  ///< custom screen definition
    QString sort_field;    ///< custom only; empty = script default (market cap)
    bool sort_asc = false; ///< custom only
    int count = 100;       ///< rows per page, 1..250 (Yahoo's cap)
    int offset = 0;        ///< first row (paging)

    bool is_predefined() const { return !predefined_id.isEmpty(); }
    /// Canonical identity: identical queries share a cache entry and an in-flight run.
    QString cache_key() const;
    /// Persistable form (saved screens, screen state). Paging offset is not persisted.
    QJsonObject to_json() const;
    static ScreenerQuery from_json(const QJsonObject& o);
};

/// A column beyond the always-shown base set (criteria fields, sort field, "@ screen" snapshots).
struct ScreenerColumn {
    QString id;    ///< key into ScreenerRow::fields
    QString field; ///< catalogue field id the value belongs to
    QString label;
    /// pct | ratio | price | mcap | money | per_share | listing_per_share | shares | days | years | score;
    /// whose currency the amounts are in: ScreenerMoney.h
    QString unit;
    QString description;
};

struct ScreenerRow {
    static constexpr double kMissing = std::numeric_limits<double>::quiet_NaN();

    QString symbol;
    QString name;
    QString exchange;            ///< Yahoo exchange code, e.g. NMS
    QString exchange_name;       ///< e.g. NasdaqGS
    QString currency;            ///< quote currency; may be a minor unit (GBp, ZAc, ILA, KWF)
    QString market_cap_currency; ///< major unit the market cap is expressed in (GBP for GBp)
    QString financial_currency;  ///< reporting currency of fundamentals
    QString sector;
    QString industry;
    double price = kMissing;
    double change = kMissing;
    double change_pct = kMissing; ///< percent points
    double volume = kMissing;
    double avg_volume_3m = kMissing;
    double market_cap = kMissing;
    double pe = kMissing;
    double forward_pe = kMissing;
    double beta = kMissing;
    qint64 market_time = 0;        ///< quote time, epoch seconds (0 = unknown)
    QHash<QString, double> fields; ///< ScreenerColumn::id → value (NaN = missing)
};

struct ScreenerResult {
    QString key; ///< ScreenerQuery::cache_key() of the query that produced it
    ScreenerQuery query;
    QString title;
    QString description;
    QString criteria_text; ///< human-readable criteria as Yahoo evaluated them
    QString criteria_note; ///< snapshot-vs-live caveat from the script
    QString source;
    int total = 0; ///< matches in Yahoo's universe (not just this page)
    int offset = 0;
    QString sort_field; ///< server-side sort (catalogue id when known)
    bool sort_asc = false;
    QVector<ScreenerColumn> columns;
    QVector<ScreenerRow> rows;
    qint64 as_of = 0;       ///< latest quote time across rows, epoch seconds (0 = unknown)
    int max_delay_min = -1; ///< worst exchange data delay in minutes (-1 = unknown)
    bool complete = true;   ///< `total` counts every match: no cap of the technical filters was hit
    bool stale = false;     ///< an earlier answer: the source did not answer now
    QDateTime fetched_at;   ///< when the source was asked for it (UTC); the script keeps answers for minutes
    QDateTime received_at;  ///< when it reached this program (UTC)
    bool kept = false;      ///< answered from an earlier run instead of the source
    QStringList warnings;
};

struct SavedScreen {
    QString name;
    ScreenerQuery query;
    QString saved_at; ///< ISO-8601 UTC
};

} // namespace fincept::services
