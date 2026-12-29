// src/services/portfolio/PortfolioHistory.h
//
// The stored NAV history (one row a day) against the ledger it was computed from: which rows
// still describe the book, when the history has to be replayed, and what a replay may change.
// Pure logic (Qt Core only, no database, no clock), tested by tests/tst_portfolio_history.cpp.
//
// Rules
//   * A row belongs to the ledger, the base currency and the cash setting in force when it was
//     written. After a change the rows written before it no longer describe the book: they stay
//     in the database, and out of every figure, until a replay rewrites them.
//   * A replay deletes a row only where the ledger itself says that nothing was held that day.
//     A day it could not value (a price history that is gone, a missing FX rate) keeps its row:
//     that history cannot be rebuilt.
//   * The ledger must explain every holding, or a replay would describe a different book.
#pragma once

#include "screens/portfolio/PortfolioTypes.h"
#include "services/portfolio/PortfolioLots.h"

#include <QDate>
#include <QDateTime>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPair>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include <algorithm>
#include <cmath>

namespace fincept::portfolio {

/// UTC time as SQLite's datetime('now') writes created_at: two of them compare as text.
inline QString history_stamp(const QDateTime& t) {
    return t.toUTC().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
}

/// What a stored NAV means: its currency, and whether the ledger's cash is part of it.
struct NavBasis {
    QString currency;
    bool cash = false;
    friend bool operator==(const NavBasis& a, const NavBasis& b) {
        return a.currency == b.currency && a.cash == b.cash;
    }
};

/// A split in the market data that the ledger does not account for.
struct SplitFinding {
    QString symbol;
    QDate date;        ///< ex-date
    double factor = 0; ///< new units per old unit
    /// "missing": not recorded, and the holding is short of it. "mixed": some purchases are in new
    /// units, some in old ones. "factor": recorded with another factor (`recorded`).
    QString kind;
    double recorded = 0;
    QString key() const { return symbol + QLatin1Char('|') + date.toString(Qt::ISODate); }
};

/// Days of a replay that got no value, and why.
struct UnvaluedDays {
    int days = 0;
    QStringList unpriced; ///< symbols without a price history
    QStringList no_fx;    ///< currencies without a rate history
};

/// A position that entered the book at a price its market did not trade at that day: taken over
/// at its average cost, transferred in, bought under a plan.
struct OffMarketBuy {
    QString txn_id;
    QString symbol;
    QDate date;
    double value = 0; ///< at that day's close, base currency
    double cost = 0;  ///< as recorded, base currency
};

/// Everything known about one portfolio's stored history besides its rows.
struct HistoryState {
    struct Edit {
        QDate from; ///< rows of this day and later ...
        QString at; ///< ... written before this moment show the ledger as it was
    };
    struct PastBasis {
        NavBasis basis;
        QString until; ///< rows written before this moment (and after the previous one) are in `basis`
    };
    QVector<Edit> edits;
    QVector<PastBasis> past;             ///< oldest first
    NavBasis basis;                      ///< of the rows written from now on
    QString replayed_at;                 ///< start of the last replay that was stored; empty: never
    QDate through;                       ///< last closed trading day it covered
    UnvaluedDays unvalued;               ///< of that replay
    QVector<SplitFinding> splits;        ///< of that replay, without the settled ones
    QVector<SplitFinding> market_splits; ///< every split of the ledger's instruments since the first trade
    QStringList settled;              ///< SplitFinding::key() of the ones the user has answered: the quantity is right
    QVector<OffMarketBuy> off_market; ///< of that replay
    QStringList in_kind; ///< BUY rows (ids) that stand for a position taken over, not for a purchase of that day
};

inline QString history_settings_key(const QString& portfolio_id) {
    return QStringLiteral("portfolio.nav_history.") + portfolio_id;
}

inline QJsonArray split_findings_to_json(const QVector<SplitFinding>& splits) {
    QJsonArray out;
    for (const auto& s : splits)
        out.append(QJsonObject{{"symbol", s.symbol},
                               {"date", s.date.toString(Qt::ISODate)},
                               {"factor", s.factor},
                               {"kind", s.kind},
                               {"recorded", s.recorded}});
    return out;
}

inline QString history_to_json(const HistoryState& st) {
    QJsonArray edits, past;
    for (const auto& e : st.edits)
        edits.append(QJsonObject{{"from", e.from.toString(Qt::ISODate)}, {"at", e.at}});
    for (const auto& p : st.past)
        past.append(QJsonObject{{"currency", p.basis.currency}, {"cash", p.basis.cash}, {"until", p.until}});
    QJsonArray off_market;
    for (const auto& b : st.off_market)
        off_market.append(QJsonObject{{"id", b.txn_id},
                                      {"symbol", b.symbol},
                                      {"date", b.date.toString(Qt::ISODate)},
                                      {"value", b.value},
                                      {"cost", b.cost}});
    const QJsonObject o{{"edits", edits},
                        {"past", past},
                        {"currency", st.basis.currency},
                        {"cash", st.basis.cash},
                        {"replayed_at", st.replayed_at},
                        {"through", st.through.toString(Qt::ISODate)},
                        {"unvalued_days", st.unvalued.days},
                        {"unpriced", QJsonArray::fromStringList(st.unvalued.unpriced)},
                        {"no_fx", QJsonArray::fromStringList(st.unvalued.no_fx)},
                        {"splits", split_findings_to_json(st.splits)},
                        {"market_splits", split_findings_to_json(st.market_splits)},
                        {"settled", QJsonArray::fromStringList(st.settled)},
                        {"off_market", off_market},
                        {"in_kind", QJsonArray::fromStringList(st.in_kind)}};
    return QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact));
}

