#pragma once
// QuantLibMarketFields.h — which inputs of a QuantLib endpoint the market can fill, and with what: the
// price of a symbol, how much it moved, and the interest rate of its currency. Everything else of the
// request stays the user's. Pure (Qt Core); covered by tests/tst_quantlib_market_fields.cpp.
//
//   spot, S, S0                 the last price
//   strike, K, barrier          moved with the spot: as far from it as in the example (a strike of 105 is
//                               no strike for a share at 230)
//   volatility, sigma           realised volatility — not for models with jumps, whose sigma is only a
//                               part of all moves
//   risk_free_rate, rate, r     government yield of the currency
//   market_price, price         the option's own price: nothing here knows it, so it is emptied
//   domestic / foreign_rate     the rates of a currency pair (Garman-Kohlhagen)

#include "core/instrument/QuoteMeaning.h"
#include "services/options/VolatilityMath.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QJsonObject>
#include <QJsonValue>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <limits>

namespace fincept::services {

/// What is known about a symbol. NaN = not known, and `*_problem` says why.
struct MarketInputs {
    static constexpr double kNone = std::numeric_limits<double>::quiet_NaN();

    struct Rate {
        double value = kNone; ///< decimal
        QString label;        ///< "US 10Y Treasury (^TNX)"
        QString as_of;        ///< as its source writes it: "2026-12-26", "2026-11"
        bool check = false;   ///< a stored reference value, not market data
        QString problem;
    };

    QString symbol; ///< market-data key ("AAPL", "EURUSD=X")
    double spot = kNone;
    QString currency; ///< as quoted: "USD", "GBp"
    QDateTime spot_at;
    QString spot_problem;
    double volatility = kNone; ///< decimal, per year
    int moves = 0;             ///< daily moves it is made of
    QString volatility_problem;
    Rate rate;    ///< of `currency`
    Rate foreign; ///< of the other currency of a pair
};

/// The two currencies of a pair as the market data writes it: "EURUSD=X" → EUR, USD; "JPY=X" → USD, JPY.
/// Empty for anything else.
inline QPair<QString, QString> pair_currencies(const QString& symbol) {
    const QString s = symbol.trimmed().toUpper();
    if (!s.endsWith(QLatin1String("=X")))
        return {};
    const QString pair = s.chopped(2);
    if (!std::all_of(pair.begin(), pair.end(), [](QChar c) { return c >= QLatin1Char('A') && c <= QLatin1Char('Z'); }))
        return {};
    if (pair.size() == 6)
        return {pair.left(3), pair.mid(3)};
    return pair.size() == 3 ? QPair<QString, QString>{QStringLiteral("USD"), pair} : QPair<QString, QString>{};
}

/// Volatility per year of the last (at most) `most` daily closes; NaN and the reason when there are too few or
/// one of the moves is none.
inline double yearly_volatility(QVector<double> closes, bool every_day, int* moves, QString* problem) {
    constexpr int kFewest = 60, kMost = 252;
    closes.removeIf([](double c) { return !(c > 0) || !std::isfinite(c); });
    const int n = int(std::min<qsizetype>(kMost, closes.size() - 1));
    if (n < kFewest) {
        *problem = QCoreApplication::translate("QuantLibMarket", "it has too few daily prices");
        return MarketInputs::kNone;
    }
    const double v = options::volatility::realised_volatility(closes, int(closes.size()) - 1, n);
    if (!std::isfinite(v)) {
        *problem =
            QCoreApplication::translate("QuantLibMarket", "one of its daily moves is above 40%, which can be a split");
        return MarketInputs::kNone;
    }
    *moves = n;
    return every_day ? v * std::sqrt(365.0 / 252.0) : v; // coins trade on every day of the year
}

enum class MarketRole { Spot, Moved, Volatility, Rate, ForeignRate, OptionPrice };

struct MarketField {
    QString key;
    MarketRole role = MarketRole::Spot;
};

/// The fields the market can fill, in the order of the roles; empty: the endpoint prices no single asset.
inline QVector<MarketField> market_fields(const QString& endpoint, const QJsonObject& example) {
    const auto number = [&example](const char* key) { return example.value(QLatin1String(key)).isDouble(); };
    QVector<MarketField> out;
    const auto take = [&](std::initializer_list<const char*> keys, MarketRole role) {
        for (const char* key : keys)
            if (number(key))
                out.append(MarketField{QString::fromLatin1(key), role});
    };
    take({"spot", "S", "S0"}, MarketRole::Spot);
    // Set against a future's price of the same moment, a last price from another source is worth nothing.
    if (out.isEmpty() || number("futures"))
        return {};
    take({"strike", "K", "barrier"}, MarketRole::Moved);
    if (!number("lambda_jump") && !number("lam") && !number("nu"))
        take({"volatility", "sigma"}, MarketRole::Volatility);
    if (endpoint == QLatin1String("instruments/fx/garman-kohlhagen")) {
        take({"domestic_rate"}, MarketRole::Rate);
        take({"foreign_rate"}, MarketRole::ForeignRate);
    } else {
        take({"risk_free_rate", "rate", "r"}, MarketRole::Rate);
    }
    take({"market_price", "price"}, MarketRole::OptionPrice);
    return out;
}

inline bool has_role(const QVector<MarketField>& fields, MarketRole role) {
    return std::any_of(fields.begin(), fields.end(), [role](const MarketField& f) { return f.role == role; });
}

/// Where the value of a field came from. Kept with the user's inputs, so a price of last week says so.
struct MarketMark {
    MarketRole role = MarketRole::Spot;
    QJsonValue value; ///< the mark holds as long as the field still has it
    QString symbol;
    QString source; ///< currency of the spot, label of a rate
    QString as_of;  ///< ISO time of the spot; the rate's own date
    int moves = 0;
    bool check = false;

