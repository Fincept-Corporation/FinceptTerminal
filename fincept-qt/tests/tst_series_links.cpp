// SeriesLinks: how series move together. The expected figures come from pandas and scipy on the same
// made-up series (rank, corr, shift, rolling, norm.isf, linregress, spearmanr); effective_pairs is
// Bartlett's formula written out a second time in numpy.

#include "services/analytics/SeriesLinks.h"

#include <QtTest>

#include <cmath>

using namespace fincept::services::analytics;

#define NEAR(actual, expected, eps)                                                                                    \
    QVERIFY2(std::abs((actual) - (expected)) <= (eps),                                                                 \
             qPrintable(QStringLiteral("%1 != %2").arg(double(actual), 0, 'g', 15).arg(double(expected), 0, 'g', 15)))

namespace {

/// Pseudo-random numbers in −0.5..0.5, the same in every language.
QVector<double> noise(int n, quint64 seed) {
    QVector<double> out;
    for (int i = 0; i < n; ++i) {
        seed = (1103515245ULL * seed + 12345ULL) % 2147483648ULL;
        out.append(double(seed) / 2147483648.0 - 0.5);
    }
    return out;
}

ContextSeries series(const QString& id, const QVector<double>& v, const QDate& start, int months,
                     SeriesKind kind = SeriesKind::Level) {
    ContextSeries s;
    s.id = id;
    s.kind = kind;
    for (int i = 0; i < v.size(); ++i)
        s.points.append({series_ms(start.addMonths(i * months)), v[i]});
    return s;
}

constexpr int kMonths = 240;
const QDate kStart(2006, 1, 1);

/// A rate in percent that wanders.
ContextSeries rate() {
    QVector<double> v;
    double level = 3;
    for (double e : noise(kMonths, 21))
        v.append(level += 0.4 * e);
    return series(QStringLiteral("rate"), v, kStart, 1, SeriesKind::Percent);
}

/// A price level whose monthly change follows that of the rate three months later.
ContextSeries follower() {
    const QVector<double> e = noise(kMonths, 21);
    const QVector<double> n = noise(kMonths, 22);
    QVector<double> v;
    double level = 100;
    for (int i = 0; i < kMonths; ++i)
        v.append(level *= 1 + (0.3 + 2.0 * (i >= 3 ? e[i - 3] : 0) + 0.8 * n[i]) / 100);
    return series(QStringLiteral("follower"), v, kStart, 1);
}

ContextSeries seasonal(double level, double growth, double amplitude, quint64 seed) {
    constexpr double kSeason[12] = {-.10, -.12, 0, 0, .02, .01, 0, .01, -.02, 0, .05, .20};
    const QVector<double> n = noise(kMonths, seed);
    QVector<double> v;
    for (int i = 0; i < kMonths; ++i)
        v.append(level * std::pow(growth, i) * (1 + amplitude * kSeason[i % 12]) * (1 + 0.02 * n[i]));
    return series(QString::number(seed), v, kStart, 1);
}

/// 2,000 business days from 4 January 2010; the last ones are the first days of September 2017.
ContextSeries daily_rate() {
    ContextSeries s;
    s.id = QStringLiteral("daily");
    s.kind = SeriesKind::Percent;
    QDate d(2010, 1, 4);
    double level = 4;
    for (double e : noise(2000, 31)) {
        s.points.append({series_ms(d), level += 0.05 * e});
        d = d.addDays(d.dayOfWeek() == 5 ? 3 : 1);
    }
    return s;
}

} // namespace

class TstSeriesLinks : public QObject {
    Q_OBJECT
  private slots:
    void quantiles_of_the_normal() {
        NEAR(two_sided_z(0.05), 1.959963984540, 1e-9);
        NEAR(two_sided_z(0.01 / 25), 3.540083799206, 1e-9);
        NEAR(two_sided_z(0.01 / 41), 3.668578886587, 1e-9);
        NEAR(two_sided_z(0.5), 0.674489750196, 1e-9);
        QVERIFY(std::isnan(two_sided_z(0)));
        QVERIFY(std::isnan(two_sided_z(1)));
        QVERIFY(std::isnan(two_sided_z(kNoStat)));
    }

