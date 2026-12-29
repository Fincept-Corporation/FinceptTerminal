// ListDynamics: places against the median, moves against normal days, and how much a list moves as one.
// The expected figures were computed from the same series with pandas and numpy.

#include "insights_lists_sample.h"
#include "services/analytics/ListDynamics.h"
#include "services/markets/MarketPerformance.h"

#include <QtTest>

#include <cmath>

using namespace fincept::services;
using namespace fincept::services::analytics;
using Kind = ListFact::Kind;

#define NEAR(actual, expected, eps)                                                                                    \
    QVERIFY2(std::abs(double(actual) - double(expected)) <= (eps),                                                     \
             qPrintable(QStringLiteral("%1 != %2").arg(double(actual), 0, 'g', 15).arg(double(expected), 0, 'g', 15)))

namespace {

ListMember member(const QString& symbol, const QVector<HistoryPoint>& bars, double change) {
    ListMember m;
    m.symbol = symbol;
    m.name = symbol + QStringLiteral(" Inc");
    m.bars = bars;
    m.quoted = !bars.isEmpty();
    if (m.quoted)
        m.quote = lists_sample::quote(symbol, bars.last().close, change);
    return m;
}

/// The six names of the reference figures, with a quote of the running 24 December.
QVector<ListMember> six() {
    const QVector<QPair<const char*, double>> list{{"AAA", 2.5},    {"BBB", 1.0},      {"CCC", -4.0},
                                                   {"DDD.NS", 0.3}, {"EEE-USD", -9.0}, {"FFF", 1.2}};
    QVector<ListMember> out;
    for (const auto& [symbol, change] : list) {
        const QString s = QString::fromLatin1(symbol);
        out.append(member(s, lists_sample::bars(lists_sample::recipe(s)), change));
    }
    return out;
}

const ListName& named(const ListState& s, const char* symbol) {
    for (const ListName& n : s.names) {
        if (n.symbol == QLatin1String(symbol))
            return n;
    }
    static const ListName kNone;
    return kNone;
}

const ListFact* find(const QVector<ListFact>& facts, Kind kind) {
    for (const ListFact& f : facts) {
        if (f.kind == kind)
            return &f;
    }
    return nullptr;
}

} // namespace

class TstListDynamics : public QObject {
    Q_OBJECT
  private slots:
    void places_against_reference() {
        const ListState s = list_state(six());
        QCOMPARE(s.names.size(), 6);
        QCOMPARE(s.placed, 6);
        QCOMPARE(s.unplaced, 0);
        NEAR(s.median_3m, 2.80242421, 1e-7);
        NEAR(s.median_1m, 7.34352926, 1e-7);
        const ListName& a = named(s, "AAA");
        NEAR(a.three_months, 8.41950873, 1e-7);
        NEAR(a.one_month, 13.96213341, 1e-7);
        NEAR(a.ahead_3m, 8.41950873 - 2.80242421, 1e-7);
        QCOMPARE(a.place, ListPlace::Leading);
        QCOMPARE(a.trail.size(), kTrailWeeks);
        NEAR(a.trail.first().x(), 3.76583904 - 5.25210167, 1e-7); // six weeks ago
        NEAR(a.trail.first().y(), 1.35466233 - 0.48080617, 1e-7);
        NEAR(a.trail.last().x(), 3.70533303 - 2.04994426, 1e-7); // a week ago
        NEAR(a.trail.last().y(), 3.90579185 - 2.64353907, 1e-7);
        NEAR(named(s, "DDD.NS").three_months, -2.30833148, 1e-7); // bars stamped at 18:30 UTC the day before
        NEAR(named(s, "EEE-USD").one_month, -8.63790076, 1e-7);
        QCOMPARE(named(s, "BBB").place, ListPlace::Improving);
        QCOMPARE(named(s, "CCC").place, ListPlace::Fading);
        QCOMPARE(named(s, "EEE-USD").place, ListPlace::Lagging);
        QCOMPARE(s.leading, 2);
    }

