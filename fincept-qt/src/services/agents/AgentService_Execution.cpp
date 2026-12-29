// src/services/agents/AgentService_Execution.cpp
//
// Hot path for running a single agent / team / multi-agent flow:
// run_agent, run_agent_streaming, route_query (intent routing), run_team,
// run_agent_structured, execute_routed_query.
//
// Part of the partial-class split of AgentService.cpp.

#include "auth/AuthManager.h"
#include "core/logging/Logger.h"
#include "datahub/DataHub.h"
#include "datahub/TopicPolicy.h"
#include "mcp/McpProvider.h"
#include "mcp/McpTypes.h"
#include "mcp/TerminalMcpBridge.h"
#include "python/PythonRunner.h"
#include "python/PythonSetupManager.h"
#include "services/agents/AgentService.h"
#include "services/agents/AgentStreamText.h"
#include "services/llm/LlmService.h"
#include "storage/cache/CacheManager.h"
#include "storage/repositories/LlmConfigRepository.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMetaObject>
#include <QPointer>
#include <QProcess>
#include <QTimer>
#include <QUuid>
#include <QVariant>

#include <algorithm>
#include <memory>

namespace fincept::services {

namespace {

/// Agents need the optional full Python library set (agno & co.). A "No module
/// named" failure becomes an actionable message that also offers the install
/// (status-bar chip); anything else passes through. `scan` is the text to
/// search — the whole stderr when `error` is only its head.
QString agent_exec_explain_missing(const QString& error, const QString& scan) {
    const QString explained =
        python::PythonSetupManager::instance().explain_missing_module(scan, QStringLiteral("agents"));
    return explained != scan ? explained : error;
}

QString agent_exec_explain_missing(const QString& error) {
    return agent_exec_explain_missing(error, error);
}

/// Agentic event kinds after which the runner subprocess exits on its own:
/// the terminal ones plus paused / question / budget_stop, which end this
/// process but not the task. Exiting after any of them is not a failure.
bool agent_exec_run_ending_kind(const QString& kind) {
    return kind == QLatin1String("done") || kind == QLatin1String("error") || kind == QLatin1String("cancelled") ||
           kind == QLatin1String("paused") || kind == QLatin1String("question") ||
           kind == QLatin1String("budget_stop");
}

/// The run's model as build_payload() resolved it ("" when no LLM is configured).
QString agent_exec_payload_model(const QJsonObject& payload) {
    return payload.value(QStringLiteral("active_llm")).toObject().value(QStringLiteral("model_id")).toString();
}

/// "Agent run finished" (policy B.4) — never the query or the answer; for a failure only
/// the first line of the error (a structured run appends the model's raw answer below it).
void agent_exec_log_run_finished(const QString& run, const char* kind, bool ok, qint64 duration_ms,
                                 const QString& error) {
    if (!Logger::instance().should_log(LogLevel::Info, "AgentService"))
        return;
    QList<LogField> fields{{"run", run.left(8)}, {"kind", kind}, {"ok", ok}, {"duration_ms", duration_ms}};
    if (!ok)
        fields.append(LogField("error", error.section(QLatin1Char('\n'), 0, 0)));
    LOG_INFO("AgentService", logf("Agent run finished", fields));
}

} // namespace

QString AgentService::run_agent(const QString& query, const QJsonObject& config) {
    const QString req_id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    LOG_INFO("AgentService", logf("Agent run started",
                                  {{"run", req_id.left(8)}, {"kind", "agent"}, {"query_chars", query.size()}}));

    QJsonObject params;
    params["query"] = query;

    QPointer<AgentService> self = this;
    QElapsedTimer run_clock;
    run_clock.start();
    run_python_stdin("run", params, config, [self, req_id, run_clock](bool ok, QJsonObject result) {
        if (!self)
            return;
        AgentExecutionResult r;
        r.request_id = req_id;
        r.success = ok && result["success"].toBool(ok);
        r.execution_time_ms = result["execution_time_ms"].toInt();
        r.limitations = agent_result_limitations(result);

        if (r.success) {
            if (result.contains("response"))
                r.response = result["response"].toString();
            else if (result.contains("result"))
                r.response = result["result"].toString();
            else if (result.contains("data"))
                // Intentional data: a fenced block the markdown views render as code.
                r.response = QStringLiteral("```json\n") +
                             QString::fromUtf8(QJsonDocument(result["data"].toObject()).toJson(QJsonDocument::Indented)) +
                             QStringLiteral("```");
            else {
                // No answer at all: say so instead of dumping the reply envelope as the "answer".
                r.success = false;
                r.error = QCoreApplication::translate("AgentService", "The agent returned no answer text.");
            }
        } else {
            r.error = agent_exec_explain_missing(result["error"].toString("Agent execution failed"));
        }

        agent_exec_log_run_finished(req_id, "agent", r.success, run_clock.elapsed(), r.error);
        emit self->agent_result(r);
        self->publish_agent_result(r, /*final=*/true);
    });
    return req_id;
}

// ── Streaming agent execution ─────────────────────────────────────────────────

QString AgentService::run_agent_streaming(const QString& query, const QJsonObject& config) {
    const QString req_id = QUuid::createUuid().toString(QUuid::WithoutBraces);

    auto& py = python::PythonRunner::instance();
    if (!py.is_available()) {
        AgentExecutionResult r;
        r.request_id = req_id;
        r.success = false;
        r.error = "Python not available";
        // Deferred: the caller stores the returned request id after this returns,
        // so a synchronous emit would be dropped by its request-id guard.
        QPointer<AgentService> unavailable_self = this;
        QMetaObject::invokeMethod(
            this,
            [unavailable_self, r]() {
                if (!unavailable_self)
                    return;
                emit unavailable_self->agent_stream_done(r);
                unavailable_self->publish_agent_result(r, /*final=*/true);
            },
            Qt::QueuedConnection);
        return req_id;
    }

    QJsonObject params;
    params["query"] = query;

    QJsonObject payload = build_payload("run", params, config);
    QByteArray payload_bytes = QJsonDocument(payload).toJson(QJsonDocument::Compact);
    LOG_INFO("AgentService", logf("Agent run started", {{"run", req_id.left(8)},
                                                        {"kind", "stream"},
                                                        {"model", agent_exec_payload_model(payload)},
                                                        {"query_chars", query.size()}}));
    // Run-scoped bridge token minted by build_payload — retired when the process
    // exits (the non-streaming path already does this in run_python_stdin).
    const QString run_token =
        payload.value("config").toObject().value("terminal_mcp_token").toString();

    QString python_path = py.python_path();
    QString script_path = py.scripts_dir() + "/agents/finagent_core/main.py";

    // The standard agent env + cwd, no console window, one process tree (cancel /
    // quit kill what the runtime started too) — see new_agent_process().
    auto* proc = new_agent_process();
    QPointer<AgentService> self = this;
    auto timer = std::make_shared<QElapsedTimer>();
    auto accumulated = std::make_shared<QString>();
    auto final_json_line = std::make_shared<QString>();
    auto done_emitted = std::make_shared<bool>(false);
    timer->start();
    active_runs_.insert(req_id, ActiveRun{proc, done_emitted});
    // Started from Agent Studio → notify on finish if the user has moved on.
    if (visible_agent_screens_ > 0)
        notify_runs_.insert(req_id);

    // Read stdout line by line as process writes
    connect(proc, &QProcess::readyReadStandardOutput, this,
            [self, proc, accumulated, final_json_line, done_emitted, req_id]() {
                if (!self)
                    return;
                while (proc->canReadLine()) {
                    const QString line = agent_stream_line(proc->readLine());
                    if (line.isEmpty())
                        continue;

                    if (line.startsWith('{')) {
                        // Final JSON result line — capture it for the finished handler
                        *final_json_line = line;
                    } else if (line.startsWith("TOKEN:")) {
                        QString token = agent_stream_text(line, QLatin1StringView("TOKEN:"));
                        *accumulated += token;
                        emit self->agent_stream_token(req_id, token);
                        self->publish_agent_token(req_id, token);
                    } else if (line.startsWith("THINKING:")) {
                        QString status = agent_stream_text(line, QLatin1StringView("THINKING:"));
                        emit self->agent_stream_thinking(req_id, status);
                        self->publish_agent_status(req_id, status);
                    } else if (line.startsWith("TOOL:")) {
                        QString status = "Tool: " + agent_stream_text(line, QLatin1StringView("TOOL:"));
                        emit self->agent_stream_thinking(req_id, status);
                        self->publish_agent_status(req_id, status);
                    } else if (line.startsWith("TOOL_RESULT:")) {
                        QString status = "Result: " + agent_stream_text(line, QLatin1StringView("TOOL_RESULT:"));
                        emit self->agent_stream_thinking(req_id, status);
                        self->publish_agent_status(req_id, status);
                    } else if (line.startsWith("DONE:")) {
                        // DONE carries the full cleaned response — use it if accumulated is empty
                        QString done_content = agent_stream_text(line, QLatin1StringView("DONE:"));
                        if (accumulated->trimmed().isEmpty() && !done_content.isEmpty())
                            *accumulated = done_content;
                    } else if (line.startsWith("ERROR:")) {
                        if (!*done_emitted) {
                            *done_emitted = true;
                            AgentExecutionResult r;
                            r.request_id = req_id;
                            r.success = false;
                            r.error = agent_exec_explain_missing(agent_stream_text(line, QLatin1StringView("ERROR:")));
                            emit self->agent_stream_done(r);
                            self->publish_agent_result(r, /*final=*/true);
                        }
                    }
                }
            });

    connect(
        proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
        [self, proc, accumulated, final_json_line, done_emitted, timer, req_id, run_token](int exit_code,
                                                                                           QProcess::ExitStatus status) {
            release_agent_tree(proc, status);
            mcp::TerminalMcpBridge::instance().end_run(run_token);
            int elapsed = timer->elapsed();

            // Drain any remaining stdout
            QString remaining = QString::fromUtf8(proc->readAllStandardOutput());
            QString stderr_str = QString::fromUtf8(proc->readAllStandardError());
            proc->deleteLater();

            if (!self)
                return;
            self->active_runs_.remove(req_id);
            if (*done_emitted)
                return;
            *done_emitted = true;

            // Scan remaining stdout for final JSON line (may not have been read yet)
            for (const QString& line : remaining.split('\n')) {
                QString t = line.trimmed();
                if (t.startsWith('{'))
                    *final_json_line = t;
            }

            AgentExecutionResult r;
            r.request_id = req_id;
            r.execution_time_ms = elapsed;

            QJsonDocument doc = QJsonDocument::fromJson(final_json_line->toUtf8());
            r.limitations = agent_result_limitations(doc.object());
            if (!doc.isNull() && doc.object()["success"].toBool()) {
                QString json_response = doc.object()["response"].toString();
                r.response = json_response.trimmed().isEmpty() ? accumulated->trimmed() : json_response;
                r.success = !r.response.isEmpty();
                if (!r.success)
                    r.error = QCoreApplication::translate("AgentService", "The agent returned no answer text.");
            } else if (!accumulated->trimmed().isEmpty()) {
                r.success = true;
                r.response = accumulated->trimmed();
            } else {
                r.success = false;
                r.error = exit_code != 0 ? agent_exec_explain_missing(stderr_str.left(500), stderr_str)
                                         : QStringLiteral("No response received");
                if (exit_code != 0)
                    LOG_ERROR("AgentService", logf("Streaming agent run failed",
                                                   {{"run", req_id.left(8)},
                                                    {"exit", exit_code},
                                                    {"duration_ms", elapsed},
                                                    {"error", stderr_str.trimmed().section(QLatin1Char('\n'), -1)}}));
            }

            agent_exec_log_run_finished(req_id, "stream", r.success, elapsed, r.error);
            emit self->agent_stream_done(r);
            self->publish_agent_result(r, /*final=*/true);
        });

    connect(proc, &QProcess::errorOccurred, this,
            [self, proc, done_emitted, req_id, run_token](QProcess::ProcessError e) {
                // Only a failed spawn has no finished() signal; a crash is reported
                // by the finished handler with the child's stderr attached.
                if (e != QProcess::FailedToStart)
                    return;
                mcp::TerminalMcpBridge::instance().end_run(run_token);
                QString err = proc->errorString();
                proc->deleteLater();
                if (!self)
                    return;
                self->active_runs_.remove(req_id);
                if (*done_emitted)
                    return;
                *done_emitted = true;
                LOG_ERROR("AgentService",
                          logf("Streaming agent process could not start", {{"run", req_id.left(8)}, {"error", err}}));
                AgentExecutionResult r;
                r.request_id = req_id;
                r.success = false;
                r.error = "Process error: " + err;
                emit self->agent_stream_done(r);
                self->publish_agent_result(r, /*final=*/true);
            });

    LOG_DEBUG("AgentService", QString("Starting streaming agent (%1 bytes payload)").arg(payload_bytes.size()));
    proc->start(python_path, {script_path, "--stdin", "--stream"});
    proc->write(payload_bytes);
    proc->closeWriteChannel();
    return req_id;
}

// ── Cancellation ─────────────────────────────────────────────────────────────

bool AgentService::cancel_run(const QString& request_id) {
    const auto it = active_runs_.constFind(request_id);
    if (it == active_runs_.cend())
        return false; // finished already, or not a streaming run
    const ActiveRun run = it.value();
    active_runs_.remove(request_id);
    auto* proc = qobject_cast<QProcess*>(run.proc.data());
    if (!proc || !run.done || *run.done)
        return false;

    // Claim the result first: the process-exit handlers see done == true and stay
    // silent, so the UI gets exactly one terminal event for this request.
    *run.done = true;
    LOG_INFO("AgentService", QString("Cancelling run [%1]").arg(request_id.left(8)));
    // Kill, not terminate: the child is a console-less python.exe, which ignores
    // WM_CLOSE on Windows — and the whole tree, so tool scripts / MCP stdio servers
    // the agent started go with it. The finished() handler still runs and retires
    // the bridge token / schedules the QProcess for deletion.
    kill_agent_tree(proc);

    AgentExecutionResult r;
    r.request_id = request_id;
    r.success = false;
    r.error = QString::fromLatin1(kCancelledError);
    emit agent_stream_done(r);
    publish_agent_result(r, /*final=*/true);
    return true;
}

// ── Query routing ────────────────────────────────────────────────────────────

QString AgentService::route_query(const QString& query) {
    QJsonObject params;
    params["query"] = query;

    const QString req_id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    LOG_INFO("AgentService", logf("Agent run started",
                                  {{"run", req_id.left(8)}, {"kind", "route"}, {"query_chars", query.size()}}));
    QPointer<AgentService> self = this;
    QElapsedTimer run_clock;
    run_clock.start();
    run_python_stdin("route_query", params, {}, [self, req_id, run_clock](bool ok, QJsonObject result) {
        if (!self)
            return;
        RoutingResult r;
        r.request_id = req_id;
        r.success = ok && result["success"].toBool(ok);
        r.agent_id = result["agent_id"].toString();
        r.intent = result["intent"].toString();
        r.confidence = result["confidence"].toDouble();
        r.config = result["config"].toObject();

        QJsonArray kw = result["matched_keywords"].toArray();
        for (const auto& k : kw)
            r.matched_keywords.append(k.toString());

        if (r.success)
            LOG_INFO("AgentService", logf("Agent run finished", {{"run", req_id.left(8)},
                                                                 {"kind", "route"},
                                                                 {"ok", true},
                                                                 {"duration_ms", run_clock.elapsed()},
                                                                 {"agent", r.agent_id},
                                                                 {"intent", r.intent}}));
        else
            agent_exec_log_run_finished(req_id, "route", false, run_clock.elapsed(),
                                        result["error"].toString(QStringLiteral("Routing failed")));

        emit self->routing_result(r);
        self->publish_routing_result(r);
    });
    return req_id;
}

// ── Team execution ───────────────────────────────────────────────────────────

QString AgentService::run_team(const QString& query, const QJsonObject& team_config) {
    const QString req_id = QUuid::createUuid().toString(QUuid::WithoutBraces);

    auto& py = python::PythonRunner::instance();
    if (!py.is_available()) {
        AgentExecutionResult r;
        r.request_id = req_id;
        r.success = false;
        r.error = "Python not available";
        // Deferred: the caller stores the returned request id after this returns,
        // so a synchronous emit would be dropped by its request-id guard.
        QPointer<AgentService> unavailable_self = this;
        QMetaObject::invokeMethod(
            this,
            [unavailable_self, r]() {
                if (!unavailable_self)
                    return;
                emit unavailable_self->agent_stream_done(r);
                unavailable_self->publish_agent_result(r, /*final=*/true);
            },
            Qt::QueuedConnection);
        return req_id;
    }

    QJsonObject params;
    params["query"] = query;

    // Every member runs under its own tool policy, as it does alone, and so gets a
    // bridge token of its own; the leader only hands out work.
    QStringList run_tokens;
    QJsonArray members;
    for (const auto& m : team_config["members"].toArray()) {
        const QJsonObject member = prepare_agent_config(m.toObject());
        run_tokens.append(member.value("terminal_mcp_token").toString());
        members.append(member);
    }
    QJsonObject team = team_config;
    team["members"] = members;
    params["team_config"] = team;

    // Promote coordinator model to active_llm so Python resolves it correctly
    QJsonObject coord_config;
    coord_config["terminal_tools_enabled"] = false;
    if (team_config.contains("model"))
        coord_config["model"] = team_config["model"];

    QJsonObject payload = build_payload("run_team", params, coord_config);
    QByteArray payload_bytes = QJsonDocument(payload).toJson(QJsonDocument::Compact);
    LOG_INFO("AgentService", logf("Agent run started", {{"run", req_id.left(8)},
                                                        {"kind", "team"},
                                                        {"model", agent_exec_payload_model(payload)},
                                                        {"members", members.size()},
                                                        {"query_chars", query.size()}}));
    // The members' bridge tokens are retired on process exit.
    const auto end_runs = [run_tokens]() {
        for (const QString& token : run_tokens)
            mcp::TerminalMcpBridge::instance().end_run(token);
    };

    QString python_path = py.python_path();
    QString script_path = py.scripts_dir() + "/agents/finagent_core/main.py";

    // The standard agent env + cwd, no console window, one process tree (cancel /
    // quit kill what the runtime started too) — see new_agent_process().
    auto* proc = new_agent_process();
    QPointer<AgentService> self = this;
    auto timer = std::make_shared<QElapsedTimer>();
    auto accumulated = std::make_shared<QString>();
    auto final_json = std::make_shared<QString>();
    auto done_emitted = std::make_shared<bool>(false);
    timer->start();
    active_runs_.insert(req_id, ActiveRun{proc, done_emitted});
    // Started from Agent Studio → notify on finish if the user has moved on.
    if (visible_agent_screens_ > 0)
        notify_runs_.insert(req_id);

    connect(proc, &QProcess::readyReadStandardOutput, this,
            [self, proc, accumulated, final_json, done_emitted, req_id]() {
                if (!self)
                    return;
                while (proc->canReadLine()) {
                    const QString line = agent_stream_line(proc->readLine());
                    if (line.isEmpty())
                        continue;

                    if (line.startsWith('{')) {
                        *final_json = line;
                    } else if (line.startsWith("TOKEN:")) {
                        QString token = agent_stream_text(line, QLatin1StringView("TOKEN:"));
                        *accumulated += token;
                        emit self->agent_stream_token(req_id, token);
                        self->publish_agent_token(req_id, token);
                    } else if (line.startsWith("THINKING:")) {
                        QString status = agent_stream_text(line, QLatin1StringView("THINKING:"));
                        emit self->agent_stream_thinking(req_id, status);
                        self->publish_agent_status(req_id, status);
                    } else if (line.startsWith("TOOL:")) {
                        QString status = "Tool: " + agent_stream_text(line, QLatin1StringView("TOOL:"));
                        emit self->agent_stream_thinking(req_id, status);
                        self->publish_agent_status(req_id, status);
                    } else if (line.startsWith("TOOL_RESULT:")) {
                        QString status = "Result: " + agent_stream_text(line, QLatin1StringView("TOOL_RESULT:"));
                        emit self->agent_stream_thinking(req_id, status);
                        self->publish_agent_status(req_id, status);
                    } else if (line.startsWith("DONE:")) {
                        QString done_content = agent_stream_text(line, QLatin1StringView("DONE:"));
                        if (accumulated->trimmed().isEmpty() && !done_content.isEmpty())
                            *accumulated = done_content;
                    } else if (line.startsWith("ERROR:")) {
                        if (!*done_emitted) {
                            *done_emitted = true;
                            AgentExecutionResult r;
                            r.request_id = req_id;
                            r.success = false;
                            r.error = agent_exec_explain_missing(agent_stream_text(line, QLatin1StringView("ERROR:")));
                            emit self->agent_stream_done(r);
                            self->publish_agent_result(r, /*final=*/true);
                        }
                    }
                }
            });

    connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [self, proc, accumulated, final_json, done_emitted, timer, req_id, end_runs](int exit_code,
                                                                                         QProcess::ExitStatus status) {
                release_agent_tree(proc, status);
                end_runs();
                int elapsed = timer->elapsed();
                QString remaining = QString::fromUtf8(proc->readAllStandardOutput());
                QString stderr_str = QString::fromUtf8(proc->readAllStandardError());
                proc->deleteLater();

                if (!self)
                    return;
                self->active_runs_.remove(req_id);
                if (*done_emitted)
                    return;
                *done_emitted = true;

                for (const QString& line : remaining.split('\n')) {
                    QString t = line.trimmed();
                    if (t.startsWith('{'))
                        *final_json = t;
                }

                AgentExecutionResult r;
                r.request_id = req_id;
                r.execution_time_ms = elapsed;

                QJsonDocument doc = QJsonDocument::fromJson(final_json->toUtf8());
                r.limitations = agent_result_limitations(doc.object());
                if (!doc.isNull() && doc.object()["success"].toBool()) {
                    QString json_response = doc.object()["response"].toString();
                    r.response = json_response.trimmed().isEmpty() ? accumulated->trimmed() : json_response;
                    r.success = !r.response.isEmpty();
                    if (!r.success)
                        r.error = QCoreApplication::translate("AgentService", "The agent returned no answer text.");
                } else if (!accumulated->trimmed().isEmpty()) {
                    r.success = true;
                    r.response = accumulated->trimmed();
                } else {
                    r.success = false;
                    r.error = exit_code != 0 ? agent_exec_explain_missing(stderr_str.left(500), stderr_str)
                                             : QStringLiteral("No response from team");
                    if (exit_code != 0)
                        LOG_ERROR("AgentService",
                                  logf("Team run failed", {{"run", req_id.left(8)},
                                                           {"exit", exit_code},
                                                           {"duration_ms", elapsed},
                                                           {"error", stderr_str.trimmed().section(QLatin1Char('\n'), -1)}}));
                }

                agent_exec_log_run_finished(req_id, "team", r.success, elapsed, r.error);
                emit self->agent_stream_done(r);
                self->publish_agent_result(r, /*final=*/true);
            });

