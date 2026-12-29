// tst_central_bank_answer — what the Global Central Banks panel makes of a connector's answer
// (src/screens/economics/panels/CentralBankAnswer.h): rows from every shape the scripts answer in, plain
// names instead of series codes, the series and unit the cards describe, the lines drawn together, and
// the parts that failed. The samples are cut-down answers of the real scripts. QtCore only.

#include "screens/economics/panels/CentralBankAnswer.h"

#include <QJsonDocument>
#include <QTest>

namespace cb = fincept::screens::central_banks;

namespace {

/// JSON samples are written with single quotes (moc does not read raw string literals).
QJsonObject tst_cba_json(const char* text) {
    QJsonParseError err;
    const QJsonObject o = QJsonDocument::fromJson(QByteArray(text).replace('\'', '"'), &err).object();
    if (err.error != QJsonParseError::NoError)
        qWarning("bad sample: %s", qPrintable(err.errorString()));
    return o;
}

/// The values of one column, top to bottom ("-" where the row has none).
QStringList tst_cba_column(const QJsonArray& rows, const QString& column) {
    QStringList out;
    for (const auto& rv : rows) {
        const QJsonValue v = rv.toObject().value(column);
        out << (v.isDouble() ? QString::number(v.toDouble()) : v.isString() ? v.toString() : QStringLiteral("-"));
    }
    return out;
}

} // namespace

class TstCentralBankAnswer : public QObject {
    Q_OBJECT
  private slots:
    void names_units_and_frequency_of_the_wanted_series() {
        const QJsonObject boe =
            tst_cba_json("{'success': true, 'data': [ "
                         "{'date': '2026-12-22', 'XUDLUSS': 1.27, 'XUDLJYS': 205.1}, "
                         "{'date': '2026-12-23', 'XUDLUSS': 1.2737, 'XUDLJYS': null}], "
                         "'series_metadata': { "
                         "'XUDLUSS': {'name': 'GBP/USD Spot Rate', 'unit': 'USD per 1 GBP', 'frequency': 'daily'}, "
                         "'XUDLJYS': {'name': 'GBP/JPY Spot Rate', 'unit': 'JPY per 1 GBP', 'frequency': 'daily'}}}");
        const cb::Answer a = cb::shape(boe, {QStringLiteral("XUDLUSS"), true, {}});
        QCOMPARE(a.value_column, QStringLiteral("GBP/USD Spot Rate"));
        QCOMPARE(a.units, QStringLiteral("USD per 1 GBP"));
        QCOMPARE(a.frequency, QStringLiteral("Daily"));
        QVERIFY(a.chart_columns.isEmpty()); // yen and dollars do not share an axis
        QCOMPARE(tst_cba_column(a.rows, QStringLiteral("GBP/USD Spot Rate")), QStringList({"1.27", "1.2737"}));
        QCOMPARE(tst_cba_column(a.rows, QStringLiteral("GBP/JPY Spot Rate")), QStringList({"205.1", "-"}));
        // A code the bank no longer publishes: nothing is summarised under its name.
        QVERIFY(cb::shape(boe, {QStringLiteral("GONE"), false, {}}).value_column.isEmpty());
    }

    void a_curve_draws_every_yield_and_only_yields() {
        const QJsonObject rba = tst_cba_json(
            "{'data': [ "
            "{'date': '2026-12-16', 'FCMYGBAG10D': 4.668, 'FCMYGBAG2D': 4.465, 'IDX': 148.2}], "
            "'series_metadata': { "
            "'FCMYGBAG10D': {'title': '10 year bond', 'unit': 'Per cent per annum', 'frequency': 'Daily'}, "
            "'FCMYGBAG2D': {'title': '2 year bond', 'unit': 'Per cent per annum', 'frequency': 'Daily'}, "
            "'IDX': {'title': 'Total Return Index', 'unit': 'Index', 'frequency': 'Daily'}}}");
        const cb::Answer a = cb::shape(rba, {QStringLiteral("FCMYGBAG10D"), true, {}});
        QCOMPARE(a.chart_columns, QStringList({"10 year bond", "2 year bond"}));
        QVERIFY(cb::shape(rba, {QStringLiteral("FCMYGBAG10D"), false, {}}).chart_columns.isEmpty());
    }

    void averages_of_other_periods_are_not_drawn_with_the_daily_rate() {
        const QJsonObject norges =
            tst_cba_json("{'unit': '%', 'frequency': 'daily/monthly', "
                         "'series': ['A_SD', 'B_OL', 'B_SD', 'M_SD'], "
                         "'series_names': {'A_SD': 'Policy rate, annual', 'B_OL': 'Lending rate, daily', "
                         "'B_SD': 'Policy rate, daily', 'M_SD': 'Policy rate, monthly'}, "
                         "'data': [{'date': '2025', 'A_SD': 4.4}, {'date': '2026-11', 'M_SD': 4.25}, "
                         "{'date': '2026-12-22', 'B_SD': 4.5, 'B_OL': 5.5}, {'date': '2026-12-23', 'B_SD': 4.5}]}");
        const cb::Answer a = cb::shape(norges, {QStringLiteral("B_SD"), true, {}});
        QCOMPARE(a.chart_columns, QStringList({"Policy rate, daily", "Lending rate, daily"}));
        QCOMPARE(a.units, QStringLiteral("%"));
        QVERIFY(a.frequency.isEmpty());
        QCOMPARE(a.rows.size(), 4); // the averages stay in the table
    }

