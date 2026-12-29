// src/services/portfolio/PortfolioLedgerRules.h
//
// What may be added to a ledger, and what a file or a broker account adds to it.
// Pure logic (Qt Core only, no database, no clock), tested by tests/tst_portfolio_ledger_rules.cpp.
//
//   * No change may leave a sale of units nobody held on its date.
//   * A file of transactions adds the rows the ledger does not have yet: importing it again
//     adds nothing.
//   * A list of holdings (a broker account, a holdings file) says what is held, not how it was
//     bought. Where a position is held already only the difference is recorded, and only when
//     the list proves a purchase; anything else is reported, never guessed.
//   * A stored position follows its ledger. Units that were held before the ledger's first row are
//     kept beside it until a sale takes them.
#pragma once

#include "core/market/InstrumentCurrency.h"
#include "screens/portfolio/PortfolioTypes.h"
#include "services/portfolio/PortfolioLots.h"

#include <QDate>
#include <QHash>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QUuid>
#include <QVector>

#include <algorithm>
#include <cmath>

namespace fincept::portfolio {

/// Equal up to what storing and formatting a number loses.
inline bool same_amount(double a, double b) {
    return std::abs(a - b) <= 1e-9 * std::max(std::abs(a), std::abs(b));
}

// ── Sales of units nobody held ───────────────────────────────────────────────

struct UncoveredSale {
    QString txn_id;
    QString symbol;
    QDate date;
    double quantity = 0; ///< units sold
    double held = 0;     ///< units the ledger has for it
};

/// The sales `after` covers less than `before` did, and new ones it does not cover, by date. Any
/// entry here means the change must be refused: a sale dated before its purchase, or a purchase
/// that is moved, reduced or deleted after its units were sold. `symbol` empty: all of them.
/// Rows of one day and entry time count as listed newest first, the repository's order.
inline QVector<UncoveredSale> newly_uncovered_sales(const QVector<Transaction>& before,
                                                    const QVector<Transaction>& after, const QString& symbol = {}) {
    const QString only = symbol.trimmed().toUpper();
    auto rows_of = [&only](const QVector<Transaction>& all) {
        QVector<Transaction> out;
        for (auto it = all.crbegin(); it != all.crend(); ++it)
            if (only.isEmpty() || it->symbol.trimmed().toUpper() == only)
                out.append(*it);
        std::stable_sort(out.begin(), out.end(),
                         [](const Transaction& a, const Transaction& b) { return a.created_at < b.created_at; });
        // Numbered, so that both versions of the ledger are replayed in one and the same order.
        for (int i = 0; i < out.size(); ++i)
            out[i].created_at = QStringLiteral("%1").arg(i, 9, 10, QLatin1Char('0'));
        return out;
    };
    auto sales_of = [](const QVector<Transaction>& rows) {
        QHash<QString, double> held;
        for (const auto& r : replay_ledger(rows, {}).realized)
            held[r.sell_id] += r.quantity;
        QHash<QString, UncoveredSale> out;
        for (const auto& t : rows)
            if (t.transaction_type.trimmed().toUpper() == txn::kSell && ledger_row_date(t).isValid())
                out.insert(t.id,
                           {t.id, t.symbol.trimmed().toUpper(), ledger_row_date(t), t.quantity, held.value(t.id)});
        return out;
    };
    const QHash<QString, UncoveredSale> was = sales_of(rows_of(before)), is = sales_of(rows_of(after));
    QVector<UncoveredSale> out;
    for (const auto& s : is) {
        const auto old = was.constFind(s.txn_id);
        const double short_before = old == was.constEnd() ? 0.0 : old->quantity - old->held;
        if (s.quantity - s.held > short_before + 1e-9 * std::max(1.0, s.quantity))
            out.append(s);
    }
    std::sort(out.begin(), out.end(), [](const UncoveredSale& a, const UncoveredSale& b) {
        return a.date != b.date ? a.date < b.date : a.txn_id < b.txn_id;
    });
    return out;
}

// ── The stored position ──────────────────────────────────────────────────────

struct StoredPosition {
    double quantity = 0;
    double average = 0; ///< per unit, quoted units of the instrument
};

/// The product of the splits of `symbol`: units today per unit of before the first of them.
inline double split_product(const QVector<Transaction>& ledger, const QString& symbol) {
    double product = 1.0;
    for (const auto& t : ledger)
        if (t.quantity > 0 && std::isfinite(t.quantity) && ledger_row_date(t).isValid() &&
            t.transaction_type.trimmed().toUpper() == txn::kSplit && t.symbol.trimmed().toUpper() == symbol)
            product *= t.quantity;
    return product;
}

/// `held` once its ledger, which gave `before`, gives `after` (their cost_local in quoted units of
/// the instrument, NaN when unknown). `split`: split_product() of the new ledger over that of the old.
///
/// Where the ledger accounted for every unit it gives the new position. Otherwise some units pre-date it
/// (taken over from a broker, or added before transactions were recorded): they stay, at the price
/// they had, but for the splits added since and for the sales the ledger has no purchase for, which
/// are theirs.
inline StoredPosition position_after(const StoredPosition& held, const LedgerPosition& before,
                                     const LedgerPosition& after, double split) {
    StoredPosition now{after.quantity, held.average / split};
    double cost = after.cost_local;
    const double older = held.quantity - before.quantity;
    if (std::abs(older) > 1e-6 * std::max({1.0, held.quantity, before.quantity})) {
        const double left = (older + before.unmatched_sell_quantity) * split - after.unmatched_sell_quantity;
        now.quantity += left;
        cost += left * (held.quantity * held.average - before.cost_local) / older / split;
    }
    if (now.quantity > 0 && std::isfinite(cost) && cost >= 0)
        now.average = cost / now.quantity;
    return now;
}

// ── A file of transactions ───────────────────────────────────────────────────

/// The id a file's row gets in `portfolio_id`: the same one every time, so the file imported again
/// finds its rows, even if they were edited meanwhile. Empty when the file's id is not a UUID: it
/// may be a line number, or an order number several fills share.
inline QString imported_row_id(const QString& portfolio_id, const QString& file_id) {
    const QUuid source = QUuid::fromString(file_id.trimmed());
    if (source.isNull())
        return {};
    const QByteArray name = (portfolio_id + QLatin1Char('|')).toUtf8() + source.toByteArray();
    return QUuid::createUuidV5(QUuid(), name).toString(QUuid::WithoutBraces);
}

struct ImportPlan {
    QVector<Transaction> add;    ///< oldest first, ids assigned, lot links translated
    QHash<QString, QString> ids; ///< the file's row id -> the ledger's
    int already_there = 0;
    int edited = 0;    ///< of those, how many read differently in the ledger: its version stays
    int lost_lots = 0; ///< sales whose named purchase is neither in the file nor in the ledger
};

/// `rows`: the file's, oldest first, with the file's own ids (if any) in `id`. A row is in the
/// ledger already when its id is, or else when a row of the same day, type, symbol, quantity and
/// price is that no other row of the file accounts for (two equal fills stay two). A split is one
/// event for every holder: a few days apart it is still the same one.
inline ImportPlan plan_import(const QVector<Transaction>& rows, const QVector<Transaction>& ledger,
                              const QString& portfolio_id, const QString& base_currency) {
    auto text = [](const QString& s) { return s.trimmed().toUpper(); };
    auto quoted = [&base_currency](const Transaction& t) {
        const QString c = t.currency.trimmed();
        return c.isEmpty() && txn::is_cash_only(t.transaction_type) ? base_currency : c;
    };
    auto same_trade = [&quoted](const Transaction& a, const Transaction& b) {
        const QString ca = quoted(a), cb = quoted(b);
        return same_amount(a.quantity, b.quantity) && same_amount(a.price, b.price) &&
               (ca.isEmpty() || cb.isEmpty() || ca == cb);
    };
    auto same_costs = [](const Transaction& a, const Transaction& b) {
        return same_amount(a.fees, b.fees) && same_amount(a.taxes, b.taxes);
    };
    auto bucket = [&text](const Transaction& t) {
        return ledger_row_date(t).toString(Qt::ISODate) + QLatin1Char('|') + text(t.transaction_type) +
               QLatin1Char('|') + text(t.symbol);
    };

    QHash<QString, int> id_count, ledger_at;
    for (const auto& r : rows)
        ++id_count[r.id.trimmed()];
    for (int i = 0; i < ledger.size(); ++i)
        ledger_at.insert(ledger[i].id, i);

    ImportPlan plan;
    QVector<int> found(rows.size(), -1); // row of the file -> row of the ledger
    QVector<bool> used(ledger.size(), false);
    auto take = [&](int row, int at) {
        found[row] = at;
        used[at] = true;
        ++plan.already_there;
        if (bucket(rows[row]) != bucket(ledger[at]) || !same_trade(rows[row], ledger[at]) ||
            !same_costs(rows[row], ledger[at]))
            ++plan.edited;
    };
    for (int i = 0; i < rows.size(); ++i) {
        const QString id = imported_row_id(portfolio_id, rows[i].id);
        if (id.isEmpty() || id_count.value(rows[i].id.trimmed()) > 1)
            continue;
        const int own = ledger_at.value(QUuid::fromString(rows[i].id.trimmed()).toString(QUuid::WithoutBraces), -1);
        const int at = own >= 0 ? own : ledger_at.value(id, -1);
        if (at >= 0 && !used[at])
            take(i, at);
    }
    for (int i = 0; i < rows.size(); ++i) {
        if (found[i] >= 0 || text(rows[i].transaction_type) != txn::kSplit)
            continue;
        for (int at = 0; at < ledger.size() && found[i] < 0; ++at)
            if (!used[at] && text(ledger[at].transaction_type) == txn::kSplit &&
                text(ledger[at].symbol) == text(rows[i].symbol) &&
                std::abs(ledger[at].quantity - rows[i].quantity) <= 1e-4 * rows[i].quantity &&
                std::abs(ledger_row_date(ledger[at]).daysTo(ledger_row_date(rows[i]))) <= 5)
                take(i, at);
    }
    QHash<QString, QVector<int>> open; // rows of the ledger nothing accounts for yet
    for (int i = 0; i < ledger.size(); ++i)
        if (!used[i])
            open[bucket(ledger[i])].append(i);
    for (const bool with_costs : {true, false}) { // the closest copy first
        for (int i = 0; i < rows.size(); ++i) {
            const auto candidates = found[i] < 0 ? open.find(bucket(rows[i])) : open.end();
            if (candidates == open.end())
                continue;
            const auto it = std::find_if(candidates->begin(), candidates->end(), [&](int at) {
                return !used[at] && same_trade(rows[i], ledger[at]) && (!with_costs || same_costs(rows[i], ledger[at]));
            });
            if (it != candidates->end())
                take(i, *it);
        }
    }

    QSet<QString> taken(ledger_at.keyBegin(), ledger_at.keyEnd());
    for (int i = 0; i < rows.size(); ++i) {
        QString id;
        if (found[i] >= 0) {
            id = ledger[found[i]].id;
        } else {
            if (id_count.value(rows[i].id.trimmed()) == 1)
                id = imported_row_id(portfolio_id, rows[i].id);
            if (id.isEmpty() || taken.contains(id))
                id = QUuid::createUuid().toString(QUuid::WithoutBraces);
            Transaction t = rows[i];
            t.id = id;
            t.portfolio_id = portfolio_id;
            plan.add.append(t);
            taken.insert(id);
        }
        if (id_count.value(rows[i].id.trimmed()) == 1)
            plan.ids.insert(rows[i].id.trimmed(), id);
    }
    for (auto& t : plan.add) {
        if (t.lot_id.trimmed().isEmpty())
            continue;
        const QString lot = t.lot_id.trimmed();
        const QString derived = imported_row_id(portfolio_id, lot);
        if (plan.ids.contains(lot))
            t.lot_id = plan.ids.value(lot);
        else if (ledger_at.contains(lot))
            t.lot_id = lot;
        else if (ledger_at.contains(derived))
            t.lot_id = derived;
        else {
            t.lot_id.clear();
            ++plan.lost_lots;
        }
    }
    return plan;
}

/// Numbers `rows` in their order: entry times order the rows of one day, and rows stored within
/// the same second would otherwise share theirs. `stamp`: history_stamp() of the import.
inline void stamp_entry_order(QVector<Transaction>& rows, const QString& stamp) {
    for (int i = 0; i < rows.size(); ++i)
        rows[i].created_at = stamp + QStringLiteral(".%1").arg(i + 1, 6, 10, QLatin1Char('0'));
}

/// Puts `add` (oldest first) into an order the ledger can hold. A file that lists the sale of a
/// day trade before its purchase gets that purchase first. Returns the sales that stay uncovered.
inline QVector<UncoveredSale> order_for_ledger(QVector<Transaction>& add, const QVector<Transaction>& ledger,
                                               const QString& stamp) {
    std::stable_sort(add.begin(), add.end(), [](const Transaction& a, const Transaction& b) {
        return ledger_row_date(a) < ledger_row_date(b);
    });
    QSet<QString> reordered; // symbol|day
    for (;;) {
        stamp_entry_order(add, stamp);
        const QVector<UncoveredSale> uncovered = newly_uncovered_sales(ledger, ledger + add);
        bool changed = false;
        for (const auto& s : uncovered) {
            const QString key = s.symbol + QLatin1Char('|') + s.date.toString(Qt::ISODate);
            if (reordered.contains(key))
                continue;
            reordered.insert(key);
            changed = true;
            QVector<int> places;
            QVector<Transaction> trades;
            for (int i = 0; i < add.size(); ++i) {
                const QString type = add[i].transaction_type.toUpper();
                if (add[i].symbol.toUpper() == s.symbol && ledger_row_date(add[i]) == s.date &&
                    (type == txn::kBuy || type == txn::kSell)) {
                    places.append(i);
                    trades.append(add[i]);
                }
            }
            std::stable_partition(trades.begin(), trades.end(),
                                  [](const Transaction& t) { return t.transaction_type.toUpper() == txn::kBuy; });
            for (int i = 0; i < places.size(); ++i)
                add[places[i]] = trades[i];
        }
        if (!changed)
            return uncovered;
    }
}

// ── A list of holdings ───────────────────────────────────────────────────────

/// A listed position for which nothing is recorded.
struct HoldingFinding {
    enum class Kind {
        AlreadyHeld, ///< held with other figures, and the source of the list is not known
        Fewer,       ///< the account holds less: a sale, whose date and price a list does not tell
        Split,       ///< the same cost on another number of units: a split or a bonus issue
        Unclear,     ///< more units, but the average prices do not tell what was paid for them
    };
    Kind kind = Kind::AlreadyHeld;
    QString symbol;
    double held = 0;
    double stated = 0;
};

struct HoldingsPlan {
    struct Buy {
        Transaction row;      ///< transaction_date empty: the list does not tell
        bool derived = false; ///< quantity and price are the difference between the list and the book
    };
    QVector<Buy> buys;
    int unchanged = 0; ///< positions the portfolio already shows as listed
    QVector<HoldingFinding> findings;
};

/// `listed`: one BUY per line of the list (quantity, average price, and the date if known), symbols
/// upper case. Lines of one symbol are lots of one position.
inline HoldingsPlan plan_holdings(const QVector<Transaction>& listed, const QVector<PortfolioAsset>& assets,
                                  const QVector<Transaction>& ledger, HoldingsSource source) {
    // Averages carry fees and are rounded: closer than this they are the same.
    constexpr double kSamePrice = 0.005;
    // What was paid for additional units, against the new average: about nothing is a split; much
    // less than the average is a split mixed with purchases, or old figures.
    constexpr double kFreeUnits = 0.05, kPlausiblePrice = 0.5, kSplitStep = 1.05;

    HoldingsPlan plan;
    QStringList symbols;
    for (const auto& r : listed)
        if (!symbols.contains(r.symbol))
            symbols.append(r.symbol);
    for (const QString& symbol : symbols) {
        double held = 0, held_cost = 0;
        for (const auto& a : assets) {
            if (a.symbol.trimmed().toUpper() == symbol) {
                held += a.quantity;
                held_cost += a.quantity * a.avg_buy_price;
            }
        }
        // The stored average is in the instrument's quoted units. NaN (a price in another currency)
        // compares false with everything below: then the prices tell nothing.
        const QString quoted = core::market::currency_for_symbol(symbol);
        auto quoted_price = [&quoted](const Transaction& r) {
            const QString c = r.currency.trimmed();
            if (c.isEmpty() || quoted.isEmpty() || c == quoted)
                return r.price;
            if (core::market::major_currency(c) != core::market::major_currency(quoted))
                return kAbsent;
            return core::market::to_major_units(r.price, c) * core::market::minor_unit_divisor(quoted);
        };
        // Lines this list (or the same one before) has put into the ledger already.
        QVector<Transaction> fresh;
        QSet<QString> used;
        double stated = 0, stated_cost = 0, repeated = 0;
        for (const auto& r : listed) {
            if (r.symbol != symbol)
                continue;
            stated += r.quantity;
            stated_cost += r.quantity * quoted_price(r);
            const auto copy = std::find_if(ledger.begin(), ledger.end(), [&](const Transaction& t) {
                return !used.contains(t.id) && t.symbol.trimmed().toUpper() == symbol &&
                       t.transaction_type.trimmed().toUpper() == txn::kBuy && same_amount(t.quantity, r.quantity) &&
                       same_amount(t.price, r.price) &&
                       (r.transaction_date.isEmpty() || ledger_row_date(t) == ledger_row_date(r));
            });
            if (copy == ledger.end()) {
                fresh.append(r);
            } else {
                used.insert(copy->id);
                repeated += r.quantity;
            }
        }
        if (fresh.isEmpty()) {
            ++plan.unchanged;
            continue;
        }
        auto buy_all = [&plan, &fresh]() {
            for (const auto& r : fresh)
                plan.buys.append(HoldingsPlan::Buy{r, false});
        };
        auto report = [&](HoldingFinding::Kind kind) {
            plan.findings.append(HoldingFinding{kind, symbol, held, stated});
        };
        if (held <= 1e-9 || source == HoldingsSource::OtherAccount || same_amount(held, repeated)) {
            buy_all();
            continue;
        }
        const double average = stated_cost / stated;
        if (same_amount(held, stated) &&
            (source == HoldingsSource::SameAccount || std::abs(average * held - held_cost) <= kSamePrice * held_cost)) {
            ++plan.unchanged;
            continue;
        }
        if (source == HoldingsSource::Unknown) {
            report(HoldingFinding::Kind::AlreadyHeld);
            continue;
        }
        if (stated < held) {
            const bool same_cost = std::abs(stated_cost - held_cost) <= kFreeUnits * average * (held - stated);
            report(same_cost && held >= stated * kSplitStep ? HoldingFinding::Kind::Split
                                                            : HoldingFinding::Kind::Fewer);
            continue;
        }
        const double paid = (stated_cost - held_cost) / (stated - held);
        if (std::abs(paid) <= kFreeUnits * average && stated >= held * kSplitStep) {
            report(HoldingFinding::Kind::Split);
        } else if (paid >= kPlausiblePrice * average) {
            Transaction r = fresh.first();
            r.quantity = stated - held;
            r.price = paid;
            r.currency.clear(); // quoted units
            r.fees = r.taxes = r.fx_rate = 0;
            r.transaction_date.clear(); // the date in the list is that of the position, not of this part
            plan.buys.append(HoldingsPlan::Buy{r, true});
        } else {
            report(HoldingFinding::Kind::Unclear);
        }
    }
    return plan;
}

} // namespace fincept::portfolio