    connect(
        proc, &QProcess::errorOccurred, this, [self, proc, done_emitted, req_id, end_runs](QProcess::ProcessError e) {
            // Only a failed spawn has no finished() signal (see run_agent_streaming).
            if (e != QProcess::FailedToStart)
                return;
            end_runs();
            QString err = proc->errorString();
            proc->deleteLater();
            if (!self)
                return;
            self->active_runs_.remove(req_id);
            if (*done_emitted)
                return;
            *done_emitted = true;
            LOG_ERROR("AgentService", logf("Team process could not start", {{"run", req_id.left(8)}, {"error", err}}));
            AgentExecutionResult r;
            r.request_id = req_id;
            r.success = false;
            r.error = "Process error: " + err;
            emit self->agent_stream_done(r);
            self->publish_agent_result(r, /*final=*/true);
        });

    LOG_DEBUG(
        "AgentService",
        QString("Starting team stream (%1 bytes payload, %2 members)").arg(payload_bytes.size()).arg(members.size()));
    proc->start(python_path, {script_path, "--stdin", "--stream"});
    proc->write(payload_bytes);
    proc->closeWriteChannel();
    return req_id;
}

// ── Workflow execution ───────────────────────────────────────────────────────

QString AgentService::run_agent_structured(const QString& query, const QJsonObject& config,
                                           const QString& output_model) {
    const QString req_id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    LOG_DEBUG("AgentService", logf("Running structured agent", {{"run", req_id.left(8)},
                                                                 {"output_model", output_model},
                                                                 {"query_chars", query.size()}}));
    QJsonObject params;
    params["query"] = query;
    params["output_model"] = output_model;

    QPointer<AgentService> self = this;
    run_python_stdin("run_structured", params, config, [self, req_id](bool ok, QJsonObject result) {
        if (!self)
            return;
        AgentExecutionResult r;
        r.request_id = req_id;
        r.success = ok && result["success"].toBool(ok);
        r.execution_time_ms = result["execution_time_ms"].toInt();
        r.limitations = agent_result_limitations(result);
        if (result.contains("response")) {
            r.response = result["response"].toString();
        } else if (result.contains("data")) {
            // run_structured answers {"success","model","data","valid"}: show the
            // structured object itself, not the whole envelope.
            const QJsonValue data = result["data"];
            const QByteArray json = data.isArray() ? QJsonDocument(data.toArray()).toJson(QJsonDocument::Indented)
                                                   : QJsonDocument(data.toObject()).toJson(QJsonDocument::Indented);
            r.response = QStringLiteral("```json\n") + QString::fromUtf8(json) + QStringLiteral("```");
            if (data.isObject()) {
                r.structured_model = result["model"].toString();
                r.structured_data = data.toObject();
                r.structured_valid = result["valid"].toBool(true);
            }
            if (result.contains("valid") && !result["valid"].toBool(true))
                r.response += QStringLiteral("\n\n") +
                              QCoreApplication::translate("AgentService",
                                                          "Note: the output did not pass validation against the "
                                                          "%1 model.")
                                  .arg(result["model"].toString());
        }
        r.error = agent_exec_explain_missing(result["error"].toString());
        if (r.success && !result.contains("response") && !result.contains("data")) {
            // No answer at all: say so instead of dumping the reply envelope as the "answer".
            r.success = false;
            r.error = QCoreApplication::translate("AgentService", "The agent returned no answer text.");
        }
        // A parse/validation failure carries the model's raw answer — show it
        // under the error instead of dropping it.
        const QString raw = result["raw_response"].toString();
        if (!r.success && !raw.isEmpty())
            r.error += QStringLiteral("\n\n") + QCoreApplication::translate("AgentService", "Raw response:") +
                       QStringLiteral("\n") + raw;
        emit self->agent_result(r);
        self->publish_agent_result(r, /*final=*/true);
    });
    return req_id;
}

