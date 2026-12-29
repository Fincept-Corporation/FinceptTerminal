#include "services/alpha_arena/ArenaLlmClient.h"

#include "auth/AuthManager.h"
#include "core/config/AppConfig.h"
#include "core/config/Brand.h"
#include "services/alpha_arena/HarnessArenaClient.h"
#include "services/llm/LlmErrors.h"
#include "services/llm/ModelCatalog.h"
#include "services/llm/ProviderCatalog.h"

#include <QDateTime>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>

namespace fincept::arena {
using fincept::ai_chat::ModelCatalog;
using fincept::ai_chat::ProviderCatalog;

ArenaLlmClient::ArenaLlmClient(QObject* parent) : IArenaLlmClient(parent) {
    nam_ = new QNetworkAccessManager(this);
}

void ArenaLlmClient::complete(const ArenaLlmRequest& req, std::function<void(ArenaLlmResult)> cb) {
    // An agent-harness competitor ("harness:<id>"): a harness process, not HTTP.
    if (ProviderCatalog::is_harness(req.provider)) {
        auto* harness = findChild<HarnessArenaClient*>(QString(), Qt::FindDirectChildrenOnly);
        if (!harness)
            harness = new HarnessArenaClient(this);
        harness->complete(req, std::move(cb));
        return;
    }
    const QString p = req.provider.toLower();
    QString url = ProviderCatalog::chat_endpoint(p, req.base_url, req.model_id);
    if (p == "fincept")
        url = fincept::AppConfig::instance().api_base_url() + "/research/chat";
    if (url.isEmpty()) {
        ArenaLlmResult r;
        r.error = "no endpoint for provider " + p;
        cb(r);
        return;
    }

    QNetworkRequest nr{QUrl(url)};
    nr.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    if (const auto [name, value] = ProviderCatalog::auth_header(p, req.api_key); !name.isEmpty())
        nr.setRawHeader(name, value);
    if (p == "anthropic") {
        nr.setRawHeader("anthropic-version", "2023-06-01");
    } else if (p == "fincept") {
        const auto& sess = fincept::auth::AuthManager::instance().session();
        if (!sess.session_token.isEmpty())
            nr.setRawHeader("X-Session-Token", sess.session_token.toUtf8());
        nr.setRawHeader("User-Agent", brand::user_agent().toLatin1());
    }

    const qint64 t0 = QDateTime::currentMSecsSinceEpoch();
    QNetworkReply* reply = nam_->post(nr, arena_request_body(req));
    auto* timeout = new QTimer(reply);
    timeout->setSingleShot(true);
    QObject::connect(timeout, &QTimer::timeout, reply, &QNetworkReply::abort);
    timeout->start(req.timeout_ms);

    const QString provider = p;
    // What the request asked for at most; /research/chat takes no limit.
    const int limit =
        p == QLatin1String("fincept") ? 0 : ModelCatalog::reply_limit(p, req.model_id, req.max_tokens, false);
    QObject::connect(reply, &QNetworkReply::finished, this, [reply, provider, limit, t0, cb]() {
        reply->deleteLater();
        ArenaLlmResult r;
        r.latency_ms = QDateTime::currentMSecsSinceEpoch() - t0;
        const QByteArray body = reply->readAll();
        if (reply->error() == QNetworkReply::OperationCanceledError) {
            r.error = "timeout";
            cb(r);
            return;
        }
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (provider == QLatin1String("fincept")) {
            // Refused by the Fincept API (only — a 401 from another provider is
            // about the user's own key there). This QNAM bypasses HttpClient, so
            // report it: a replaced session token is dropped / a revoked key
            // signs out (401), an IP block pauses polling (403). The decision
            // row records the server's reason.
            if (status == 401 || status == 403) {
                r.error = fincept::ai_chat::report_fincept_refusal(
                    status, body, QString::fromUtf8(reply->request().rawHeader("X-Session-Token")),
                    reply->rawHeader("X-Session-Expired").trimmed().compare("true", Qt::CaseInsensitive) == 0);
                cb(r);
                return;
            }
            // Out of credits: the same readable sentence the AI Chat shows,
            // recorded on the decision row instead of a JSON blob.
            const auto kind = fincept::ai_chat::classify_fincept_failure(status, QString::fromUtf8(body));
            if (status >= 400 && kind != fincept::ai_chat::LlmErrorKind::Other) {
                r.error = fincept::ai_chat::make_fincept_error(kind, QString::fromUtf8(body));
                cb(r);
                return;
            }
        }
        if (reply->error() != QNetworkReply::NoError && body.isEmpty()) {
            r.error = reply->errorString();
            cb(r);
            return;
        }
        if (status >= 400 && provider != QLatin1String("fincept"))
            if (const QString said = fincept::ai_chat::parse_server_error_message(body); !said.isEmpty()) {
                r.error = QStringLiteral("HTTP %1: %2").arg(status).arg(said);
                cb(r);
                return;
            }
        // Provider errors often arrive as HTTP 4xx with a JSON body — parse it.
        ArenaLlmResult parsed = arena_read_reply(provider, body, limit);
        parsed.latency_ms = r.latency_ms;
        cb(parsed);
    });
}

} // namespace fincept::arena
