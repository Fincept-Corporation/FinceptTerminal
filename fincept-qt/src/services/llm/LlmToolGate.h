#pragma once
// LlmToolGate.h — which tool calls of a reply one request may run.
//
// Offering a tool and running it are separate steps, and a reply can name any tool: in a
// structured call, or in markup it only repeats from a pasted article or a page a script
// fetched. So every call is checked here, right before it runs, against the catalogue its
// own request was offered. Pure (Qt Core only); covered by tests/tst_llm_tool_gate.cpp.

#include "mcp/McpTypes.h"
#include "services/llm/LlmContentExtractors.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QRegularExpression>
#include <QString>
#include <QStringList>

#include <algorithm>
#include <utility>
#include <vector>

namespace fincept::ai_chat {

/// Whether a provider refused a request because it offers tools: many open models, and local servers
/// started without the option for it, take none. `error` is "HTTP <status>: <the provider's reason>".
inline bool says_no_tools(const QString& error) {
    static const QRegularExpression refused(QStringLiteral("^HTTP [45]\\d\\d: "));
    static const QRegularExpression about_tools(
        QStringLiteral("\\btools?\\b|tool[ _-](?:use|call|choice)|function[ _-]?call"),
        QRegularExpression::CaseInsensitiveOption);
    // "does not support tools" (Ollama), "No endpoints found that support tool use" (OpenRouter), "tools
    // param requires --jinja flag" (llama.cpp), "\"auto\" tool choice requires --enable-auto-tool-choice" (vLLM)
    static const QRegularExpression not_taken(
        QStringLiteral("not support|n't support|unsupported|not supported|no endpoints found|requires --|"
                       "not (?:available|enabled|allowed)"),
        QRegularExpression::CaseInsensitiveOption);
    return refused.match(error).hasMatch() && about_tools.match(error).hasMatch() && not_taken.match(error).hasMatch();
}

/// What the user is told about an answer given that way.
inline QString without_tools_notice() {
    return QCoreApplication::translate("LlmToolGate",
                                       "This model cannot use tools: it answered without looking at the terminal.");
}

/// What one request may run: its tools switch and the catalogue its filter selected.
struct ToolScope {
    bool enabled = false;
    std::vector<mcp::UnifiedTool> offered;
};

struct ToolGateVerdict {
    bool allowed = false;
    QString server_id; ///< the tool to run (when allowed)
    QString tool;
    QString refusal; ///< why it may not run, in words for the model
};

/// Decide one call. `called_name` is what the model wrote: "<server>__<tool>" (with '.' sent
/// as "-dot-", see McpProvider::encode_tool_name_for_wire) or, from models that drop the
/// prefix, the bare tool name. A name that is not in the catalogue is refused, never guessed.
inline ToolGateVerdict gate_tool_call(const ToolScope& scope, const QString& called_name) {
    ToolGateVerdict v;
    const QString called = called_name.trimmed();
    if (!scope.enabled) {
        v.refusal = QStringLiteral("Tools are switched off for this request, so '%1' was not run. "
                                   "Answer without tools.")
                        .arg(called);
        return v;
    }
    const auto names = [&called](const QString& name) {
        if (called == name)
            return true;
        QString wire = name;
        wire.replace(QLatin1Char('.'), QStringLiteral("-dot-"));
        return called == wire;
    };
    const auto allow = [&v](const mcp::UnifiedTool& t) {
        v.allowed = true;
        v.server_id = t.server_id;
        v.tool = t.name;
        return v;
    };

    const mcp::UnifiedTool* bare = nullptr;
    QStringList servers; // servers offering a tool with this bare name
    for (const mcp::UnifiedTool& t : scope.offered) {
        if (names(t.server_id + QStringLiteral("__") + t.name))
            return allow(t);
        if (!names(t.name))
            continue;
        if (!bare || (t.is_internal && !bare->is_internal))
            bare = &t;
        servers.append(t.server_id);
    }
    // The terminal's own tools win a bare name; an external one must be unambiguous.
    if (bare && (bare->is_internal || servers.size() == 1))
        return allow(*bare);
    if (bare) {
        v.refusal = QStringLiteral("'%1' exists on several servers (%2), so nothing was run. "
                                   "Call it with its full name: server__tool.")
                        .arg(called, servers.join(QStringLiteral(", ")));
        return v;
    }
    v.refusal = QStringLiteral("'%1' is not one of the tools available for this request, so nothing was run. "
                               "Do not retry this name; use only the tools you were given.")
                    .arg(called);
    return v;
}

/// Arguments of a structured call: a JSON object, or the text of one. No text means no
/// arguments. False when the text is not a complete object: the reply was cut off inside the
/// call, and running it with `{}` would do something the model did not ask for.
inline bool parse_tool_arguments(const QJsonValue& raw, QJsonObject& out) {
    out = {};
    if (raw.isObject()) {
        out = raw.toObject();
        return true;
    }
    if (raw.isUndefined() || raw.isNull())
        return true;
    if (!raw.isString())
        return false;
    const QByteArray text = raw.toString().trimmed().toUtf8();
    if (text.isEmpty() || text == "null")
        return true;
    const QJsonDocument doc = QJsonDocument::fromJson(text);
    if (!doc.isObject())
        return false;
    out = doc.object();
    return true;
}

/// For the model, when parse_tool_arguments() said no.
inline QString broken_arguments_refusal(const QString& called_name) {
    return QStringLiteral("The arguments of '%1' were not a complete JSON object, so nothing was run. "
                          "Send the call again with complete arguments.")
        .arg(called_name);
}

/// An assistant turn with tool calls, as it goes back into the transcript: a call whose
/// arguments are broken goes back without them, because a provider that parses them would
/// refuse the whole request.
inline QJsonObject repaired_tool_call_turn(QJsonObject message) {
    QJsonArray calls = message.value(QLatin1String("tool_calls")).toArray();
    bool changed = false;
    for (qsizetype i = 0; i < calls.size(); ++i) {
        QJsonObject call = calls.at(i).toObject();
        QJsonObject function = call.value(QLatin1String("function")).toObject();
        QJsonObject args;
        if (parse_tool_arguments(function.value(QLatin1String("arguments")), args))
            continue;
        function.insert(QLatin1String("arguments"), QStringLiteral("{}"));
        call.insert(QLatin1String("function"), function);
        calls.replace(i, call);
        changed = true;
    }
    if (changed)
        message.insert(QLatin1String("tool_calls"), calls);
    return message;
}

/// Tool-call markup found in text the model was GIVEN: the user's messages and what tools
/// returned. A reply that repeats one of those calls is quoting it, not asking for it.
class GivenToolMarkup {
  public:
    void note(const QString& text) {
        if (!text.contains(QLatin1String("tool_call"), Qt::CaseInsensitive) &&
            !text.contains(QLatin1String("invoke"), Qt::CaseInsensitive))
            return;
        for (TextToolCall& c : extract_text_tool_calls(text, &raw_blocks_, /*every_pattern=*/true))
            calls_.push_back(std::move(c));
    }