    void bank_of_canada_describes_a_series_in_detail() {
        const QJsonObject boc = tst_cba_json("{'data': [{'date': '2026-12-23', 'AVG.INTWO': 2.82}], "
                                             "'detail': {'AVG.INTWO': {'label': 'CORRA', 'metadata': {'unit': "
                                             "'Percent', 'frequency': 'Business daily'}}}}");
        const cb::Answer a = cb::shape(boc, {});
        QCOMPARE(a.value_column, QStringLiteral("CORRA")); // the only series there is
        QCOMPARE(a.units, QStringLiteral("Percent"));
        QCOMPARE(a.frequency, QStringLiteral("Business daily"));
    }

    void a_bulletin_keyed_by_currency_is_a_row_each_with_its_date() {
        const QJsonObject tcmb =
            tst_cba_json("{'date': '2026-12-25', 'note': 'TRY per 1 unit (forex buying rate)', "
                         "'data': {'USD': {'forex_buying': 51.4565, 'unit': 1}, "
                         "'JPY': {'forex_buying': 0.317176, 'unit': 100, 'cross_rate_usd': 162.2}}}");
        const cb::Answer a =
            cb::shape(tcmb, {{}, false, {{QStringLiteral("forex_buying"), QStringLiteral("Buying rate")}}});
        QCOMPARE(tst_cba_column(a.rows, QStringLiteral("currency")), QStringList({"JPY", "USD"}));
        QCOMPARE(tst_cba_column(a.rows, QStringLiteral("date")), QStringList({"2026-12-25", "2026-12-25"}));
        QCOMPARE(tst_cba_column(a.rows, QStringLiteral("Buying rate")), QStringList({"0.317176", "51.4565"}));
        QCOMPARE(a.units, QStringLiteral("TRY per 1 unit"));
        QCOMPARE(a.note, QStringLiteral("forex buying rate"));
        QVERIFY(a.value_column.isEmpty());
    }

    void an_overview_keeps_every_figure_and_names_what_failed() {
        const QJsonObject cnb = tst_cba_json(
            "{'data': { "
            "'exchange_rates': {'success': true, 'date': '2026-12-23', 'data': {'EUR': 24.47, 'USD': 22.915}}, "
            "'czeonia': {'success': true, 'data': {'czeoniaDaily': {'date': '2026-12-22', 'rate': 3.32}}}, "
            "'forward_rates': {'success': true, 'data': {'forwardPoints': [ "
            "{'validFor': '2026-12-23', 'ccyPair': 'EUR_TO_CZK', 'maturity': 'THREE_MONTH', 'forwardPoints': 51.13}, "
            "{'validFor': '2026-12-23', 'ccyPair': 'EUR_TO_CZK', 'maturity': 'SIX_MONTH', 'forwardPoints': 126.0}]}}, "
            "'pribor': {'success': false, 'data': null, 'error': 'timed out'}}}");
        const cb::Answer a = cb::shape(cnb, {});
        QCOMPARE(tst_cba_column(a.rows, QStringLiteral("series")),
                 QStringList({"czeonia", "exchange_rates", "exchange_rates", "forward_rates", "forward_rates"}));
        QCOMPARE(tst_cba_column(a.rows, QStringLiteral("field")),
                 QStringList({"rate", "EUR", "USD", "EUR_TO_CZK THREE_MONTH forwardPoints",
                              "EUR_TO_CZK SIX_MONTH forwardPoints"}));
        QCOMPARE(tst_cba_column(a.rows, QStringLiteral("value")),
                 QStringList({"3.32", "24.47", "22.915", "51.13", "126"}));
        QCOMPARE(tst_cba_column(a.rows, QStringLiteral("date")),
                 QStringList({"2026-12-22", "2026-12-23", "2026-12-23", "2026-12-23", "2026-12-23"}));
        QCOMPARE(a.missing, QStringList({"pribor: timed out"}));
    }

    void a_list_next_to_a_snapshot_does_not_replace_it() {
        const QJsonObject boi =
            tst_cba_json("{'errors': [], 'data': { "
                         "'latest_rates': {'success': true, 'data': [ "
                         "{'currency': 'USD', 'rate': 3.309, 'unit': 1, 'last_update': '2026-12-24T13:21:06.78Z'}, "
                         "{'currency': 'JPY', 'rate': 2.043, 'unit': 100, 'last_update': '2026-12-24T13:21:06.78Z'}]}, "
                         "'usd_week': [{'date': '2026-12-23', 'RER_USD_ILS': 3.308}, {'date': '2026-12-24', "
                         "'RER_USD_ILS': 3.309}]}}");
        const cb::Answer a = cb::shape(boi, {});
        QCOMPARE(tst_cba_column(a.rows, QStringLiteral("field")),
                 QStringList({"USD rate", "USD unit", "JPY rate", "JPY unit", "RER_USD_ILS", "RER_USD_ILS"}));
        QCOMPARE(a.rows.first().toObject().value("date").toString(), QStringLiteral("2026-12-24"));
        QVERIFY(a.missing.isEmpty());
    }