// ── Routed query execution ───────────────────────────────────────────────────

QString AgentService::execute_routed_query(const QString& query, const QJsonObject& config, const QString& session_id) {
    const QString req_id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    LOG_INFO("AgentService", logf("Agent run started",
                                  {{"run", req_id.left(8)}, {"kind", "routed"}, {"query_chars", query.size()}}));
    QJsonObject params;
    params["query"] = query;
    if (!session_id.isEmpty())
        params["session_id"] = session_id;

    QPointer<AgentService> self = this;
    QElapsedTimer run_clock;
    run_clock.start();
    run_python_stdin("execute_query", params, config, [self, req_id, run_clock](bool ok, QJsonObject result) {
        if (!self)
            return;
        AgentExecutionResult r;
        // Without an id every idle panel (empty pending id) took this result as its own.
        r.request_id = req_id;
        r.success = ok && result["success"].toBool(ok);
        r.execution_time_ms = result["execution_time_ms"].toInt();
        r.limitations = agent_result_limitations(result);
        r.response = result["response"].toString();
        r.error = agent_exec_explain_missing(result["error"].toString());
        if (r.success && !result.contains("response")) {
            // No answer at all: say so instead of dumping the reply envelope as the "answer".
            r.success = false;
            r.error = QCoreApplication::translate("AgentService", "The agent returned no answer text.");
        }
        agent_exec_log_run_finished(req_id, "routed", r.success, run_clock.elapsed(), r.error);
        emit self->agent_result(r);
        self->publish_agent_result(r, /*final=*/true);
    });
    return req_id;
}

