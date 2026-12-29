// How the workflow's analytics nodes read a history (PriceSeries.h): closes in time order, and how
// many of its rows make a day and a year.

#include "services/workflow/nodes/PriceSeries.h"

#include <QTest>

#include <cmath>

using namespace fincept::workflow;

namespace {

qint64 utc(const QDate& d, int hour, int minute = 0) {
    return QDateTime(d, QTime(hour, minute), QTimeZone::utc()).toSecsSinceEpoch();
}

/// Bars of a market that trades Monday to Friday between two UTC times.
QVector<qint64> weekday_sessions(QDate from, int days, int open_min, int close_min, int step_min, int lunch_from = -1,
                                 int lunch_to = -1) {
    QVector<qint64> out;
    for (int i = 0; i < days; ++i) {
        const QDate d = from.addDays(i);
        if (d.dayOfWeek() > 5)
            continue;
        for (int m = open_min; m < close_min; m += step_min) {
            if (m >= lunch_from && m < lunch_to)
                continue;
            out.append(utc(d, 0) + m * 60);
        }
    }
    return out;
}

} // namespace

class TstWorkflowPriceSeries : public QObject {
    Q_OBJECT

  private slots:
    void daily_and_longer() {
        const QDate monday(2026, 3, 2);
        // A year of daily bars, stamped at New York midnight (the hour moves with the clocks).
        QVector<qint64> daily;
        const QTimeZone new_york("America/New_York");
        for (int i = 0; i < 365; ++i) {
            const QDate d = monday.addDays(i);
            if (d.dayOfWeek() <= 5)
                daily.append(QDateTime(d, QTime(0, 0), new_york).toSecsSinceEpoch());
        }
        auto it = price_series::interval_of(daily);
        QVERIFY(it.known);
        QCOMPARE(it.bars_per_day, 1.0);
        QCOMPARE(it.bars_per_year(), 252.0);

        QVector<qint64> crypto, weekly, monthly;
        for (int i = 0; i < 60; ++i)
            crypto.append(utc(monday.addDays(i), 0));
        for (int i = 0; i < 60; ++i)
            weekly.append(utc(monday.addDays(7 * i), 0));
        for (int i = 0; i < 36; ++i)
            monthly.append(utc(QDate(2024, 1, 1).addMonths(i), 0));
        QCOMPARE(price_series::interval_of(crypto).bars_per_year(), 365.0);
        QVERIFY(qAbs(price_series::interval_of(weekly).bars_per_year() - 52.18) < 0.01);
        QVERIFY(qAbs(price_series::interval_of(monthly).bars_per_year() - 11.9) < 0.3);
        QVERIFY(qAbs(price_series::interval_of(weekly).bars_per_day - 0.207) < 0.001);

        // One special Saturday session a year is not a seven-day market.
        QVector<qint64> with_saturday = daily;
        with_saturday.append(utc(QDate(2026, 11, 7), 5));
        std::sort(with_saturday.begin(), with_saturday.end());
        QCOMPARE(price_series::interval_of(with_saturday).bars_per_year(), 252.0);
    }

    void markets_east_of_london() {
        // Riyadh trades from Sunday to Thursday; its midnight is 21:00 UTC of the day before. The Sunday bar
        // is no Saturday, and the market no coin.
        QVector<qint64> riyadh;
        const QTimeZone zone("Asia/Riyadh");
        for (int i = 0; i < 200; ++i) {
            const QDate d = QDate(2026, 3, 1).addDays(i);
            if (d.dayOfWeek() != 5 && d.dayOfWeek() != 6)
                riyadh.append(QDateTime(d, QTime(0, 0), zone).toSecsSinceEpoch());
        }
        QCOMPARE(price_series::interval_of(riyadh).bars_per_year(), 252.0);

        // The day of a bar, from Honolulu (UTC-10) to Auckland in summer (UTC+13).
        const qint64 day = QDate(1970, 1, 1).daysTo(QDate(2026, 1, 6));
        for (const char* name : {"Pacific/Honolulu", "America/New_York", "Europe/London", "Asia/Kolkata", "Asia/Tokyo",
                                 "Pacific/Auckland"})
            QCOMPARE(price_series::day_number(
                         QDateTime(QDate(2026, 1, 6), QTime(0, 0), QTimeZone(name)).toSecsSinceEpoch(), true),
                     day);
    }

