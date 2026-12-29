#include "services/workflow/WorkflowGate.h"

#include "services/workflow/adapters/TradingBridgeLogic.h"

#include <QCoreApplication>
#include <QMap>
#include <QMutex>
#include <QMutexLocker>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::workflow::wf_gate {

namespace {
QMutex g_wfg_exchange_mutex;
QString g_wfg_exchange = QStringLiteral("NSE");
} // namespace

QString default_exchange() {
    const QMutexLocker lock(&g_wfg_exchange_mutex);
    return g_wfg_exchange;
}

void set_default_exchange(const QString& code) {
    const QMutexLocker lock(&g_wfg_exchange_mutex);
    g_wfg_exchange = code;
}

namespace {

constexpr QLatin1String kPassed("true");
constexpr QLatin1String kNotPassed("false");

QString name_of(const RunGraph& g, const QString& id) {
    const auto it = g.nodes.constFind(id);
    if (it == g.nodes.constEnd())
        return id;
    return it->name.isEmpty() ? it->type : it->name;
}

/// The branch a port of a two-way gate stands for; empty for any other port.
QString branch_of(const QString& port) {
    if (port == QLatin1String("output_true") || port == QLatin1String("output_pass") ||
        port == QLatin1String("output_open") || port == QLatin1String("output_success"))
        return kPassed;
    if (port == QLatin1String("output_false") || port == QLatin1String("output_fail") ||
        port == QLatin1String("output_closed") || port == QLatin1String("output_error"))
        return kNotPassed;
    return {};
}

bool is_safety(const QString& type) {
    return type.startsWith(QLatin1String("safety."));
}

QString disabled_text(const QString& gate) {
    return QCoreApplication::translate("WorkflowGate",
                                       "'%1' in front of it is disabled, so nothing checks it. Enable '%1', or delete "
                                       "it to run without that check.")
        .arg(gate);
}

QString not_in_run_text(const QString& gate) {
    return QCoreApplication::translate("WorkflowGate", "'%1' in front of it is not part of this run. Run the whole "
                                                       "workflow, or start from '%1'.")
        .arg(gate);
}

/// What a safety gate said about a trade it did not pass.
QString failure_text(const QString& type, const QJsonObject& output) {
    static const QHash<QString, QString> kKeys = {
        {QStringLiteral("safety.risk_check"), QStringLiteral("risk_failures")},
        {QStringLiteral("safety.loss_limit"), QStringLiteral("loss_failures")},
        {QStringLiteral("safety.position_size_limit"), QStringLiteral("size_failures")},
        {QStringLiteral("safety.max_drawdown_check"), QStringLiteral("drawdown_failure")},
        {QStringLiteral("safety.correlation_check"), QStringLiteral("correlation_failure")},
        {QStringLiteral("safety.volatility_filter"), QStringLiteral("volatility_reason")},
    };
    if (type == QLatin1String("safety.trading_hours"))
        return QCoreApplication::translate("WorkflowGate", "the market is closed");
    const QJsonValue v = output.value(kKeys.value(type));
    return v.isArray() ? v.toArray().first().toString() : v.toString();
}

QString other_branch_text(const NodeDef& gate, const QString& name, const QString& port, const QJsonObject& output) {
    if (!is_safety(gate.type) || branch_of(port) != kPassed)
        return QCoreApplication::translate("WorkflowGate", "'%1' took its other output").arg(name);
    const QString why = failure_text(gate.type, output);
    return why.isEmpty() ? QCoreApplication::translate("WorkflowGate", "'%1' did not pass").arg(name)
                         : QCoreApplication::translate("WorkflowGate", "'%1' did not pass: %2").arg(name, why);
}

/// `source` is not part of the run, which started further down. Harmless, unless a gate was
/// left out with it.
QString left_out_gate(const QString& source, const RunGraph& g) {
    QSet<QString> seen{source};
    QStringList queue{source};
    while (!queue.isEmpty()) {
        const QString id = queue.takeFirst();
        const NodeDef nd = g.nodes.value(id);
        if (is_gate(nd.type))
            return nd.disabled ? disabled_text(name_of(g, id)) : not_in_run_text(name_of(g, id));
        for (const RunEdge& e : g.incoming.value(id)) {
            if (!e.disabled_gate.isEmpty())
                return disabled_text(name_of(g, e.disabled_gate));
            if (!seen.contains(e.source_node)) {
                seen.insert(e.source_node);
                queue << e.source_node;
            }
        }
    }
    return {};
}

/// The block one connection brings along (empty = none). `delivers`: it brings data too.
QString edge_block(const RunEdge& e, const RunGraph& g, const QHash<QString, NodeExecutionResult>& results,
                   const QHash<QString, QString>& blocks, bool takes_failures, bool* delivers) {
    *delivers = false;
    if (!e.disabled_gate.isEmpty())
        return disabled_text(name_of(g, e.disabled_gate));
    const auto it = results.constFind(e.source_node);
    if (it == results.constEnd())
        return left_out_gate(e.source_node, g);

    const NodeDef source = g.nodes.value(e.source_node);
    const QString name = name_of(g, e.source_node);
    const QString inherited = blocks.value(e.source_node);
    switch (delivery(*it, source.type, e.source_port).flow) {
        case Flow::Delivers:
            *delivers = true;
            return inherited;
        case Flow::NothingThrough:
            return inherited.isEmpty()
                       ? QCoreApplication::translate("WorkflowGate", "'%1' let nothing through").arg(name)
                       : inherited;
        case Flow::OtherBranch:
            return inherited.isEmpty() ? other_branch_text(source, name, e.source_port, it->output.toObject())
                                       : inherited;
        case Flow::SourceFailed:
            if (takes_failures)
                *delivers = true;
            if (takes_failures || !inherited.isEmpty())
                return inherited;
            // Only a failure that leaves the question open blocks: a gate that could not decide, an
            // order that did not go out. "Continue on fail" on any other node is the user's word
            // that the run goes on without it.
            if (!is_gate(source.type) &&
                !moves_money(source, source.parameters.value(QStringLiteral("tool")).toString()))
                return {};
            return it->error.isEmpty()
                       ? QCoreApplication::translate("WorkflowGate", "'%1' failed").arg(name)
                       : QCoreApplication::translate("WorkflowGate", "'%1' failed: %2").arg(name, it->error);
        case Flow::SourceSkipped: {
            if (!inherited.isEmpty())
                return inherited;
            if (source.disabled)
                return is_gate(source.type) ? disabled_text(name) : QString();
            // A trigger that was not met decided that nothing goes on. A node that merely had no
            // input decided nothing: whatever starved it is judged on its own connections.
            const QString reason = it->output.toObject().value(QStringLiteral("reason")).toString();
            if (!reason.isEmpty())
                return QCoreApplication::translate("WorkflowGate", "'%1' was not triggered: %2").arg(name, reason);
            return g.incoming.value(e.source_node).isEmpty()
                       ? QCoreApplication::translate("WorkflowGate", "'%1' was not triggered").arg(name)
                       : QString();
        }
    }
    return {};
}

// ── The routes data can take (static, no results) ───────────────────────────────────────────────

/// Gate id -> the output a run has to take there.
using Route = QMap<QString, QString>;

constexpr int kMaxRoutes = 64;

struct Ways {
    QVector<Route> routes; // every way clean data can reach the node; none = it never can
    QString why;           // ... and why not
    bool feeds = true;     // false: neither data nor a block ever comes from it (a disabled trigger)
    bool known = true;     // false: on a cycle, or too many ways to list
};

bool compatible(const Route& a, const Route& b) {
    for (auto it = b.constBegin(); it != b.constEnd(); ++it) {
        const auto other = a.constFind(it.key());
        if (other != a.constEnd() && other.value() != it.value())
            return false;
    }
    return true;
}

/// The output of gate `type` that `port` is; empty when the source decides nothing.
QString gate_output(const QString& type, const QString& port) {
    if (!is_gate(type))
        return {};
    if (type == QLatin1String("transform.filter") || type == QLatin1String("utility.assert_node"))
        return kPassed;
    return type == QLatin1String("control.switch") ? port : branch_of(port);
}

/// Node ids, sources first. Nodes on a cycle, and behind one, are left out.
QStringList sources_first(const RunGraph& g) {
    QHash<QString, int> waiting;
    for (const QString& id : g.order)
        waiting.insert(id, static_cast<int>(g.incoming.value(id).size()));
    QStringList out;
    for (const QString& id : g.order) {
        if (waiting.value(id) == 0)
            out << id;
    }
    for (qsizetype i = 0; i < out.size(); ++i) {
        const QString id = out.at(i);
        for (const QString& next : g.adjacency.value(id)) {
            if (--waiting[next] == 0)
                out << next;
        }
    }
    return out;
}

QHash<QString, Ways> all_ways(const RunGraph& g, const QSet<QString>& run_only) {
    const auto runs = [&run_only](const QString& id) { return run_only.isEmpty() || run_only.contains(id); };
    QHash<QString, Ways> done;

    const auto edge_ways = [&](const RunEdge& e) {
        Ways w;
        if (!e.disabled_gate.isEmpty()) {
            w.why = disabled_text(name_of(g, e.disabled_gate));
            return w;
        }
        if (!runs(e.source_node)) {
            w.why = left_out_gate(e.source_node, g);
            w.feeds = !w.why.isEmpty();
            return w;
        }
        const auto it = done.constFind(e.source_node);
        if (it == done.constEnd()) {
            w.known = false;
            return w;
        }
        w = it.value();
        const QString output = gate_output(g.nodes.value(e.source_node).type, e.source_port);
        if (!output.isEmpty()) {
            for (Route& r : w.routes)
                r.insert(e.source_node, output);
        }
        return w;
    };

    for (const QString& id : sources_first(g)) {
        if (!runs(id))
            continue;
        const NodeDef nd = g.nodes.value(id);
        Ways w;
        if (nd.disabled) {
            // Only a disabled node nothing feeds is still connected (the others are bridged out).
            if (is_gate(nd.type))
                w.why = disabled_text(name_of(g, id));
            else
                w.feeds = false;
            done.insert(id, w);
            continue;
        }

        const bool either = nd.type == QLatin1String("control.merge");
        const QVector<RunEdge> edges = g.incoming.value(id);
        QVector<Route> routes;
        bool fed = false;
        bool started_here = edges.isEmpty();
        for (const RunEdge& e : edges) {
            const Ways ew = edge_ways(e);
            if (!ew.feeds) {
                started_here = started_here || !runs(e.source_node);
                continue;
            }
            if (!ew.known) {
                w.known = false;
                break;
            }
            if (ew.routes.isEmpty()) {
                if (w.why.isEmpty())
                    w.why = ew.why;
                if (either) {
                    fed = true;
                    continue;
                }
                routes.clear();
                fed = true;
                break; // one blocked input is enough
            }
            if (either || !fed) {
                for (const Route& r : ew.routes) {
                    if (!routes.contains(r))
                        routes.append(r);
                }
            } else {
                QVector<Route> joined;
                QString torn;
                for (const Route& a : std::as_const(routes)) {
                    for (const Route& b : ew.routes) {
                        if (!compatible(a, b)) {
                            for (auto it = b.constBegin(); torn.isEmpty() && it != b.constEnd(); ++it) {
                                if (a.contains(it.key()) && a.value(it.key()) != it.value())
                                    torn = it.key();
                            }
                            continue;
                        }
                        Route both = a;
                        both.insert(b);
                        if (!joined.contains(both))
                            joined.append(both);
                    }
                }
                routes = joined;
                if (routes.isEmpty()) {
                    w.why = QCoreApplication::translate("WorkflowGate",
                                                        "it needs two different outputs of '%1' in the same run. Join "
                                                        "the branches with a Merge node.")
                                .arg(name_of(g, torn));
                    fed = true;
                    break;
                }
            }
            fed = true;
            if (routes.size() > kMaxRoutes) {
                w.known = false;
                break;
            }
        }
        if (w.known && !fed) {
            if (started_here)
                routes = {Route()};
            else
                w.feeds = false; // every input is switched off: it never gets data
        }
        w.routes = routes;
        done.insert(id, w);
    }
    return done;
}

/// True when both nodes can run in the same run.
bool can_run_together(const Ways& a, const Ways& b) {
    if (!a.known || !b.known)
        return true;
    for (const Route& ra : a.routes) {
        for (const Route& rb : b.routes) {
            if (compatible(ra, rb))
                return true;
        }
    }
    return false;
}

// ── Orders ──────────────────────────────────────────────────────────────────────────────────────

struct EntryOrder {
    QString id;
    QString name;
    QString symbol;
    QString exchange;
    QString side;
    double quantity = 0;
    double price = 0; // its own limit or trigger price; 0 = a market order
};

bool is_entry_order(const QString& type) {
    return type == QLatin1String("trading.place_order") || type == QLatin1String("trading.bracket_order") ||
           type == QLatin1String("trading.scale_in") || type == QLatin1String("trading.smart_order");
}

/// The order a node will send. Reads the parameters the way the trading bridges do, defaults included.
EntryOrder entry_order(const NodeDef& nd) {
    const QJsonObject& p = nd.parameters;
    EntryOrder o;
    o.id = nd.id;
    o.name = nd.name.isEmpty() ? nd.type : nd.name;
    o.symbol = p.value(QStringLiteral("symbol")).toString();
    o.exchange = p.value(QStringLiteral("exchange")).toString(default_exchange());
    o.side = p.value(QStringLiteral("side")).toString() == QLatin1String("sell") ? QStringLiteral("sell")
                                                                                 : QStringLiteral("buy");
    const QString kind = p.value(QStringLiteral("order_type")).toString(QStringLiteral("market"));
    if (nd.type == QLatin1String("trading.place_order")) {
        o.quantity = p.value(QStringLiteral("quantity")).toDouble(1);
        if (kind == QLatin1String("limit") || kind == QLatin1String("stop_limit"))
            o.price = p.value(QStringLiteral("price")).toDouble(0);
        else if (kind == QLatin1String("stop"))
            o.price = p.value(QStringLiteral("stop_price")).toDouble(0);
    } else if (nd.type == QLatin1String("trading.bracket_order")) {
        o.quantity = p.value(QStringLiteral("quantity")).toDouble(1);
        o.price = p.value(QStringLiteral("entry_price")).toDouble(0);
    } else if (nd.type == QLatin1String("trading.scale_in")) {
        o.quantity = p.value(QStringLiteral("total_quantity")).toDouble(100);
    } else { // smart_order: a target position, 0 = flatten (which adds nothing)
        const double target = p.value(QStringLiteral("position_size")).toDouble(0);
        o.quantity = std::abs(target);
        o.side = target < 0 ? QStringLiteral("sell") : QStringLiteral("buy");
        if (kind == QLatin1String("limit"))
            o.price = p.value(QStringLiteral("price")).toDouble(0);
    }
    return o;
}

/// The nodes reached from `gate` through the output for a passed check.
QSet<QString> behind_pass_output(const QString& gate, const RunGraph& g) {
    QSet<QString> seen;
    QStringList queue;
    for (const QString& next : g.adjacency.value(gate)) {
        for (const RunEdge& e : g.incoming.value(next)) {
            if (e.source_node == gate && branch_of(e.source_port) != kNotPassed && !seen.contains(next)) {
                seen.insert(next);
                queue << next;
            }
        }
    }
    while (!queue.isEmpty()) {
        for (const QString& next : g.adjacency.value(queue.takeFirst())) {
            if (!seen.contains(next)) {
                seen.insert(next);
                queue << next;
            }
        }
    }
    return seen;
}

/// The largest total quantity of orders that can all run in one run, from `next` on, given the
/// ones already `taken`. `together[a][b]`: both can run in the same run.
double largest_total(const QVector<EntryOrder>& orders, const QVector<QVector<bool>>& together, qsizetype next,
                     QVector<qsizetype> taken) {
    if (next == orders.size())
        return 0;
    const double without = largest_total(orders, together, next + 1, taken);
    for (const qsizetype t : std::as_const(taken)) {
        if (!together.at(t).at(next))
            return without;
    }
    taken.append(next);
    return std::max(without, orders.at(next).quantity + largest_total(orders, together, next + 1, taken));
}

double positive(const QJsonValue& v) {
    const double d = v.toDouble(0);
    return std::isfinite(d) && d > 0 ? d : 0;
}

} // namespace

