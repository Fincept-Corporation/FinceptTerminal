// resources/charts/klinechart.html with its real chart library, in a JavaScript engine without a
// browser (tests/stubs/chart_page/browser.js stands in for one): the drawing tools, what the page
// reports of the user's drawings and settings, and what the host puts back.
#include <QFile>
#include <QJSEngine>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QtTest>

#include <memory>

namespace {

QString file_text(const QString& path) {
    QFile f(QStringLiteral(FINCEPT_SOURCE_DIR "/") + path);
    return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
}

QString page_html() {
    static const QString html = file_text(QStringLiteral("resources/charts/klinechart.html"));
    return html;
}

/// What the toolbar's buttons do when clicked.
QStringList button_actions() {
    QStringList out;
    static const QRegularExpression re(QStringLiteral("onclick=\"([^\"]+)\""));
    for (auto it = re.globalMatch(page_html()); it.hasNext();)
        out << it.next().captured(1);
    return out;
}

QJsonObject to_object(const QString& json) {
    return QJsonDocument::fromJson(json.toUtf8()).object();
}

class Page {
  public:
    Page() {
        run(file_text(QStringLiteral("tests/stubs/chart_page/browser.js")));
        run(file_text(QStringLiteral("resources/charts/vendor/klinecharts.min.js")));
        const QString html = page_html();
        const qsizetype from = html.lastIndexOf(QLatin1String("<script>")) + 8;
        run(html.mid(from, html.lastIndexOf(QLatin1String("</script>")) - from));
        settle();
    }

    QJSValue run(const QString& code) {
        const QJSValue v = engine_.evaluate(code);
        if (v.isError())
            errors_ << QStringLiteral("%1 (line %2) in: %3")
                           .arg(v.toString())
                           .arg(v.property(QStringLiteral("lineNumber")).toInt())
                           .arg(code.left(120));
        return v;
    }
    QString text(const QString& code) { return run(code).toString(); }
    double number(const QString& code) { return run(code).toNumber(); }
    bool yes(const QString& code) { return run(code).toBool(); }

    /// Frames, timers and the library's promises.
    void settle() {
        for (int i = 0; i < 5; ++i) {
            run(QStringLiteral("runWaiting()"));
            QCoreApplication::processEvents();
        }
    }

    /// `n` bars of `secs` from 2026-12-22 14:30 UTC, closes 100, 101, …; then no drawings, as the
    /// host does after every set of candles.
    void load(int n = 60, int secs = 900, int series = 1) {
        run(QStringLiteral("window.setCandles(bars(%1, %2), {bar: %2, refresh: false})").arg(n).arg(secs));
        run(QStringLiteral("window.setDrawings(%1, [], '', true)").arg(series));
        settle();
    }

    QJsonObject state() { return to_object(text(QStringLiteral("window.chartState()"))); }
    QJsonArray drawings() { return state().value(QStringLiteral("drawings")).toArray(); }
    int revision() {
        const QString title = text(QStringLiteral("document.title"));
        return title.startsWith(QLatin1String("KLineChart #")) ? title.mid(12).toInt() : 0;
    }

    QStringList errors_;

  private:
    QJSEngine engine_;
};

const char* const kBars = R"(
function bars(n, secs) {
  var out = [];
  for (var i = 0; i < n; i++)
    out.push({ timestamp: Date.UTC(2026, 11, 22, 14, 30) + i * secs * 1000, open: 100 + i, high: 102 + i, low: 98 + i,
               close: 100 + i, volume: 1000 });
  return out;
}
)";

QJsonObject segment(const QString& id, double t1, int i1, double v1, double t2, int i2, double v2,
                    const QString& pane = {}) {
    return {{QStringLiteral("id"), id},
            {QStringLiteral("name"), QStringLiteral("segment")},
            {QStringLiteral("pane"), pane},
            {QStringLiteral("text"), QString()},
            {QStringLiteral("points"),
             QJsonArray{QJsonObject{{QStringLiteral("t"), t1}, {QStringLiteral("i"), i1}, {QStringLiteral("v"), v1}},
                        QJsonObject{{QStringLiteral("t"), t2}, {QStringLiteral("i"), i2}, {QStringLiteral("v"), v2}}}}};
}

