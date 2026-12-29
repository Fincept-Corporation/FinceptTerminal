// What the one-shot scanner, the background watches and the live universe scan share:
//   * src/algo_engine/RuleReport.h  what an evaluation says, comparison by comparison,
//   * src/algo_engine/ScanRules.h   the history the rules need, the exchange, when a match is new,
//   * src/algo_engine/SymbolScan.h  one symbol of a live scan.
// NSE: 09:15-15:30 IST. 2025-06-16 is a Monday without holidays around it.

#include "algo_engine/SymbolScan.h"
#include "core/market/MarketSessions.h"
#include "services/algo_trading/AlgoTradingTypes.h"

#include <QTest>
#include <QTimeZone>

#include <cmath>

using namespace fincept::algo;

namespace {

const fincept::core::market::Venue* sr_nse() {
    return fincept::core::market::venue_by_code(QStringLiteral("NSE"));
}

// Exchange-local time of 2025-06-16 as epoch milliseconds.
int64_t sr_ist(int h, int m, int s = 0) {
    return QDateTime(QDate(2025, 6, 16), QTime(h, m, s), QTimeZone("Asia/Kolkata")).toMSecsSinceEpoch();
}

QJsonObject sr_leaf(const QString& indicator, const QString& op, double value, const QJsonObject& params = {}) {
    return {{"indicator", indicator}, {"params", params},        {"field", "value"},
            {"operator", op},         {"compare_mode", "value"}, {"value", value}};
}

QJsonObject sr_group(const QJsonArray& children, const QString& logic, bool negate = false) {
    return {{"type", "group"}, {"logic", logic}, {"negate", negate}, {"children", children}};
}

// Five-minute bars from 09:15 on, with these closes and a volume of 100 each.
QVector<OhlcvCandle> sr_bars(const QVector<double>& closes) {
    QVector<OhlcvCandle> out;
    for (const double close : closes) {
        OhlcvCandle bar;
        bar.open_time = sr_ist(9, 15) + int64_t(out.size()) * 300'000;
        bar.close_time = bar.open_time + 300'000;
        bar.open = bar.close = close;
        bar.high = close + 1;
        bar.low = close - 1;
        bar.volume = 100;
        bar.is_closed = true;
        out.append(bar);
    }
    stamp_session_dates(out, sr_nse());
    return out;
}

constexpr int64_t kCooldownMs = 10 * 60'000;

// One symbol of a scan with these rules. Quotes arrive the moment they are stamped.
struct SrScan {
    SymbolScan::Rules rules;
    SymbolScan symbol;

    SrScan(const QJsonArray& conditions, const QString& timeframe = QStringLiteral("5m"))
        : rules(conditions, QStringLiteral("AND"), timeframe, kCooldownMs),
          symbol(QStringLiteral("X"), timeframe, 250, sr_nse()) {}

    std::optional<QString> after(double price, int64_t ms, double day_volume = 0) {
        symbol.quote(price, day_volume, ms, ms);
        return symbol.new_match(rules, ms);
    }
};

const QString kAbove100 = QStringLiteral("Close > 100");

} // namespace

class TstAlgoScanRules : public QObject {
    Q_OBJECT

  private slots:
    // ── RuleReport ──────────────────────────────────────────────────────────

    void the_comparisons_come_in_the_evaluators_order() {
        const QJsonArray rules{sr_leaf("CLOSE", ">", 1),
                               sr_group({sr_leaf("OPEN", ">", 2), sr_group({sr_leaf("HIGH", ">", 3)}, "OR")}, "AND"),
                               sr_group({}, "AND"), sr_leaf("LOW", ">", 4)};
        const auto leaves = report::rule_leaves(rules);
        const auto all = ConditionEvaluator::evaluate_group(rules, "OR", sr_bars({10, 11, 12}), true);
        QCOMPARE(leaves.size(), 4);
        QCOMPARE(all.details.size(), leaves.size());
        for (int i = 0; i < leaves.size(); ++i)
            QCOMPARE(all.details[i].indicator, leaves[i].value("indicator").toString());
    }

    void a_match_names_what_holds_data() {
        QTest::addColumn<QJsonArray>("rules");
        QTest::addColumn<QString>("logic");
        QTest::addColumn<QStringList>("texts");
        const QJsonObject above = sr_leaf("CLOSE", ">", 100), below = sr_leaf("CLOSE", "<", 100);
        const QJsonObject slow = sr_leaf("SMA", ">", 1, {{"period", 50}});
        // The last close is 90.
        QTest::newRow("both of an AND") << QJsonArray{below, sr_leaf("LOW", "<", 100)} << "AND"
                                        << QStringList{"Close < 100", "Low < 100"};
        QTest::newRow("one of an OR") << QJsonArray{above, below} << "OR" << QStringList{"Close < 100"};
        QTest::newRow("under a NOT") << QJsonArray{sr_group({above}, "AND", true)} << "AND"
                                     << QStringList{"not (Close > 100)"};
        QTest::newRow("met under a NOT holds nothing")
            << QJsonArray{sr_group({below}, "AND", true)} << "AND" << QStringList{};
        QTest::newRow("no data holds nothing, under a NOT either")
            << QJsonArray{slow, sr_group({slow}, "AND", true)} << "OR" << QStringList{};
    }

