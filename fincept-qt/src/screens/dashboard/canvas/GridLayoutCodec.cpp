#include "screens/dashboard/canvas/GridLayoutCodec.h"

#include <QDataStream>
#include <QIODevice>
#include <QJsonArray>
#include <QJsonDocument>
#include <QUuid>

namespace fincept::screens::grid_codec {

namespace {

// Magic + version in front of the blob tell the format with tile settings from the oldest
// one, which began with the column count. `cols` (a small int) never equals the magic.
constexpr quint32 kBlobMagic = 0xDA58A101u;
// v2 appends the template id and the "pristine" flag after the tiles. A v1 reader stops
// after the tiles, so older builds still load a v2 blob.
constexpr quint32 kBlobVersion = 2;
constexpr int kMaxTiles = 100;

/// A damaged grid (0 columns, a tile of width 0) would give zero-width tiles and a
/// compaction that never ends.
void clamp_grid(GridLayout& l) {
    l.cols = qBound(1, l.cols, 48);
    l.row_h = qBound(10, l.row_h, 400);
    l.margin = qBound(0, l.margin, 64);
    l.template_id = l.template_id.left(64);
}

void clamp_cell(GridCell& c, int cols) {
    c.min_w = qBound(1, c.min_w, cols);
    c.min_h = qBound(1, c.min_h, 64);
    c.w = qBound(c.min_w, c.w, cols);
    c.h = qBound(c.min_h, c.h, 64);
    c.x = qBound(0, c.x, cols - c.w);
    c.y = qBound(0, c.y, 999);
}

} // namespace

QString to_blob(const GridLayout& layout) {
    QByteArray buf;
    QDataStream stream(&buf, QIODevice::WriteOnly);
    stream << kBlobMagic << kBlobVersion;
    stream << layout.cols << layout.row_h << layout.margin;
    stream << static_cast<int>(layout.items.size());
    for (const auto& item : layout.items) {
        stream << item.id << item.instance_id;
        stream << item.cell.x << item.cell.y << item.cell.w << item.cell.h;
        stream << item.cell.min_w << item.cell.min_h;
        stream << QJsonDocument(item.config).toJson(QJsonDocument::Compact);
    }
    stream << layout.template_id << layout.pristine;
    return QString::fromLatin1(buf.toBase64());
}

std::optional<GridLayout> from_blob(const QString& text) {
    QByteArray payload = QByteArray::fromBase64(text.toUtf8());
    QDataStream stream(&payload, QIODevice::ReadOnly);

    GridLayout layout;
    int count = 0;
    quint32 lead = 0;
    quint32 version = 0;
    stream >> lead;
    const bool has_config = lead == kBlobMagic;
    if (has_config) {
        stream >> version;
        stream >> layout.cols >> layout.row_h >> layout.margin >> count;
    } else {
        layout.cols = static_cast<int>(lead);
        stream >> layout.row_h >> layout.margin >> count;
    }
    if (stream.status() != QDataStream::Ok || count <= 0 || count > kMaxTiles)
        return std::nullopt;
    clamp_grid(layout);

    for (int i = 0; i < count; ++i) {
        GridItem item;
        stream >> item.id >> item.instance_id;
        stream >> item.cell.x >> item.cell.y >> item.cell.w >> item.cell.h;
        stream >> item.cell.min_w >> item.cell.min_h;
        if (has_config) {
            QByteArray config;
            stream >> config;
            item.config = QJsonDocument::fromJson(config).object();
        }
        // Stop at the first short read; the tiles before it are whole.
        if (stream.status() != QDataStream::Ok)
            break;
        if (item.id.isEmpty() || item.instance_id.isEmpty())
            continue;
        clamp_cell(item.cell, layout.cols);
        layout.items.append(item);
    }
    if (layout.items.isEmpty())
        return std::nullopt;

    if (version >= 2 && stream.status() == QDataStream::Ok) {
        QString template_id;
        bool pristine = false;
        stream >> template_id >> pristine;
        if (stream.status() == QDataStream::Ok) {
            layout.template_id = template_id.left(64);
            layout.pristine = pristine;
        }
    }
    return layout;
}

QJsonObject to_json(const GridLayout& layout) {
    QJsonArray items;
    for (const auto& it : layout.items)
        items.append(QJsonObject{{"id", it.id},
                                 {"instance_id", it.instance_id},
                                 {"x", it.cell.x},
                                 {"y", it.cell.y},
                                 {"w", it.cell.w},
                                 {"h", it.cell.h},
                                 {"min_w", it.cell.min_w},
                                 {"min_h", it.cell.min_h},
                                 {"config", it.config}});
    QJsonObject o{{"cols", layout.cols}, {"row_h", layout.row_h}, {"margin", layout.margin}, {"items", items}};
    if (!layout.template_id.isEmpty())
        o.insert("template", layout.template_id);
    return o;
}

std::optional<GridLayout> from_json(const QJsonObject& o, TileIds ids) {
    GridLayout l;
    l.cols = o.value("cols").toInt(12);
    l.row_h = o.value("row_h").toInt(kGridRowComfortable);
    l.margin = o.value("margin").toInt(4);
    l.template_id = o.value("template").toString();
    clamp_grid(l);
    const QJsonArray items = o.value("items").toArray();
    for (const auto& v : items) {
        const QJsonObject j = v.toObject();
        GridItem it;
        it.id = j.value("id").toString();
        it.instance_id = ids == TileIds::Fresh ? QUuid::createUuid().toString(QUuid::WithoutBraces)
                                               : j.value("instance_id").toString();
        if (it.id.isEmpty() || it.instance_id.isEmpty())
            continue;
        it.cell.min_w = j.value("min_w").toInt(2);
        it.cell.min_h = j.value("min_h").toInt(3);
        it.cell.w = j.value("w").toInt(4);
        it.cell.h = j.value("h").toInt(4);
        it.cell.x = j.value("x").toInt(0);
        it.cell.y = j.value("y").toInt(0);
        clamp_cell(it.cell, l.cols);
        it.config = j.value("config").toObject();
        l.items.append(it);
        if (l.items.size() >= kMaxTiles)
            break;
    }
    if (l.items.isEmpty())
        return std::nullopt;
    return l;
}

QVariantMap to_state(const GridLayout& layout) {
    QJsonObject o = to_json(layout);
    o.insert("pristine", layout.pristine);
    return {{QStringLiteral("grid"), o.toVariantMap()}};
}

std::optional<GridLayout> from_state(const QVariantMap& state) {
    const QJsonObject o = QJsonObject::fromVariantMap(state.value(QStringLiteral("grid")).toMap());
    if (!o.value("items").isArray())
        return std::nullopt;
    std::optional<GridLayout> layout;
    if (o.value("items").toArray().isEmpty()) {
        GridLayout empty;
        empty.cols = o.value("cols").toInt(12);
        empty.row_h = o.value("row_h").toInt(kGridRowComfortable);
        empty.margin = o.value("margin").toInt(4);
        clamp_grid(empty);
        layout = empty;
    } else {
        layout = from_json(o, TileIds::Keep);
    }
    if (layout)
        layout->pristine = o.value("pristine").toBool();
    return layout;
}

NamedLayouts parse_named(const QString& text) {
    NamedLayouts out;
    if (text.trimmed().isEmpty())
        return out;
    const QJsonDocument doc = QJsonDocument::fromJson(text.toUtf8());
    if (doc.isObject())
        out.all = doc.object();
    else
        out.damaged = true;
    return out;
}

QString named_to_text(const QJsonObject& all) {
    return QString::fromUtf8(QJsonDocument(all).toJson(QJsonDocument::Compact));
}

} // namespace fincept::screens::grid_codec