// ── Graph ───────────────────────────────────────────────────────────────────────────────────────

RunGraph build_graph(const WorkflowDef& wf) {
    RunGraph g;
    g.nodes.reserve(wf.nodes.size());
    for (const NodeDef& nd : wf.nodes) {
        if (!g.nodes.contains(nd.id))
            g.order << nd.id;
        g.nodes.insert(nd.id, nd);
        g.adjacency[nd.id];
        g.incoming[nd.id];
    }

    // An edge whose endpoint is not a node of this workflow (stale import, node type removed,
    // partial sub-workflow) used to make the phantom node part of the topological order; it was
    // then "launched" as an unknown node, never released its consumers, and the run hung forever.
    QVector<RunEdge> edges;
    edges.reserve(wf.edges.size());
    for (const EdgeDef& ed : wf.edges) {
        if (!g.nodes.contains(ed.source_node) || !g.nodes.contains(ed.target_node)) {
            g.dangling << ed.id;
            continue;
        }
        RunEdge e;
        static_cast<EdgeDef&>(e) = ed;
        edges.append(e);
    }

    // Bridge out disabled nodes. A disabled node does not run, but it must not sever the graph
    // either: its consumers should receive what the disabled node would have received
    // (pass-through), and must wait for the disabled node's producers.
    for (const NodeDef& nd : wf.nodes) {
        if (!nd.disabled)
            continue;
        QVector<RunEdge> in_edges;
        QVector<RunEdge> out_edges;
        QVector<RunEdge> rest;
        rest.reserve(edges.size());
        for (const RunEdge& e : std::as_const(edges)) {
            if (e.source_node == nd.id && e.target_node == nd.id)
                continue; // self-loop on a disabled node — drop
            if (e.target_node == nd.id)
                in_edges.append(e);
            else if (e.source_node == nd.id)
                out_edges.append(e);
            else
                rest.append(e);
        }
        if (in_edges.isEmpty() && !out_edges.isEmpty()) {
            // A disabled node with nothing feeding it has no data to pass through. Its consumers
            // must not start from nothing (e.g. a disabled trigger in front of an order node), so
            // keep it in the graph as a node that completes as "skipped" — that cascades to
            // everything it feeds.
            g.skipped_roots.insert(nd.id);
            continue;
        }
        for (const RunEdge& in : std::as_const(in_edges)) {
            for (const RunEdge& out : std::as_const(out_edges)) {
                RunEdge bridged;
                bridged.id = QStringLiteral("bridge:%1>%2").arg(in.id, out.id);
                bridged.source_node = in.source_node;
                bridged.source_port = in.source_port;
                bridged.target_node = out.target_node;
                bridged.target_port = out.target_port;
                // Bridging a gate connects BOTH of its outputs: what it would have decided is gone,
                // so the connection has to remember that a decision is missing.
                bridged.disabled_gate = is_gate(nd.type)             ? nd.id
                                        : in.disabled_gate.isEmpty() ? out.disabled_gate
                                                                     : in.disabled_gate;
                rest.append(bridged);
            }
        }
        edges = std::move(rest);
    }

    for (const RunEdge& e : std::as_const(edges)) {
        g.adjacency[e.source_node].append(e.target_node);
        g.incoming[e.target_node].append(e);
    }
    return g;
}

