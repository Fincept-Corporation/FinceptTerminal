#pragma once
// SurfaceReading — which reading suits the surface on screen (the READ view), and the fetched yield surface in
// the form the yield curve page reads.
//
// Every surface starts on made-up sample values. Nothing may be read off those: the answer is Sample until the
// grid was fetched or imported.
//
// Pure (Qt Core only), unit-tested by tests/tst_surface_reading.cpp.

#include "SurfaceTypes.h"

#include <QJsonArray>

namespace fincept::surface {

enum class SurfaceReading {
    Sample, ///< made-up values: say so
    Grid,   ///< any grid of numbers: peaks, slopes, slices
    Curve,  ///< a yield curve on several days
    Odds,   ///< an option chain: where it says the price will end up
    Basket, ///< the price history of several names: how much they diversify
};

/// Where the grid on screen comes from.
struct SurfaceOrigin {
    bool real = false;    ///< fetched or imported, not the sample
    bool chain = false;   ///< drawn from the loaded option chain
    bool history = false; ///< worked out from the basket's daily closes
};
/// `curve_rows`: what yield_curve_rows() makes of the yield surface.
SurfaceReading reading_for(ChartType type, const SurfaceOrigin& from, const QJsonArray& curve_rows);

/// The dated rows of a yield surface as {"date": "2026-12-24", "month_24": 4.31, …}, in percent, for
/// services/analytics/YieldCurveMoves. That module compares whole years (2, 5, 10 …); a curve worked out from
/// futures has points such as 1.9 and 6.6 years. The whole years between its first and last point are read off
/// the straight line between the two points beside them; nothing is added beyond the ends. Empty when the rows
/// have no dates or fewer than four such maturities.
QJsonArray yield_curve_rows(const YieldCurveData& data);

} // namespace fincept::surface