QString js_of(const QJsonArray& a) {
    return QString::fromUtf8(QJsonDocument(a).toJson(QJsonDocument::Compact));
}

} // namespace

class TstChartPage : public QObject {
    Q_OBJECT

    std::unique_ptr<Page> p_;
    double first_ = 0;

    double bar(int i, int secs = 900) const { return first_ + double(i) * secs * 1000; }

  private slots:
    void init() {
        p_ = std::make_unique<Page>();
        p_->run(QString::fromLatin1(kBars));
        first_ = p_->number(QStringLiteral("Date.UTC(2026, 11, 22, 14, 30)"));
        QVERIFY2(p_->errors_.isEmpty(), qPrintable(p_->errors_.join(QLatin1Char('\n'))));
        QVERIFY(p_->yes(QStringLiteral("window._chartReady === true")));
    }
    void cleanup() {
        QVERIFY2(p_->errors_.isEmpty(), qPrintable(p_->errors_.join(QLatin1Char('\n'))));
        QVERIFY2(!p_->text(QStringLiteral("document.getElementById('debug').textContent")).contains(QLatin1String("err")),
                 qPrintable(p_->text(QStringLiteral("document.getElementById('debug').textContent"))));
    }

    // ── The toolbar ──────────────────────────────────────────────────────────
    void every_button_does_something_without_an_error() {
        p_->load();
        const QStringList actions = button_actions();
        QVERIFY(actions.size() > 40);
        const QString is_on = QStringLiteral("JSON.parse(window.chartState()).indicators.some(function(i) { "
                                             "return i.name === '%1'; })");
        for (const QString& action : actions) {
            const bool indicator = action.startsWith(QLatin1String("toggleIndicator("));
            const QString name = action.section(QLatin1Char('\''), 1, 1);
            const bool was_on = indicator && p_->yes(is_on.arg(name));
            p_->run(QStringLiteral("answer = null;") + action);
            p_->settle();
            if (indicator) {
                QCOMPARE(p_->yes(is_on.arg(name)), !was_on);
                p_->run(action); // back: two dozen panes at once take minutes to paint here
            }
        }
    }

    void every_drawing_tool_draws() {
        p_->load();
        int tools = 0;
        for (const QString& action : button_actions()) {
            if (!action.startsWith(QLatin1String("addOverlay(")))
                continue;
            ++tools;
            const QString name = action.section(QLatin1Char('\''), 1, 1);
            p_->run(QStringLiteral("answer = 'a note';") + action);
            const QStringList places{QStringLiteral("300, 120"), QStringLiteral("420, 200"), QStringLiteral("500, 90"),
                                     QStringLiteral("560, 220")};
            QJsonArray drawn;
            for (int i = 0; i < places.size() && drawn.isEmpty(); ++i) {
                p_->run(QStringLiteral("click(%1)").arg(places.at(i)));
                drawn = p_->drawings();
            }
            QVERIFY2(drawn.size() == 1, qPrintable(name));
            QCOMPARE(drawn.first().toObject().value(QStringLiteral("name")).toString(), name);
            p_->run(QStringLiteral("window.removeAllOverlays()"));
            QVERIFY(p_->drawings().isEmpty());
        }
        QCOMPARE(tools, 15);
    }

    void plus_zooms_in() {
        p_->load();
        const double before = p_->number(QStringLiteral("chart.getBarSpace()"));
        for (const QString& action : button_actions()) {
            if (action.contains(QLatin1String("zoomAtCoordinate(1.25)")))
                p_->run(action);
        }
        QVERIFY(p_->number(QStringLiteral("chart.getBarSpace()")) > before);
        QVERIFY(page_html().contains(QLatin1String("zoomAtCoordinate(1.25)\" title=\"Zoom In\"")));
        QVERIFY(page_html().contains(QLatin1String("zoomAtCoordinate(0.8)\" title=\"Zoom Out\"")));
    }

