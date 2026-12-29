// src/screens/ai_chat/AiChatScreen_Messaging.cpp
//
// Message lifecycle: on_send / start_request, streaming chunks, Stop (cancel → grace →
// detach), finish_turn, Regenerate / Retry / Answer-with, turn actions, the Fincept credits
// and sign-in notices, the busy state and the status / command bar figures.
//
// Part of the partial-class split of AiChatScreen.cpp. Tool activity lives in
// AiChatScreen_Tools.cpp.

#include "core/agent/AgentRiskMarkers.h"
#include "core/config/AppPaths.h"
#include "core/events/EventBus.h"
#include "core/logging/Logger.h"
#include "core/session/ScreenStateManager.h"
#include "screens/ai_chat/AiChatComposer.h"
#include "screens/ai_chat/AiChatContextRail.h"
#include "screens/ai_chat/AiChatNote.h"
#include "screens/ai_chat/AiChatScreen.h"
#include "screens/ai_chat/AiChatSessionRail.h"
#include "screens/ai_chat/AiChatStartPage.h"
#include "screens/ai_chat/AiChatTranscript.h"
#include "services/llm/LlmCostLedger.h"
#include "services/llm/LlmErrors.h"
#include "services/llm/LlmHistoryBudget.h"
#include "services/llm/LlmReplyEnd.h"
#include "services/llm/LlmService.h"
#include "services/llm/ModelCatalog.h"
#include "services/llm/ModelRouter.h"
#include "storage/repositories/ChatRepository.h"
#include "storage/repositories/NotesRepository.h"
#include "ui/formatting/DateFormat.h"
#include "ui/widgets/EnterprisePromo.h"
#include "ui/widgets/ModelBadge.h"
#include "ui/widgets/PlanHint.h"
#include "ui/widgets/Requirements.h"
#include "ui/widgets/ScreenCommandBar.h"
#include "ui/widgets/ScreenStatusBar.h"

#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QLocale>
#include <QPointer>
#include <QRegularExpression>
#include <QSaveFile>
#include <QtConcurrent/QtConcurrent>

#include <algorithm>
#include <memory>