    /// Every string inside a tool's JSON payload, object keys included.
    void note(const QJsonValue& payload) {
        std::vector<QJsonValue> pending{payload};
        while (!pending.empty()) {
            const QJsonValue v = pending.back();
            pending.pop_back();
            if (v.isString()) {
                note(v.toString());
            } else if (v.isArray()) {
                for (const QJsonValue& item : v.toArray())
                    pending.push_back(item);
            } else if (v.isObject()) {
                const QJsonObject o = v.toObject();
                for (auto it = o.constBegin(); it != o.constEnd(); ++it) {
                    note(it.key());
                    pending.push_back(it.value());
                }
            }
        }
    }

    bool contains(const TextToolCall& call) const {
        return std::any_of(calls_.begin(), calls_.end(), [&call](const TextToolCall& c) {
            return c.name.trimmed() == call.name.trimmed() && c.args == call.args;
        });
    }
    bool contains_raw(const QString& block) const { return raw_blocks_.contains(block); }

    /// Remove the quoted entries from what was found in a reply.
    void drop_quoted(std::vector<TextToolCall>& calls, QStringList* raw_blocks = nullptr) const {
        calls.erase(std::remove_if(calls.begin(), calls.end(), [this](const TextToolCall& c) { return contains(c); }),
                    calls.end());
        if (raw_blocks)
            raw_blocks->removeIf([this](const QString& block) { return contains_raw(block); });
    }

  private:
    std::vector<TextToolCall> calls_;
    QStringList raw_blocks_; // blocks whose body names no tool
};

} // namespace fincept::ai_chat
