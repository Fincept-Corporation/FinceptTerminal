#pragma once
// OrderWords — the side, type and state of an order as the engines and brokers write them ("buy",
// "stop_loss_limit", "trigger_pending"), for the screen in the user's language. Only to show: the values
// that are compared, stored and sent stay English.

#include <QCoreApplication>
#include <QString>

namespace fincept::trading {

/// "BUY", "STOP LOSS LIMIT", "FILLED" ... in the user's language; an unknown word comes back in capitals.
inline QString order_word(const QString& value) {
    // For lupdate, which does not see a text behind a variable. Nothing reads the list at run time.
    [[maybe_unused]] static constexpr const char* kWords[] = {
        QT_TRANSLATE_NOOP("OrderWords", "BUY"),
        QT_TRANSLATE_NOOP("OrderWords", "SELL"),
        QT_TRANSLATE_NOOP("OrderWords", "LONG"),
        QT_TRANSLATE_NOOP("OrderWords", "SHORT"),
        QT_TRANSLATE_NOOP("OrderWords", "MARKET"),
        QT_TRANSLATE_NOOP("OrderWords", "LIMIT"),
        QT_TRANSLATE_NOOP("OrderWords", "STOP"),
        QT_TRANSLATE_NOOP("OrderWords", "STOP LIMIT"),
        QT_TRANSLATE_NOOP("OrderWords", "STOP MARKET"),
        QT_TRANSLATE_NOOP("OrderWords", "STOP LOSS"),
        QT_TRANSLATE_NOOP("OrderWords", "STOP LOSS LIMIT"),
        QT_TRANSLATE_NOOP("OrderWords", "TAKE PROFIT"),
        QT_TRANSLATE_NOOP("OrderWords", "TAKE PROFIT LIMIT"),
        QT_TRANSLATE_NOOP("OrderWords", "TAKE PROFIT MARKET"),
        QT_TRANSLATE_NOOP("OrderWords", "TRAILING STOP"),
        QT_TRANSLATE_NOOP("OrderWords", "OPEN"),
        QT_TRANSLATE_NOOP("OrderWords", "PENDING"),
        QT_TRANSLATE_NOOP("OrderWords", "TRIGGER PENDING"),
        QT_TRANSLATE_NOOP("OrderWords", "ACTIVE"),
        QT_TRANSLATE_NOOP("OrderWords", "TRIGGERED"),
        QT_TRANSLATE_NOOP("OrderWords", "PARTIAL"),
        QT_TRANSLATE_NOOP("OrderWords", "FILLED"),
        QT_TRANSLATE_NOOP("OrderWords", "MATCHED"),
        QT_TRANSLATE_NOOP("OrderWords", "CLOSED"),
        QT_TRANSLATE_NOOP("OrderWords", "CANCELLED"),
        QT_TRANSLATE_NOOP("OrderWords", "CANCELED"),
        QT_TRANSLATE_NOOP("OrderWords", "REJECTED"),
        QT_TRANSLATE_NOOP("OrderWords", "EXPIRED"),
        QT_TRANSLATE_NOOP("OrderWords", "APPROVING"),
        QT_TRANSLATE_NOOP("OrderWords", "APPROVED"),
    };
    const QString word = value.trimmed().toUpper().replace(QLatin1Char('_'), QLatin1Char(' '));
    return word.isEmpty() ? word : QCoreApplication::translate("OrderWords", word.toUtf8().constData());
}

} // namespace fincept::trading