    void returns_are_those_of_the_watchlist_columns() {
        const QVector<ListMember> list = six();
        const ListState s = list_state(list);
        for (int i = 0; i < list.size(); ++i) {
            const PerformanceStats p = compute_performance(list.at(i).bars, list.at(i).quote.price);
            NEAR(s.names.at(i).three_months, p.change_3m_pct, 1e-9);
            NEAR(s.names.at(i).one_month, p.change_1m_pct, 1e-9);
        }
    }

    void what_has_no_place() {
        QVector<ListMember> list = six();
        // A yield has a return in no useful sense; a share listed two months ago has no quarter; one that
        // stopped trading in October is not where its last price says.
        ListMember yield = list.first();
        yield.symbol = yield.quote.symbol = QStringLiteral("^TNX");
        ListMember young = list.last();
        young.symbol = QStringLiteral("NEW");
        young.bars = young.bars.last(40);
        ListMember halted = list.at(1);
        halted.symbol = QStringLiteral("OLD");
        halted.bars.resize(210);
        halted.quote.market_date = QStringLiteral("2026-10-23");
        ListMember empty;
        empty.symbol = QStringLiteral("NIL");
        list << yield << young << halted << empty;
        const ListState s = list_state(list);
        QCOMPARE(s.placed, 6);
        QCOMPARE(s.unplaced, 3);
        NEAR(s.median_3m, 2.80242421, 1e-7);
        for (const char* symbol : {"^TNX", "NEW", "OLD", "NIL"})
            QCOMPARE(named(s, symbol).place, ListPlace::None);
        QVERIFY(std::isfinite(named(s, "NEW").one_month)); // known, but only half a position
        QVERIFY(named(s, "^TNX").today.known());           // its move can still be out of the ordinary
        QVERIFY(!named(s, "OLD").today.known());
        QVERIFY(!named(s, "NIL").today.known());
    }

    void a_shorter_trail_for_a_younger_name() {
        QVector<ListMember> list = six();
        list.last().bars = list.last().bars.last(75); // a good three months
        const ListState s = list_state(list);
        const ListName& f = named(s, "FFF");
        QCOMPARE(f.place, ListPlace::Leading);
        QVERIFY(!f.trail.isEmpty() && f.trail.size() < kTrailWeeks);
        for (const QPointF& p : f.trail)
            QVERIFY(std::isfinite(p.x()) && std::isfinite(p.y()));
    }

    void small_lists() {
        const QVector<ListMember> list = six();
        for (int n : {0, 1, 2}) {
            const ListState s = list_state(list.first(n));
            QCOMPARE(s.placed, 0); // nobody is ahead of a list of two
            QVERIFY(std::isnan(s.median_3m));
            QCOMPARE(s.judged, n);
        }
        QCOMPARE(list_state(list.first(3)).placed, 3);
        QCOMPARE(list_together({}).names, 0);
        const ListTogether one = list_together(list.first(1));
        QVERIFY(std::isnan(one.average) && one.closest.isEmpty() && one.past.isEmpty());
        QVERIFY(list_facts(list_state({}), list_together({})).isEmpty());
        const ListTogether two = list_together(list.first(2));
        QCOMPARE(two.pairs, 1);
        NEAR(two.average, 0.9600713488, 1e-9);
        NEAR(two.independent, 2 / 1.9600713488, 1e-9);
        QVERIFY(two.loner.isEmpty());
    }

    void unusual_moves() {
        const ListState s = list_state(six());
        QCOMPARE(s.judged, 6);
        int by_hand = 0;
        double expected = 0;
        for (const ListName& n : s.names) {
            by_hand += std::abs(n.today.times) > 2 ? 1 : 0;
            if (std::isfinite(n.usual.busy))
                expected += n.usual.busy / 100;
        }
        QCOMPARE(s.unusual, by_hand);
        NEAR(named(s, "CCC").today.times, -5.765494341017399, 1e-9);
        // FFF has been listed for 110 days: 50 of them have 60 before, enough to count its busy ones.
        NEAR(s.expected, expected, 1e-9);
        QVERIFY(s.expected > 0 && s.expected < 1);
    }

