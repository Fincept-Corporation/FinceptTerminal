#pragma once
// Multi-provider LLM client (OpenAI-compatible, Anthropic, Gemini, Fincept). Streams via SSE.

#include "core/result/Result.h"
#include "mcp/McpTypes.h"
#include "services/harness/HarnessTypes.h"
#include "services/llm/LlmCost.h"
#include "services/llm/LlmReplyEnd.h"
#include "storage/repositories/LlmProfileRepository.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QMutex>
#include <QNetworkAccessManager>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QWaitCondition>

#include <functional>
#include <optional>
#include <vector>

namespace fincept::ai_chat {

struct ModelChoice; // services/llm/ModelRouter.h

/// An agent harness answering terminal AI ("harness:claude"); see ModelRouter.
inline bool provider_is_harness(const QString& provider) {
    return provider.startsWith(QLatin1String("harness:"));
}

/// In-band sentinel prefixed onto a streamed chunk to mark it as chain-of-thought
/// ("thinking") rather than answer text. Reasoning models (DeepSeek-R1, GLM, Kimi,
/// MiniMax, …) stream `reasoning_content` (and Anthropic streams `thinking_delta`)
/// before the real answer. The AI Chat tab strips this prefix and routes the
/// remainder into a separate, collapsible Thinking section so it never mixes into
/// the answer bubble; the floating Quick-Chat bubble simply drops these chunks.
/// Uses STX (\x02) so it can't collide with model text — mirrors the existing
/// \x01 __TOOL_CALL_CLEAR__ sentinel style.
inline QString think_stream_prefix() {
    return QStringLiteral("\x02__THINK__");
}

/// In-band sentinel marking a chunk as tool-activity progress ("Finding tools · …")
/// rather than answer text. Same mechanism as think_stream_prefix (\x02) and the
/// \x01 __TOOL_CALL_CLEAR__ sentinel; \x03 so the three can't collide.
///
/// Tool progress used to be appended straight into the answer bubble, which mixed
/// plumbing into the reply and — because the label carried no arguments — rendered
/// six different `tool_describe` calls as six identical "• tool_describe" lines.
/// The AI Chat tab now routes these into their own collapsible Tools card.
inline QString tool_stream_prefix() {
    return QStringLiteral("\x03__TOOL__");
}

struct ConversationMessage {
    QString role; // system | user | assistant
    /// The text. A user's message may begin with the lines of its PDFs and pictures (ChatMedia.h).
    QString content;
    /// Characters of `content` that are the text of its PDFs. Set on the way to a model.
    qsizetype attached = 0;
};

struct LlmResponse {
    QString content;
    QString error;
    int prompt_tokens = 0;
    int completion_tokens = 0;
    int total_tokens = 0;
    bool success = false;
    /// Failure looks transient (upstream/model error, not a malformed request),
    /// so the caller may resubmit the identical prompt once.
    bool retryable = false;
    /// The request was stopped by cancel_active_request(). `content` then holds
    /// whatever had streamed so far (possibly empty).
    bool cancelled = false;
    /// chat_session_id the request was issued with (chat_streaming only). The
    /// finished_streaming() signal is global, so each consumer uses this to tell
    /// its own response from another consumer's (tab vs. floating Quick Chat).
    QString origin_session_id = {};

    // ── How the reply ended (LlmReplyEnd.h) ──
    /// A reply that is not whole (reply_is_partial) is still a success: show its text with
    /// reply_end_notice(ended, stop_reason, output_limit) under it.
    ReplyEnd ended = ReplyEnd::Unknown;
    QString stop_reason = {}; ///< the provider's own word for it
    int output_limit = 0;     ///< tokens per reply the request allowed; 0 = the model's own limit
    int history_dropped = 0;  ///< oldest messages of the chat that were not sent: it is too long
    /// Set when the model did not get the whole conversation, for the user.
    QString history_notice = {};

