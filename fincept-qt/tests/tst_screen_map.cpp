// ScreenMap: what a screen asks for, the edges of the map, places among the results. The expected figures
// were computed from the same rows with numpy and scipy.

#include "insights_lists_sample.h"
#include "services/screener/ScreenMap.h"

#include <QtTest>

#include <cmath>

using namespace fincept::services;
using namespace fincept::services::screen_map;

#define NEAR(actual, expected, eps)                                                                                    \
    QVERIFY2(std::abs(double(actual) - double(expected)) <= (eps),                                                     \
             qPrintable(QStringLiteral("%1 != %2").arg(double(actual), 0, 'g', 15).arg(double(expected), 0, 'g', 15)))

namespace {

/// Forty companies with a P/E, a growth rate tied to it, a PEG and a market value. One reports no P/E, one
/// grows by 900 percent, two are in yen.
QVector<ScreenerRow> forty() {
    lists_sample::Lcg g(2024);
    QVector<ScreenerRow> out;
    for (int i = 0; i < 40; ++i) {
        const double a = g.uniform();
        const double b = g.uniform();
        const double c = g.uniform();
        const double d = g.uniform();
        ScreenerRow r;
        r.symbol = QStringLiteral("S%1").arg(i, 2, 10, QLatin1Char('0'));
        r.sector = i % 3 == 0 ? QStringLiteral("Technology") : i % 3 == 1 ? QStringLiteral("Energy") : QString();
        r.pe = 5 + 15 * a;
        r.fields.insert(QStringLiteral("eps_growth"), 25 + 60 * (0.5 * a + 0.5 * b));
        r.fields.insert(QStringLiteral("peg"), 0.2 + 0.8 * c);
        r.market_cap = 1e9 * std::pow(10, 3 * d);
        r.market_cap_currency = r.financial_currency = r.currency = QStringLiteral("USD");
        out.append(r);
    }
    out[3].pe = ScreenerRow::kMissing;
    out[5].fields.insert(QStringLiteral("eps_growth"), 900.0);
    out[7].market_cap_currency = out[9].market_cap_currency = QStringLiteral("JPY");
    out[7].market_cap = 4e13;
    out[9].market_cap = 2e12;
    return out;
}

ScreenerColumn column(const char* id, const char* label, const char* unit, const char* field = nullptr) {
    ScreenerColumn c;
    c.id = QString::fromLatin1(id);
    c.field = field ? QString::fromLatin1(field) : c.id;
    c.label = QString::fromLatin1(label);
    c.unit = QString::fromLatin1(unit);
    return c;
}

QVector<ScreenerColumn> columns() {
    return {column("eps_growth", "EPS Growth % (TTM YoY)", "pct"), column("peg", "PEG (5Y)", "ratio"),
            column("change_pct_screen", "Change % @ screen", "pct", "change_pct")};
}

QVector<Metric> base() {
    QVector<Metric> out;
    for (const auto& [id, unit] :
         {std::pair{"change_pct", "pct"}, std::pair{"market_cap", "mcap"}, std::pair{"pe", "ratio"}}) {
        Metric m;
        m.id = QString::fromLatin1(id);
        m.label = QStringLiteral("the ") + m.id; // translated on screen, so not what the criteria say
        m.unit = QString::fromLatin1(unit);
        out.append(m);
    }
    return out;
}

const QString kCriteria = QStringLiteral("region = us AND Market Cap >= 2B AND EPS Growth % (TTM YoY) >= 25 AND "
                                         "P/E (TTM) 0 to 20 AND PEG (5Y) < 1");

QVector<Metric> metrics(const QVector<ScreenerRow>& rows) {
    return metrics_of(rows, base(), columns(), kCriteria);
}

const Metric& metric(const QVector<Metric>& all, const char* id) {
    for (const Metric& m : all) {
        if (m.id == QLatin1String(id))
            return m;
    }
    static const Metric kNoMetric;
    return kNoMetric;
}

} // namespace

class TstScreenMap : public QObject {
    Q_OBJECT
  private slots:
    void criteria_first_and_what_they_ask() {
        const QVector<Metric> all = metrics(forty());
        QStringList ids;
        for (const Metric& m : all)
            ids << m.id;
        // Nobody has a change today, and its snapshot at the time of the screen is no metric of its own.
        QCOMPARE(ids, (QStringList{QStringLiteral("market_cap"), QStringLiteral("eps_growth"), QStringLiteral("pe"),
                                   QStringLiteral("peg")}));
        QCOMPARE(metric(all, "eps_growth").wanted, 1);
        QCOMPARE(metric(all, "eps_growth").criterion, QStringLiteral(">= 25"));
        QCOMPARE(metric(all, "pe").wanted, -1); // 0 to 20: low, but positive
        QCOMPARE(metric(all, "peg").criterion, QStringLiteral("< 1"));
        QCOMPARE(metric(all, "market_cap").wanted, 1);
        QVERIFY(!metric(all, "market_cap").judges()); // a floor for size is no opinion
        QVERIFY(metric(all, "pe").judges());
    }

