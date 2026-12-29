#pragma once
// NodeTexts — the node registry's English texts as the screen shows them, in the user's language. The registry
// itself stays English: type ids, categories and option values are data.

#include "core/i18n/CatalogTexts.h"
#include "screens/node_editor/NodeEditorTypes.h"

#include <QCoreApplication>
#include <QString>

namespace fincept::workflow {

inline QString node_name_text(const NodeTypeDef& n) {
    return i18n::catalog_text(n.display_name);
}

/// "Triggers", or "Data Source: Databases" with both parts translated.
inline QString node_category_text(const QString& category) {
    const QLatin1String source("Data Source: ");
    if (category.startsWith(source))
        return QCoreApplication::translate("NodeTexts", "Data Source: %1")
            .arg(i18n::catalog_text(category.mid(source.size())));
    return i18n::catalog_text(category);
}

/// A data source node's description is its connector's text and one sentence about the live data.
inline QString node_description_text(const NodeTypeDef& n) {
    const qsizetype live = n.description.indexOf(QLatin1String(" Fetches live data through the "));
    if (live > 0)
        return i18n::catalog_text(n.description.left(live)) + QLatin1Char(' ') +
               QCoreApplication::translate("NodeTexts", "Fetches live data. The API key comes from Settings › "
                                                        "Credentials (saving a connection stores its key there).");
    const qsizetype none = n.description.indexOf(QLatin1String(" (No live data connector behind this node yet.)"));
    if (none > 0)
        return i18n::catalog_text(n.description.left(none)) + QLatin1Char(' ') +
               QCoreApplication::translate("NodeTexts", "(No live data connector behind this node yet.)");
    return i18n::catalog_text(n.description);
}

/// Why the node cannot run in this build.
inline QString node_unavailable_text(const NodeTypeDef& n) {
    if (n.type_id.startsWith(QLatin1String("datasource.")))
        return QCoreApplication::translate("NodeTexts",
                                           "no live data connector for %1 yet. Use one of the Data Source nodes backed "
                                           "by the Data Sources › Catalog connectors, or a Code node.")
            .arg(n.display_name);
    return i18n::catalog_text(n.unavailable_reason);
}

} // namespace fincept::workflow