inline QStringList history_strings(const QJsonValue& v) {
    QStringList out;
    for (const auto& x : v.toArray())
        out.append(x.toString());
    return out;
}

inline QVector<SplitFinding> split_findings_from_json(const QJsonArray& rows, const QString& default_kind = {}) {
    QVector<SplitFinding> out;
    for (const auto& v : rows) {
        const QJsonObject o = v.toObject();
        SplitFinding s;
        s.symbol = o["symbol"].toString();
        s.date = QDate::fromString(o["date"].toString(), Qt::ISODate);
        s.factor = o["factor"].toDouble();
        s.kind = o["kind"].toString(default_kind);
        s.recorded = o["recorded"].toDouble();
        if (!s.symbol.isEmpty() && s.date.isValid() && s.factor > 0)
            out.append(s);
    }
    return out;
}

inline QVector<OffMarketBuy> off_market_from_json(const QJsonArray& rows) {
    QVector<OffMarketBuy> out;
    for (const auto& v : rows) {
        const QJsonObject o = v.toObject();
        OffMarketBuy b;
        b.txn_id = o["id"].toString();
        b.symbol = o["symbol"].toString();
        b.date = QDate::fromString(o["date"].toString(), Qt::ISODate);
        b.value = o["value"].toDouble(-1);
        b.cost = o["cost"].toDouble(-1);
        if (!b.txn_id.isEmpty() && b.date.isValid() && b.value >= 0 && b.cost >= 0)
            out.append(b);
    }
    return out;
}

/// Anything unreadable gives the empty state: the next replay starts over.
inline HistoryState history_from_json(const QString& json) {
    HistoryState st;
    const QJsonObject o = QJsonDocument::fromJson(json.toUtf8()).object();
    for (const auto& v : o["edits"].toArray()) {
        const QJsonObject e = v.toObject();
        const QDate from = QDate::fromString(e["from"].toString(), Qt::ISODate);
        if (from.isValid())
            st.edits.append({from, e["at"].toString()});
    }
    for (const auto& v : o["past"].toArray()) {
        const QJsonObject p = v.toObject();
        st.past.append({{p["currency"].toString(), p["cash"].toBool()}, p["until"].toString()});
    }
    st.basis = {o["currency"].toString(), o["cash"].toBool()};
    st.replayed_at = o["replayed_at"].toString();
    st.through = QDate::fromString(o["through"].toString(), Qt::ISODate);
    st.unvalued = {o["unvalued_days"].toInt(), history_strings(o["unpriced"]), history_strings(o["no_fx"])};
    st.splits = split_findings_from_json(o["splits"].toArray());
    st.market_splits = split_findings_from_json(o["market_splits"].toArray());
    st.settled = history_strings(o["settled"]);
    st.off_market = off_market_from_json(o["off_market"].toArray());
    st.in_kind = history_strings(o["in_kind"]);
    return st;
}

/// Whether a ledger row of this type changes what the book is worth.
inline bool row_moves_nav(const QString& type, bool track_cash) {
    const QString t = type.trimmed().toUpper();
    return track_cash || t == txn::kBuy || t == txn::kSell || t == txn::kSplit;
}