    // ── Drawings ─────────────────────────────────────────────────────────────
    void a_drawing_is_reported_with_its_bars() {
        p_->load(60, 900, 7);
        QCOMPARE(p_->revision(), 0); // nothing the host did is a change of the user
        p_->run(QStringLiteral("addOverlay('segment'); click(600, 120); click(700, 200);"));
        QVERIFY(p_->revision() > 0);

        const QJsonObject state = p_->state();
        QCOMPARE(state.value(QStringLiteral("seq")).toInt(), 7);
        const QJsonArray drawings = state.value(QStringLiteral("drawings")).toArray();
        QCOMPARE(drawings.size(), 1);
        const QJsonObject d = drawings.first().toObject();
        QCOMPARE(d.value(QStringLiteral("pane")).toString(), QString());
        const QJsonArray points = d.value(QStringLiteral("points")).toArray();
        QCOMPARE(points.size(), 2);
        for (const auto& v : points) {
            const QJsonObject point = v.toObject();
            const int i = point.value(QStringLiteral("i")).toInt(-1);
            QVERIFY2(i >= 0 && i < 60, qPrintable(js_of(points)));
            QCOMPARE(point.value(QStringLiteral("t")).toDouble(), bar(i));
            QVERIFY(point.value(QStringLiteral("v")).isDouble());
        }
        QVERIFY(points.at(0).toObject().value(QStringLiteral("i")).toInt() <
                points.at(1).toObject().value(QStringLiteral("i")).toInt());
        QVERIFY(points.at(0).toObject().value(QStringLiteral("v")).toDouble() >
                points.at(1).toObject().value(QStringLiteral("v")).toDouble());
    }

    void saved_drawings_come_back() {
        p_->load();
        const QJsonArray saved{segment(QStringLiteral("a"), bar(10), 10, 105.5, bar(30), 30, 120.25),
                               segment(QStringLiteral("b"), bar(50), 50, 140, bar(59), 59, 150)};
        QCOMPARE(p_->text(QStringLiteral("window.setDrawings(2, %1, 'two', false)").arg(js_of(saved))), QString());
        p_->settle();
        QVERIFY(p_->yes(QStringLiteral("chart.getOverlayById('a') !== null && chart.getOverlayById('b') !== null")));
        QCOMPARE(p_->text(QStringLiteral("document.getElementById('drawingNote').textContent")), QStringLiteral("two"));
        QCOMPARE(p_->revision(), 0);
        QCOMPARE(p_->drawings(), saved);

        // The next set leaves out one of them and moves the other.
        const QJsonArray next{segment(QStringLiteral("b"), bar(51), 51, 141, bar(59), 59, 150)};
        p_->run(QStringLiteral("window.setDrawings(3, %1, '', false)").arg(js_of(next)));
        QVERIFY(p_->yes(QStringLiteral("chart.getOverlayById('a') === null")));
        QCOMPARE(p_->drawings(), next);
        QCOMPARE(p_->state().value(QStringLiteral("seq")).toInt(), 3);
        QCOMPARE(p_->revision(), 0);
    }

    void a_price_level_stays_selected_when_new_bars_come() {
        p_->load();
        p_->run(QStringLiteral("addOverlay('horizontalStraightLine'); click(600, 150);"));
        QVERIFY(!p_->yes(QStringLiteral("document.getElementById('removeDrawingBtn').disabled")));
        QJsonObject level = p_->drawings().first().toObject();
        const double price = level.value(QStringLiteral("points")).toArray().first().toObject().value(QStringLiteral("v")).toDouble();
        level[QStringLiteral("points")] = QJsonArray{QJsonObject{{QStringLiteral("v"), price}}}; // as the host keeps it
        p_->run(QStringLiteral("window.setCandles(bars(61, 900), {bar: 900, refresh: true}); "
                               "window.setDrawings(2, %1, '', false)")
                    .arg(js_of({level})));
        p_->settle();
        QVERIFY(!p_->yes(QStringLiteral("document.getElementById('removeDrawingBtn').disabled")));
        QCOMPARE(p_->drawings().size(), 1);
    }

