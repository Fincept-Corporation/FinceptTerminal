// HolderFlows: shares moved by a holder, insiders' open-market trades, and the split of the year's
// move. The split is checked against an ordinary least-squares regression on daily returns (numpy),
// the rest by hand.

#include "services/relationship_map/HolderFlows.h"

#include <QtTest>

#include <cmath>

using namespace fincept::relmap;

#define NEAR(actual, expected, eps)                                                                                    \
    QVERIFY2(std::abs((actual) - (expected)) <= (eps),                                                                 \
             qPrintable(QStringLiteral("%1 != %2").arg(double(actual), 0, 'g', 15).arg(double(expected), 0, 'g', 15)))

namespace {

InstitutionalHolder holder(const QString& name, double shares, double percent, double change, const QString& day = {}) {
    InstitutionalHolder h;
    h.name = name;
    h.shares = shares;
    h.percentage = percent;
    h.change_percent = change;
    h.date_reported = day;
    return h;
}

RelInsiderTrade trade(const QString& who, const QString& kind, const QString& day, double shares, double value,
                      const QString& currency = QStringLiteral("USD"), double price = 0) {
    RelInsiderTrade t;
    t.insider = who;
    t.kind = kind;
    t.date = day;
    t.shares = shares;
    t.value = value;
    t.currency = currency;
    t.price = price;
    return t;
}

/// 250 simulated days of a company (S), an index (I) and a sector fund (E).
CorrelationSet simulated() {
    CorrelationSet c;
    c.present = true;
    c.observations = 250;
    c.symbols = {"S", "PEER", "E", "I"};
    c.roles = {{"S", "self"}, {"PEER", "peer"}, {"E", "sector_etf"}, {"I", "index"}};
    c.labels = {{"I", "Index"}, {"E", "Sector fund"}};
    const double nan = qQNaN();
    const double si = 0.676874224316978, se = 0.7240505594045826, ie = 0.8741156385163494;
    c.matrix = {{1, 0.4, se, si}, {0.4, 1, nan, nan}, {se, nan, 1, ie}, {si, nan, ie, 1}};
    c.returns = {{"S", 0.7975121797632416}, {"I", 0.1416205359132443}, {"E", 0.4172318211712744}, {"PEER", 0.1}};
    c.beta = {{"S", 1}, {"I", 1.1674207258507396}, {"E", 0.9386071604455087}};
    return c;
}

} // namespace

class TstHolderFlows : public QObject {
    Q_OBJECT
  private slots:
    void shares_moved_from_the_change_in_percent() {
        const HolderFlows f = holder_flows({
            holder("A", 1000000, 2.5, 25, "2026-09-30"),                 // 800 000 before
            holder("B", 600000, 1.5, -40, "2026-06-30"),                 // 1 000 000 before
            holder("C", 50000, 0.1, 0),                                  // no change, or none reported
            holder("D", 300000, 0.75, 1e6, "2026-10-31"),                // practically a new position
            holder("E", 100000, 0.25, -100),                             // cannot be: it still holds them
            holder("F", 0, 1, 50),                                       // no position
            holder("G", 200000, 0, qQNaN()), holder("H", 120000, 0, 20), // its share of the company is not known
        });
        QCOMPARE(f.holders, 7);
        QCOMPARE(f.unchanged, 3);
        QCOMPARE(f.buyers, 3);
        QCOMPARE(f.sellers, 1);
        NEAR(f.bought, 519970.0029997, 1e-6);
        NEAR(f.sold, 400000, 1e-6);
        NEAR(f.net(), 119970.0029997, 1e-6);
        NEAR(f.bought_of_company, 0.5 + 0.75 * 1e6 / 1000100, 1e-12);
        NEAR(f.sold_of_company, 1.0, 1e-12);
        NEAR(f.held, 5.1, 1e-12);
        QCOMPARE(f.first_report, QDate(2026, 6, 30));
        QCOMPARE(f.last_report, QDate(2026, 10, 31));
        QCOMPARE(f.rows.size(), 4);
        QCOMPARE(f.rows[0].index, 3);
        QCOMPARE(f.rows[1].index, 0);
        QCOMPARE(f.rows[2].index, 7);
        QVERIFY(std::isnan(f.rows[2].of_company));
        QCOMPARE(f.rows[3].index, 1);
        NEAR(f.rows[3].moved, -400000, 1e-6);
        NEAR(f.rows[3].of_company, -1.0, 1e-12);
    }

    void no_holders() {
        const HolderFlows f = holder_flows({});
        QCOMPARE(f.holders, 0);
        QVERIFY(f.rows.isEmpty());
        QVERIFY(!f.first_report.isValid());
        NEAR(f.net(), 0, 0);
    }