    void runs_weigh_less() {
        // Independent changes count (nearly) in full, changes that repeat themselves do not.
        const QVector<double> a = noise(400, 3);
        const QVector<double> b = noise(400, 4);
        QVERIFY(effective_pairs(a, b) > 330);
        QVector<double> slow_a(400);
        QVector<double> slow_b(400);
        for (int i = 1; i < 400; ++i) {
            slow_a[i] = 0.9 * slow_a[i - 1] + a[i];
            slow_b[i] = 0.9 * slow_b[i - 1] + b[i];
        }
        const double slow = effective_pairs(slow_a, slow_b);
        QVERIFY2(slow > 25 && slow < 90, qPrintable(QString::number(slow))); // 400 (1 - .81) / (1 + .81) = 42
        QCOMPARE(effective_pairs({}, {}), 0.0);
        QCOMPARE(effective_pairs({1, 2, 3}, {3, 1, 2}), 3.0);
        QVERIFY(effective_pairs(QVector<double>(50, 1.0), noise(50, 1)) <= 50); // one side never moves
    }

    void a_link_with_a_delay() {
        const SeriesLinkDetail d = series_link_detail({follower(), rate()}, 0, 1, kNoStat);
        QCOMPARE(d.link.step, LinkStep::Month);
        QCOMPARE(d.link.pairs, 239);
        NEAR(d.link.corr, 0.062514503709, 1e-9); // nothing to see at the same time ...
        NEAR(d.link.effective, 214.2940168046, 1e-6);
        NEAR(d.link.noise, 0.136623363496, 1e-9);
        QVERIFY(!d.link.beyond_chance());
        QCOMPARE(d.lags.lag.size(), 25);
        QCOMPARE(d.lags.best_lag, 3); // ... the rate moves three months before
        NEAR(d.lags.best, 0.934455678967, 1e-9);
        NEAR(d.lags.corr[12 - 5], 0.034890454653, 1e-9);
        NEAR(d.link.best_noise, 0.241829077853, 1e-9); // one of a hundred, 25 shifts
        QCOMPARE(d.link.lead, 3);
        // Everything else is about the pairs at that shift: the rate, and the level three months later.
        QCOMPARE(d.leader, 1);
        QCOMPARE(d.follower, 0);
        QCOMPARE(d.leader_in, ChangeIn::Points);
        QCOMPARE(d.follower_in, ChangeIn::Percent);
        NEAR(d.link.used(), 0.934455678967, 1e-9);
        NEAR(d.link.by_size, 0.933611610931, 1e-9);
        QVERIFY(!d.link.swayed);
        QCOMPARE(d.x.size(), 236);
        QCOMPARE(series_date(d.x.first()), QDate(2006, 5, 1));
        NEAR(d.fit.slope, 5.139784719656, 1e-8); // 2.0 / 0.4 = 5, and the noise
        NEAR(d.fit.intercept, 0.289136888059, 1e-8);
        NEAR(d.fit.r2, 0.871630640064, 1e-9);
        QCOMPARE(d.window, 36);
        QCOMPARE(d.rolling.size(), 201);
        NEAR(d.rolling.first().y(), 0.920248829617, 1e-9);
        NEAR(d.rolling.last().y(), 0.935324365602, 1e-9);
        QCOMPARE(series_date(d.rolling.first().x()), QDate(2009, 4, 1));
        NEAR(d.rolling_noise, 0.352024323863, 1e-9);
        // Asked the other way round, the sign of the lead turns and the leader stays.
        const SeriesLinkDetail back = series_link_detail({follower(), rate()}, 1, 0, kNoStat);
        QCOMPARE(back.link.lead, -3);
        QCOMPARE(back.leader, 1);
        NEAR(back.fit.slope, d.fit.slope, 1e-12);
    }

    void the_calendar_is_no_link() {
        // Two unadjusted series that share nothing but Christmas: 0.87 before the season is taken out.
        const SeriesLinks l = series_links({seasonal(1000, 1.003, 1, 7), seasonal(50, 1.001, 0.5, 8)}, kNoStat);
        QCOMPARE(l.links.size(), 1);
        QVERIFY(l.links[0].a_deseasoned);
        QVERIFY(l.links[0].b_deseasoned);
        NEAR(l.links[0].corr, -0.057591153616, 1e-8);
        NEAR(l.links[0].by_size, -0.065465508541, 1e-8);
        NEAR(l.links[0].effective, 169.5820583541, 1e-5);
        QVERIFY(!l.links[0].beyond_chance());
    }

