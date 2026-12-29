#pragma once
// A QNetworkAccessManager keeps its connections open for the next request. After an outage or a sleep
// they are dead without knowing it, and over HTTP/2 every further request to the same server waits on
// the same one, until the system gives it up (on Linux after a quarter of an hour).

#include "core/net/NetworkWatch.h"

#include <QNetworkAccessManager>
#include <QNetworkReply>

#include <memory>
#include <utility>

namespace fincept::net {

/// `manager` = make(), now and again each time the connection returns. Requests under way finish on the
/// manager they were made with, which goes away with the last of them. `owner` holds `manager`.
template <typename Make>
void keep_connections_fresh(QObject* owner, QNetworkAccessManager*& manager, Make make) {
    manager = make();
    QObject::connect(&NetworkWatch::instance(), &NetworkWatch::back, owner, [&manager, make]() {
        QNetworkAccessManager* const old = std::exchange(manager, make());
        const auto replies = old->findChildren<QNetworkReply*>(Qt::FindDirectChildrenOnly);
        auto left = std::make_shared<qsizetype>(replies.size());
        if (replies.isEmpty())
            old->deleteLater();
        for (QNetworkReply* reply : replies)
            QObject::connect(reply, &QObject::destroyed, old, [old, left]() {
                if (--*left == 0)
                    old->deleteLater();
            });
    });
}

} // namespace fincept::net