    // ── Route (ModelRouter) — who answered ──
    /// "harness:claude", "openai", "fincept": stored with the message.
    QString provider = {};
    /// The model that answered — for a harness, the one it reported.
    QString model = {};
    /// "Claude Code · sonnet · high", "OpenAI · gpt-5", "Fincept LLM".
    QString route_label = {};
    /// The feature's first choice was unavailable before any output and this
    /// answer comes from the next one: "Claude Code is rate limited — answered
    /// by Fincept LLM". Always shown to the user.
    QString fallback_notice = {};
    /// The first choice was unavailable and nothing answered ("ask" / "fail"
    /// setting): what happened, for the user.
    QString unavailable_notice = {};
    /// "ask": the label of the model that would answer instead, and the
    /// harness to leave out when the user accepts (ChatRoute::skip_harness).
    QString fallback_offer = {};
    QString unavailable_harness = {};
    /// "0 credits · billed to your Anthropic API key" (empty for Fincept LLM).
    QString billing_note = {};
    /// The model's server takes no tools, so it was asked without them (LlmService::answer).
    bool without_tools = false;
    /// Every request of the turn (each tool round is one), with what the provider said it used:
    /// prices depend on the length of the single prompt.
    QList<TokenUse> requests = {};
    /// Dollars: as a harness reported them, or `requests` at the provider's list price (LlmCost.h).
    /// < 0 = not known, or the answer cost none (Fincept's credits, a model on this computer).
    double cost_usd = -1.0;
    bool cost_partial = false; ///< a part of it is not known: `cost_usd` is the least it was

    // ── Harness attempt (internal: the fallback decision) ──
    harness::FailureKind harness_failure = harness::FailureKind::None;
    bool harness_output_started = false;
    bool harness_subscription = false;
};

/// Which feature asks (ModelRouter feature key) and route overrides.
struct ChatRoute {
    QString feature;      ///< ModelRouter feature key; empty = "ai_chat"
    QString context_id;   ///< explicit-choice scope (e.g. a workflow node id); usually empty
    QString skip_harness; ///< answer without this harness (the user accepted the fallback offer)
    /// Reasoning effort for this request: "low" | "medium" | "high" | "xhigh" | "max".
    /// Empty = the server default (medium). Applies to the Fincept model; high and above
    /// cost extra credits per model call (the server's price table decides how many).
    QString effort{};
};

/// (chunk_text, is_done) — invoked on a background thread.
using StreamCallback = std::function<void(const QString&, bool)>;

class LlmService : public QObject {
    Q_OBJECT
  public:
    static LlmService& instance();

    /// Blocking — call from a background thread (QtConcurrent::run). The model
    /// is chosen by ModelRouter for `route.feature` (default "ai_chat").
    LlmResponse chat(const QString& user_message, const std::vector<ConversationMessage>& history,
                     bool use_tools = true, const ChatRoute& route = {});

    /// Per-request tool scope. NoNavigation lets the floating bubble keep benign tools
    /// without yanking the user away. None drops tools entirely.
    enum class ToolPolicy { All, NoNavigation, None };

    /// The blocking call with that scope.
    LlmResponse chat(const QString& user_message, const std::vector<ConversationMessage>& history, ToolPolicy policy,
                     const ChatRoute& route);

    /// Spawns a background thread. on_chunk runs on that thread; finished_streaming() lands on UI thread.
    /// `chat_session_id` lets per-chat MCP tools (e.g. report_session_context) scope state to
    /// the originating conversation — omit for non-chat callers.
    void chat_streaming(const QString& user_message, const std::vector<ConversationMessage>& history,
                        StreamCallback on_chunk, ToolPolicy policy = ToolPolicy::All,
                        const QString& chat_session_id = {});

    /// Same, for a feature's route (ModelRouter): the first entry of the
    /// feature's chain answers; when it is a harness that is unavailable BEFORE
    /// any output, the next entry answers once (setting "When a harness is
    /// unavailable": fall back | ask | fail) and route_notice() says so.
    void chat_streaming(const QString& user_message, const std::vector<ConversationMessage>& history,
                        StreamCallback on_chunk, ToolPolicy policy, const QString& chat_session_id,
                        const ChatRoute& route);

    /// Back-compat: false→None, true→All. Prefer the enum overload.
    void chat_streaming(const QString& user_message, const std::vector<ConversationMessage>& history,
                        StreamCallback on_chunk, bool use_tools);

    /// Stop a request issued via chat_streaming() WITH a chat_session_id (streaming
    /// read, tool loop, blocking POST). Safe from any thread; a no-op when no such
    /// request is running or queued. The request finishes promptly with
    /// LlmResponse::cancelled = true; one still queued behind another session's
    /// request finishes cancelled without being sent. When `chat_session_id` is
    /// non-empty only the request issued with that id is cancelled; an empty id
    /// cancels whichever session request is running. Requests issued without a
    /// session id (the Quick Chat bubble, blocking chat()) run concurrently and are
    /// never cancelled from here — so the AI Chat tab's Stop can never kill them.
    /// Work already handed to a tool keeps running until the tool returns.
    void cancel_active_request(const QString& chat_session_id = {});

