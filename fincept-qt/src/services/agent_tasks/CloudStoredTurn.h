#pragma once
// CloudStoredTurn.h — what the server's copy of a conversation says about a message this
// terminal sent, and whether that message may go out again. The server stores and charges a
// message when it takes it, and the request has no key by which it could recognise a repeat: a
// second send is a second turn. Header-only, Qt Core only: tests/tst_cloud_turn_resume.cpp.

#include "screens/chat_mode/ChatModeTypes.h"
#include "services/agent_tasks/CloudTurnPort.h"

#include <QDateTime>
#include <QJsonObject>
#include <QString>
#include <QVector>

#include <algorithm>

namespace fincept::agent_tasks {

struct CloudStoredTurn {
    int answer = -1;       ///< index of the assistant message that answers it; -1 = none yet
    bool arrived = false;  ///< the conversation holds the message: the server took it
    qint64 arrived_ms = 0; ///< when the server stored it (epoch ms); 0 = not readable
};

/// The newest message with the text `sent`, and the assistant message that answers it.
inline CloudStoredTurn find_stored_turn(const QVector<chat_mode::ChatMessage>& messages, const QString& sent) {
    CloudStoredTurn out;
    const QString needle = sent.trimmed();
    qsizetype user_idx = -1;
    for (qsizetype i = messages.size() - 1; i >= 0; --i) {
        if (messages.at(i).role == QLatin1String("user") && messages.at(i).content.trimmed() == needle) {
            user_idx = i;
            break;
        }
    }
    if (user_idx < 0)
        return out;
    out.arrived = true;
    if (const QDateTime at = chat_mode::chat_parse_time(messages.at(user_idx).created_at); at.isValid())
        out.arrived_ms = at.toMSecsSinceEpoch();
    for (qsizetype i = user_idx + 1; i < messages.size(); ++i) {
        const chat_mode::ChatMessage& m = messages.at(i);
        if (m.role != QLatin1String("assistant"))
            continue;
        // A trade decision recorded through the proposals route is its own message.
        if (m.metadata.contains(QStringLiteral("proposal_decision")))
            continue;
        out.answer = static_cast<int>(i);
        return out;
    }
    return out;
}

/// When the server's work on a stored message is over for certain (epoch ms). `looking_since_ms`:
/// when this terminal began to look; the stored time comes from the server's clock, and one that
/// runs ahead of ours must not stretch the wait.
inline qint64 cloud_turn_over_ms(const CloudStoredTurn& stored, qint64 looking_since_ms) {
    const qint64 taken = stored.arrived_ms > 0 ? std::min(stored.arrived_ms, looking_since_ms) : looking_since_ms;
    return taken + kCloudRecoveryDeadlineMs;
}

/// Whether a message without a stored answer may be sent: the server never got it, or can no
/// longer be working on it.
inline bool cloud_may_send(const CloudStoredTurn& stored, qint64 looking_since_ms, qint64 now_ms) {
    return !stored.arrived || now_ms > cloud_turn_over_ms(stored, looking_since_ms);
}

/// An error answer that is not the server's own: a gateway in front of it lost it or stopped
/// waiting (502, 504, Cloudflare's 520 to 524), and the server may have taken the message all the
/// same. Its own refusals carry an error code or its {"success": false, …} envelope.
inline bool cloud_gateway_answered(int http_status, const QString& code, const QJsonObject& body) {
    const bool gateway = http_status == 502 || http_status == 504 || (http_status >= 520 && http_status <= 524);
    return gateway && code.isEmpty() && !body.contains(QLatin1String("success"));
}

} // namespace fincept::agent_tasks