/// What a changed ledger row does to the stored rows.
enum class LedgerEffect {
    None,
    Costs,  ///< the values stand, the stored cost of the holdings does not
    Values, ///< the days from the row's date on were worth something else
};
/// `was` / `is`: the row before and after; null: it is new / deleted.
inline LedgerEffect ledger_effect(const Transaction* was, const Transaction* is, bool track_cash) {
    const Transaction* any = is ? is : was;
    if (!any || !row_moves_nav(any->transaction_type, track_cash))
        return LedgerEffect::None;
    if (!was || !is || was->quantity != is->quantity || ledger_row_date(*was) != ledger_row_date(*is))
        return LedgerEffect::Values;
    if (was->price == is->price && was->fees == is->fees && was->taxes == is->taxes && was->currency == is->currency)
        return was->fx_rate == is->fx_rate ? LedgerEffect::None : LedgerEffect::Costs;
    return track_cash ? LedgerEffect::Values : LedgerEffect::Costs;
}

/// A ledger row was added, changed or deleted; `from`: the earliest day it touches.
inline void note_ledger_edit(HistoryState& st, const QDate& from, const QString& at) {
    if (!from.isValid())
        return;
    st.edits.erase(std::remove_if(st.edits.begin(), st.edits.end(),
                                  [&](const HistoryState::Edit& e) { return e.from >= from && e.at <= at; }),
                   st.edits.end());
    st.edits.append({from, at});
}

/// The basis NAVs are written in from now on. True when it differs from the previous one.
inline bool note_basis(HistoryState& st, const NavBasis& now, const QString& at) {
    if (st.basis == now)
        return false;
    if (!st.basis.currency.isEmpty())
        st.past.append({st.basis, at});
    if (st.basis.currency != now.currency)
        st.off_market.clear(); // amounts in the old currency
    st.basis = now;
    return true;
}

/// Whether a stored row still describes the book: valued with today's ledger, in today's basis.
inline bool snapshot_is_current(const PortfolioSnapshot& s, const HistoryState& st) {
    const QDate d = QDate::fromString(s.snapshot_date.left(10), Qt::ISODate);
    for (const auto& e : st.edits)
        if (d >= e.from && s.created_at < e.at)
            return false;
    for (const auto& p : st.past)
        if (s.created_at < p.until)
            return p.basis == st.basis;
    return true;
}

/// `rows` without those that no longer describe the book. `left_out`: how many weekdays that removed.
inline QVector<PortfolioSnapshot> current_snapshots(QVector<PortfolioSnapshot> rows, const HistoryState& st,
                                                    int* left_out = nullptr) {
    int days = 0;
    if (!st.edits.isEmpty() || !st.past.isEmpty())
        rows.erase(std::remove_if(rows.begin(), rows.end(),
                                  [&st, &days](const PortfolioSnapshot& s) {
                                      if (snapshot_is_current(s, st))
                                          return false;
                                      const QDate d = QDate::fromString(s.snapshot_date.left(10), Qt::ISODate);
                                      days += d.dayOfWeek() <= 5 ? 1 : 0;
                                      return true;
                                  }),
                   rows.end());
    if (left_out)
        *left_out = days;
    return rows;
}

/// Whether today's valuation may be stored as the NAV of `day`. Not when a later-dated row is already
/// in the holdings (its money would arrive only on that date), nor while the holdings are short of a
/// split the market has made.
inline bool nav_storable(const QVector<Transaction>& ledger, const QDate& day, const HistoryState& st) {
    if (std::any_of(st.splits.begin(), st.splits.end(),
                    [](const SplitFinding& s) { return s.kind == QLatin1String("missing"); }))
        return false;
    return std::none_of(ledger.begin(), ledger.end(), [&](const Transaction& t) {
        return row_moves_nav(t.transaction_type, st.basis.cash) && ledger_row_date(t) > day;
    });
}

