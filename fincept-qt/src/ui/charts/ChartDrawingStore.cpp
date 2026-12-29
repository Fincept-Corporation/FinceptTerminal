#include "ui/charts/ChartDrawingStore.h"

#include "core/instrument/SymbolInput.h"
#include "core/logging/Logger.h"
#include "storage/repositories/SettingsRepository.h"

#include <QJsonDocument>
#include <QJsonParseError>

namespace fincept::ui {

namespace {
constexpr const char* kChartDrawingStoreTag = "ChartDrawings";

QString chart_drawing_row(const QString& key) {
    return QStringLiteral("chart.drawings.") + key;
}
} // namespace

ChartDrawingStore& ChartDrawingStore::instance() {
    static ChartDrawingStore s;
    return s;
}

QString ChartDrawingStore::key_for(const QString& symbol, const QString& exchange) {
    const QString code = symbol.trimmed().toUpper();
    if (code.isEmpty())
        return {};
    const QString market_symbol = core::instrument::canonical_symbol(symbol, exchange);
    if (!market_symbol.isEmpty())
        return market_symbol;
    const QString venue = exchange.trimmed().toUpper();
    return venue.isEmpty() ? code : venue + QLatin1Char(':') + code;
}

QVector<chart_drawings::Drawing> ChartDrawingStore::drawings(const QString& key, bool* failed) {
    if (failed)
        *failed = false;
    if (key.isEmpty())
        return {};
    if (const auto it = loaded_.constFind(key); it != loaded_.cend())
        return *it;

    auto& settings = SettingsRepository::instance();
    const QString row = chart_drawing_row(key);
    const auto stored = settings.get(row);
    if (stored.is_err()) {
        LOG_ERROR(kChartDrawingStoreTag,
                  QString("Drawings of %1 could not be read: %2").arg(key, QString::fromStdString(stored.error())));
        if (failed)
            *failed = true;
        return {};
    }
    QVector<chart_drawings::Drawing> out;
    const QString text = stored.value();
    if (!text.isEmpty()) {
        QJsonParseError error{};
        const QJsonDocument doc = QJsonDocument::fromJson(text.toUtf8(), &error);
        if (doc.isArray()) {
            out = chart_drawings::from_json(doc.array());
        } else {
            // The row is overwritten by the next drawing: keep what is in it beside it.
            LOG_WARN(kChartDrawingStoreTag,
                     QString("Drawings of %1 are damaged (%2) and were set aside").arg(key, error.errorString()));
            settings.set(row + QStringLiteral(".damaged"), text, QStringLiteral("chart"));
        }
    }
    loaded_.insert(key, out);
    return out;
}

bool ChartDrawingStore::save(const QString& key, const QVector<chart_drawings::Drawing>& drawings,
                             const QObject* origin) {
    if (key.isEmpty())
        return false;
    bool failed = false;
    const bool same = this->drawings(key, &failed) == drawings;
    if (failed)
        return false; // what is stored is unknown: writing would replace it
    if (same && !unsaved_.contains(key))
        return true;

    auto& settings = SettingsRepository::instance();
    const QString row = chart_drawing_row(key);
    const auto r =
        drawings.isEmpty()
            ? settings.remove(row)
            : settings.set(
                  row,
                  QString::fromUtf8(QJsonDocument(chart_drawings::to_json(drawings)).toJson(QJsonDocument::Compact)),
                  QStringLiteral("chart"));
    if (r.is_err()) {
        LOG_ERROR(kChartDrawingStoreTag,
                  QString("Drawings of %1 could not be stored: %2").arg(key, QString::fromStdString(r.error())));
        unsaved_.insert(key);
    } else {
        unsaved_.remove(key);
    }
    if (!same) {
        loaded_.insert(key, drawings);
        emit changed(key, origin);
    }
    return r.is_ok();
}

} // namespace fincept::ui