    void insiders_count_only_at_the_market() {
        const QVector<RelInsiderTrade> trades{
            trade("COOK TIMOTHY D", "sell", "2026-12-01", 100, 1000),
            trade("Cook  Timothy D ", "sell", "2026-11-01", 50, 500), // the same person
            trade("MAESTRI LUCA", "buy", "2026-10-01", 30, 0, "USD", 10),
            trade("LEVINSON ARTHUR", "grant", "2026-10-05", 500, 5000),
            trade("WILLIAMS JEFFREY", "option", "2026-10-06", 200, 2000),
            trade("OLD TIMER", "sell", "2025-01-01", 999, 9990),
            trade("NOBODY", "sell", "2026-10-07", 0, 0),
        };
        const InsiderFlows f = insider_flows(trades, QDate(2026, 1, 1));
        QCOMPARE(f.trades, 3);
        QCOMPARE(f.left_out, 2);
        QCOMPARE(f.currency, QStringLiteral("USD"));
        NEAR(f.bought, 300, 1e-9);
        NEAR(f.sold, 1500, 1e-9);
        NEAR(f.bought_shares, 30, 0);
        NEAR(f.sold_shares, 150, 0);
        QCOMPARE(f.buyers, 1);
        QCOMPARE(f.sellers, 1);
        QCOMPARE(f.first, QDate(2026, 10, 1));
        QCOMPARE(f.last, QDate(2026, 12, 1));
        QCOMPARE(f.rows.size(), 2);
        QCOMPARE(f.rows[0].name, QStringLiteral("MAESTRI LUCA"));
        QCOMPARE(f.rows[1].trades, 2);
        NEAR(f.rows[1].shares, -150, 0);
        NEAR(f.rows[1].value, -1500, 1e-9);
        QCOMPARE(f.rows[1].last, QDate(2026, 12, 1));
        QCOMPARE(insider_flows(trades).trades, 4); // no limit in time
        QCOMPARE(insider_flows({}).trades, 0);
    }

    void amounts_are_never_mixed() {
        // An amount without a currency, two currencies, a missing amount: shares only.
        const auto first = trade("A", "sell", "2026-10-01", 10, 100);
        const QVector<QVector<RelInsiderTrade>> cases{
            {first, trade("B", "buy", "2026-10-02", 5, 50, "")},
            {first, trade("B", "buy", "2026-10-02", 5, 50, "EUR")},
            {first, trade("B", "buy", "2026-10-02", 5, 0)},
        };
        for (const auto& trades : cases) {
            const InsiderFlows f = insider_flows(trades);
            QVERIFY(f.currency.isEmpty());
            QVERIFY(std::isnan(f.sold));
            QVERIFY(std::isnan(f.rows[0].value));
            QCOMPARE(f.rows[0].name, QStringLiteral("B")); // ordered by shares
            NEAR(f.sold_shares, 10, 0);
            QCOMPARE(f.buyers, 1);
            QCOMPARE(f.sellers, 1);
        }
    }

    void the_split_is_a_regression_on_index_and_sector() {
        const MoveSplit m = move_split(simulated());
        QVERIFY(m.ok);
        QCOMPARE(m.index_name, QStringLiteral("Index"));
        QCOMPARE(m.sector, QStringLiteral("E"));
        NEAR(m.total, 79.7512179763, 1e-8);
        NEAR(m.market, 16.5330748831, 1e-8);
        NEAR(m.sector_part, 18.3694104755, 1e-8);
        NEAR(m.own, 44.8487326177, 1e-8);
        NEAR(m.market + m.sector_part + m.own, m.total, 1e-10);
        NEAR(m.market_explains, 45.8158715545, 1e-8);
        NEAR(m.sector_explains, 7.4285532448, 1e-8);
        NEAR(m.own_explains, 46.7555752007, 1e-8);
    }

    void without_a_sector_there_are_two_parts() {
        CorrelationSet c = simulated();
        c.roles.remove("E");
        const MoveSplit m = move_split(c);
        QVERIFY(m.ok);
        QVERIFY(m.sector.isEmpty());
        QVERIFY(std::isnan(m.sector_part));
        NEAR(m.market + m.own, m.total, 1e-10);
        NEAR(m.market_explains + m.own_explains, 100, 1e-10);
        // A fund that moves like the index itself has nothing of its own to add.
        c = simulated();
        c.matrix[2][3] = c.matrix[3][2] = 0.99;
        QVERIFY(move_split(c).sector.isEmpty());
        // Correlations that cannot be true together: ignored rather than believed.
        c = simulated();
        c.matrix[0][3] = c.matrix[3][0] = -0.9;
        c.beta["I"] = -1.2;
        QVERIFY(move_split(c).sector.isEmpty());
    }

    void says_nothing_without_a_year_or_an_index() {
        CorrelationSet c = simulated();
        c.observations = 120; // listed in summer: another stretch of time than the index
        QVERIFY(!move_split(c).ok);
        QCOMPARE(move_split(c).days, 120);
        QVERIFY(move_split(c, 100).ok);
        c = simulated();
        c.roles.remove("I");
        QVERIFY(!move_split(c).ok);
        c = simulated();
        c.beta.remove("I");
        QVERIFY(!move_split(c).ok);
        QVERIFY(!move_split(CorrelationSet()).ok);
    }

    void a_falling_market_can_hide_a_gain() {
        CorrelationSet c = simulated();
        c.roles.remove("E");
        c.returns["S"] = 0.02;
        c.returns["I"] = -0.20;
        const MoveSplit m = move_split(c);
        NEAR(m.market, -23.348414517, 1e-8); // 1.1674207 x -20 %
        NEAR(m.own, 25.348414517, 1e-8);
    }
};

QTEST_APPLESS_MAIN(TstHolderFlows)
#include "tst_holder_flows.moc"