/// The ledger's external flows, with off-market purchases entering the book at what they were worth
/// that day, as transfers in kind do: what such a position gained before was not earned in this
/// book. (With tracked cash a purchase is no external flow; there only the difference comes in.)
inline QVector<ExternalFlow> flows_at_market(QVector<ExternalFlow> flows, const QVector<OffMarketBuy>& rows) {
    for (const auto& b : rows) {
        const auto it =
            std::find_if(flows.begin(), flows.end(), [&b](const ExternalFlow& f) { return f.txn_id == b.txn_id; });
        if (it != flows.end()) {
            it->amount_base = b.value;
            continue;
        }
        ExternalFlow f;
        f.date = b.date;
        f.amount_base = b.value - b.cost;
        f.type = txn::kBuy;
        f.txn_id = b.txn_id;
        flows.append(f);
    }
    return flows;
}

// ── Does the ledger explain the book? ────────────────────────────────────────

struct LedgerGap {
    QString symbol;
    double ledger_quantity = 0;
    double held_quantity = 0;
};

/// Holdings whose quantity the ledger does not produce (they were stored without their
/// transactions, or more was sold than the ledger ever bought), by symbol.
inline QVector<LedgerGap> ledger_gaps(const LedgerResult& ledger, const QVector<PortfolioAsset>& assets) {
    QHash<QString, double> held;
    for (const auto& a : assets)
        held[a.symbol.trimmed().toUpper()] += a.quantity;
    QVector<LedgerGap> out;
    auto differs = [](double a, double b) {
        return std::abs(a - b) > std::max(1e-9, 1e-6 * std::max(std::abs(a), std::abs(b)));
    };
    QSet<QString> seen;
    for (auto it = ledger.positions.constBegin(); it != ledger.positions.constEnd(); ++it) {
        const QString symbol = it.key().trimmed().toUpper();
        seen.insert(symbol);
        const double have = held.value(symbol, 0.0);
        if (differs(it->quantity, have) || differs(it->unmatched_sell_quantity, 0.0))
            out.append({symbol, it->quantity, have});
    }
    for (auto it = held.constBegin(); it != held.constEnd(); ++it)
        if (!seen.contains(it.key()) && differs(*it, 0.0))
            out.append({it.key(), 0.0, *it});
    std::sort(out.begin(), out.end(), [](const LedgerGap& a, const LedgerGap& b) { return a.symbol < b.symbol; });
    return out;
}

// ── Replay: when, and what it may change ─────────────────────────────────────

/// `last_close`: the last trading day whose session is over.
inline bool history_due(const HistoryState& st, const QDate& last_close) {
    if (st.replayed_at.isEmpty())
        return true;
    if (last_close.isValid() && (!st.through.isValid() || st.through < last_close))
        return true;
    if (!st.past.isEmpty() && st.past.last().until >= st.replayed_at)
        return true;
    // A row dated today only needs the next valuation, unless the day is over.
    return std::any_of(st.edits.begin(), st.edits.end(), [&](const HistoryState::Edit& e) {
        return e.at >= st.replayed_at && (!last_close.isValid() || e.from <= last_close);
    });
}

/// The day a replay finished at `now` covers. Shortly after the close (`close_utc`) the price source
/// may not have the session's bar yet: then only the days it had count, and the rest stays due.
inline QDate history_through(const QDate& last_close, const QDateTime& close_utc, const QDateTime& now,
                             const QDate& examined_to) {
    constexpr qint64 kBarsSettledSecs = qint64{3} * 3600;
    if (!examined_to.isValid() || examined_to >= last_close || !close_utc.isValid() ||
        close_utc.secsTo(now) >= kBarsSettledSecs)
        return last_close;
    return examined_to;
}

struct HistoryReplay {
    QVector<PortfolioSnapshot> rows;    ///< one per day the replay valued
    QVector<QPair<QDate, QDate>> empty; ///< days with nothing held, both ends included; invalid first = since ever
    QDate examined_to;                  ///< last day with a price
    UnvaluedDays unvalued;
    QVector<SplitFinding> splits;
    QVector<SplitFinding> market_splits;
    QVector<OffMarketBuy> off_market;
};

