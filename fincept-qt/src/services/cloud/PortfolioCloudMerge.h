// src/services/cloud/PortfolioCloudMerge.h
//
// The ledger of one portfolio on this device against its copy in the cloud: which rows go where.
// Pure logic (Qt Core only, no database, no network, no clock), tested by tests/tst_portfolio_cloud.cpp.
//
// Rules
//   * A row is known by its client id: the id it has on the device that entered it. The cloud's own
//     id is only an address, and another one after every edit: the new version is sent first and the
//     old one deleted then, so that a row is never missing there because an edit was cut short.
//     Of several versions the one with the highest revision counts, on every device.
//   * Rows are never matched by their figures: two equal purchases are two purchases.
//   * Each side is compared with itself at the last sync (CloudLink), never with the other one: a
//     server that rounds a number has not changed the row.
//   * Changed on one side: that version counts. Changed on both: this device's, and a row that was
//     changed outlives its deletion on the other side.
//   * The cloud deletes nothing here by not mentioning it once. A row must be missing from a
//     complete answer that has other rows, twice, kCloudMissingSecs apart, and be unchanged here.
//   * A daily value counts only for the ledger it was computed from (cloud_ledger_prints()).
#pragma once

#include "screens/portfolio/PortfolioTypes.h"
#include "services/portfolio/PortfolioHistory.h"
#include "services/portfolio/PortfolioLots.h"

#include <QCryptographicHash>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <utility>

