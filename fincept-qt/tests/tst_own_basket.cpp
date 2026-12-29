// tst_own_basket.cpp
//
// A portfolio as one series for the Quant Lab (services/ai_quant_lab/OwnBasket.h).

#include "services/ai_quant_lab/OwnBasket.h"

#include <QObject>
#include <QTest>

#include <cmath>
#include <limits>

using namespace fincept::services::quant;

namespace {
QStringList symbols(const QVector<BasketPart>& parts) {
    QStringList out;
    for (const BasketPart& p : parts)
        out << p.symbol;
    return out;
}
} // namespace

class TstOwnBasket : public QObject {
    Q_OBJECT

  private slots:
    void the_largest_parts() {
        const double nan = std::numeric_limits<double>::quiet_NaN();
        const QVector<BasketPart> all{{"a", 10}, {"B", 30}, {"A ", 25}, {"C", -32}, {"D", nan}, {"", 5}, {"E", 0}};
        const auto top = largest_parts(all, 10);
        QCOMPARE(symbols(top), QStringList({"A", "C", "B"})); // two lots of A are one part
        QCOMPARE(top[0].weight, 35.0);
        QCOMPARE(symbols(largest_parts(all, 2)), QStringList({"A", "C"}));
        QVERIFY(largest_parts({}, 5).isEmpty());
        QCOMPARE(weight_share({{"B", 30}}, top), 30.0 / 97.0);
        QCOMPARE(weight_share({}, {}), 0.0);
    }

    void by_hand() {
        // 60 % rises 10 % then falls 10 %, 40 % falls 5 % then stays: +4 % and −6 %.
        const auto index = basket_index({{100, 110, 99}, {20, 19, 19}}, {{"A", 60}, {"B", 40}});
        QCOMPARE(index.size(), 3);
        QVERIFY(std::abs(index[1] - 104.0) < 1e-9);
        QVERIFY(std::abs(index[2] - 104.0 * 0.94) < 1e-9);
        // Any unit of the weights gives the same.
        QVERIFY(std::abs(basket_index({{100, 110, 99}, {20, 19, 19}}, {{"A", 0.6}, {"B", 0.4}})[2] - index[2]) < 1e-9);
        // One part is that part.
        const auto one = basket_index({{50, 55}}, {{"A", 7}});
        QVERIFY(one.size() == 2 && one[0] == 100.0 && std::abs(one[1] - 110.0) < 1e-9);
    }

    void a_short_earns_when_it_falls() {
        // 150 % long, 50 % short: the short falls 10 %, the long stays.
        const auto index = basket_index({{10, 10}, {10, 9}}, {{"L", 150}, {"S", -50}});
        QVERIFY(std::abs(index[1] - 105.0) < 1e-9);
    }

    void what_cannot_be_one_series() {
        QVERIFY(basket_index({}, {}).isEmpty());
        QVERIFY(basket_index({{1, 2}}, {{"A", 1}, {"B", 1}}).isEmpty());
        QVERIFY(basket_index({{1, 2}, {1}}, {{"A", 1}, {"B", 1}}).isEmpty());
        QVERIFY(basket_index({{1, 0}}, {{"A", 1}}).isEmpty());
        QVERIFY(basket_index({{1, 2}, {1, 2}}, {{"A", 50}, {"B", -49}}).isEmpty()); // cancels out
        QVERIFY(basket_index({{1, 5}}, {{"A", 1}}).size() == 2);
    }

    void young_and_missing_parts() {
        const QVector<BasketPart> parts{{"BIG", 60}, {"MID", 33}, {"NEW", 4}, {"GONE", 3}};
        // The small young one and the one without prices go; the rest keeps the full year.
        auto kept = parts_with_history(parts, {{"BIG", 250}, {"MID", 250}, {"NEW", 40}});
        QCOMPARE(symbols(kept), QStringList({"BIG", "MID"}));
        QCOMPARE(left_out(parts, kept), QStringList({"NEW", "GONE"}));
        // A large young part stays: without it, it would be another portfolio.
        kept = parts_with_history(parts, {{"BIG", 250}, {"MID", 40}, {"NEW", 250}, {"GONE", 250}});
        QCOMPARE(symbols(kept), QStringList({"BIG", "MID", "NEW", "GONE"}));
        // Many small young ones: together too much to leave out.
        QVector<BasketPart> many{{"OLD", 70}};
        QHash<QString, int> days{{"OLD", 250}};
        for (int i = 0; i < 10; ++i) {
            many << BasketPart{QStringLiteral("N%1").arg(i), 3};
            days.insert(QStringLiteral("N%1").arg(i), 60);
        }
        QCOMPARE(parts_with_history(many, days).size(), 11);
        QVERIFY(parts_with_history(parts, {}).isEmpty());
    }
};

QTEST_APPLESS_MAIN(TstOwnBasket)
#include "tst_own_basket.moc"