    void days_are_averaged_into_months() {
        const SeriesLinkDetail d = series_link_detail({follower(), daily_rate()}, 0, 1, kNoStat);
        QCOMPARE(d.link.step, LinkStep::Month);
        QCOMPARE(d.link.pairs, 91); // January 2010 to August 2017; September had only begun
        NEAR(d.link.corr, -0.094903647078, 1e-8);
        NEAR(d.link.by_size, -0.139919561228, 1e-8);
        NEAR(d.link.effective, 79.4861994462, 1e-5); // echoes over the common months
        QCOMPARE(series_date(d.x.last()), QDate(2017, 8, 1));
    }

    void months_are_averaged_into_quarters() {
        QVector<double> v;
        double level = 0;
        for (double e : noise(60, 77))
            v.append(level += e);
        ContextSeries q = series(QStringLiteral("q"), v, QDate(2008, 1, 1), 3, SeriesKind::Points);
        SeriesLinks l = series_links({follower(), q}, kNoStat);
        QCOMPARE(l.links[0].step, LinkStep::Quarter);
        QCOMPARE(l.links[0].pairs, 59);
        NEAR(l.links[0].corr, -0.060490940970, 1e-8);
        NEAR(l.links[0].by_size, -0.050267711485, 1e-8);
        NEAR(l.links[0].effective, 57.1987800449, 1e-5);
        // The same numbers as a level: all above zero, so their changes are percent.
        q.kind = SeriesKind::Level;
        l = series_links({follower(), q}, kNoStat);
        NEAR(l.links[0].corr, -0.115312682642, 1e-8);
        NEAR(l.links[0].by_size, -0.063157030627, 1e-8);
    }

    void long_histories_are_cut() {
        // Two daily series over 3,000 days, the first two days ahead. Only the latest 2,600 changes count.
        constexpr int kDays = 3000;
        const QVector<double> g = noise(kDays, 101);
        const QVector<double> f = noise(kDays, 90001);
        ContextSeries a = daily_rate();
        ContextSeries b = daily_rate();
        a.kind = b.kind = SeriesKind::Points;
        a.points.clear();
        b.points.clear();
        double la = 0;
        double lb = 0;
        QDate day(2010, 1, 4);
        for (int i = 0; i < kDays; ++i) {
            a.points.append({series_ms(day), la += g[i]});
            b.points.append({series_ms(day), lb += 0.5 * (i >= 2 ? g[i - 2] : 0) + f[i]});
            day = day.addDays(day.dayOfWeek() == 5 ? 3 : 1);
        }
        const SeriesLinkDetail d = series_link_detail({a, b}, 0, 1, kNoStat);
        QCOMPARE(d.link.step, LinkStep::Day);
        QCOMPARE(d.link.pairs, 2600);
        NEAR(d.link.corr, -0.013307870198, 1e-9);
        NEAR(d.link.effective, 2600, 1e-6);
        QCOMPARE(d.lags.lag.size(), 41);
        QCOMPARE(d.link.lead, -2);
        NEAR(d.link.lead_corr, 0.393308183262, 1e-9);
        NEAR(d.link.best_noise, 0.071946751269, 1e-9);
        NEAR(d.link.by_size, 0.422479213935, 1e-9);
        QCOMPARE(d.leader, 0);
        QCOMPARE(series_date(d.x.first()), QDate(2011, 7, 20)); // two days after the first change that counts
        QCOMPARE(series_date(d.x.last()), QDate(2021, 7, 2));
    }

    void levels_that_both_grow_are_not_related() {
        // Both rise every month, their changes have nothing in common.
        const QVector<double> e = noise(kMonths, 5);
        const QVector<double> f = noise(kMonths, 6);
        QVector<double> a;
        QVector<double> b;
        double la = 100;
        double lb = 100;
        for (int i = 0; i < kMonths; ++i) {
            a.append(la *= 1.01 + 0.01 * e[i]);
            b.append(lb *= 1.02 + 0.01 * f[i]);
        }
        QVERIFY(correlation(a, b) > 0.9);
        const SeriesLinks l = series_links({series("a", a, kStart, 1), series("b", b, kStart, 1)}, kNoStat);
        QVERIFY(std::abs(l.links[0].corr) < 0.2);
        QVERIFY(!l.links[0].beyond_chance());
    }

