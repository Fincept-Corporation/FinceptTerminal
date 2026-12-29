// src/services/equity/ValuationLibrary.cpp
#include "services/equity/ValuationLibrary.h"

#include "services/equity/ValuationWorkbook.h"
#include "storage/repositories/ResearchDeskRepository.h"
#include "ui/formatting/DateFormat.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QMetaObject>
#include <QPointer>
#include <QtConcurrent>

#include <cmath>
#include <utility>

namespace fincept::services::equity {

ValuationLibrary& ValuationLibrary::instance() {
    static ValuationLibrary l;
    return l;
}

Result<QVector<SavedValuation>> ValuationLibrary::list(const QString& symbol) const {
    const auto rows = ResearchDeskRepository::instance().valuations(symbol);
    if (rows.is_err())
        return Result<QVector<SavedValuation>>::err(rows.error());
    QVector<SavedValuation> out;
    out.reserve(rows.value().size());
    for (const ValuationRow& r : rows.value()) {
        SavedValuation v;
        v.id = r.id;
        v.symbol = r.symbol;
        v.company = r.company;
        v.name = r.name;
        v.note = r.note;
        v.created_at = r.created_at;
        v.assumptions = valuation::assumptions_from(QJsonDocument::fromJson(r.inputs_json.toUtf8()).object());
        v.value = r.value_per_share;
        v.upside = r.upside;
        v.quote = r.price;
        v.quote_currency = r.price_currency;
        out.append(v);
    }
    return Result<QVector<SavedValuation>>::ok(out);
}

Result<qint64> ValuationLibrary::save(SavedValuation v) {
    const double value = valuation::value_per_share(v.assumptions);
    ValuationRow r;
    r.symbol = v.symbol;
    r.company = v.company;
    r.name = v.name;
    r.note = v.note;
    r.created_at = QDateTime::currentSecsSinceEpoch();
    r.method = valuation::model_key(v.assumptions.model);
    r.currency = v.assumptions.currency;
    if (std::isfinite(value)) {
        r.value_per_share = value;
        if (v.assumptions.price > 0.0)
            r.upside = value / v.assumptions.price - 1.0;
    }
    r.price = v.quote;
    r.price_currency = v.quote_currency;
    r.inputs_json = QString::fromUtf8(QJsonDocument(valuation::to_json(v.assumptions)).toJson(QJsonDocument::Compact));
    const auto saved = ResearchDeskRepository::instance().add_valuation(r);
    if (saved.is_ok())
        emit changed(v.symbol);
    return saved;
}

Result<void> ValuationLibrary::rename(const SavedValuation& v, const QString& name, const QString& note) {
    const auto r = ResearchDeskRepository::instance().rename_valuation(v.id, name, note);
    if (r.is_ok())
        emit changed(v.symbol);
    return r;
}

Result<void> ValuationLibrary::remove(const SavedValuation& v) {
    const auto r = ResearchDeskRepository::instance().remove_valuation(v.id);
    if (r.is_ok())
        emit changed(v.symbol);
    return r;
}

void ValuationLibrary::export_xlsx(const QString& path, const QVector<SavedValuation>& valuations, QObject* context,
                                   std::function<void(const QString& error)> done) {
    QVector<valuation::WorkbookSheet> sheets;
    for (const SavedValuation& v : valuations) {
        const valuation::ValuationTitle title{v.symbol, v.company, v.name, v.note,
                                              ui::formatting::date_time(v.created_at)};
        const QString wanted = v.name.isEmpty() ? v.symbol : v.symbol + QLatin1Char(' ') + v.name;
        sheets.append(valuation::valuation_sheet(v.assumptions, title, valuation::sheet_name_for(wanted, sheets)));
    }
    QPointer<QObject> guard(context);
    (void)QtConcurrent::run([path, sheets, guard, done = std::move(done)]() {
        const auto r = valuation::write_xlsx(path, sheets);
        const QString error = r.is_err() ? QString::fromStdString(r.error()) : QString();
        if (!guard)
            return;
        QMetaObject::invokeMethod(
            guard,
            [guard, error, done]() {
                if (guard)
                    done(error);
            },
            Qt::QueuedConnection);
    });
}

} // namespace fincept::services::equity
