// PanelContents.h — which contents a layout gives its panels, and what of a screen's
// state a layout may store or replace; and the fields of LayoutTypes this needs.

#include "core/layout/LayoutTypes.h"
#include "core/layout/PanelContents.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>
#include <QTimeZone>

using namespace fincept;
using namespace fincept::layout;

class TstPanelContents : public QObject {
    Q_OBJECT

    static QDateTime at(int minute) { return QDateTime(QDate(2026, 3, 2), QTime(14, minute), QTimeZone::UTC); }

    static QJsonObject shows(const QString& symbol) { return QJsonObject{{"symbol", symbol}}; }

    static PanelState panel(const QJsonObject& contents, bool pending = false) {
        PanelState p;
        p.type_id = QStringLiteral("equity_research");
        p.state_version = 3;
        if (!contents.isEmpty())
            p.state_blob = QJsonDocument(contents).toJson(QJsonDocument::Compact);
        p.contents_pending = pending;
        return p;
    }

  private slots:
    void a_layout_the_user_opens_comes_back_as_saved() {
        const auto c = panel_contents::choose(Contents::AsSaved, panel(shows("AAPL")), shows("MSFT"), at(30), at(10));
        QCOMPARE(c.state, shows("AAPL"));
        QCOMPARE(c.version, 3);
        QVERIFY(c.from_layout);
    }

    void a_layout_saved_without_contents_leaves_the_panel_its_own() {
        // Saved by an older build, or while the panel's tab had never been opened.
        const auto c = panel_contents::choose(Contents::AsSaved, panel({}), shows("MSFT"), at(30), at(10));
        QCOMPARE(c.state, shows("MSFT"));
        QVERIFY(!c.from_layout);
        QVERIFY(panel_contents::choose(Contents::AsSaved, panel({}), {}, {}, at(10)).state.isEmpty());
    }

    void going_on_uses_what_the_panel_stored_last() {
        // Also when that is older than the snapshot: the panel was not changed since.
        for (const QDateTime& own_time : {at(5), at(30)}) {
            const auto c =
                panel_contents::choose(Contents::Latest, panel(shows("AAPL")), shows("MSFT"), own_time, at(10));
            QCOMPARE(c.state, shows("MSFT"));
            QCOMPARE(c.version, 3);
            QVERIFY(!c.from_layout);
        }
    }

    void going_on_falls_back_to_the_snapshot() {
        // The panel's own row is gone (cache reset) or belongs to another version of the screen.
        const auto c = panel_contents::choose(Contents::Latest, panel(shows("AAPL")), {}, {}, at(10));
        QCOMPARE(c.state, shows("AAPL"));
        QVERIFY(c.from_layout);
    }

    void contents_not_looked_at_yet_survive_a_restart() {
        // A layout was opened, this tab was not: its own row is from before that.
        const auto older =
            panel_contents::choose(Contents::Latest, panel(shows("AAPL"), true), shows("MSFT"), at(5), at(10));
        QCOMPARE(older.state, shows("AAPL"));
        QVERIFY(older.from_layout);
        // It was opened after the last snapshot: the row is the newer one.
        const auto newer =
            panel_contents::choose(Contents::Latest, panel(shows("AAPL"), true), shows("MSFT"), at(30), at(10));
        QCOMPARE(newer.state, shows("MSFT"));
        QVERIFY(!newer.from_layout);
        // No usable time: the snapshot says these contents are still to come.
        QCOMPARE(panel_contents::choose(Contents::Latest, panel(shows("AAPL"), true), shows("MSFT"), {}, at(10)).state,
                 shows("AAPL"));
        QCOMPARE(panel_contents::choose(Contents::Latest, panel(shows("AAPL"), true), {}, {}, at(10)).state,
                 shows("AAPL"));
        // Pending, but the contents themselves are missing.
        QCOMPARE(panel_contents::choose(Contents::Latest, panel({}, true), shows("MSFT"), at(5), at(10)).state,
                 shows("MSFT"));
    }

    void unreadable_contents_count_as_none() {
        PanelState p = panel({});
        for (const QByteArray& blob :
             {QByteArray("{\"symbol\":"), QByteArray("[1,2]"), QByteArray("\x00\x01", 2), QByteArray("{}")}) {
            p.state_blob = blob;
            const auto c = panel_contents::choose(Contents::AsSaved, p, shows("MSFT"), at(5), at(10));
            QCOMPARE(c.state, shows("MSFT"));
            QVERIFY(!c.from_layout);
        }
    }

