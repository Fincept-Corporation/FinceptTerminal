// src/algo_engine/BookCheck.h
#pragma once
// Does the broker still hold what a live deployment believes it holds?
//
// An intraday position is squared off by the broker, a user closes one by hand, an order is
// cancelled after a restart: the deployment does not see any of it, and its next exit would
// sell shares that are no longer there - opening the opposite position with real money.
//
// The broker's book knows no deployments: one line per contract holds everything the account
// has, whoever bought it. So a deployment's claim is compared with what the book leaves after
// the claims of the other deployments. MORE than claimed is no fault (the user holds the same
// stock for other reasons, and an exit never touches more than the deployment's own quantity);
// LESS means that somebody else closed it.
//
// Pure rules, header-only, Qt Core only: tests/tst_algo_book_check.cpp. The engine reads the
// book (AlgoEngine.cpp) and decides which lines are the same contract.

#include <QString>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>

namespace fincept::algo::book {

/// One line of the broker's positions or holdings.
struct Line {
    QString symbol;
    QString exchange;   ///< as the broker names it; may be empty
    int product = -1;   ///< trading::ProductType; -1 = the broker does not say
    double net = 0;     ///< + long, - short
    bool demat = false; ///< delivery shares from the holdings list
};

/// What one deployment holds of one contract.
struct Claim {
    QString deployment_id;
    QString symbol;
    QString exchange;
    int product = -1;
    double net = 0; ///< + long, - short
    /// An order of this deployment is on its way: its part of the book is about to change, or
    /// just has. (An entry on its way has no position yet: net 0.)
    bool moving = false;
};

/// How the broker keeps its book.
struct Rules {
    /// Intraday, delivery and margin positions of one symbol are separate positions (India).
    bool per_product = false;
    /// Settled delivery shares leave the positions for a holdings list (India). Elsewhere the
    /// "holdings" are the positions once more and must not be counted twice.
    bool demat_apart = false;
    /// Product a holding belongs to (trading::ProductType::Delivery and MTF).
    QVector<int> demat_products;
};

using SameContract = std::function<bool(const Line& line, const Claim& claim)>;

struct Verdict {
    bool readable = false; ///< false: the book could not be read, `error` says why
    QString error;
    bool covered = true; ///< the broker holds at least what the deployment claims
    QString symbol;      ///< the first contract that is not covered
    double claimed = 0;  ///< of it: what the deployment believes it holds (+ long, - short)
    double held = 0;     ///< of it: what the book leaves for the deployment (0 or more)
    /// Not covered, but another deployment's order on the same contract is on its way: which of
    /// the two the missing part belongs to shows only when that order is settled.
    bool in_motion = false;
    int64_t read_ms = 0; ///< when the book was asked for
};

inline bool enough(double have, double need) {
    return have >= need - 1e-6 * std::max(1.0, need);
}

/// What the broker's book leaves for `claim`, in the claim's own direction: 0 or more.
inline double held_for(const Claim& claim, const QVector<Claim>& others, const QVector<Line>& lines, const Rules& rules,
                       const SameContract& same) {
    double net = 0;
    for (const Line& line : lines) {
        if (line.demat) {
            if (!rules.demat_apart || !rules.demat_products.contains(claim.product))
                continue;
        } else if (rules.per_product && line.product >= 0 && claim.product >= 0 && line.product != claim.product) {
            continue;
        }
        if (same(line, claim))
            net += line.net;
    }
    for (const Claim& other : others) {
        if (rules.per_product && other.product >= 0 && claim.product >= 0 && other.product != claim.product)
            continue;
        const Line as_line{other.symbol, other.exchange, other.product, other.net, false};
        if (same(as_line, claim))
            net -= other.net;
    }
    return std::max(0.0, claim.net >= 0 ? net : -net);
}

/// Compare everything one deployment holds with the book.
inline Verdict check(const QVector<Claim>& own, const QVector<Claim>& others, const QVector<Line>& lines,
                     const Rules& rules, const SameContract& same) {
    Verdict v;
    v.readable = true;
    // Two legs on one contract are one position at the broker.
    QVector<Claim> merged;
    for (const Claim& c : own) {
        bool added = false;
        for (Claim& m : merged) {
            if (m.symbol == c.symbol && m.exchange == c.exchange && m.product == c.product) {
                m.net += c.net;
                added = true;
                break;
            }
        }
        if (!added)
            merged.append(c);
    }
    for (const Claim& c : merged) {
        const double need = std::abs(c.net);
        if (need <= 1e-9)
            continue;
        const double held = held_for(c, others, lines, rules, same);
        if (enough(held, need))
            continue;
        v.covered = false;
        v.symbol = c.symbol;
        v.claimed = c.net;
        v.held = std::min(held, need);
        v.in_motion = std::any_of(others.cbegin(), others.cend(), [&](const Claim& other) {
            return other.moving && same(Line{other.symbol, other.exchange, other.product, other.net, false}, c);
        });
        return v;
    }
    return v;
}

// ── From one reading to a decision ──────────────────────────────────────────
// A single short reading is not a fact: positions lists lag behind the order book by seconds
// (some brokers cache them for minutes), and a reading may fail.

/// The list is read this long after a fill at the earliest.
inline constexpr int64_t kBookSettleMs = 4000;
/// A position the order book confirmed may take this long to show up in the positions list.
inline constexpr int64_t kBookFirstSightMs = 5 * 60000;
/// Two short readings this far apart make a difference certain.
inline constexpr int64_t kBookConfirmMs = 5000;

/// What a deployment remembers between readings.
struct Watch {
    int64_t last_fill_ms = 0;   ///< last fill of the open position
    bool seen = false;          ///< the broker's list has shown the position since it was opened
    int64_t first_short_ms = 0; ///< first of the short readings in a row; 0 = none

    /// An entry filled: the position is new to the list.
    void opened(int64_t now_ms) { *this = Watch{now_ms, false, 0}; }
    /// Part of the position was closed: what is left was already on the list.
    void reduced(int64_t now_ms) {
        last_fill_ms = now_ms;
        first_short_ms = 0;
    }
};

enum class Finding {
    Agrees,  ///< the broker holds what the deployment holds
    Unsure,  ///< nothing can be said yet: ask again
    Differs, ///< the broker holds less, certainly
};

inline Finding judge(Watch& watch, const Verdict& v, int64_t now_ms) {
    if (!v.readable)
        return Finding::Unsure;
    if (v.covered) {
        watch.seen = true;
        watch.first_short_ms = 0;
        return Finding::Agrees;
    }
    if (v.in_motion || v.read_ms < watch.last_fill_ms + kBookSettleMs)
        return Finding::Unsure;
    if (!watch.seen && now_ms - watch.last_fill_ms < kBookFirstSightMs)
        return Finding::Unsure;
    if (watch.first_short_ms <= 0) {
        watch.first_short_ms = now_ms;
        return Finding::Unsure;
    }
    return now_ms - watch.first_short_ms >= kBookConfirmMs ? Finding::Differs : Finding::Unsure;
}

/// May an exit for the whole position go out on this reading? Only when it cannot open the
/// opposite position: the list shows enough, or it has not caught up yet with an entry the
/// broker's own order book confirmed a moment ago.
inline bool exit_allowed(const Watch& watch, const Verdict& v, int64_t now_ms) {
    if (!v.readable)
        return false;
    if (v.covered)
        return true;
    return !watch.seen && watch.last_fill_ms > 0 && now_ms - watch.last_fill_ms < kBookFirstSightMs;
}

} // namespace fincept::algo::book