// ── Rules ───────────────────────────────────────────────────────────────────────────────────────

bool is_gate(const QString& type) {
    static const QSet<QString> kDeciding = {
        QStringLiteral("control.if_else"),       QStringLiteral("control.switch"),
        QStringLiteral("control.error_handler"), QStringLiteral("transform.filter"),
        QStringLiteral("utility.assert_node"),
    };
    return is_safety(type) || kDeciding.contains(type);
}

bool moves_money(const NodeDef& node, const QString& mcp_tool) {
    if (node.type.startsWith(QLatin1String("trading.")))
        return !node.type.startsWith(QLatin1String("trading.get_")) && node.type != QLatin1String("trading.alert");
    if (node.type == QLatin1String("mcp.tool_call")) {
        static const QSet<QString> kOnlyLook = {
            QStringLiteral("ui_overview"),  QStringLiteral("ui_snapshot"),   QStringLiteral("ui_read"),
            QStringLiteral("ui_wait"),      QStringLiteral("ui_screenshot"), QStringLiteral("ui_open"),
            QStringLiteral("ui_workspace"),
        };
        return !kOnlyLook.contains(mcp_tool.trimmed());
    }
    return node.type == QLatin1String("control.execute_workflow");
}

Delivery delivery(const NodeExecutionResult& source, const QString& source_type, const QString& source_port) {
    Delivery d;
    if (!source.success) {
        d.flow = Flow::SourceFailed;
        return d;
    }
    d.value = source.output;
    if (!source.output.isObject()) {
        if (source_type == QLatin1String("transform.filter") && source.output.isArray() &&
            source.output.toArray().isEmpty())
            d.flow = Flow::NothingThrough;
        return d;
    }

    QJsonObject obj = source.output.toObject();
    // The source never ran (its branch was not taken, a gate did not pass, or it is disabled): it
    // has no data to hand on.
    if (obj.value(QStringLiteral("_skipped")).toBool(false)) {
        d.flow = Flow::SourceSkipped;
        d.value = {};
        return d;
    }

    // If/Else, safety gates, Error Handler: _branch = "true" or "false"
    if (obj.contains(QStringLiteral("_branch"))) {
        const QString port_branch = branch_of(source_port);
        if (!port_branch.isEmpty() && port_branch != obj.value(QStringLiteral("_branch")).toString()) {
            d.flow = Flow::OtherBranch;
            d.value = {};
            return d;
        }
    }

    // Switch: _route = 0, 1, 2
    if (obj.contains(QStringLiteral("_route"))) {
        const int route = obj.value(QStringLiteral("_route")).toInt(-1);
        for (int i = 0; i < 3; ++i) {
            if (source_port == QStringLiteral("output_%1").arg(i) && route != i) {
                d.flow = Flow::OtherBranch;
                d.value = {};
                return d;
            }
        }
    }

    // Loop: "output_item" carries the items array, "output_done" the summary.
    if (obj.contains(QStringLiteral("_loop"))) {
        if (source_port == QLatin1String("output_item")) {
            d.value = obj.value(QStringLiteral("items"));
            if (d.value.toArray().isEmpty())
                d.flow = Flow::NothingThrough;
            return d;
        }
        if (source_port == QLatin1String("output_done")) {
            d.value = obj.value(QStringLiteral("done"));
            return d;
        }
    }

    // A node with several data ports (Compare Datasets: added / removed / changed) packs one value
    // per port under "_ports"; each connection carries only its own port's value.
    if (obj.value(QStringLiteral("_ports")).isObject()) {
        const QJsonObject ports = obj.value(QStringLiteral("_ports")).toObject();
        if (ports.contains(source_port)) {
            d.value = ports.value(source_port);
            if (d.value.isArray() && d.value.toArray().isEmpty())
                d.flow = Flow::NothingThrough;
            return d;
        }
    }

    if (obj.contains(QStringLiteral("_branch")) || obj.contains(QStringLiteral("_route"))) {
        obj.remove(QStringLiteral("_branch"));
        obj.remove(QStringLiteral("_route"));
        d.value = obj;
    }
    return d;
}