    void nested_figures_and_the_year_of_a_decision() {
        const QJsonObject bnm = tst_cba_json(
            "{'date': '2026-12-28', 'errors': ['OPR: timed out'], 'data': { "
            "'exchange_rates': {'USD': 4.1695, 'EUR': 4.4505}, "
            "'opr': {'year': 2026, 'date': '2026-11-05', 'new_opr_level': 2.75}, "
            "'kijang_emas': {'effective_date': '2026-12-27', 'one_oz': {'buying': 15333, 'selling': 15992}}}}");
        const cb::Answer a = cb::shape(bnm, {});
        QCOMPARE(tst_cba_column(a.rows, QStringLiteral("field")),
                 QStringList({"EUR", "USD", "one_oz.buying", "one_oz.selling", "new_opr_level"}));
        QCOMPARE(tst_cba_column(a.rows, QStringLiteral("date")),
                 QStringList({"2026-12-28", "2026-12-28", "2026-12-27", "2026-12-27", "2026-11-05"}));
        QCOMPARE(a.missing, QStringList({"OPR: timed out"}));
    }

    void one_wrapper_key_holds_the_rows() {
        const QJsonObject year =
            tst_cba_json("{'unit': '%', 'series_names': {'rate': 'CZEONIA', 'volume': 'Volume'}, "
                         "'data': {'rates': [{'date': '2026-01-02', 'volume': 11671, 'rate': 3.07}, "
                         "{'date': '2026-01-05', 'volume': 15597, 'rate': 3.21}]}}");
        const cb::Answer a = cb::shape(year, {QStringLiteral("rate"), false, {}});
        QCOMPARE(a.value_column, QStringLiteral("CZEONIA"));
        QCOMPARE(tst_cba_column(a.rows, QStringLiteral("CZEONIA")), QStringList({"3.07", "3.21"}));
        const QJsonObject day = tst_cba_json("{'data': {'czeoniaDaily': {'date': '2026-12-23', 'rate': 3.32}}}");
        QCOMPARE(cb::shape(day, {}).rows.size(), 1);
    }

    void quotations() {
        QCOMPARE(cb::quotation(QStringLiteral("USD per 1 EUR, middle rate")), QStringLiteral("USD per 1 EUR"));
        QCOMPARE(cb::quotation(QStringLiteral("NOK per 100 JPY")), QStringLiteral("NOK per 100 JPY"));
        QVERIFY(cb::quotation(QStringLiteral("Units of foreign currency per 1 EUR")).isEmpty());
        QCOMPARE(cb::note_rest(QStringLiteral("MYR per 1 USD, interbank rates at 17:00")),
                 QStringLiteral("interbank rates at 17:00"));
        QCOMPARE(cb::note_rest(QStringLiteral("CZK per 1 unit (adjusted for amount), monthly average")),
                 QStringLiteral("(adjusted for amount), monthly average"));
        QCOMPARE(cb::note_rest(QStringLiteral("HUF per 1 USD")), QString());
        QCOMPARE(cb::note_rest(QStringLiteral("One row per decision")), QStringLiteral("One row per decision"));
    }

    void same_name_twice_keeps_both_series() {
        const QJsonObject two = tst_cba_json("{'series_names': {'A': 'Rate', 'B': 'Rate'}, "
                                             "'data': [{'date': '2026-12-23', 'A': 1.5, 'B': 2.5}]}");
        const cb::Answer a = cb::shape(two, {QStringLiteral("B"), false, {}});
        QCOMPARE(a.value_column, QStringLiteral("Rate [B]"));
        QCOMPARE(tst_cba_column(a.rows, QStringLiteral("Rate [A]")), QStringList({"1.5"}));
        QCOMPARE(tst_cba_column(a.rows, QStringLiteral("Rate [B]")), QStringList({"2.5"}));
    }

    void rows_without_a_figure_do_not_count() {
        const QJsonObject gaps = tst_cba_json("{'data': [{'date': '2026-12-24', 'LZ': null, 'note': 'holiday'}, "
                                              "{'date': '2026-12-23', 'LZ': 0.0, 'SARON': null}]}");
        const cb::Answer a = cb::shape(gaps, {QStringLiteral("LZ"), false, {}});
        QCOMPARE(tst_cba_column(a.rows, QStringLiteral("LZ")), QStringList({"0"})); // zero is a figure
        QVERIFY(cb::shape(tst_cba_json("{'data': []}"), {}).rows.isEmpty());
        QVERIFY(cb::shape(tst_cba_json("{'data': {}}"), {}).rows.isEmpty());
        QVERIFY(cb::shape(tst_cba_json("{}"), {}).rows.isEmpty());
    }
};

QTEST_GUILESS_MAIN(TstCentralBankAnswer)
#include "tst_central_bank_answer.moc"