    void a_saved_point_beyond_the_last_bar_is_shown() {
        p_->load(60);
        QJsonObject ahead = segment(QStringLiteral("a"), bar(50), 50, 140, 0, 65, 150);
        QJsonArray points = ahead.value(QStringLiteral("points")).toArray();
        points[1] = QJsonObject{{QStringLiteral("i"), 65}, {QStringLiteral("v"), 150}}; // no bar there yet
        ahead[QStringLiteral("points")] = points;
        p_->run(QStringLiteral("window.setDrawings(2, %1, '', false)").arg(js_of({ahead})));
        p_->settle();
        QCOMPARE(p_->drawings(), QJsonArray{ahead});
    }

    void a_saved_drawing_with_too_few_points_does_not_wait_for_the_mouse() {
        p_->load();
        QJsonObject half = segment(QStringLiteral("a"), bar(10), 10, 105, bar(30), 30, 120);
        half[QStringLiteral("points")] = QJsonArray{half.value(QStringLiteral("points")).toArray().first()};
        p_->run(QStringLiteral("window.setDrawings(2, %1, '', false)").arg(js_of({half})));
        QVERIFY(p_->yes(QStringLiteral("chart.getOverlayById('a') === null")));
        p_->run(QStringLiteral("click(400, 100)"));
        QCOMPARE(p_->revision(), 0);
        QCOMPARE(p_->drawings(), QJsonArray{half}); // kept, not lost
    }

    void a_line_finished_in_the_last_moment_is_handed_over() {
        p_->load(60, 900, 4);
        p_->run(QStringLiteral("addOverlay('segment'); click(700, 120); click(820, 200);"));
        const QJsonObject before =
            to_object(p_->text(QStringLiteral("window.setDrawings(5, [], '', true)"))); // another symbol
        QCOMPARE(before.value(QStringLiteral("seq")).toInt(), 4);
        QCOMPARE(before.value(QStringLiteral("drawings")).toArray().size(), 1);
        QVERIFY(p_->drawings().isEmpty());
        QCOMPARE(p_->text(QStringLiteral("window.setDrawings(6, [], '', true)")), QString()); // once
    }

    void a_moved_drawing_is_reported() {
        p_->load();
        p_->run(QStringLiteral("window.setDrawings(2, %1, '', false)")
                    .arg(js_of({segment(QStringLiteral("a"), bar(20), 20, 125, bar(50), 50, 125)})));
        p_->settle();
        const QString pixel = QStringLiteral("chart.convertToPixel({dataIndex: %1, value: 125}, {paneId: 'candle_pane'}).%2");
        const double x = p_->number(pixel.arg(35).arg(QLatin1Char('x')));
        const double y = p_->number(pixel.arg(35).arg(QLatin1Char('y')));
        p_->run(QStringLiteral("drag(%1, %2, %1, %3)").arg(x).arg(y).arg(y + 40));
        QVERIFY(p_->revision() > 0);
        const QJsonArray points = p_->drawings().first().toObject().value(QStringLiteral("points")).toArray();
        QVERIFY(points.at(0).toObject().value(QStringLiteral("v")).toDouble() < 125);
        QCOMPARE(points.at(0).toObject().value(QStringLiteral("v")), points.at(1).toObject().value(QStringLiteral("v")));
        QCOMPARE(points.at(0).toObject().value(QStringLiteral("i")).toInt(), 20);
    }

    void clearing_drawings_asks_and_leaves_the_position_line() {
        p_->load();
        p_->run(QStringLiteral("window.setPositionLine(120, 'ENTRY 120', '#00ff00')"));
        const QJsonArray two{segment(QStringLiteral("a"), bar(10), 10, 105, bar(30), 30, 120),
                             segment(QStringLiteral("b"), bar(50), 50, 140, bar(59), 59, 150)};
        p_->run(QStringLiteral("window.setDrawings(2, %1, '', false); asked = []; answer = false;").arg(js_of(two)));
        p_->run(QStringLiteral("window.removeAllOverlays()"));
        QCOMPARE(p_->number(QStringLiteral("asked.length")), 1.0);
        QCOMPARE(p_->drawings().size(), 2);
        QCOMPARE(p_->revision(), 0);

        p_->run(QStringLiteral("answer = true; window.removeAllOverlays()"));
        QVERIFY(p_->drawings().isEmpty());
        QCOMPARE(p_->revision(), 1);
        QVERIFY(p_->yes(QStringLiteral("chart.getOverlayById(window.__posOverlayId) !== null")));
    }

