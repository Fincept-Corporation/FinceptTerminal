#pragma once
// What a broker's order book says about an order of a deployment. An exchange takes only so much in
// one order (its quantity freeze), so one order of a strategy can be several orders there. For the
// deployment it stays one: one reference, one fill.
//
// Pure rules, header-only, Qt Core only: tests/tst_algo_broker_fill.cpp. AlgoEngine.cpp sends the
// orders and reads the book.

#include <QString>
#include <QStringList>
#include <QVector>

namespace fincept::algo {

/// The broker's numbers of the orders behind one order of a deployment, as the one reference that is
/// kept with it.
inline QString order_reference(const QStringList& ids) {
    return ids.join(QLatin1Char(','));
}

inline QStringList orders_of_reference(const QString& reference) {
    QStringList ids;
    for (const QString& id : reference.split(QLatin1Char(',')))
        if (!id.trimmed().isEmpty())
            ids << id.trimmed();
    return ids;
}

enum class FillOutcome {
    Filled,
    Dead,        ///< it will not fill any further; `filled_qty` may still be more than nothing
    Unconfirmed, ///< not known (yet)
};

struct FillCheck {
    FillOutcome outcome = FillOutcome::Unconfirmed;
    double filled_qty = 0;
    double avg_price = 0; // 0 = not reported
    double ordered_qty = 0;
    QString detail = QStringLiteral("no status reported by the broker yet");
};

/// The orders behind one order of a deployment as one: filled when all of them are, over when all are
/// over, and not known as long as one of them is not.
inline FillCheck combined_fill(const QVector<FillCheck>& parts) {
    if (parts.isEmpty())
        return {};
    if (parts.size() == 1)
        return parts.first();
    FillCheck all;
    all.outcome = FillOutcome::Filled;
    double priced = 0;
    double value = 0;
    QStringList open; // what is said about those that are not filled
    for (const FillCheck& part : parts) {
        all.filled_qty += part.filled_qty;
        all.ordered_qty += part.ordered_qty;
        if (part.filled_qty > 0 && part.avg_price > 0) {
            priced += part.filled_qty;
            value += part.filled_qty * part.avg_price;
        }
        if (part.outcome == FillOutcome::Filled)
            continue;
        if (all.outcome != FillOutcome::Unconfirmed)
            all.outcome = part.outcome;
        if (!open.contains(part.detail))
            open << part.detail;
    }
    all.avg_price = priced > 0 ? value / priced : 0;
    all.detail = open.isEmpty() ? parts.first().detail : open.join(QStringLiteral("; "));
    return all;
}

} // namespace fincept::algo
