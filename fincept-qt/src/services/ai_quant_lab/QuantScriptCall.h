#pragma once
// QuantScriptCall.h — how a Quant Lab module's parameters reach its script. Header-only, Qt Core.
//
// They go through stdin. On the command line they fail on Windows, which ends one at 32,767
// characters: a few years of daily returns for five symbols are longer, and the script then does
// not even start. The command stays on the command line, because PythonRunner picks the queue
// from it.

#include <QByteArray>
#include <QLatin1String>
#include <QString>
#include <QStringList>

namespace fincept::services::quant {

struct QuantScriptCall {
    QStringList args;      ///< {command} or {command, "--stdin"}
    QByteArray stdin_data; ///< the parameters (JSON, UTF-8); empty when there are none
};

/// `args` as the service's callers write them: {command} or {command, JSON object}. Anything else
/// (a script's own switches) is passed on as it is.
inline QuantScriptCall quant_script_call(const QStringList& args) {
    QuantScriptCall call{args, {}};
    if (args.size() != 2 || !args.at(1).startsWith(QLatin1Char('{')))
        return call;
    call.args = QStringList{args.at(0), QStringLiteral("--stdin")};
    call.stdin_data = args.at(1).toUtf8();
    return call;
}

} // namespace fincept::services::quant