    void the_selected_drawing_can_be_removed_alone() {
        p_->load();
        QVERIFY(p_->yes(QStringLiteral("document.getElementById('removeDrawingBtn').disabled")));
        p_->run(QStringLiteral("window.setDrawings(2, %1, '', false)")
                    .arg(js_of({segment(QStringLiteral("a"), bar(20), 20, 125, bar(50), 50, 125),
                                segment(QStringLiteral("b"), bar(50), 50, 140, bar(59), 59, 150)})));
        p_->settle();
        QVERIFY(!p_->yes(QStringLiteral("key('Delete')"))); // nothing selected: the key is not taken
        const QString pixel = QStringLiteral("chart.convertToPixel({dataIndex: 35, value: 125}, {paneId: 'candle_pane'})");
        p_->run(QStringLiteral("var at = %1; click(at.x, at.y);").arg(pixel));
        QVERIFY(!p_->yes(QStringLiteral("document.getElementById('removeDrawingBtn').disabled")));
        QVERIFY(p_->yes(QStringLiteral("key('Delete')")));
        const QJsonArray left = p_->drawings();
        QCOMPARE(left.size(), 1);
        QCOMPARE(left.first().toObject().value(QStringLiteral("id")).toString(), QStringLiteral("b"));
        QVERIFY(p_->revision() > 0);
        QVERIFY(p_->yes(QStringLiteral("document.getElementById('removeDrawingBtn').disabled")));
    }

    void a_drawing_begun_can_be_given_up() {
        p_->load();
        QVERIFY(!p_->yes(QStringLiteral("key('Escape')"))); // the shell's when nothing is being drawn
        p_->run(QStringLiteral("addOverlay('segment'); click(700, 120);"));
        QVERIFY(p_->yes(QStringLiteral("key('Escape')")));
        p_->run(QStringLiteral("click(820, 200); click(840, 220);"));
        QVERIFY(p_->drawings().isEmpty());

        // Another tool instead of the one begun: that one alone is finished.
        p_->run(QStringLiteral("addOverlay('segment'); click(700, 120); addOverlay('horizontalStraightLine'); "
                               "click(600, 150);"));
        QCOMPARE(p_->drawings().size(), 1);
        QCOMPARE(p_->drawings().first().toObject().value(QStringLiteral("name")).toString(),
                 QStringLiteral("horizontalStraightLine"));
    }

    void new_bars_leave_a_drawing_begun_alone_and_another_symbol_ends_it() {
        p_->load();
        p_->run(QStringLiteral("addOverlay('segment'); click(700, 120);"));
        p_->run(QStringLiteral("window.setCandles(bars(61, 900), {bar: 900, refresh: true}); "
                               "window.setDrawings(2, [], '', false)"));
        p_->settle();
        p_->run(QStringLiteral("click(820, 200)"));
        QCOMPARE(p_->drawings().size(), 1);

        p_->run(QStringLiteral("addOverlay('segment'); click(700, 120); window.setDrawings(3, [], '', true)"));
        p_->run(QStringLiteral("click(820, 200); click(850, 210);"));
        QVERIFY(p_->drawings().isEmpty());
    }

    void two_clicks_on_one_spot_are_no_line() {
        p_->load();
        p_->run(QStringLiteral("addOverlay('segment'); click(700, 120); click(700, 120);"));
        QVERIFY(p_->drawings().isEmpty());
        QCOMPARE(p_->revision(), 0);
    }