namespace fincept::screens {

namespace {

constexpr const char* kAicMsgTag = "AiChat";

/// The server's own reason in a refused-sign-in error: make_fincept_error() (fed by
/// report_fincept_refusal) puts it between the fixed lead and the fixed "Sign in again …"
/// advice. Empty when the server gave none. Escaped for the notice's Markdown.
QString msg_fincept_auth_reason(const QString& error) {
    QString reason = error.mid(ai_chat::fincept_auth_error_lead().size()).trimmed();
    const qsizetype advice = reason.indexOf(QLatin1String("Sign in again (or check your Fincept API key)"));
    if (advice >= 0)
        reason = reason.left(advice).trimmed();
    for (const QChar c : {QLatin1Char('\\'), QLatin1Char('*'), QLatin1Char('_'), QLatin1Char('`'), QLatin1Char('['),
                          QLatin1Char(']'), QLatin1Char('<'), QLatin1Char('>')})
        reason.replace(c, QString(QLatin1Char('\\')) + c);
    return reason;
}

} // namespace

// ── Sending ──────────────────────────────────────────────────────────────────

void AiChatScreen::on_send() {
    if (streaming_) {
        // While a reply is streaming the Send button is the Stop button.
        on_stop_requested();
        return;
    }
    const QString raw_text = composer_->text().trimmed();
    if (raw_text.isEmpty() && files_.isEmpty())
        return;
    if (!ai_chat::LlmService::instance().is_configured()) {
        show_start_page(false);
        // Notices render Markdown; links open only when safe (http / https).
        const QString ent_url = ui::enterprise::url_with_ref(ui::enterprise::site_url(), QStringLiteral("ai"));
        add_notice(aichat::NoticeKind::Setup,
                   tr("No LLM provider configured. Go to Settings > LLM Configuration to set up a provider.") +
                       QStringLiteral("\n\n") + tr("Or use Fincept Terminal Enterprise — AI credits included.") +
                       QStringLiteral(" [") + tr("See Enterprise ↗") + QStringLiteral("](") + ent_url +
                       QStringLiteral(")"));
        return;
    }
    if (!send_when_read_) // once per SEND: what cannot be read anew goes out as it is
        read_old_data_again();
    if (attachments_pending()) {
        send_when_read_ = true; // send_if_read() sends it
        status_->show_notice(tr("Reading what you attached first. The message goes out by itself in a moment."),
                             QString(), {}, 6000);
        return;
    }
    send_when_read_ = false;
    const QVector<aichat::Attachment> files = files_as_sent();
    for (const auto& file : files) {
        if (file.problem.isEmpty())
            continue;
        // Nothing was sent — the typed message and the attachments stay.
        show_start_page(false);
        add_notice(aichat::NoticeKind::Error,
                   tr("“%1” cannot be sent. %2 Remove it, or choose another model, and send the message again.")
                       .arg(file.name, file.problem));
        return;
    }
    if (active_session_id_.isEmpty())
        create_new_session();
    if (active_session_id_.isEmpty()) {
        show_start_page(false);
        add_notice(aichat::NoticeKind::Error, tr("Failed to create chat session. Please try again."));
        return;
    }

    // Attached files are read now — only the files the user attached, only on Send.
    QVector<aichat::FilePayload> payloads;
    QVector<ai_chat::ChatMedia> media;
    QVector<aichat::Attachment> file_chips;
    for (const auto& file : files) {
        if (file.is_media()) {
            media.append(aichat::media_of(file));
            file_chips.append(file);
            continue;
        }
        const QFileInfo fi(file.ref);
        QString attach_error;
        aichat::FilePayload p;
        p.name = fi.fileName();
        QFile f(file.ref);
        if (!f.open(QIODevice::ReadOnly)) {
            attach_error = tr("Could not read the attached file \"%1\": %2").arg(fi.fileName(), f.errorString());
        } else {
            // 4 bytes / char worst case for UTF-8, so this always covers the character cap.
            const QByteArray raw = f.read(aichat::kAttachMaxChars * 4);
            p.truncated = !f.atEnd();
            f.close();
            if (raw.contains('\0')) {
                // A binary file (Word, Excel, archive…) decoded as text is garbage to the model.
                attach_error = tr("\"%1\" is neither text nor a PDF nor a picture that can be read, so it can't be "
                                  "sent. Save it as a PDF or as text (.txt, .md, .csv …) and attach that.")
                                   .arg(fi.fileName());
            } else {
                p.content = QString::fromUtf8(raw);
                if (p.content.startsWith(QChar(0xFEFF)))
                    p.content.remove(0, 1);
                if (p.content.size() > aichat::kAttachMaxChars) {
                    p.content.truncate(aichat::kAttachMaxChars);
                    p.truncated = true;
                }
            }
        }
        if (!attach_error.isEmpty()) {
            // Nothing was sent — the typed message and the attachments stay.
            show_start_page(false);
            add_notice(aichat::NoticeKind::Error, attach_error);
            return;
        }
        aichat::Attachment chip = file;
        chip.truncated = p.truncated;
        chip.bytes = p.content.size();
        chip.content = p.content;
        file_chips.append(chip);
        payloads.append(p);
    }

    // Context items (the linked symbol when attached, mentions, references) — exactly what
    // the context rail lists. One-shot: the history carries them from here on.
    const QVector<aichat::Attachment> ctx = outgoing_context();
    const QString text = aichat::build_user_wire(ctx, payloads, raw_text, media);
    linked_context_pending_ = false;
    context_.clear();
    files_.clear();
    media_.clear();
    own_data_.clear();
    screens_.clear();
    own_data_loading_.clear();
    refresh_context_ui();
    ScreenStateManager::instance().notify_changed(this);

    composer_->clear_text();
    LOG_INFO(kAicMsgTag, QString("Sending a message (%1 characters typed, %2 file(s), %3 context item(s))")
                             .arg(raw_text.size())
                             .arg(files.size())
                             .arg(ctx.size()));
    post_user_message(raw_text, text, ctx + file_chips);
}

void AiChatScreen::post_user_message(const QString& typed, const QString& wire,
                                     const QVector<aichat::Attachment>& attachments) {
    show_start_page(false);
    transcript_->set_live_turn(0);
    aichat::Turn u;
    u.role = aichat::TurnRole::User;
    u.text = typed;
    u.attachments = attachments;
    u.when = QDateTime::currentDateTime();
    transcript_->append_turn(u);
    transcript_->scroll_to_bottom();
    total_messages_++;
    last_failed_ = false;
    auto& llm = ai_chat::LlmService::instance();
    ChatRepository::instance().add_message(active_session_id_, "user", wire, llm.active_provider(), llm.active_model());
    snippets_[active_session_id_] = aichat::snippet_of(QStringLiteral("user"), wire);
    if (sessions_)
        sessions_->set_snippet(active_session_id_, snippets_.value(active_session_id_));
    // Snapshot BEFORE appending the new turn: every request builder appends `wire` as the
    // trailing user message itself.
    std::vector<ai_chat::ConversationMessage> hist_copy = history_;
    history_.push_back({"user", wire});
    start_request(wire, std::move(hist_copy));
}

// The history the model sees. Two cleanups the stored transcript needs:
//  * a failed turn leaves a user message with no answer, so the next turn would send two
//    consecutive user messages — several providers require alternating roles (400);
//  * consecutive assistant messages cannot occur here (regenerate replaces the superseded
//    answer), but are merged defensively for the same reason.
std::vector<ai_chat::ConversationMessage>
AiChatScreen::wire_history(const std::vector<ai_chat::ConversationMessage>& h) {
    std::vector<ai_chat::ConversationMessage> out;
    out.reserve(h.size());
    for (const auto& m : h) {
        if (!out.empty() && out.back().role == m.role) {
            out.back().content = ai_chat::join_messages(out.back().content, m.content);
            continue;
        }
        out.push_back(m);
    }
    return out;
}

// Common tail of on_send / on_regenerate / answer-with: the user turn is already in the
// transcript; `snapshot` is the history BEFORE it.
void AiChatScreen::start_request(const QString& wire_text, std::vector<ai_chat::ConversationMessage> snapshot,
                                 const QString& skip_harness) {
    auto& llm = ai_chat::LlmService::instance();
    const QString req_session = active_session_id_;
    pending_req_session_ = req_session;
    // The route's first choice (ModelRouter); the response says who really answered.
    ai_chat::ChatRoute route;
    route.effort = composer_->effort(); // LOW … MAX, chosen in the composer (default medium)
    route.feature = QString::fromLatin1(ai_chat::kFeatureAiChat);
    route.skip_harness = skip_harness;
    pending_req_label_.clear();
    {
        const QVector<ai_chat::ModelChoice> chain = ai_chat::ModelRouter::instance().resolve_chain(route.feature);
        for (const auto& c : chain) {
            if (c.is_harness() && c.harness_id == skip_harness)
                continue;
            pending_req_provider_ = c.provider_id();
            pending_req_model_ = c.model;
            pending_req_label_ = c.label;
            break;
        }
    }
    route_notice_shown_ = false;
    const quint64 gen = ++request_gen_;
    stop_requested_ = false;
    stop_grace_timer_->stop();
    request_started_ms_ = QDateTime::currentMSecsSinceEpoch();
    tool_steps_.clear();
    tool_job_ids_.clear();

    // The streaming entry point is cancellable (session lane); the blocking chat() fallback
    // is used only for providers that cannot stream.
    stoppable_ = !pending_req_provider_.isEmpty();

    // The answer's block exists from the start: its header names the model and says
    // STREAMING (it replaces the old typing indicator).
    aichat::Turn a;
    a.role = aichat::TurnRole::Assistant;
    a.state = aichat::TurnState::Streaming;
    a.provider = pending_req_provider_;
    a.model = pending_req_model_;
    a.route_label = pending_req_label_;
    a.when = QDateTime::currentDateTime();
    streaming_turn_ = transcript_->append_turn(a);
    transcript_->scroll_to_bottom();
    set_busy(true);

    std::vector<ai_chat::ConversationMessage> wire = wire_history(snapshot);
    // A failed turn leaves its user message unanswered; sending the next one after it would
    // put two user turns back to back. Fold the unanswered message into this one instead.
    QString outgoing = wire_text;
    if (!wire.empty() && wire.back().role == QLatin1String("user")) {
        outgoing = ai_chat::join_messages(wire.back().content, wire_text);
        wire.pop_back();
    }
    const auto policy = !tools_on_ ? ai_chat::LlmService::ToolPolicy::None
                        : nav_on_  ? ai_chat::LlmService::ToolPolicy::All
                                   : ai_chat::LlmService::ToolPolicy::NoNavigation;
    QPointer<AiChatScreen> self = this;
    if (stoppable_) {
        llm.chat_streaming(
            outgoing, wire,
            [self, gen](const QString& chunk, bool done) {
                QMetaObject::invokeMethod(
                    qApp,
                    [self, chunk, done, gen]() {
                        // A stopped-and-detached request keeps streaming until it notices the
                        // cancel; its chunks must not paint anything.
                        if (!self || self->request_gen_ != gen || !self->streaming_)
                            return;
                        self->on_stream_chunk(chunk, done);
                    },
                    Qt::QueuedConnection);
            },
            policy, req_session, route);
    } else {
        (void)QtConcurrent::run([self, outgoing, wire, req_session, gen, route, policy]() {
            auto resp = ai_chat::LlmService::instance().chat(outgoing, wire, policy, route);
            // on_streaming_done() only accepts a response that carries this request's
            // session id (the signal path stamps it itself; this direct path must too).
            resp.origin_session_id = req_session;
            QMetaObject::invokeMethod(
                qApp,
                [self, resp, gen]() {
                    // Generation-matched: a detached request's late answer is dropped.
                    if (self && self->request_gen_ == gen && self->streaming_)
                        self->finish_turn(resp);
                },
                Qt::QueuedConnection);
        });
    }
}

void AiChatScreen::on_stream_chunk(const QString& chunk, bool done) {
    Q_UNUSED(done)
    if (streaming_turn_ == 0)
        return;
    // Chain-of-thought → the collapsed REASONING section (never the answer).
    const QString think_prefix = ai_chat::think_stream_prefix();
    if (chunk.startsWith(think_prefix)) {
        transcript_->stream_append_thinking(streaming_turn_, chunk.mid(think_prefix.size()));
        return;
    }
    // Tool activity → the TOOLS rows.
    const QString tool_prefix = ai_chat::tool_stream_prefix();
    if (chunk.startsWith(tool_prefix)) {
        append_tool_chunk(chunk.mid(tool_prefix.size()));
        return;
    }
    // The model switched to tool calls mid-stream: what streamed so far is aborted markup.
    if (chunk.startsWith(QStringLiteral("\x01__TOOL_CALL_CLEAR__"))) {
        transcript_->stream_drop_text(streaming_turn_);
        return;
    }
    if (chunk.isEmpty())
        return;
    // Buffered by the transcript: the tail block repaints at most ~20 times a second.
    transcript_->stream_append(streaming_turn_, chunk);
}

void AiChatScreen::on_streaming_done(ai_chat::LlmResponse response) {
    // A request the user stopped and we stopped waiting for: its answer is the first one to
    // arrive for that session afterwards (the session lane runs one request at a time, in
    // order), so it is swallowed here.
    if (!response.origin_session_id.isEmpty()) {
        auto it = abandoned_responses_.find(response.origin_session_id);
        if (it != abandoned_responses_.end()) {
            if (--it.value() <= 0)
                abandoned_responses_.erase(it);
            LOG_INFO(kAicMsgTag, QString("Discarded the late reply of a stopped request (%1)")
                                     .arg(response.cancelled ? "cancelled" : response.success ? "completed" : "failed"));
            return;
        }
    }
    // finished_streaming() is process-wide and the Quick Chat bubble listens to the same
    // one: only the response to OUR request (same session id, while waiting) is ours.
    if (!streaming_ || response.origin_session_id != pending_req_session_)
        return;
    finish_turn(response);
}

void AiChatScreen::on_route_notice(const QString& origin_session_id, const QString& feature, const QString& notice) {
    // Only our own pending request (the bubble and Quick Ask have their own).
    if (!streaming_ || origin_session_id != pending_req_session_ ||
        feature != QLatin1String(ai_chat::kFeatureAiChat) || notice.isEmpty())
        return;
    route_notice_shown_ = true;
    add_notice(aichat::NoticeKind::Route, notice);
}

quint64 AiChatScreen::add_notice(aichat::NoticeKind kind, const QString& markdown, const QString& error) {
    aichat::Turn t;
    t.role = aichat::TurnRole::Notice;
    t.notice = kind;
    t.text = markdown;
    t.error = error;
    t.when = QDateTime::currentDateTime();
    const quint64 id = transcript_->append_turn(t);
    transcript_->scroll_to_bottom();
    return id;
}

void AiChatScreen::finish_turn(const ai_chat::LlmResponse& response) {
    const quint64 turn_id = streaming_turn_;
    streaming_ = false;
    stoppable_ = false;
    stop_requested_ = false;
    stop_grace_timer_->stop();

    // The tool steps are persisted with the answer so a reloaded conversation still shows
    // which tools produced it.
    finalize_tool_steps();
    const QString trailer = aichat::tool_trailer(tool_steps_);

    const QString session = pending_req_session_;
    // Who really answered (a fallback, or the model a harness reported) — stored with the message.
    const QString provider = response.provider.isEmpty() ? pending_req_provider_ : response.provider;
    const QString model = response.provider.isEmpty() ? pending_req_model_ : response.model;
    pending_req_session_.clear();
    pending_req_provider_.clear();
    pending_req_model_.clear();
    const qint64 duration = request_started_ms_ > 0 ? QDateTime::currentMSecsSinceEpoch() - request_started_ms_ : -1;

    aichat::Turn t;
    if (const aichat::Turn* cur = transcript_->turn(turn_id))
        t = *cur;
    t.provider = provider;
    t.model = model;
    if (!response.route_label.isEmpty())
        t.route_label = response.route_label;
    t.duration_ms = duration;
    t.tools = tool_steps_;
    // What the turn used counts whatever became of it: a tool loop that failed in its tenth
    // round was billed for ten.
    t.tokens = response.total_tokens;
    t.prompt_tokens = response.prompt_tokens > 0 ? response.prompt_tokens : -1;
    t.completion_tokens = response.completion_tokens > 0 ? response.completion_tokens : -1;
    t.cost_usd = response.cost_usd;
    t.cost_partial = response.cost_partial;
    total_tokens_ += response.total_tokens;
    if (response.prompt_tokens > 0)
        run_prompt_tokens_ = std::max<qint64>(run_prompt_tokens_, 0) + response.prompt_tokens;
    if (response.completion_tokens > 0)
        run_completion_tokens_ = std::max<qint64>(run_completion_tokens_, 0) + response.completion_tokens;
    const QString partial = transcript_->stream_text(turn_id).trimmed();

    // The non-streaming path has no early announcement: say it now.
    if (!response.fallback_notice.isEmpty() && !route_notice_shown_)
        add_notice(aichat::NoticeKind::Route, response.fallback_notice);
    route_notice_shown_ = false;
    // The model did not get the whole conversation: said once, and again when the reason changes.
    if (const QString said = ai_chat::notice_without_figures(response.history_notice);
        !said.isEmpty() && said != history_notice_shown_ && !response.cancelled) {
        history_notice_shown_ = said;
        add_notice(aichat::NoticeKind::Info, response.history_notice);
    }

    auto done = [this, session]() {
        streaming_turn_ = 0;
        set_busy(false);
        if (!isVisible()) {
            unread_ = true;
            if (sessions_)
                sessions_->set_unread(session, true);
        }
        update_stats();
    };

    if (!response.success && !response.cancelled && !response.unavailable_notice.isEmpty()) {
        // The harness was unavailable and the setting is "ask" / "fail": no error block —
        // the notice says what happened and what can answer.
        if (partial.isEmpty() && t.thinking.isEmpty() && t.tools.isEmpty())
            transcript_->remove_turn(turn_id);
        else {
            t.state = aichat::TurnState::Stopped;
            t.text = partial;
            transcript_->update_turn(turn_id, t);
        }
        aichat::Turn n;
        n.role = aichat::TurnRole::Notice;
        n.notice = response.fallback_offer.isEmpty() ? aichat::NoticeKind::Route : aichat::NoticeKind::RouteOffer;
        n.text = response.unavailable_notice;
        n.offer_label = response.fallback_offer;
        n.skip_harness = response.unavailable_harness;
        n.when = QDateTime::currentDateTime();
        const quint64 nid = transcript_->append_turn(n);
        transcript_->set_live_turn(nid);
        transcript_->scroll_to_bottom();
        done();
        return;
    }

    if (!response.success) {
        // Text that streamed before the failure / Stop stays on screen.
        if (response.cancelled) {
            LOG_INFO(kAicMsgTag, QString("LLM request stopped by user (%1 chars kept)").arg(partial.size()));
            t.state = aichat::TurnState::Stopped;
            if (partial.isEmpty()) {
                t.text.clear();
                transcript_->update_turn(turn_id, t);
                transcript_->set_live_turn(turn_id); // RETRY
            } else {
                // Keep the partial answer in the transcript (and tell the model it was cut off
                // on the next turn) so reloading the session shows what the user saw.
                const QString saved = partial + QStringLiteral("\n\n*(stopped)*");
                t.text = saved;
                transcript_->update_turn(turn_id, t);
                history_.push_back({"assistant", saved});
                total_messages_++;
                ChatRepository::instance().add_message(session, "assistant", saved + trailer, provider, model,
                                                       response.total_tokens);
                last_answer_turn_ = turn_id;
                transcript_->set_live_turn(turn_id); // REGENERATE
            }
        } else {
            LOG_WARN(kAicMsgTag, QString("LLM request failed: %1").arg(response.error));
            last_failed_ = true;
            const auto kind = ai_chat::classify_llm_error(response.error);
            if (kind != ai_chat::LlmErrorKind::Other) {
                // Out of credits / sign-in rejected: an actionable notice, not an error line.
                if (partial.isEmpty() && t.thinking.isEmpty() && t.tools.isEmpty()) {
                    transcript_->remove_turn(turn_id);
                } else {
                    t.state = aichat::TurnState::Stopped;
                    t.text = partial;
                    transcript_->update_turn(turn_id, t);
                }
                show_fincept_notice(response);
            } else {
                t.state = aichat::TurnState::Failed;
                t.text = partial;
                t.error = response.error.isEmpty() ? tr("The request failed with no reason given.") : response.error;
                transcript_->update_turn(turn_id, t);
                transcript_->set_live_turn(turn_id); // RETRY
            }
        }
        transcript_->scroll_to_bottom();
        done();
        return;
    }

    // Success. The service's content is the cleaned answer (think blocks and tool markup
    // removed) — shown AND persisted, so screen and database agree. The streamed text
    // covers a provider that streams but returns no body.
    const QString content = !response.content.trimmed().isEmpty() ? response.content : partial;
    if (content.trimmed().isEmpty()) {
        t.state = aichat::TurnState::Empty;
        t.text.clear();
        transcript_->update_turn(turn_id, t);
        transcript_->set_live_turn(turn_id); // RETRY
        LOG_WARN(kAicMsgTag, "LLM returned success with empty content");
        last_failed_ = true;
        done();
        return;
    }

    note_symbols_from_tools(); // tickers the tools looked up become chips in the answer
    // An answer that is not whole carries a mark, on screen and in the database, so that it
    // still says so when the conversation is reopened — and so that the model knows it.
    const bool cut_off = ai_chat::reply_is_partial(response.ended);
    const QString answer = cut_off ? ai_chat::mark_cut_off(content) : content;
    t.state = aichat::TurnState::Done;
    t.text = answer;
    if (ai_chat::provider_is_harness(provider))
        t.billing_note = response.billing_note; // a harness answer never touches Fincept credits
    transcript_->update_turn(turn_id, t);
    history_.push_back({"assistant", answer});
    total_messages_++;
    last_answer_ms_ = duration;
    last_answer_at_ = QDateTime::currentDateTime();
    conv_provider_ = provider;
    conv_model_ = model;
    // Request-time context: the provider/model that actually produced this answer.
    ChatRepository::instance().add_message(session, "assistant", answer + trailer, provider, model,
                                           response.total_tokens);
    snippets_[session] = aichat::snippet_of(QStringLiteral("assistant"), content);
    if (sessions_)
        sessions_->set_snippet(session, snippets_.value(session));
    last_answer_turn_ = turn_id;
    transcript_->set_live_turn(turn_id); // REGENERATE
    if (cut_off) {
        aichat::Turn n;
        n.role = aichat::TurnRole::Notice;
        n.notice = aichat::NoticeKind::CutOff;
        n.text = ai_chat::reply_end_notice(response.ended, response.stop_reason, response.output_limit);
        n.can_continue = ai_chat::reply_can_continue(response.ended);
        n.when = QDateTime::currentDateTime();
        transcript_->set_live_turn(transcript_->append_turn(n)); // CONTINUE, REGENERATE
        transcript_->scroll_to_bottom();
    }
    LOG_INFO(kAicMsgTag, QString("Answer received (%1 characters, %2 tokens, %3 ms%4)")
                             .arg(content.size())
                             .arg(response.total_tokens)
                             .arg(duration)
                             .arg(cut_off ? QStringLiteral(", cut off: ") + response.stop_reason : QString()));
    done();
    if (isVisible())
        composer_->focus_editor();
}

// ── Stop ─────────────────────────────────────────────────────────────────────

void AiChatScreen::on_stop_requested() {
    if (!streaming_ || stop_requested_)
        return;
    stop_requested_ = true;
    if (!stoppable_) {
        // The blocking chat() fallback has no cancel hook — stop waiting now.
        detach_stopped_request();
        return;
    }
    ai_chat::LlmService::instance().cancel_active_request(pending_req_session_);
    composer_->set_stopping();
    update_status();
    // Most turns unwind within ~100 ms. One blocked inside a tool cannot be interrupted —
    // stop waiting for it after the grace period.
    stop_grace_timer_->start();
}

void AiChatScreen::detach_stopped_request() {
    if (!streaming_ || !stop_requested_)
        return;
    LOG_WARN(kAicMsgTag, "Stopped request did not finish within the grace period (blocked in a tool) — detaching");
    // Its chunks are dropped by generation; its finished_streaming() is the next one for
    // this session and is swallowed (non-streaming requests are dropped by generation alone).
    if (stoppable_ && !pending_req_session_.isEmpty())
        abandoned_responses_[pending_req_session_] += 1;
    ++request_gen_;
    ai_chat::LlmResponse stopped;
    stopped.cancelled = true;
    stopped.error = QStringLiteral("Request cancelled");
    stopped.origin_session_id = pending_req_session_;
    finish_turn(stopped);
}

// ── Regenerate / Retry / Answer with ─────────────────────────────────────────

void AiChatScreen::on_regenerate() {
    if (streaming_ || history_.empty() || active_session_id_.isEmpty())
        return;
    if (!ai_chat::LlmService::instance().is_configured())
        return;
    // Regenerate: the newest answer is superseded — dropped from what the model sees, kept
    // (dimmed) on screen and in the database. On reload, the last of consecutive answers wins.
    if (history_.back().role == QLatin1String("assistant")) {
        history_.pop_back();
        if (const aichat::Turn* cur = transcript_->turn(last_answer_turn_)) {
            aichat::Turn t = *cur;
            t.state = aichat::TurnState::Superseded;
            transcript_->update_turn(last_answer_turn_, t);
        }
    }
    // Retry (after a failed / stopped turn) and regenerate both resend the newest user
    // message — already in the transcript and the database.
    if (history_.empty() || history_.back().role != QLatin1String("user"))
        return;
    transcript_->set_live_turn(0);
    const QString text = history_.back().content;
    std::vector<ai_chat::ConversationMessage> snapshot(history_.begin(), history_.end() - 1);
    show_start_page(false);
    start_request(text, std::move(snapshot));
}

// The rest of a cut-off answer: a normal question of its own, the cut-off answer staying in the
// conversation above it.
void AiChatScreen::on_continue() {
    if (streaming_ || active_session_id_.isEmpty() || history_.empty() ||
        history_.back().role != QLatin1String("assistant"))
        return;
    if (!ai_chat::LlmService::instance().is_configured())
        return;
    const QString text = ai_chat::continue_request();
    post_user_message(text, text, {});
}

void AiChatScreen::on_answer_with(quint64 turn_id) {
    const aichat::Turn* t = transcript_->turn(turn_id);
    if (!t || streaming_ || history_.empty() || history_.back().role != QLatin1String("user") ||
        t->skip_harness.isEmpty())
        return;
    const QString skip = t->skip_harness;
    transcript_->set_live_turn(0);
    const QString msg = history_.back().content;
    std::vector<ai_chat::ConversationMessage> snapshot(history_.begin(), history_.end() - 1);
    start_request(msg, std::move(snapshot), skip);
}

void AiChatScreen::on_turn_action(quint64 turn_id, aichat::TurnAction action) {
    using A = aichat::TurnAction;
    switch (action) {
        case A::Copy:
        case A::AddToReport:
            return; // done by the transcript
        case A::Regenerate:
        case A::Retry:
            on_regenerate();
            return;
        case A::AnswerWith:
            on_answer_with(turn_id);
            return;
        case A::Continue:
            on_continue();
            return;
        case A::EditResend:
            if (const aichat::Turn* t = transcript_->turn(turn_id)) {
                const QVector<aichat::Attachment> attached = t->attachments;
                composer_->set_text(t->text); // fills only — the user presses Send
                for (aichat::Attachment a : attached) {
                    if (a.is_media()) {
                        attach_again(a);
                        continue;
                    }
                    // Its portfolios and symbols go along again, read anew. Text files are not kept.
                    if (a.kind == aichat::Attachment::Kind::File || a.ref.isEmpty())
                        continue;
                    a.content.clear();
                    a.bytes = -1;
                    a.linked = false;
                    add_context(a);
                }
                composer_->focus_editor();
            }
            return;
        case A::SaveNote:
            save_as_note(turn_id);
            return;
        case A::Quote:
            if (const aichat::Turn* t = transcript_->turn(turn_id)) {
                QStringList lines;
                for (const QString& l : aichat::turn_markdown(*t).split(QLatin1Char('\n')))
                    lines << QStringLiteral("> ") + l;
                composer_->insert_text(lines.join(QLatin1Char('\n')) + QStringLiteral("\n\n"));
                composer_->focus_editor();
            }
            return;
        case A::ModelSettings:
            ui::open_llm_settings();
            return;
        case A::LlmSettings:
            EventBus::instance().publish(QStringLiteral("nav.switch_screen"),
                                         QVariantMap{{"screen_id", QStringLiteral("settings")}});
            return;
        case A::ViewPlans:
            ui::billing::open_plans(this);
            return;
        case A::OpenSettings: {
            const ui::RequirementStatus now = ui::check_requirements({ui::Requirement::llm()});
            if (now.link.valid())
                ui::open_setup_link(now.link, this);
            else
                ui::open_llm_settings();
            return;
        }
    }
}

void AiChatScreen::save_as_note(quint64 turn_id) {
    const aichat::Turn* answer = transcript_->turn(turn_id);
    if (!answer || answer->role != aichat::TurnRole::Assistant || answer->text.trimmed().isEmpty())
        return;
    const auto open_note = [](int id) {
        EventBus::instance().publish(
            QStringLiteral("nav.switch_screen"),
            QVariantMap{{"screen_id", QStringLiteral("notes")}, {"section", QStringLiteral("note:%1").arg(id)}});
    };
    if (const int id = saved_notes_.value(turn_id); id > 0 && NotesRepository::instance().get(id).is_ok()) {
        status_->show_notice(tr("This answer is in Notes already."), tr("OPEN"), [open_note, id]() { open_note(id); });
        return;
    }
    const aichat::Turn* question = nullptr;
    const QVector<quint64> ids = transcript_->turn_ids();
    for (const quint64 id : ids) {
        if (id == turn_id)
            break;
        if (const aichat::Turn* t = transcript_->turn(id); t && t->role == aichat::TurnRole::User)
            question = t;
    }
    const QDateTime when = answer->when.isValid() ? answer->when : QDateTime::currentDateTime();
    const aichat::AnswerNote made = aichat::note_of_answer(
        *answer, question, active_session_title_, aichat::turn_speaker(*answer), ui::formatting::date_time(when));
    FinancialNote note;
    note.title = made.title;
    note.content = made.content;
    note.category = QStringLiteral("RESEARCH");
    note.priority = QStringLiteral("MEDIUM");
    note.sentiment = QStringLiteral("NEUTRAL");
    note.tags = QStringLiteral("ai-chat");
    note.tickers = made.tickers.join(QLatin1Char(','));
    note.color_code = QStringLiteral(""); // the columns take no NULL
    note.reminder_date = QStringLiteral("");
    note.word_count = made.words;
    const auto r = NotesRepository::instance().create(note);
    if (r.is_err()) {
        const QString reason = QString::fromStdString(r.error());
        LOG_ERROR(kAicMsgTag, logf("An answer could not be saved as a note", {{"error", reason}}));
        status_->show_notice(tr("The note could not be saved: %1").arg(reason), {}, {}, 9000,
                             ui::ScreenStatusBar::Tone::Danger);
        return;
    }
    const int id = int(r.value());
    saved_notes_.insert(turn_id, id);
    // The Notes screen and the dashboard tile read again on this.
    EventBus::instance().publish(QStringLiteral("notes.created"),
                                 QVariantMap{{"id", id}, {"source", QStringLiteral("ai_chat")}});
    status_->show_notice(tr("Saved in Notes: %1").arg(made.title), tr("OPEN"), [open_note, id]() { open_note(id); });
}

// ── Fincept credits / sign-in notice ─────────────────────────────────────────

void AiChatScreen::show_fincept_notice(const ai_chat::LlmResponse& response) {
    const bool credits = ai_chat::classify_llm_error(response.error) == ai_chat::LlmErrorKind::FinceptOutOfCredits;
    QString text = credits ? tr("**You're out of Fincept credits.**") : tr("**Fincept did not accept your sign-in.**");
    // The service's sentence carries the cost / balance figures when known.
    static const QRegularExpression rx_figures(QStringLiteral("This request needs ([^;]+); your balance is ([^.]+)\\."));
    const auto m = rx_figures.match(response.error);
    if (credits && m.hasMatch())
        text += QStringLiteral("\n\n") + tr("This request needs %1; your balance is %2.").arg(m.captured(1), m.captured(2));
    // A refused sign-in: the server's own reason when it gave one.
    if (!credits) {
        const QString reason = msg_fincept_auth_reason(response.error);
        if (!reason.isEmpty())
            text += QStringLiteral("\n\n") + reason;
    }
    text += QStringLiteral("\n\n") +
            (credits ? tr("Top up your credits, or add your own provider API key in **Settings → LLM Configuration** "
                          "to keep chatting.")
                     : tr("Sign in again (or check your Fincept API key), or add your own provider API key in "
                          "**Settings → LLM Configuration**."));
    // What the plan would change, from the server's plan table (billing::PlanAccess; empty
    // on Pro, without a table, or when Pro prices AI the same).
    if (credits) {
        const QString plan_note = ui::plan::out_of_credits_note(QStringLiteral("ai"));
        if (!plan_note.isEmpty())
            text += QStringLiteral("\n\n") + plan_note;
    }
    const quint64 id = add_notice(credits ? aichat::NoticeKind::Credits : aichat::NoticeKind::SignIn, text);
    transcript_->set_live_turn(id); // RETRY
}

// ── OPEN IN CODE TAB ─────────────────────────────────────────────────────────

void AiChatScreen::open_code_in_code_tab(const QString& code, const QString& lang) {
    Q_UNUSED(lang)
    // A one-cell notebook in the terminal's own files folder, opened in the Code tab
    // (opened only — nothing runs).
    const QString dir = QDir(AppPaths::files()).filePath(QStringLiteral("ai_chat"));
    QDir().mkpath(dir);
    const QString path = QDir(dir).filePath(
        QStringLiteral("snippet_%1.ipynb").arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss_zzz"))));
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly) || f.write(aichat::notebook_json(code)) < 0 || !f.commit()) {
        status_->show_notice(tr("Could not create the notebook: %1").arg(f.errorString()), QString(), {}, 6000,
                             ui::ScreenStatusBar::Tone::Danger);
        return;
    }
    LOG_INFO(kAicMsgTag, QString("Opened a code block in the Code tab (%1 characters)").arg(code.size()));
    EventBus::instance().publish(QStringLiteral("nav.switch_screen"),
                                 QVariantMap{{"screen_id", QStringLiteral("code_editor")},
                                             {"section", QStringLiteral("notebook:") + path}});
}