    /// Call after the user changes LLM settings.
    void reload_config();

    /// What answers AI Chat now (ModelRouter's first choice for "ai_chat"):
    /// "harness:claude" / "openai" / "fincept", and its model.
    QString active_provider() const;
    QString active_model() const;
    QString active_api_key() const;
    QString active_base_url() const;
    double active_temperature() const;
    int active_max_tokens() const;
    /// Longest reply, in tokens, that a request on this route can bring back: the limit it is
    /// sent with, else the model's own. 0 = not known (always for a harness).
    int reply_limit_for(const ModelChoice& choice);
    /// Tool-call rounds ceiling used by do_tool_loop. Clamped to [1, 200].
    int active_max_tool_rounds() const;
    bool tools_enabled() const;
    bool is_configured() const;

    /// context_type ∈ {ai_chat, agent, agent_default, team, team_default, team_coordinator}.
    /// context_id is the agent/team id; empty for type-level queries.
    ResolvedLlmProfile resolve_profile(const QString& context_type, const QString& context_id = {}) const;

    /// What answers an agent run that names no model: the default profile for agents, else the
    /// global default profile, else the active provider row, key and address included. Never a
    /// harness, and not always what AI Chat uses (active_provider()). Main thread only.
    ResolvedLlmProfile agent_model() const;

    /// JSON shape for embedding in AgentService payloads.
    static QJsonObject profile_to_json(const ResolvedLlmProfile& p);

    /// Async — emits models_fetched.
    void fetch_models(const QString& provider, const QString& api_key, const QString& base_url = {});
    /// Ask the model for one word, the way a chat would: only that proves address, key and model
    /// together (several providers list their models without a key). Async — emits connection_tested.
    void test_connection(const QString& provider, const QString& api_key, const QString& base_url,
                         const QString& model);

    LlmService(const LlmService&) = delete;
    LlmService& operator=(const LlmService&) = delete;

  signals:
    void finished_streaming(LlmResponse response);
    void config_changed();
    void models_fetched(const QString& provider, const QStringList& models, const QString& error);
    /// `error` is empty when the model answered.
    void connection_tested(const QString& provider, const QString& model, const QString& error);
    /// A streaming request's harness was unavailable before any output and the
    /// next model of the route answers instead (GUI thread). `notice` reads
    /// "Claude Code is rate limited — answered by Fincept LLM".
    void route_notice(const QString& origin_session_id, const QString& feature, const QString& notice);
    /// An AI request started, moved to another step, or ended (GUI thread). `running` is the
    /// number of requests in flight; `what` is the step in progress ("Opening equity_research
    /// AAPL"), empty while the model is thinking. The window header shows it, so it is always
    /// clear whether the AI is still working or has finished.
    void activity_changed(int running, const QString& what);
    /// The AI Chat tab's request life, for a second view of the same turn (the Quick Chat
    /// bubble follows a turn that operates the screens). Only requests with a chat session
    /// id. request_chunk carries the same chunks the caller's callback gets, in order.
    void request_started(const QString& chat_session_id, const QString& user_message);
    void request_chunk(const QString& chat_session_id, const QString& chunk);
    /// That request is about to open a screen / work its controls.
    void ui_operating(const QString& chat_session_id);

  public:
    /// Requests in flight / the current step (GUI thread).
    int active_requests() const { return activity_running_; }
    QString activity_text() const { return activity_text_; }
    /// Any thread: count a request in (+1) or out (-1), or name the step in progress (0).
    void note_activity(int delta, const QString& what);

  private:
    LlmService();
    int activity_running_ = 0;
    QString activity_text_;

    mutable QMutex mutex_;