    void unfinished_work_is_never_stored_data() {
        QTest::addColumn<QString>("type");
        QTest::addColumn<QStringList>("keys");
        QTest::newRow("chat") << "ai_chat" << QStringList{"draft", "attached_files", "attached_file"};
        QTest::newRow("algo") << "algo_trading" << QStringList{"builder_draft"};
        QTest::newRow("fno") << "fno" << QStringList{"builder"};
        QTest::newRow("spreadsheet") << "excel" << QStringList{"recovery"};
        QTest::newRow("notebook") << "code_editor" << QStringList{"recovery", "recovery_open"};
        QTest::newRow("agents") << "agent_config" << QStringList{"create_draft", "agents_draft", "workflows_draft"};
        QTest::newRow("no such work") << "watchlist" << QStringList{};
    }
    void unfinished_work_is_never_stored() {
        QFETCH(QString, type);
        QFETCH(QStringList, keys);
        QJsonObject state{{"tab", 2}, {"symbol", "AAPL"}};
        const QJsonObject set_up = state;
        for (const QString& k : keys)
            state.insert(k, QStringLiteral("half written"));
        QCOMPARE(panel_contents::without_unfinished_work(type, state), set_up);
    }

    void what_the_user_is_writing_stays() {
        // The layout holds an old draft (an older build stored it); the screen has a new one.
        const QJsonObject saved{{"session", "a"}, {"draft", "old text"}};
        const QJsonObject now{{"session", "b"}, {"draft", "new text"}};
        // The chat ignores a key that is not there, so the draft on screen stays.
        QCOMPARE(panel_contents::for_built_screen("ai_chat", saved, now), (QJsonObject{{"session", "a"}}));

        // The agents page keeps the drafts of pages not built yet in its state: it gets them back.
        const QJsonObject agents_now{{"page", 1}, {"create_draft", "new text"}};
        QCOMPARE(
            panel_contents::for_built_screen("agent_config", {{"page", 4}, {"agents_draft", "old text"}}, agents_now),
            (QJsonObject{{"page", 4}, {"create_draft", "new text"}}));
    }

    void the_list_of_recent_notebooks_stays() {
        const QJsonObject saved{{"path", "a.ipynb"}, {"recent", "old list"}};
        QCOMPARE(panel_contents::for_built_screen("code_editor", saved, {{"recent", "new list"}}),
                 (QJsonObject{{"path", "a.ipynb"}, {"recent", "new list"}}));
        QCOMPARE(panel_contents::for_built_screen("code_editor", saved, {}), (QJsonObject{{"path", "a.ipynb"}}));
    }

    void other_screens_get_the_saved_state_unchanged() {
        const QJsonObject saved{{"draft", "a key of another screen"}, {"recovery", 1}, {"symbol", "AAPL"}};
        QCOMPARE(panel_contents::for_built_screen("watchlist", saved, {{"symbol", "MSFT"}, {"filter", "x"}}), saved);
    }

    void unsaved_workflow_edits_are_not_replaced() {
        QVERIFY(!panel_contents::can_replace_in_use("node_editor"));
        QVERIFY(panel_contents::can_replace_in_use("dashboard"));
        QVERIFY(panel_contents::can_replace_in_use(QString()));
    }

    void the_fields_survive_a_file() {
        const LayoutId day = LayoutId::generate();
        Workspace w;
        w.id = LayoutId::generate();
        FrameLayout f;
        f.panels = {panel(shows("AAPL"), true), panel(shows("MSFT"))};
        w.frames = {f};

        // Written by a build that does not know the open layout: "unknown", not "none".
        QVERIFY(!w.to_json().contains("based_on"));
        QVERIFY(!Workspace::from_json(w.to_json()).based_on.has_value());

        w.based_on = LayoutId{};
        QVERIFY(Workspace::from_json(w.to_json()).based_on.has_value());
        QVERIFY(Workspace::from_json(w.to_json()).based_on->is_null());

        w.based_on = day;
        const Workspace back =
            Workspace::from_json(QJsonDocument::fromJson(QJsonDocument(w.to_json()).toJson()).object());
        QCOMPARE(back.based_on.value_or(LayoutId{}).to_string(), day.to_string());
        QCOMPARE(back.frames.size(), 1);
        QCOMPARE(back.frames.first().panels.size(), 2);
        QVERIFY(back.frames.first().panels.at(0).contents_pending);
        QVERIFY(!back.frames.first().panels.at(1).contents_pending);
        QCOMPARE(panel_contents::state_of(back.frames.first().panels.at(1)), shows("MSFT"));
        // An ordinary panel's entry looks as it always did.
        QVERIFY(!panel(shows("MSFT")).to_json().contains("contents_pending"));
    }
};

QTEST_APPLESS_MAIN(TstPanelContents)
#include "tst_panel_contents.moc"
