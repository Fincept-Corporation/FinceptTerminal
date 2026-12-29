#pragma once
// PerpetualsProducer — publishes crypto:perpetuals:<exchange> (a PerpetualList) while somebody looks at it.

#include "datahub/Producer.h"
#include "services/crypto/Perpetuals.h"

#include <QObject>

namespace fincept::services::crypto {

class PerpetualsProducer : public QObject, public fincept::datahub::Producer {
    Q_OBJECT
  public:
    static PerpetualsProducer& instance();
    static QString topic(const QString& exchange_id);
    void ensure_registered_with_hub();

    QStringList topic_patterns() const override;
    void refresh(const QStringList& topics) override;
    int max_requests_per_sec() const override { return 2; }

  private:
    PerpetualsProducer() = default;
    void answer(const QString& exchange_id, const QJsonObject& reply);

    struct FirstLook {
        qint64 ms = 0;
        QHash<QString, double> interest;
    };
    QHash<QString, FirstLook> first_looks_; ///< per exchange
    bool registered_ = false;
};

} // namespace fincept::services::crypto