// ── Agentic Mode ─────────────────────────────────────────────────────────────
// Spawns a streaming Python subprocess that runs an AgenticRunner. Events
// arrive as AGENTIC_EVENT: <json> lines on stdout; each is forwarded to the
// `task_event` signal and DataHub topic `task:event:<task_id>`.

QString AgentService::run_agentic_streaming(const QString& action, const QJsonObject& params, const QJsonObject& config,
                                            const QString& known_task_id) {
    const QString req_id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    LOG_DEBUG("AgentService",
              QString("Agentic streaming [%1] action=%2 task=%3").arg(req_id.left(8), action, known_task_id.left(8)));

    auto& py = python::PythonRunner::instance();
    if (!py.is_available()) {
        QJsonObject evt{{"kind", "error"}, {"task_id", known_task_id}, {"error", "Python not available"}};
        publish_task_event(known_task_id, evt);
        return req_id;
    }

    QJsonObject payload = build_payload(action, params, config);
    QByteArray payload_bytes = QJsonDocument(payload).toJson(QJsonDocument::Compact);
    // Run-scoped bridge token minted by build_payload — retired on process exit.
    const QString run_token =
        payload.value("config").toObject().value("terminal_mcp_token").toString();

    QString python_path = py.python_path();
    QString script_path = py.scripts_dir() + "/agents/finagent_core/main.py";

    // The standard agent env + cwd, no console window, one process tree (cancel /
    // quit kill what the runtime started too) — see new_agent_process().
    auto* proc = new_agent_process();

    QPointer<AgentService> self = this;
    auto resolved_task_id = std::make_shared<QString>(known_task_id);
    auto done_emitted = std::make_shared<bool>(false);

    // Streaming line reader: parse only AGENTIC_EVENT: <json>; ignore other
    // lines (the Python wrapper still emits "thinking ..." / "done" via
    // stream_print which we don't need to surface here).
    connect(proc, &QProcess::readyReadStandardOutput, this, [self, proc, resolved_task_id, done_emitted, req_id]() {
        if (!self)
            return;
        static const QString kPrefix = QStringLiteral("AGENTIC_EVENT:");
        while (proc->canReadLine()) {
            QString line = QString::fromUtf8(proc->readLine()).trimmed();
            if (!line.startsWith(kPrefix))
                continue;
            QString rest = line.mid(kPrefix.length()).trimmed();
            QJsonDocument doc = QJsonDocument::fromJson(rest.toUtf8());
            if (!doc.isObject()) {
                LOG_DEBUG("AgentService", logf("Unparseable agent task event line dropped",
                                               {{"task", resolved_task_id->left(8)}, {"bytes", rest.size()}}));
                continue;
            }
            QJsonObject evt = doc.object();
            // Adopt the task_id from the first event that carries one
            // (start_task scenario; resume_task already has it).
            QString tid = evt.value(QStringLiteral("task_id")).toString();
            if (tid.isEmpty())
                tid = *resolved_task_id;
            else
                *resolved_task_id = tid;
            // Tag with the C++ correlator so UI panels can match.
            evt["request_id"] = req_id;
            self->publish_task_event(tid, evt);
            if (agent_exec_run_ending_kind(evt.value(QStringLiteral("kind")).toString()))
                *done_emitted = true;
        }
    });

    connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [self, proc, resolved_task_id, done_emitted, req_id, run_token](int exit_code, QProcess::ExitStatus status) {
                release_agent_tree(proc, status);
                mcp::TerminalMcpBridge::instance().end_run(run_token);
                QString stderr_str = QString::fromUtf8(proc->readAllStandardError());
                // Drain any remaining stdout in case the last events arrived
                // in the same chunk as exit.
                QString remaining = QString::fromUtf8(proc->readAllStandardOutput());
                static const QString kPrefix = QStringLiteral("AGENTIC_EVENT:");
                for (const QString& raw : remaining.split('\n')) {
                    QString line = raw.trimmed();
                    if (!line.startsWith(kPrefix))
                        continue;
                    QString rest = line.mid(kPrefix.length()).trimmed();
                    QJsonDocument doc = QJsonDocument::fromJson(rest.toUtf8());
                    if (!doc.isObject()) {
                        LOG_DEBUG("AgentService", logf("Unparseable agent task event line dropped",
                                                       {{"task", resolved_task_id->left(8)}, {"bytes", rest.size()}}));
                        continue;
                    }
                    QJsonObject evt = doc.object();
                    QString tid = evt.value(QStringLiteral("task_id")).toString();
                    if (tid.isEmpty())
                        tid = *resolved_task_id;
                    else
                        *resolved_task_id = tid;
                    evt["request_id"] = req_id;
                    if (self)
                        self->publish_task_event(tid, evt);
                    if (agent_exec_run_ending_kind(evt.value(QStringLiteral("kind")).toString()))
                        *done_emitted = true;
                }
                proc->deleteLater();
                if (!self)
                    return;
                // If the subprocess died without emitting a run-ending event
                // (terminal, or paused / question / budget_stop), synthesise an
                // error event so UI can clean up.
                if (!*done_emitted) {
                    LOG_ERROR("AgentService",
                              logf("Agent task process exited without a result",
                                   {{"task", resolved_task_id->left(8)},
                                    {"exit", exit_code},
                                    {"error", stderr_str.trimmed().section(QLatin1Char('\n'), -1)}}));
                    QJsonObject evt{{"kind", "error"},
                                    {"task_id", *resolved_task_id},
                                    {"request_id", req_id},
                                    {"error", exit_code != 0
                                                  ? stderr_str.left(500)
                                                  : QStringLiteral("Subprocess exited without terminal event")}};
                    self->publish_task_event(*resolved_task_id, evt);
                }
            });

    connect(proc, &QProcess::errorOccurred, this,
            [self, proc, resolved_task_id, done_emitted, req_id, run_token](QProcess::ProcessError e) {
                // Only a failed spawn has no finished() signal; a crash is
                // reported by the finished handler (with stderr).
                if (e != QProcess::FailedToStart)
                    return;
                mcp::TerminalMcpBridge::instance().end_run(run_token);
                QString err = proc->errorString();
                proc->deleteLater();
                if (!self || *done_emitted)
                    return;
                *done_emitted = true;
                LOG_ERROR("AgentService", logf("Agent task process could not start",
                                               {{"task", resolved_task_id->left(8)}, {"error", err}}));
                QJsonObject evt{{"kind", "error"},
                                {"task_id", *resolved_task_id},
                                {"request_id", req_id},
                                {"error", QStringLiteral("Process error: ") + err}};
                self->publish_task_event(*resolved_task_id, evt);
            });

    proc->start(python_path, {script_path, "--stdin", "--stream"});
    proc->write(payload_bytes);
    proc->closeWriteChannel();
    return req_id;
}

