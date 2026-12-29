// Figures derived from a prediction market's book and from an event's questions (services/prediction/MarketFigures.h).

#include "services/prediction/MarketFigures.h"

#include <QTest>

using namespace fincept::services::prediction;

namespace {

PredictionMarket market(const QString& label, double yes, bool closed = false) {
    PredictionMarket m;
    m.question = "Will " + label + " win?";
    m.outcomes = {{"Yes", label + ":yes", yes}, {"No", label + ":no", 1 - yes}};
    m.closed = closed;
    return m;
}

double yes_price(const PredictionMarket& m) {
    return m.outcomes.first().price;
}

} // namespace

class TstPredictionFigures : public QObject {
    Q_OBJECT
  private slots:
    void totals_count_from_the_best_price();
    void middle_of_a_book();
    void a_question_in_short();
    void the_likeliest_question_first();
};

void TstPredictionFigures::totals_count_from_the_best_price() {
    // 100 at the best ask, 50 behind it, 200 at the end: buying the best one takes 100, not 350.
    const QVector<OrderLevel> asks{{0.52, 100}, {0.53, 50}, {0.60, 200}};
    QCOMPARE(running_totals(asks, 3), (QVector<double>{100, 150, 350}));
    QCOMPARE(running_totals(asks, 2), (QVector<double>{100, 150}));
    QCOMPARE(running_totals(asks, 9).size(), 3);
    QVERIFY(running_totals({}, 3).isEmpty());
    QVERIFY(running_totals(asks, 0).isEmpty());
}

void TstPredictionFigures::middle_of_a_book() {
    PredictionOrderBook book;
    QVERIFY(!book_quote(book));
    book.bids = {{0.50, 10}, {0.49, 10}};
    QVERIFY(!book_quote(book)); // nobody sells
    book.asks = {{0.53, 10}};
    const auto quote = book_quote(book);
    QVERIFY(quote.has_value());
    QCOMPARE(quote->midpoint, 0.515);
    QVERIFY(qAbs(quote->spread - 0.03) < 1e-12);
    book.asks = {{0.48, 10}}; // crossed: not one moment's book
    QVERIFY(!book_quote(book));
}

void TstPredictionFigures::a_question_in_short() {
    PredictionMarket m = market("Anna", 0.4);
    QCOMPARE(market_label(m), QString("Will Anna win?"));
    m.extras["yes_sub_title"] = "Above 4.5%"; // Kalshi
    QCOMPARE(market_label(m), QString("Above 4.5%"));
    m.extras["group_title"] = " Anna "; // Polymarket
    QCOMPARE(market_label(m), QString("Anna"));
}

void TstPredictionFigures::the_likeliest_question_first() {
    PredictionEvent event;
    QVERIFY(likeliest_markets(event, yes_price).isEmpty());
    event.markets = {market("a", 0.03), market("b", 0.60), market("over", 0.99, true), market("c", 0.30)};
    QCOMPARE(likeliest_markets(event, yes_price), (QVector<int>{1, 3, 0, 2}));
}

QTEST_GUILESS_MAIN(TstPredictionFigures)
#include "tst_prediction_figures.moc"