    void twins_and_mirrors() {
        ContextSeries mirror = rate();
        mirror.id = QStringLiteral("mirror");
        for (QPointF& p : mirror.points)
            p.ry() = 10 - p.y();
        const SeriesLinks l = series_links({rate(), rate(), mirror}, kNoStat);
        NEAR(l.matrix[0][1], 1, 1e-12);
        NEAR(l.matrix[0][2], -1, 1e-12);
        NEAR(l.matrix[2][0], -1, 1e-12);
        QCOMPARE(l.matrix[1][1], 1.0);
        NEAR(l.independent, 1, 1e-6); // three names, one thing
        QVERIFY(l.find(2, 0));
        QVERIFY(l.find(2, 0)->beyond_chance());
        QVERIFY(!l.find(0, 0));
        QCOMPARE(l.links[0].lead, 0);
        NEAR(l.links[0].clearness(), 1 / l.links[0].noise, 1e-12);
    }

    void too_few_overlaps_give_no_figure() {
        const auto pairs = [](int months) {
            ContextSeries a = rate();
            a.points.resize(months);
            return series_links({a, follower()}, kNoStat).links[0];
        };
        QCOMPARE(pairs(25).pairs, 24);
        QVERIFY(pairs(25).usable());
        QCOMPARE(pairs(24).pairs, 23);
        QVERIFY(!pairs(24).usable());
        QVERIFY(!pairs(24).beyond_chance());
        QCOMPARE(pairs(24).clearness(), 0.0);
        // Two series that never met.
        ContextSeries early = series(QStringLiteral("early"), noise(60, 2), QDate(1980, 1, 1), 1);
        const SeriesLinkDetail d = series_link_detail({early, rate()}, 0, 1, kNoStat);
        QCOMPARE(d.link.pairs, 0);
        QVERIFY(d.x.isEmpty());
        QVERIFY(d.rolling.isEmpty());
        QVERIFY(std::isnan(d.link.best_noise));
    }

    void missing_months_break_the_chain() {
        ContextSeries holes = rate();
        holes.points.remove(100); // no change into that month and none out of it
        const SeriesLinkDetail d = series_link_detail({follower(), holes}, 0, 1, kNoStat);
        QCOMPARE(d.link.pairs, 237);
        QCOMPARE(d.lags.best_lag, 3); // the shifts still count months, not rows
        QVERIFY(d.lags.best > 0.9);
    }

    void projections_do_not_count() {
        ContextSeries a = follower();
        a.projected_from = series_ms(QDate(2016, 1, 1)); // the first ten years are reported
        QCOMPARE(series_links({a, rate()}, kNoStat).links[0].pairs, 119);
        QCOMPARE(series_links({follower(), rate()}, series_ms(QDate(2010, 12, 15))).links[0].pairs, 59);
    }

