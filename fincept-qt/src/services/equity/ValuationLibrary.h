// src/services/equity/ValuationLibrary.h
//
// The valuations a user has kept (table equity_valuations): save, list, rename, delete, export to
// Excel. GUI thread; the export writes its file on a worker.
#pragma once

#include "core/result/Result.h"
#include "services/equity/SavedValuation.h"

#include <QObject>
#include <QString>
#include <QVector>

#include <functional>
#include <optional>

namespace fincept::services::equity {

struct SavedValuation {
    qint64 id = 0;
    QString symbol;
    QString company;
    QString name;
    QString note;
    qint64 created_at = 0; ///< epoch s
    valuation::Assumptions assumptions;
    std::optional<double> value;  ///< per quoted share, in assumptions.currency
    std::optional<double> upside; ///< against the price then; a fraction
    std::optional<double> quote;  ///< that price as quoted …
    QString quote_currency;       ///< … in this currency
};

class ValuationLibrary : public QObject {
    Q_OBJECT
  public:
    static ValuationLibrary& instance();

    /// Of one symbol, newest first.
    Result<QVector<SavedValuation>> list(const QString& symbol) const;
    /// Keep `v` as of now: its value and upside are computed from the assumptions.
    Result<qint64> save(SavedValuation v);
    Result<void> rename(const SavedValuation& v, const QString& name, const QString& note);
    Result<void> remove(const SavedValuation& v);

    /// One sheet each, with live formulas. `done` runs on the GUI thread while `context` lives;
    /// its argument is empty when the file was written, else the reason.
    void export_xlsx(const QString& path, const QVector<SavedValuation>& valuations, QObject* context,
                     std::function<void(const QString& error)> done);

  signals:
    void changed(const QString& symbol);

  private:
    ValuationLibrary() = default;
};

} // namespace fincept::services::equity