    void together_against_reference() {
        const ListTogether t = list_together(six());
        QCOMPARE(t.names, 6);
        QCOMPARE(t.days, 64);
        QCOMPARE(t.pairs, 15);
        NEAR(t.average, 0.4352572972721618, 1e-9);
        NEAR(t.independent, 1.8889983714518228, 1e-9);
        QCOMPARE(t.past.size(), 195);
        QCOMPARE(t.day.first(), QDate(2026, 3, 23));
        QCOMPARE(t.day.last(), lists_sample::kLast);
        NEAR(t.past.first(), 0.4713774783720538, 1e-9);
        QCOMPARE(t.past.last(), t.average);
        NEAR(t.usual, 0.3491432167071219, 1e-9);
        NEAR(t.rank, 81.28205128205128, 1e-9);
        QCOMPARE(t.closest.size(), 6);
        const ListPair& p = t.closest.first();
        QCOMPARE(p.a + p.b, QStringLiteral("AAABBB"));
        NEAR(p.now, 0.9600713488, 1e-9);
        QCOMPARE(t.closest.at(1).b, QStringLiteral("FFF"));
        NEAR(t.closest.at(1).now, 0.8538143343, 1e-9);
        QCOMPARE(t.nearly_one, 3);
        QVERIFY(t.apart); // Mumbai closes nine hours before New York
    }

    void the_range_of_a_pair() {
        const QVector<ListMember> list = six();
        const ListTogether t = list_together({list.at(0), list.at(2)});
        const ListPair& p = t.closest.first();
        NEAR(p.now, 0.12695322215548457, 1e-9);
        NEAR(p.low, -0.006035665001251566, 1e-9);
        NEAR(p.q1, 0.09569455236615737, 1e-9);
        NEAR(p.mid, 0.14644443002536917, 1e-9);
        NEAR(p.q3, 0.20200036988045217, 1e-9);
        NEAR(p.high, 0.31770539202711373, 1e-9);
        QVERIFY(!t.apart);
    }

    void the_loner() {
        const ListTogether t = list_together(six());
        QCOMPARE(t.loner, QStringLiteral("CCC"));
        NEAR(t.loner_average, (0.1269532222 + 0.1918283709 + 0.0941320499 + 0.1468993798 + 0.1299057518) / 5, 1e-9);
    }

    void running_sessions_do_not_count() {
        QVector<ListMember> list = six();
        const ListTogether before = list_together(list);
        for (ListMember& m : list) { // the bars of 24 December are there, half way through the session
            HistoryPoint today = m.bars.last();
            today.timestamp += 86'400;
            today.close = m.quote.price;
            m.bars.append(today);
        }
        const ListTogether t = list_together(list);
        QCOMPARE(t.day.last(), lists_sample::kLast);
        QCOMPARE(t.average, before.average);
        // Once every market has closed, the day counts.
        for (ListMember& m : list)
            m.quote.market_state = QStringLiteral("CLOSED");
        QCOMPARE(list_together(list).day.last(), QDate(2026, 12, 24));
        // A share without trades for weeks does not hold the others back.
        list[1].quote.market_state = QStringLiteral("REGULAR");
        list[1].quote.market_date = QStringLiteral("2026-10-23");
        QCOMPARE(list_together(list).day.last(), QDate(2026, 12, 24));
    }

    void extremes() {
        const QVector<ListMember> list = six();
        // The same series three times is one name; a series and its mirror image cancel out.
        ListMember twin = list.at(0);
        twin.symbol = QStringLiteral("TWIN");
        ListMember triplet = twin;
        triplet.symbol = QStringLiteral("TRIPLET");
        ListTogether t = list_together({list.at(0), twin, triplet});
        NEAR(t.average, 1, 1e-12);
        NEAR(t.independent, 1, 1e-12);
        ListMember mirror = list.at(0);
        mirror.symbol = QStringLiteral("MIRROR");
        for (HistoryPoint& p : mirror.bars)
            p.close = 10'000 / p.close;
        t = list_together({list.at(0), mirror});
        NEAR(t.average, -1, 1e-12);
        QCOMPARE(t.independent, 2.0); // never more than there are
        // A price that does not move is related to nothing.
        ListMember still = list.at(0);
        still.symbol = QStringLiteral("STILL");
        for (HistoryPoint& p : still.bars)
            p.close = 1;
        QCOMPARE(list_together({list.at(0), list.at(1), still}).names, 2);
        // Bars without a price, a lone old bar, an index of volatility.
        ListMember junk = list.at(0);
        junk.symbol = QStringLiteral("JUNK");
        for (HistoryPoint& p : junk.bars)
            p.close = qQNaN();
        ListMember ancient = list.at(1);
        ancient.symbol = QStringLiteral("ANCIENT");
        ancient.bars.first().timestamp = 86'400;
        ListMember gauge = list.at(0);
        gauge.symbol = QStringLiteral("^VIX");
        t = list_together({junk, ancient, gauge, list.at(0)});
        QCOMPARE(t.names, 2);
        NEAR(t.average, 0.9600713488, 1e-9);
    }

