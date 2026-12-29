// tst_quant_result_logic.cpp
//
// Quant Lab results in words (screens/ai_quant_lab/QuantResultLogic.h): a put is in the money below
// its strike, and a lead that luck explains is not called an edge.

#include "screens/ai_quant_lab/QuantResultLogic.h"

#include <QJsonObject>
#include <QObject>
#include <QTest>

#include <limits>

using namespace fincept::screens::quant_logic;

namespace {
QJsonObject verdict(const QJsonValue& p, bool better, int horizon = 5, int tried = 1, int rows = 250) {
    return {{"better", better},
            {"p_value", p},
            {"level", 0.05},
            {"rows", rows},
            {"horizon", horizon},
            {"tried", tried},
            {"rows_needed", 10 * horizon}};
}
} // namespace

class TstQuantResultLogic : public QObject {
    Q_OBJECT

  private slots:
    void in_or_out_of_the_money_data() {
        QTest::addColumn<double>("spot");
        QTest::addColumn<int>("call");
        QTest::addColumn<int>("put");
        const int in = int(Moneyness::In), at = int(Moneyness::At), out = int(Moneyness::Out);
        QTest::newRow("far below the strike") << 80.0 << out << in;
        QTest::newRow("just below") << 97.9 << out << in;
        QTest::newRow("2% below") << 98.0 << at << at;
        QTest::newRow("at the strike") << 100.0 << at << at;
        QTest::newRow("2% above") << 102.0 << at << at;
        QTest::newRow("just above") << 102.1 << in << out;
        QTest::newRow("far above") << 130.0 << in << out;
    }
    void in_or_out_of_the_money() {
        QFETCH(double, spot);
        QFETCH(int, call);
        QFETCH(int, put);
        QCOMPARE(int(option_moneyness(false, spot, 100.0)), call);
        QCOMPARE(int(option_moneyness(true, spot, 100.0)), put);
        // The rule is about which side is worth something.
        if (call == int(Moneyness::In))
            QVERIFY(spot - 100.0 > 0);
        if (put == int(Moneyness::In))
            QVERIFY(100.0 - spot > 0);
    }
    void yearly_figures_from_a_few_days() {
        QVERIFY(scaled_up_note(5).contains(QStringLiteral("from 5 daily returns")));
        QVERIFY(!scaled_up_note(251).isEmpty());
        QCOMPARE(scaled_up_note(252), QString());
        QCOMPARE(scaled_up_note(0), QString()); // not said how many: nothing to say
    }

    void no_price_is_neither() {
        QCOMPARE(option_moneyness(true, 0.0, 100.0), Moneyness::At);
        QCOMPARE(option_moneyness(false, 100.0, 0.0), Moneyness::At);
        QCOMPARE(option_moneyness(true, std::numeric_limits<double>::quiet_NaN(), 100.0), Moneyness::At);
    }

    void a_lead_is_real_only_beyond_chance() {
        QCOMPARE(lead_of(verdict(0.01, true), 0.57, 0.52), Lead::Real);
        QCOMPARE(lead_of(verdict(0.27, false), 0.57, 0.52), Lead::Chance);
        QCOMPARE(lead_of(verdict(0.80, false), 0.50, 0.52), Lead::None);
        QCOMPARE(lead_of(verdict(0.50, false), 0.52, 0.52), Lead::None);
        QCOMPARE(lead_of(verdict(QJsonValue(), false), 0.57, 0.52), Lead::TooShort);
        QCOMPARE(lead_of({}, 0.57, 0.52), Lead::TooShort); // without a test nothing is proven
        QCOMPARE(lead_of(verdict(0.01, true), QJsonValue(), 0.52), Lead::None);
        QCOMPARE(lead_of(verdict(0.01, true), 0.57, QJsonValue()), Lead::None);
    }

    void in_words() {
        const QString real = QStringLiteral("BEATS BASELINE"), none = QStringLiteral("NO EDGE");
        QCOMPARE(lead_text(Lead::Real, real, none), real);
        QCOMPARE(lead_text(Lead::None, real, none), none);
        QVERIFY(lead_text(Lead::Chance, real, none) != real && lead_text(Lead::TooShort, real, none) != real);

        QCOMPARE(lead_reason(Lead::Chance, verdict(0.27, false)),
                 QStringLiteral("Luck alone would give a lead this large in 27% of cases. It counts as real below 5%. "
                                "It also allows for the overlap of the 5-day returns."));
        QCOMPARE(lead_reason(Lead::Real, verdict(0.0123, true, 1, 4)),
                 QStringLiteral("Luck alone would give a lead this large in 1.2% of cases. It counts as real below 5%. "
                                "This allows for having picked the best of 4 models."));
        QVERIFY(lead_reason(Lead::Real, verdict(1e-9, true)).contains(QStringLiteral("in < 0.1% of")));
        QCOMPARE(lead_reason(Lead::TooShort, verdict(QJsonValue(), false, 20, 1, 120)),
                 QStringLiteral("Too few hold-out days to tell skill from luck: 120, at least 200 are needed for "
                                "returns over 20 day(s)."));
        QCOMPARE(lead_reason(Lead::None, verdict(0.9, false)), QString());
    }
};

QTEST_APPLESS_MAIN(TstQuantResultLogic)
#include "tst_quant_result_logic.moc"
