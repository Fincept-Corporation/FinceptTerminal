#pragma once
// ModelCatalog — what a model can take in and how long a reply it can write, and the limits to
// use with a request. Pure (Qt Core only); covered by tests/tst_model_catalog.cpp.
//
// • The output cap is the maximum number of OUTPUT tokens (thinking included) the API accepts
//   in `max_tokens` / `max_completion_tokens` / `maxOutputTokens`. The context window is what
//   the model can take in.
// • Facts come from the provider's own model list when that has been read (learn: the settings
//   page's Fetch, and one lookup before the first request to an unknown Claude model). The
//   table in ModelCatalog.cpp only covers the models it names. Anything else is UNKNOWN (0),
//   never a guess: a guessed cap used to cut replies short and to override a higher limit the
//   user had set.

#include "services/llm/ModelFacts.h"

#include <QHash>
#include <QJsonObject>
#include <QString>

#include <optional>

namespace fincept::ai_chat {

class ModelCatalog {
  public:
    /// Hard ceiling the Fincept API validates on /research/llm, /research/llm/async
    /// (and visual-analysis): anything above is a 422 "max_tokens must be between
    /// 1 and 8192" — which failed every Fincept chat for that user.
    static constexpr int kFinceptMaxOutputTokens = 8192;

    /// Longest reply (provider, model) can write, in tokens; 0 = not known. The provider name
    /// and the model id are matched without regard to case; a dated id ("claude-haiku-4-5-20251001",
    /// "gpt-4o-2024-08-06") finds the entry of its undated name.
    static int output_cap(const QString& provider, const QString& model);

    /// Tokens (provider, model) can take in with one request; 0 = not known. Matched like
    /// output_cap().
    static int context_window(const QString& provider, const QString& model);

    /// Whether pictures / PDF files can be sent to the model as they are.
    static ModelFacts::Reads reads_images(const QString& provider, const QString& model);
    static ModelFacts::Reads reads_pdfs(const QString& provider, const QString& model);

    /// How many characters of attached text (files, tables, a screen's read-out) one message may
    /// carry: about a third of what the model can take in, so that the chat, the tools and the
    /// reply have room too.
    static qsizetype attached_text_limit(const QString& provider, const QString& model);

    /// Facts read from the provider's own model list (by model id). They win over the table.
    /// Any thread.
    static void learn(const QString& provider, const QHash<QString, ModelFacts>& facts);

    /// The output limit to send with one request; 0 = send none, so that the provider's own
    /// default for the model applies.
    ///
    /// The user's number wins, lowered only to a cap that is KNOWN (more would be refused).
    /// Without one, a limit is sent only where the API requires it (Anthropic, Fincept) or
    /// where its default is known to be too short. `streamed`: the reply arrives as it is
    /// written; one that arrives in one piece has to be finished before the request times out.
    static int reply_limit(const QString& provider, const QString& model, int user_limit, bool streamed);

    /// Put that limit into an OpenAI-shaped request body, in the field the endpoint reads. Every
    /// such body goes through here. Set body["stream"] first: it decides `streamed`.
    ///
    /// OpenAI, Azure and xAI take `max_completion_tokens`; their reasoning models refuse the older
    /// `max_tokens` with a 400, behind a gateway that passes parameters on unchanged as well.
    /// Everyone else reads `max_tokens`.
    static void set_openai_limit(QJsonObject& body, const QString& provider, const QString& model, int user_limit);

    /// OpenAI's own chat models, whoever offers them: gpt-*, chatgpt-*, o1 / o3 / o4.
    static bool is_openai_family(const QString& model);
    /// Those of them that always reason (o-series, gpt-5 and later), with or without a gateway's
    /// vendor prefix ("openai/gpt-6.2-sol").
    static bool is_openai_reasoning(const QString& model);

    /// What Settings stores as the temperature while nobody has touched it.
    static constexpr double kUntouchedTemperature = 0.7;
    /// Whether the model takes a temperature; nothing when that is not known, or when its provider advises to
    /// leave the default alone. The agents have the same rules (finagent_core/model_facts.py); both are tested
    /// with finagent_core/tests/temperature_cases.json.
    static std::optional<bool> takes_temperature(const QString& provider, const QString& model);
    /// The temperature to send with a request, or none. Never one the model refuses or ignores; without knowing,
    /// only one the user has chosen. Never more than the provider's scale has: it ends at 1 for Claude and a
    /// few others, at 2 for most (tests/temperature_scale_cases.json).
    static std::optional<double> temperature_to_send(const QString& provider, const QString& model, double wanted);

  private:
    static ModelFacts facts(const QString& provider_key, const QString& model);
};

} // namespace fincept::ai_chat
