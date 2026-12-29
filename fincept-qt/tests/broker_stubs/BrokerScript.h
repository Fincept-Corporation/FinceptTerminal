#pragma once
// A broker's server that follows a script: answers by method and address, one after the other when
// there are several, and a request nobody has prepared for comes back as HTTP 599.

#include "BrokerTestKit.h"

#include <QMap>

namespace fincept::trading {

class BrokerScript {
  public:
    BrokerScript() {
        BrokerHttp::instance().set_request_handler([this](const QString& method, const QString& url,
                                                          const QByteArray& body, const QString&,
                                                          const QMap<QString, QString>& headers) {
            sent.append({method, url, body, headers});
            QString best;
            for (auto it = answers_.cbegin(); it != answers_.cend(); ++it) {
                if (it.key().section(' ', 0, 0) == method && url.contains(it.key().section(' ', 1)) &&
                    it.key().size() > best.size())
                    best = it.key();
            }
            BrokerHttpResponse r;
            r.status_code = 599;
            r.error = "no answer prepared for " + method + ' ' + url;
            if (!best.isEmpty()) {
                QVector<Answer>& queue = answers_[best];
                const Answer answer = queue.size() > 1 ? queue.takeFirst() : queue.first();
                r.status_code = answer.status;
                r.success = answer.status >= 200 && answer.status < 300;
                r.error = r.success            ? QString()
                          : answer.status == 0 ? QStringLiteral("Request timed out, outcome unknown")
                                               : QStringLiteral("HTTP %1").arg(answer.status);
                r.raw_body = QString::fromUtf8(answer.body);
                r.json = QJsonDocument::fromJson(answer.body).object();
            }
            return r;
        });
    }
    ~BrokerScript() { BrokerHttp::instance().clear_request_handler(); }
    Q_DISABLE_COPY(BrokerScript)

    /// `body` for a request like "GET /v2/orders": the longest part of an address that fits wins.
    /// Several answers to the same request come one after the other, and the last one stays.
    /// Status 0 = no answer came back.
    void on(const QString& request, const QByteArray& body, int status = 200) {
        answers_[request].append({body, status});
    }

    /// From now on this answer, whatever was prepared for the request before.
    void change(const QString& request, const QByteArray& body, int status = 200) {
        answers_[request] = {{body, status}};
    }

    /// The requests of one kind that were made.
    QVector<SentRequest> made(const QString& request) const {
        QVector<SentRequest> out;
        for (const SentRequest& s : sent) {
            if (s.method == request.section(' ', 0, 0) && s.url.contains(request.section(' ', 1)))
                out.append(s);
        }
        return out;
    }

    QVector<SentRequest> sent;

  private:
    struct Answer {
        QByteArray body;
        int status;
    };
    QMap<QString, QVector<Answer>> answers_;
};

} // namespace fincept::trading