    void one_month_that_makes_or_hides_a_link() {
        constexpr int kApril2020 = 171;
        const QVector<double> u = noise(kMonths, 424243);
        const QVector<double> w = noise(kMonths, 8191);
        // Two balances from their monthly changes, with an extreme one in April 2020.
        const auto pair = [&](double share, double shock_a, double shock_b) {
            QVector<double> a;
            QVector<double> b;
            double la = 0;
            double lb = 0;
            for (int i = 0; i < kMonths; ++i) {
                const bool april = i == kApril2020;
                a.append(la += u[i] + (april ? shock_a : 0));
                b.append(lb += share * u[i] + std::sqrt(1 - share * share) * w[i] + (april ? shock_b : 0));
            }
            return QVector<ContextSeries>{series(QStringLiteral("a"), a, kStart, 1, SeriesKind::Points),
                                          series(QStringLiteral("b"), b, kStart, 1, SeriesKind::Points)};
        };
        const auto kinds = [](const SeriesLinkDetail& d) {
            QVector<int> out;
            for (const LinkFact& f : link_facts(d, SeriesLinks()))
                out.append(int(f.kind));
            return out;
        };
        using Kind = LinkFact::Kind;

        // Nothing in common, no shock: nothing to say but that.
        SeriesLinkDetail d = series_link_detail(pair(0, 0, 0), 0, 1, kNoStat);
        NEAR(d.link.corr, -0.078676910095, 1e-9);
        NEAR(d.link.by_size, -0.083538912105, 1e-9);
        QVERIFY(!d.link.swayed);
        QCOMPARE(d.largest, -1);
        QCOMPARE(kinds(d), QVector<int>{int(Kind::Unrelated)});

        // Nothing in common but that month: a correlation of 0.48 by size out of nowhere.
        d = series_link_detail(pair(0, -5, -5), 0, 1, kNoStat);
        NEAR(d.link.corr, -0.070248057382, 1e-9);
        NEAR(d.link.by_size, 0.475972798879, 1e-9);
        QVERIFY(!d.link.related());
        QVERIFY(d.link.swayed);
        QCOMPARE(series_date(d.x.at(d.largest)), QDate(2020, 4, 1));
        QCOMPARE(kinds(d), (QVector<int>{int(Kind::Unrelated), int(Kind::Extremes)}));

        // A real link that the month hides from the sizes, turns round, or blurs. By rank it is the same.
        const struct {
            double shock;
            double by_size;
        } hidden[] = {{4, 0.002912107305}, {8, -0.576251169911}, {2.5, 0.378917939323}};
        for (const auto& h : hidden) {
            d = series_link_detail(pair(0.8, h.shock, -h.shock), 0, 1, kNoStat);
            NEAR(d.link.corr, 0.762076755388, 1e-9);
            NEAR(d.link.by_size, h.by_size, 1e-9);
            QVERIFY(d.link.related());
            QVERIFY(d.link.swayed);
            QCOMPARE(series_date(d.x.at(d.largest)), QDate(2020, 4, 1));
            // It lasts; but no slope from a line that April tilts.
            QCOMPARE(kinds(d), (QVector<int>{int(Kind::Together), int(Kind::Extremes), int(Kind::Lasting)}));
        }

        // The real link alone: both agree.
        d = series_link_detail(pair(0.8, 0, 0), 0, 1, kNoStat);
        NEAR(d.link.corr, 0.784648043318, 1e-9);
        NEAR(d.link.by_size, 0.781482038797, 1e-9);
        QVERIFY(!d.link.swayed);
        QCOMPARE(kinds(d), (QVector<int>{int(Kind::Together), int(Kind::Response), int(Kind::Lasting)}));
    }

    void equal_changes_share_a_rank() {
        QVector<double> a = {0};
        QVector<double> b = {0};
        const QVector<double> e = noise(42, 5);
        for (int i = 0; i < 42; ++i) {
            a.append(a.last() + QVector<double>{1, 2, 2, 3, 3, 3, 4}[i % 7]);
            b.append(b.last() + e[i]);
        }
        const SeriesLinkDetail d = series_link_detail({series(QStringLiteral("a"), a, kStart, 1, SeriesKind::Points),
                                                       series(QStringLiteral("b"), b, kStart, 1, SeriesKind::Points)},
                                                      0, 1, kNoStat);
        QCOMPARE(d.link.lead, 0);
        NEAR(d.link.corr, -0.020069137924, 1e-9);
    }