    void a_drawing_waits_for_its_indicator() {
        p_->load();
        const QJsonArray on_rsi{segment(QStringLiteral("r"), bar(20), 20, 70, bar(50), 50, 70, QStringLiteral("RSI"))};
        p_->run(QStringLiteral("window.setDrawings(2, %1, '', false)").arg(js_of(on_rsi)));
        QVERIFY(p_->yes(QStringLiteral("chart.getOverlayById('r') === null")));
        QCOMPARE(p_->drawings(), on_rsi);

        p_->run(QStringLiteral("window.toggleIndicator('RSI')"));
        p_->settle();
        QVERIFY(p_->yes(QStringLiteral("chart.getOverlayById('r') !== null")));
        QCOMPARE(p_->text(QStringLiteral("chart.getOverlayById('r').paneId")), QStringLiteral("pane_RSI"));

        // "Clear Draw" removes what is seen; what waits stays.
        p_->run(QStringLiteral("window.toggleIndicator('RSI'); window.removeAllOverlays()"));
        QVERIFY(p_->yes(QStringLiteral("chart.getOverlayById('r') === null")));
        QCOMPARE(p_->drawings(), on_rsi);
    }

    void an_annotation_says_what_was_typed() {
        p_->load();
        p_->run(QStringLiteral("asked = []; answer = ' Breakout '; addOverlay('simpleAnnotation'); click(700, 120);"));
        QCOMPARE(p_->number(QStringLiteral("asked.length")), 1.0);
        QCOMPARE(p_->drawings().size(), 1);
        QCOMPARE(p_->drawings().first().toObject().value(QStringLiteral("text")).toString(), QStringLiteral("Breakout"));
        p_->run(QStringLiteral("answer = null; addOverlay('simpleAnnotation'); click(600, 120);"));
        p_->run(QStringLiteral("answer = '  '; addOverlay('simpleAnnotation'); click(600, 160);"));
        QCOMPARE(p_->drawings().size(), 1);
    }

    // ── Settings ─────────────────────────────────────────────────────────────
    void settings_come_back() {
        p_->load();
        const QJsonObject start = p_->state();
        QCOMPARE(start.value(QStringLiteral("type")).toString(), QStringLiteral("candle_solid"));
        QCOMPARE(start.value(QStringLiteral("indicators")).toArray().size(), 1);

        p_->run(QStringLiteral("window.applySettings({type: 'area', scale: 'log', indicators: "
                               "[{name: 'MA', params: [5, 20]}, {name: 'RSI', params: [14]}]})"));
        p_->settle();
        QCOMPARE(p_->revision(), 0); // the host's doing
        QJsonObject s = p_->state();
        QCOMPARE(s.value(QStringLiteral("type")).toString(), QStringLiteral("area"));
        QCOMPARE(s.value(QStringLiteral("scale")).toString(), QStringLiteral("log"));
        const QJsonArray expected{
            QJsonObject{{QStringLiteral("name"), QStringLiteral("MA")}, {QStringLiteral("params"), QJsonArray{5, 20}}},
            QJsonObject{{QStringLiteral("name"), QStringLiteral("RSI")}, {QStringLiteral("params"), QJsonArray{14}}}};
        QCOMPARE(s.value(QStringLiteral("indicators")).toArray(), expected);
        QCOMPARE(p_->text(QStringLiteral("document.getElementById('scaleBtn').textContent")),
                 QStringLiteral("Scale log \u25BE"));

        // From a newer version: what this chart does not have is left out.
        p_->run(QStringLiteral("window.applySettings({type: 'renko', scale: 'sqrt', indicators: "
                               "[{name: 'NOPE'}, null, {name: 'VWAP'}]})"));
        s = p_->state();
        QCOMPARE(s.value(QStringLiteral("type")).toString(), QStringLiteral("area"));
        QCOMPARE(s.value(QStringLiteral("indicators")).toArray().size(), 1);

        p_->run(QStringLiteral("window.applySettings({})"));
        s = p_->state();
        for (const auto& key : {QStringLiteral("type"), QStringLiteral("scale"), QStringLiteral("indicators")})
            QCOMPARE(s.value(key), start.value(key));
    }

    void the_users_settings_are_reported() {
        p_->load();
        p_->run(QStringLiteral("setChartType('ohlc')"));
        QCOMPARE(p_->revision(), 1);
        p_->run(QStringLiteral("setScale('percentage')"));
        QCOMPARE(p_->revision(), 2);
        p_->run(QStringLiteral("toggleIndicator('MACD')"));
        QCOMPARE(p_->revision(), 3);
        p_->run(QStringLiteral("toggleIndicator('VOL')"));
        QCOMPARE(p_->revision(), 4);
        const QJsonObject s = p_->state();
        QCOMPARE(s.value(QStringLiteral("type")).toString(), QStringLiteral("ohlc"));
        QCOMPARE(s.value(QStringLiteral("scale")).toString(), QStringLiteral("percentage"));
        const QJsonArray indicators = s.value(QStringLiteral("indicators")).toArray();
        QCOMPARE(indicators.size(), 1);
        QCOMPARE(indicators.first().toObject().value(QStringLiteral("name")).toString(), QStringLiteral("MACD"));
    }