QString AgentService::start_task(const QString& query, const QJsonObject& config) {
    QJsonObject params;
    params["query"] = query;
    return run_agentic_streaming(QStringLiteral("agentic_start_task"), params, config);
}

namespace {
/// The stored task config minus everything that is minted per run. Python
/// never persists credentials or bridge wiring (AgenticRunner strips them), but
/// `model` IS kept without its key — dropping it here makes build_payload
/// re-resolve a model WITH credentials (agent profile, else the active LLM),
/// exactly as when the task was started.
QJsonObject agent_svc_resume_config(const QJsonObject& task_config) {
    QJsonObject cfg = task_config;
    cfg.remove(QStringLiteral("model"));
    cfg.remove(QStringLiteral("terminal_tools"));
    for (const QString& k : cfg.keys()) {
        if (k.startsWith(QLatin1String("terminal_mcp_")))
            cfg.remove(k);
    }
    return cfg;
}
} // namespace

QString AgentService::resume_task(const QString& task_id, const QJsonObject& task_config) {
    QJsonObject params;
    params["task_id"] = task_id;
    return run_agentic_streaming(QStringLiteral("agentic_resume_task"), params, agent_svc_resume_config(task_config),
                                 task_id);
}

QString AgentService::reply_to_question(const QString& task_id, const QString& answer, const QJsonObject& task_config) {
    QJsonObject params;
    params["task_id"] = task_id;
    params["answer"] = answer;
    return run_agentic_streaming(QStringLiteral("agentic_reply_question"), params, agent_svc_resume_config(task_config),
                                 task_id);
}

