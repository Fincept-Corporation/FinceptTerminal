#pragma once
// ModelListParse — a provider's "list models" answer turned into the list the
// model picker shows. Pure (Qt Core only, no logging, no network), so it runs on
// a worker thread for LlmService::fetch_models() — OpenRouter's list alone is over
// 1 MB — and tests/tst_model_list_parse.cpp covers each provider's payload shape.

#include "services/llm/ModelFacts.h"

#include <QByteArray>
#include <QHash>
#include <QString>
#include <QStringList>

namespace fincept::ai_chat {

struct ParsedModelList {
    /// Model ids, sorted case-insensitively. Gemini: only models that support
    /// generateContent, "models/" prefix removed. Entries without an id are skipped.
    QStringList models;
    /// What the entries state about their models besides the name; models without any of it
    /// are left out.
    QHash<QString, ModelFacts> facts;
    /// False when the body is not a JSON object (models is then empty).
    bool parsed = false;
};

/// Parse and shape the answer of the models endpoint of `provider`
/// (case-insensitive): Gemini / Google {"models":[{name, supportedGenerationMethods}]},
/// Ollama {"models":[{name}]}, Fincept {"data":{"models":[…]}} or {"data":[…]}
/// (falls back to the known MiniMax models), everything else OpenAI-compatible
/// {"data":[{id}]} (OpenAI, Anthropic, OpenRouter, Groq, DeepSeek, xAI, Kimi, …).
/// Pure; any thread.
ParsedModelList parse_model_list(const QString& provider, const QByteArray& body);

/// Only the facts, from a model list or from the answer about a single model (Anthropic's
/// /v1/models/{id}). Pure; any thread.
QHash<QString, ModelFacts> parse_model_facts(const QString& provider, const QByteArray& body);

/// Context length, in tokens, that Ollama runs `model` with, from its /api/ps answer
/// ({"models":[{"name":"llama3.2:latest","context_length":4096}]}). 0 when the model is not
/// loaded or the server does not say. Pure; any thread.
int parse_ollama_context(const QByteArray& body, const QString& model);

} // namespace fincept::ai_chat
