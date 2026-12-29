// The trade journal's figures: which trades are looked at and what they add up to (JournalStats).

#include "services/trade_journal/JournalStats.h"

#include <QTest>

using namespace fincept::services::journal;
using fincept::trading::ProductType;

namespace {

constexpr int kIst = 19800;

qint64 ist(const QString& time) {
    QDateTime t = QDateTime::fromString(time, QStringLiteral("yyyy-MM-dd HH:mm"));
    t.setTimeZone(QTimeZone::fromSecondsAheadOfUtc(kIst));
    return t.toMSecsSinceEpoch();
}

Trade closed(const char* opened, const char* closed_at, double net, const char* symbol = "TCS") {
    Trade t;
    t.account_id = QStringLiteral("a1");
    t.symbol = QString::fromLatin1(symbol);
    t.currency = QStringLiteral("INR");
    t.state = TradeState::Closed;
    t.utc_offset_s = kIst;
    t.opened_ms = ist(QString::fromLatin1(opened));
    t.closed_ms = ist(QString::fromLatin1(closed_at));
    t.net = net;
    t.charges = 5;
    t.gross = net + 5;
    return t;
}

QVector<Trade> sample() {
    return {closed("2026-12-01 09:20", "2026-12-01 10:20", 100),  closed("2026-12-01 11:20", "2026-12-02 11:20", -50),
            closed("2026-12-02 09:20", "2026-12-03 10:20", -25),  closed("2026-12-03 09:20", "2026-12-04 10:20", 200),
            closed("2026-12-04 09:20", "2026-12-07 10:20", -300), closed("2026-12-07 09:20", "2026-12-07 10:21", 0)};
}

} // namespace

class TstJournalStats : public QObject {
    Q_OBJECT

  private slots:
    void what_trades_add_up_to() {
        const Stats s = statistics(sample());
        QCOMPARE(s.trades, 6);
        QCOMPARE(s.wins, 2);
        QCOMPARE(s.losses, 3); // one ended at zero
        QCOMPARE(s.net, -75.0);
        QCOMPARE(s.gross, -45.0);
        QCOMPARE(s.charges, 30.0);
        QCOMPARE(s.win_rate(), 2.0 / 6.0);
        QCOMPARE(s.average_win(), 150.0);
        QCOMPARE(s.average_loss(), -125.0);
        QCOMPARE(s.expectancy(), -12.5);
        QCOMPARE(s.profit_factor(), 0.8);
        QCOMPARE(s.largest_win, 200.0);
        QCOMPARE(s.largest_loss, -300.0);
        QCOMPARE(s.losing_run, 2);
        // From 225 after the fourth trade to -75.
        QCOMPARE(s.drawdown, -300.0);
        QCOMPARE(s.drawdown_from_ms, ist("2026-12-04 10:20"));
        QCOMPARE(s.drawdown_to_ms, ist("2026-12-07 10:20"));
        QVERIFY(s.few());
    }

    // The order of the list does not matter, the order in time does.
    void in_the_order_they_were_closed() {
        QVector<Trade> t = sample();
        std::reverse(t.begin(), t.end());
        QCOMPARE(statistics(t).drawdown, -300.0);
        QCOMPARE(statistics(t).losing_run, 2);
        QCOMPARE(curve(t).first().net, 100.0);
    }

    // A first trade that loses is a drawdown too: the result starts at zero.
    void a_loss_at_the_start() {
        const Stats s = statistics({closed("2026-12-01 09:20", "2026-12-01 10:20", -40)});
        QCOMPARE(s.drawdown, -40.0);
        QCOMPARE(s.drawdown_from_ms, ist("2026-12-01 09:20"));
        QVERIFY(std::isnan(s.average_win()));
        QCOMPARE(s.profit_factor(), 0.0);
    }

