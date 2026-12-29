#pragma once
// TEST STUB for tst_equity_financials_compare: the test gives the exchange rate.

#include <QHash>
#include <QList>
#include <QObject>
#include <QPair>
#include <QString>

#include <optional>

namespace fincept::services {

class FxRateService : public QObject {
    Q_OBJECT
  public:
    using CurrencyPair = QPair<QString, QString>;
    static FxRateService& instance() {
        static FxRateService s;
        return s;
    }
    std::optional<double> rate(const QString& from, const QString& to) const {
        const auto it = rates.constFind(from + to);
        return it == rates.constEnd() ? std::nullopt : std::optional<double>(it.value());
    }
    void ensure(const QList<CurrencyPair>& pairs) { asked += pairs; }

    QHash<QString, double> rates;
    QList<CurrencyPair> asked;

  signals:
    void rates_changed();
};

} // namespace fincept::services
