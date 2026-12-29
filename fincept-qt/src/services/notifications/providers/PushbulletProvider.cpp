#include "services/notifications/providers/PushbulletProvider.h"

#include "services/notifications/providers/ProviderHttp.h"

#include <QJsonObject>

#include <utility>

namespace fincept::notifications {

void PushbulletProvider::load_fields(SettingsRepository& r, const QString& cat) {
    api_key_ = get_secret(r, cat + ".api_key");
    channel_tag_ = get_str(r, cat + ".channel_tag");
}

void PushbulletProvider::save_fields(SettingsRepository& r, const QString& cat) {
    set_secret(r, cat + ".api_key", api_key_, cat);
    r.set(cat + ".channel_tag", channel_tag_, cat);
}

void PushbulletProvider::send(const NotificationRequest& req, DeliveryCallback cb) {
    if (!is_configured()) {
        cb(not_configured());
        return;
    }

    // Pushbullet takes the API key in the "Access-Token" header. It used to be
    // embedded in the URL as basic-auth userinfo, which is a credential in a URL.
    QJsonObject body;
    body["type"] = "note";
    body["title"] = req.title;
    body["body"] = req.message;
    if (!channel_tag_.isEmpty())
        body["channel_tag"] = channel_tag_;
    // A second push with the same guid returns the first one instead of a duplicate.
    body["guid"] = req.dedup_key;

    // A push object on success; {"error":{"message":…}} is a failure.
    DeliveryRequest request;
    request.service = DeliveryService::Pushbullet;
    request.url = QStringLiteral("https://api.pushbullet.com/v2/pushes");
    request.json = body;
    request.headers.insert("Access-Token", api_key_.toUtf8());
    send_delivery(request, std::move(cb));
}

} // namespace fincept::notifications
