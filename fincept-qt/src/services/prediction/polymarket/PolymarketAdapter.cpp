#include "services/prediction/polymarket/PolymarketAdapter.h"

#include "core/logging/Logger.h"
#include "python/PythonRunner.h"
#include "services/polymarket/PolymarketService.h"
#include "services/polymarket/PolymarketWebSocket.h"
#include "services/prediction/OrderReply.h"
#include "services/prediction/PredictionCredentialStore.h"
#include "services/prediction/polymarket/PolymarketTypeMap.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QUuid>

#include <memory>

namespace fincept::services::prediction::polymarket_ns {

namespace pm = fincept::services::polymarket;
namespace pr = fincept::services::prediction;
namespace pmap = fincept::services::prediction::polymarket_map;

namespace {

// A failed bridge call returns {"ok":false,"error":…} plus, often, "detail" (setup
// problems) or "raw" (the CLOB's own reply — e.g. a cancel's not_canceled reason).
// PythonRunner keeps only the "error" text and a reply without one surfaced as
// "Python command failed"; append the extra context, compacted and capped.
QString polymarket_error_with_detail(const QString& base, const QJsonObject& obj) {
    QString msg = base.trimmed();
    if (msg.isEmpty())
        msg = obj.value(QStringLiteral("error")).toString().trimmed();
    QJsonValue d = obj.value(QStringLiteral("detail"));
    if (d.isUndefined() || d.isNull())
        d = obj.value(QStringLiteral("raw"));
    QString detail;
    if (d.isString())
        detail = d.toString();
    else if (d.isObject())
        detail = QString::fromUtf8(QJsonDocument(d.toObject()).toJson(QJsonDocument::Compact));
    else if (d.isArray())
        detail = QString::fromUtf8(QJsonDocument(d.toArray()).toJson(QJsonDocument::Compact));
    detail = detail.simplified();
    if (detail.size() > 200)
        detail = detail.left(200) + QStringLiteral("…");
    if (!detail.isEmpty() && !msg.contains(detail))
        msg = msg.isEmpty() ? detail : msg + QStringLiteral(" — ") + detail;
    return msg;
}

// Orders audit (policy B.7): one AUDIT line when an order / cancel leaves the terminal and
// one with its outcome, paired by client_id (a local correlation id — Polymarket has none).
struct PmOrderAudit {
    bool active = false; // place_order / cancel_order / cancel_market
    bool cancel = false;
    QString client_id;
    QString account;
    QString order_id;
    QString source; // who placed it (OrderRequest::source); empty = not stated
    QElapsedTimer clock;
};

// Payload key carrying OrderRequest::source from place_order to run_py's audit lines.
// run_py takes it OUT of the payload before anything is sent to the bridge.
constexpr const char* kPmSourceKey = "_fincept_source";

// `answered`: it was refused; otherwise the outcome is unknown.
void pm_audit_outcome(const PmOrderAudit& a, bool ok, bool answered, const QString& order_id, const QString& status,
                      const QString& reason) {
    if (!a.active)
        return;
    const char* sentence = a.cancel ? (ok ? "Order cancel accepted"
                                          : (answered ? "Order cancel rejected" : "Order cancel outcome unknown"))
                                    : (ok ? "Order accepted" : (answered ? "Order rejected" : "Order outcome unknown"));
    QList<LogField> f{{"venue", "polymarket"}, {"account", a.account}, {"client_id", a.client_id}};
    if (!order_id.isEmpty())
        f.append(LogField("order_id", order_id));
    if (!status.isEmpty())
        f.append(LogField("status", status));
    if (!ok && answered)
        f.append(LogField("reason", reason));
    if (!ok && !answered)
        f.append(LogField("reason", "no_answer"));
    f.append(LogField("elapsed_ms", a.clock.elapsed()));
    if (!ok && !answered)
        f.append(LogField("error", reason));
    if (!a.source.isEmpty())
        f.append(LogField("source", a.source));
    LOG_AUDIT("Orders", logf(QString::fromLatin1(sentence), f));
}

} // namespace

PolymarketAdapter::PolymarketAdapter(QObject* parent)
    : fincept::services::prediction::PredictionExchangeAdapter(parent) {
    service_ = &pm::PolymarketService::instance();
    ws_ = &pm::PolymarketWebSocket::instance();
    wire_service();
    wire_ws();
}

PolymarketAdapter::~PolymarketAdapter() = default;

// ── Identity ────────────────────────────────────────────────────────────────

QString PolymarketAdapter::id() const {
    return QStringLiteral("polymarket");
}
QString PolymarketAdapter::display_name() const {
    return QStringLiteral("Polymarket");
}

pr::ExchangeCapabilities PolymarketAdapter::capabilities() const {
    pr::ExchangeCapabilities c;
    c.has_events = true;
    c.has_multi_outcome = true; // neg-risk events
    c.has_orderbook_ws = true;
    c.has_trade_ws = false;
    c.has_rewards = true;
    c.has_maker_rebates = true;
    c.has_leaderboard = true;
    c.supports_limit_orders = true;
    c.supports_market_orders = true;
    c.supports_gtd = true;
    c.supports_fok = true;
    c.supports_fak = true;
    c.supports_decrease_order = false;
    c.supports_batch_orders = false;
    c.quote_currency = QStringLiteral("USDC");
    c.min_order_size = 5.0;
    c.default_tick_size = 0.01;
    c.max_requests_per_sec = 10;
    return c;
}

// ── Read endpoints ──────────────────────────────────────────────────────────

void PolymarketAdapter::list_markets(const QString& category, const QString& sort_by, int limit, int offset) {
    if (category.isEmpty() || category == QStringLiteral("ALL")) {
        service_->fetch_markets(sort_by, limit, offset, /*closed=*/false);
    } else {
        service_->fetch_markets_by_tag(category, sort_by, limit, offset);
    }
}

void PolymarketAdapter::list_events(const QString& category, const QString& sort_by, int limit, int offset) {
    if (category.isEmpty() || category == QStringLiteral("ALL")) {
        service_->fetch_events(sort_by, limit, offset, /*closed=*/false);
    } else {
        service_->fetch_events_by_tag(category, sort_by, limit, offset); // the category was ignored here
    }
}

void PolymarketAdapter::search(const QString& query, int limit) {
    service_->search_markets(query, limit);
}

void PolymarketAdapter::list_tags() {
    service_->fetch_tags();
}

void PolymarketAdapter::fetch_market(const pr::MarketKey& key) {
    bool ok = false;
    const int id = key.market_id.toInt(&ok);
    if (ok && id > 0) {
        service_->fetch_market_by_id(id);
    } else if (key.market_id.startsWith(QLatin1String("0x"))) {
        service_->fetch_market_by_condition(key.market_id);
    } else {
        emit error_occurred(QStringLiteral("fetch_market"),
                            QStringLiteral("Polymarket fetch_market requires a numeric market id or a condition id"));
    }
}

void PolymarketAdapter::fetch_event(const pr::MarketKey& key) {
    bool ok = false;
    const int id = key.event_id.toInt(&ok);
    if (ok && id > 0) {
        service_->fetch_event_by_id(id);
    } else {
        emit error_occurred(QStringLiteral("fetch_event"),
                            QStringLiteral("Polymarket fetch_event requires numeric event id"));
    }
}

void PolymarketAdapter::fetch_order_book(const QString& asset_id) {
    service_->fetch_order_book(asset_id);
}

void PolymarketAdapter::fetch_price_history(const QString& asset_id, const QString& interval, int fidelity) {
    service_->fetch_price_history(asset_id, interval, fidelity);
}

void PolymarketAdapter::fetch_recent_trades(const pr::MarketKey& key, int limit) {
    if (key.market_id.isEmpty()) {
        emit error_occurred(QStringLiteral("fetch_recent_trades"),
                            QStringLiteral("Polymarket trades require condition id"));
        return;
    }
    service_->fetch_trades(key.market_id, limit);
}

void PolymarketAdapter::fetch_trading_fee(const pr::PredictionMarket& market) {
    emit trading_fee_ready(market.key.market_id,
                           market.extras.value(QStringLiteral("trading_fee")).value<pr::TradingFee>());
}

void PolymarketAdapter::fetch_top_holders(const pr::MarketKey& key, int limit) {
    if (key.market_id.isEmpty())
        return;
    service_->fetch_top_holders(key.market_id, limit);
}

void PolymarketAdapter::fetch_leaderboard(int limit) {
    service_->fetch_leaderboard(limit);
}

// ── WebSocket ───────────────────────────────────────────────────────────────

void PolymarketAdapter::subscribe_market(const QStringList& asset_ids) {
    ws_->subscribe(asset_ids);
}

void PolymarketAdapter::unsubscribe_market(const QStringList& asset_ids) {
    ws_->unsubscribe(asset_ids);
}

bool PolymarketAdapter::is_ws_connected() const {
    return ws_->is_connected();
}

// ── Auth ────────────────────────────────────────────────────────────────────

bool PolymarketAdapter::has_credentials() const {
    return creds_.has_value() && creds_->is_valid();
}

QString PolymarketAdapter::account_label() const {
    if (!creds_)
        return {};
    if (!cached_wallet_address_.isEmpty()) {
        return QStringLiteral("Poly:") + cached_wallet_address_.left(6) + QStringLiteral("…") +
               cached_wallet_address_.right(4);
    }
    return QStringLiteral("Polymarket");
}

void PolymarketAdapter::reload_credentials() {
    QString read_error;
    auto loaded = pr::PredictionCredentialStore::load_polymarket(&read_error);
    if (!read_error.isEmpty()) {
        // Stored but unreadable — not "no credentials": keep whatever this session
        // already holds (nothing is cleared or written) and say why.
        emit error_occurred(QStringLiteral("credentials"), read_error);
        return;
    }
    creds_ = std::move(loaded);
    if (creds_) {
        LOG_DEBUG("PolymarketAdapter", "Credentials loaded from SecureStorage");
    } else {
        LOG_DEBUG("PolymarketAdapter", "No Polymarket credentials in SecureStorage");
        cached_wallet_address_.clear();
    }
    emit credentials_changed();
}

void PolymarketAdapter::stub_unsupported(const QString& ctx) {
    emit error_occurred(ctx, QStringLiteral("Polymarket adapter: not supported in this call"));
}

// ── Python bridge ───────────────────────────────────────────────────────────

QJsonObject PolymarketAdapter::creds_to_json(const pr::PolymarketCredentials& c) const {
    QJsonObject o;
    o.insert("private_key", c.private_key);
    if (!c.funder_address.isEmpty())
        o.insert("funder", c.funder_address);
    o.insert("signature_type", c.signature_type);
    if (!c.api_key.isEmpty())
        o.insert("api_key", c.api_key);
    if (!c.api_secret.isEmpty())
        o.insert("api_secret", c.api_secret);
    if (!c.api_passphrase.isEmpty())
        o.insert("api_passphrase", c.api_passphrase);
    return o;
}

void PolymarketAdapter::run_py(const QString& command, const QJsonObject& payload_in,
                               std::function<void(const QJsonObject&)> on_ok, const QString& ctx,
                               FailureHandler on_fail) {
    if (!on_fail)
        on_fail = [this, ctx](const QString& message, const QJsonObject&, bool) { emit error_occurred(ctx, message); };
    // The order's provenance rides in the payload only as far as here (audit lines);
    // it is removed before the payload is sent.
    QJsonObject payload = payload_in;
    const QString order_source = payload.take(QLatin1String(kPmSourceKey)).toString();
    // SECURITY: the payload carries the Polygon wallet private key (and the L2 API
    // secret). It used to be argv[2] — readable by any same-user process
    // (Win32_Process.CommandLine, /proc/<pid>/cmdline) and captured in crash dumps,
    // on every balance / positions / orders refresh. It now goes over the child's
    // stdin (PythonRunner writes it and closes the channel); "--stdin" tells
    // prediction_polymarket.py to read it from there. Never log `payload`.
    const QByteArray payload_bytes = QJsonDocument(payload).toJson(QJsonDocument::Compact);

    // Orders audit. Only the order fields are read from `payload` — never the
    // credentials it also carries.
    PmOrderAudit audit;
    if (command == QLatin1String("place_order") || command == QLatin1String("cancel_order") ||
        command == QLatin1String("cancel_market")) {
        audit.active = true;
        audit.cancel = command != QLatin1String("place_order");
        audit.client_id = QUuid::createUuid().toString(QUuid::WithoutBraces).left(8);
        audit.account = log_mask(cached_wallet_address_);
        audit.order_id = payload.value(QStringLiteral("order_id")).toString();
        audit.source = order_source;
        audit.clock.start();
        if (!audit.cancel) {
            QList<LogField> f{{"venue", "polymarket"},
                              {"account", audit.account},
                              {"mode", "live"},
                              {"symbol", payload.value(QStringLiteral("token_id")).toString()},
                              {"side", payload.value(QStringLiteral("side")).toString()},
                              {"type", payload.value(QStringLiteral("order_type")).toString()},
                              {"qty", payload.value(QStringLiteral("size")).toDouble()},
                              {"price", payload.value(QStringLiteral("price")).toDouble()},
                              {"client_id", audit.client_id}};
            if (!order_source.isEmpty())
                f.append(LogField("source", order_source));
            LOG_AUDIT("Orders", logf(QStringLiteral("Order submitted"), f));
        } else {
            LOG_AUDIT("Orders", logf(QStringLiteral("Order cancel requested"),
                                     audit.order_id.isEmpty()
                                         ? QList<LogField>{{"venue", "polymarket"},
                                                           {"account", audit.account},
                                                           {"scope", "market"},
                                                           {"symbol", payload.value(QStringLiteral("asset_id")).toString()},
                                                           {"client_id", audit.client_id}}
                                         : QList<LogField>{{"venue", "polymarket"},
                                                           {"account", audit.account},
                                                           {"order_id", audit.order_id},
                                                           {"client_id", audit.client_id}}));
        }
    }

    QPointer<PolymarketAdapter> self = this;
    // The bridge says it before an order leaves ("sending"): its output is lost when it crashes or is killed.
    auto announced = std::make_shared<QJsonObject>();
    fincept::python::PythonRunner::instance().run(
        QStringLiteral("prediction_polymarket.py"), {command, QStringLiteral("--stdin")},
        [self, on_ok, on_fail, audit, announced](fincept::python::PythonResult r) {
            if (!self)
                return;
            QJsonObject reply = QJsonDocument::fromJson(fincept::python::extract_json(r.output).toUtf8()).object();
            if (reply.isEmpty())
                reply = *announced;
            if (r.success && reply.value(QStringLiteral("ok")).toBool()) {
                pm_audit_outcome(audit, true, true,
                                 audit.cancel ? audit.order_id : reply.value(QStringLiteral("order_id")).toString(),
                                 reply.value(QStringLiteral("status")).toString(), QString());
                on_ok(reply);
                return;
            }
            // The reply's "detail" / "raw" says what the CLOB actually objected to.
            QString message = polymarket_error_with_detail(reply.isEmpty() ? r.error : QString(), reply);
            if (message.isEmpty())
                message = tr("The Polymarket bridge ended without an answer");
            const bool sending = !announced->isEmpty();
            const bool undecided = audit.active && !audit.cancel
                                       ? pr::order_result(reply, sending).outcome == pr::OrderOutcome::Unknown
                                       : reply.isEmpty() || reply.value(QStringLiteral("outcome")) ==
                                                                QJsonValue(QStringLiteral("unknown"));
            pm_audit_outcome(audit, false, !undecided, audit.order_id, QString(), message);
            on_fail(message, reply, sending);
        },
        [announced](const QString& line, bool is_stderr) {
            if (!is_stderr && line.contains(QLatin1String("\"sending\"")))
                *announced = QJsonDocument::fromJson(line.toUtf8()).object();
        },
        payload_bytes);
}

void PolymarketAdapter::ensure_api_creds(std::function<void(const pr::PolymarketCredentials&)> then, const QString& ctx,
                                         FailureHandler on_fail) {
    if (!creds_ || !creds_->is_valid()) {
        const QString message = tr("No Polymarket credentials — connect an account first");
        if (on_fail)
            on_fail(message, {}, false);
        else
            emit error_occurred(ctx, message);
        return;
    }
    if (!creds_->api_key.isEmpty()) {
        then(*creds_);
        return;
    }
    // Derive L2 creds via L1 EIP-712 signature and cache them.
    QPointer<PolymarketAdapter> self = this;
    run_py(
        QStringLiteral("derive_api_creds"), creds_to_json(*creds_),
        [self, then, ctx, on_fail](const QJsonObject& resp) {
            if (!self)
                return;
            if (!self->creds_) { // removed while they were being derived
                const QString message = tr("The Polymarket account was removed");
                if (on_fail)
                    on_fail(message, {}, false);
                else
                    emit self->error_occurred(ctx, message);
                return;
            }
            self->creds_->api_key = resp.value("api_key").toString();
            self->creds_->api_secret = resp.value("api_secret").toString();
            self->creds_->api_passphrase = resp.value("api_passphrase").toString();
            pr::PredictionCredentialStore::save_polymarket(*self->creds_);
            LOG_INFO("PolymarketAdapter", "L2 API credentials derived and persisted");
            then(*self->creds_);
        },
        ctx, on_fail);
}

// ── Authenticated endpoints ─────────────────────────────────────────────────

void PolymarketAdapter::fetch_balance() {
    const QString ctx = QStringLiteral("fetch_balance");
    QPointer<PolymarketAdapter> self = this;
    ensure_api_creds(
        [self](const pr::PolymarketCredentials& c) {
            if (!self)
                return;
            self->run_py(
                QStringLiteral("balance"), self->creds_to_json(c),
                [self](const QJsonObject& resp) {
                    if (!self)
                        return;
                    pr::AccountBalance b;
                    b.available = resp.value("available").toDouble();
                    b.total_value = resp.value("total_value").toDouble();
                    b.currency = resp.value("currency").toString("USDC");
                    emit self->balance_ready(b);
                },
                QStringLiteral("fetch_balance"));
        },
        ctx);
}

void PolymarketAdapter::fetch_positions() {
    const QString ctx = QStringLiteral("fetch_positions");
    QPointer<PolymarketAdapter> self = this;
    ensure_api_creds(
        [self](const pr::PolymarketCredentials& c) {
            if (!self)
                return;
            self->run_py(
                QStringLiteral("positions"), self->creds_to_json(c),
                [self](const QJsonObject& resp) {
                    if (!self)
                        return;
                    emit self->positions_ready(pr::read_positions(resp));
                },
                QStringLiteral("fetch_positions"));
        },
        ctx);
}

void PolymarketAdapter::fetch_open_orders() {
    const QString ctx = QStringLiteral("fetch_open_orders");
    QPointer<PolymarketAdapter> self = this;
    ensure_api_creds(
        [self](const pr::PolymarketCredentials& c) {
            if (!self)
                return;
            self->run_py(
                QStringLiteral("open_orders"), self->creds_to_json(c),
                [self](const QJsonObject& resp) {
                    if (!self)
                        return;
                    QVector<pr::OpenOrder> out;
                    const auto arr = resp.value("orders").toArray();
                    out.reserve(arr.size());
                    for (const auto& v : arr)
                        out.push_back(pr::open_order(v.toObject()));
                    emit self->open_orders_ready(out);
                },
                QStringLiteral("fetch_open_orders"));
        },
        ctx);
}

void PolymarketAdapter::fetch_user_activity(int limit) {
    const QString ctx = QStringLiteral("fetch_user_activity");
    const int lim = limit;
    QPointer<PolymarketAdapter> self = this;
    ensure_api_creds(
        [self, lim](const pr::PolymarketCredentials& c) {
            if (!self)
                return;
            QJsonObject p = self->creds_to_json(c);
            p.insert("limit", lim);
            self->run_py(
                QStringLiteral("activity"), p,
                [self](const QJsonObject& resp) {
                    if (!self)
                        return;
                    emit self->account_activity_ready(resp.value("activities").toArray().toVariantList());
                },
                QStringLiteral("fetch_user_activity"));
        },
        ctx);
}

QString PolymarketAdapter::account_key() const {
    return creds_ ? creds_->funder_address + QLatin1Char('/') +
                        QString::fromLatin1(
                            QCryptographicHash::hash(creds_->private_key.toUtf8(), QCryptographicHash::Sha256).toHex())
                  : QString();
}

void PolymarketAdapter::send_order(const pr::OrderRequest& req) {
    QPointer<PolymarketAdapter> self = this;
    const FailureHandler failed = [self](const QString& message, const QJsonObject& reply, bool sending) {
        if (!self)
            return;
        pr::OrderResult result = pr::order_result(reply, sending);
        result.error_message = message;
        self->finish_order(result);
    };
    ensure_api_creds(
        [self, req, failed](const pr::PolymarketCredentials& c) {
            if (!self)
                return;
            QJsonObject p = self->creds_to_json(c);
            p.insert("token_id", req.asset_id);
            p.insert("price", req.price);
            p.insert("size", req.size);
            p.insert("side", req.side);
            p.insert("order_type", req.order_type.isEmpty() ? QStringLiteral("GTC") : req.order_type);
            // Hints: the bridge reads both from the market itself.
            p.insert("tick_size", req.extras.value(QStringLiteral("tick_size"), QStringLiteral("0.01")).toString());
            p.insert("neg_risk", req.extras.value(QStringLiteral("neg_risk"), false).toBool());
            if (req.expires_ms > 0)
                p.insert("expiration", qint64(req.expires_ms / 1000));
            if (!req.source.isEmpty())
                p.insert(QLatin1String(kPmSourceKey), req.source); // audit only; run_py removes it before sending

            self->run_py(
                QStringLiteral("place_order"), p,
                [self](const QJsonObject& resp) {
                    if (self)
                        self->finish_order(pr::order_result(resp, true));
                },
                QStringLiteral("place_order"), failed);
        },
        QStringLiteral("place_order"), failed);
}

void PolymarketAdapter::find_order(const pr::PendingOrder& order, std::function<void(const pr::OrderLookup&)> done) {
    QPointer<PolymarketAdapter> self = this;
    const auto report = [client_id = order.request.client_order_id, done](const pr::OrderLookup& got) {
        LOG_AUDIT("Orders", "Unanswered order looked up",
                  {{"venue", "polymarket"},
                   {"client_id", client_id},
                   {"order_id", got.order_id},
                   {"result", got.state == pr::OrderLookup::State::Found      ? "found"
                              : got.state == pr::OrderLookup::State::NotThere ? "not_there"
                                                                              : "failed"}});
        done(got);
    };
    const FailureHandler failed = [report](const QString& message, const QJsonObject&, bool) {
        pr::OrderLookup got;
        got.error = message;
        report(got);
    };
    ensure_api_creds(
        [self, order, report, failed](const pr::PolymarketCredentials& c) {
            if (!self)
                return;
            QJsonObject p = self->creds_to_json(c);
            p.insert("order_id", order.order_id);
            p.insert("token_id", order.request.asset_id);
            p.insert("side", order.request.side);
            p.insert("price", order.request.price);
            p.insert("sent_ms", order.sent_at.toMSecsSinceEpoch());
            self->run_py(
                QStringLiteral("find_order"), p, [report](const QJsonObject& resp) { report(pr::order_lookup(resp)); },
                QStringLiteral("find_order"), failed);
        },
        QStringLiteral("find_order"), failed);
}

void PolymarketAdapter::cancel_order(const QString& order_id) {
    const QString ctx = QStringLiteral("cancel_order");
    const QString oid = order_id;
    QPointer<PolymarketAdapter> self = this;
    ensure_api_creds(
        [self, oid](const pr::PolymarketCredentials& c) {
            if (!self)
                return;
            QJsonObject p = self->creds_to_json(c);
            p.insert("order_id", oid);
            self->run_py(
                QStringLiteral("cancel_order"), p,
                [self, oid](const QJsonObject& resp) {
                    if (!self)
                        return;
                    emit self->order_cancelled(oid, resp.value("ok").toBool(), resp.value("error").toString());
                },
                QStringLiteral("cancel_order"));
        },
        ctx);
}

void PolymarketAdapter::cancel_all_for_market(const pr::MarketKey& key, const QString& asset_id) {
    const QString ctx = QStringLiteral("cancel_all_for_market");
    const QString market_id = key.market_id;
    const QString aid = asset_id;
    QPointer<PolymarketAdapter> self = this;
    ensure_api_creds(
        [self, market_id, aid](const pr::PolymarketCredentials& c) {
            if (!self)
                return;
            QJsonObject p = self->creds_to_json(c);
            p.insert("market_id", market_id);
            p.insert("asset_id", aid);
            self->run_py(
                QStringLiteral("cancel_market"), p,
                [self](const QJsonObject& /*resp*/) {
                    if (!self)
                        return;
                    emit self->credentials_changed(); // triggers portfolio refresh
                },
                QStringLiteral("cancel_all_for_market"));
        },
        ctx);
}

// ── Hub registration ────────────────────────────────────────────────────────
// The hub producer for prediction:polymarket:* is PolymarketWebSocket — it
// registers itself from main.cpp. This method is a no-op but kept idempotent
// so screens can call it unconditionally on the active adapter.

void PolymarketAdapter::ensure_registered_with_hub() {
    if (hub_registered_)
        return;
    pm::PolymarketWebSocket::instance().ensure_registered_with_hub();
    hub_registered_ = true;
}

// ── Service wiring ──────────────────────────────────────────────────────────

void PolymarketAdapter::wire_service() {
    connect(service_, &pm::PolymarketService::markets_ready, this, &PolymarketAdapter::on_markets);
    connect(service_, &pm::PolymarketService::events_ready, this, &PolymarketAdapter::on_events);
    connect(service_, &pm::PolymarketService::tags_ready, this, &PolymarketAdapter::on_tags);
    connect(service_, &pm::PolymarketService::market_detail_ready, this, &PolymarketAdapter::on_market_detail);
    connect(service_, &pm::PolymarketService::event_detail_ready, this, &PolymarketAdapter::on_event_detail);
    connect(service_, &pm::PolymarketService::order_book_ready, this, &PolymarketAdapter::on_order_book);
    // The history rows carry no token id. A single "last requested asset" field mislabelled any
    // reply that arrived after another request had been issued (outcome switch / new market),
    // so use the token-tagged signal and label each reply with the token it was fetched for.
    connect(service_, &pm::PolymarketService::price_history_for_token, this,
            [this](const QString& token_id, const pm::PriceHistory& history) {
                emit price_history_ready(pmap::to_prediction(history, token_id));
            });
    connect(service_, &pm::PolymarketService::trades_ready, this, &PolymarketAdapter::on_trades);
    connect(service_, &pm::PolymarketService::request_error, this, &PolymarketAdapter::on_service_error);

    // Search results forward unchanged (converted to prediction types).
    connect(service_, &pm::PolymarketService::search_results_ready, this,
            [this](const QVector<pm::Market>& markets, const QVector<pm::Event>& events) {
                emit search_results_ready(pmap::to_prediction(markets), pmap::to_prediction(events));
            });

    // Leaderboard / holders forward as QVariantList — keep exchange-shaped
    // so the leaderboard widget can choose to upgrade to a typed model later.
    connect(service_, &pm::PolymarketService::leaderboard_ready, this,
            [this](const QVector<pm::LeaderboardEntry>& entries) {
                QVariantList out;
                out.reserve(entries.size());
                for (const auto& e : entries) {
                    QVariantMap m;
                    m.insert(QStringLiteral("rank"), e.rank);
                    m.insert(QStringLiteral("address"), e.address);
                    m.insert(QStringLiteral("display_name"), e.display_name);
                    m.insert(QStringLiteral("profile_image"), e.profile_image);
                    m.insert(QStringLiteral("pnl"), e.pnl);
                    m.insert(QStringLiteral("volume"), e.volume);
                    m.insert(QStringLiteral("num_trades"), e.num_trades);
                    out.push_back(m);
                }
                emit leaderboard_ready(out);
            });
    connect(service_, &pm::PolymarketService::top_holders_ready, this,
            [this](const QString&, const QVector<pm::TopHolder>& holders) {
                QVariantList out;
                out.reserve(holders.size());
                for (const auto& h : holders) {
                    QVariantMap m;
                    m.insert(QStringLiteral("rank"), h.rank);
                    m.insert(QStringLiteral("address"), h.address);
                    m.insert(QStringLiteral("display_name"), h.display_name);
                    m.insert(QStringLiteral("position_size"), h.position_size);
                    m.insert(QStringLiteral("entry_price"), h.entry_price);
                    out.push_back(m);
                }
                emit top_holders_ready(out);
            });
}

void PolymarketAdapter::wire_ws() {
    connect(ws_, &pm::PolymarketWebSocket::price_updated, this, &PolymarketAdapter::on_ws_price);
    connect(ws_, &pm::PolymarketWebSocket::orderbook_updated, this, &PolymarketAdapter::on_ws_orderbook);
    connect(ws_, &pm::PolymarketWebSocket::connection_status_changed, this, &PolymarketAdapter::on_ws_status);
}

// ── Service slot handlers ───────────────────────────────────────────────────

void PolymarketAdapter::on_markets(const QVector<pm::Market>& markets) {
    emit markets_ready(pmap::to_prediction(markets));
}

void PolymarketAdapter::on_events(const QVector<pm::Event>& events) {
    emit events_ready(pmap::to_prediction(events));
}

void PolymarketAdapter::on_tags(const QVector<pm::Tag>& tags) {
    QStringList out;
    out.reserve(tags.size());
    for (const auto& t : tags)
        out.push_back(t.label);
    emit tags_ready(out);
}

void PolymarketAdapter::on_market_detail(const pm::Market& market) {
    emit market_detail_ready(pmap::to_prediction(market));
}

void PolymarketAdapter::on_event_detail(const pm::Event& event) {
    emit event_detail_ready(pmap::to_prediction(event));
}

void PolymarketAdapter::on_order_book(const pm::OrderBook& book) {
    emit order_book_ready(pmap::to_prediction(book));
}

void PolymarketAdapter::on_trades(const QVector<pm::Trade>& trades) {
    emit recent_trades_ready(pmap::to_prediction(trades));
}

void PolymarketAdapter::on_service_error(const QString& ctx, const QString& msg) {
    emit error_occurred(ctx, msg);
}

// ── WebSocket slot handlers ─────────────────────────────────────────────────

void PolymarketAdapter::on_ws_price(const QString& asset_id, double price) {
    if (asset_id.isEmpty())
        return;
    emit ws_price_updated(asset_id, price);
    // Hub publish is done by PolymarketWebSocket (the Producer).
}

void PolymarketAdapter::on_ws_orderbook(const QString& asset_id, const pm::OrderBook& book) {
    if (asset_id.isEmpty())
        return;
    auto predicted = pmap::to_prediction(book);
    predicted.asset_id = asset_id;
    emit ws_orderbook_updated(asset_id, predicted);
}

void PolymarketAdapter::on_ws_status(bool connected) {
    emit ws_connection_changed(connected);
}

} // namespace fincept::services::prediction::polymarket_ns