// ── Busy state, figures ──────────────────────────────────────────────────────

void AiChatScreen::set_busy(bool busy) {
    streaming_ = busy;
    // The composer stays editable while an answer streams, so the next question can be
    // drafted; Enter only sends once the turn is over. SEND ↔ STOP: Send carries "spend",
    // Stop carries no marker (it only cancels this turn — the safe direction).
    composer_->set_busy(busy);
    transcript_->set_actions_enabled(!busy);
    if (sessions_) {
        sessions_->set_interactive(!busy);
        sessions_->set_running(busy ? pending_req_session_ : active_session_id_, busy);
    }
    if (bar_) {
        bar_->set_action_enabled(QStringLiteral("new"), !busy);
        bar_->set_action_enabled(QStringLiteral("more"), !busy);
        if (auto* f = bar_->command_field())
            f->setEnabled(!busy);
    }
    update_model_notice(); // hidden while a turn runs
    update_status();
}

void AiChatScreen::on_provider_changed() {
    update_stats();
}

void AiChatScreen::update_model_hint() {
    if (!model_hint_)
        return;
    const ai_chat::ModelChoice route =
        ai_chat::ModelRouter::instance().resolve(QString::fromLatin1(ai_chat::kFeatureAiChat));
    const int cap = ai_chat::LlmService::instance().reply_limit_for(route);
    QStringList parts;
    if (cap > 0)
        parts << tr("REPLY ≤ %1").arg(aichat::format_count(cap));
    const QString billing = ai_chat::ModelRouter::billing_note(route);
    if (!billing.isEmpty())
        parts << billing;
    model_hint_->setText(parts.join(QStringLiteral(" · ")));
    model_hint_->setToolTip(tr("The longest reply this chat can get, in output tokens (the model's thinking "
                               "included), and who pays for it."));
    model_hint_->setVisible(!parts.isEmpty());
    composer_->set_reply_cap(cap);
    if (!own_data_.isEmpty() || !screens_.isEmpty() || !files_.isEmpty())
        refresh_context_ui(); // another model may take them in another way
}

