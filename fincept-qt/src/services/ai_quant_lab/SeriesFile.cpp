// SeriesFile.cpp — see SeriesFile.h.

#include "services/ai_quant_lab/SeriesFile.h"

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QPointer>
#include <QThreadPool>

#include <utility>

namespace fincept::services::quant {

namespace {

CsvSeries series_file_read(const QString& path) {
    CsvSeries out;
    const QFileInfo info(path);
    if (!info.isFile()) {
        out.error = QCoreApplication::translate("QuantSeriesCsv", "There is no file “%1”.").arg(path);
        return out;
    }
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        out.error =
            QCoreApplication::translate("QuantSeriesCsv", "The file could not be opened: %1").arg(f.errorString());
        return out;
    }
    return parse_series_csv(f.read(kSeriesCsvMaxBytes + 1)); // one byte more: the parser says "too large"
}

} // namespace

void load_series_file(const QString& path, QObject* ctx, std::function<void(const CsvSeries& file)> done) {
    QPointer<QObject> life(ctx);
    QThreadPool::globalInstance()->start([path, life, done = std::move(done)]() {
        const CsvSeries file = series_file_read(path);
        QMetaObject::invokeMethod(
            QCoreApplication::instance(),
            [file, life, done]() {
                if (life)
                    done(file);
            },
            Qt::QueuedConnection);
    });
}

} // namespace fincept::services::quant
