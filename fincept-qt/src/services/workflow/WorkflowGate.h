#pragma once
// WorkflowGate — what a connection of a workflow really carries, and whether a node that moves
// money may run.
//
// The executor starts a node as soon as ANY of its inputs delivered data. That suits a report and
// is wrong for an order: Quote -> Place Order wired beside Risk Check [Pass] -> Place Order sent
// the order on the quote alone after the check had failed. So a node that can move money runs only
// when every gate in front of it let the data through, however indirectly it is connected:
//
//   * a gate that failed, was skipped, chose its other output, is disabled, or was not part of the
//     run ("Execute From Here") blocks it;
//   * the block travels through the nodes in between (Quote + failed check -> Set Variable -> order);
//   * Merge is the explicit "either of these": it is clean when one of its inputs is;
//   * Error Handler is the explicit "also when it failed": it takes failures, not blocks.
//
// Nodes that move no money run exactly as before. Pure (Qt Core + NodeEditorTypes.h), any thread.

#include "screens/node_editor/NodeEditorTypes.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

namespace fincept::workflow::wf_gate {

/// A connection as a run sees it, once disabled nodes are bridged out of the graph.
struct RunEdge : EdgeDef {
    QString disabled_gate; ///< id of a disabled gate this connection used to go through; empty = none
};

struct RunGraph {
    QStringList order; ///< node ids as the workflow lists them
    QHash<QString, NodeDef> nodes;
    QHash<QString, QVector<QString>> adjacency; ///< source id -> target ids, one entry per connection
    QHash<QString, QVector<RunEdge>> incoming;  ///< target id -> its connections
    QSet<QString> skipped_roots;                ///< disabled nodes nothing feeds: they complete as "skipped"
    QStringList dangling;                       ///< ids of connections dropped because an end does not exist
};

/// The graph `wf` runs as. A disabled node does not run but must not cut the graph either: its
/// inputs are connected straight to its consumers.
RunGraph build_graph(const WorkflowDef& wf);

/// The exchange of an order node that names none (an imported workflow): the primary one of the
/// user's market, which NodeRegistry keeps up to date. Any thread.
QString default_exchange();
void set_default_exchange(const QString& code);

/// Nodes that decide whether, or where, the data goes on.
bool is_gate(const QString& type);

/// Nodes that can send, change or cancel an order, or start something that can: every trading node
/// but the reads and the alert, a sub-workflow, and an MCP call unless `mcp_tool` is one of the
/// terminal's own tools that only look (empty = not known yet, so it counts).
bool moves_money(const NodeDef& node, const QString& mcp_tool);

/// What one connection carries once its source has a result.
enum class Flow {
    Delivers,
    SourceFailed,   ///< the source failed and the run was allowed to go on
    SourceSkipped,  ///< the source never ran
    OtherBranch,    ///< the source sent its data out of another port
    NothingThrough, ///< the source let nothing through: an empty filter result, a loop without items
};
struct Delivery {
    Flow flow = Flow::Delivers;
    QJsonValue value; ///< what the port carries (Delivers and NothingThrough)
};

/// What `source_port` of a finished node carries. Routing marks (_branch, _route) end here: a node
/// that passes its input on would otherwise route by the decision of a gate further up.
Delivery delivery(const NodeExecutionResult& source, const QString& source_type, const QString& source_port);

/// Why a node that moves money must not act on what reaches `node_id`: the gate that did not let
/// the data through, in words. Empty when every gate did, or there is none. Ask in the order the
/// nodes run and keep each answer in `blocks` (node id -> reason): a block travels on through it.
QString block_reason(const QString& node_id, const RunGraph& graph, const QHash<QString, NodeExecutionResult>& results,
                     const QHash<QString, QString>& blocks);

/// The orders a size gate stands in front of, as the order nodes will send them: one entry per
/// symbol and side, with the largest quantity one run can place (orders on two outputs of the same
/// If / Else are alternatives, not a sum). An order node sends the numbers typed into it, not the
/// payload's, so a gate that looked only at the payload checked something else.
/// Each: { symbol, exchange, side, quantity, price (the order's own limit; 0 = none), nodes: [names] }.
QJsonArray orders_behind(const QString& gate_id, const RunGraph& graph);

/// One size a gate has to check.
struct SizeCheck {
    QString order; ///< names of the order nodes; empty = the payload's own figures
    QString symbol;
    QString exchange;
    double quantity = 0;    ///< 0 = not known
    double price = 0;       ///< 0 = not known
    bool in_payload = true; ///< the payload is about this symbol (its currency applies to the price)
};
/// What a size gate checks: every order behind it, at its own limit price or else the payload's
/// price — which counts only when the payload is about the same symbol. Without orders behind it,
/// the payload's own quantity and price.
QVector<SizeCheck> size_checks(const QJsonObject& payload, const QJsonArray& orders);

/// A problem in how a node that moves money is wired, found without running anything.
struct WiringIssue {
    QString node_id;
    QString message;
};
/// Gates that cannot do their job and orders that can never run. `run_only`: the nodes of a partial
/// run ("Execute From Here"); empty = the whole workflow.
QVector<WiringIssue> wiring_issues(const RunGraph& graph, const QSet<QString>& run_only = {});

} // namespace fincept::workflow::wf_gate