QString block_reason(const QString& node_id, const RunGraph& graph, const QHash<QString, NodeExecutionResult>& results,
                     const QHash<QString, QString>& blocks) {
    const QString type = graph.nodes.value(node_id).type;
    const bool takes_failures = type == QLatin1String("control.error_handler");
    QString first;
    bool clean_input = false;
    for (const RunEdge& e : graph.incoming.value(node_id)) {
        bool delivers = false;
        const QString block = edge_block(e, graph, results, blocks, takes_failures, &delivers);
        if (block.isEmpty())
            clean_input = clean_input || delivers;
        else if (first.isEmpty())
            first = block;
    }
    if (clean_input && type == QLatin1String("control.merge"))
        return {};
    return first;
}

// ── Size gates ──────────────────────────────────────────────────────────────────────────────────

QJsonArray orders_behind(const QString& gate_id, const RunGraph& graph) {
    const QSet<QString> behind = behind_pass_output(gate_id, graph);
    const QHash<QString, Ways> ways = all_ways(graph, {});

    QStringList keys; // in document order
    QHash<QString, QVector<EntryOrder>> groups;
    for (const QString& id : graph.order) {
        const NodeDef nd = graph.nodes.value(id);
        if (!behind.contains(id) || nd.disabled || !is_entry_order(nd.type))
            continue;
        const Ways w = ways.value(id);
        if (w.known && w.routes.isEmpty())
            continue; // it can never run
        const EntryOrder o = entry_order(nd);
        if (!(o.quantity > 0))
            continue; // refused by the order node itself, or a flatten
        const QString key = bridge_logic::comparable_symbol(o.symbol) + QLatin1Char('|') + o.side;
        if (!groups.contains(key))
            keys << key;
        groups[key].append(o);
    }

    QJsonArray out;
    for (const QString& key : std::as_const(keys)) {
        const QVector<EntryOrder> group = groups.value(key);
        QJsonArray names;
        double sum = 0;
        double highest = 0;
        bool all_priced = true;
        for (const EntryOrder& o : group) {
            names.append(o.name);
            sum += o.quantity;
            highest = std::max(highest, o.price);
            all_priced = all_priced && o.price > 0;
        }
        double quantity = sum; // past a dozen orders the exact search costs too much: the sum is the safe side
        if (group.size() <= 12) {
            QVector<QVector<bool>> together(group.size(), QVector<bool>(group.size(), true));
            for (qsizetype a = 0; a < group.size(); ++a) {
                for (qsizetype b = a + 1; b < group.size(); ++b)
                    together[a][b] = can_run_together(ways.value(group.at(a).id), ways.value(group.at(b).id));
            }
            quantity = largest_total(group, together, 0, {});
        }
        out.append(QJsonObject{{QStringLiteral("symbol"), group.first().symbol},
                               {QStringLiteral("exchange"), group.first().exchange},
                               {QStringLiteral("side"), group.first().side},
                               {QStringLiteral("quantity"), quantity},
                               {QStringLiteral("price"), all_priced ? highest : 0.0},
                               {QStringLiteral("nodes"), names}});
    }
    return out;
}

