#include "trading/brokers/flattrade/FlattradeBroker.h"

#include "core/logging/Logger.h"
#include "trading/brokers/BrokerHttp.h"
#include "trading/brokers/BrokerTokenUtil.h"

#include <QJsonObject>

namespace fincept::trading {

static constexpr const char* kFlattradeTag = "FlattradeBroker";

FlattradeBroker::FlattradeBroker()
    : NorenBroker({
          .mtf = true,
          .gtt_pairs = true,
          .minutes = {"1", "3", "5", "10", "15", "30", "60", "120"},
      }) {}

TokenExchangeResponse FlattradeBroker::exchange_token(const QString& api_key, const QString& api_secret,
                                                      const QString& auth_code) {
    const QString client_id = api_key.section(":::", 0, 0).trimmed().toUpper();
    const QString key = api_key.section(":::", 1, 1).trimmed();
    const QString secret = api_secret.trimmed();
    const QString code = login_code(auth_code, "request_code");
    const QString how =
        "Open https://auth.flattrade.in/?app_key=" + (key.isEmpty() ? QStringLiteral("<API key>") : key) +
        ", sign in, and paste the address you end at.";
    if (client_id.isEmpty() || key.isEmpty() || secret.isEmpty() || code.isEmpty())
        return {.success = false, .error = "Client ID, API key, API secret and request code are needed. " + how};

    const auto resp = BrokerHttp::instance().post_json(
        "https://authapi.flattrade.in/trade/apitoken",
        {{"api_key", key}, {"request_code", code}, {"api_secret", sha256(key + code + secret)}});
    const QString token = resp.json.value("token").toString();
    if (token.isEmpty()) {
        const QString why = login_refusal(resp);
        LOG_ERROR(kFlattradeTag, logf("Broker sign-in failed", {{"broker", "flattrade"}, {"error", why}}));
        return {.success = false, .error = why + " A request code works once, for a few minutes. " + how};
    }
    const QString user = resp.json.value("client").toString(client_id);
    LOG_INFO(kFlattradeTag, logf("Broker sign-in succeeded", {{"broker", "flattrade"}, {"account", log_mask(user)}}));
    return {.success = true,
            .access_token = token,
            .user_id = user,
            .additional_data = with_token_expiry({}, next_ist_flush_epoch(5, 0))};
}

} // namespace fincept::trading