// ── Scheduled recurring tasks ────────────────────────────────────────────────

QString AgentService::schedule_create_task(const QString& name, const QString& query, const QString& schedule_expr,
                                           const QJsonObject& config, bool start_now) {
    const QString req_id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QJsonObject params;
    params["name"] = name;
    params["query"] = query;
    params["schedule"] = schedule_expr;
    params["schedule_config"] = config;
    params["start_now"] = start_now;
    QPointer<AgentService> self = this;
    run_python_stdin(QStringLiteral("agentic_schedule_create"), params, {}, [self](bool ok, QJsonObject result) {
        if (!self)
            return;
        // A rejected schedule ("Invalid schedule: …") is {"success": false} with
        // exit 0 — it must not be reported as created.
        if (ok && result.value("success").toBool(true)) {
            emit self->schedule_created(result.value("schedule_id").toString());
            // Python reports the earliest due time across all schedules, so the
            // new one (start_now included) arms the timer without a re-list.
            self->apply_schedule_due(static_cast<qint64>(result.value("next_run_epoch_ms").toDouble()));
        } else {
            emit self->error_occurred("schedule_create", result["error"].toString());
        }
    });
    return req_id;
}

QString AgentService::schedule_list() {
    const QString req_id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QPointer<AgentService> self = this;
    run_python_stdin(QStringLiteral("agentic_schedule_list"), {}, {}, [self](bool ok, QJsonObject result) {
        if (!self)
            return;
        if (ok) {
            const QJsonArray schedules = result.value("schedules").toArray();
            // Every listing re-syncs the due-time timer (create / enable /
            // disable / delete all end in a list), so it always reflects the DB.
            self->apply_schedule_due(static_cast<qint64>(result.value("next_run_epoch_ms").toDouble()));
            emit self->schedules_listed(schedules);
        } else {
            emit self->error_occurred("schedule_list", result["error"].toString());
        }
    });
    return req_id;
}