QVector<SizeCheck> size_checks(const QJsonObject& payload, const QJsonArray& orders) {
    const double payload_quantity = positive(payload.value(QStringLiteral("quantity")));
    const double payload_price = positive(payload.value(QStringLiteral("price")));
    if (orders.isEmpty()) {
        SizeCheck own;
        own.quantity = payload_quantity;
        own.price = payload_price;
        return {own};
    }

    const QString about = bridge_logic::comparable_symbol(payload.value(QStringLiteral("symbol")).toString());
    QVector<SizeCheck> out;
    for (const QJsonValue& v : orders) {
        const QJsonObject o = v.toObject();
        QStringList names;
        for (const QJsonValue& n : o.value(QStringLiteral("nodes")).toArray())
            names << n.toString();
        SizeCheck c;
        c.order = names.join(QStringLiteral(" + "));
        c.symbol = o.value(QStringLiteral("symbol")).toString();
        c.exchange = o.value(QStringLiteral("exchange")).toString();
        // A payload that names no symbol is about whatever is being traded.
        c.in_payload = about.isEmpty() || about == bridge_logic::comparable_symbol(c.symbol);
        const double market = c.in_payload ? payload_price : 0;
        c.quantity = std::max(positive(o.value(QStringLiteral("quantity"))), c.in_payload ? payload_quantity : 0.0);
        c.price = positive(o.value(QStringLiteral("price")));
        // A sell limit is the least it can fetch, not the most.
        if (!(c.price > 0) || o.value(QStringLiteral("side")).toString() == QLatin1String("sell"))
            c.price = std::max(c.price, market);
        out.append(c);
    }
    return out;
}