void AiChatScreen::update_status() {
    if (!status_)
        return;
    using Tone = ui::ScreenStatusBar::Tone;
    auto& llm = ai_chat::LlmService::instance();
    const bool configured = llm.is_configured();
    if (configured) {
        aichat::Turn probe;
        probe.role = aichat::TurnRole::Assistant;
        const ai_chat::ModelChoice route =
            ai_chat::ModelRouter::instance().resolve(QString::fromLatin1(ai_chat::kFeatureAiChat));
        probe.provider = route.provider_id();
        probe.model = route.model;
        probe.route_label = route.label;
        status_->set_text(QStringLiteral("route"), aichat::turn_speaker(probe).toUpper());
        QString tip = tr("The model that answers AI Chat (change it with the model badge in the command bar)");
        if (!route.is_harness() && !route.is_fincept()) {
            const auto takes = ai_chat::ModelCatalog::takes_temperature(route.provider_id(), route.model);
            tip += QLatin1Char('\n') +
                   (!takes   ? tr("Its temperature is its own default until you change the one in Settings.")
                    : *takes ? tr("Its temperature is the one in Settings > LLM Configuration.")
                             : tr("It takes no temperature: the one in Settings is not sent."));
        }
        status_->set_tooltip(QStringLiteral("route"), tip);
    } else {
        status_->set_text(QStringLiteral("route"), tr("NO MODEL"));
    }
    if (!configured)
        status_->set_item(QStringLiteral("state"), tr("● NO MODEL"), Tone::Danger);
    else if (streaming_ && stop_requested_)
        status_->set_item(QStringLiteral("state"), tr("● STOPPING"), Tone::Warn);
    else if (streaming_)
        status_->set_item(QStringLiteral("state"), tr("● STREAMING"), Tone::Accent);
    else if (last_failed_)
        status_->set_item(QStringLiteral("state"), tr("● LAST REQUEST FAILED"), Tone::Danger);
    else
        status_->set_item(QStringLiteral("state"), tr("● READY"), Tone::Ok);
    status_->set_text(QStringLiteral("tools"), !tools_on_ ? tr("TOOLS OFF")
                                               : nav_on_  ? tr("TOOLS ON")
                                                          : tr("TOOLS ON · NO NAV"));

    // Tokens: the stored total of the session; in / out only for answers of this run (the
    // database keeps no split). Nothing is shown that the provider did not report.
    if (total_tokens_ > 0) {
        QString text = tr("TOK %1").arg(aichat::format_count(total_tokens_));
        if (run_prompt_tokens_ >= 0 || run_completion_tokens_ >= 0)
            text += QStringLiteral("  ") + tr("IN %1 / OUT %2")
                                               .arg(aichat::format_count(std::max<qint64>(run_prompt_tokens_, 0)),
                                                    aichat::format_count(std::max<qint64>(run_completion_tokens_, 0)));
        status_->set_text(QStringLiteral("tokens"), text);
        status_->set_tooltip(QStringLiteral("tokens"),
                             tr("%1 tokens used in this conversation (prompt + completion, all tool rounds, as reported "
                                "by the provider). In / out covers answers received since the tab opened.")
                                 .arg(QLocale().toString(total_tokens_)));
        status_->set_item_visible(QStringLiteral("tokens"), true);
    } else {
        status_->set_item_visible(QStringLiteral("tokens"), false);
    }
    const aichat::CostView cost = cost_of_chat();
    status_->set_text(QStringLiteral("cost"), tr("COST %1").arg(cost.text));
    status_->set_tooltip(QStringLiteral("cost"), cost.tip);
    status_->set_item_visible(QStringLiteral("cost"), !cost.text.isEmpty());
    const aichat::CostView today = cost_of_today();
    status_->set_text(QStringLiteral("today"), tr("TODAY %1").arg(today.text));
    status_->set_tooltip(QStringLiteral("today"), today.tip);
    status_->set_item_visible(QStringLiteral("today"), !today.text.isEmpty());
    if (last_answer_ms_ >= 0) {
        status_->set_text(QStringLiteral("last"), tr("LAST %1").arg(aichat::format_ms(last_answer_ms_)));
        status_->set_item_visible(QStringLiteral("last"), true);
    } else {
        status_->set_item_visible(QStringLiteral("last"), false);
    }
    if (last_answer_at_.isValid()) {
        status_->set_text(QStringLiteral("asof"), tr("AS OF %1").arg(last_answer_at_.toString(QStringLiteral("HH:mm:ss"))));
        status_->set_item_visible(QStringLiteral("asof"), true);
    } else {
        status_->set_item_visible(QStringLiteral("asof"), false);
    }
}

