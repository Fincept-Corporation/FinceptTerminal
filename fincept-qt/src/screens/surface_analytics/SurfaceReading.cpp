#include "SurfaceReading.h"

#include <QDate>
#include <QJsonObject>
#include <QPair>
#include <QString>
#include <QVector>

#include <algorithm>
#include <cmath>

namespace fincept::surface {

namespace {

constexpr int kSrdMonths[] = {1, 3, 6, 12, 24, 36, 60, 84, 120, 240, 360};
constexpr int kSrdFewest = 4; // maturities a curve needs (YieldCurveMoves: CurveHistory::usable)

/// Yield at `months` on the line between the two points beside it; NaN beyond the ends.
double srd_yield_at(const QVector<QPair<int, double>>& points, int months) {
    for (qsizetype i = 0; i < points.size(); ++i) {
        const auto [at, yield] = points.at(i);
        if (at == months)
            return yield;
        if (at > months) {
            if (i == 0)
                break;
            const auto [before, low] = points.at(i - 1);
            return low + (yield - low) * double(months - before) / double(at - before);
        }
    }
    return std::nan("");
}

} // namespace

SurfaceReading reading_for(ChartType type, const SurfaceOrigin& from, const QJsonArray& curve_rows) {
    if (!from.real)
        return SurfaceReading::Sample;
    switch (type) {
        case ChartType::Volatility:
        case ChartType::DeltaSurface:
        case ChartType::GammaSurface:
        case ChartType::VegaSurface:
        case ChartType::ThetaSurface:
        case ChartType::SkewSurface:
        case ChartType::LocalVolSurface:
            return from.chain ? SurfaceReading::Odds : SurfaceReading::Grid;
        case ChartType::YieldCurve:
            return curve_rows.isEmpty() ? SurfaceReading::Grid : SurfaceReading::Curve;
        case ChartType::Correlation:
        case ChartType::PCA:
        case ChartType::VaR:
        case ChartType::Drawdown:
        case ChartType::BetaSurface:
            return from.history ? SurfaceReading::Basket : SurfaceReading::Grid;
        default:
            return SurfaceReading::Grid;
    }
}

QJsonArray yield_curve_rows(const YieldCurveData& data) {
    QJsonArray out;
    if (data.time_labels.size() != data.z.size())
        return out;
    for (size_t row = 0; row < data.z.size(); ++row) {
        const QString day = QString::fromStdString(data.time_labels[row]);
        if (!QDate::fromString(day, Qt::ISODate).isValid())
            return {};
        QVector<QPair<int, double>> points;
        for (size_t i = 0; i < data.maturities.size() && i < data.z[row].size(); ++i) {
            if (std::isfinite(data.z[row][i]))
                points.append({data.maturities[i], double(data.z[row][i])});
        }
        std::sort(points.begin(), points.end());
        QJsonObject o{{QStringLiteral("date"), day}};
        for (const int months : kSrdMonths) {
            const double y = srd_yield_at(points, months);
            if (std::isfinite(y))
                o.insert(QStringLiteral("month_%1").arg(months), y);
        }
        if (o.size() > kSrdFewest)
            out.append(o);
    }
    return out;
}

} // namespace fincept::surface
