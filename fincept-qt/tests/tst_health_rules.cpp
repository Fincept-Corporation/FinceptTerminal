// src/core/HealthRules.h — what the terminal tells about its data, in which order, and what it offers.

#include "core/HealthRules.h"

#include <QTest>

using fincept::HealthFacts;
using fincept::HealthIssue;
using fincept::HealthRules;
using Fix = fincept::HealthIssue::Fix;
using Level = fincept::HealthIssue::Level;

namespace {

QStringList ids(const HealthFacts& f) {
    QStringList out;
    for (const HealthIssue& i : HealthRules::issues(f))
        out << (i.level == Level::Problem ? QStringLiteral("!") : QString()) + i.id;
    return out;
}

/// Yahoo has been silent for a while and most prices are old.
HealthFacts no_answer() {
    HealthFacts f;
    f.now_ms = 10'000'000;
    f.market_problem = QStringLiteral("Yahoo Finance does not answer");
    f.market_since_ms = f.now_ms - 120'000;
    f.prices = 40;
    f.old_prices = 12;
    f.oldest_price = QStringLiteral("10:12");
    return f;
}

} // namespace

class TstHealthRules : public QObject {
    Q_OBJECT
  private slots:

    void all_well_says_nothing() {
        QVERIFY(ids({}).isEmpty());
        HealthFacts f;
        f.prices = 40;
        f.elsewhere_prices = 3;
        f.has_stand_in = true;
        QVERIFY(ids(f).isEmpty());
    }

    void a_problem_with_prices_says_what_it_means() {
        HealthFacts f = no_answer();
        QCOMPARE(ids(f), QStringList{QStringLiteral("!market")});
        HealthIssue i = HealthRules::issues(f).first();
        QCOMPARE(i.state, QStringLiteral("NO ANSWER"));
        QVERIFY2(i.detail.contains(QStringLiteral("12 of 40 prices in use are old, the oldest from 10:12.")),
                 qPrintable(i.detail));
        // Nobody could be asked instead: offer that.
        QCOMPARE(i.fix, Fix::OpenSettings);
        QCOMPARE(i.target, QStringLiteral("data_sources"));

        f.market_limited = true;
        f.has_stand_in = true;
        f.elsewhere_prices = 28;
        i = HealthRules::issues(f).first();
        QCOMPARE(i.state, QStringLiteral("LIMITED"));
        QVERIFY(i.detail.contains(QStringLiteral("28 come from another source")));
        QCOMPARE(i.fix, Fix::None);

        // Every price is current all the same: worth knowing, not worth a warning.
        f.old_prices = 0;
        QCOMPARE(ids(f), QStringList{QStringLiteral("market")});
    }

    void one_failed_request_is_not_worth_a_word() {
        HealthFacts f = no_answer();
        f.old_prices = 0;
        f.market_since_ms = f.now_ms - 5'000;
        QVERIFY(ids(f).isEmpty());
    }

    void single_old_prices_are_a_note() {
        HealthFacts f = no_answer();
        f.market_problem.clear();
        QCOMPARE(ids(f), QStringList{QStringLiteral("prices")});
    }

    void one_cause_is_told_not_its_consequences() {
        HealthFacts f = no_answer();
        f.offline = QStringLiteral("No internet connection since 10:42");
        QCOMPARE(ids(f), QStringList{QStringLiteral("!offline")});
        QCOMPARE(HealthRules::issues(f).first().title, f.offline);
        QCOMPARE(HealthRules::issues(f).first().focus, QStringLiteral("proxyPanel"));

        f.offline.clear();
        f.python_damaged = true;
        f.python_problem = QStringLiteral("numpy cannot be loaded");
        QCOMPARE(ids(f), QStringList{QStringLiteral("!python")});
        const HealthIssue i = HealthRules::issues(f).first();
        QCOMPARE(i.fix, Fix::RepairPython);
        QVERIFY(i.detail.startsWith(f.python_problem));

        f.python_repairing = true; // on its way
        QCOMPARE(ids(f), QStringList{QStringLiteral("python")});
        QCOMPARE(HealthRules::issues(f).first().fix, Fix::None);
    }

    void problems_come_before_notes() {
        HealthFacts f;
        f.brokers = {{QStringLiteral("Zerodha"), true, {}},
                     {QStringLiteral("Alpaca"), false, QStringLiteral("HTTP 500")}};
        f.backup_problem = QStringLiteral("disk full");
        f.refused_keys = {
            {QStringLiteral("Finnhub"), QStringLiteral("FINNHUB_API_KEY"), QStringLiteral("Invalid API key")}};
        QCOMPARE(ids(f), (QStringList{QStringLiteral("!key:FINNHUB_API_KEY"), QStringLiteral("!broker:Alpaca"),
                                      QStringLiteral("broker:Zerodha"), QStringLiteral("backup")}));
        const HealthIssue key = HealthRules::issues(f).first();
        QCOMPARE(key.target, QStringLiteral("credentials"));
        QCOMPARE(key.focus, QStringLiteral("FINNHUB_API_KEY"));
        QVERIFY(key.detail.startsWith(QStringLiteral("Invalid API key")));
    }

    void every_issue_can_be_read() {
        HealthFacts f = no_answer();
        f.brokers = {{QStringLiteral("Zerodha"), true, {}}, {QStringLiteral("Alpaca"), false, {}}};
        f.backup_problem = QStringLiteral("disk full");
        f.refused_keys = {{QStringLiteral("Tiingo"), QStringLiteral("TIINGO_API_KEY"), {}}};
        for (const HealthIssue& i : HealthRules::issues(f)) {
            QVERIFY(!i.what.isEmpty() && !i.state.isEmpty() && !i.title.isEmpty() && !i.detail.isEmpty());
            QVERIFY2(!i.title.endsWith(QLatin1Char('.')), qPrintable(i.title));
            QCOMPARE(i.fix == Fix::None, i.fix_label.isEmpty());
        }
    }
};

QTEST_APPLESS_MAIN(TstHealthRules)
#include "tst_health_rules.moc"
