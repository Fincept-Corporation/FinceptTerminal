#pragma once
// TotpEntry — what people put into the TOTP box of a broker's sign-in: the six digits their app
// shows now, good for this one time, or the secret the app was set up with, from which the terminal
// makes the digits itself, every day anew.
//
// Qt Core and core/crypto/Totp only; covered by tests/tst_broker_fivepaisa.cpp.

#include "core/crypto/Totp.h"

#include <QDateTime>
#include <QRegularExpression>
#include <QString>

namespace fincept::trading {

struct TotpEntry {
    QString code{}; // for this sign-in; empty when it was neither
    bool from_secret = false;
};

inline TotpEntry totp_entry(const QString& typed) {
    const QString text = typed.simplified().remove(QLatin1Char(' '));
    static const QRegularExpression kSixDigits(QStringLiteral("^\\d{6}$"));
    if (kSixDigits.match(text).hasMatch())
        return {text, false};
    return {crypto::generate_totp(text, QDateTime::currentSecsSinceEpoch()).code, true};
}

} // namespace fincept::trading