    // ── Request concurrency ────────────────────────────────────────────────
    // Requests no longer serialise app-wide. Each one runs on a PRIVATE
    // LlmService instance that adopts a ConfigSnapshot taken under mutex_ when
    // the request starts (see adopt_config_snapshot), so the do_*_request /
    // tool-loop / Fincept helpers — which read provider_/api_key_/base_url_/
    // model_/system_prompt_ as plain members across the network call — only ever
    // see their own request's config. The singleton's members are written only
    // under mutex_ (ensure_config / reload_config) and read by requests only
    // through a snapshot.
    //
    // The one thing that stays exclusive is the SESSION LANE: requests issued
    // with a chat_session_id (the AI Chat tab — the only requests
    // cancel_active_request() targets). Cancellation is a process-wide
    // generation bump that reaches every thread with an armed CancelScope
    // (LlmRequestPolicy.h), so at most one armed request may run at a time for
    // Stop to hit exactly the caller's request. Requests without a session id
    // (Quick Chat bubble, blocking chat() from workflow/agent nodes) run unarmed
    // and concurrently with each other and with the session lane.
    // All guarded by mutex_.
    QWaitCondition session_lane_cv_;
    bool session_lane_busy_ = false;
    QString active_chat_session_;              // chat_session_id holding the lane
    QHash<QString, int> session_lane_waiters_; // queued session ids → count
    QSet<QString> session_lane_cancelled_;     // queued ids whose owner pressed Stop

    // Lazily reloaded; mutable so const accessors can call ensure_config().
    mutable QString provider_;
    mutable QString api_key_;
    mutable QString base_url_;
    mutable QString model_;
    mutable double temperature_ = 0.7;
    mutable int max_tokens_ = 4096;
    mutable int max_tool_rounds_ = 40;
    mutable QString system_prompt_;
    mutable bool default_system_prompt_ = false; ///< the built-in one: a request adds the user's home market
    mutable bool tools_enabled_ = true;
    mutable bool config_loaded_ = false;
    // Harness route (provider_ "harness:<id>"); per-request instances only.
    QString harness_effort_;
    QString route_feature_;
    bool harness_require_key_source_ = true;

    // Empty filter = full catalogue. Read in build_*_request under mutex_.
    mcp::ToolFilter tool_filter_;

    // Lives on main thread — fetch_models() runs the reply on the GUI event loop.
    // Don't move to a worker thread: QNAM's DNS/TLS resolvers expect a Qt-managed thread.
    QNetworkAccessManager* models_nam_ = nullptr;

    void ensure_config() const;

    /// The resolved config one request runs with (see "Request concurrency").
    struct ConfigSnapshot {
        QString provider;
        QString api_key;
        QString base_url;
        QString model;
        QString system_prompt;
        double temperature = 0.7;
        int max_tokens = 0;
        int max_tool_rounds = 40;
        bool tools_enabled = true;
        mcp::ToolFilter tool_filter;
        // Harness route
        QString harness_effort;
        QString feature;
        bool harness_require_key_source = true;
    };
    /// Copy of the current config. Caller holds mutex_ and has run ensure_config().
    ConfigSnapshot snapshot_config_locked() const;
    /// The config one entry of a feature's route runs with (any thread; may read
    /// the profile's key). Globals (temperature, system prompt, …) come from the
    /// current config; provider / model / key / endpoint from the choice.
    ConfigSnapshot snapshot_for(const ModelChoice& choice, const QString& feature);
    /// The route for `route.feature`, minus `route.skip_harness`.
    static QVector<ModelChoice> route_chain(const ChatRoute& route);
    /// Fill the route fields of `resp` (who answered, the notice, the billing note).
    static void stamp_route(LlmResponse& resp, const ModelChoice& choice, const ConfigSnapshot& cfg,
                            const QString& fallback_notice);
    /// Works out what the answer cost and enters it in the LlmCostLedger, under the running chat.
    static void enter_cost(LlmResponse& resp, const ModelChoice& choice, const ConfigSnapshot& cfg);
    /// A harness route: HarnessChatBackend::complete() with the chat's channels
    /// (text, thinking, tool cards) mapped onto `on_chunk` (may be empty).
    /// LlmHarnessBridge.cpp.
    LlmResponse do_harness_request(const QString& user_message, const std::vector<ConversationMessage>& history,
                                   const StreamCallback& on_chunk);
    /// Load `snap` into this (private, per-request) instance and mark it loaded so
    /// its ensure_config() never re-reads the database.
    void adopt_config_snapshot(const ConfigSnapshot& snap);

    QJsonObject build_openai_request(const QString& user_message, const std::vector<ConversationMessage>& history,
                                     bool stream, bool with_tools = true);
    QJsonObject build_anthropic_request(const QString& user_message, const std::vector<ConversationMessage>& history,
                                        bool stream);
    QJsonObject build_gemini_request(const QString& user_message, const std::vector<ConversationMessage>& history);