    QJsonObject to_json() const {
        return {{QStringLiteral("role"), int(role)}, {QStringLiteral("value"), value},
                {QStringLiteral("symbol"), symbol},  {QStringLiteral("source"), source},
                {QStringLiteral("as_of"), as_of},    {QStringLiteral("moves"), moves},
                {QStringLiteral("check"), check}};
    }
    static MarketMark from_json(const QJsonObject& o) {
        MarketMark m;
        m.role = MarketRole(std::clamp(o.value(QLatin1String("role")).toInt(), 0, int(MarketRole::OptionPrice)));
        m.value = o.value(QLatin1String("value"));
        m.symbol = o.value(QLatin1String("symbol")).toString();
        m.source = o.value(QLatin1String("source")).toString();
        m.as_of = o.value(QLatin1String("as_of")).toString();
        m.moves = o.value(QLatin1String("moves")).toInt();
        m.check = o.value(QLatin1String("check")).toBool();
        return m;
    }
};

struct MarketFill {
    QVector<QPair<QString, MarketMark>> fields; ///< key → what goes in
    QStringList problems;                       ///< what could not be filled, and why
};

/// A strike as people write one: three digits that count (241.36 → 241, 1.0934 → 1.09).
inline double round_strike(double v) {
    if (!(v > 0) || !std::isfinite(v))
        return v;
    const double step = std::pow(10.0, std::floor(std::log10(v)) - 2);
    return QString::number(std::round(v / step) * step, 'g', 12).toDouble();
}

/// The values for the fields of an endpoint. All or nothing where one value without the other is wrong:
/// without the spot nothing is filled.
inline MarketFill fill_market_fields(const QString& endpoint, const QJsonObject& example, const MarketInputs& in) {
    const auto tr = [](const char* text) { return QCoreApplication::translate("QuantLibMarket", text); };
    MarketFill out;
    const QVector<MarketField> fields = market_fields(endpoint, example);
    if (fields.isEmpty())
        return out;
    const bool pair = !pair_currencies(in.symbol).first.isEmpty();
    if (core::instrument::is_yield(in.symbol) || core::instrument::is_volatility_gauge(in.symbol)) {
        out.problems << tr(QT_TRANSLATE_NOOP("QuantLibMarket", "%1 is not the price of something that can be bought."))
                            .arg(in.symbol);
        return out;
    }
    if (has_role(fields, MarketRole::ForeignRate) && !pair) {
        out.problems << tr(QT_TRANSLATE_NOOP("QuantLibMarket", "This endpoint needs a currency pair, and %1 is none."))
                            .arg(in.symbol);
        return out;
    }
    if (pair && has_role(fields, MarketRole::Rate) && !has_role(fields, MarketRole::ForeignRate)) {
        out.problems << tr(QT_TRANSLATE_NOOP("QuantLibMarket",
                                             "%1 has the interest rates of two currencies, and this endpoint takes "
                                             "one: use instruments/fx/garman-kohlhagen."))
                            .arg(in.symbol);
        return out;
    }
    if (!(in.spot > 0) || !std::isfinite(in.spot)) {
        out.problems << tr(QT_TRANSLATE_NOOP("QuantLibMarket", "No price of %1: %2")).arg(in.symbol, in.spot_problem);
        return out;
    }

    double example_spot = 0;
    for (const MarketField& f : fields) {
        MarketMark m;
        m.role = f.role;
        m.symbol = in.symbol;
        switch (f.role) {
            case MarketRole::Spot:
                example_spot = example.value(f.key).toDouble();
                m.value = in.spot;
                m.source = in.currency;
                m.as_of = in.spot_at.isValid() ? in.spot_at.toUTC().toString(Qt::ISODate) : QString();
                break;
            case MarketRole::Moved:
                if (!(example_spot > 0))
                    continue;
                m.value = round_strike(example.value(f.key).toDouble() / example_spot * in.spot);
                break;
            case MarketRole::Volatility:
                if (!(in.volatility > 0) || !std::isfinite(in.volatility)) {
                    out.problems << tr(QT_TRANSLATE_NOOP("QuantLibMarket", "Volatility not filled: %1."))
                                        .arg(in.volatility_problem);
                    continue;
                }
                m.value = std::round(in.volatility * 1e4) / 1e4;
                m.moves = in.moves;
                break;
            case MarketRole::Rate:
            case MarketRole::ForeignRate: {
                const MarketInputs::Rate& rate = f.role == MarketRole::Rate ? in.rate : in.foreign;
                if (!std::isfinite(rate.value)) {
                    out.problems
                        << tr(QT_TRANSLATE_NOOP("QuantLibMarket", "Interest rate not filled: %1.")).arg(rate.problem);
                    continue;
                }
                m.value = std::round(rate.value * 1e5) / 1e5;
                m.source = rate.label;
                m.as_of = rate.as_of;
                m.check = rate.check;
                break;
            }
            case MarketRole::OptionPrice:
                m.value = QJsonValue::Null;
                break;
        }
        out.fields.append({f.key, m});
    }
    return out;
}

} // namespace fincept::services