    void an_indicators_numbers_can_be_changed() {
        p_->load();
        const auto params = [this](const QString& name) {
            for (const auto& v : p_->state().value(QStringLiteral("indicators")).toArray()) {
                if (v.toObject().value(QStringLiteral("name")).toString() == name)
                    return v.toObject().value(QStringLiteral("params")).toArray();
            }
            return QJsonArray{-1};
        };
        p_->run(QStringLiteral("window.addIndicator('MA'); window.addIndicator('BOLL'); asked = [];"));
        // The chip of an indicator with numbers has its name, the pencil and the cross.
        QCOMPARE(p_->number(QStringLiteral("document.getElementById('activeInds').children[1].children.length")), 3.0);

        p_->run(QStringLiteral("answer = '7, 21'; window.editIndicatorParams('MA')"));
        QVERIFY(p_->text(QStringLiteral("asked[0]")).endsWith(QStringLiteral("|5,10,30,60"))); // what it has now
        QCOMPARE(params(QStringLiteral("MA")), (QJsonArray{7, 21}));

        // Bollinger bands take two numbers: one is not enough, nor are words, nothing or zero.
        const QJsonArray bands = params(QStringLiteral("BOLL"));
        for (const char* const wrong : {"20", "20,x", "", "0,2", "20,2,3"}) {
            p_->run(QStringLiteral("asked = []; answer = '%1'; window.editIndicatorParams('BOLL')")
                        .arg(QLatin1String(wrong)));
            QCOMPARE(p_->number(QStringLiteral("asked.length")), 2.0); // the question and the reason
            QCOMPARE(params(QStringLiteral("BOLL")), bands);
        }
        p_->run(QStringLiteral("answer = '10,1.5'; window.editIndicatorParams('BOLL')"));
        QCOMPARE(params(QStringLiteral("BOLL")), (QJsonArray{10, 1.5}));
    }

    void the_hosts_words_are_used() {
        p_->load();
        p_->run(QStringLiteral("window.setTexts({removeDrawing: 'Zeichnung entfernen', clearDrawings: 'Alle %1?', "
                               "annotationText: ''})"));
        QCOMPARE(p_->text(QStringLiteral("document.getElementById('removeDrawingBtn').textContent")),
                 QStringLiteral("Zeichnung entfernen"));
        p_->run(QStringLiteral("window.setDrawings(2, %1, '', false); asked = []; answer = false; "
                               "window.removeAllOverlays();")
                    .arg(js_of({segment(QStringLiteral("a"), bar(10), 10, 105, bar(30), 30, 120),
                                segment(QStringLiteral("b"), bar(50), 50, 140, bar(59), 59, 150)})));
        QCOMPARE(p_->text(QStringLiteral("asked[0]")), QStringLiteral("Alle 2?"));
    }

    // ── Bars and axes ────────────────────────────────────────────────────────
    void vwap_starts_with_the_session() {
        const QString vwap = QStringLiteral(
            "JSON.stringify(chart.getIndicatorByPaneId('candle_pane', 'VWAP').result.map(function(r) { "
            "return r.vwap === undefined ? null : r.vwap; }))");
        p_->run(QStringLiteral("var b = bars(4, 900); b[0].session = b[1].session = 1; b[2].session = b[3].session = 2; "
                               "b[3].volume = 3000; window.setCandles(b, {bar: 900}); window.addIndicator('VWAP');"));
        p_->settle();
        // Typical prices 100, 101 | 102, 103 with 1000, 1000 | 1000, 3000 traded.
        QCOMPARE(p_->text(vwap), QStringLiteral("[100,100.5,102,102.75]"));

        // Not told: the UTC day.
        p_->run(QStringLiteral("window.setCandles(bars(3, 43200), {bar: 43200})")); // 14:30, 02:30, 14:30
        p_->settle();
        QCOMPARE(p_->text(vwap), QStringLiteral("[100,101,101.5]"));

        // A day bar is a session of its own, and nothing traded has no average.
        p_->run(QStringLiteral("window.setCandles(bars(2, 86400), {bar: 86400})"));
        p_->settle();
        QCOMPARE(p_->text(vwap), QStringLiteral("[null,null]"));
        p_->run(QStringLiteral("var n = bars(2, 900); n[0].volume = 0; window.setCandles(n, {bar: 900})"));
        p_->settle();
        QCOMPARE(p_->text(vwap), QStringLiteral("[null,101]"));
    }

