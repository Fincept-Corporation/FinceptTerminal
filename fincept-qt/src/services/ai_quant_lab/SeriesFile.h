#pragma once
// SeriesFile.h — reads a CSV file for the Quant Lab off the GUI thread (SeriesCsv.h reads its text).

#include "services/ai_quant_lab/SeriesCsv.h"

#include <QString>

#include <functional>

class QObject;

namespace fincept::services::quant {

/// `done` is called once, on the GUI thread, never after `ctx` is gone. A file that cannot be read
/// comes back with CsvSeries::error.
void load_series_file(const QString& path, QObject* ctx, std::function<void(const CsvSeries& file)> done);

} // namespace fincept::services::quant