    void nothing_to_add_up() {
        const Stats s = statistics({});
        QCOMPARE(s.trades, 0);
        for (const double v : {s.win_rate(), s.average_win(), s.average_loss(), s.expectancy(), s.profit_factor(),
                               s.average_held_ms(), s.average_r()})
            QVERIFY(std::isnan(v));
        QVERIFY(std::isnan(
            statistics({closed("2026-12-01 09:20", "2026-12-01 10:20", 40)}).profit_factor())); // no loss yet
        QVERIFY(curve({}).isEmpty() && by_day({}).isEmpty() && group_by({}, GroupBy::Symbol).isEmpty());
    }

    void trades_without_a_result_are_left_out_and_counted() {
        QVector<Trade> t = sample();
        Trade open = closed("2026-12-08 09:20", "2026-12-08 10:20", 70);
        open.state = TradeState::Open;
        Trade unseen = closed("2026-12-08 09:20", "2026-12-08 10:20", 0);
        unseen.state = TradeState::EntryMissing;
        unseen.net = unseen.gross = kNoValue;
        Trade unsized = closed("2026-12-08 09:20", "2026-12-08 10:20", 0);
        unsized.net = unsized.gross = kNoValue;
        t << open << unseen << unsized;
        QCOMPARE(statistics(t).trades, 6);
        QCOMPARE(statistics(t).net, -75.0);
        QCOMPARE(by_day(t).size(), 5);
        const LeftOut left = count_left_out(t);
        QCOMPARE(left.open, 1);
        QCOMPARE(left.open_booked, 70.0);
        QCOMPARE(left.entry_missing, 1);
        QCOMPARE(left.size_unknown, 1);
    }