// ── Wiring ──────────────────────────────────────────────────────────────────────────────────────

QVector<WiringIssue> wiring_issues(const RunGraph& graph, const QSet<QString>& run_only) {
    const QHash<QString, Ways> ways = all_ways(graph, run_only);
    QVector<WiringIssue> out;
    for (const QString& id : graph.order) {
        const NodeDef nd = graph.nodes.value(id);
        if (nd.disabled || !(run_only.isEmpty() || run_only.contains(id)) ||
            !moves_money(nd, nd.parameters.value(QStringLiteral("tool")).toString()))
            continue;
        const Ways w = ways.value(id);
        if (!ways.contains(id) || !w.known || !w.feeds)
            continue;
        if (w.routes.isEmpty()) {
            out.append({id, QCoreApplication::translate("WorkflowGate", "Will not run: %1").arg(w.why)});
            continue;
        }

        // Every safety gate it is wired behind, however far up.
        QSet<QString> seen{id};
        QStringList queue{id};
        while (!queue.isEmpty()) {
            const QString cur = queue.takeFirst();
            for (const RunEdge& e : graph.incoming.value(cur)) {
                if (seen.contains(e.source_node))
                    continue;
                seen.insert(e.source_node);
                queue << e.source_node;
            }
        }
        for (const QString& gate : graph.order) {
            const QString type = graph.nodes.value(gate).type;
            if (gate == id || !seen.contains(gate) || !is_safety(type) || !ways.contains(gate))
                continue;
            const Ways gate_ways = ways.value(gate);
            bool goes_around = false;
            bool wants_failure = false;
            for (const Route& r : w.routes) {
                const auto taken = r.constFind(gate);
                if (taken != r.constEnd()) {
                    wants_failure = wants_failure || taken.value() == kNotPassed;
                    continue;
                }
                // The order runs without this gate's word although the gate is asked in the same run.
                for (const Route& to_gate : gate_ways.routes)
                    goes_around = goes_around || compatible(r, to_gate);
            }
            if (goes_around)
                out.append({id, QCoreApplication::translate("WorkflowGate",
                                                            "'%1' cannot stop it: a Merge node in between also lets "
                                                            "another input through. Connect it directly behind '%1'.")
                                    .arg(name_of(graph, gate))});
            // After-hours orders and protective exits are wired to the other output on purpose.
            if (wants_failure && is_entry_order(nd.type) && type != QLatin1String("safety.trading_hours"))
                out.append({id, QCoreApplication::translate("WorkflowGate",
                                                            "It runs when '%1' does NOT pass: it is connected to the "
                                                            "output for a failed check.")
                                    .arg(name_of(graph, gate))});
        }
    }
    return out;
}

} // namespace fincept::workflow::wf_gate