    void coins_alone_trade_every_day() {
        QVector<ListMember> list;
        for (int i = 0; i < 3; ++i) {
            lists_sample::Recipe r = lists_sample::recipe(QStringLiteral("EEE-USD"));
            r.seed = 100 + i;
            list.append(member(QStringLiteral("C%1-USD").arg(i), lists_sample::bars(r), 1));
        }
        const ListTogether t = list_together(list);
        QCOMPARE(t.days, 91); // weekends included, both ends of the 90 days
        QVERIFY(!t.apart);
    }

    void facts() {
        const QVector<ListMember> list = six();
        const QVector<ListFact> f = list_facts(list_state(list), list_together(list));
        for (int i = 1; i < f.size(); ++i)
            QVERIFY(f.at(i - 1).weight >= f.at(i).weight);
        const ListFact* far = find(f, Kind::FurthestOut);
        QVERIFY(far);
        QCOMPARE(far->names, QStringList{QStringLiteral("CCC")});
        QCOMPARE(far->a, -4.0);
        QCOMPARE(far->n, 0); // no larger fall in the year
        const ListFact* spread = find(f, Kind::Spread);
        QVERIFY(spread);
        QCOMPARE(spread->n, 6);
        const ListFact* one = find(f, Kind::NearlyOne);
        QVERIFY(one);
        QCOMPARE(one->names, (QStringList{QStringLiteral("AAA"), QStringLiteral("BBB")}));
        QCOMPARE(one->n, 3);
        QCOMPARE(one->m, 15);
        QVERIFY(!find(f, Kind::Closer)); // higher than on 81 percent of the days: not worth a sentence
        QVERIFY(find(f, Kind::OnItsOwn));
    }

    void an_ordinary_day_is_not_announced_as_more() {
        QVector<ListMember> list = six();
        for (ListMember& m : list)
            m.quote.change_pct = 0.1;
        const QVector<ListFact> f = list_facts(list_state(list), list_together(list));
        QVERIFY(!find(f, Kind::FurthestOut));
        QVERIFY(!find(f, Kind::BusyDay));
        const ListFact* calm = find(f, Kind::CalmDay);
        QVERIFY(calm);
        QCOMPARE(calm->n, 0);
        QCOMPARE(calm->m, 6);
        for (ListMember& m : list)
            m.quote.change_pct = 15;
        const QVector<ListFact> g = list_facts(list_state(list), list_together(list));
        QVERIFY(find(g, Kind::BusyDay) && !find(g, Kind::CalmDay));
    }

    void three_kinds_of_day() {
        // On an average day two of the forty names are out of line.
        ListState s;
        s.judged = 40;
        s.expected = 2;
        const auto kind = [&s](int unusual) {
            s.unusual = unusual;
            return list_facts(s, {}).value(0).kind;
        };
        QCOMPARE(kind(0), Kind::CalmDay);
        QCOMPARE(kind(3), Kind::CalmDay);
        QCOMPARE(kind(4), Kind::LivelyDay);
        QCOMPARE(kind(5), Kind::LivelyDay);
        QCOMPARE(kind(6), Kind::BusyDay);
        s.judged = 4; // too few to speak of a day of the list
        QVERIFY(list_facts(s, {}).isEmpty());
        s.judged = 40;
        s.expected = kNoStat; // nothing to compare the count with
        QVERIFY(list_facts(s, {}).isEmpty() && !s.busy());
    }
};

QTEST_APPLESS_MAIN(TstListDynamics)
#include "tst_list_dynamics.moc"
