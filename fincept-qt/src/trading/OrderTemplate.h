#pragma once
// OrderTemplate — the way a user likes to trade, kept under a name: order type, product, how far away
// the stop and target are, what a trade may lose. The ticket fills itself from one.
//
// Distances are percent of the entry price, so that a template fits every instrument.
// Pure, Qt Core only; covered by tests/tst_trade_sizing.cpp.

#include "trading/TradingTypes.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <QVector>

#include <cmath>
#include <optional>

namespace fincept::trading {

struct OrderTemplate {
    QString name;
    OrderType type = OrderType::Market;
    ProductType product = ProductType::Intraday;
    QString validity;
    double stop_percent = 0; // 0 = none
    double target_percent = 0;
    bool trail = false;
    QString risk;        // as typed: "1%" of the balance, or an amount; empty = by `quantity`
    double quantity = 0; // 0 = left alone
    bool operator==(const OrderTemplate&) const = default;
};

/// The price `percent` away from `entry`, on the losing side for a stop, on the tick.
inline double level_from_percent(OrderSide side, double entry, double percent, bool stop, double tick) {
    if (!(entry > 0) || !(percent > 0))
        return 0;
    const double sign = (side == OrderSide::Buy) == stop ? -1.0 : 1.0;
    const double price = entry * (1.0 + sign * percent / 100.0);
    const double step = tick > 0 ? tick : 0.01;
    return price > 0 ? std::round(std::round(price / step) * step * 1e6) / 1e6 : 0;
}

/// How far `level` is from `entry`, in percent of it.
inline double percent_from_level(double entry, double level) {
    return entry > 0 && level > 0 ? std::abs(level - entry) / entry * 100.0 : 0;
}

inline QString templates_to_json(const QVector<OrderTemplate>& templates) {
    QJsonArray rows;
    for (const OrderTemplate& t : templates)
        rows.append(QJsonObject{{"name", t.name},
                                {"type", order_type_str(t.type)},
                                {"product", product_to_broker_str(t.product)},
                                {"validity", t.validity},
                                {"stop_percent", t.stop_percent},
                                {"target_percent", t.target_percent},
                                {"trail", t.trail},
                                {"risk", t.risk},
                                {"quantity", t.quantity}});
    return QString::fromUtf8(QJsonDocument(rows).toJson(QJsonDocument::Compact));
}

inline QVector<OrderTemplate> templates_from_json(const QString& json) {
    QVector<OrderTemplate> templates;
    for (const QJsonValue& value : QJsonDocument::fromJson(json.toUtf8()).array()) {
        const QJsonObject row = value.toObject();
        OrderTemplate t;
        t.name = row.value("name").toString().trimmed();
        if (t.name.isEmpty())
            continue;
        t.type = order_type_from_str(row.value("type").toString()).value_or(OrderType::Market);
        t.product = product_from_broker_str(row.value("product").toString());
        t.validity = row.value("validity").toString();
        t.stop_percent = row.value("stop_percent").toDouble();
        t.target_percent = row.value("target_percent").toDouble();
        t.trail = row.value("trail").toBool();
        t.risk = row.value("risk").toString();
        t.quantity = row.value("quantity").toDouble();
        templates.append(t);
    }
    return templates;
}

} // namespace fincept::trading