    // Provider-specific tool-array builders. Shared by the initial request
    // builders AND the multi-round tool loops so the tools advertised on
    // follow-up turns stay identical to the first turn (Anthropic/Gemini
    // previously dropped tools on the follow-up, so they could never chain a
    // second tool call). Honour the active ToolPolicy via apply_request_policy.
    QJsonArray build_anthropic_tools(); // [{name, description, input_schema}]
    QJsonArray build_gemini_tools();    // [{functionDeclarations:[...]}]

    /// Stamp the output-token cap onto an OpenAI-shaped request body using the
    /// field the target endpoint actually accepts.
    ///
    /// OpenAI/xAI native endpoints — and OpenAI-family models routed through a
    /// pass-through aggregator — require `max_completion_tokens`; the o-series
    /// and gpt-5 hard-reject `max_tokens` with a 400. EVERY OpenAI-shaped body
    /// must go through this, tool-loop follow-ups included: those used to send
    /// `max_tokens` unconditionally, so on a reasoning model the first turn
    /// succeeded and every follow-up 400'd — the model called a tool once and
    /// the answer never came back.
    ///
    /// Sends no field when nothing limits the reply (resolved_max_tokens() == 0). Set
    /// body["stream"] first: a streamed reply may be longer.
    void apply_openai_token_limit(QJsonObject& body) const;
    /// The same for a Gemini body (generationConfig.maxOutputTokens).
    void apply_gemini_token_limit(QJsonObject& body) const;
    /// Puts the temperature of Settings into a request body of any provider's shape, where the model takes one
    /// (ModelCatalog::temperature_to_send). For every body, the follow-ups of a tool loop included, and after
    /// the token limit.
    void apply_temperature(QJsonObject& body) const;

    QString get_endpoint_url() const;
    QMap<QString, QString> get_headers() const;

    /// The output limit to send (ModelCatalog::reply_limit); 0 = send none, the provider's
    /// own default applies. Called with mutex_ held.
    int resolved_max_tokens(bool streamed = false) const;

    /// Ask the provider how long a reply of this model may be, once per model and session,
    /// when the request must state a limit (Anthropic) and the model is not a known one.
    /// Request thread; a failure only means the limit stays unknown.
    void learn_output_cap() const;

    /// A chat with its PDFs and pictures turned into what this model takes.
    struct PreparedChat {
        QString user_message;
        std::vector<ConversationMessage> history;
        QString notice; ///< which of them could not be sent, for the user
    };
    /// Request thread. `model_label`: as the user knows the model.
    PreparedChat prepare_media(const QString& user_message, const std::vector<ConversationMessage>& history,
                               const QString& model_label) const;
    /// Ask Ollama once whether this model looks at pictures: one that does not may answer all the
    /// same, about a picture it never saw.
    void learn_ollama_vision() const;
    /// The conversation as this provider's request takes it: `messages` (OpenAI, with the
    /// instructions first; Anthropic, without) or `contents` (Gemini). The first request and
    /// every round of tools use this.
    QJsonArray messages_json(const QString& user_message, const std::vector<ConversationMessage>& history) const;

    /// What a request sends of a chat's history.
    struct HistoryToSend {
        std::vector<ConversationMessage> turns;
        int dropped = 0;        ///< oldest turns left out
        QString context_notice; ///< set when even without them a local model has no room, for the user
    };
    /// Drops the oldest turns that do not fit. Request thread.
    HistoryToSend history_to_send(const QString& user_message, const std::vector<ConversationMessage>& history) const;
    /// Tell the user, on the finished response, what the model did not get.
    static void note_history(LlmResponse& resp, const HistoryToSend& sent, const QString& media_notice);
    /// Tokens of context the local Ollama server runs this model with; 0 = unknown.
    int ollama_context_tokens() const;

    // Sync HTTP helpers (QNAM + QEventLoop) — call from background thread only.
    LlmResponse do_request(const QString& user_message, const std::vector<ConversationMessage>& history);
    LlmResponse do_streaming_request(const QString& user_message, const std::vector<ConversationMessage>& history,
                                     StreamCallback on_chunk);
    /// One attempt at an answer, in one piece when `on_chunk` is empty. A model that takes no tools
    /// is asked again without them: it can still answer from what it knows.
    LlmResponse answer(const QString& user_message, const std::vector<ConversationMessage>& history,
                       const StreamCallback& on_chunk);

