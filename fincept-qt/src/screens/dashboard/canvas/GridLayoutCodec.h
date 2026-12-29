#pragma once
// A dashboard layout as text: the blob in the settings table, and the JSON of a panel's
// state, of the named layouts and of an exported file. Whatever is read back is clamped to
// a grid that can be drawn; text that is no layout gives nothing.

#include "screens/dashboard/canvas/GridLayout.h"

#include <QJsonObject>
#include <QString>
#include <QVariantMap>

#include <optional>

namespace fincept::screens::grid_codec {

/// The blob in the settings table. Older builds read it too.
QString to_blob(const GridLayout& layout);
/// Nothing when the text is no layout or holds no usable tile. Also reads the oldest
/// format, which had no tile settings.
std::optional<GridLayout> from_blob(const QString& text);

enum class TileIds {
    Keep,
    Fresh, ///< every tile gets a new id (a file from somebody else)
};

QJsonObject to_json(const GridLayout& layout);
/// Nothing when there is no usable tile. `pristine` is never set: the caller knows whether
/// the layout is stored under a name.
std::optional<GridLayout> from_json(const QJsonObject& o, TileIds ids);

/// What a dashboard panel remembers. Here an empty layout is an answer of its own: the
/// user closed every tile, and gets an empty dashboard back.
QVariantMap to_state(const GridLayout& layout);
std::optional<GridLayout> from_state(const QVariantMap& state);

struct NamedLayouts {
    QJsonObject all;      ///< name -> to_json() plus "saved_at"
    bool damaged = false; ///< there is text, but it is not a set of layouts
};
NamedLayouts parse_named(const QString& text);
QString named_to_text(const QJsonObject& all);

} // namespace fincept::screens::grid_codec