    void series_are_lined_up_by_day() {
        // The same closes in Mumbai and New York, each with a holiday of its own.
        price_series::Series mumbai, new_york;
        for (int i = 0; i < 10; ++i) {
            const QDate d = QDate(2026, 1, 5).addDays(i);
            if (i != 3) {
                mumbai.times.append(QDateTime(d, QTime(0, 0), QTimeZone("Asia/Kolkata")).toSecsSinceEpoch());
                mumbai.closes.append(100 + i);
            }
            if (i != 7) {
                new_york.times.append(QDateTime(d, QTime(0, 0), QTimeZone("America/New_York")).toSecsSinceEpoch());
                new_york.closes.append(100 + i);
            }
        }
        const auto common = price_series::common_closes({mumbai, new_york});
        QVERIFY(common.has_value());
        QCOMPARE(common->at(0), (QVector<double>{100, 101, 102, 104, 105, 106, 108, 109}));
        QCOMPARE(common->at(1), common->at(0));
        QVERIFY(!price_series::common_closes({mumbai, price_series::Series{{1, 2, 3}, {}, {}}}).has_value());
    }

    void intraday() {
        const QDate monday(2026, 3, 2);
        // New York 14:30 - 21:00 UTC.
        QCOMPARE(price_series::interval_of(weekday_sessions(monday, 30, 870, 1260, 5)).bars_per_day, 78.0);
        QCOMPARE(price_series::interval_of(weekday_sessions(monday, 30, 870, 1260, 60)).bars_per_day, 7.0);
        QCOMPARE(price_series::interval_of(weekday_sessions(monday, 30, 870, 1260, 5)).bars_per_year(), 78.0 * 252);
        // Two bars a day, four hours apart.
        QCOMPARE(price_series::interval_of(weekday_sessions(monday, 30, 870, 1260, 240)).bars_per_day, 2.0);
        // Tokyo 00:00 - 06:30 UTC with a lunch break.
        QCOMPARE(price_series::interval_of(weekday_sessions(monday, 30, 0, 390, 30, 150, 210)).bars_per_day, 11.0);
        // Sydney crosses midnight UTC (23:00 - 05:00).
        QVector<qint64> sydney;
        for (int i = 0; i < 28; ++i) {
            const QDate d = monday.addDays(i - 1);
            if (d.dayOfWeek() == 5 || d.dayOfWeek() == 6)
                continue;
            for (int h = 0; h < 6; ++h)
                sydney.append(utc(d, 23) + h * 3600);
        }
        QCOMPARE(price_series::interval_of(sydney).bars_per_day, 6.0);
        QCOMPARE(price_series::interval_of(sydney).days_per_year, 252.0);

        // One day alone is all the data there is.
        QCOMPARE(price_series::interval_of(weekday_sessions(monday, 1, 870, 1260, 1)).bars_per_day, 390.0);
        // The first and last day are cut off in most requests.
        auto cut = weekday_sessions(monday, 5, 870, 1260, 5);
        cut = cut.mid(60, cut.size() - 100);
        QCOMPARE(price_series::interval_of(cut).bars_per_day, 78.0);
    }

    void around_the_clock() {
        const QDate monday(2026, 3, 2);
        QVector<qint64> crypto, fx;
        for (int h = 0; h < 24 * 14; ++h)
            crypto.append(utc(monday, 0) + h * 3600);
        QCOMPARE(price_series::interval_of(crypto).bars_per_day, 24.0);
        QCOMPARE(price_series::interval_of(crypto).bars_per_year(), 24.0 * 365);
        // Sunday 22:00 to Friday 22:00 UTC.
        for (int week = 0; week < 3; ++week) {
            for (int h = 0; h < 5 * 24; ++h)
                fx.append(utc(monday.addDays(7 * week - 1), 22) + h * 3600);
        }
        QCOMPARE(price_series::interval_of(fx).bars_per_day, 24.0);
        QCOMPARE(price_series::interval_of(fx).days_per_year, 252.0);
    }

    void unknown_without_times() {
        QVERIFY(!price_series::interval_of({}).known);
        QVERIFY(!price_series::interval_of({1, 2}).known);
        QVERIFY(!price_series::interval_of({5, 5, 5, 5}).known);
        QCOMPARE(price_series::interval_of({}).bars_per_year(), 252.0);
    }

    void time_of_a_row() {
        using price_series::row_time;
        const qint64 t = utc(QDate(2026, 3, 2), 14, 30);
        QCOMPARE(row_time({{"timestamp", double(t)}}).value(), t);
        QCOMPARE(row_time({{"timestamp", double(t) * 1000}}).value(), t);
        QCOMPARE(row_time({{"date", "2026-03-02T14:30:00"}}).value(), t);
        QCOMPARE(row_time({{"date", "2026-03-02 14:30:00"}}).value(), t);
        QCOMPARE(row_time({{"datetime", "2026-03-02T20:00:00+05:30"}}).value(), t);
        QCOMPARE(row_time({{"date", "2026-03-02"}}).value(), utc(QDate(2026, 3, 2), 0));
        QVERIFY(!row_time({{"date", "soon"}}));
        QVERIFY(!row_time({{"timestamp", 0}}));
        QVERIFY(!row_time({}));
    }

