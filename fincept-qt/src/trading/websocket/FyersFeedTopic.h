#pragma once
// FyersFeedTopic — what a listing's live feed is called on Fyers' HSM socket.
//
// The socket knows no symbols. A share or contract streams on "sf|<segment>|<number>",
// both cut from its fyToken (segment 4 digits, expiry 6, exchange number the rest), and
// its order book on "dp|<segment>|<number>". An index streams on "if|<segment>|<name>".
// That name is Fyers' own ("Nifty Fin Service", "BSE100"), case-sensitive, and cannot be
// derived from the ticker: the instrument list brings it along in broker_token.
//
// Qt Core only; covered by tests/tst_broker_feeds.cpp.

#include "trading/instruments/InstrumentTypes.h"

#include <QHash>
#include <QString>

namespace fincept::trading {

/// Feed name of a main index by its ticker ("NSE:NIFTY50-INDEX"), for when Fyers' list of
/// names is not at hand. Empty for every other ticker.
inline QString fyers_main_index_feed(const QString& ticker) {
    static const QHash<QString, QString> kNames{
        {QStringLiteral("NSE:NIFTY50-INDEX"), QStringLiteral("Nifty 50")},
        {QStringLiteral("NSE:NIFTYBANK-INDEX"), QStringLiteral("Nifty Bank")},
        {QStringLiteral("NSE:FINNIFTY-INDEX"), QStringLiteral("Nifty Fin Service")},
        {QStringLiteral("NSE:MIDCPNIFTY-INDEX"), QStringLiteral("NIFTY MID SELECT")},
        {QStringLiteral("NSE:NIFTYNXT50-INDEX"), QStringLiteral("Nifty Next 50")},
        {QStringLiteral("NSE:INDIAVIX-INDEX"), QStringLiteral("India VIX")},
        {QStringLiteral("BSE:SENSEX-INDEX"), QStringLiteral("SENSEX")},
        {QStringLiteral("BSE:BANKEX-INDEX"), QStringLiteral("BANKEX")}};
    return kNames.value(ticker.toUpper());
}

/// The segment a fyToken's first four digits stand for; empty when it has no feed.
inline QString fyers_feed_segment(const QString& fytoken) {
    static const QHash<QString, QString> kSegments{
        {QStringLiteral("1010"), QStringLiteral("nse_cm")}, {QStringLiteral("1011"), QStringLiteral("nse_fo")},
        {QStringLiteral("1012"), QStringLiteral("cde_fo")}, {QStringLiteral("1020"), QStringLiteral("nse_com")},
        {QStringLiteral("1120"), QStringLiteral("mcx_fo")}, {QStringLiteral("1210"), QStringLiteral("bse_cm")},
        {QStringLiteral("1211"), QStringLiteral("bse_fo")}, {QStringLiteral("1212"), QStringLiteral("bcs_fo")}};
    return kSegments.value(fytoken.left(4));
}

/// The price topic of a listing, or empty when Fyers has no feed for it.
inline QString fyers_feed_topic(const Instrument& inst) {
    const QString fytoken = inst.instrument_token > 0 ? QString::number(inst.instrument_token) : QString();
    const QString segment = fyers_feed_segment(fytoken);
    if (segment.isEmpty())
        return {};
    if (inst.instrument_type == InstrumentType::INDEX ||
        inst.brsymbol.endsWith(QLatin1String("-INDEX"), Qt::CaseInsensitive)) {
        // A list stored by an older version has no names yet.
        const QString name = inst.broker_token.isEmpty()
                                 ? fyers_main_index_feed(inst.brexchange + QLatin1Char(':') + inst.brsymbol)
                                 : inst.broker_token;
        return name.isEmpty() ? QString() : QStringLiteral("if|") + segment + QLatin1Char('|') + name;
    }
    const QString number = fytoken.mid(10);
    return number.isEmpty() ? QString() : QStringLiteral("sf|") + segment + QLatin1Char('|') + number;
}

/// The order-book topic that belongs to a price topic; empty for an index, which has none.
inline QString fyers_depth_topic(const QString& feed_topic) {
    return feed_topic.startsWith(QLatin1String("sf|")) ? QStringLiteral("dp") + feed_topic.mid(2) : QString();
}

} // namespace fincept::trading