/// The answer of scripts/portfolio_metrics.py nav_replay.
inline HistoryReplay history_replay_from_json(const QJsonObject& o) {
    HistoryReplay out;
    const QJsonArray dates = o["dates"].toArray(), navs = o["navs"].toArray(), costs = o["costs"].toArray();
    for (int i = 0; i < dates.size() && i < navs.size(); ++i) {
        const QDate d = QDate::fromString(dates[i].toString(), Qt::ISODate);
        if (!d.isValid() || !navs[i].isDouble())
            continue;
        PortfolioSnapshot s;
        s.snapshot_date = d.toString(Qt::ISODate);
        s.total_value = navs[i].toDouble();
        // Without the FX rate of a purchase its cost is not known. The columns cannot hold
        // "unknown": cost 0 with no profit stands for it, and the value is kept.
        if (i < costs.size() && costs[i].isDouble()) {
            s.total_cost_basis = costs[i].toDouble();
            s.total_pnl = s.total_value - s.total_cost_basis;
            s.total_pnl_percent = s.total_cost_basis > 0 ? s.total_pnl / s.total_cost_basis * 100.0 : 0.0;
        }
        out.rows.append(s);
    }
    for (const auto& v : o["empty"].toArray()) {
        const QJsonArray r = v.toArray();
        const QDate last = QDate::fromString(r.at(1).toString(), Qt::ISODate);
        if (last.isValid())
            out.empty.append({QDate::fromString(r.at(0).toString(), Qt::ISODate), last});
    }
    out.examined_to = QDate::fromString(o["examined_to"].toString(), Qt::ISODate);
    out.unvalued = {o["skipped_days"].toInt(), history_strings(o["missing"]), history_strings(o["missing_fx"])};
    out.splits = split_findings_from_json(o["splits_detected"].toArray(), QStringLiteral("missing")) +
                 split_findings_from_json(o["split_notes"].toArray());
    out.market_splits = split_findings_from_json(o["market_splits"].toArray());
    out.off_market = off_market_from_json(o["off_market"].toArray());
    return out;
}

/// The market's splits after `replay`. An instrument it got no prices for keeps the known ones.
inline QVector<SplitFinding> market_splits_after(const QVector<SplitFinding>& known, const HistoryReplay& replay) {
    QVector<SplitFinding> out = replay.market_splits;
    for (const auto& s : known)
        if (replay.unvalued.unpriced.contains(s.symbol))
            out.append(s);
    return out;
}

struct HistoryPlan {
    QVector<PortfolioSnapshot> write;
    QStringList remove;           ///< snapshot_date of rows to delete
    int not_rebuilt = 0;          ///< weekdays whose row no longer describes the book and could not be rewritten
    bool leaves_outdated = false; ///< such rows remain (weekends included): the state must keep its marks
};

/// What to change in the stored rows. Rows that already hold the replayed value are left alone.
inline HistoryPlan plan_history(const QVector<PortfolioSnapshot>& stored, const HistoryReplay& replay,
                                const HistoryState& st, const QDate& last_close) {
    HistoryPlan plan;
    auto day = [](const PortfolioSnapshot& s) { return QDate::fromString(s.snapshot_date.left(10), Qt::ISODate); };
    QSet<QDate> valued;
    for (const auto& r : replay.rows)
        valued.insert(day(r));
    QHash<QDate, int> stored_at;
    for (int i = 0; i < stored.size(); ++i) {
        const PortfolioSnapshot& s = stored[i];
        const QDate d = day(s);
        if (valued.contains(d)) {
            if (s.snapshot_date.size() == 10)
                stored_at.insert(d, i);
            else
                plan.remove.append(s.snapshot_date); // the same day under another spelling
            continue;
        }
        const bool empty = std::any_of(replay.empty.begin(), replay.empty.end(), [&d](const QPair<QDate, QDate>& r) {
            return (!r.first.isValid() || d >= r.first) && d <= r.second;
        });
        if (empty && std::abs(s.total_value) > 1e-9) {
            plan.remove.append(s.snapshot_date);
        } else if (!empty && !snapshot_is_current(s, st)) {
            plan.leaves_outdated = true;
            plan.not_rebuilt += d.dayOfWeek() <= 5 ? 1 : 0;
        }
    }
    auto same = [](double a, double b) { return std::abs(a - b) <= 1e-6 + 1e-10 * std::abs(b); };
    for (const auto& r : replay.rows) {
        const auto it = stored_at.constFind(day(r));
        if (it != stored_at.constEnd() && snapshot_is_current(stored[*it], st)) {
            const PortfolioSnapshot& s = stored[*it];
            // While the session runs, the live valuation is the better figure.
            if (last_close.isValid() && day(r) > last_close)
                continue;
            if (same(s.total_value, r.total_value) && same(s.total_cost_basis, r.total_cost_basis))
                continue;
        }
        plan.write.append(r);
    }
    return plan;
}

} // namespace fincept::portfolio
