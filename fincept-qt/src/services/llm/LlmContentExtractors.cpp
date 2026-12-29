// LlmContentExtractors.cpp — pure JSON walkers for provider response shapes.

#include "services/llm/LlmContentExtractors.h"

#include <QJsonDocument>
#include <QJsonValue>
#include <QRegularExpression>
#include <QVector>

namespace fincept::ai_chat {

// Shared by the blocking (eventloop_request), streaming (do_streaming_request) and model-list
// paths and by the arena, so all of them show the provider's real reason rather than Qt's
// generic transport string.
QString parse_server_error_message(const QByteArray& body) {
    const QJsonDocument doc = QJsonDocument::fromJson(body);
    // Google's OpenAI-compatible API wraps the error in a list.
    const QJsonObject ej = doc.isArray() ? doc.array().first().toObject() : doc.object();

    // Mistral, NVIDIA and FastAPI servers (vLLM): {"detail": "…"} or {"detail": [{"loc": […], "msg": "…"}]}.
    const auto detail_text = [](const QJsonValue& detail) {
        if (detail.isString())
            return detail.toString();
        QStringList parts;
        for (const QJsonValue& v : detail.toArray()) {
            const QJsonObject one = v.toObject();
            const QString said = one.value(QLatin1String("msg")).toString();
            const QString field = one.value(QLatin1String("loc")).toArray().last().toString();
            if (!said.isEmpty())
                parts << (field.isEmpty() ? said : field + QStringLiteral(": ") + said);
        }
        return parts.join(QStringLiteral("; "));
    };

    // Top-level {"message": ...} (Cerebras, Novita, SiliconFlow; Mistral puts its details in there).
    const QJsonValue message = ej.value(QLatin1String("message"));
    QString server_msg =
        message.isObject() ? detail_text(message.toObject().value(QLatin1String("detail"))) : message.toString();

    // Nested {"error": {"message": ..., "metadata": {"raw": ...}}}: OpenAI and most that follow it.
    const QJsonValue error = ej.value(QLatin1String("error"));
    if (server_msg.isEmpty() && error.isObject()) {
        const QJsonObject eo = error.toObject();
        server_msg = eo.value(QLatin1String("message")).toString();
        // OpenRouter surfaces upstream errors in metadata.raw.
        const QJsonObject md = eo.value(QLatin1String("metadata")).toObject();
        const QString raw = md.value(QLatin1String("raw")).toString();
        if (!raw.isEmpty())
            server_msg += " (upstream " + md.value(QLatin1String("provider_name")).toString() + ": " + raw + ")";
    }
    // Some gateways return {"error": "<string>"} — surface it verbatim.
    if (server_msg.isEmpty())
        server_msg = error.toString();
    if (server_msg.isEmpty())
        server_msg = detail_text(ej.value(QLatin1String("detail")));
    return server_msg;
}

QString extract_openai_message_text(const QJsonObject& msg, bool reply_is_whole) {
    // Plain string content — the standard shape
    QJsonValue cv = msg["content"];
    if (cv.isString()) {
        QString s = cv.toString();
        if (!s.isEmpty())
            return s;
    } else if (cv.isArray()) {
        // Some providers (GPT-4o vision, OpenRouter multimodal echoes) return
        // content as an array of {type, text} parts. Concatenate all text parts.
        QString joined;
        for (const auto& pv : cv.toArray()) {
            QJsonObject p = pv.toObject();
            QString type = p["type"].toString();
            if (type == "text" || type == "output_text")
                joined += p["text"].toString();
        }
        if (!joined.isEmpty())
            return joined;
    }

    // Some reasoning models (kimi, deepseek, some grok variants) finish with an empty
    // `content` and everything in `reasoning_content`. Not for a reply cut off while it
    // was still thinking: that text is no answer, and the caller says what happened.
    QString rc = msg["reasoning_content"].toString();
    if (reply_is_whole && !rc.isEmpty())
        return rc;

    // Some OpenAI-compatible providers (newer OpenAI, Groq) emit a `refusal`
    // field instead of content when the model declines. Surfacing it is better
    // than returning blank.
    QString refusal = msg["refusal"].toString();
    if (!refusal.isEmpty())
        return refusal;

    return {};
}

QString extract_anthropic_content_text(const QJsonArray& content, bool reply_is_whole) {
    QString text;
    QString thinking_fallback;
    for (const auto& bv : content) {
        QJsonObject b = bv.toObject();
        const QString type = b["type"].toString();
        if (type == "text") {
            text += b["text"].toString();
        } else if (type == "thinking" && thinking_fallback.isEmpty()) {
            thinking_fallback = b["thinking"].toString();
        }
    }
    if (!text.isEmpty() || !reply_is_whole)
        return text;
    return thinking_fallback;
}

QString extract_gemini_parts_text(const QJsonArray& parts, bool reply_is_whole) {
    QString text;
    QString thought_fallback;
    for (const auto& pv : parts) {
        QJsonObject p = pv.toObject();
        if (p.contains("functionCall"))
            continue;
        QString t = p["text"].toString();
        if (t.isEmpty())
            continue;
        if (p["thought"].toBool()) {
            if (thought_fallback.isEmpty())
                thought_fallback = t;
        } else {
            text += t;
        }
    }
    if (!text.isEmpty() || !reply_is_whole)
        return text;
    return thought_fallback;
}

// ── <think> reasoning stripping ────────────────────────────────────────────
// Reasoning models (MiniMax M2.7, DeepSeek-R1, …) embed chain-of-thought in
// <think>…</think> blocks inside the visible content. Strip those so the chat
// bubble only shows the answer. Streaming uses a stateful filter inline in
// do_streaming_request; this helper is for non-streamed bodies (tool-loop
// final synthesis, Gemini/Fincept fallback).
QString strip_think_blocks(QString content) {
    static const QRegularExpression rx(QStringLiteral("<\\s*think\\s*>[\\s\\S]*?<\\s*/\\s*think\\s*>"),
                                       QRegularExpression::CaseInsensitiveOption);
    content.remove(rx);
    // Drop a dangling unmatched <think>…(no closing) — emit nothing past it.
    static const QRegularExpression rx_open(QStringLiteral("<\\s*think\\s*>[\\s\\S]*$"),
                                            QRegularExpression::CaseInsensitiveOption);
    content.remove(rx_open);
    return content.trimmed();
}

// ── Text/XML tool-call recovery ────────────────────────────────────────────

namespace {

// Every brace-balanced top-level JSON object inside `s`, in order.
//
// A single <tool_call> block is NOT reliably one JSON object. MiniMax batches
// several calls into one block, newline-separated:
//
//   <tool_call>{"name":"tool_list","arguments":{...}}
//   {"name":"tool_list","arguments":{...}} </tool_call>
//
// Handing that whole span to QJsonDocument::fromJson fails (two concatenated
// objects aren't a document), which used to yield ZERO extracted calls and let
// the raw markup fall through into the chat bubble as if it were the answer.
// Scanning for balanced spans instead also covers a JSON-array body — the outer
// `[` is simply skipped and each element is picked up on its own.
//
// String-aware: braces inside quoted values (and escaped quotes) don't count.
QVector<QJsonObject> scan_json_objects(const QString& s) {
    QVector<QJsonObject> out;
    int depth = 0;
    qsizetype start = -1;
    bool in_str = false;
    bool esc = false;
    for (qsizetype i = 0; i < s.size(); ++i) {
        const QChar c = s[i];
        if (in_str) {
            if (esc)
                esc = false;
            else if (c == QLatin1Char('\\'))
                esc = true;
            else if (c == QLatin1Char('"'))
                in_str = false;
            continue;
        }
        if (c == QLatin1Char('"')) {
            in_str = true;
        } else if (c == QLatin1Char('{')) {
            if (depth == 0)
                start = i;
            ++depth;
        } else if (c == QLatin1Char('}') && depth > 0) {
            if (--depth == 0 && start >= 0) {
                const auto doc = QJsonDocument::fromJson(s.mid(start, i - start + 1).toUtf8());
                if (doc.isObject())
                    out.append(doc.object());
                start = -1;
            }
        }
    }
    return out;
}

// Pull {name, arguments} out of a JSON object emitted inside tool markup.
// `arguments` is accepted both as an object and as a JSON-encoded string —
// models disagree on which, and both appear in the wild from the same model.
bool parse_tool_call_object(const QJsonObject& obj, TextToolCall& out) {
    QString name = obj["name"].toString();
    if (name.isEmpty())
        name = obj["function"].toString();
    if (name.isEmpty())
        return false;
    out = {name, obj["arguments"].toObject()};
    const QString text = obj["arguments"].toString().trimmed();
    if (!text.isEmpty()) {
        const QJsonDocument doc = QJsonDocument::fromJson(text.toUtf8());
        out.args = doc.object();
        out.args_broken = !doc.isObject();
    }
    return true;
}

} // namespace

bool has_text_tool_markup(const QString& content) {
    static const QRegularExpression rx(QStringLiteral("<\\s*/?\\s*(?:\\w+\\s*:\\s*)?tool_call\\b"
                                                      "|<\\s*invoke\\s+name="
                                                      "|```\\s*tool_call\\b"),
                                       QRegularExpression::CaseInsensitiveOption);
    return rx.match(content).hasMatch();
}

std::vector<TextToolCall> extract_text_tool_calls(const QString& content, QStringList* raw_blocks, bool every_pattern) {
    std::vector<TextToolCall> calls;

    // --- Pattern 1: <tool_call> … </tool_call>, optionally namespaced ---
    // The body is scanned for balanced JSON objects rather than parsed whole, so
    // a block carrying several calls yields several calls.
    {
        static const QRegularExpression rx("<\\s*(?:\\w+\\s*:\\s*)?tool_call\\s*>([\\s\\S]*?)<\\s*/\\s*"
                                           "(?:\\w+\\s*:\\s*)?tool_call\\s*>",
                                           QRegularExpression::CaseInsensitiveOption |
                                               QRegularExpression::DotMatchesEverythingOption);
        auto it = rx.globalMatch(content);
        bool any_block = false;
        while (it.hasNext()) {
            auto m = it.next();
            any_block = true;
            for (const QJsonObject& obj : scan_json_objects(m.captured(1))) {
                TextToolCall tc;
                if (parse_tool_call_object(obj, tc))
                    calls.push_back(tc);
            }
        }

        // Unterminated block — the model opened <tool_call> and ran out of
        // tokens (or just omitted the close). Scan the tail rather than lose
        // the call and print the markup at the user.
        if (!any_block) {
            static const QRegularExpression rx_open("<\\s*(?:\\w+\\s*:\\s*)?tool_call\\s*>",
                                                    QRegularExpression::CaseInsensitiveOption);
            const auto om = rx_open.match(content);
            if (om.hasMatch()) {
                for (const QJsonObject& obj : scan_json_objects(content.mid(om.capturedEnd()))) {
                    TextToolCall tc;
                    if (parse_tool_call_object(obj, tc))
                        calls.push_back(tc);
                }
            }
        }
    }

    // --- Pattern 2: <invoke name="…"> with <parameter> children or JSON body ---
    if (every_pattern || calls.empty()) {
        static const QRegularExpression rx_invoke("<invoke\\s+name=\"([^\"]+)\"[^>]*>([\\s\\S]*?)</invoke>",
                                                  QRegularExpression::MultilineOption |
                                                      QRegularExpression::DotMatchesEverythingOption);
        static const QRegularExpression rx_param("<parameter\\s+name=\"([^\"]+)\"[^>]*>([\\s\\S]*?)</parameter>",
                                                 QRegularExpression::MultilineOption |
                                                     QRegularExpression::DotMatchesEverythingOption);
        auto it = rx_invoke.globalMatch(content);
        while (it.hasNext()) {
            auto m = it.next();
            QString name = m.captured(1);
            QString body = m.captured(2).trimmed();
            QJsonObject args;

            auto pit = rx_param.globalMatch(body);
            bool has_params = false;
            while (pit.hasNext()) {
                auto pm = pit.next();
                const QString pname = pm.captured(1);
                const QString pval = pm.captured(2).trimmed();
                has_params = true;
                // Parse as JSON so arrays/objects survive; fall back to the literal.
                auto pdoc = QJsonDocument::fromJson(pval.toUtf8());
                if (pdoc.isArray())
                    args[pname] = pdoc.array();
                else if (pdoc.isObject())
                    args[pname] = pdoc.object();
                else
                    args[pname] = pval;
            }

            if (!has_params && !body.isEmpty()) {
                auto jdoc = QJsonDocument::fromJson(body.toUtf8());
                if (jdoc.isObject())
                    args = jdoc.object();
            }

            if (!name.isEmpty())
                calls.push_back({name, args});
        }
    }

    // --- Pattern 3: [ns:]tool_call … /[ns:]tool_call ---
    if (every_pattern || calls.empty()) {
        static const QRegularExpression rx("(?:\\w+:)?tool_call\\s+([\\s\\S]*?)\\s*/(?:\\w+:)?tool_call",
                                           QRegularExpression::MultilineOption);
        auto it = rx.globalMatch(content);
        while (it.hasNext()) {
            auto m = it.next();
            const QString body = m.captured(1).trimmed();
            bool got = false;
            for (const QJsonObject& obj : scan_json_objects(body)) {
                TextToolCall tc;
                if (parse_tool_call_object(obj, tc)) {
                    calls.push_back(tc);
                    got = true;
                }
            }
            if (got)
                continue;
            // Not JSON — an unnamed raw command (SQL, …). Hand it back so the
            // caller can say that it named no tool.
            if (raw_blocks && !body.isEmpty())
                raw_blocks->append(body);
        }
    }

    // --- Pattern 4: ```tool_call fenced JSON ---
    if (every_pattern || calls.empty()) {
        static const QRegularExpression rx("```tool_call\\s*\\n([\\s\\S]*?)\\n\\s*```",
                                           QRegularExpression::MultilineOption);
        auto it = rx.globalMatch(content);
        while (it.hasNext()) {
            auto m = it.next();
            for (const QJsonObject& obj : scan_json_objects(m.captured(1))) {
                TextToolCall tc;
                if (parse_tool_call_object(obj, tc))
                    calls.push_back(tc);
            }
        }
    }

    return calls;
}

bool looks_like_unfinished_intent(const QString& content) {
    const QString text = content.trimmed();
    if (text.isEmpty() || text.size() > 420)
        return false;
    // A question to the user is a real end of turn (a missing symbol, a choice to make).
    if (text.contains(QLatin1Char('?')))
        return false;
    // A reply that already carries a result is an answer, however it is phrased.
    if (text.contains(QLatin1Char('|')) || text.contains(QStringLiteral("\n- ")) ||
        text.contains(QStringLiteral("\n* ")) || text.contains(QStringLiteral("\n1. ")))
        return false;
    int digits = 0;
    for (const QChar c : text)
        if (c.isDigit())
            ++digits;
    if (digits > 12)
        return false;

    // "I'll …", "Let me …", "I'm going to …", "Now I will …", "Searching for …" —
    // the model narrating its next step instead of taking it. (\x{2019} = typographic apostrophe.)
    static const QRegularExpression rx_intent(
        QStringLiteral("^(?:(?:ok(?:ay)?|sure|alright|right|got it|great|first|next|now|then|so)[,.!:]?\\s+)*"
                       "(?:i\\s*['\\x{2019}]?\\s*ll\\b|i\\s+will\\b|i\\s+am\\s+going\\s+to\\b|"
                       "i\\s*['\\x{2019}]\\s*m\\s+going\\s+to\\b|i\\s+need\\s+to\\b|i\\s+should\\b|"
                       "i\\s+can\\s+(?:look|check|search|fetch|pull|run|get|find)\\b|"
                       "let\\s+me\\b|let\\s*['\\x{2019}]\\s*s\\b|allow\\s+me\\b|one\\s+moment\\b|hold\\s+on\\b|"
                       "(?:searching|looking|checking|fetching|pulling|running|retrieving|gathering|loading|trying|"
                       "querying|opening|reading|calling|working)\\b)"),
        QRegularExpression::CaseInsensitiveOption);

    if (rx_intent.match(text).hasMatch())
        return true;

    // "… failed. I'll try a different script." — the intent is the LAST sentence.
    static const QRegularExpression rx_split(QStringLiteral("(?<=[.!:;])\\s+|\\n+"));
    const QStringList sentences = text.split(rx_split, Qt::SkipEmptyParts);
    if (sentences.size() > 1 && rx_intent.match(sentences.last().trimmed()).hasMatch())
        return true;

    // A reply that just trails off: "Here is what I found:" / "Looking into it…"
    return text.endsWith(QLatin1Char(':')) || text.endsWith(QStringLiteral("...")) || text.endsWith(QChar(0x2026));
}

} // namespace fincept::ai_chat