    void criteria_that_say_no_direction() {
        const QVector<ScreenerRow> rows = forty();
        const auto wanted = [&rows](const QString& text) {
            return metric(metrics_of(rows, base(), columns(), text), "peg").wanted;
        };
        QCOMPARE(wanted(QStringLiteral("PEG (5Y) 0.5 to 1")), 0);
        QCOMPARE(wanted(QStringLiteral("PEG (5Y) <= 1")), -1);
        QCOMPARE(wanted(QStringLiteral("(PEG (5Y) < 1 OR PEG (5Y) > 3)")), 0); // an alternative is not read
        QCOMPARE(wanted(QStringLiteral("NOT PEG (5Y) < 1")), 0);
        QCOMPARE(wanted(QString()), 0);
        // The longest label wins: "Change %" is not "Change".
        QVector<Metric> two = base();
        Metric change;
        change.id = QStringLiteral("change");
        change.unit = QStringLiteral("price");
        two.prepend(change);
        QVector<ScreenerRow> moving = rows;
        for (ScreenerRow& r : moving)
            r.change = r.change_pct = 1;
        const QVector<Metric> all = metrics_of(moving, two, {}, QStringLiteral("Change % > 3"));
        QCOMPARE(metric(all, "change_pct").wanted, 1);
        QCOMPARE(metric(all, "change").wanted, 0);
    }

    void an_axis_against_reference() {
        const QVector<ScreenerRow> rows = forty();
        const QVector<Metric> all = metrics(rows);
        const Axis pe = axis_of(rows, metric(all, "pe"));
        QCOMPARE(pe.shown, 39);
        QCOMPARE(pe.missing, 1);
        QCOMPARE(pe.beyond(), 0);
        QVERIFY(!pe.log && pe.currency.isEmpty());
        NEAR(pe.median, 12.043824677821249, 1e-12);
        NEAR(pe.lo, 5.044711034279317, 1e-12); // nothing is far out: the ends are those of the rows
        NEAR(pe.hi, 18.03469533799216, 1e-12);
        QVERIFY(std::isnan(pe.place(rows.at(3))));

        const Axis growth = axis_of(rows, metric(all, "eps_growth"));
        NEAR(growth.median, 56.83388881850988, 1e-12);
        NEAR(growth.hi, 129.86410919111222, 1e-9);
        QCOMPARE(growth.above, 1);
        QCOMPARE(growth.below, 0);
        const double edge = growth.place(rows.at(5)); // 900 percent
        QCOMPARE(edge, growth.hi);
        QCOMPARE(growth.edge(edge), 1);
        QCOMPARE(growth.edge(growth.place(rows.at(6))), 0);
        QCOMPARE(growth.edge(growth.lo), 0); // the smallest figure is where it belongs
    }

    void money_stays_in_one_currency() {
        const QVector<ScreenerRow> rows = forty();
        const Axis cap = axis_of(rows, metric(metrics(rows), "market_cap"));
        QCOMPARE(cap.currency, QStringLiteral("USD"));
        QCOMPARE(cap.shown, 38);
        QCOMPARE(cap.foreign, 2);
        QVERIFY(std::isnan(cap.place(rows.at(7))));
        QVERIFY(cap.log);
        NEAR(cap.median, 29705284795.70179, 1);
        NEAR(cap.figure(cap.place(rows.at(12))), 934397938345.03, 1);
        // The yen companies are ranked among themselves: two are too few.
        const QVector<Standing> s = standings(rows, metrics(rows), QStringLiteral("S07"));
        QCOMPARE(s.first().metric.id, QStringLiteral("market_cap"));
        QCOMPARE(s.first().among, 2);
        QVERIFY(std::isnan(s.first().rank));
        QCOMPARE(s.first().value, 4e13);
    }