    void rows() {
        const auto row = [](int day, double close) {
            return QJsonObject{{"timestamp", double(utc(QDate(2026, 3, day), 0))}, {"close", close}};
        };
        // Newest first is turned round: 100 -> 110 is a gain.
        const auto s = price_series::read(QJsonArray{row(5, 110.0), row(4, 105.0), row(3, 102.0), row(2, 100.0)});
        QCOMPARE(s.closes, (QVector<double>{100, 102, 105, 110}));
        QVERIFY(s.interval.known);
        // Other names for the price; rows without one are left out.
        QCOMPARE(price_series::read(QJsonArray{QJsonObject{{"Close", 5.0}}, QJsonObject{{"price", 6.0}},
                                               QJsonObject{{"volume", 7.0}}, QJsonObject{{"close", QJsonValue()}}})
                     .closes,
                 (QVector<double>{5, 6}));
        // Bare numbers: in the order given, taken as daily.
        const auto bare = price_series::read(QJsonArray{3.0, 2.0, 0.0, 1.0});
        QCOMPARE(bare.closes, (QVector<double>{3, 2, 1}));
        QVERIFY(!bare.interval.known);
        QVERIFY(price_series::read(QJsonValue()).closes.isEmpty());
        // One row without a time: the order cannot be told, so it stays as given.
        QCOMPARE(price_series::read(QJsonArray{row(5, 110.0), QJsonObject{{"close", 1.0}}, row(2, 100.0)}).closes,
                 (QVector<double>{110, 1, 100}));
    }

    void interval_of_return_rows() {
        QJsonArray weekly;
        for (int i = 0; i < 10; ++i)
            weekly.append(
                QJsonObject{{"date", QDate(2026, 3, 2).addDays(7 * i).toString(Qt::ISODate)}, {"return", 0.01}});
        QVERIFY(qAbs(price_series::interval_of_rows(weekly).bars_per_year() - 52.18) < 0.01);
        weekly.append(QJsonObject{{"return", 0.02}});
        QVERIFY(!price_series::interval_of_rows(weekly).known);
        QVERIFY(!price_series::interval_of_rows({0.01, 0.02}).known);
    }

    void information_ratio() {
        // The asset gains 1% and 0% in turn, the benchmark a steady 0.1%: active +0.9%, -0.1%, ...
        price_series::Series asset, benchmark;
        double a = 100;
        double b = 50;
        int n = 0;
        for (int i = 0; n < 41; ++i) {
            const QDate d = QDate(2026, 3, 2).addDays(i);
            if (d.dayOfWeek() > 5)
                continue;
            if (n > 0) {
                a *= n % 2 ? 1.01 : 1.0;
                b *= 1.001;
            }
            ++n;
            asset.times.append(utc(d, 5)); // New York midnight
            asset.closes.append(a);
            benchmark.times.append(utc(d, 5));
            benchmark.closes.append(b);
        }
        asset.interval = price_series::interval_of(asset.times);
        const auto ir = price_series::information_ratio(asset, benchmark);
        QVERIFY(ir.has_value());
        // mean 0.4%, deviation 0.5%, over 252 days.
        QVERIFY2(qAbs(*ir - 0.8 * std::sqrt(252.0)) < 1e-9, qPrintable(QString::number(*ir)));

        // A benchmark whose midnight is 18:30 UTC of the day before is still the same day.
        price_series::Series mumbai = benchmark;
        for (qint64& t : mumbai.times)
            t -= 5 * 3600 + 19800;
        QCOMPARE(price_series::information_ratio(asset, mumbai).value(), *ir);

        // Holidays of either one join into a longer return of both.
        price_series::Series holiday = benchmark;
        holiday.times.removeAt(10);
        holiday.closes.removeAt(10);
        QVERIFY(qAbs(price_series::information_ratio(asset, holiday).value() - *ir) < 0.6);

        // The same series, too few common days, no dates.
        QVERIFY(!price_series::information_ratio(asset, asset));
        price_series::Series brief = benchmark;
        brief.times = brief.times.mid(0, 20);
        brief.closes = brief.closes.mid(0, 20);
        QVERIFY(!price_series::information_ratio(asset, brief));
        QVERIFY(!price_series::information_ratio({asset.closes, {}, {}}, benchmark));
    }
};

QTEST_APPLESS_MAIN(TstWorkflowPriceSeries)
#include "tst_workflow_price_series.moc"