    void a_match_names_what_holds() {
        QFETCH(QJsonArray, rules);
        QFETCH(QString, logic);
        QFETCH(QStringList, texts);
        const auto all = ConditionEvaluator::evaluate_group(rules, logic, sr_bars({110, 105, 90}), true);
        QCOMPARE(report::holding_texts(report::rule_leaves(rules), all), texts);
        QCOMPARE(all.triggered, !texts.isEmpty());
    }

    void an_undecided_rule_says_what_is_missing() {
        const auto few =
            ConditionEvaluator::evaluate_group({sr_leaf("SMA", ">", 1, {{"period", 50}})}, "AND", sr_bars({1, 2, 3}));
        QVERIFY(few.unknown);
        QVERIFY2(report::undecided_reason(few).startsWith("SMA: "), qPrintable(report::undecided_reason(few)));
        const auto enough = ConditionEvaluator::evaluate_group({sr_leaf("CLOSE", ">", 1)}, "AND", sr_bars({1, 2, 3}));
        QCOMPARE(report::undecided_reason(enough), QString());
    }

    // ── History ─────────────────────────────────────────────────────────────

    void bars_needed_are_enough_for_every_indicator_data() {
        QTest::addColumn<QJsonObject>("rule");
        for (const auto& def : fincept::services::algo::algo_indicators()) {
            for (const double scale : {1.0, 2.0}) {
                QJsonObject params;
                for (const auto& p : def.params)
                    params[p.name] = std::min(p.max, p.def * scale);
                for (const QString& field : def.fields) {
                    QJsonObject rule = sr_leaf(def.id, "rising", 0, params);
                    rule["field"] = field;
                    QTest::addRow("%s %s x%g", qPrintable(def.id), qPrintable(field), scale) << rule;
                }
            }
        }
    }

    void bars_needed_are_enough_for_every_indicator() {
        QFETCH(QJsonObject, rule);
        // No indicator has a value on a single bar, so the change of a bare price takes three.
        const int needed = std::max(scan::bars_needed({rule}), 3);
        QVector<double> closes;
        for (int i = 0; i < needed; ++i)
            closes << 100 + 10 * std::sin(i * 0.4) + 0.1 * i;
        const auto result = ConditionEvaluator::evaluate_group({rule}, "AND", sr_bars(closes));
        QVERIFY2(!result.unknown,
                 qPrintable(QStringLiteral("%1 bars: %2").arg(needed).arg(report::undecided_reason(result))));
    }

    void rules_are_evaluated_on_enough_history() {
        QCOMPARE(scan::bars_needed({sr_leaf("CLOSE", ">", 100)}), 2);
        QCOMPARE(scan::history_bars({sr_leaf("CLOSE", ">", 100)}), 250);
        QCOMPARE(scan::history_bars({sr_leaf("EMA", ">", 1, {{"period", 200}})}), 499);
        // VWAP adds up from the open: the whole session, on either side and in a group.
        QCOMPARE(scan::history_bars({sr_leaf("VWAP", ">", 100)}), 500);
        QJsonObject below_vwap = sr_leaf("CLOSE", "<", 0);
        below_vwap["compare_mode"] = "indicator";
        below_vwap["compare_indicator"] = "VWAP";
        QCOMPARE(scan::history_bars({sr_group({below_vwap}, "OR")}), 500);
        below_vwap["compare_mode"] = "value"; // what was compared with before is not a rule
        QCOMPARE(scan::history_bars({below_vwap}), 250);
    }

    void history_days_hold_the_bars_data() {
        QTest::addColumn<QString>("timeframe");
        QTest::addColumn<int>("bars");
        QTest::addColumn<int>("days");
        QTest::newRow("1m") << "1m" << 250 << 7;
        QTest::newRow("5m") << "5m" << 250 << 13;
        QTest::newRow("live is 5m") << "live" << 250 << 13;
        QTest::newRow("15m") << "15m" << 250 << 28;
        QTest::newRow("30m") << "30m" << 250 << 52;
        QTest::newRow("1h") << "1h" << 250 << 99;
        QTest::newRow("4h") << "4h" << 250 << 379;
        QTest::newRow("1d") << "1d" << 250 << 379;
        QTest::newRow("1d, slow") << "1d" << 499 << 753;
    }

