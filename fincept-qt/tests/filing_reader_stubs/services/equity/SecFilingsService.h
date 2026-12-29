#pragma once
// TEST STUB for tst_filing_reader: remembers which documents are asked for; the test answers.

#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>

namespace fincept::services::equity {

class SecFilingsService : public QObject {
    Q_OBJECT
  public:
    static SecFilingsService& instance() {
        static SecFilingsService s;
        return s;
    }
    QString read_document(const QString& url, const QString&, const QString& old_url = {}) {
        asked << (old_url.isEmpty() ? url : url + QLatin1Char('|') + old_url);
        return asked.last();
    }

    QStringList asked;

  signals:
    void document_ready(QString key, QJsonObject data);
    void document_failed(QString key, QString error);
};

} // namespace fincept::services::equity