    void says_what_a_pair_shows() {
        using Kind = LinkFact::Kind;
        const auto facts = [](const QVector<ContextSeries>& s, int a, int b) {
            return link_facts(series_link_detail(s, a, b, kNoStat), series_links(s, kNoStat));
        };
        const auto has = [](const QVector<LinkFact>& all, Kind kind) {
            for (const LinkFact& f : all) {
                if (f.kind == kind)
                    return true;
            }
            return false;
        };
        QVector<LinkFact> f = facts({follower(), rate()}, 0, 1);
        QCOMPARE(f.first().kind, Kind::Leads);
        QCOMPARE(f.first().n, 3);
        NEAR(f.first().a, 0.934455678967, 1e-9);
        NEAR(f.first().b, 0.062514503709, 1e-9);
        QCOMPARE(f.first().first, 1);
        QCOMPARE(f.first().then, 0);
        QVERIFY(has(f, Kind::Response));
        QVERIFY(has(f, Kind::Lasting));
        QVERIFY(!has(f, Kind::Unrelated)); // the lead is the link
        QVERIFY(!has(f, Kind::OneTheme));  // two series are no list

        f = facts({seasonal(1000, 1.003, 1, 7), seasonal(50, 1.001, 0.5, 8)}, 0, 1);
        QCOMPARE(f.size(), 1);
        QCOMPARE(f.first().kind, Kind::Unrelated); // and no slope for a link that is not there

        ContextSeries mirror = rate();
        for (QPointF& p : mirror.points)
            p.ry() = 10 - p.y();
        f = facts({rate(), mirror, rate()}, 0, 1);
        QCOMPARE(f.first().kind, Kind::Against);
        QVERIFY(has(f, Kind::OneTheme));
        QVERIFY(!has(f, Kind::Fading));

        // The matrix shows the same time only: a lead in another pair is said in words, whichever way round.
        f = facts({mirror, rate(), follower()}, 0, 1);
        int elsewhere = 0;
        for (const LinkFact& one : f) {
            if (one.kind != Kind::Elsewhere)
                continue;
            ++elsewhere;
            QCOMPARE(one.n, 3);
            QCOMPARE(one.then, 2);
            QVERIFY(one.first == 0 || one.first == 1);
            QVERIFY(one.first == 1 ? one.a > 0.9 : one.a < -0.9);
        }
        QCOMPARE(elsewhere, 2);
        f = facts({follower(), rate(), mirror}, 0, 1); // the one on screen is not repeated
        elsewhere = 0;
        for (const LinkFact& one : f)
            elsewhere += one.kind == Kind::Elsewhere ? 1 : 0;
        QCOMPARE(elsewhere, 1);

        // Together for ten years, then each goes its own way.
        ContextSeries leaver = rate();
        const QVector<double> own = noise(kMonths, 9);
        for (int i = 200; i < kMonths; ++i)
            leaver.points[i].ry() = leaver.points[i - 1].y() + 0.4 * own[i];
        f = facts({rate(), leaver}, 0, 1);
        QCOMPARE(f.first().kind, Kind::Together);
        QVERIFY(has(f, Kind::Fading));
        QVERIFY(!has(f, Kind::Lasting));

        ContextSeries short_one = rate();
        short_one.points.resize(10);
        f = facts({short_one, follower()}, 0, 1);
        QCOMPARE(f.size(), 1);
        QCOMPARE(f.first().kind, Kind::TooFew);
        QCOMPARE(f.first().n, 9);
        QVERIFY(link_facts(SeriesLinkDetail(), SeriesLinks()).isEmpty());
    }

    void names_without_what_they_share() {
        QCOMPARE(distinct_names({"Annual – Brazil – GDP growth", "Annual – Mexico – GDP growth"}),
                 (QStringList{"Brazil", "Mexico"}));
        QCOMPARE(distinct_names({"M1, Billions of dollars", "M2, Billions of dollars"}), (QStringList{"M1", "M2"}));
        QCOMPARE(distinct_names({"Euro area: HICP - monthly", "Euro area: Core - quarterly"}),
                 (QStringList{"HICP · monthly", "Core · quarterly"}));
        // Nothing would be left of one, or two would be the same: as they came.
        QCOMPARE(distinct_names({"Prices", "Prices, adjusted"}), (QStringList{"Prices", "Prices, adjusted"}));
        QCOMPARE(distinct_names({"Rate", "Rate"}), (QStringList{"Rate", "Rate"}));
        QCOMPARE(distinct_names({"year_10", "year_2"}), (QStringList{"year_10", "year_2"}));
        QCOMPARE(distinct_names({"Alone, here"}), QStringList{"Alone, here"});
        QVERIFY(distinct_names({}).isEmpty());
    }

    void odd_input_does_no_harm() {
        QVERIFY(series_links({}, kNoStat).links.isEmpty());
        QCOMPARE(series_links({rate()}, kNoStat).matrix.size(), 1);
        const SeriesLinks l = series_links({ContextSeries(), rate()}, kNoStat);
        QVERIFY(!l.links[0].usable());
        QVERIFY(std::isnan(l.independent));
        QCOMPARE(series_link_detail({rate()}, 0, 0, kNoStat).link.pairs, 0);
        QCOMPARE(series_link_detail({rate()}, 0, 5, kNoStat).link.a, -1);
        const ContextSeries flat =
            series(QStringLiteral("flat"), QVector<double>(kMonths, 2.0), kStart, 1, SeriesKind::Percent);
        QVERIFY(!series_links({flat, rate()}, kNoStat).links[0].usable()); // it never changes
    }
};

QTEST_APPLESS_MAIN(TstSeriesLinks)
#include "tst_series_links.moc"
