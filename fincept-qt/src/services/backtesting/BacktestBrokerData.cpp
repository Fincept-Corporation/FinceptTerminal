// src/services/backtesting/BacktestBrokerData.cpp
#include "services/backtesting/BacktestBrokerData.h"

#include "algo_engine/AlgoMarket.h"
#include "trading/AccountManager.h"
#include "trading/BrokerAccount.h"
#include "trading/BrokerInterface.h"
#include "trading/BrokerRegistry.h"
#include "trading/brokers/BrokerTokenUtil.h"

#include <QPointer>
#include <QSet>
#include <QtConcurrent>

#include <optional>

namespace fincept::services::backtest {

namespace {

// NOTE: helpers are bt_-prefixed and TU-local. The unity build (batch 20) may
// place this file in the same blob as algo_engine/CandleDataFetcher.cpp, which
// has same-purpose anonymous-namespace helpers; distinct names prevent an ODR
// redefinition error.

const QSet<QString>& bt_indian_brokers() {
    static const QSet<QString> s = {
        QStringLiteral("fyers"),     QStringLiteral("zerodha"),     QStringLiteral("angelone"),
        QStringLiteral("upstox"),    QStringLiteral("dhan"),        QStringLiteral("kotak"),
        QStringLiteral("groww"),     QStringLiteral("aliceblue"),   QStringLiteral("fivepaisa"),
        QStringLiteral("iifl"),      QStringLiteral("motilal"),     QStringLiteral("shoonya"),
        QStringLiteral("samco"),     QStringLiteral("flattrade"),   QStringLiteral("paytm"),
        QStringLiteral("tradejini"), QStringLiteral("icicidirect"),
    };
    return s;
}

// Mirror of CandleDataFetcher::timeframe_to_broker_resolution. Returns "" for
// intervals we deliberately don't source from brokers in v1 (weekly/monthly) so
// the caller skips broker fetch and Python uses yfinance.
QString bt_timeframe_to_resolution(const QString& tf) {
    if (tf == "1m")
        return QStringLiteral("1");
    if (tf == "3m")
        return QStringLiteral("3");
    if (tf == "5m")
        return QStringLiteral("5");
    if (tf == "15m")
        return QStringLiteral("15");
    if (tf == "30m")
        return QStringLiteral("30");
    if (tf == "1h")
        return QStringLiteral("60");
    if (tf == "4h")
        return QStringLiteral("240");
    if (tf == "1d")
        return QStringLiteral("D");
    return {}; // 1wk, 1mo, unknown → yfinance
}

// First active account that belongs to an Indian broker, preferring Connected.
std::optional<fincept::trading::BrokerAccount> bt_first_active_indian_account() {
    using fincept::trading::ConnectionState;
    const auto accts = fincept::trading::AccountManager::instance().active_accounts();
    std::optional<fincept::trading::BrokerAccount> fallback;
    for (const auto& a : accts) {
        if (!bt_indian_brokers().contains(a.broker_id))
            continue;
        if (fincept::trading::AccountManager::instance().connection_state(a.account_id) == ConnectionState::Connected)
            return a;
        if (!fallback)
            fallback = a;
    }
    return fallback;
}

} // namespace

bool BacktestBrokerData::has_active_indian_broker() {
    return bt_first_active_indian_account().has_value();
}

void BacktestBrokerData::fetch(QObject* context, const QStringList& symbols, const QString& start_date,
                               const QString& end_date, const QString& interval, Callback cb) {
    struct Asked {
        QString symbol;  // as it was given
        QString listing; // as the broker knows it: "NSE:RELIANCE"
    };
    const QString resolution = bt_timeframe_to_resolution(interval);
    const auto account = bt_first_active_indian_account();
    QVector<Asked> asked;
    if (account && !resolution.isEmpty()) {
        const QStringList exchanges = trading::AccountManager::instance().account_exchanges(account->account_id);
        for (const QString& symbol : symbols)
            if (const auto listing = fincept::algo::broker_symbol_for(symbol, {}, exchanges))
                asked.append({symbol, listing->asked()});
    }
    QPointer<QObject> ctx = context;
    if (asked.isEmpty()) {
        QMetaObject::invokeMethod(context, [cb]() { cb({}, {}, {}); }, Qt::QueuedConnection);
        return;
    }

    (void)QtConcurrent::run([ctx, asked, account = *account, resolution, start_date, end_date, cb]() {
        QJsonObject candles, errors;
        auto* broker = trading::BrokerRegistry::instance().get(account.broker_id);
        const auto creds = trading::AccountManager::instance().load_credentials(account.account_id);
        const bool daily = resolution == QLatin1String("D");
        for (const Asked& a : asked) {
            if (!broker || creds.api_key.isEmpty()) {
                errors[a.symbol] = QStringLiteral("not signed in");
                continue;
            }
            const auto answer = broker->get_history(creds, a.listing, resolution, start_date, end_date);
            const auto bars = answer.data.value_or(QVector<trading::BrokerCandle>{});
            if (answer.success && !bars.isEmpty())
                candles[a.symbol] = bt_engine_bars(bars, daily, trading::ist_zone());
            else
                errors[a.symbol] = answer.error.isEmpty() ? QStringLiteral("none in this period") : answer.error;
        }
        if (!ctx)
            return;
        QMetaObject::invokeMethod(
            ctx, [cb, candles, errors, id = account.broker_id]() { cb(candles, errors, id); }, Qt::QueuedConnection);
    });
}

} // namespace fincept::services::backtest
