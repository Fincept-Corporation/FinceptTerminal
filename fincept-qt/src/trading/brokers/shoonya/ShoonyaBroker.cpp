#include "trading/brokers/shoonya/ShoonyaBroker.h"

#include "core/logging/Logger.h"
#include "trading/brokers/BrokerHttp.h"
#include "trading/brokers/BrokerTokenUtil.h"

#include <QDateTime>
#include <QJsonObject>

namespace fincept::trading {

static constexpr const char* kShoonyaTag = "ShoonyaBroker";

ShoonyaBroker::ShoonyaBroker()
    : NorenBroker({
          .session_in_header = true,
          .intraday_on_bfo = false,
          .minutes = {"1", "3", "5", "10", "15", "30", "60", "120", "240"},
          .day_names = {{"NIFTY", "Nifty 50"},
                        {"BANKNIFTY", "Nifty Bank"},
                        {"FINNIFTY", "Nifty Financial Services"},
                        {"MIDCPNIFTY", "Nifty Midcap Select"},
                        {"NIFTYNXT50", "Nifty Next 50"},
                        {"INDIAVIX", "India VIX"}},
      }) {}

TokenExchangeResponse ShoonyaBroker::exchange_token(const QString& api_key, const QString& api_secret,
                                                    const QString& auth_code) {
    const QString client_id = api_key.trimmed();
    const QString secret = api_secret.trimmed();
    const QString code = login_code(auth_code, "code");
    const QString how = "Open https://api.shoonya.com/OAuthlogin/authorize/oauth?client_id=" +
                        (client_id.isEmpty() ? QStringLiteral("<client ID>") : client_id) +
                        ", sign in, and paste the address you end at.";
    // Accounts from before: user ID, password, "vendor code:::TOTP"
    if (auth_code.contains(QLatin1String(":::")))
        return {.success = false,
                .error = "Shoonya signs in differently now, without password and TOTP. Enter the client ID and the "
                         "secret code from API Key Generation (on shoonya.com, under your profile). " +
                         how};
    if (client_id.isEmpty() || secret.isEmpty() || code.isEmpty())
        return {.success = false, .error = "Client ID, secret code and login code are needed. " + how};

    const auto resp =
        BrokerHttp::instance().post_raw(QLatin1String(base_url()) + "/GenAcsTok",
                                        request_text({{"code", code}, {"checksum", sha256(client_id + secret + code)}}),
                                        {{"Content-Type", "text/plain"}});
    const QJsonObject session = resp.json;
    // The documentation shows one name, its own library reads the other
    QString token = session.value("access_token").toString();
    if (token.isEmpty())
        token = session.value("susertoken").toString();
    if (token.isEmpty()) {
        const QString why = login_refusal(resp);
        LOG_ERROR(kShoonyaTag, logf("Broker sign-in failed", {{"broker", "shoonya"}, {"error", why}}));
        return {.success = false, .error = why + " A login code works once, for a short time. " + how};
    }
    QString user;
    for (const char* key : {"uid", "USERID", "actid"}) {
        if (user.isEmpty())
            user = session.value(QLatin1String(key)).toString();
    }
    if (user.isEmpty())
        user = client_id.section('_', 0, 0); // "AB1234_U"
    const qint64 day_from_now = rolling_expiry_epoch(24);
    const qint64 told = session.value("expires_in").toVariant().toLongLong(); // a time, not a duration
    LOG_INFO(kShoonyaTag, logf("Broker sign-in succeeded", {{"broker", "shoonya"}, {"account", log_mask(user)}}));
    return {.success = true,
            .access_token = token,
            .user_id = user,
            .additional_data = with_token_expiry(
                {}, told > QDateTime::currentSecsSinceEpoch() && told < day_from_now ? told : day_from_now)};
}

} // namespace fincept::trading
