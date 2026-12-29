// RSI and on-balance volume of the workflow's Technical Indicators node (src/services/equity/TechnicalIndicators),
// against values worked out from their definitions.

#include "services/equity/TechnicalIndicators.h"

#include <QTest>

#include <cmath>

using namespace fincept::services::equity::technicals;

namespace {

QJsonArray bars(const QVector<double>& closes, const QVector<double>& volumes = {}) {
    QJsonArray out;
    for (int i = 0; i < closes.size(); ++i)
        out.append(QJsonObject{{"open", closes[i]}, {"high", closes[i] + 1}, {"low", closes[i] - 1},
                               {"close", closes[i]}, {"volume", volumes.value(i, 1000)}});
    return out;
}

double latest(const QJsonArray& rows, const QString& name, int period) {
    const auto r = compute_single(rows, name, period);
    return r.ok ? r.output.value("value").toDouble(std::nan("")) : std::nan("");
}

} // namespace

class TstTechnicalIndicators : public QObject {
    Q_OBJECT

  private slots:
    void rsi_starts_from_the_mean_of_the_first_moves() {
        // Period 3. Moves +2, -1, +2 | -3, +1. Gains 4/3, losses 1/3 -> 80.
        QVERIFY(std::abs(latest(bars({10, 12, 11, 13}), "RSI", 3) - 80.0) < 1e-9);
        // Then (4/3 x 2 + 0) / 3 = 8/9 and (1/3 x 2 + 3) / 3 = 11/9 -> 800/19.
        QVERIFY(std::abs(latest(bars({10, 12, 11, 13, 10}), "RSI", 3) - 800.0 / 19.0) < 1e-9);
        // Then (8/9 x 2 + 1) / 3 = 25/27 and 22/27 -> 2500/47.
        QVERIFY(std::abs(latest(bars({10, 12, 11, 13, 10, 11}), "RSI", 3) - 2500.0 / 47.0) < 1e-9);
        QVERIFY(!compute_single(bars({10, 12, 11}), "RSI", 3).ok); // three closes are two moves
    }

    void an_unchanged_close_is_no_buying() {
        // 0 + 1200 + 0 - 1100 + 0 + 1500.
        const QJsonArray rows = bars({100, 101, 101, 100, 100, 102}, {1000, 1200, 900, 1100, 800, 1500});
        QCOMPARE(latest(rows, "OBV", 14), 1600.0);
    }
};

QTEST_APPLESS_MAIN(TstTechnicalIndicators)
#include "tst_technical_indicators.moc"
