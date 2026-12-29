// src/services/ai_quant_lab/ViewShift.h
//
// What the views of a Black-Litterman run changed: the expected return of every asset before and
// after them, the weights that follow, and how far a view on one asset moved the others.
//
// Pure (Qt Core only), unit-tested by tests/tst_view_shift.cpp. Returns are a year's and total,
// returns and weights are fractions, NaN = not reported.
#pragma once

#include <QMap>
#include <QString>
#include <QStringList>
#include <QVector>

#include <limits>

namespace fincept::services::quant {

inline constexpr double kNoShift = std::numeric_limits<double>::quiet_NaN();

struct AssetShift {
    QString asset{};
    double prior = kNoShift;         ///< return the market weights imply
    double posterior = kNoShift;     ///< the same after the views
    double weight = kNoShift;        ///< in the resulting mix
    double market_weight = kNoShift; ///< in the mix the run started from
    double view = kNoShift;          ///< the return somebody expects of it; NaN = no view on it
    double shift() const { return posterior - prior; }
};

struct ViewShift {
    QVector<AssetShift> assets; ///< the most moved first
    int views = 0;              ///< that counted (a confidence above zero)
    bool names_views = false;   ///< it is known which assets they are about
    /// How many equal holdings a mix is as spread out as (1 / sum of squared weights).
    double spread_before = kNoShift;
    double spread_after = kNoShift;
    bool valid() const { return !assets.isEmpty(); }
};
/// From the maps of a run, by asset. `market` and `views` may be empty: older results lack them.
ViewShift view_shift(const QMap<QString, double>& prior, const QMap<QString, double>& posterior,
                     const QMap<QString, double>& weights, const QMap<QString, double>& market,
                     const QMap<QString, double>& views, int views_counted);

/// A fact about the run, ready to be put into words. `weight` orders them, highest first.
struct ViewFact {
    enum class Kind {
        NoView,       ///< nothing was taken in: before and after are the same
        Moved,        ///< name moved most: a = before, b = after
        MovedUnasked, ///< same, and there was no view on it
        Spilled,      ///< name had no view and moved all the same, by a
        WeightGrew,   ///< name: a = weight before, b = after
        WeightShrank, ///< same
        Narrower,     ///< the mix is as spread out as b equal holdings, a before
        LeftOut,      ///< names without a weight worth the name
    };
    Kind kind = Kind::Moved;
    double weight = 0;
    double a = kNoShift;
    double b = kNoShift;
    QStringList names{};
};
QVector<ViewFact> view_facts(const ViewShift& s);

} // namespace fincept::services::quant
