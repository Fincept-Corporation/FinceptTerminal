// CurrencyStrength: which way a quote counts, and the mean of a row of the cross matrix.

#include "services/markets/CurrencyStrength.h"

#include <QtTest>

#include <cmath>

using namespace fincept::services;

#define NEAR(actual, expected, eps)                                                                                    \
    QVERIFY2(std::abs(double(actual) - double(expected)) <= (eps),                                                     \
             qPrintable(QStringLiteral("%1 != %2").arg(double(actual), 0, 'g', 15).arg(double(expected), 0, 'g', 15)))

namespace {
QVector<QPair<QString, double>> five() {
    const auto move = [](const char* code, const char* leg, double pct) {
        return qMakePair(QString::fromLatin1(code),
                         move_against_usd(QString::fromLatin1(code), QString::fromLatin1(leg), pct));
    };
    return {{QStringLiteral("USD"), 0.0},
            move("EUR", "EURUSD=X", 0.5),
            move("JPY", "USDJPY=X", 0.8),
            move("GBP", "GBPUSD=X", -0.3),
            move("CHF", "CHF=X", -0.25)};
}
} // namespace

class TstCurrencyStrength : public QObject {
    Q_OBJECT
  private slots:
    void which_way_a_quote_counts() {
        const auto move = [](const char* code, const char* leg, double pct) {
            return move_against_usd(QString::fromLatin1(code), QString::fromLatin1(leg), pct);
        };
        QCOMPARE(move("EUR", "EURUSD=X", 1), 0.01);            // more dollars for a euro
        NEAR(move("JPY", "USDJPY=X", 1), 1 / 1.01 - 1, 1e-15); // more yen for a dollar
        NEAR(move("INR", "INR=X", 1), 1 / 1.01 - 1, 1e-15);    // the same, in the short form
        QCOMPARE(move("BTC", "BTC-USD", -5), -0.05);
        QVERIFY(std::isnan(move("EUR", "EURUSD=X", qQNaN())));
        QVERIFY(std::isnan(move("JPY", "USDJPY=X", -100)));
        QVERIFY(std::isnan(move("XXX", "", 1)));
    }

    void strength_against_reference() {
        const CurrencyBoard b = currency_board(five());
        QCOMPARE(b.currencies.size(), 5);
        const QVector<QPair<QString, double>> expected{{QStringLiteral("EUR"), 0.713789305416},
                                                       {QStringLiteral("CHF"), 0.401852198074},
                                                       {QStringLiteral("USD"), 0.088347567578},
                                                       {QStringLiteral("GBP"), -0.286917475124},
                                                       {QStringLiteral("JPY"), -0.904417095656}};
        for (int i = 0; i < expected.size(); ++i) {
            QCOMPARE(b.currencies.at(i).code, expected.at(i).first);
            NEAR(b.currencies.at(i).percent, expected.at(i).second, 1e-11);
        }
        NEAR(b.widest, 1.304, 1e-11); // the euro against the yen
        QVERIFY(b.missing.isEmpty());
    }

    void missing_and_few() {
        QVector<QPair<QString, double>> moves = five();
        moves.append({QStringLiteral("CNY"), qQNaN()});
        CurrencyBoard b = currency_board(moves);
        QCOMPARE(b.missing, QStringList{QStringLiteral("CNY")});
        QCOMPARE(b.currencies.size(), 5);
        b = currency_board(moves.first(2));
        QVERIFY(b.currencies.isEmpty() && std::isnan(b.widest));
        QVERIFY(currency_board({}).currencies.isEmpty());
        // Nothing moved: everybody is as strong as everybody else.
        b = currency_board({{QStringLiteral("USD"), 0}, {QStringLiteral("EUR"), 0}, {QStringLiteral("JPY"), 0}});
        QCOMPARE(b.currencies.first().percent, 0.0);
        QCOMPARE(b.widest, 0.0);
    }
};

QTEST_APPLESS_MAIN(TstCurrencyStrength)
#include "tst_currency_strength.moc"