    void history_days_hold_the_bars() {
        QFETCH(QString, timeframe);
        QFETCH(int, bars);
        QFETCH(int, days);
        QCOMPARE(scan::history_days(bars, timeframe), days);
    }

    void a_stored_scan_names_its_exchange_data() {
        QTest::addColumn<QString>("universe");
        QTest::addColumn<QString>("given");
        QTest::addColumn<QString>("exchange");
        QTest::newRow("all of one") << "BSE_EQ" << "" << "BSE";
        QTest::newRow("the market it covers wins") << "NSE_EQ" << "NYSE" << "NSE";
        QTest::newRow("NIFTY") << "NIFTY50" << "" << "NSE";
        QTest::newRow("a list that says so") << "CUSTOM" << "XETRA" << "XETRA";
        QTest::newRow("typed symbols") << "" << "" << "";
        QTest::newRow("no exchange in it") << "_EQ" << "" << "";
    }

    void a_stored_scan_names_its_exchange() {
        QFETCH(QString, universe);
        QFETCH(QString, given);
        QFETCH(QString, exchange);
        QJsonObject actions{{"toast", true}};
        if (!given.isEmpty())
            actions["exchange"] = given;
        QCOMPARE(scan::named_exchange(universe, actions), exchange);
    }

    // ── What a scan covers ──────────────────────────────────────────────────

    void coverage_says_what_is_not_evaluated() {
        scan::Coverage c;
        QVERIFY(c.complete()); // nothing asked yet
        c.decided = 47;
        QVERIFY(c.complete());
        c.unpriced = 2;
        c.undecided = 1;
        c.why = "INFY: SMA: 3 of %1 bars";
        QVERIFY(!c.complete());
        QCOMPARE(c.total(), 50);
        QCOMPARE(scan::coverage_text(c), QStringLiteral("47 of 50 symbols evaluated · 2 without a live price · "
                                                        "1 without an answer (INFY: SMA: 3 of %1 bars)"));
        c = {};
        c.elsewhere = 3;
        c.loading = 4;
        QCOMPARE(scan::coverage_text(c),
                 QStringLiteral("0 of 7 symbols evaluated · 4 loading history · 3 not traded at this broker"));
    }

    // ── One symbol of a live scan ───────────────────────────────────────────

    void a_match_is_reported_when_the_rule_becomes_true() {
        SrScan s({sr_leaf("CLOSE", ">", 100)});
        s.symbol.warm(sr_bars({95, 96, 97}), {}, sr_ist(9, 31));
        QCOMPARE(s.after(101, sr_ist(9, 31)), std::optional(kAbove100));
        QCOMPARE(s.symbol.price(), 101.0);
        QCOMPARE(s.symbol.new_match(s.rules, sr_ist(9, 31, 1)), std::nullopt); // no new quote
        QCOMPARE(s.after(102, sr_ist(9, 32)), std::nullopt);                   // still true
        QCOMPARE(s.after(99, sr_ist(9, 33)), std::nullopt);
        QCOMPARE(s.after(101, sr_ist(9, 34)), std::nullopt); // again, but within the cooldown
        QCOMPARE(s.after(103, sr_ist(9, 41, 1)), std::optional(kAbove100));
        QCOMPARE(s.symbol.state(), SymbolScan::State::Decided);
    }

    void an_open_exchange_needs_a_live_price() {
        SrScan s({sr_leaf("CLOSE", ">", 100)});
        QCOMPARE(s.symbol.new_match(s.rules, sr_ist(9, 31)), std::nullopt);
        QCOMPARE(s.symbol.state(), SymbolScan::State::Loading);
        s.symbol.warm(sr_bars({105, 106, 107}), {}, sr_ist(9, 31));
        QCOMPARE(s.symbol.new_match(s.rules, sr_ist(9, 31)), std::nullopt); // that was at 09:30
        QCOMPARE(s.symbol.state(), SymbolScan::State::Unpriced);
        QCOMPARE(s.after(108, sr_ist(9, 32)), std::optional(kAbove100));
    }

    void a_closed_exchange_is_scanned_on_its_last_bars() {
        SrScan s({sr_leaf("CLOSE", ">", 100)});
        s.symbol.warm(sr_bars({95, 96, 107}), {}, sr_ist(16, 0));
        QCOMPARE(s.symbol.new_match(s.rules, sr_ist(16, 0)), std::optional(kAbove100));
        QCOMPARE(s.symbol.price(), 107.0);
        QCOMPARE(s.symbol.state(), SymbolScan::State::Decided);
    }

