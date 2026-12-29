// tst_relmap_model — relationship_map.py output into the model (services/relationship_map/
// RelationshipMapParse.h): the relative-value verdict and what it needs, open-market insider trades against
// Yahoo's table, and returns of a share that has no full year of prices.

#include "services/relationship_map/RelationshipMapParse.h"

#include <QJsonDocument>
#include <QTest>

#include <cmath>
#include <initializer_list>

using namespace fincept::relmap;

namespace {

/// JSON written with single quotes (moc does not read raw string literals).
QJsonObject json(const char* text) {
    return QJsonDocument::fromJson(QByteArray(text).replace('\'', '"')).object();
}

CompanyInfo company(double pe, double growth = 0, double margin = 0) {
    CompanyInfo c;
    c.currency = QStringLiteral("USD");
    c.pe_ratio = pe;
    c.revenue_growth = growth;
    c.profit_margins = margin;
    return c;
}

QVector<PeerCompany> peers(std::initializer_list<double> pes, const char* currency = "USD") {
    QVector<PeerCompany> out;
    for (const double pe : pes) {
        PeerCompany p;
        p.pe_ratio = pe;
        p.currency = QString::fromLatin1(currency);
        out.append(p);
    }
    return out;
}

} // namespace

class TstRelmapModel : public QObject {
    Q_OBJECT
  private slots:
    // ── the relative-value verdict ──────────────────────────────────────────
    void fewer_than_three_peers_give_no_verdict() {
        for (const auto& set : {peers({}), peers({40.0}), peers({40.0, 42.0})}) {
            const ValuationSignal s = compute_valuation(company(10), set);
            QCOMPARE(s.status, QStringLiteral("INSUFFICIENT DATA"));
            QCOMPARE(s.pe_vs_peers, 0.0);
            QCOMPARE(s.peer_count, static_cast<int>(set.size()));
        }
        QCOMPARE(compute_valuation(company(10), peers({40.0, 42.0, 44.0})).status, QStringLiteral("UNDERVALUED"));
    }
    void only_peers_with_earnings_in_the_same_currency_count() {
        QVector<PeerCompany> set = peers({20.0, 22.0});
        set += peers({30.0, 31.0}, "EUR");
        set += peers({0.0, -8.0});
        const ValuationSignal s = compute_valuation(company(10), set);
        QCOMPARE(s.peer_count, 2);
        QCOMPARE(s.status, QStringLiteral("INSUFFICIENT DATA"));
        // Pence and pounds are one currency for a ratio of prices to earnings.
        CompanyInfo london = company(10);
        london.currency = QStringLiteral("GBp");
        QCOMPARE(compute_valuation(london, peers({20.0, 21.0, 22.0}, "GBP")).peer_count, 3);
    }
    void a_company_without_earnings_has_no_verdict() {
        for (const double pe : {0.0, -12.0})
            QCOMPARE(compute_valuation(company(pe), peers({20.0, 21.0, 22.0})).status,
                     QStringLiteral("INSUFFICIENT DATA"));
    }
    void a_price_in_line_with_the_peers_is_fair_however_fast_it_grows() {
        QCOMPARE(compute_valuation(company(21, 0.6, 0.4), peers({20.0, 21.0, 22.0})).status,
                 QStringLiteral("FAIRLY VALUED"));
        QCOMPARE(compute_valuation(company(21, -0.3), peers({20.0, 21.0, 22.0})).status,
                 QStringLiteral("FAIRLY VALUED"));
    }
    void growth_explains_a_gap_but_never_turns_it_round() {
        const QVector<PeerCompany> set = peers({20.0, 20.0, 20.0});
        QCOMPARE(compute_valuation(company(30), set).status, QStringLiteral("OVERVALUED"));
        QCOMPARE(compute_valuation(company(30, 0.3), set).status, QStringLiteral("POTENTIALLY OVERVALUED"));
        QCOMPARE(compute_valuation(company(24, 0.3, 0.3), set).status, QStringLiteral("FAIRLY VALUED"));
        QCOMPARE(compute_valuation(company(16, -0.2), set).status, QStringLiteral("FAIRLY VALUED"));
        QCOMPARE(compute_valuation(company(12, 0.3), set).status, QStringLiteral("UNDERVALUED"));
        QCOMPARE(compute_valuation(company(30), set).pe_vs_peers, 1.5);
    }

