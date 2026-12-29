// tst_grid_layout_codec — src/screens/dashboard/canvas/GridLayoutCodec.{h,cpp}: a dashboard layout
// as the stored blob, as JSON and as a panel's state. What a damaged copy gives matters most: whole
// tiles or nothing, and never a grid that cannot be drawn.

#include "screens/dashboard/canvas/GridLayoutCodec.h"

#include <QDataStream>
#include <QJsonArray>
#include <QJsonDocument>
#include <QtTest/QtTest>

using namespace fincept::screens;
using namespace fincept::screens::grid_codec;

namespace {

GridItem tile(const char* id, int x, int y, int w = 4, int h = 5) {
    GridItem i;
    i.id = QString::fromLatin1(id);
    i.instance_id = QStringLiteral("inst-") + i.id;
    i.cell.x = x;
    i.cell.y = y;
    i.cell.w = w;
    i.cell.h = h;
    i.cell.min_w = 2;
    i.cell.min_h = 3;
    return i;
}

GridLayout sample() {
    GridLayout l;
    l.row_h = kGridRowCompact;
    l.margin = 6;
    l.template_id = QStringLiteral("market_overview");
    l.items = {tile("indices", 0, 0), tile("news", 4, 0, 8, 6)};
    l.items[1].config = QJsonObject{{"symbol", QStringLiteral("RELIANCE.NS")},
                                    {"rows", 12},
                                    {"ratio", 0.25},
                                    {"nested", QJsonObject{{"on", true}, {"list", QJsonArray{1, 2, 3}}}}};
    return l;
}

void compare_layouts(const GridLayout& got, const GridLayout& want) {
    QCOMPARE(got.cols, want.cols);
    QCOMPARE(got.row_h, want.row_h);
    QCOMPARE(got.margin, want.margin);
    QCOMPARE(got.template_id, want.template_id);
    QCOMPARE(got.items.size(), want.items.size());
    for (int i = 0; i < got.items.size(); ++i) {
        QCOMPARE(got.items[i].id, want.items[i].id);
        QCOMPARE(got.items[i].instance_id, want.items[i].instance_id);
        QVERIFY(got.items[i].cell == want.items[i].cell);
        QCOMPARE(got.items[i].cell.min_w, want.items[i].cell.min_w);
        QCOMPARE(got.items[i].cell.min_h, want.items[i].cell.min_h);
        QCOMPARE(got.items[i].config, want.items[i].config);
    }
}

/// As the cache database and a saved layout keep a state: as JSON text.
QVariantMap through_text(const QVariantMap& state) {
    const QByteArray text = QJsonDocument(QJsonObject::fromVariantMap(state)).toJson(QJsonDocument::Compact);
    return QJsonDocument::fromJson(text).object().toVariantMap();
}

QByteArray raw(const QString& blob) {
    return QByteArray::fromBase64(blob.toLatin1());
}

} // namespace

class TstGridLayoutCodec : public QObject {
    Q_OBJECT
  private slots:
    void blob_round_trip() {
        GridLayout l = sample();
        l.pristine = true;
        const auto back = from_blob(to_blob(l));
        QVERIFY(back.has_value());
        compare_layouts(*back, l);
        QVERIFY(back->pristine);
        l.pristine = false;
        QVERIFY(!from_blob(to_blob(l))->pristine);
    }

    void blob_that_is_no_layout_gives_nothing() {
        QVERIFY(!from_blob(QString()).has_value());
        QVERIFY(!from_blob(QStringLiteral("not base64 at all !!")).has_value());
        QVERIFY(!from_blob(QStringLiteral("AAAA")).has_value());
        QVERIFY(!from_blob(to_blob(GridLayout{})).has_value()); // no tile
    }

    void blob_cut_short_keeps_the_whole_tiles() {
        const QByteArray whole = raw(to_blob(sample()));
        for (qsizetype n = 0; n <= whole.size(); ++n) {
            const auto back = from_blob(QString::fromLatin1(whole.left(n).toBase64()));
            if (!back)
                continue;
            QVERIFY(back->items.size() == 1 || back->items.size() == 2);
            QCOMPARE(back->items[0].id, QStringLiteral("indices"));
            if (back->items.size() == 2)
                QCOMPARE(back->items[1].config, sample().items[1].config);
        }
        // Without its last byte only the flag at the end is missing.
        const auto back = from_blob(QString::fromLatin1(whole.left(whole.size() - 1).toBase64()));
        QVERIFY(back.has_value());
        QCOMPARE(back->items.size(), qsizetype(2));
        QVERIFY(back->template_id.isEmpty());
        QVERIFY(!back->pristine);
    }

    void blob_with_an_impossible_count_gives_nothing() {
        for (const int count : {0, -1, 101, 2000000000}) {
            QByteArray buf;
            QDataStream s(&buf, QIODevice::WriteOnly);
            s << quint32(0xDA58A101u) << quint32(2) << 12 << 40 << 4 << count;
            QVERIFY(!from_blob(QString::fromLatin1(buf.toBase64())).has_value());
        }
    }

