// tst_ma_result_format — screens/ma_analytics/MaResultFormat: which figure the deal ranking draws, which numbers are
// percents, multiples or plain "millions", and which axes the LBO exit grid is read by.
#include "screens/ma_analytics/MaResultFormat.h"

#include <QJsonObject>
#include <QtTest>

using fincept::screens::ma_fmt::ma_result_options;
using fincept::ui::result::Options;
using fincept::ui::result::Unit;

class TstMaResultFormat : public QObject {
    Q_OBJECT
  private slots:
    void the_ranking_chart_draws_the_figure_ranked_by() {
        const QString table = QStringLiteral("rankings");
        for (const char* figure : {"premium_1day", "deal_value", "ev_revenue", "ev_ebitda", "synergies"}) {
            const Options o =
                ma_result_options(QStringLiteral("rank_deals"),
                                  {{QStringLiteral("ranking_figure"), QString::fromLatin1(figure)}}, QString());
            QCOMPARE(o.bar_columns.value(table), QString::fromLatin1(figure));
        }
        // Results remembered from before the script named the figure: the criterion says it.
        const auto by_criterion = [&](const char* criterion) {
            return ma_result_options(QStringLiteral("rank_deals"),
                                     {{QStringLiteral("ranking_criteria"), QString::fromLatin1(criterion)}}, QString())
                .bar_columns.value(table);
        };
        QCOMPARE(by_criterion("premium"), QStringLiteral("premium_1day"));
        QCOMPARE(by_criterion("ev_ebitda"), QStringLiteral("ev_ebitda"));
        QCOMPARE(ma_result_options(QStringLiteral("rank_deals"), {}, QString()).bar_columns.value(table),
                 QStringLiteral("premium_1day"));
    }

    void deal_amounts_are_the_millions_entered() {
        for (const char* context : {"compare_deals", "rank_deals"}) {
            const Options o = ma_result_options(QString::fromLatin1(context), {}, QString());
            for (const char* key : {"deal_value", "synergies"})
                QCOMPARE(o.unit_for(QStringLiteral("rankings.") + QLatin1String(key), QString::fromLatin1(key), 1250.0),
                         Unit::Plain);
            QCOMPARE(o.unit_for(QStringLiteral("rankings.premium_1day"), QStringLiteral("premium_1day"), 30.0),
                     Unit::Percent);
        }
    }

    void lbo_assumptions_read_as_percents() {
        for (const char* context : {"lbo_model", "lbo_sensitivity", "lbo_debt_schedule"}) {
            const Options o = ma_result_options(QString::fromLatin1(context), {}, QString());
            for (const char* key :
                 {"revenue_growth_pct", "ebitda_margin_pct", "depreciation_pct_of_revenue", "capex_pct_of_revenue",
                  "working_capital_pct_of_revenue_change", "tax_rate_pct", "target_irr_pct", "ebitda_growth_pct",
                  "senior_scheduled_repayment_pct", "senior_cash_sweep_pct"}) {
                QVERIFY2(o.unit_for(QStringLiteral("assumptions.") + QLatin1String(key), QString::fromLatin1(key),
                                    5.0) == Unit::Percent,
                         key);
            }
            for (const char* key :
                 {"ebitda", "taxes", "cash_flow_after_interest", "opening", "interest", "paydown", "closing", "cash"})
                QVERIFY2(o.unit_for(QStringLiteral("schedule.") + QLatin1String(key), QString::fromLatin1(key),
                                    2.5e6) == Unit::Money,
                         key);
        }
    }

    void the_exit_grid_names_its_axes() {
        const Options o = ma_result_options(QStringLiteral("lbo_model"), {}, QString());
        QCOMPARE(o.matrix_axes.value(QStringLiteral("matrix")).first, QStringLiteral("ebitda_variations"));
        QCOMPARE(o.matrix_axes.value(QStringLiteral("matrix")).second, QStringLiteral("multiple_variations"));
    }
};

QTEST_GUILESS_MAIN(TstMaResultFormat)
#include "tst_ma_result_format.moc"