    // ── insiders ────────────────────────────────────────────────────────────
    void awards_are_not_reported_as_purchases() {
        RelationshipData d;
        apply_payload_keys(
            d, json("{'insider_summary': {'window': '6m', 'purchases_count': 11, 'purchases_shares': 505000,"
                    " 'sales_count': 26, 'open_buys': 0, 'open_sells': 26, 'open_unpriced': 2,"
                    " 'buy_value': 0, 'sell_value': 171900848, 'currency': 'USD'}}"));
        QVERIFY(d.insider_summary.present);
        QCOMPARE(d.insider_summary.purchases_count, 11);
        QCOMPARE(d.insider_summary.open_buys, 0);
        QCOMPARE(d.insider_summary.open_sells, 26);
        QCOMPARE(d.insider_summary.open_unpriced, 2);
        QCOMPARE(d.insider_summary.sell_value, 171900848.0);
    }
    void an_older_answer_does_not_claim_there_were_no_trades() {
        RelationshipData d;
        apply_payload_keys(d, json("{'insider_summary': {'window': '6m', 'purchases_count': 11, 'sales_count': 3}}"));
        QCOMPARE(d.insider_summary.open_buys, -1);
        QCOMPARE(d.insider_summary.open_sells, -1);
    }

    // ── returns over shared dates ───────────────────────────────────────────
    void a_young_share_is_compared_over_its_own_dates() {
        RelationshipData d;
        apply_payload_keys(d, json("{'correlation': {'window': '1y', 'interval': '1d', 'as_of': '2026-12-24',"
                                   " 'observations': 249, 'symbols': ['AAPL', 'MSFT', 'ANT'],"
                                   " 'matrix': [[1, 0.6, 0.2], [0.6, 1, null], [0.2, null, 1]],"
                                   " 'returns': {'AAPL': 0.2671, 'MSFT': 0.05, 'ANT': 0.6162},"
                                   " 'company_returns': {'AAPL': 0.2671, 'MSFT': 0.2671, 'ANT': -0.0101},"
                                   " 'since': {'AAPL': '2025-12-24', 'MSFT': '2025-12-24', 'ANT': '2026-11-19'},"
                                   " 'spark': {'ANT': [null, null, 100, 161.6]}}}"));
        const CorrelationSet& c = d.correlation;
        QVERIFY(c.present);
        QCOMPARE(c.returns.value("ANT"), 0.6162);
        QCOMPARE(c.company_returns.value("ANT"), -0.0101);
        QCOMPARE(c.short_history_from("ant"), QDate(2026, 11, 19));
        QVERIFY(!c.short_history_from("MSFT").isValid());
        QVERIFY(!c.short_history_from("NONE").isValid());
        QVERIFY(std::isnan(c.value("MSFT", "ANT")));
        QCOMPARE(c.spark.value("ANT").size(), 4);
        QVERIFY(std::isnan(c.spark.value("ANT").first()));
    }
    void an_older_answer_has_no_dates_to_compare_over() {
        RelationshipData d;
        apply_payload_keys(d, json("{'correlation': {'as_of': '2026-12-24', 'symbols': ['AAPL', 'MSFT'],"
                                   " 'matrix': [[1, 0.6], [0.6, 1]], 'returns': {'AAPL': 0.2, 'MSFT': 0.05}}}"));
        QVERIFY(d.correlation.company_returns.isEmpty());
        QVERIFY(!d.correlation.short_history_from("MSFT").isValid());
    }

    // ── payloads ────────────────────────────────────────────────────────────
    void what_is_no_company_is_refused() {
        QVERIFY(!parse_payload("").ok);
        QVERIFY(!parse_payload("[]").ok);
        const RelParseOutcome told = parse_payload(QByteArray("{'error': 'No data for XYZ.'}").replace('\'', '"'));
        QVERIFY(!told.ok);
        QCOMPARE(told.error, QStringLiteral("No data for XYZ."));
    }
};

QTEST_GUILESS_MAIN(TstRelmapModel)
#include "tst_relmap_model.moc"