    void holding_time_and_r() {
        QVector<Trade> t = sample();
        t[0].r_multiple = 2;
        t[1].r_multiple = -1;
        t[2].times_known = false;
        t.resize(3);
        const Stats s = statistics(t);
        QCOMPARE(s.average_r(), 0.5);
        QCOMPARE(s.average_held_ms(), (1 + 24) / 2.0 * 3600'000);
    }

    void groups() {
        QVector<Trade> t = sample();
        t[0].note.setup = t[3].note.setup = QStringLiteral("breakout");
        t[1].symbol = QStringLiteral("NIFTY29DEC2625000CE");
        t[2].symbol = QStringLiteral("NIFTY29DEC2625100PE");
        t[4].is_long = false;
        t[5].account_id = QStringLiteral("a2");
        t[5].product = ProductType::Intraday;
        const auto keys = [](const QVector<Group>& g) {
            QStringList out;
            for (const Group& one : g)
                out << one.key;
            return out;
        };
        const auto setups = group_by(t, GroupBy::Setup);
        QCOMPARE(keys(setups), QStringList({"breakout", ""})); // best first
        QCOMPARE(setups[0].stats.net, 300.0);
        QCOMPARE(setups[1].stats.net, -375.0);
        QCOMPARE(keys(group_by(t, GroupBy::Symbol)), QStringList({"TCS", "NIFTY"}));
        QCOMPARE(keys(group_by(t, GroupBy::Side)), QStringList({"long", "short"}));
        QCOMPARE(keys(group_by(t, GroupBy::Weekday)), QStringList({"1", "2", "3", "4", "5"})); // Monday first
        QCOMPARE(group_by(t, GroupBy::Weekday)[0].stats.trades, 2);
        QCOMPARE(keys(group_by(t, GroupBy::Hour)), QStringList({"09", "11"})); // on the exchange's clock
        QCOMPARE(keys(group_by(t, GroupBy::Product)), QStringList({"intraday", ""}));
        QCOMPARE(keys(group_by(t, GroupBy::Account)), QStringList({"a2", "a1"}));
        QCOMPARE(keys(group_by(t, GroupBy::Month)), QStringList({"2026-12"}));
        // Whatever the grouping, nothing gets lost.
        for (const GroupBy by : {GroupBy::Setup, GroupBy::Symbol, GroupBy::Side, GroupBy::Weekday, GroupBy::Hour,
                                 GroupBy::Product, GroupBy::Account, GroupBy::Month}) {
            double net = 0;
            int trades = 0;
            for (const Group& g : group_by(t, by)) {
                net += g.stats.net;
                trades += g.stats.trades;
            }
            QCOMPARE(trades, 6);
            QCOMPARE(net, -75.0);
        }
    }

    void the_running_result() {
        const auto points = curve(sample());
        QCOMPARE(points.size(), 6);
        QCOMPARE(points[3].net, 225.0);
        QCOMPARE(points[3].gross, 245.0);
        QCOMPARE(points[3].drawdown, 0.0);
        QCOMPARE(points[4].drawdown, -300.0);
        QCOMPARE(points.last().net, statistics(sample()).net);
    }

    void the_calendar() {
        const auto days = by_day(sample());
        QCOMPARE(days.size(), 5);
        QCOMPARE(days[QDate(2026, 12, 7)].trades, 2);
        QCOMPARE(days[QDate(2026, 12, 7)].net, -300.0);
        QCOMPARE(days[QDate(2026, 12, 7)].wins, 0);
        // Closed at 00:30 in India: that is still the day before in London.
        QCOMPARE(by_day({closed("2026-12-01 09:20", "2026-12-02 00:30", 1)}).firstKey(), QDate(2026, 12, 2));
    }

    void periods() {
        const QDate day(2027, 2, 10); // a Wednesday
        const auto range = [&day](Period p) { return period_days(p, day); };
        QCOMPARE(range(Period::Today), qMakePair(day, day));
        QCOMPARE(range(Period::Week), qMakePair(QDate(2027, 2, 8), QDate(2027, 2, 14)));
        QCOMPARE(range(Period::Month), qMakePair(QDate(2027, 2, 1), QDate(2027, 2, 28)));
        QCOMPARE(range(Period::Quarter), qMakePair(QDate(2027, 1, 1), QDate(2027, 3, 31)));
        QCOMPARE(range(Period::FinancialYear), qMakePair(QDate(2026, 4, 1), QDate(2027, 3, 31)));
        QCOMPARE(range(Period::Year), qMakePair(QDate(2027, 1, 1), QDate(2027, 12, 31)));
        QVERIFY(!range(Period::All).first.isValid());
        QCOMPARE(period_days(Period::FinancialYear, QDate(2026, 4, 1)).first, QDate(2026, 4, 1));
        QCOMPARE(period_days(Period::FinancialYear, QDate(2026, 3, 31)).first, QDate(2025, 4, 1));
    }

    void filters() {
        QVector<Trade> t = sample();
        t[1].note.setup = QStringLiteral("Opening range");
        t[2].note.tags = QStringList{"news", "late-entry"};
        t[3].currency = QStringLiteral("USD");
        Trade open = closed("2026-11-20 09:20", "2026-12-08 10:20", 70);
        open.state = TradeState::Open;
        t << open;
        Filter f;
        f.now_ms = ist("2026-12-07 15:00");
        QCOMPARE(filter(t, f).size(), 7);
        f.period = Period::Today;
        QCOMPARE(filter(t, f).size(), 3); // two closed today, and the open one
        f.period = Period::Custom;
        f.from = QDate(2026, 12, 2);
        f.to = QDate(2026, 12, 3);
        QCOMPARE(filter(t, f).size(), 3);
        f.to = QDate(2026, 11, 30);
        f.from = QDate(2026, 11, 1);
        QCOMPARE(filter(t, f).size(), 1); // held in November, sold in December: only the open one
        f.to = QDate(2026, 11, 1);
        QCOMPARE(filter(t, f).size(), 0);
        f = {};
        f.text = QStringLiteral("tcs opening");
        QCOMPARE(filter(t, f).size(), 1);
        f.text = QStringLiteral("#late");
        QCOMPARE(filter(t, f).size(), 1);
        f.text = QStringLiteral("#opening"); // a setup is no tag
        QCOMPARE(filter(t, f).size(), 0);
        f.text.clear();
        f.currency = QStringLiteral("USD");
        QCOMPARE(filter(t, f).size(), 1);
        QCOMPARE(currencies(t), QStringList({"INR", "USD"}));
    }
};

QTEST_APPLESS_MAIN(TstJournalStats)
#include "tst_journal_stats.moc"
