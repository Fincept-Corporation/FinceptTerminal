#pragma once
// DatabentoService — fetches institutional market data via databento_provider.py
// Follows P4 (PythonRunner), P6 (service layer), P8 (QPointer async), P11 (cache)

#include "screens/surface_analytics/SurfaceTypes.h"

#include <QDate>
#include <QDateTime>
#include <QHash>
#include <QJsonObject>
#include <QMap>
#include <QObject>
#include <QString>
#include <QStringList>

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace fincept::services::options::market {
struct FreeChain;
}

namespace fincept {

// Metadata types for the Surface Analytics control panel
struct DbDatasetRange {
    QString dataset;
    QDate start;
    QDate end;
};

struct DbCostQuery {
    QString dataset;
    QStringList symbols;
    QString schema;
    QDate start;
    QDate end;
    QString stype_in = "raw_symbol";
};

struct DbCostResult {
    bool success = false;
    QString error;
    qint64 record_count = 0;
    double cost_usd = 0.0;
};

// Unified parameters for surface fetches. Replaces the per-method
// (symbol, spot, days, root_symbol, ...) overloads. The screen builds one
// of these from the SurfaceControlPanel state and passes it to fetch_with_params().
struct DatabentoFetchParams {
    QString chart_type; // String form of ChartType, e.g. "Volatility"
    QString symbol;     // Underlying for option/futures surfaces
    QStringList basket; // Multi-symbol basket for risk surfaces
    QString dataset;    // Optional override; capability default if empty
    QString schema;     // Optional override; capability default if empty
    QDate start_date;
    QDate end_date;
    int strike_window_pct = 20;
    int dte_min = 7;
    int dte_max = 365;
    QStringList venues; // Optional OPRA-venue filter
    QString iv_method = "Brent";
    float spot_override = 0.0f; // today's price; 0 = not known
};

// Result of a Databento fetch — emitted via signals
struct DatabentoOhlcvResult {
    bool success = false;
    QString error;
    // symbol -> list of {date, open, high, low, close, volume}
    QHash<QString, QVector<QJsonObject>> data;
};

struct DatabentoVolSurfaceResult {
    bool success = false;
    QString error;
    /// The quotes of the session's close, analysed like the free delayed chain
    /// (DerivMarketData). Every option surface is drawn from it.
    std::shared_ptr<const services::options::market::FreeChain> chain;
};

struct DatabentoFuturesResult {
    bool success = false;
    QString error;
    QString note; // the day the prices are from
    surface::CommodityForwardData forward;
    surface::ContangoData contango;
};

// Generic surface result — carries any row×col surface; NaN = no value
struct DatabentoSurfaceResult {
    bool success = false;
    QString error;
    QString note;                      // what the figures are: their session or period
    QString type;                      // e.g. "crack_spread", "stress_test", "yield_curve"
    std::vector<float> x_axis;         // strikes or row labels (numeric)
    std::vector<int> y_axis;           // expirations or col labels
    std::vector<std::string> x_labels; // string labels (if non-numeric)
    std::vector<std::string> y_labels; // string labels (if non-numeric)
    std::vector<std::vector<float>> z;
};

class DatabentoService : public QObject {
    Q_OBJECT
  public:
    static DatabentoService& instance();

    // API key management (stored in SecureStorage)
    bool has_api_key() const;
    void set_api_key(const QString& key);
    QString api_key() const;
    void clear_api_key();

    // ── Metadata (callback-based; results cached in-memory) ─────────────────
    // Surface Analytics uses these to fill its dataset picker and symbol completer,
    // suggest sane default date ranges and estimate a request's cost before a fetch.
    void list_datasets(std::function<void(QStringList)> cb);
    void get_dataset_range(const QString& dataset, std::function<void(DbDatasetRange)> cb);
    void get_cost(const DbCostQuery& q, std::function<void(DbCostResult)> cb);
    void search_symbols(const QString& query, const QString& dataset, std::function<void(QStringList)> cb);

