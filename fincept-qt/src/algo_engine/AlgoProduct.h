// src/algo_engine/AlgoProduct.h
#pragma once
// The order product behind a deployment's product type, which the deploy dialog stores as
// "intraday", "delivery", "margin" or "mtf" and older rows as "MIS", "CNC" or "NRML".

#include "trading/TradingTypes.h"

#include <QString>

#include <optional>

namespace fincept::algo {

/// nullopt: a product the engine does not trade (cover and bracket orders need stop / target
/// legs it does not send).
inline std::optional<fincept::trading::ProductType> algo_order_product(const QString& product_type) {
    using fincept::trading::ProductType;
    if (product_type == QLatin1String("CNC") || product_type == QLatin1String("delivery"))
        return ProductType::Delivery;
    if (product_type == QLatin1String("NRML") || product_type == QLatin1String("margin"))
        return ProductType::Margin;
    if (product_type == QLatin1String("mtf") || product_type == QLatin1String("MTF"))
        return ProductType::MTF;
    if (product_type.isEmpty() || product_type == QLatin1String("intraday") || product_type == QLatin1String("MIS"))
        return ProductType::Intraday;
    return std::nullopt;
}

/// F&O baskets are margin (NRML) positions unless deployed as delivery.
inline fincept::trading::ProductType algo_basket_product(const QString& product_type) {
    using fincept::trading::ProductType;
    return product_type == QLatin1String("CNC") || product_type == QLatin1String("delivery") ? ProductType::Delivery
                                                                                             : ProductType::Margin;
}

/// Exchange segment every F&O leg is ordered on.
inline QString algo_basket_exchange() {
    return QStringLiteral("NFO");
}

} // namespace fincept::algo