    void newer_bars_keep_the_users_view() {
        p_->load(300);
        const QString edge = QStringLiteral("chart.getDataList()[Math.max(0, chart.getVisibleRange().realTo - 2)].timestamp");
        p_->run(QStringLiteral("chart.setBarSpace(12); chart.scrollByDistance(600);")); // into the past
        p_->settle();
        const double at_edge = p_->number(edge);
        QVERIFY(at_edge < bar(299));
        p_->run(QStringLiteral("window.setCandles(bars(302, 900), {bar: 900, refresh: true})"));
        p_->settle();
        QCOMPARE(p_->number(QStringLiteral("chart.getBarSpace()")), 12.0);
        QCOMPARE(p_->number(edge), at_edge);

        // At the latest bar: the same distance from the edge.
        p_->run(QStringLiteral("chart.scrollToRealTime();"));
        p_->settle();
        const double distance = p_->number(QStringLiteral("chart.getOffsetRightDistance()"));
        p_->run(QStringLiteral("window.setCandles(bars(303, 900), {bar: 900, refresh: true})"));
        p_->settle();
        QVERIFY(qAbs(p_->number(QStringLiteral("chart.getOffsetRightDistance()")) - distance) <= 12);

        // Another series starts at the default zoom.
        p_->run(QStringLiteral("window.setCandles(bars(300, 3600), {bar: 3600, refresh: false})"));
        p_->settle();
        QCOMPARE(p_->number(QStringLiteral("chart.getBarSpace()")), 6.0);
    }

    void a_day_bar_has_a_date_and_no_time() {
        const QString drawn = QStringLiteral("drawn.filter(function(t) { return /^2026-|^2027-/.test(t); })[0]");
        p_->load(60, 900);
        p_->run(QStringLiteral("drawn = []; moveTo(700, 100);"));
        const QString intraday = p_->text(drawn);
        QVERIFY2(QRegularExpression(QStringLiteral("^2026-12-2\\d \\d\\d:\\d\\d$")).match(intraday).hasMatch(),
                 qPrintable(intraday));
        p_->load(60, 86400);
        p_->run(QStringLiteral("drawn = []; moveTo(700, 100);"));
        const QString by_day = p_->text(drawn);
        QVERIFY2(QRegularExpression(QStringLiteral("^202\\d-\\d\\d-\\d\\d$")).match(by_day).hasMatch(), qPrintable(by_day));
    }

    void other_decimals_show_at_once() {
        p_->load(60);
        p_->run(QStringLiteral("drawn = []; window.setPrecision(5, 0);"));
        p_->settle();
        QVERIFY(p_->yes(QStringLiteral("drawn.indexOf('159.00000') >= 0"))); // the last price
        p_->run(QStringLiteral("drawn = []; window.setPrecision(1, 0);"));
        p_->settle();
        QVERIFY(p_->yes(QStringLiteral("drawn.indexOf('159.0') >= 0")));
    }

    void an_unknown_zone_keeps_the_old_one() {
        p_->run(QStringLiteral("window.setTimezone('Asia/Tokyo'); window.setTimezone('No/Where');"));
        QCOMPARE(p_->text(QStringLiteral("chart.getTimezone()")), QStringLiteral("Asia/Tokyo"));
    }
};

QTEST_GUILESS_MAIN(TstChartPage)
#include "tst_chart_page.moc"
