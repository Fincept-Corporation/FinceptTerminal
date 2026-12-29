#pragma once
// A broker server whose answers depend on what is asked, or change from one time to the next.
// Fixed answers are easier with FakeBrokerServer (BrokerTestKit.h).

#include "BrokerTestKit.h"

#include <algorithm>
#include <functional>

namespace fincept::trading {

struct ScriptedAnswer {
    ScriptedAnswer(const QByteArray& text, int http_status = 200) : body(text), status(http_status) {}
    ScriptedAnswer(const char* text, int http_status = 200) : body(text), status(http_status) {}
    ScriptedAnswer(const QJsonObject& object) : body(QJsonDocument(object).toJson(QJsonDocument::Compact)) {}
    QByteArray body;
    int status = 200;
};

class ScriptedBrokerServer {
  public:
    using Script = std::function<ScriptedAnswer(const SentRequest& request)>;
    explicit ScriptedBrokerServer(Script script) {
        InstrumentService::instance().rows.clear();
        BrokerHttp::instance().set_request_handler([this, script](const QString& method, const QString& url,
                                                                  const QByteArray& body, const QString&,
                                                                  const QMap<QString, QString>& headers) {
            sent.append({method, url, body, headers});
            const ScriptedAnswer answer = script(sent.last());
            BrokerHttpResponse r;
            r.status_code = answer.status;
            r.success = answer.status >= 200 && answer.status < 300;
            r.error = r.success ? QString() : QString("HTTP %1").arg(answer.status);
            r.raw_body = QString::fromUtf8(answer.body);
            r.json = QJsonDocument::fromJson(answer.body).object();
            return r;
        });
    }
    ~ScriptedBrokerServer() { BrokerHttp::instance().clear_request_handler(); }
    ScriptedBrokerServer(const ScriptedBrokerServer&) = delete;
    ScriptedBrokerServer& operator=(const ScriptedBrokerServer&) = delete;

    /// How often an address with `part` in it was asked.
    int count(const QString& part) const {
        return static_cast<int>(
            std::count_if(sent.cbegin(), sent.cend(), [&part](const SentRequest& r) { return r.url.contains(part); }));
    }

    QVector<SentRequest> sent;
};

} // namespace fincept::trading