    // ── Unified surface fetch ───────────────────────────────────────────────
    // Routes to the right Python command based on params.chart_type. params.end_date is the
    // session wanted: that one, or the last one before it. Result arrives through the
    // existing vol_surface_ready / ohlcv_ready / futures_ready / surface_ready signals
    // matching the request's chart family.
    void fetch_with_params(const DatabentoFetchParams& params);

    // Fetch historical OHLCV for a list of symbols (used for correlation, PCA, drawdown, beta):
    // `days` calendar days up to `end` (invalid = up to now)
    void fetch_ohlcv(const QStringList& symbols, int days = 60, const QDate& end = {});

    // The option quotes at the close of one session → every option surface of one underlying.
    // `spot` (today's price, 0 = not known) only places the strikes when the key has no equity
    // dataset with that day's close.
    void fetch_options_surface(const QString& symbol, float spot, const QDate& session = {});

    // Fetch futures term structure → commodity forwards + contango
    void fetch_futures_term_structure(const QStringList& commodities, const QDate& session = {});

    // ── Extended surface fetches ──────────────────────────────────────────
    void fetch_commodity_vol(const QString& root_symbol, const QDate& session = {});
    void fetch_crack_spread(const QDate& session = {});
    void fetch_stress_test(const QStringList& symbols, int days, const QDate& end = {});
    // Rates / FX curves. Each fetches raw CME continuous-futures daily settlements (GLBX.MDP3,
    // `futures_data`) and derives the surface here — see DatabentoService.cpp for the method and
    // its approximations. surface_ready carries type "yield_curve" (x_axis = maturity months,
    // x_labels = contracts, y_labels = settlement dates newest first, z[date][maturity] = yield %),
    // "forward_rate" (x_axis = start month, y_axis = window months, z = avg implied rate %),
    // "rate_path" (x_labels = series, y_axis = months ahead, y_labels = contract months,
    // z[series][month] = implied rate %) and "fx_forward_points" (x_labels = pairs, y_axis =
    // deferred contract #, y_labels = "C+n", z[pair][n] = points vs the front contract).
    void fetch_yield_curve();
    void fetch_forward_rate();
    void fetch_rate_path();
    void fetch_fx_forward_points();

    // Cache access (returns last fetched data, empty if never fetched)
    const DatabentoOhlcvResult& last_ohlcv() const { return cached_ohlcv_; }
    const DatabentoVolSurfaceResult& last_vol() const { return cached_vol_; }
    const DatabentoFuturesResult& last_futures() const { return cached_futures_; }
    QDateTime last_fetch_time() const { return last_fetch_time_; }

  signals:
    void ohlcv_ready(const DatabentoOhlcvResult& result);
    void vol_surface_ready(const DatabentoVolSurfaceResult& result);
    void futures_ready(const DatabentoFuturesResult& result);
    void surface_ready(const DatabentoSurfaceResult& result);
    void fetch_started(const QString& description);
    void fetch_failed(const QString& error);
    // Emits the raw Python stdout for the most recent fetch so the data
    // inspector can show it in the "View raw response" modal.
    void raw_response(const QString& script_command, const QString& raw_stdout);

  private:
    DatabentoService();
    void run_script(const QStringList& args, std::function<void(bool, const QJsonObject&)> cb);

    /// Daily settlements of continuous futures symbols ("ZQ.c.0", ...): symbol -> (yyyy-MM-dd -> close).
    using SettlementsBySymbol = QHash<QString, QMap<QString, double>>;
    void fetch_futures_settlements(const QStringList& symbols, int days,
                                   std::function<void(bool ok, const SettlementsBySymbol&, const QString& err)> cb);

    static surface::CommodityForwardData parse_commodity_forward(const QJsonObject& j);
    static surface::ContangoData parse_contango(const QJsonObject& j);

    DatabentoOhlcvResult cached_ohlcv_;
    DatabentoVolSurfaceResult cached_vol_;
    DatabentoFuturesResult cached_futures_;
    QDateTime last_fetch_time_;

    // Metadata caches — populated lazily on first request, valid for app session
    QStringList cached_datasets_;
    QHash<QString, DbDatasetRange> cached_ranges_;

    static constexpr const char* SECURE_KEY = "databento.api_key";
    static constexpr const char* SCRIPT = "databento_provider.py";
};

} // namespace fincept