    void standing_against_reference() {
        const QVector<ScreenerRow> rows = forty();
        const QVector<Standing> s = standings(rows, metrics(rows), QStringLiteral("S12"));
        QCOMPARE(s.size(), 4);
        NEAR(s.at(0).rank, 98.6842105263158, 1e-9);  // market cap, more is asked for
        NEAR(s.at(1).rank, 3.75, 1e-9);              // growth
        NEAR(s.at(2).rank, 91.02564102564102, 1e-9); // P/E, less is asked for: turned round
        NEAR(s.at(3).rank, 26.25, 1e-9);             // PEG
        NEAR(s.at(2).value, 7.517107098829001, 1e-12);
        NEAR(s.at(2).median, 12.043824677821249, 1e-12);
        QCOMPARE(s.at(2).among, 39);
        QVERIFY(standings(rows, metrics(rows), QStringLiteral("NONE")).isEmpty());
        QVERIFY(std::isnan(standings(rows, metrics(rows), QStringLiteral("S03")).at(2).rank)); // reports no P/E
    }

    void overall_against_reference() {
        const QVector<ScreenerRow> rows = forty();
        const OverallList o = overall(rows, metrics(rows));
        QCOMPARE(o.criteria, 3); // not the market value
        QCOMPARE(o.incomplete, 1);
        QCOMPARE(o.rows.size(), 39);
        QCOMPARE(o.rows.at(0).symbol, QStringLiteral("S20"));
        NEAR(o.rows.at(0).average, 77.58547008547008, 1e-9);
        NEAR(o.rows.at(0).worst, 60.256410256410255, 1e-9);
        NEAR(o.rows.at(0).best, 93.75, 1e-9);
        QCOMPARE(o.rows.at(0).weakest, QStringLiteral("the pe"));
        QCOMPARE(o.rows.at(1).symbol, QStringLiteral("S13"));
        QCOMPARE(o.rows.at(2).weakest, QStringLiteral("EPS Growth % (TTM YoY)"));
        // One criterion is no "all criteria".
        QVERIFY(overall(rows, metrics_of(rows, base(), columns(), QStringLiteral("PEG (5Y) < 1"))).rows.isEmpty());
    }

    void metrics_that_rise_together() {
        const QVector<ScreenerRow> rows = forty();
        const QVector<Metric> all = metrics(rows);
        int pairs = 0;
        NEAR(rank_correlation(rows, metric(all, "pe"), metric(all, "eps_growth"), &pairs), 0.6512145748987854, 1e-9);
        QCOMPARE(pairs, 39);
        NEAR(rank_correlation(rows, metric(all, "peg"), metric(all, "market_cap")), -0.14957872852609697, 1e-9);
        QVERIFY(std::isnan(rank_correlation(rows.first(19), metric(all, "peg"), metric(all, "eps_growth"))));
    }

    void sectors_are_counted() {
        const auto s = sectors_of(forty());
        QCOMPARE(s.size(), 2);
        QCOMPARE(s.first(), qMakePair(QStringLiteral("Technology"), 14));
        QCOMPARE(s.last(), qMakePair(QStringLiteral("Energy"), 13));
    }

    void little_and_odd() {
        QVERIFY(metrics_of({}, base(), columns(), kCriteria).isEmpty());
        QVERIFY(sectors_of({}).isEmpty());
        const Axis none = axis_of({}, Metric{});
        QCOMPARE(none.shown, 0);
        QVERIFY(std::isnan(none.place(ScreenerRow{})));
        QVERIFY(std::isnan(rank_correlation({}, Metric{}, Metric{})));
        // Nine rows have no median; all of them can still be drawn.
        QVector<ScreenerRow> nine = forty().mid(20, 9);
        Metric pe;
        pe.id = QStringLiteral("pe");
        pe.unit = QStringLiteral("ratio");
        Axis a = axis_of(nine, pe);
        QCOMPARE(a.shown, 9);
        QVERIFY(std::isnan(a.median) && std::isfinite(a.place(nine.first())));
        // All the same figure: no spread, no edge, everybody in the middle.
        QVector<ScreenerRow> same = forty();
        for (ScreenerRow& r : same)
            r.pe = 12;
        same[0].pe = -1e12;
        a = axis_of(same, pe);
        QCOMPARE(a.median, 12.0);
        QCOMPARE(a.lo, -1e12); // three quarters alike: nothing says what far out would be
        QCOMPARE(a.beyond(), 0);
        same[0].pe = 12;
        QCOMPARE(standings(same, {pe}, QStringLiteral("S05")).first().rank, 50.0);
        // A price that is not known is not zero.
        same[1].pe = qInf();
        QCOMPARE(axis_of(same, pe).missing, 1);
    }
};

QTEST_APPLESS_MAIN(TstScreenMap)
#include "tst_screen_map.moc"
