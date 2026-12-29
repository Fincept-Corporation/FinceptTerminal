#pragma once
// ProviderCatalog — everything the terminal knows about the model providers a user can connect:
// names, addresses, how a key is sent and where one is made, starter models, colours. One table
// (ProviderCatalog.cpp), read by the chat, the settings page, the arena and the agents: a new
// provider is one row there. The agents' own facts are in finagent_core (models_registry.py).
//
// A provider that is not in the table is one the user set up: any server that speaks the OpenAI
// chat format, under a name of their own, with an address and, if the server asks for one, a key.
//
// Pure (Qt Core only); covered by tests/tst_provider_catalog.cpp.

#include <QByteArray>
#include <QString>
#include <QStringList>

#include <utility>

namespace fincept::ai_chat {

class ProviderCatalog {
  public:
    static const QStringList& known_providers();
    /// Hard block for retired/forbidden providers (currently AtlasCloud). Returns
    /// true for the blocked provider id AND for any base_url pointing at its host,
    /// so it can't be reached even by manually pointing an OpenAI-compatible
    /// provider at the endpoint. Enforced at every request chokepoint in LlmService.
    static bool is_blocked(const QString& provider, const QString& base_url = {});
    /// An agent harness answering terminal AI: provider "harness:<id>" (see
    /// ModelRouter). Never in known_providers() — that list feeds the API-key
    /// settings and the Python key map; a harness has no key here.
    static bool is_harness(const QString& provider);
    /// "claude" for "harness:claude"; empty otherwise.
    static QString harness_id(const QString& provider);
    static QString display_name(const QString& provider_id);
    static QStringList fallback_models(const QString& provider);
    static QString default_base_url(const QString& provider);
    /// False for servers on the user's own computer, for one the user set up (it may ask for a key
    /// or not), for Fincept and for harnesses.
    static bool requires_api_key(const QString& provider);
    /// A model server on the user's own computer or network (Ollama, LM Studio, vLLM, llama.cpp).
    static bool is_local(const QString& provider);
    /// Not in the table: set up by the user, under their own name.
    static bool is_custom(const QString& provider);
    /// The id a provider the user names is stored under ("My Server" -> "my-server"); empty when
    /// nothing is left of the name, or when it is taken by the terminal.
    static QString custom_id(const QString& name);
    /// The page where a key is made; empty when there is none to make.
    static QString key_page(const QString& provider);
    /// The address of the provider's separate platform in China, whose keys work only there.
    static QString china_base_url(const QString& provider);
    /// The variable the provider's own tools read its key from ("GROQ_API_KEY").
    static QString key_variable(const QString& provider);
    /// The header a request carries the key in; an empty name when there is no key.
    static std::pair<QByteArray, QByteArray> auth_header(const QString& provider, const QString& api_key);
    static bool is_openai_compatible(const QString& provider); // everything except anthropic/gemini/fincept/harness:*
    /// Brand color used for arena agent identity (hex, e.g. "#10A37F"). A fixed
    /// identity colour for the dark theme — draw it through ui::colors::legible().
    static QString brand_color(const QString& provider);
    /// Where a chat request goes: `base_url` when the user set one, else the provider's own address.
    /// A missing version ("http://localhost:1234") is filled in, a whole endpoint is taken as it is.
    /// Empty for fincept (the CALLER composes it, it needs AppConfig) and when an address is needed
    /// but none is set.
    static QString chat_endpoint(const QString& provider, const QString& base_url, const QString& model);
    /// Where the provider's models are listed; empty when it has no such list.
    static QString models_endpoint(const QString& provider, const QString& base_url);
    /// The address as an OpenAI SDK takes it (it adds "/chat/completions" itself), for the Python
    /// agents. Ollama's class takes the server's root. Anthropic and Gemini: `base_url` as it is.
    static QString sdk_base_url(const QString& provider, const QString& base_url);
    /// An Ollama server's root: its own API sits beside the OpenAI-compatible one ("…/v1").
    static QString ollama_root(const QString& base_url);
};

} // namespace fincept::ai_chat