namespace fincept::services::cloud {

/// An answer can lag behind what was just sent (a replica, a cache), or miss rows during a fault.
constexpr qint64 kCloudMissingSecs = qint64{10} * 60;

/// Instead of a fingerprint: the server's answer to the request showed the row as it was sent.
inline QString cloud_echoed() {
    return QStringLiteral("*");
}

/// Ties a row (or a portfolio) here to its copy in the cloud. `here` and `cloud` are fingerprints
/// of the two versions when both sides last agreed.
struct CloudLink {
    QString cloud_id;
    QString here;
    QString cloud;            ///< empty or cloud_echoed(): sent from here, not read back yet
    qint64 missing_since = 0; ///< epoch seconds of the first answer without it; 0: it was in the last one
    QString client;           ///< its client id
    bool read_back() const { return !cloud.isEmpty() && cloud != cloud_echoed(); }
};

inline QString cloud_link_text(const CloudLink& l) {
    return QStringLiteral("%1:%2:%3:").arg(l.here, l.cloud).arg(l.missing_since) + l.client;
}
inline CloudLink cloud_link_from(const QString& cloud_id, const QString& text) {
    const QLatin1Char colon(':');
    return CloudLink{cloud_id, text.section(colon, 0, 0), text.section(colon, 1, 1),
                     text.section(colon, 2, 2).toLongLong(), text.section(colon, 3)};
}
/// The client id of the row `id`: its own, unless it came from another device.
inline QString cloud_client_of(const QHash<QString, CloudLink>& links, const QString& id) {
    const QString client = links.value(id).client;
    return client.isEmpty() ? id : client;
}

inline QString cloud_print(const QByteArray& content) {
    return QString::fromLatin1(QCryptographicHash::hash(content, QCryptographicHash::Sha1).toHex().left(16));
}
/// Fingerprint of what the cloud returned under `keys`.
inline QString cloud_json_print(const QJsonObject& o, const QStringList& keys) {
    QJsonObject kept;
    for (const auto& k : keys)
        if (o.contains(k))
            kept.insert(k, o.value(k));
    return cloud_print(QJsonDocument(kept).toJson(QJsonDocument::Compact));
}

/// A JSON number, or one written as text (decimals often are); NaN for anything else.
inline double cloud_number(const QJsonValue& v) {
    if (v.isDouble())
        return v.toDouble();
    bool ok = false;
    const double d = v.toString().toDouble(&ok);
    return ok ? d : std::numeric_limits<double>::quiet_NaN();
}

/// Equal up to what a server's decimal columns lose.
inline bool cloud_same_number(double a, double b) {
    return std::abs(a - b) <= 1e-6 * std::max(std::abs(a), std::abs(b));
}

// ── The portfolio's own fields ───────────────────────────────────────────────

inline QStringList cloud_field_keys() {
    return {QStringLiteral("name"), QStringLiteral("owner"), QStringLiteral("currency"), QStringLiteral("description")};
}
/// The link to a broker account belongs to the device and is never sent.
inline QJsonObject cloud_fields_body(const portfolio::Portfolio& p) {
    return {{"name", p.name}, {"owner", p.owner}, {"currency", p.currency}, {"description", p.description}};
}
inline QString fields_print(const portfolio::Portfolio& p) {
    return cloud_json_print(cloud_fields_body(p), cloud_field_keys());
}

// ── Ledger rows ──────────────────────────────────────────────────────────────

inline QStringList cloud_row_keys() {
    return {QStringLiteral("symbol"),
            QStringLiteral("transaction_type"),
            QStringLiteral("quantity"),
            QStringLiteral("price"),
            QStringLiteral("transaction_date"),
            QStringLiteral("notes"),
            QStringLiteral("fees"),
            QStringLiteral("taxes"),
            QStringLiteral("currency"),
            QStringLiteral("fx_rate"),
            QStringLiteral("lot_id")};
}
/// `client`: the row's client id; `lot`: that of the purchase it sells. `in_kind`: it stands for a
/// position taken over (HistoryState::in_kind). `entered_at` orders the rows of one day.
inline QJsonObject cloud_row_body(const portfolio::Transaction& t, const QString& client, const QString& lot,
                                  bool in_kind = false, qint64 revision = 0) {
    return {{"client_id", client},
            {"revision", revision},
            {"in_kind", in_kind},
            {"symbol", t.symbol},
            {"transaction_type", t.transaction_type},
            {"quantity", t.quantity},
            {"price", t.price},
            {"transaction_date", t.transaction_date},
            {"notes", t.notes},
            {"fees", t.fees},
            {"taxes", t.taxes},
            {"currency", t.currency},
            {"fx_rate", t.fx_rate},
            {"lot_id", lot},
            {"entered_at", t.created_at}};
}
inline QString row_print(const portfolio::Transaction& t) {
    return cloud_json_print(cloud_row_body(t, t.id, t.lot_id), cloud_row_keys());
}

/// An entry time as the repository writes it (UTC, with a fraction that numbers the rows of one
/// second), also when the server has made it ISO 8601. Empty: none.
inline QString cloud_entry_time(const QString& text) {
    static const QRegularExpression kStamp(
        QStringLiteral("^(\\d{4}-\\d{2}-\\d{2})[ T](\\d{2}:\\d{2}:\\d{2}(?:\\.\\d+)?)(?:Z|\\+00:00)?$"));
    const auto m = kStamp.match(text.trimmed());
    return m.hasMatch() ? m.captured(1) + QLatin1Char(' ') + m.captured(2) : QString();
}

/// A ledger row as the cloud returned it.
struct CloudRow {
    QString id;          ///< the cloud's
    QString client_id;   ///< a row another client sent without one is known by the first id it had
    qint64 revision = 0; ///< grows with every edit; 0: another client's
    bool in_kind = false;
    QString print;
    portfolio::Transaction row; ///< without id and portfolio; `lot_id` is a client id
    QStringList others;         ///< ids of other versions, see cloud_rows_once()
};

/// nullopt: this is no ledger row, a field is missing or makes no sense.
inline std::optional<CloudRow> cloud_row_from(const QJsonObject& o) {
    CloudRow c;
    c.id = o.value(QLatin1String("id")).toString();
    c.client_id = o.value(QLatin1String("client_id")).toString();
    if (c.client_id.isEmpty())
        c.client_id = c.id;
    if (const double revision = cloud_number(o.value(QLatin1String("revision"))); revision > 0 && revision < 1e15)
        c.revision = static_cast<qint64>(revision);
    c.in_kind = o.value(QLatin1String("in_kind")).toBool();
    c.print = cloud_json_print(o, cloud_row_keys());
    portfolio::Transaction& t = c.row;
    t.symbol = o.value(QLatin1String("symbol")).toString().trimmed().toUpper();
    t.transaction_type = o.value(QLatin1String("transaction_type")).toString().trimmed().toUpper();
    t.quantity = cloud_number(o.value(QLatin1String("quantity")));
    t.price = cloud_number(o.value(QLatin1String("price")));
    t.total_value = t.quantity * t.price;
    t.transaction_date = o.value(QLatin1String("transaction_date")).toString().left(10);
    t.notes = o.value(QLatin1String("notes")).toString();
    t.currency = o.value(QLatin1String("currency")).toString().trimmed();
    t.lot_id = o.value(QLatin1String("lot_id")).toString();
    // Servers leave out a zero: only something unreadable is an error.
    auto cost = [&o](const char* key) {
        const QJsonValue v = o.value(QLatin1String(key));
        return v.isUndefined() || v.isNull() ? 0.0 : cloud_number(v);
    };
    t.fees = cost("fees");
    t.taxes = cost("taxes");
    t.fx_rate = cost("fx_rate");
    t.created_at = cloud_entry_time(o.value(QLatin1String("entered_at")).toString());

    auto usable = [](double v) { return std::isfinite(v) && v >= 0; };
    if (c.id.isEmpty() || !portfolio::txn::is_valid_type(t.transaction_type) || !usable(t.quantity) ||
        !usable(t.price) || !usable(t.fees) || !usable(t.taxes) || !usable(t.fx_rate) ||
        !portfolio::ledger_row_date(t).isValid() ||
        (t.symbol.isEmpty() && !portfolio::txn::is_cash_only(t.transaction_type)))
        return std::nullopt;
    return c;
}

/// Every row once, in its last version. An edit that was cut short leaves the one before it there, too.
inline QVector<CloudRow> cloud_rows_once(const QVector<CloudRow>& rows) {
    QVector<CloudRow> out;
    QHash<QString, qsizetype> at; // by client id
    for (const CloudRow& row : rows) {
        const auto known = at.constFind(row.client_id);
        if (known == at.constEnd()) {
            at.insert(row.client_id, out.size());
            out.append(row);
            continue;
        }
        CloudRow& counts = out[*known];
        QStringList others = counts.others;
        if (row.revision > counts.revision || (row.revision == counts.revision && row.id > counts.id)) {
            others.append(counts.id);
            counts = row;
        } else {
            others.append(row.id);
        }
        counts.others = others;
    }
    return out;
}

/// Whether the cloud's copy has the figures and ids of `sent`. A server that drops the costs or
/// the ids would hand every other device a ledger with another cost basis, or the row twice.
inline bool cloud_as_sent(const CloudRow& c, const portfolio::Transaction& sent, const QString& client,
                          const QString& lot, bool in_kind) {
    const portfolio::Transaction& t = c.row;
    return c.client_id == client && c.revision > 0 && c.in_kind == in_kind && t.lot_id == lot &&
           t.symbol == sent.symbol.trimmed().toUpper() &&
           t.transaction_type == sent.transaction_type.trimmed().toUpper() &&
           portfolio::ledger_row_date(t) == portfolio::ledger_row_date(sent) &&
           cloud_same_number(t.quantity, sent.quantity) && cloud_same_number(t.price, sent.price) &&
           cloud_same_number(t.fees, sent.fees) && cloud_same_number(t.taxes, sent.taxes) &&
           cloud_same_number(t.fx_rate, sent.fx_rate) && t.currency == sent.currency.trimmed();
}

/// A row to send or to delete, and the ids under which the cloud has it now: they are deleted (then).
struct CloudTask {
    QString id; ///< here
    QStringList versions;
    qint64 revision = 0; ///< to send it with
};

struct LedgerMerge {
    // To be done here
    QVector<CloudRow> add;            ///< rows only the cloud has
    QHash<QString, CloudRow> replace; ///< changed in the cloud: by id here
    QStringList remove;               ///< deleted in the cloud: ids here
    QHash<QString, CloudLink> links;  ///< to store: by id here
    QStringList unlink;               ///< to forget: ids here
    // To be done in the cloud
    QVector<CloudTask> send; ///< new or changed here, oldest first
    QVector<CloudTask> drop; ///< deleted here: ids the links still have
    QStringList surplus;     ///< the cloud's ids of outdated versions
    /// The cloud has a row from here with other figures, and never confirmed it as it was sent: the
    /// server cannot keep a ledger. Nothing may be done.
    bool distorted = false;
};

/// `here`: newest first, as the repository returns it. `cloud`: from cloud_rows_once().
/// `cloud_complete`: the answer ended by itself; otherwise rows may be missing from it that exist.
/// `links`: by id here. `in_kind`: ids here, see cloud_row_body(). `now`: epoch seconds.
inline LedgerMerge merge_ledgers(const QVector<portfolio::Transaction>& here, const QVector<CloudRow>& cloud,
                                 bool cloud_complete, const QHash<QString, CloudLink>& links,
                                 const QSet<QString>& in_kind, qint64 now) {
    LedgerMerge m;
    // An empty list is what a fault looks like, too.
    const bool tells_missing = cloud_complete && !cloud.isEmpty();
    QHash<QString, const CloudRow*> there; // by client id, without those already dealt with
    QSet<QString> ids_there;
    for (const CloudRow& c : cloud) {
        there.insert(c.client_id, &c);
        ids_there.insert(c.id);
    }

    QSet<QString> held;
    for (auto it = here.crbegin(); it != here.crend(); ++it) {
        held.insert(it->id);
        const CloudLink link = links.value(it->id);
        const QString print = row_print(*it);
        const bool changed_here = link.here != print; // a row that was never sent, too
        const QString client = cloud_client_of(links, it->id);
        const CloudRow* c = there.take(client);
        if (!c) {
            const bool waited = link.missing_since != 0 && now - link.missing_since >= kCloudMissingSecs;
            if (ids_there.contains(link.cloud_id)) {
                m.distorted = true; // it is there, without the id it was sent with
            } else if (changed_here || (tells_missing && waited && !link.read_back())) {
                // Also one that was sent and never seen there: it got lost, nobody deleted it.
                m.send.append({it->id, link.cloud_id.isEmpty() ? QStringList() : QStringList{link.cloud_id}, now});
            } else if (tells_missing && waited) {
                m.remove.append(it->id);
            } else if (tells_missing && link.missing_since == 0) {
                m.links.insert(it->id, CloudLink{link.cloud_id, link.here, link.cloud, now, client});
            }
            continue;
        }
        const bool moved = c->id != link.cloud_id;
        const bool first_look = !moved && !link.read_back();
        const bool as_sent =
            cloud_as_sent(*c, *it, client, cloud_client_of(links, it->lot_id), in_kind.contains(it->id));
        const bool identical = as_sent && it->notes == c->row.notes;
        if (changed_here && !identical) {
            m.send.append({it->id, QStringList{c->id} + c->others, std::max(now, c->revision + 1)});
            continue;
        }
        if (identical || (first_look && as_sent) || (!moved && link.cloud == c->print)) {
            if (moved || changed_here || link.cloud != c->print || link.missing_since != 0)
                m.links.insert(it->id, CloudLink{c->id, print, c->print, 0, client});
        } else if (first_look && link.cloud.isEmpty()) {
            m.distorted = true;
        } else {
            m.replace.insert(it->id, *c);
        }
        m.surplus += c->others;
    }

    for (auto it = links.constBegin(); it != links.constEnd(); ++it) {
        if (held.contains(it.key()))
            continue;
        const CloudRow* c = there.take(cloud_client_of(links, it.key()));
        if (!c && tells_missing) {
            m.unlink.append(it.key()); // gone on both sides
        } else if (!c) {
            m.drop.append({it.key(), QStringList{it->cloud_id}, 0});
        } else if (c->id != it->cloud_id || (it->read_back() && it->cloud != c->print)) {
            m.unlink.append(it.key()); // deleted here, changed there since: it comes back
            m.add.append(*c);
        } else {
            m.drop.append({it.key(), QStringList{c->id} + c->others, 0});
        }
    }
    for (const CloudRow& c : cloud)
        if (there.contains(c.client_id))
            m.add.append(c);
    return m;
}

// ── Daily values ─────────────────────────────────────────────────────────────

/// Fingerprints of the ledger as it was on each of `days` (ISO dates): of the rows up to then that
/// change what the book is worth. A daily value belongs to the ledger it was computed from. After
/// a change of an earlier row, on any device, the values from that row's date on no longer match.
/// `basis`: what else the figures depend on.
inline QHash<QString, QString> cloud_ledger_prints(const QVector<portfolio::Transaction>& ledger, bool track_cash,
                                                   const QString& basis, QStringList days) {
    auto number = [](double v) { return QString::number(v, 'g', 9); }; // the server may have rounded it
    QStringList rows;
    for (const auto& t : ledger)
        if (portfolio::row_moves_nav(t.transaction_type, track_cash))
            rows.append(QStringList{portfolio::ledger_row_date(t).toString(Qt::ISODate),
                                    t.transaction_type.trimmed().toUpper(), t.symbol.trimmed().toUpper(),
                                    number(t.quantity), number(t.price), number(t.fees), number(t.taxes),
                                    number(t.fx_rate), t.currency.trimmed()}
                            .join(QLatin1Char('|')));
    rows.sort();
    days.sort();
    QHash<QString, QString> out;
    QString print = cloud_print(basis.toUtf8());
    qsizetype next = 0;
    for (const QString& day : std::as_const(days)) {
        for (; next < rows.size() && rows.at(next).left(10) <= day; ++next)
            print = cloud_print((print + rows.at(next)).toUtf8());
        out.insert(day, print);
    }
    return out;
}

} // namespace fincept::services::cloud
