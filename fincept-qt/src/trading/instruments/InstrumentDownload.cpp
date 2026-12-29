#include "trading/instruments/InstrumentDownload.h"

#include "core/logging/Logger.h"

#include <QCoreApplication>
#include <QEvent>
#include <QEventLoop>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QThread>
#include <QTimer>
#include <QUrl>

namespace fincept::trading {

namespace {

constexpr int kListDownloadLimitMs = 10 * 60 * 1000; // for a server that trickles for ever

// Run one request to completion on a private QNAM and return the raw body.
QByteArray run_request(const QString& method, const QString& url, const QByteArray& body, const QString& content_type,
                       const QMap<QString, QString>& headers, int stall_ms) {
    const auto* app = QCoreApplication::instance();
    if (app && QThread::currentThread() == app->thread()) {
        LOG_ERROR("InstrumentDownload", logf("Blocking download refused on the GUI thread", {{"url", log_url(url)}}));
        return {};
    }

    auto* nam = new QNetworkAccessManager;
    QNetworkRequest req{QUrl(url)};
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setTransferTimeout(stall_ms);
    for (auto it = headers.constBegin(); it != headers.constEnd(); ++it)
        req.setRawHeader(it.key().toUtf8(), it.value().toUtf8());

    QNetworkReply* reply = nullptr;
    if (method == "POST") {
        if (!content_type.isEmpty())
            req.setHeader(QNetworkRequest::ContentTypeHeader, content_type);
        reply = nam->post(req, body);
    } else {
        reply = nam->get(req);
    }

    QEventLoop loop;
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    if (app) // closing the terminal must not wait for a list
        QObject::connect(app, &QCoreApplication::aboutToQuit, &loop, &QEventLoop::quit);
    QTimer::singleShot(kListDownloadLimitMs, &loop, &QEventLoop::quit);
    loop.exec();

    auto drain = [&]() {
        reply->deleteLater();
        nam->deleteLater();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    };

    if (!reply->isFinished()) {
        reply->abort();
        LOG_ERROR("InstrumentDownload", logf("Instrument master download given up", {{"url", log_url(url)}}));
        drain();
        return {};
    }

    if (reply->error() != QNetworkReply::NoError) {
        LOG_ERROR("InstrumentDownload", logf("Instrument master download failed",
                                             {{"url", log_url(url)},
                                              {"status", reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt()},
                                              {"error", reply->errorString().replace(url, log_url(url))}}));
        drain();
        return {};
    }

    QByteArray data = reply->readAll();
    drain();
    LOG_DEBUG("InstrumentDownload", logf("Instrument master downloaded", {{"url", log_url(url)}, {"bytes", data.size()}}));
    return data;
}

} // namespace

QByteArray http_get_blocking(const QString& url, const QMap<QString, QString>& headers, int stall_ms) {
    return run_request("GET", url, {}, {}, headers, stall_ms);
}

QByteArray http_post_blocking(const QString& url, const QByteArray& body, const QString& content_type,
                              const QMap<QString, QString>& headers, int stall_ms) {
    return run_request("POST", url, body, content_type, headers, stall_ms);
}

} // namespace fincept::trading