    // The scan read seconds as milliseconds: bars of 1970, and no later quote was ever newer.
    void quotes_without_a_usable_time_or_price_do_not_count() {
        SrScan s({sr_leaf("CLOSE", ">", 100)});
        s.symbol.warm(sr_bars({95, 96, 97}), {}, sr_ist(9, 31));
        const int64_t now = sr_ist(9, 31);
        s.symbol.quote(101, 0, now / 1000, now);             // seconds
        s.symbol.quote(101, 0, now - 2 * 86'400'000LL, now); // the last trade of another day
        s.symbol.quote(101, 0, 0, now);                      // none
        s.symbol.quote(0, 0, now, now);                      // a placeholder
        s.symbol.quote(std::nan(""), 0, now, now);
        QCOMPARE(s.symbol.new_match(s.rules, now), std::nullopt);
        QCOMPARE(s.symbol.state(), SymbolScan::State::Unpriced);
        QCOMPARE(s.after(101, now), std::optional(kAbove100));
    }

    void without_history_it_waits_for_enough_live_bars() {
        SrScan s({sr_leaf("SMA", ">", 100, {{"period", 3}})});
        const int needed = s.rules.bars_needed;
        QCOMPARE(needed, 4);
        s.symbol.warm({}, "no permission", sr_ist(9, 31));
        for (int bar = 0; bar < needed - 1; ++bar) {
            QCOMPARE(s.after(105, sr_ist(9, 31) + bar * 300'000LL), std::nullopt);
            QCOMPARE(s.symbol.state(), SymbolScan::State::Undecided);
            QCOMPARE(s.symbol.why(), QStringLiteral("no permission"));
        }
        QCOMPARE(s.after(105, sr_ist(9, 31) + (needed - 1) * 300'000LL), std::optional(QStringLiteral("SMA(3) > 100")));
        QCOMPARE(s.symbol.state(), SymbolScan::State::Decided);
        QCOMPARE(s.symbol.why(), QString());
    }

    void too_short_a_history_is_no_answer() {
        SrScan s({sr_leaf("SMA", ">", 1, {{"period", 50}})});
        s.symbol.warm(sr_bars({95, 96, 97}), {}, sr_ist(9, 31));
        QCOMPARE(s.after(101, sr_ist(9, 31)), std::nullopt);
        QCOMPARE(s.symbol.state(), SymbolScan::State::Undecided);
        QVERIFY2(s.symbol.why().startsWith("SMA: "), qPrintable(s.symbol.why()));
    }

    // "live" crosses between two quotes, the other timeframes between two bars.
    void a_crossing_is_one_of_the_rules_timeframe() {
        const QJsonArray cross{sr_leaf("CLOSE", "crosses_above", 100)};
        for (const QString& timeframe : {QStringLiteral("live"), QStringLiteral("5m")}) {
            SrScan s(cross, timeframe);
            s.symbol.warm(sr_bars({103, 104, 105}), {}, sr_ist(9, 31));
            QCOMPARE(s.after(106, sr_ist(9, 31)), std::nullopt); // it was above already
            QCOMPARE(s.after(99, sr_ist(9, 32)), std::nullopt);
            QCOMPARE(s.after(101, sr_ist(9, 33)).has_value(), timeframe == "live"); // the bar before closed at 105
        }
        SrScan s(cross);
        s.symbol.warm(sr_bars({97, 98, 99}), {}, sr_ist(9, 31));
        QVERIFY(s.after(101, sr_ist(9, 31)).has_value());
        QCOMPARE(s.after(102, sr_ist(9, 45)), std::nullopt); // the bar after it
    }

    void the_first_live_look_compares_with_the_bar_before() {
        SrScan s({sr_leaf("CLOSE", "crosses_above", 100)}, "live");
        s.symbol.warm(sr_bars({97, 98, 99}), {}, sr_ist(9, 31));
        QVERIFY(s.after(101, sr_ist(9, 31)).has_value());
    }

    // The bars of a scan ended with two of volume zero: no volume rule could hold.
    void volume_rules_see_the_volume_of_the_bar() {
        SrScan s({sr_leaf("VOLUME", ">", 300)});
        s.symbol.warm(sr_bars({95, 96, 97}), {}, sr_ist(9, 31));
        QCOMPARE(s.after(98, sr_ist(9, 31), 10'000), std::nullopt); // the day's volume so far is not this bar's
        QCOMPARE(s.after(98, sr_ist(9, 32), 10'200), std::nullopt);
        QCOMPARE(s.after(98, sr_ist(9, 33), 10'301), std::optional(QStringLiteral("Volume > 300")));
    }
};

QTEST_APPLESS_MAIN(TstAlgoScanRules)
#include "tst_algo_scan_rules.moc"