QString AgentService::delete_task(const QString& task_id) {
    const QString req_id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QJsonObject params;
    params["task_id"] = task_id;
    // "delete_task" removes the record via the state manager; "agentic_cancel_task"
    // only sets a cooperative stop signal and leaves the row behind.
    run_python_stdin(QStringLiteral("delete_task"), params, {}, [](bool, QJsonObject) {});
    return req_id;
}

QString AgentService::schedule_delete(const QString& schedule_id) {
    const QString req_id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QJsonObject params;
    params["schedule_id"] = schedule_id;
    QPointer<AgentService> self = this;
    run_python_stdin(QStringLiteral("agentic_schedule_delete"), params, {}, [self, schedule_id](bool ok, QJsonObject) {
        if (!self || !ok)
            return;
        emit self->schedule_deleted(schedule_id);
        self->schedule_list(); // refresh listeners and disarm the tick timer if that was the last one
    });
    return req_id;
}

QString AgentService::schedule_set_enabled(const QString& schedule_id, bool enabled) {
    const QString req_id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QJsonObject params;
    params["schedule_id"] = schedule_id;
    params["enabled"] = enabled;
    QPointer<AgentService> self = this;
    // Re-list on success: schedules_listed is the only completion signal the UI
    // gets, and listing also re-arms / disarms the tick timer.
    run_python_stdin(QStringLiteral("agentic_schedule_set_enabled"), params, {}, [self](bool ok, QJsonObject) {
        if (self && ok)
            self->schedule_list();
    });
    return req_id;
}

void AgentService::tick_schedules() {
    if (schedule_tick_in_flight_)
        return;
    schedule_tick_in_flight_ = true;
    QPointer<AgentService> self = this;
    run_python_stdin(QStringLiteral("agentic_schedule_tick"), {}, {}, [self](bool ok, QJsonObject result) {
        if (!self)
            return;
        self->schedule_tick_in_flight_ = false;
        if (!ok) {
            // Keep the schedule alive: retry on the safety re-check instead of
            // dropping it (a transient Python failure must not stop a cadence).
            LOG_WARN("AgentService", "Schedule tick failed: " + result.value("error").toString().left(200));
            self->next_schedule_due_ms_ = QDateTime::currentMSecsSinceEpoch() + qint64{60} * 1000;
            self->rearm_schedule_timer();
            return;
        }
        const QJsonArray due = result.value("due").toArray();
        for (const auto& v : due) {
            QJsonObject row = v.toObject();
            const QString sid = row.value("id").toString();
            const QString name = row.value("name").toString();
            const QString query = row.value("query").toString();
            const QJsonObject cfg = row.value("config").toObject();
            // Fire as a normal agentic task — streaming
            // events route through task:event:* like manual
            // starts. The schedule's id/name is forwarded so
            // UI can correlate the task with its trigger.
            const QString task_req = self->start_task(query, cfg);
            emit self->scheduled_task_fired(sid, name, task_req);
        }
        self->apply_schedule_due(static_cast<qint64>(result.value("next_run_epoch_ms").toDouble()));
    });
}

// Longest single sleep. The timer is re-armed from the cached due time when it
// wakes early, WITHOUT spawning Python, so this only bounds drift from sleep /
// clock changes; it never costs a process.
static constexpr qint64 kScheduleRecheckMs = 15LL * 60 * 1000;

void AgentService::apply_schedule_due(qint64 next_due_ms) {
    next_schedule_due_ms_ = next_due_ms > 0 ? next_due_ms : 0;
    rearm_schedule_timer();
}

