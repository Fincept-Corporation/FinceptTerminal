// tst_quant_script_call.cpp
//
// How AI Quant Lab hands parameters to a module script (QuantScriptCall.h): never on the command
// line, which Windows ends at 32,767 characters. scripts/tests/test_quant_lab_params.py checks the
// other side, the scripts themselves.

#include "services/ai_quant_lab/QuantScriptCall.h"

#include <QObject>
#include <QTest>

using fincept::services::quant::quant_script_call;
using fincept::services::quant::QuantScriptCall;

class TstQuantScriptCall : public QObject {
    Q_OBJECT

  private slots:
    void parameters_go_through_stdin();
    void a_long_series_stays_off_the_command_line();
    void text_is_utf8();
    void commands_without_parameters_are_unchanged();
};

void TstQuantScriptCall::parameters_go_through_stdin() {
    const QuantScriptCall c =
        quant_script_call({QStringLiteral("create_risk_parity"), QStringLiteral("{\"target_risk\":0.1}")});
    QCOMPARE(c.args, QStringList({QStringLiteral("create_risk_parity"), QStringLiteral("--stdin")}));
    QCOMPARE(c.stdin_data, QByteArrayLiteral("{\"target_risk\":0.1}"));
}

void TstQuantScriptCall::a_long_series_stays_off_the_command_line() {
    const QString json =
        QStringLiteral("{\"returns\":[") + QStringLiteral("0.0123456789,").repeated(6000) + QStringLiteral("0]}");
    QVERIFY(json.size() > 32767);
    const QuantScriptCall c = quant_script_call({QStringLiteral("combine_factors"), json});
    QVERIFY(c.args.join(QLatin1Char(' ')).size() < 100);
    QCOMPARE(c.stdin_data, json.toUtf8());
}

void TstQuantScriptCall::text_is_utf8() {
    const QString json = QStringLiteral("{\"model_name\":\"Gr\u00f6\u00dfe\"}");
    const QuantScriptCall c = quant_script_call({QStringLiteral("risk_report"), json});
    QCOMPARE(QString::fromUtf8(c.stdin_data), json);
}

void TstQuantScriptCall::commands_without_parameters_are_unchanged() {
    const QList<QStringList> cases = {
        {QStringLiteral("list_models")},
        {QStringLiteral("execute_task"), QStringLiteral("--stdin")}, // its caller fills stdin itself
        {},
    };
    for (const QStringList& args : cases) {
        const QuantScriptCall c = quant_script_call(args);
        QCOMPARE(c.args, args);
        QVERIFY(c.stdin_data.isEmpty());
    }
}

QTEST_APPLESS_MAIN(TstQuantScriptCall)
#include "tst_quant_script_call.moc"
