// src/services/agents/AgentTypes.h
#pragma once
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

namespace fincept::services {

// ── View modes for the Agent Config screen ──────────────────────────────────

enum class AgentViewMode { Agents, Create, Teams, Workflows, Planner, Tools, Chat, System, Agentic };

// ── Agent discovery ─────────────────────────────────────────────────────────

struct AgentInfo {
    QString id;
    QString name;
    QString description;
    QString category;
    QStringList capabilities;
    QString provider;
    QString version;
    QJsonObject config; // full config payload
};

struct AgentCategory {
    QString name;
    int count = 0;
};

// ── Execution results ───────────────────────────────────────────────────────

struct AgentExecutionResult {
    bool success = false;
    QString response;
    QString error;
    int execution_time_ms = 0;
    QString request_id; // set by AgentService; panels guard on this to avoid cross-contamination
    // Structured runs (run_structured): the output model ("trade_signal", …) and
    // the parsed object, for a laid-out view. `response` keeps the JSON text for
    // copy / export. Empty model = a plain text answer.
    QString structured_model;
    QJsonObject structured_data;
    bool structured_valid = true;
    // What the run had to do without: a tool that is not installed, an MCP server
    // that did not start. The answer was written without it, so they are shown together.
    QStringList limitations;

    /// The answer as a panel shows it: `response`, with the limitations quoted below.
    QString display_text() const {
        QString text = response;
        if (response.trimmed().isEmpty())
            return text;
        for (const QString& limitation : limitations)
            text += QStringLiteral("\n\n> ") + limitation;
        return text;
    }
};

// ── Routing ─────────────────────────────────────────────────────────────────

struct RoutingResult {
    bool success = false;
    QString agent_id;
    QString intent;
    double confidence = 0.0;
    QStringList matched_keywords;
    QJsonObject config;
    QString request_id; // matches the run_agent call that triggered this routing
};

// ── System info ─────────────────────────────────────────────────────────────

struct AgentSystemInfo {
    QString version;
    QString framework;
    QJsonObject capabilities; // providers, tools, vectordbs, embedders, output_models
    QStringList features;
};

// ── Tools ───────────────────────────────────────────────────────────────────

struct AgentToolsInfo {
    QJsonObject tools; // category -> [tool names]
    QStringList categories;
    int total_count = 0;
};

// ── Models ──────────────────────────────────────────────────────────────────

struct AgentModelsInfo {
    QStringList providers;
    int count = 0;
};

// ── Team configuration ──────────────────────────────────────────────────────

struct TeamMember {
    QString agent_id;
    QString name;
    QString role;
    QJsonObject model_config;
    QStringList tools;
    QString instructions;
};

struct TeamConfig {
    QString name;
    QString mode; // "coordinate", "route", "collaborate"
    QVector<TeamMember> members;
    QJsonObject coordinator_model;
    bool show_member_responses = false;
    int leader_index = 0;
};

// ── Execution plan ──────────────────────────────────────────────────────────

struct PlanStep {
    QString id;
    QString name;
    QString step_type;
    QJsonObject config;
    QStringList dependencies;
    QString status; // "pending", "running", "completed", "failed"
    QString result;
    QString error;
};

struct ExecutionPlan {
    QString id;
    QString name;
    QString description;
    QVector<PlanStep> steps;
    QString status;
    bool is_complete = false;
    bool has_failed = false;
    QString request_id;
};

} // namespace fincept::services