    // Structured OpenAI-compatible follow-up rounds after the first round of
    // tool calls (executed by the caller). The full tool set is declared on
    // every round — the catalogue is the ten core tools plus any external
    // servers', so there is nothing to discover mid-turn.
    LlmResponse do_tool_loop(QJsonArray loop_messages, const QString& url, const QMap<QString, QString>& headers);

    /// Returns nullopt if the content had no text/XML tool calls.
    std::optional<LlmResponse> try_extract_and_execute_text_tool_calls(const QString& content,
                                                                       const QString& user_message, const QString& url,
                                                                       const QMap<QString, QString>& headers);

    static QMap<QString, QString> get_models_headers(const QString& provider, const QString& api_key);
    /// Root of an Ollama server (no "/v1", no trailing slash) from its configured base URL.
    static QString ollama_root(const QString& base_url);
    static QStringList parse_models_response(const QString& provider, const QByteArray& body);

    /// One parsed SSE delta. `is_reasoning` is true for chain-of-thought text
    /// (OpenAI-compat `reasoning_content`, Anthropic `thinking_delta`) so the
    /// streaming loop can route it to the Thinking channel instead of the answer.
    struct SseDelta {
        QString text;
        bool is_reasoning = false;
    };
    static SseDelta parse_sse_chunk(const QString& data, const QString& provider);

    static void parse_usage(LlmResponse& resp, const QJsonObject& rj, const QString& provider);

    /// Blocks the calling thread via QEventLoop.
    struct HttpResult {
        bool success = false;
        int status = 0;
        QByteArray body;
        QString error;
        bool cancelled = false; // aborted by cancel_active_request()
        bool given_up = false;  // sent, and left (timeout, cancel) before the reply was here: it may be billed
        int retry_after_s = 0;  // Retry-After header (seconds), 0 when absent
        bool session_expired = false; // non-2xx carrying `X-Session-Expired: true` (Fincept API)
    };

    /// The Fincept key and X-Session-Token as of AuthManager's (GUI) thread.
    /// Requests run on worker threads, where reading AuthManager::session()
    /// races the GUI thread clearing it (handle_unauthorized, logout); this copy
    /// is written only on that thread and read under its own lock (LlmService.cpp).
    struct FinceptCredentials {
        QString api_key;
        QString session_token;
    };
    static FinceptCredentials fincept_credentials();

    /// A Fincept API request (never a third-party provider) was refused with
    /// 401/403: report it (report_fincept_refusal, LlmErrors.h), stop sending a
    /// session token the server says is dead, and return the error to show.
    /// `sent_session_token` is the X-Session-Token the request carried.
    static QString handle_fincept_refusal(const HttpResult& r, const QString& sent_session_token);
    /// The calling thread's long-lived QNetworkAccessManager (created on first use,
    /// deleted when the thread exits). Requests from the same thread reuse its
    /// keep-alive TCP/TLS connections instead of a fresh handshake per request.
    static QNetworkAccessManager* thread_nam();
    /// Attributes every request sent through thread_nam() must carry (no cookie
    /// jar use — a per-request QNAM never had one to replay).
    static void prepare_thread_nam_request(QNetworkRequest& req);

    /// A model request answered in one piece; waits detail::reply_timeout_ms(body).
    static HttpResult blocking_post(const QString& url, const QJsonObject& body, const QMap<QString, QString>& headers);
    static HttpResult blocking_get(const QString& url, const QMap<QString, QString>& headers, int timeout_ms = 30000);

    /// QEventLoop-based path used for Cloudflare-protected Fincept endpoints.
    static HttpResult eventloop_request(const QString& method, const QString& url, const QByteArray& body,
                                        const QMap<QString, QString>& headers, int timeout_ms = 30000);

    /// POST /research/llm/async then poll /research/llm/status/{id}. Runs a
    /// multi-round tool loop — the endpoint takes a flat prompt, so each round's
    /// assistant turn and tool results are appended to the prompt transcript.
    LlmResponse fincept_async_request(const QString& user_message, const std::vector<ConversationMessage>& history);

    /// One submit+poll cycle against /research/llm/async. Body is {prompt,
    /// max_tokens} only — see the note in LlmFinceptAsync.cpp on why `tools` is
    /// NOT sent. Structured tool_calls, if the backend ever returns any, land in
    /// *out_tool_calls (may be null).
    LlmResponse fincept_submit_poll(const QString& prompt, QJsonArray* out_tool_calls);
};

} // namespace fincept::ai_chat
