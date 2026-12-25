// LlmHttpHelpers.cpp — synchronous HTTP, SSE chunk parsing, and token-usage
// extraction used by LlmService. These are static methods of LlmService living
// in this TU so the main file stays smaller.

#include "auth/AuthManager.h"
#include "network/http/HttpClient.h"
#include "services/llm/LlmContentExtractors.h"
#include "services/llm/LlmErrors.h"
#include "services/llm/LlmRequestPolicy.h"
#include "services/llm/LlmService.h"

#include <QCoreApplication>
#include <QEvent>
#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QString>
#include <QThreadStorage>
#include <QTimer>
#include <QUrl>

namespace fincept::ai_chat {

// ── Per-thread QNetworkAccessManager ───────────────────────────────────────
// Every request used to build (and tear down) its own QNAM — which means its
// own internal HTTP thread and a fresh TCP + TLS handshake (~100-300 ms) for
// every chat turn, every tool-loop round and every Fincept status poll. One QNAM
// per thread keeps keep-alive connections across all of those: a tool loop
// re-posts to the same host from the same worker thread round after round.
//
// QThreadStorage owns it: the QNAM is deleted on its own thread when that thread
// exits, from QThreadPrivate::finish() BEFORE the thread's event dispatcher is
// destroyed, so socket teardown happens while a dispatcher still exists (the
// constraint the old heap-allocate + deleteLater + drain dance existed for).
//
// Cookies are neither sent nor stored on requests through it (see
// prepare_thread_nam_request) — a fresh per-request QNAM never carried any, and
// a shared jar must not start replaying cookies from earlier responses.
QNetworkAccessManager* LlmService::thread_nam() {
    static QThreadStorage<QNetworkAccessManager*> tls_nam;
    if (!tls_nam.hasLocalData())
        tls_nam.setLocalData(new QNetworkAccessManager);
    return tls_nam.localData();
}

void LlmService::prepare_thread_nam_request(QNetworkRequest& req) {
    req.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    req.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
}

// ── Provider error-body → message ──────────────────────────────────────────
// Shared by the blocking (eventloop_request) and streaming (do_streaming_request)
// paths so both surface the provider's real reason rather than Qt's generic
// transport string.
QString parse_server_error_message(const QByteArray& body) {
    auto err_doc = QJsonDocument::fromJson(body);
    if (err_doc.isNull() || !err_doc.isObject())
        return {};
    QJsonObject ej = err_doc.object();

    QString server_msg;
    // Top-level {"message": ...} (OpenAI/Anthropic legacy shape).
    if (ej.contains("message") && ej["message"].isString())
        server_msg = ej["message"].toString();

    // Nested {"error": {"message": ..., "metadata": {"raw": ...}}}
    // (OpenAI current, AIHubMix, OpenRouter, DeepSeek, Groq all use this shape).
    if (server_msg.isEmpty() && ej.contains("error") && ej["error"].isObject()) {
        QJsonObject eo = ej["error"].toObject();
        if (eo.contains("message") && eo["message"].isString())
            server_msg = eo["message"].toString();
        // OpenRouter surfaces upstream errors in metadata.raw.
        if (eo.contains("metadata") && eo["metadata"].isObject()) {
            QJsonObject md = eo["metadata"].toObject();
            QString raw = md["raw"].toString();
            QString provider_name = md["provider_name"].toString();
            if (!raw.isEmpty())
                server_msg += " (upstream " + provider_name + ": " + raw + ")";
        }
    }

    // Some gateways return {"error": "<string>"} — surface it verbatim.
    if (server_msg.isEmpty() && ej.contains("error") && ej["error"].isString())
        server_msg = ej["error"].toString();

    return server_msg;
}

// ── Fincept API refusal (401 / 403) → AuthManager / HttpClient ─────────────
// See LlmErrors.h. Callers pass only replies from the Fincept API.
QString report_fincept_refusal(int http_status, const QByteArray& body, const QString& sent_session_token,
                               bool session_expired) {
    if (http_status != 401 && http_status != 403)
        return {};
    // {"success": false, "message": <string | {"error", "message", "hint"}>, "error_code"}
    const QString server_msg = fincept::HttpClient::error_text_from_body(QJsonDocument::fromJson(body).object());
    if (http_status == 403 && fincept::HttpClient::instance().report_forbidden_response(body)) {
        // IP block: the account is fine, so no sign-in advice — just what the server said.
        return server_msg.isEmpty() ? QStringLiteral("The Fincept server has temporarily blocked requests from this "
                                                     "network. Please try again later.")
                                    : server_msg;
    }
    if (http_status == 401)
        fincept::auth::AuthManager::instance().handle_unauthorized(sent_session_token, session_expired);
    return make_fincept_error(LlmErrorKind::FinceptAuth, {}, server_msg);
}

// HTTP statuses that mean "the provider did not process this request": rate
// limiting and transient upstream/overload errors (529 is Anthropic's
// "overloaded"). A tool loop re-posts the whole transcript every round, so one
// blip on round 7 used to throw away six rounds of tool work; one retry after a
// short backoff recovers the common case without hiding a persistent failure.
static bool llm_http_is_transient_status(int status) {
    return status == 429 || status == 500 || status == 502 || status == 503 || status == 504 || status == 529;
}

// ── Blocking POST ──────────────────────────────────────────────────────────
// Background-thread only. Delegates to eventloop_request which works for
// Cloudflare-protected endpoints (the old waitForReadyRead() path failed
// during TLS negotiation behind Cloudflare). Retries once on a transient
// status (see above).
LlmService::HttpResult LlmService::blocking_post(const QString& url, const QJsonObject& body,
                                                 const QMap<QString, QString>& headers, int timeout_ms) {
    QByteArray json_data = QJsonDocument(body).toJson(QJsonDocument::Compact);
    HttpResult r = eventloop_request("POST", url, json_data, headers, timeout_ms);
    if (!r.success && !r.cancelled && llm_http_is_transient_status(r.status)) {
        // Honour Retry-After when the provider sends one, within sane bounds.
        const int backoff_ms = std::clamp(r.retry_after_s * 1000, 2000, 15000);
        LOG_WARN("LlmService", QString("POST failed with HTTP %1 — retrying once in %2 ms").arg(r.status).arg(backoff_ms));
        if (detail::cancellable_sleep(backoff_ms))
            r = eventloop_request("POST", url, json_data, headers, timeout_ms);
        else
            r.cancelled = true;
    }
    return r;
}

// ── Blocking GET ───────────────────────────────────────────────────────────
LlmService::HttpResult LlmService::blocking_get(const QString& url, const QMap<QString, QString>& headers,
                                                int timeout_ms) {
    return eventloop_request("GET", url, {}, headers, timeout_ms);
}

// ── QEventLoop-based HTTP ──────────────────────────────────────────────────
// Required for endpoints behind Cloudflare (api.finceptterminal.ai) because
// QNetworkAccessManager needs an event loop to process TLS/SSL handshakes
// and HTTP redirects.
LlmService::HttpResult LlmService::eventloop_request(const QString& method, const QString& url, const QByteArray& body,
                                                     const QMap<QString, QString>& headers, int timeout_ms) {
    HttpResult result;

    // ── Lifetime note ─────────────────────────────────────────────────────────
    // The QNetworkReply MUST outlive the local QEventLoop *and* its
    // DeferredDelete must be drained before this function returns. A
    // stack-allocated QNAM here used to crash the main thread hours later
    // (issue: KERN_INVALID_ADDRESS @ 0x3f inside QIODevice::channelReadyRead
    // via qt_mac_socket_callback) — Qt's macOS CFSocket bridge fires runloop
    // callbacks against socket QObjects whose d_ptr has been torn down with the
    // NAM. The NAM is now the thread's long-lived one (thread_nam(), deleted at
    // thread exit while the dispatcher still exists); the reply is still
    // deleteLater'd and drained here.
    QNetworkAccessManager* nam = thread_nam();
    QNetworkRequest req{QUrl(url)};
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    for (auto it = headers.constBegin(); it != headers.constEnd(); ++it)
        req.setRawHeader(it.key().toUtf8(), it.value().toUtf8());
    prepare_thread_nam_request(req);

    QNetworkReply* reply = (method == "GET") ? nam->get(req) : nam->post(req, body);

    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    timer.start(timeout_ms);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    // A POST to a slow reasoning model can sit here for the full timeout; poll the
    // cancel flag so a user's Stop takes effect within ~100 ms instead.
    QTimer cancel_poll;
    cancel_poll.setInterval(100);
    QObject::connect(&cancel_poll, &QTimer::timeout, &loop, [&loop]() {
        if (detail::cancel_requested())
            loop.quit();
    });
    cancel_poll.start();
    loop.exec();
    cancel_poll.stop();

    auto drain = [&]() {
        reply->deleteLater();
        // Drain DeferredDelete events on the current thread so the reply tears
        // down while a dispatcher still exists.
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    };

    if (!reply->isFinished()) {
        reply->abort();
        result.cancelled = detail::cancel_requested();
        result.error = result.cancelled ? QStringLiteral("Request cancelled") : QStringLiteral("Request timed out");
        if (result.cancelled)
            LOG_DEBUG("LlmService", logf("LLM request cancelled", {{"method", method}, {"url", log_url(url)}}));
        else
            LOG_WARN("LlmService", logf("LLM request timed out",
                                        {{"method", method}, {"url", log_url(url)}, {"timeout_ms", timeout_ms}}));
        drain();
        return result;
    }

    result.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    result.body = reply->readAll();
    result.success = (result.status >= 200 && result.status < 300);
    if (!result.success) {
        // The Fincept API marks a replaced session token this way (401 only).
        result.session_expired =
            reply->rawHeader("X-Session-Expired").trimmed().compare("true", Qt::CaseInsensitive) == 0;
        bool ok = false;
        const int retry_after = QString::fromLatin1(reply->rawHeader("Retry-After")).trimmed().toInt(&ok);
        result.retry_after_s = ok && retry_after > 0 ? retry_after : 0;
        const QString server_msg = parse_server_error_message(result.body);
        // status == 0 is a transport failure (DNS, refused, TLS) — "HTTP 0:" in
        // front of Qt's message read as a server reply that never happened.
        if (server_msg.isEmpty())
            result.error = result.status > 0 ? QString("HTTP %1: %2").arg(result.status).arg(reply->errorString())
                                             : reply->errorString();
        else
            result.error = QString("HTTP %1: %2").arg(result.status).arg(server_msg);
        // Transport-layer line (policy B.2.1). Refusals the callers turn into a sign-in /
        // credits message (401/402/403) and 404 are expected answers: DEBUG.
        const bool expected = result.status == 401 || result.status == 402 || result.status == 403 ||
                              result.status == 404;
        if (expected)
            LOG_DEBUG("LlmService", logf("LLM request refused", {{"method", method},
                                                                 {"url", log_url(url)},
                                                                 {"status", result.status},
                                                                 {"error", result.error}}));
        else
            LOG_WARN_RL("LlmService", QUrl(url).host() + QLatin1Char('|') + QString::number(result.status), 60000,
                        logf("LLM request failed", {{"method", method},
                                                    {"url", log_url(url)},
                                                    {"status", result.status},
                                                    {"error", result.error}}));
    }
    drain();
    return result;
}

// ── <think> reasoning stripping ────────────────────────────────────────────
// Reasoning models (MiniMax M2.7, DeepSeek-R1, …) embed chain-of-thought in
// <think>…</think> blocks inside the visible content. Strip those so the chat
// bubble only shows the answer. Streaming uses a stateful filter inline in
// do_streaming_request; this helper is for non-streamed bodies (tool-loop
// final synthesis, Gemini/Fincept fallback).
QString strip_think_blocks(QString content) {
    static const QRegularExpression rx(QStringLiteral("<\\s*think\\s*>[\\s\\S]*?<\\s*/\\s*think\\s*>"),
                                       QRegularExpression::CaseInsensitiveOption);
    content.remove(rx);
    // Drop a dangling unmatched <think>…(no closing) — emit nothing past it.
    static const QRegularExpression rx_open(QStringLiteral("<\\s*think\\s*>[\\s\\S]*$"),
                                            QRegularExpression::CaseInsensitiveOption);
    content.remove(rx_open);
    return content.trimmed();
}

// ── SSE chunk → text ───────────────────────────────────────────────────────
LlmService::SseDelta LlmService::parse_sse_chunk(const QString& data, const QString& provider) {
    auto doc = QJsonDocument::fromJson(data.toUtf8());
    if (doc.isNull() || !doc.isObject())
        return {};
    QJsonObject j = doc.object();

    if (provider == "anthropic") {
        // delta is a tagged union. text_delta carries the final answer;
        // thinking_delta carries the chain-of-thought for extended-thinking
        // models (claude-3-7 / claude-opus-4+ with `thinking` param). Surfacing
        // both keeps the UI responsive during long reasoning phases, but they
        // must stay on SEPARATE channels so the UI doesn't mix reasoning into the
        // answer. Other delta types (input_json_delta, signature_delta) aren't rendered.
        if (j["type"].toString() == "content_block_delta") {
            QJsonObject delta = j["delta"].toObject();
            const QString dtype = delta["type"].toString();
            if (dtype == "text_delta")
                return {delta["text"].toString(), false};
            if (dtype == "thinking_delta")
                return {delta["thinking"].toString(), true};
        }
        return {};
    }

    // OpenAI-compatible
    QJsonArray choices = j["choices"].toArray();
    if (!choices.isEmpty()) {
        QJsonObject delta = choices[0].toObject()["delta"].toObject();
        if (!delta["content"].isNull() && !delta["content"].isUndefined()) {
            QString s = delta["content"].toString();
            if (!s.isEmpty())
                return {s, false};
        }
        // Reasoning models (kimi-k2.5 / kimi-k2.6 / kimi-k2-thinking*, deepseek-reasoner,
        // GLM / MiniMax / grok-4 reasoning variants) stream their chain-of-thought as
        // `delta.reasoning_content` and only emit `delta.content` after reasoning
        // completes. Tag it as reasoning so the caller routes it to the separate,
        // collapsible Thinking section instead of concatenating it into the answer.
        if (!delta["reasoning_content"].isNull() && !delta["reasoning_content"].isUndefined()) {
            QString s = delta["reasoning_content"].toString();
            if (!s.isEmpty())
                return {s, true};
        }
        // Refusal deltas — newer OpenAI and some Groq safety paths stream a
        // `refusal` field in place of `content` when the model declines.
        if (!delta["refusal"].isNull() && !delta["refusal"].isUndefined())
            return {delta["refusal"].toString(), false};
    }
    return {};
}

// ── Token usage extraction ─────────────────────────────────────────────────
void LlmService::parse_usage(LlmResponse& resp, const QJsonObject& rj, const QString& provider) {
    if (rj.contains("usageMetadata")) { // Gemini generateContent
        const QJsonObject g = rj["usageMetadata"].toObject();
        resp.prompt_tokens = g["promptTokenCount"].toInt();
        resp.completion_tokens = g["candidatesTokenCount"].toInt();
        resp.total_tokens = g.contains("totalTokenCount") ? g["totalTokenCount"].toInt()
                                                          : resp.prompt_tokens + resp.completion_tokens;
        return;
    }
    if (!rj.contains("usage"))
        return;
    QJsonObject u = rj["usage"].toObject();
    if (provider == "anthropic") {
        resp.prompt_tokens = u["input_tokens"].toInt();
        resp.completion_tokens = u["output_tokens"].toInt();
        resp.total_tokens = resp.prompt_tokens + resp.completion_tokens;
    } else {
        resp.prompt_tokens = u["prompt_tokens"].toInt();
        resp.completion_tokens = u["completion_tokens"].toInt();
        resp.total_tokens = u["total_tokens"].toInt();
    }
}

} // namespace fincept::ai_chat
