#pragma once
// MarketFigures — the figures the Prediction Markets tab derives from a book or an event. Pure, Qt Core only;
// covered by tests/tst_prediction_figures.cpp.

#include "services/prediction/PredictionTypes.h"

#include <QString>
#include <QVector>

#include <algorithm>
#include <functional>
#include <numeric>
#include <optional>

namespace fincept::services::prediction {

/// What is on offer from the best price up to and including each of the first `count` levels.
inline QVector<double> running_totals(const QVector<OrderLevel>& best_first, int count) {
    QVector<double> out;
    double total = 0;
    for (int i = 0; i < count && i < best_first.size(); ++i) {
        total += best_first[i].size;
        out.append(total);
    }
    return out;
}

struct BookQuote {
    double midpoint = 0;
    double spread = 0;
};

/// Nothing while one side has no order: a middle of one price would be made up.
inline std::optional<BookQuote> book_quote(const PredictionOrderBook& book) {
    if (book.bids.isEmpty() || book.asks.isEmpty())
        return std::nullopt;
    const double bid = book.bids.first().price, ask = book.asks.first().price;
    if (!(bid > 0) || !(ask >= bid))
        return std::nullopt;
    return BookQuote{(bid + ask) / 2, ask - bid};
}

/// One of an event's questions in a word or two ("Donald Trump", "Above 4.5%"): what the exchange calls it, else
/// the whole question.
inline QString market_label(const PredictionMarket& market) {
    for (const char* key : {"group_title", "yes_sub_title"})
        if (const QString text = market.extras.value(QLatin1String(key)).toString().trimmed(); !text.isEmpty())
            return text;
    return market.question;
}

/// An event's questions, the most likely first (as indices into event.markets); those still open before those that
/// are over. `probability` = the chance shown for a market's first outcome.
inline QVector<int> likeliest_markets(const PredictionEvent& event,
                                      const std::function<double(const PredictionMarket&)>& probability) {
    QVector<int> order(event.markets.size());
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
        const PredictionMarket &x = event.markets[a], &y = event.markets[b];
        return x.closed != y.closed ? y.closed : probability(x) > probability(y);
    });
    return order;
}

} // namespace fincept::services::prediction
