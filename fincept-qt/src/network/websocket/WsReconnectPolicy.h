#pragma once
// When a WebSocket that dropped (or never opened) is tried again, and when asking
// again is pointless. Pure, Qt Core only: tests/tst_ws_reconnect_policy.cpp.

#include <QLatin1String>
#include <QRegularExpression>
#include <QString>

#include <algorithm>

namespace fincept::ws_policy {

/// Fast phase: 1, 2, 4, 8, 16 s, then 30 s, for this many attempts (about three
/// minutes) — a blip or a server restart is over by then.
inline constexpr int kFastAttempts = 10;
inline constexpr int kFastCapMs = 30'000;
/// After it one attempt every 30-60 s without end: a router restart or a night in
/// sleep mode must not cost the rest of the day's prices. The spread keeps many
/// terminals from returning to a recovering server in the same second.
inline constexpr int kSlowMinMs = 30'000;
inline constexpr int kSlowMaxMs = 60'000;
/// Handshakes a server may refuse for a permanent reason, without accepting one in
/// between, before the client stops asking.
inline constexpr int kMaxRefusals = 10;
/// Pings a server that is known to answer them may leave unanswered.
inline constexpr int kMaxUnansweredPings = 2;

/// Durations of one connection, in ms. The defaults are the product's behaviour;
/// tests shorten them.
struct Timing {
    int handshake_timeout_ms = 120'000; ///< TCP + TLS + HTTP upgrade (Qt bounds only the TCP part)
    int ping_interval_ms = 15'000;      ///< silence after which the server is pinged
    int quick_ping_ms = 5'000;          ///< the same after the network or the computer was away
    int stable_after_ms = 10'000;       ///< a connection that lasted this long restarts the fast phase
    double retry_scale = 1.0;           ///< factor on every reconnect delay
};

/// Wait before the next attempt when `retries` attempts in a row brought no lasting
/// connection. `jitter` (0..1) spreads the slow phase.
inline int reconnect_delay_ms(int retries, double jitter) {
    const int n = std::max(0, retries);
    if (n < kFastAttempts)
        return n < 5 ? 1000 << n : kFastCapMs;
    return kSlowMinMs + static_cast<int>((kSlowMaxMs - kSlowMinMs) * std::clamp(jitter, 0.0, 1.0));
}

/// The HTTP status a server refused the handshake with, or 0 when `error` says
/// something else. QWebSocket reports the status in its error text and nowhere
/// else. Its texts are never translated here: the app ships no Qt catalogues.
inline int handshake_refusal_status(const QString& error) {
    static const QRegularExpression rx(QStringLiteral("Unhandled http status code: (\\d{3})"));
    const QRegularExpressionMatch m = rx.match(error);
    if (m.hasMatch())
        return m.captured(1).toInt();
    if (error.contains(QLatin1String("WWW-Authenticate")) || error.contains(QLatin1String("requires authentication")))
        return 401;
    if (error.contains(QLatin1String("Unknown error condition encountered"))) // Qt's words for a plain 400
        return 400;
    return 0;
}

/// A refusal the same request will keep getting (wrong or expired credentials, no
/// such stream). "Too slow", "too early" and "too many" pass with time, and so do
/// redirects and server errors.
inline bool is_permanent_refusal(int http_status) {
    return http_status >= 400 && http_status < 500 && http_status != 408 && http_status != 425 && http_status != 429;
}

} // namespace fincept::ws_policy
