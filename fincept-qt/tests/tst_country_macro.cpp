// CountryMacro: reading the answers of scripts/country_macro.py.
#include "services/economics/CountryMacro.h"

#include <QJsonDocument>
#include <QtTest>

using namespace fincept::services::country_macro;

class TstCountryMacro : public QObject {
    Q_OBJECT
  private slots:
    void snapshot();
    void curve();
};

static QJsonObject tcm_json(const char* text) {
    return QJsonDocument::fromJson(text).object();
}

void TstCountryMacro::snapshot() {
    const Snapshot s = read_snapshot(tcm_json(R"({"ok":true,"country":"ID","indicators":[
        {"id":"policy_rate","name":"BI-Rate","value":6.25,"unit":"%","period":"2026-12-21","previous":6.0,
         "previous_period":"2026-11-19","frequency":"D","source":"BIS","history":[["2026-11-19",6.25],["2025-01-15",5.75]]},
        {"id":"cpi_yoy","value":null,"period":"2026-11-30"},
        {"id":"gdp_yoy","value":5.1,"period":"soon"}],
        "missing":[{"id":"gov10y","reason":"No free official source"}]})"));
    QCOMPARE(s.country, QStringLiteral("ID"));
    QCOMPARE(s.indicators.size(), 1); // no value or no date: not shown
    const Indicator* rate = s.find(QStringLiteral("policy_rate"));
    QVERIFY(rate);
    QCOMPARE(rate->value, 6.25);
    QCOMPARE(rate->previous.value_or(0), 6.0);
    QCOMPARE(rate->history.first().first, QDate(2025, 1, 15));
    QVERIFY(!s.find(QStringLiteral("cpi_yoy")));
    QCOMPARE(s.missing.value(QStringLiteral("gov10y")), QStringLiteral("No free official source"));
    for (const QString& id : indicator_ids())
        QVERIFY(indicator_title(id) != id);
}

void TstCountryMacro::curve() {
    const Curve c = read_curve(tcm_json(R"({"ok":true,"country":"DE","date":"2026-12-28","source":"Bundesbank",
        "points":[{"years":10,"rate":2.7},{"years":0.25,"rate":2.1},{"years":2,"rate":null}],
        "month_ago":{"date":"2026-11-27","points":[{"years":10,"rate":2.6}]}})"));
    QCOMPARE(c.now.size(), 2);
    QCOMPARE(c.now.first().x(), 0.25);
    QCOMPARE(c.at(10).value_or(0), 2.7);
    QVERIFY(!c.at(2));
    QCOMPARE(c.month_ago.size(), 1);
    QVERIFY(c.year_ago.isEmpty());
    const Curve none = read_curve(tcm_json(R"({"ok":false,"status":"not_available","message":"No free curve for Turkey."})"));
    QVERIFY(none.now.isEmpty());
    QCOMPARE(none.problem, QStringLiteral("No free curve for Turkey."));
}

QTEST_GUILESS_MAIN(TstCountryMacro)
#include "tst_country_macro.moc"
