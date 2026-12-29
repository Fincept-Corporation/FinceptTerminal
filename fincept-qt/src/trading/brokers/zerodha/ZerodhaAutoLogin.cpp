#include "trading/brokers/zerodha/ZerodhaAutoLogin.h"

#include "core/crypto/Totp.h"
#include "core/logging/Logger.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QEvent>
#include <QEventLoop>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkCookieJar>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrlQuery>

namespace fincept::trading::zerodha {
namespace {

// The real browser. On the heap and deleted through the event queue: a network manager on the stack
// leaves work behind in the run loop of macOS, which crashed the window hours later.
class KiteSession {
  public:
    KiteSession() : web_(new QNetworkAccessManager) { web_->setCookieJar(new QNetworkCookieJar(web_)); }
    ~KiteSession() {
        web_->deleteLater();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }
    KiteSession(const KiteSession&) = delete;
    KiteSession& operator=(const KiteSession&) = delete;

    KitePage open(const QUrl& url, const QByteArray& form) {
        QNetworkRequest request(url);
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
        request.setTransferTimeout(30'000); // the loop below has no end of its own
        if (!form.isEmpty())
            request.setHeader(QNetworkRequest::ContentTypeHeader, "application/x-www-form-urlencoded");
        QNetworkReply* reply = form.isEmpty() ? web_->get(request) : web_->post(request, form);
        QEventLoop loop;
        QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
        loop.exec();

        KitePage page;
        page.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        page.body = reply->readAll();
        page.moved_to = reply->attribute(QNetworkRequest::RedirectionTargetAttribute).toUrl();
        if (page.status == 0)
            page.error = reply->errorString();
        reply->deleteLater();
        return page;
    }

  private:
    QNetworkAccessManager* web_;
};

QByteArray kite_login_form(const QList<QPair<QString, QString>>& fields) {
    QByteArray form;
    for (const auto& [name, value] : fields)
        form += (form.isEmpty() ? "" : "&") + name.toLatin1() + '=' + QUrl::toPercentEncoding(value);
    return form;
}

// Why Kite did not go on: in its own words where it has any
QString kite_page_problem(const KitePage& page) {
    const QString said = QJsonDocument::fromJson(page.body).object().value("message").toString().simplified();
    if (!said.isEmpty())
        return said;
    return page.error.isEmpty() ? QStringLiteral("Kite's sign-in page answered HTTP %1.").arg(page.status) : page.error;
}

bool kite_own_page(const QUrl& url) {
    const QString host = '.' + url.host();
    return url.scheme() == QLatin1String("https") &&
           (host.endsWith(QLatin1String(".zerodha.com")) || host.endsWith(QLatin1String(".kite.trade")));
}

// The page where one signs in asks again, unless it is told that this has been done.
QUrl kite_signed_in_url(QUrl url) {
    QUrlQuery query(url);
    if (url.path().endsWith(QLatin1String("/connect/login")) && !query.hasQueryItem("skip_session")) {
        query.addQueryItem("skip_session", "true");
        url.setQuery(query);
    }
    return url;
}

} // namespace

KiteSignIn kite_sign_in(const QString& user_id, const QString& password, const QString& api_key,
                        const QString& totp_secret, const std::function<void(const QString&)>& progress,
                        const KiteBrowser& browser) {
    const auto refuse = [](const QString& why) { return KiteSignIn{{}, why}; };
    const auto report = [&progress](const QString& stage) {
        LOG_INFO("ZerodhaAutoLogin", stage);
        if (progress)
            progress(stage);
    };
    if (user_id.isEmpty() || password.isEmpty() || api_key.isEmpty())
        return refuse("Enter your Kite user id, password and API key.");
    const QString code = crypto::generate_totp(totp_secret, QDateTime::currentSecsSinceEpoch()).code;
    if (code.isEmpty())
        return refuse("The TOTP secret is not one: it consists of letters and the digits 2 to 7.");

    KiteSession session;
    const KiteBrowser open =
        browser ? browser : [&session](const QUrl& url, const QByteArray& form) { return session.open(url, form); };

    report("Logging in...");
    KitePage page = open(QUrl("https://kite.zerodha.com/api/login"),
                         kite_login_form({{"user_id", user_id}, {"password", password}}));
    const QString request_id =
        QJsonDocument::fromJson(page.body).object().value("data").toObject().value("request_id").toString();
    if (page.status != 200 || request_id.isEmpty())
        return refuse(kite_page_problem(page));

    report("Submitting 2FA...");
    page = open(QUrl("https://kite.zerodha.com/api/twofa"), kite_login_form({{"user_id", user_id},
                                                                             {"request_id", request_id},
                                                                             {"twofa_value", code},
                                                                             {"twofa_type", "totp"},
                                                                             {"skip_session", ""}}));
    if (page.status != 200) {
        const QString why = kite_page_problem(page);
        return refuse(why.contains("TOTP", Qt::CaseInsensitive) ? why + " Check the clock of this computer." : why);
    }

    report("Capturing request_token...");
    // The address Kite sends us back to is this app's own, often one nobody listens at: the token is
    // read from it, and it is never opened.
    for (const char* start : {"https://kite.zerodha.com/connect/login", "https://kite.zerodha.com/connect/finish"}) {
        QUrl at{QLatin1String(start)};
        at.setQuery(QUrlQuery{{"v", "3"}, {"api_key", api_key}});
        for (int hop = 0; hop < 10 && kite_own_page(at); ++hop) {
            at = kite_signed_in_url(at);
            page = open(at, {});
            if (page.status == 0)
                return refuse(kite_page_problem(page));
            if (page.moved_to.isEmpty())
                break;
            at = at.resolved(page.moved_to);
            const QString token = QUrlQuery(at).queryItemValue("request_token", QUrl::FullyDecoded);
            if (!token.isEmpty())
                return {token, {}};
        }
    }
    return refuse("Kite did not send this app a request token. Sign in once with the browser and allow the app there, "
                  "then try again.");
}

} // namespace fincept::trading::zerodha
