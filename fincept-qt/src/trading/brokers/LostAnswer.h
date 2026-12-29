#pragma once
// LostAnswer — an order request that ended without the broker's yes or no: the time ran out, the
// line went dead, its server broke down. The broker may have the order all the same. The adapter
// looks for it in the order book, by the reference it gave the order; it never sends it again.
//
// Qt Core only; covered by the tests of the adapters that use it (tests/tst_broker_shoonya.cpp).

#include "trading/brokers/BrokerHttp.h"

#include <QString>

namespace fincept::trading {

/// Why `resp` failed, in the broker's own words where the adapter found any (`said`). A server that
/// broke down may say anything ("Endpoint request timed out"), so its status stays in front, where
/// answer_lost() looks for it.
inline QString http_failure(const BrokerHttpResponse& resp, const QString& said = {}) {
    const QString why = said.isEmpty() ? resp.error : said;
    const QString status = QStringLiteral("HTTP %1").arg(resp.status_code);
    return resp.status_code < 500 || why.startsWith(status) ? why : status + ": " + why;
}

/// Does `error` (http_failure(), or an adapter's own words for an answer without an order number)
/// leave open whether the broker did what it was asked?
inline bool answer_lost(const QString& error) {
    return error.contains(QLatin1String("outcome unknown")) || error.startsWith(QLatin1String("HTTP 5")) ||
           error.startsWith(QLatin1String("Malformed JSON"));
}

} // namespace fincept::trading
