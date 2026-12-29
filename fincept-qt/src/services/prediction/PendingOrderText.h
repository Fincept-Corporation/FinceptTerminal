#pragma once
// PendingOrderText — an unanswered order as one line of text, to keep it over a restart. Pure, Qt Core only;
// covered by tests/tst_prediction_orders.cpp.

#include "services/prediction/PredictionTypes.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <QTimeZone>

#include <optional>

namespace fincept::services::prediction {

/// `account`: which account sent it, in a form that gives nothing away.
inline QString pending_order_to_text(const PendingOrder& order, const QString& account) {
    const OrderRequest& r = order.request;
    const QJsonObject o{{"account", account},
                        {"sent_ms", order.sent_at.toMSecsSinceEpoch()},
                        {"order_id", order.order_id},
                        {"exchange_id", r.key.exchange_id},
                        {"market_id", r.key.market_id},
                        {"event_id", r.key.event_id},
                        {"asset_id", r.asset_id},
                        {"outcome", r.outcome},
                        {"side", r.side},
                        {"order_type", r.order_type},
                        {"price", r.price},
                        {"size", r.size},
                        {"expires_ms", r.expires_ms},
                        {"client_order_id", r.client_order_id},
                        {"source", r.source}};
    return QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact));
}

/// Nothing for an empty or unreadable text, and for one that names no order.
inline std::optional<PendingOrder> pending_order_from_text(const QString& text, QString* account) {
    const QJsonObject o = QJsonDocument::fromJson(text.toUtf8()).object();
    PendingOrder order;
    OrderRequest& r = order.request;
    r.client_order_id = o.value("client_order_id").toString();
    r.asset_id = o.value("asset_id").toString();
    if (r.client_order_id.isEmpty() || r.asset_id.isEmpty())
        return std::nullopt;
    r.key.exchange_id = o.value("exchange_id").toString();
    r.key.market_id = o.value("market_id").toString();
    r.key.event_id = o.value("event_id").toString();
    r.outcome = o.value("outcome").toString();
    r.side = o.value("side").toString();
    r.order_type = o.value("order_type").toString();
    r.price = o.value("price").toDouble();
    r.size = o.value("size").toDouble();
    r.expires_ms = o.value("expires_ms").toInteger();
    r.source = o.value("source").toString();
    order.order_id = o.value("order_id").toString();
    order.sent_at = QDateTime::fromMSecsSinceEpoch(o.value("sent_ms").toInteger(), QTimeZone::UTC);
    *account = o.value("account").toString();
    return order;
}

} // namespace fincept::services::prediction
