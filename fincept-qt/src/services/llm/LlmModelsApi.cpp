// Per-provider model-list discovery. Async GET on the GUI thread (the QNAM needs
// it); the answer — OpenRouter's is over 1 MB — is parsed and shaped on a worker
// (ModelListParse), and models_fetched is emitted back on the GUI thread for the
// newest request of that provider only.

#include "auth/AuthManager.h"
#include "core/config/AppConfig.h"
#include "core/logging/Logger.h"
#include "services/llm/LlmContentExtractors.h"
#include "services/llm/LlmService.h"
#include "services/llm/ModelCatalog.h"
#include "services/llm/ModelListParse.h"
#include "services/llm/ProviderCatalog.h"
#include "storage/repositories/SettingsRepository.h"

#include <QByteArray>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QMetaObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>

#include <utility>

namespace fincept::ai_chat {

static constexpr const char* TAG = "LlmModelsApi";

namespace {
/// Newest fetch_models() request per provider (lower-case name). GUI thread only:
/// fetch_models() and every delivery run there. An answer for an older request
/// of the same provider is dropped — latest request wins.
QHash<QString, quint64>& llm_models_latest_request() {
    static QHash<QString, quint64> latest;
    return latest;
}

quint64 llm_models_next_request_id() {
    static quint64 last = 0;
    return ++last;
}

bool llm_models_is_latest(const QString& provider_key, quint64 request_id) {
    return llm_models_latest_request().value(provider_key) == request_id;
}
} // namespace

QString LlmService::ollama_root(const QString& base_url) {
    return ProviderCatalog::ollama_root(base_url);
}

QMap<QString, QString> LlmService::get_models_headers(const QString& provider, const QString& api_key) {
    QMap<QString, QString> h;
    const QString p = provider.toLower();
    QString key = api_key;
    // Same fallback as ensure_config — resolve via AuthManager
    // (session → SecureStorage), never the plaintext settings row (CR-08).
    if (p == "fincept" && key.isEmpty())
        key = fincept::auth::AuthManager::instance().fincept_api_key();
    if (const auto [name, value] = ProviderCatalog::auth_header(p, key); !name.isEmpty())
        h[QString::fromLatin1(name)] = QString::fromUtf8(value);
    if (p == "anthropic")
        h["anthropic-version"] = "2023-06-01";
    return h;
}

QStringList LlmService::parse_models_response(const QString& provider, const QByteArray& body) {
    // Pure parse + shaping in ModelListParse (any thread; fetch_models runs it on a worker).
    ParsedModelList parsed = parse_model_list(provider, body);
    if (!parsed.parsed)
        LOG_WARN(TAG, logf("Model list response could not be parsed", {{"provider", provider}, {"bytes", body.size()}}));
    // The list also says how long a reply each model can write: newer than any table here.
    ModelCatalog::learn(provider, parsed.facts);
    return std::move(parsed.models);
}

void LlmService::fetch_models(const QString& provider, const QString& api_key, const QString& base_url) {
    // This call is now the newest for its provider: any answer still on its way for
    // an earlier call (other key / base URL) is dropped when it arrives.
    const QString provider_key = provider.toLower();
    const quint64 request_id = llm_models_next_request_id();
    llm_models_latest_request().insert(provider_key, request_id);

    // fincept publishes no models endpoint — /research/llm/models is a 404, and
    // /research/llm/async takes no `model` field at all (the backend picks).
    if (provider.toLower() == "fincept") {
        emit models_fetched(provider,
                            {"MiniMax-M2.7", "MiniMax-M2.7-highspeed", "MiniMax-M2.5", "MiniMax-M2.5-highspeed"}, {});
        return;
    }

    const QString url = ProviderCatalog::models_endpoint(provider, base_url);
    if (url.isEmpty()) {
        emit models_fetched(provider, {},
                            QStringLiteral("There is no list of models at this address: type the model's id"));
        return;
    }

    // NAM must live on the main thread — its DNS/TLS path needs a pumping event loop.
    if (!models_nam_)
        models_nam_ = new QNetworkAccessManager(this);

    QNetworkRequest req{QUrl(url)};
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    auto headers = get_models_headers(provider, api_key);
    for (auto it = headers.constBegin(); it != headers.constEnd(); ++it)
        req.setRawHeader(it.key().toUtf8(), it.value().toUtf8());

    LOG_DEBUG(TAG, logf("Model list fetch started", {{"provider", provider}, {"url", log_url(url)}}));

    QNetworkReply* reply = models_nam_->get(req);

    reply->setProperty("_provider", provider);
    auto* timer = new QTimer(reply);
    timer->setSingleShot(true);
    connect(timer, &QTimer::timeout, reply, [reply]() {
        if (reply->isRunning())
            reply->abort();
    });
    timer->start(15000);

    connect(reply, &QNetworkReply::finished, this, [this, reply, provider_key, request_id]() {
        reply->deleteLater();
        const QString p = reply->property("_provider").toString();

        // A newer fetch for this provider was started meanwhile: its answer is
        // the one the settings page waits for (and this one is never parsed).
        if (!llm_models_is_latest(provider_key, request_id)) {
            LOG_DEBUG(TAG, logf("Model list answer dropped, a newer fetch is running", {{"provider", p}}));
            return;
        }

        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();

        if (reply->error() != QNetworkReply::NoError || status < 200 || status >= 300) {
            QString error;
            if (reply->error() == QNetworkReply::OperationCanceledError)
                error = "Request timed out";
            else {
                error = reply->errorString();
                if (error.isEmpty())
                    error = QString("HTTP %1").arg(status);
            }
            // Logged before the provider's message is folded in: that text is for the
            // user (it can echo a masked key fragment), not for the log file. Qt's
            // errorString() embeds the request URL: scrubbed for the log.
            LOG_WARN(TAG, logf("Model list fetch failed", {{"provider", p},
                                                           {"status", status},
                                                           {"qt_error", static_cast<int>(reply->error())},
                                                           {"error", log_scrub(error)}}));
            // Qt's "server replied: Unauthorized" says nothing about WHY — the provider's
            // JSON body usually does ("API key not valid", "model access denied", …).
            if (reply->error() != QNetworkReply::OperationCanceledError) {
                const QString server_msg = parse_server_error_message(reply->readAll());
                if (!server_msg.isEmpty())
                    error = status > 0 ? QString("HTTP %1: %2").arg(status).arg(server_msg) : server_msg;
            }
            emit models_fetched(p, {}, error);
            return;
        }

        // Parse and shape on a worker (OpenRouter's list is over 1 MB); the result
        // comes back to this (GUI) thread and is emitted only while this request
        // is still the newest for its provider.
        QPointer<LlmService> self = this;
        QThreadPool::globalInstance()->start([self, p, provider_key, request_id, body = reply->readAll()]() {
            QStringList models = parse_models_response(p, body); // pure + one log line
            if (!self)
                return;
            QMetaObject::invokeMethod(
                self.data(),
                [self, p, provider_key, request_id, models = std::move(models)]() {
                    if (!self)
                        return;
                    if (!llm_models_is_latest(provider_key, request_id)) {
                        LOG_DEBUG(TAG, logf("Model list answer dropped, a newer fetch is running", {{"provider", p}}));
                        return;
                    }
                    const QString error = models.isEmpty() ? QStringLiteral("No models found") : QString();
                    LOG_DEBUG(TAG, logf("Model list fetched", {{"provider", p}, {"count", models.size()}}));
                    emit self->models_fetched(p, models, error);
                },
                Qt::QueuedConnection);
        });
    });
}

} // namespace fincept::ai_chat
