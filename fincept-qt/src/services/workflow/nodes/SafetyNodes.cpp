#include "services/workflow/nodes/SafetyNodes.h"

#include "core/market/InstrumentCurrency.h"
#include "services/markets/FxRateService.h"
#include "services/workflow/ExchangeClock.h"
#include "services/workflow/NodeRegistry.h"
#include "services/workflow/WorkflowGate.h"
#include "ui/formatting/NumberFormat.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonObject>
#include <QTimeZone>

#include <cmath>
#include <optional>

namespace fincept::workflow {

namespace safety_nodes_detail {

// A gate that cannot see the number it is meant to check must not wave a trade
// through: true when `key` is present in the payload as a finite number.
bool has_number(const QJsonObject& obj, const char* key) {
    const QJsonValue v = obj.value(QLatin1String(key));
    return v.isDouble() && std::isfinite(v.toDouble());
}

// The currency of the payload's amounts: its "currency" (else "price_currency")
// field as produced (minor units allowed: "GBp"); empty when the payload says none.
QString payload_currency(const QJsonObject& obj) {
    QString c = obj.value(QStringLiteral("currency")).toString().trimmed();
    if (c.isEmpty())
        c = obj.value(QStringLiteral("price_currency")).toString().trimmed();
    return c;
}

// `amount` (in `from`) expressed in the limit's currency `to`. Either code empty or
// the same: unchanged (an unstated currency is taken to be the limit's — the
// meaning before limits had one). Otherwise the FX service's rate; nullopt with
// `why` when there is none — a limit is never compared at 1:1.
std::optional<double> in_limit_currency(double amount, const QString& from, const QString& to, QString* why) {
    const QString limit = to.trimmed().toUpper();
    if (from.isEmpty() || limit.isEmpty() || from == limit)
        return amount;
    const auto c = services::FxRateService::instance().convert_for_display(amount, from, limit);
    if (!c.ok()) {
        if (why)
            *why = QStringLiteral("no %1 to %2 exchange rate is available yet (it is being fetched)").arg(from, limit);
        return std::nullopt;
    }
    return c.amount;
}

QString money_text(double v, const QString& ccy) {
    return fincept::ui::formatting::money(v, ccy);
}

// A problem with one size check, naming the order it is about ("Buy AAPL: ...") when the gate
// stands in front of one: the numbers are then the order node's, not the payload's.
QString about_order(const wf_gate::SizeCheck& c, const QString& problem) {
    return c.order.isEmpty() ? problem : QStringLiteral("%1: %2").arg(c.order, problem);
}

// The price a check could not find: the payload has none, or it is about another symbol.
QString no_price_text(const wf_gate::SizeCheck& c) {
    return c.in_payload ? QStringLiteral("Cannot verify position size — missing price")
                        : QCoreApplication::translate("SafetyNodes",
                                                      "Cannot verify position size — the data has no price for %1")
                              .arg(c.symbol);
}

// The currency a check's price is quoted in.
QString price_currency(const wf_gate::SizeCheck& c, const QString& payload_ccy) {
    return c.in_payload ? payload_ccy : core::market::currency_for_symbol(c.symbol, c.exchange);
}

} // namespace safety_nodes_detail

// accent_color: node-category identity colours, written for the dark theme;
// the node editor draws them through ui::colors::legible().
void register_safety_nodes(NodeRegistry& registry) {

    // ── Risk Check ────────────────────────────────────────────────
    // Input: { symbol, quantity, price, portfolio_value, volatility }
    // Checks position size % and volatility against thresholds. The size is the one the
    // order nodes behind the gate will send ("_orders", from the executor): an order node
    // sends its own Quantity, so checking only the payload's let 500 shares pass as 5.
    registry.register_type({
        .type_id = "safety.risk_check",
        .display_name = "Risk Check",
        .category = "Safety",
        .description = "Validate trade against position size and volatility limits",
        .icon_text = "!",
        .accent_color = "#dc2626",
        .version = 2,
        .inputs = {{"input_0", "Trade In", PortDirection::Input, ConnectionType::Main}},
        .outputs =
            {
                {"output_pass", "Pass", PortDirection::Output, ConnectionType::Main},
                {"output_fail", "Fail", PortDirection::Output, ConnectionType::Main},
            },
        .parameters =
            {
                {"max_position_pct", "Max Position %", "number", 5.0, {}, "Max % of portfolio per position"},
                {"max_volatility", "Max Volatility", "number", 0.5, {}, "Max annualized volatility (0-1)"},
            },
        .execute =
            [](const QJsonObject& params, const QVector<QJsonValue>& inputs,
               std::function<void(bool, QJsonValue, QString)> cb) {
                namespace snd = safety_nodes_detail;
                auto data = inputs.isEmpty() ? QJsonValue{} : inputs[0];
                QJsonObject trade = data.isObject() ? data.toObject() : QJsonObject{};

                double max_pos_pct = params.value("max_position_pct").toDouble(5.0);
                double max_vol = params.value("max_volatility").toDouble(0.5);

                double portfolio_value = trade.value("portfolio_value").toDouble(0);
                double volatility = trade.value("volatility").toDouble(0);

                QStringList failures;

                // Fail CLOSED when the data needed to size the position is
                // missing: a risk gate that can't evaluate its rule because the
                // upstream portfolio_value/price is absent must not wave the
                // trade through. The old code skipped the check (fail-open).
                // The quantity must be known too: a missing quantity read as 0 shares = 0% of
                // the portfolio, so the gate passed whatever the order node was about to send.
                const auto checks = wf_gate::size_checks(trade, params.value("_orders").toArray());
                for (const wf_gate::SizeCheck& c : checks) {
                    if (portfolio_value <= 0) {
                        failures << QStringLiteral("Cannot verify position size — missing portfolio_value");
                        break; // the same for every order
                    }
                    if (c.price <= 0) {
                        failures << snd::about_order(c, snd::no_price_text(c));
                    } else if (c.quantity <= 0) {
                        failures << snd::about_order(c,
                                                     QStringLiteral("Cannot verify position size — missing quantity"));
                    } else {
                        const double position_pct = c.quantity * c.price / portfolio_value * 100.0;
                        if (position_pct > max_pos_pct)
                            failures << snd::about_order(c, QString("Position size %1% exceeds max %2%")
                                                                .arg(position_pct, 0, 'f', 2)
                                                                .arg(max_pos_pct, 0, 'f', 2));
                    }
                }

                if (volatility > 0 && volatility > max_vol)
                    failures
                        << QString("Volatility %1 exceeds max %2").arg(volatility, 0, 'f', 3).arg(max_vol, 0, 'f', 3);

                QJsonObject out = trade;
                bool passed = failures.isEmpty();
                out["risk_check_passed"] = passed;
                out["_branch"] = passed ? "true" : "false";
                if (!passed) {
                    QJsonArray fa;
                    for (const QString& f : failures)
                        fa.append(f);
                    out["risk_failures"] = fa;
                }
                cb(true, out, {});
            },
    });

    // ── Loss Limit ────────────────────────────────────────────────
    // Input: { daily_pnl, weekly_pnl } — checks against configured limits.
    registry.register_type({
        .type_id = "safety.loss_limit",
        .display_name = "Loss Limit",
        .category = "Safety",
        .description = "Enforce daily/weekly loss limits",
        .icon_text = "!",
        .accent_color = "#dc2626",
        .version = 2,
        .inputs = {{"input_0", "Data In", PortDirection::Input, ConnectionType::Main}},
        .outputs =
            {
                {"output_pass", "Under Limit", PortDirection::Output, ConnectionType::Main},
                {"output_fail", "Over Limit", PortDirection::Output, ConnectionType::Main},
            },
        .parameters =
            {
                {"daily_limit", "Daily Loss Limit", "number", 1000, {}, "Amount in the limits currency"},
                {"weekly_limit", "Weekly Loss Limit", "number", 5000, {}, "Amount in the limits currency"},
                {"limits_currency", "Limits Currency", "string", "", {},
                 "ISO code of the limits (USD, INR, EUR); empty = the currency of the incoming P&L"},
            },
        .execute =
            [](const QJsonObject& params, const QVector<QJsonValue>& inputs,
               std::function<void(bool, QJsonValue, QString)> cb) {
                namespace snd = safety_nodes_detail;
                auto data = inputs.isEmpty() ? QJsonValue{} : inputs[0];
                QJsonObject obj = data.isObject() ? data.toObject() : QJsonObject{};

                double daily_limit = params.value("daily_limit").toDouble(1000);
                double weekly_limit = params.value("weekly_limit").toDouble(5000);
                double daily_pnl = obj.value("daily_pnl").toDouble(0);
                double weekly_pnl = obj.value("weekly_pnl").toDouble(0);
                // P&L in the payload's currency, limits in theirs: compared in the limits'.
                const QString data_ccy = snd::payload_currency(obj);
                const QString limit_ccy = params.value("limits_currency").toString().trimmed().toUpper();
                const QString unit = limit_ccy.isEmpty() ? data_ccy : limit_ccy;

                QStringList failures;
                // Fail closed: with neither P&L figure in the payload the old gate compared
                // 0 against the limits and always passed.
                if (!snd::has_number(obj, "daily_pnl") && !snd::has_number(obj, "weekly_pnl"))
                    failures << QStringLiteral("Cannot verify loss limits — upstream data has no daily_pnl or "
                                               "weekly_pnl");
                QString why;
                const auto daily = snd::in_limit_currency(daily_pnl, data_ccy, limit_ccy, &why);
                const auto weekly = snd::in_limit_currency(weekly_pnl, data_ccy, limit_ccy, &why);
                if (!daily || !weekly)
                    failures << QString("Cannot verify loss limits in %1 — %2").arg(limit_ccy, why);
                if (daily && -*daily > daily_limit)
                    failures << QString("Daily loss %1 exceeds limit %2")
                                    .arg(snd::money_text(-*daily, unit), snd::money_text(daily_limit, unit));
                if (weekly && -*weekly > weekly_limit)
                    failures << QString("Weekly loss %1 exceeds limit %2")
                                    .arg(snd::money_text(-*weekly, unit), snd::money_text(weekly_limit, unit));

                bool passed = failures.isEmpty();
                obj["loss_limit_passed"] = passed;
                obj["_branch"] = passed ? "true" : "false";
                if (!passed) {
                    QJsonArray fa;
                    for (const QString& f : failures)
                        fa.append(f);
                    obj["loss_failures"] = fa;
                }
                cb(true, obj, {});
            },
    });

    // ── Position Size Limit ───────────────────────────────────────
    // Input: { quantity, price }. Like Risk Check it looks at the orders behind it ("_orders").
    registry.register_type({
        .type_id = "safety.position_size_limit",
        .display_name = "Position Size Limit",
        .category = "Safety",
        .description = "Enforce maximum position sizing",
        .icon_text = "!",
        .accent_color = "#dc2626",
        .version = 2,
        .inputs = {{"input_0", "Data In", PortDirection::Input, ConnectionType::Main}},
        .outputs =
            {
                {"output_pass", "Pass", PortDirection::Output, ConnectionType::Main},
                {"output_fail", "Fail", PortDirection::Output, ConnectionType::Main},
            },
        .parameters =
            {
                {"max_shares", "Max Shares", "number", 1000, {}, ""},
                {"max_value", "Max Value", "number", 50000, {}, "Amount in the limits currency"},
                {"limits_currency", "Limits Currency", "string", "", {},
                 "ISO code of Max Value (USD, INR, EUR); empty = the currency the price is quoted in"},
            },
        .execute =
            [](const QJsonObject& params, const QVector<QJsonValue>& inputs,
               std::function<void(bool, QJsonValue, QString)> cb) {
                namespace snd = safety_nodes_detail;
                auto data = inputs.isEmpty() ? QJsonValue{} : inputs[0];
                QJsonObject obj = data.isObject() ? data.toObject() : QJsonObject{};

                double max_shares = params.value("max_shares").toDouble(1000);
                double max_value = params.value("max_value").toDouble(50000);
                const QString limit_ccy = params.value("limits_currency").toString().trimmed().toUpper();

                QStringList failures;
                const auto checks = wf_gate::size_checks(obj, params.value("_orders").toArray());
                for (const wf_gate::SizeCheck& c : checks) {
                    if (c.quantity <= 0)
                        failures << snd::about_order(
                            c, QStringLiteral("Cannot verify position size — upstream data has no quantity"));
                    if (c.quantity > max_shares)
                        failures << snd::about_order(
                            c, QString("Quantity %1 exceeds max %2").arg(c.quantity).arg(max_shares));
                    if (c.price <= 0) {
                        // The value limit was skipped without a price, and the gate said "passed".
                        failures << snd::about_order(c, snd::no_price_text(c));
                        continue;
                    }
                    const double trade_val = c.quantity * c.price; // as quoted (pence for GBp)
                    const QString ccy = snd::price_currency(c, snd::payload_currency(obj));
                    const QString unit = limit_ccy.isEmpty() ? ccy : limit_ccy;
                    QString why;
                    if (const auto v = snd::in_limit_currency(trade_val, ccy, limit_ccy, &why); !v)
                        failures << snd::about_order(
                            c, QString("Cannot verify the max value in %1 — %2").arg(limit_ccy, why));
                    else if (*v > max_value)
                        failures << snd::about_order(
                            c, QString("Trade value %1 exceeds max %2")
                                   .arg(snd::money_text(*v, unit), snd::money_text(max_value, unit)));
                }

                bool passed = failures.isEmpty();
                obj["size_limit_passed"] = passed;
                obj["_branch"] = passed ? "true" : "false";
                if (!passed) {
                    QJsonArray fa;
                    for (const QString& f : failures)
                        fa.append(f);
                    obj["size_failures"] = fa;
                }
                cb(true, obj, {});
            },
    });

    // ── Trading Hours Check ───────────────────────────────────────
    // Uses QDateTime in UTC to check exchange trading hours.
    registry.register_type({
        .type_id = "safety.trading_hours",
        .display_name = "Trading Hours Check",
        .category = "Safety",
        .description = "Validate trade is within regular exchange hours (local time, half days and holidays included)",
        .icon_text = "!",
        .accent_color = "#dc2626",
        .version = 2,
        .inputs = {{"input_0", "Data In", PortDirection::Input, ConnectionType::Main}},
        .outputs =
            {
                {"output_open", "Market Open", PortDirection::Output, ConnectionType::Main},
                {"output_closed", "Market Closed", PortDirection::Output, ConnectionType::Main},
            },
        .parameters =
            {
                {"exchange", "Exchange", "select", "NYSE", exchange_clock::options(), ""},
                {"allow_premarket", "Allow Pre-Market", "boolean", false, {}, ""},
            },
        .execute =
            [](const QJsonObject& params, const QVector<QJsonValue>& inputs,
               std::function<void(bool, QJsonValue, QString)> cb) {
                auto data = inputs.isEmpty() ? QJsonValue{} : inputs[0];
                QJsonObject obj = data.isObject() ? data.toObject() : QJsonObject{};

                QString exchange = params.value("exchange").toString("NYSE");
                bool allow_premarket = params.value("allow_premarket").toBool(false);

                // The terminal's exchange calendar: local time with daylight saving, lunch breaks, half
                // days and holidays. An exchange without a calendar counts as closed.
                const QDateTime utc_now = QDateTime::currentDateTimeUtc();
                const exchange_clock::Reading now = exchange_clock::read(exchange, utc_now);
                const bool is_open = now.state == QLatin1String("regular") ||
                                     (allow_premarket && now.state == QLatin1String("pre_market"));

                obj["local_time"] = now.local_time;
                obj["time_zone"] = now.time_zone;
                obj["utc_time"] = utc_now.toString("HH:mm");
                obj["session_type"] = now.known ? now.state : QStringLiteral("closed");
                obj["holidays_checked"] = now.holidays_checked;
                if (!now.holiday.isEmpty())
                    obj["holiday"] = now.holiday;
                if (!now.known)
                    obj["error"] =
                        QStringLiteral("Exchange %1 has no trading calendar — treated as closed").arg(exchange);
                obj["market_open"] = is_open;
                obj["exchange"] = exchange;
                // Route: output_open = true branch, output_closed = false branch
                obj["_branch"] = is_open ? "true" : "false";
                cb(true, obj, {});
            },
    });

    // ── Max Drawdown Check ────────────────────────────────────────
    // Input: { peak_value, current_value } or { drawdown_pct }
    registry.register_type({
        .type_id = "safety.max_drawdown_check",
        .display_name = "Max Drawdown Check",
        .category = "Safety",
        .description = "Halt trading if drawdown exceeds threshold",
        .icon_text = "!",
        .accent_color = "#dc2626",
        .version = 2,
        .inputs = {{"input_0", "Data In", PortDirection::Input, ConnectionType::Main}},
        .outputs =
            {
                {"output_pass", "Under Limit", PortDirection::Output, ConnectionType::Main},
                {"output_fail", "Exceeded", PortDirection::Output, ConnectionType::Main},
            },
        .parameters =
            {
                // The gate checks the drawdown figure it is handed; a "Window" select was
                // offered here but never read, so it was removed.
                {"max_drawdown_pct", "Max Drawdown %", "number", 10.0, {}, ""},
            },
        .execute =
            [](const QJsonObject& params, const QVector<QJsonValue>& inputs,
               std::function<void(bool, QJsonValue, QString)> cb) {
                auto data = inputs.isEmpty() ? QJsonValue{} : inputs[0];
                QJsonObject obj = data.isObject() ? data.toObject() : QJsonObject{};

                double max_dd = params.value("max_drawdown_pct").toDouble(10.0);

                // Accept either drawdown_pct directly or peak/current values
                double drawdown_pct = obj.value("drawdown_pct").toDouble(-1);
                bool known = drawdown_pct >= 0;
                if (!known) {
                    double peak = obj.value("peak_value").toDouble(0);
                    double current = obj.value("current_value").toDouble(0);
                    known = peak > 0 && safety_nodes_detail::has_number(obj, "current_value");
                    drawdown_pct = known ? ((peak - current) / peak * 100.0) : 0;
                }

                // Unknown drawdown used to count as 0% and pass.
                bool passed = known && drawdown_pct <= max_dd;
                if (!known)
                    obj["drawdown_failure"] = "Cannot verify drawdown — need drawdown_pct or peak_value + current_value";
                obj["drawdown_pct"] = drawdown_pct;
                obj["max_drawdown_pct"] = max_dd;
                obj["drawdown_check_passed"] = passed;
                obj["_branch"] = passed ? "true" : "false";
                cb(true, obj, {});
            },
    });

    // ── Correlation Check ─────────────────────────────────────────
    // Input: { correlation } — checks against threshold.
    registry.register_type({
        .type_id = "safety.correlation_check",
        .display_name = "Correlation Check",
        .category = "Safety",
        .description = "Block trade if too correlated with existing positions",
        .icon_text = "!",
        .accent_color = "#dc2626",
        .version = 2,
        .inputs = {{"input_0", "Data In", PortDirection::Input, ConnectionType::Main}},
        .outputs =
            {
                {"output_pass", "Low Correlation", PortDirection::Output, ConnectionType::Main},
                {"output_fail", "High Correlation", PortDirection::Output, ConnectionType::Main},
            },
        .parameters =
            {
                // Checks the correlation it is handed (no "Lookback Days": it was never read).
                {"max_correlation", "Max Correlation", "number", 0.8, {}, "0-1 threshold"},
            },
        .execute =
            [](const QJsonObject& params, const QVector<QJsonValue>& inputs,
               std::function<void(bool, QJsonValue, QString)> cb) {
                auto data = inputs.isEmpty() ? QJsonValue{} : inputs[0];
                QJsonObject obj = data.isObject() ? data.toObject() : QJsonObject{};

                double max_corr = params.value("max_correlation").toDouble(0.8);
                double corr = std::abs(obj.value("correlation").toDouble(0));
                const bool known = safety_nodes_detail::has_number(obj, "correlation");

                bool passed = known && corr <= max_corr; // missing correlation used to pass as 0
                if (!known)
                    obj["correlation_failure"] = "Cannot verify correlation — upstream data has no correlation";
                obj["correlation_check_passed"] = passed;
                obj["correlation_abs"] = corr;
                obj["_branch"] = passed ? "true" : "false";
                cb(true, obj, {});
            },
    });

    // ── Volatility Filter ─────────────────────────────────────────
    // Input: { annualized_vol } or { vix }
    registry.register_type({
        .type_id = "safety.volatility_filter",
        .display_name = "Volatility Filter",
        .category = "Safety",
        .description = "Skip trade if volatility is too high",
        .icon_text = "!",
        .accent_color = "#dc2626",
        .version = 2,
        .inputs = {{"input_0", "Data In", PortDirection::Input, ConnectionType::Main}},
        .outputs =
            {
                {"output_pass", "Normal Vol", PortDirection::Output, ConnectionType::Main},
                {"output_fail", "High Vol", PortDirection::Output, ConnectionType::Main},
            },
        .parameters =
            {
                {"max_annualized_vol", "Max Ann. Vol %", "number", 50.0, {}, ""},
                {"method", "Method", "select", "realized", {"realized", "implied", "vix_level"}, ""},
                {"vix_threshold", "VIX Threshold", "number", 30.0, {}, "For VIX method"},
            },
        .execute =
            [](const QJsonObject& params, const QVector<QJsonValue>& inputs,
               std::function<void(bool, QJsonValue, QString)> cb) {
                auto data = inputs.isEmpty() ? QJsonValue{} : inputs[0];
                QJsonObject obj = data.isObject() ? data.toObject() : QJsonObject{};

                QString method = params.value("method").toString("realized");
                double max_vol = params.value("max_annualized_vol").toDouble(50.0);
                double vix_threshold = params.value("vix_threshold").toDouble(30.0);

                bool exceeded = false;
                QString reason;

                // A missing reading used to be 0 and pass; now it blocks, and says why.
                if (method == "vix_level") {
                    double vix = obj.value("vix").toDouble(0);
                    if (!safety_nodes_detail::has_number(obj, "vix")) {
                        exceeded = true;
                        reason = QStringLiteral("Cannot verify volatility — upstream data has no vix");
                    } else {
                        exceeded = vix > vix_threshold;
                        reason = QString("VIX %1 vs threshold %2").arg(vix).arg(vix_threshold);
                    }
                } else {
                    // realized or implied: expect annualized_vol as 0-100 percentage
                    double vol_pct = obj.value("annualized_vol").toDouble(0);
                    if (!safety_nodes_detail::has_number(obj, "annualized_vol")) {
                        exceeded = true;
                        reason = QStringLiteral("Cannot verify volatility — upstream data has no annualized_vol");
                    } else {
                        exceeded = vol_pct > max_vol;
                        reason =
                            QString("Ann. vol %1% vs max %2%").arg(vol_pct, 0, 'f', 1).arg(max_vol, 0, 'f', 1);
                    }
                }

                obj["volatility_check_passed"] = !exceeded;
                obj["volatility_reason"] = reason;
                obj["_branch"] = exceeded ? "false" : "true";
                cb(true, obj, {});
            },
    });
}

} // namespace fincept::workflow