    /// The first format: no magic, no tile settings.
    void blob_of_the_first_format() {
        QByteArray buf;
        QDataStream s(&buf, QIODevice::WriteOnly);
        s << 12 << 60 << 4 << 1;
        s << QStringLiteral("news") << QStringLiteral("old-1") << 8 << 2 << 4 << 5 << 2 << 3;
        const auto back = from_blob(QString::fromLatin1(buf.toBase64()));
        QVERIFY(back.has_value());
        QCOMPARE(back->cols, 12);
        QCOMPARE(back->items.size(), qsizetype(1));
        QCOMPARE(back->items[0].cell.x, 8);
        QVERIFY(back->items[0].config.isEmpty());
        QVERIFY(!back->pristine);
    }

    void a_grid_that_cannot_be_drawn_is_put_right() {
        GridLayout l = sample();
        l.cols = 0;
        l.row_h = 0;
        l.margin = -5;
        l.items[0].cell = GridCell{-3, -7, 0, 0, 0, 0};
        l.items[1].cell = GridCell{500, 100000, 900, 900, 90, 90};
        const auto blob = from_blob(to_blob(l));
        const auto json = from_json(to_json(l), TileIds::Keep);
        for (const auto& back : {blob, json}) {
            QVERIFY(back.has_value());
            QCOMPARE(back->cols, 1);
            QCOMPARE(back->row_h, 10);
            QCOMPARE(back->margin, 0);
            for (const GridItem& i : back->items) {
                QVERIFY(i.cell.w >= 1 && i.cell.h >= 1);
                QVERIFY(i.cell.x >= 0 && i.cell.x + i.cell.w <= back->cols);
                QVERIFY(i.cell.y >= 0 && i.cell.y <= 999);
                QVERIFY(i.cell.min_w <= i.cell.w && i.cell.min_h <= i.cell.h);
            }
        }
    }

    void json_round_trip() {
        const GridLayout l = sample();
        const auto same = from_json(to_json(l), TileIds::Keep);
        QVERIFY(same.has_value());
        compare_layouts(*same, l);
        QVERIFY(!same->pristine);

        const auto fresh = from_json(to_json(l), TileIds::Fresh);
        QVERIFY(fresh.has_value());
        QCOMPARE(fresh->items.size(), l.items.size());
        QVERIFY(fresh->items[0].instance_id != l.items[0].instance_id);
        QVERIFY(fresh->items[0].instance_id != fresh->items[1].instance_id);
        QCOMPARE(fresh->items[1].config, l.items[1].config);
    }

    void json_without_a_usable_tile_gives_nothing() {
        QVERIFY(!from_json(QJsonObject{}, TileIds::Keep).has_value());
        QVERIFY(!from_json(to_json(GridLayout{}), TileIds::Keep).has_value());
        const QJsonObject nameless{{"cols", 12}, {"items", QJsonArray{QJsonObject{{"id", ""}, {"instance_id", "a"}}, 7}}};
        QVERIFY(!from_json(nameless, TileIds::Keep).has_value());
    }

    void state_round_trip() {
        GridLayout l = sample();
        l.pristine = true;
        const auto back = from_state(through_text(to_state(l)));
        QVERIFY(back.has_value());
        compare_layouts(*back, l);
        QVERIFY(back->pristine);
    }

    /// Every tile closed is what the user wanted, not a missing dashboard.
    void state_of_an_emptied_dashboard_is_an_empty_one() {
        GridLayout l;
        l.row_h = kGridRowCompact;
        const auto back = from_state(through_text(to_state(l)));
        QVERIFY(back.has_value());
        QVERIFY(back->items.isEmpty());
        QCOMPARE(back->row_h, kGridRowCompact);
        QCOMPARE(back->cols, 12);
    }

    void state_that_holds_no_grid_gives_nothing() {
        QVERIFY(!from_state({}).has_value());
        QVERIFY(!from_state({{QStringLiteral("pulse"), true}}).has_value());
        QVERIFY(!from_state({{QStringLiteral("grid"), QStringLiteral("text")}}).has_value());
        QVERIFY(!from_state({{QStringLiteral("grid"), QVariantMap{{QStringLiteral("items"), 5}}}}).has_value());
        // Tiles that cannot be read are damage, not an emptied dashboard.
        const QVariantMap broken{{QStringLiteral("items"), QVariantList{QVariantMap{{QStringLiteral("x"), 1}}}}};
        QVERIFY(!from_state({{QStringLiteral("grid"), broken}}).has_value());
    }

    void named_layouts() {
        QVERIFY(!parse_named(QString()).damaged);
        QVERIFY(parse_named(QStringLiteral("  ")).all.isEmpty());
        for (const char* text : {"[]", "{\"Day\": {", "null", "x"}) {
            const NamedLayouts n = parse_named(QString::fromLatin1(text));
            QVERIFY2(n.damaged, text);
            QVERIFY(n.all.isEmpty());
        }
        const QString name = QStringLiteral("Día “A” & 日本");
        const NamedLayouts n = parse_named(named_to_text({{name, to_json(sample())}}));
        QVERIFY(!n.damaged);
        QCOMPARE(n.all.keys(), QStringList{name});
        compare_layouts(*from_json(n.all.value(name).toObject(), TileIds::Keep), sample());
    }
};

QTEST_GUILESS_MAIN(TstGridLayoutCodec)
#include "tst_grid_layout_codec.moc"