aichat::CostView AiChatScreen::cost_of_chat() const {
    auto& ledger = ai_chat::LlmCostLedger::instance();
    const QDateTime since = ledger.since();
    const bool uncounted = oldest_dollar_answer_.isValid() && (!since.isValid() || oldest_dollar_answer_ < since);
    return aichat::chat_cost_view(ledger.chat(active_session_id_), uncounted, since, ai_chat::model_prices().read_on());
}

aichat::CostView AiChatScreen::cost_of_today() const {
    return aichat::day_cost_view(ai_chat::LlmCostLedger::instance().today(), ai_chat::model_prices().read_on());
}

void AiChatScreen::update_stats() {
    if (model_badge_)
        model_badge_->refresh();
    update_model_hint();
    const auto& llm = ai_chat::LlmService::instance();
    composer_->set_configured(llm.is_configured(),
                              llm.is_configured() ? QString()
                                                  : tr("No AI model configured — Settings > LLM Configuration"));
    if (start_page_ && start_page_->isVisible())
        start_page_->refresh_setup();
    if (bar_ && bar_->command_field() && !bar_->command_field()->hasFocus())
        bar_->set_command_text(active_session_title_);

    aichat::SessionStats s;
    s.messages = total_messages_;
    s.tokens = total_tokens_;
    s.prompt_tokens = run_prompt_tokens_;
    s.completion_tokens = run_completion_tokens_;
    s.cost = cost_of_chat();
    s.today = cost_of_today();
    s.last_ms = last_answer_ms_;
    s.as_of = last_answer_at_;
    if (!conv_provider_.isEmpty()) {
        aichat::Turn probe;
        probe.role = aichat::TurnRole::Assistant;
        probe.provider = conv_provider_;
        probe.model = conv_model_;
        s.models << aichat::turn_speaker(probe);
    }
    if (context_rail_)
        context_rail_->set_stats(s);
    update_model_notice();
    update_status();
}

} // namespace fincept::screens
