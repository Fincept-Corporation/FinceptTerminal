#include "services/trade_journal/JournalKeys.h"

#include "trading/charges/ContractName.h"

#include <QHash>
#include <QLocale>
#include <QMultiHash>
#include <QSet>

#include <algorithm>
#include <cstdlib>
#include <utility>

namespace fincept::services::journal {

namespace {

constexpr qint64 kJkSameTimeMs = 2'000; // sources round the seconds differently
constexpr qint64 kJkMinuteMs = 60'000;
constexpr qint64 kJkDayMs = 86'400'000;
constexpr qint64 kJkSameOrderMs = 7 * kJkDayMs; // brokers do not use an order number again so soon

QString jk_number(double value) {
    return QString::number(value, 'g', QLocale::FloatingPointShortest);
}

QString jk_side(const Fill& fill) {
    return fill.buy ? QStringLiteral("B") : QStringLiteral("S");
}

QString jk_day(const Fill& fill) {
    return day_of(fill).toString(QStringLiteral("yyyyMMdd"));
}

/// The instrument, however a broker's file spells it: contracts by what they are on.
QString jk_instrument(const Fill& fill) {
    if (const auto contract = trading::contract_parts(fill.symbol))
        return contract->underlying + QLatin1Char('/') + QString::number(int(contract->kind));
    QString symbol = fill.symbol.trimmed().toUpper();
    if (symbol.endsWith(QLatin1String("-EQ")))
        symbol.chop(3);
    return symbol;
}

QString jk_content(const Fill& fill) {
    return QStringLiteral("%1|%2|%3|%4|%5")
        .arg(jk_day(fill), jk_side(fill), jk_instrument(fill), jk_number(fill.quantity), jk_number(fill.price));
}

/// One execution of an order whatever its day; empty when the order or the time is not known.
QString jk_of_order(const Fill& fill) {
    if (fill.order_id.isEmpty() || !fill.time_known)
        return {};
    return QStringLiteral("%1|%2|%3|%4|%5|%6|%7")
        .arg(fill.order_id, fill.fill_id, jk_side(fill), fill.symbol, jk_number(fill.quantity), jk_number(fill.price))
        .arg(fill.time_ms % kJkDayMs / 1000);
}

bool jk_same_time(const Fill& a, const Fill& b) {
    if (!a.time_known || !b.time_known)
        return true;
    // A file may give the time to the minute.
    const bool minutes = a.time_ms % kJkMinuteMs == 0 || b.time_ms % kJkMinuteMs == 0;
    return minutes ? a.time_ms / kJkMinuteMs == b.time_ms / kJkMinuteMs
                   : std::llabs(a.time_ms - b.time_ms) <= kJkSameTimeMs;
}

/// Can two fills with different numbers be the same one? Not when one source numbered both.
bool jk_numbers_may_differ(const Fill& a, const Fill& b) {
    return a.fill_id.isEmpty() || b.fill_id.isEmpty() ||
           a.source.startsWith(kFromFile) != b.source.startsWith(kFromFile);
}

} // namespace

int assign_keys(QVector<Fill>& batch) {
    // Some list the newest first; what happened within one second then stands the wrong way round.
    if (batch.size() > 1 && batch.first().time_ms > batch.last().time_ms)
        std::reverse(batch.begin(), batch.end());
    std::stable_sort(batch.begin(), batch.end(), [](const Fill& a, const Fill& b) { return a.time_ms < b.time_ms; });
    QHash<QString, int> seen;
    QSet<QString> numbered;
    QVector<Fill> kept;
    kept.reserve(batch.size());
    for (Fill& fill : batch) {
        const QString time = fill.time_known ? QString::number(fill.time_ms / 1000) : QString();
        const QString content =
            QStringLiteral("%1|%2|%3|%4|%5")
                .arg(fill.symbol, fill.order_id, jk_number(fill.quantity), jk_number(fill.price), time);
        const QString what = fill.fill_id.isEmpty() ? content : fill.exchange + QLatin1Char('|') + fill.fill_id;
        const QString base = jk_day(fill) + jk_side(fill) + QLatin1Char('|') + what;
        if (!fill.fill_id.isEmpty()) {
            const QString whole = base + QLatin1Char('|') + content;
            if (numbered.contains(whole))
                continue;
            numbered.insert(whole);
        }
        const int nth = ++seen[base];
        fill.key = nth == 1 ? base : base + QLatin1Char('#') + QString::number(nth);
        kept.append(fill);
    }
    const int repeated = static_cast<int>(batch.size() - kept.size());
    batch = std::move(kept);
    return repeated;
}

NewFills fills_to_add(const QVector<Fill>& held, const QVector<Fill>& batch) {
    QHash<QString, int> by_key;
    by_key.reserve(held.size());
    for (int i = 0; i < held.size(); ++i)
        by_key.insert(held[i].key, i);

    NewFills out;
    QSet<int> matched; // of `held`: each stands for one fill only
    QVector<int> open; // of `batch`: not found by its key
    for (int i = 0; i < batch.size(); ++i) {
        if (const auto it = by_key.constFind(batch[i].key); it != by_key.cend() && !matched.contains(*it)) {
            matched.insert(*it);
            ++out.known;
        } else {
            open.append(i);
        }
    }
    if (open.isEmpty())
        return out;

    QMultiHash<QString, int> by_content;
    QHash<QString, qint64> by_order; // when
    for (int i = 0; i < held.size(); ++i) {
        if (!matched.contains(i))
            by_content.insert(jk_content(held[i]), i);
        if (const QString of_order = jk_of_order(held[i]); !of_order.isEmpty())
            by_order.insert(of_order, held[i].time_ms);
    }
    for (const int i : std::as_const(open)) {
        const Fill& fill = batch[i];
        if (const auto it = by_order.constFind(jk_of_order(fill)); it != by_order.cend()) {
            const qint64 apart = std::llabs(fill.time_ms - *it);
            if (apart > kJkDayMs / 2 && apart <= kJkSameOrderMs) { // on the same day it is another one
                ++out.known;
                continue;
            }
        }
        const QString content = jk_content(fill);
        int same = -1;
        for (auto it = by_content.constFind(content); it != by_content.cend() && it.key() == content; ++it) {
            const Fill& other = held[it.value()];
            if (jk_numbers_may_differ(fill, other) && jk_same_time(fill, other) && (same < 0 || it.value() < same))
                same = it.value();
        }
        if (same < 0) {
            out.fresh.append(fill);
            continue;
        }
        by_content.remove(content, same);
        ++out.known;
    }
    return out;
}

} // namespace fincept::services::journal
