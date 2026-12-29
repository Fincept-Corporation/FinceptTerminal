#pragma once
// A broker adapter against canned answers: nothing leaves the machine, and a request without an
// answer comes back as HTTP 599, so a test notices it.

#include "trading/brokers/BrokerHttp.h"
#include "trading/instruments/InstrumentService.h"

#include <QJsonDocument>
#include <QUrl>
#include <QUrlQuery>
#include <QVector>

namespace fincept::trading {

struct SentRequest {
    QString method;
    QString url;
    QByteArray body;
    QMap<QString, QString> headers;

    QJsonObject json() const { return QJsonDocument::fromJson(body).object(); }
    QString query(const QString& name) const {
        return QUrlQuery(QUrl(url)).queryItemValue(name, QUrl::FullyDecoded);
    }
    QString form(const QString& name) const {
        return QUrlQuery(QString::fromUtf8(body)).queryItemValue(name, QUrl::FullyDecoded);
    }
    /// Noren's "jData=<json>&jKey=<token>"
    QJsonObject jdata() const { return QJsonDocument::fromJson(form("jData").toUtf8()).object(); }
};

class FakeBrokerServer {
  public:
    FakeBrokerServer() {
        InstrumentService::instance().rows.clear();
        BrokerHttp::instance().set_request_handler([this](const QString& method, const QString& url,
                                                          const QByteArray& body, const QString&,
                                                          const QMap<QString, QString>& headers) {
            sent.append({method, url, body, headers});
            BrokerHttpResponse r;
            r.status_code = 599;
            r.error = "no answer prepared for " + method + ' ' + url;
            for (auto it = answers_.crbegin(); it != answers_.crend(); ++it) {
                if (!url.contains(it->part))
                    continue;
                r.status_code = it->status;
                r.success = it->status >= 200 && it->status < 300;
                r.error = r.success ? QString() : QString("HTTP %1").arg(it->status);
                r.raw_body = QString::fromUtf8(it->body);
                r.json = QJsonDocument::fromJson(it->body).object();
                break;
            }
            return r;
        });
    }
    ~FakeBrokerServer() { BrokerHttp::instance().clear_request_handler(); }
    FakeBrokerServer(const FakeBrokerServer&) = delete;
    FakeBrokerServer& operator=(const FakeBrokerServer&) = delete;

    /// `body` for every request whose address contains `part`; the one set last wins.
    void answer(const QString& part, const QByteArray& body, int status = 200) {
        answers_.append({part, body, status});
    }

    QVector<SentRequest> sent;

  private:
    struct Answer {
        QString part;
        QByteArray body;
        int status;
    };
    QVector<Answer> answers_;
};

/// Puts a listing into the broker's instrument list.
inline Instrument& add_listing(const QString& symbol, const QString& exchange, const QString& brsymbol,
                               const QString& brexchange, qint64 token,
                               InstrumentType type = InstrumentType::EQ) {
    Instrument inst;
    inst.symbol = symbol;
    inst.exchange = exchange;
    inst.brsymbol = brsymbol;
    inst.brexchange = brexchange;
    inst.instrument_token = token;
    inst.exchange_token = token;
    inst.instrument_type = type;
    inst.lot_size = 1;
    inst.tick_size = 0.05;
    auto& rows = InstrumentService::instance().rows;
    rows.push_back(inst);
    return rows.back();
}

} // namespace fincept::trading
