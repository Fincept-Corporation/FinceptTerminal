#pragma once
// TEST STUB for tst_saved_valuations_panel: the table of saved valuations in memory.

#include "core/result/Result.h"

#include <QString>
#include <QVector>

#include <optional>

namespace fincept {

struct ValuationRow {
    qint64 id = 0;
    QString symbol;
    QString company;
    QString name;
    QString note;
    qint64 created_at = 0;
    QString method;
    QString currency;
    std::optional<double> value_per_share;
    std::optional<double> price;
    QString price_currency;
    std::optional<double> upside;
    QString inputs_json;
};

class ResearchDeskRepository {
  public:
    static ResearchDeskRepository& instance() {
        static ResearchDeskRepository r;
        return r;
    }
    Result<QVector<ValuationRow>> valuations(const QString& symbol) const {
        QVector<ValuationRow> out;
        for (auto it = table.crbegin(); it != table.crend(); ++it)
            if (it->symbol == symbol)
                out.append(*it);
        return Result<QVector<ValuationRow>>::ok(out);
    }
    Result<qint64> add_valuation(const ValuationRow& row) {
        if (fail)
            return Result<qint64>::err("disk full");
        table.append(row);
        table.last().id = ++last_id;
        return Result<qint64>::ok(last_id);
    }
    Result<void> rename_valuation(qint64 id, const QString& name, const QString& note) {
        for (ValuationRow& r : table)
            if (r.id == id) {
                r.name = name;
                r.note = note;
            }
        return Result<void>::ok();
    }
    Result<void> remove_valuation(qint64 id) {
        table.removeIf([id](const ValuationRow& r) { return r.id == id; });
        return Result<void>::ok();
    }

    QVector<ValuationRow> table; ///< oldest first
    qint64 last_id = 0;
    bool fail = false;
};

} // namespace fincept
