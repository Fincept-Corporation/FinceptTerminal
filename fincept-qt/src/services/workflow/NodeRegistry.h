#pragma once

#include "screens/node_editor/NodeEditorTypes.h"

#include <QHash>
#include <QString>
#include <QStringList>
#include <QVector>

namespace fincept::workflow {

/// Singleton registry of all available node type definitions.
class NodeRegistry {
  public:
    static NodeRegistry& instance();

    void register_type(NodeTypeDef def);
    const NodeTypeDef* find(const QString& type_id) const;
    QVector<NodeTypeDef> all() const;
    QVector<NodeTypeDef> by_category(const QString& category) const;
    QStringList categories() const;

  private:
    NodeRegistry();
    void register_builtin_nodes();
    /// The user's own market in the presets of the nodes: exchange, broker, sample symbols, benchmark
    /// and screener country. Runs once and after every change of the region.
    void apply_home_market();

    QHash<QString, NodeTypeDef> registry_;
    QHash<QString, QJsonValue> written_defaults_; ///< "type/param" -> the preset as registered
};

} // namespace fincept::workflow