void AgentService::rearm_schedule_timer() {
    if (!schedule_timer_) {
        schedule_timer_ = new QTimer(this);
        schedule_timer_->setSingleShot(true);
        QPointer<AgentService> self = this;
        connect(schedule_timer_, &QTimer::timeout, this, [self]() {
            if (self)
                self->on_schedule_timer();
        });
    }
    if (next_schedule_due_ms_ <= 0) {
        schedule_timer_->stop();
        return;
    }
    const qint64 delay =
        std::clamp<qint64>(next_schedule_due_ms_ - QDateTime::currentMSecsSinceEpoch(), 0, kScheduleRecheckMs);
    schedule_timer_->start(static_cast<int>(delay));
}

void AgentService::on_schedule_timer() {
    if (next_schedule_due_ms_ <= 0)
        return;
    // Agentic Mode switched off since the timer was armed: fire nothing. The
    // schedules stay in the DB; initialize_deferred / the AGENTIC tab re-arm
    // them once it is back on.
    if (!agentic_mode_enabled()) {
        apply_schedule_due(0);
        return;
    }
    // Woke for the periodic re-check rather than a due schedule: re-arm from
    // the cached time, no Python. (1 s slack absorbs timer coarseness.)
    if (QDateTime::currentMSecsSinceEpoch() + 1000 < next_schedule_due_ms_) {
        rearm_schedule_timer();
        return;
    }
    tick_schedules();
}

// ── Library inspection (Phase 3 management UI) ───────────────────────────────

QString AgentService::skills_list() {
    const QString req_id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QPointer<AgentService> self = this;
    run_python_stdin(QStringLiteral("agentic_skills_list"), {}, {}, [self](bool ok, QJsonObject result) {
        if (!self)
            return;
        if (!ok || !result.value("success").toBool(true)) {
            // Said, not swallowed: the Libraries dialog shows it with RETRY.
            emit self->error_occurred("skills_list", result.value("error").toString("Skill listing failed"));
            return;
        }
        emit self->skills_listed(result.value("skills").toArray());
    });
    return req_id;
}

QString AgentService::skill_delete(const QString& skill_id) {
    const QString req_id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QJsonObject p;
    p["skill_id"] = skill_id;
    run_python_stdin(QStringLiteral("agentic_skill_delete"), p, {}, [](bool, QJsonObject) {});
    return req_id;
}

QString AgentService::archival_list(const QString& user_id, const QString& type) {
    const QString req_id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QJsonObject p;
    if (!user_id.isEmpty())
        p["user_id"] = user_id;
    if (!type.isEmpty())
        p["type"] = type;
    QPointer<AgentService> self = this;
    run_python_stdin(QStringLiteral("agentic_memory_list"), p, {}, [self](bool ok, QJsonObject result) {
        if (!self)
            return;
        if (!ok || !result.value("success").toBool(true)) {
            emit self->error_occurred("archival_list", result.value("error").toString("Memory listing failed"));
            return;
        }
        emit self->archival_listed(result.value("memories").toArray());
    });
    return req_id;
}

QString AgentService::archival_delete(const QString& memory_id) {
    const QString req_id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QJsonObject p;
    p["memory_id"] = memory_id;
    run_python_stdin(QStringLiteral("agentic_memory_delete"), p, {}, [](bool, QJsonObject) {});
    return req_id;
}

QString AgentService::reflexion_list() {
    const QString req_id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QPointer<AgentService> self = this;
    run_python_stdin(QStringLiteral("agentic_reflexion_list"), {}, {}, [self](bool ok, QJsonObject result) {
        if (!self)
            return;
        if (!ok || !result.value("success").toBool(true)) {
            emit self->error_occurred("reflexion_list", result.value("error").toString("Reflexion listing failed"));
            return;
        }
        emit self->reflexion_listed(result.value("reflections").toArray());
    });
    return req_id;
}

QString AgentService::pause_task(const QString& task_id) {
    const QString req_id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QJsonObject params;
    params["task_id"] = task_id;
    QPointer<AgentService> self = this;
    run_python_stdin(QStringLiteral("agentic_pause_task"), params, {},
                     [self, task_id, req_id](bool ok, QJsonObject result) {
                         if (!self || !ok)
                             return;
                         QJsonObject evt{{"kind", "control_ack"},
                                         {"task_id", task_id},
                                         {"request_id", req_id},
                                         {"signal", result.value("signal").toString("pause_requested")}};
                         emit self->task_event(task_id, evt);
                     });
    return req_id;
}

QString AgentService::cancel_task(const QString& task_id) {
    const QString req_id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QJsonObject params;
    params["task_id"] = task_id;
    QPointer<AgentService> self = this;
    run_python_stdin(QStringLiteral("agentic_cancel_task"), params, {},
                     [self, task_id, req_id](bool ok, QJsonObject result) {
                         if (!self || !ok)
                             return;
                         QJsonObject evt{{"kind", "control_ack"},
                                         {"task_id", task_id},
                                         {"request_id", req_id},
                                         {"signal", result.value("signal").toString("cancel_requested")}};
                         emit self->task_event(task_id, evt);
                     });
    return req_id;
}

QString AgentService::list_tasks(const QString& status_filter, int limit) {
    const QString req_id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QJsonObject params;
    if (!status_filter.isEmpty())
        params["status"] = status_filter;
    params["limit"] = limit;
    QPointer<AgentService> self = this;
    run_python_stdin(QStringLiteral("list_tasks"), params, {}, [self](bool ok, QJsonObject result) {
        if (!self)
            return;
        if (ok && result.value("success").toBool(true))
            emit self->tasks_listed(result.value("tasks").toArray());
        else
            emit self->error_occurred("list_tasks", result["error"].toString());
    });
    return req_id;
}

QString AgentService::get_task(const QString& task_id) {
    const QString req_id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QJsonObject params;
    params["task_id"] = task_id;
    QPointer<AgentService> self = this;
    run_python_stdin(QStringLiteral("get_task"), params, {}, [self](bool ok, QJsonObject result) {
        if (!self)
            return;
        if (ok && result.value("success").toBool(true))
            emit self->task_loaded(result.value("task").toObject());
        else
            emit self->error_occurred("get_task", result["error"].toString());
    });
    return req_id;
}

} // namespace fincept::services
