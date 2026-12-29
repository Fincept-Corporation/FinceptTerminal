// tst_screen_readout.cpp
//
// A screen as text for the chat (mcp/core/ScreenReadout.h): what is on it in reading order, whole
// tables, also of a panel behind another tab, and never a key or a password.

#include "mcp/core/ScreenReadout.h"
#include "mcp/core/UiEngine.h"
#include "stubs/mcp_ui_host_fake.h"

#include <QChart>
#include <QChartView>
#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLineSeries>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QTabBar>
#include <QTableWidget>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QtTest>

#include <memory>
#include <optional>

using namespace fincept::mcp::core;
namespace test_host = fincept::mcp::test_host;

namespace {

/// A terminal window whose panels lie in one tab area: only one of them is shown.
struct Window {
    QPointer<QWidget> frame = new QWidget;
    QVBoxLayout* area = new QVBoxLayout(frame);

    Window() {
        frame->setProperty("fincept_test_frame", true);
        frame->resize(900, 700);
    }
    ~Window() { delete frame.data(); }
    QVBoxLayout* panel(const QString& id, const QString& title, bool in_front) {
        auto* p = new QWidget(frame);
        p->setProperty("fincept_test_panel", id);
        p->setWindowTitle(title);
        area->addWidget(p);
        p->setVisible(in_front);
        return new QVBoxLayout(p);
    }
    void show() {
        frame->show();
        QTest::qWait(20);
    }
};

ScreenReadout read(QWidget* panel) {
    const auto answer = std::make_shared<std::optional<ScreenReadout>>();
    QObject ctx;
    read_screen(panel, &ctx, [answer](const ScreenReadout& r) { *answer = r; });
    if (answer->has_value())
        QTest::qFail("answered before it returned", __FILE__, __LINE__);
    for (int i = 0; i < 400 && !answer->has_value(); ++i)
        QTest::qWait(5);
    return answer->value_or(ScreenReadout{});
}

QTableWidget* table(const QStringList& headers, const QList<QStringList>& rows) {
    auto* t = new QTableWidget(static_cast<int>(rows.size()), static_cast<int>(headers.size()));
    t->setHorizontalHeaderLabels(headers);
    for (int r = 0; r < rows.size(); ++r)
        for (int c = 0; c < headers.size(); ++c)
            t->setItem(r, c, new QTableWidgetItem(rows[r].value(c)));
    return t;
}

QLabel* label(const QString& text, const char* object_name = "") {
    auto* l = new QLabel(text);
    l->setObjectName(QString::fromLatin1(object_name));
    return l;
}

} // namespace

class TstScreenReadout : public QObject {
    Q_OBJECT

  private slots:
    void init() { test_host::set_locked(false); }

    void reads_in_order_without_the_buttons() {
        Window w;
        QVBoxLayout* p = w.panel(QStringLiteral("equity_research"), QStringLiteral("Equity Research"), true);
        p->addWidget(label(QStringLiteral("Key figures"), "sectionTitle"));
        auto* tile = new QWidget;
        auto* tl = new QVBoxLayout(tile);
        tl->addWidget(label(QStringLiteral("MARKET CAP")));
        tl->addWidget(label(QStringLiteral("$3.4T")));
        p->addWidget(tile);
        p->addWidget(label(QStringLiteral("●")));
        p->addWidget(new QPushButton(QStringLiteral("REFRESH")));
        auto* year = new QPushButton(QStringLiteral("1Y"));
        year->setCheckable(true);
        year->setChecked(true);
        p->addWidget(year);
        auto* tabs = new QTabBar;
        tabs->addTab(QStringLiteral("Overview"));
        tabs->addTab(QStringLiteral("Financials"));
        tabs->setCurrentIndex(1);
        p->addWidget(tabs);
        auto* form = new QFormLayout;
        auto* currency = new QComboBox;
        currency->addItems({QStringLiteral("USD"), QStringLiteral("EUR")});
        form->addRow(QStringLiteral("Currency"), currency);
        form->addRow(QStringLiteral("Peer"), new QLineEdit(QStringLiteral("PEER.X")));
        form->addRow(QStringLiteral("Note"), new QLineEdit); // empty: nothing to say
        p->addLayout(form);
        auto* check = new QCheckBox(QStringLiteral("Adjusted"));
        check->setChecked(true);
        p->addWidget(check);
        w.show();

        const ScreenReadout r = read(w.frame->findChildren<QWidget*>().first());
        QVERIFY(r.read_at.isValid());
        QCOMPARE(r.title, QStringLiteral("Equity Research"));
        QVERIFY2(r.text.startsWith(QStringLiteral("Screen “Equity Research” of the user's terminal, read on ")),
                 qPrintable(r.text));
        QCOMPARE(r.text.section(QStringLiteral("\n\n"), 1),
                 QStringLiteral("## Key figures\n\n- MARKET CAP: $3.4T\n- Chosen: 1Y\n- Chosen: Financials\n"
                                "- Currency: USD\n- Peer: PEER.X\n- Adjusted: yes"));
    }

    void keys_and_passwords_are_left_out() {
        Window w;
        QVBoxLayout* p = w.panel(QStringLiteral("settings"), QStringLiteral("Settings"), true);
        auto* form = new QFormLayout;
        auto* password = new QLineEdit(QStringLiteral("hunter2"));
        password->setEchoMode(QLineEdit::Password);
        form->addRow(QStringLiteral("Password"), password);
        auto* shown_key = new QLineEdit(QStringLiteral("sk-visible-1")); // its "show" button was pressed
        shown_key->setPlaceholderText(QStringLiteral("API key"));
        form->addRow(QStringLiteral("Key"), shown_key);
        form->addRow(QStringLiteral("Region"), new QLineEdit(QStringLiteral("eu-west")));
        p->addLayout(form);
        auto* secret_box = new QWidget;
        secret_box->setProperty("fincept_secret", true);
        auto* sl = new QVBoxLayout(secret_box);
        sl->addWidget(label(QStringLiteral("token-in-a-label")));
        sl->addWidget(table({QStringLiteral("Key")}, {{QStringLiteral("token-in-a-table")}}));
        auto* note = new QPlainTextEdit(QStringLiteral("token-in-a-text"));
        sl->addWidget(note);
        p->addWidget(secret_box);
        auto* in_cell = new QTableWidget(1, 2);
        in_cell->setItem(0, 0, new QTableWidgetItem(QStringLiteral("broker")));
        auto* cell = new QLineEdit(QStringLiteral("token-in-a-cell"));
        cell->setProperty("fincept_secret", true);
        in_cell->setCellWidget(0, 1, cell);
        p->addWidget(in_cell);
        auto* hidden = new QWidget;
        hidden->setProperty("fincept_agent_hidden", true);
        auto* hl = new QVBoxLayout(hidden);
        hl->addWidget(label(QStringLiteral("approval-text")));
        p->addWidget(hidden);
        w.show();

        const QString text = read(w.frame->findChildren<QWidget*>().first()).text;
        for (const char* never : {"hunter2", "sk-visible-1", "token-in", "approval-text", "•"})
            QVERIFY2(!text.contains(QString::fromUtf8(never)), qPrintable(text));
        QVERIFY2(text.contains(QStringLiteral("- Region: eu-west")) && text.contains(QStringLiteral("broker")),
                 qPrintable(text));
    }

    void tables_come_whole() {
        Window w;
        QVBoxLayout* p = w.panel(QStringLiteral("screener"), QStringLiteral("Screener"), true);
        QStringList headers;
        for (int c = 0; c < 12; ++c)
            headers << QStringLiteral("H%1").arg(c);
        QList<QStringList> rows;
        for (int r = 0; r < 350; ++r) {
            QStringList row;
            for (int c = 0; c < 12; ++c)
                row << QStringLiteral("r%1c%2").arg(r).arg(c);
            rows << row;
        }
        rows[0][1] = QStringLiteral("a|b\nc");
        auto* t = table(headers, rows);
        t->setAccessibleName(QStringLiteral("Results"));
        t->setRowHidden(5, true);
        p->addWidget(t);
        auto* list = new QListWidget;
        list->setAccessibleName(QStringLiteral("Lists"));
        list->addItems({QStringLiteral("Tech"), QStringLiteral("Banks")});
        p->addWidget(list);
        auto* tree = new QTreeWidget;
        tree->setAccessibleName(QStringLiteral("Accounts"));
        tree->setHeaderLabels({QStringLiteral("Name"), QStringLiteral("Cash")});
        auto* parent = new QTreeWidgetItem(tree, {QStringLiteral("Broker"), QStringLiteral("10")});
        new QTreeWidgetItem(parent, {QStringLiteral("Margin"), QStringLiteral("7")});
        parent->setExpanded(true);
        p->addWidget(tree);
        p->addWidget([] {
            auto* empty = new QTableWidget(0, 2);
            empty->setAccessibleName(QStringLiteral("Orders"));
            return empty;
        }());
        w.show();

        const QString text = read(w.frame->findChildren<QWidget*>().first()).text;
        QVERIFY2(text.contains(QStringLiteral("| H0 | H1 | H2 |")) && text.contains(QStringLiteral("| H11 |\n|---|")),
                 qPrintable(text.left(600)));
        QVERIFY(text.contains(QStringLiteral("| r0c0 | a/b c | r0c2 |"))); // a cell stays in its column
        QVERIFY(text.contains(QStringLiteral("| r299c11 |")));
        QVERIFY(!text.contains(QStringLiteral("r5c0")) && !text.contains(QStringLiteral("r349c0")));
        QVERIFY(text.contains(QStringLiteral("more rows are not listed.")));
        QVERIFY(text.contains(QStringLiteral("1 rows are hidden by a filter.")));
        QVERIFY(text.contains(QStringLiteral("- Tech\n- Banks")));
        QVERIFY2(text.contains(QStringLiteral("| Broker | 10 |\n| › Margin | 7 |")), qPrintable(text.right(600)));
        QVERIFY(text.contains(QStringLiteral("- Orders: no rows")));
    }

    void a_screen_behind_another_tab_is_read_as_it_last_looked() {
        Window w;
        w.panel(QStringLiteral("ai_chat"), QStringLiteral("AI Chat"), true);
        QVBoxLayout* p = w.panel(QStringLiteral("portfolio"), QStringLiteral("Portfolio"), false);
        auto* form = new QFormLayout;
        form->addRow(QStringLiteral("Benchmark"), new QLineEdit(QStringLiteral("INDEX")));
        p->addLayout(form);
        p->addWidget(table({QStringLiteral("Symbol"), QStringLiteral("Value")},
                           {{QStringLiteral("XYZ"), QStringLiteral("100")}}));
        auto* closed_box = label(QStringLiteral("an old message"));
        p->addWidget(closed_box);
        closed_box->hide();
        w.show();
        QWidget* panel = p->parentWidget();
        QVERIFY(!panel->isVisible());

        const QString text = read(panel).text;
        QVERIFY2(text.contains(QStringLiteral("behind another tab")), qPrintable(text));
        QVERIFY(text.contains(QStringLiteral("- Benchmark: INDEX")));
        QVERIFY(text.contains(QStringLiteral("| XYZ | 100 |")));
        QVERIFY(!text.contains(QStringLiteral("an old message"))); // hidden on that screen too

        // The engine itself still sees only what is shown: an agent cannot read behind the front.
        fincept::mcp::core::ui::WalkOptions options;
        bool more = false;
        QVERIFY(fincept::mcp::core::ui::collect_nodes(panel, options, &more).isEmpty());
    }

    void charts_in_figures() {
        Window w;
        QVBoxLayout* p = w.panel(QStringLiteral("backtest"), QStringLiteral("Backtest"), true);
        auto* series = new QLineSeries;
        series->setName(QStringLiteral("Equity"));
        series->append(1, 100);
        series->append(2, 90);
        series->append(3, 125.5);
        auto* chart = new QChart;
        chart->setTitle(QStringLiteral("Growth"));
        chart->addSeries(series);
        chart->createDefaultAxes();
        p->addWidget(new QChartView(chart));
        w.show();
        const QString text = read(p->parentWidget()).text;
        QVERIFY2(text.contains(QStringLiteral("**Chart “Growth”**\n- Equity: 3 points from 1 to 3, lowest 90, highest "
                                              "125.5, last 125.5")),
                 qPrintable(text));
    }

    void nothing_to_read() {
        Window w;
        QVBoxLayout* p = w.panel(QStringLiteral("blank"), QStringLiteral("Blank"), true);
        p->addWidget(new QPushButton(QStringLiteral("START")));
        w.show();
        ScreenReadout r = read(p->parentWidget());
        QCOMPARE(r.text, QString());
        QVERIFY(r.read_at.isValid());
        // A locked terminal shows nothing, so nothing is read; the same for a closed panel.
        p->addWidget(label(QStringLiteral("a figure 12")));
        QTest::qWait(10);
        QVERIFY(!read(p->parentWidget()).text.isEmpty());
        test_host::set_locked(true);
        r = read(p->parentWidget());
        QVERIFY(r.text.isEmpty() && !r.read_at.isValid());
        test_host::set_locked(false);
        QVERIFY(read(nullptr).text.isEmpty());
    }

    void no_answer_for_a_caller_that_is_gone() {
        Window w;
        QVBoxLayout* p = w.panel(QStringLiteral("markets"), QStringLiteral("Markets"), true);
        p->addWidget(label(QStringLiteral("text 1")));
        w.show();
        int answers = 0;
        auto* ctx = new QObject;
        read_screen(p->parentWidget(), ctx, [&answers](const ScreenReadout&) { ++answers; });
        delete ctx;
        QTest::qWait(50);
        QCOMPARE(answers, 0);
    }

    void which_screens_are_open() {
        Window w;
        QVBoxLayout* chat = w.panel(QStringLiteral("ai_chat"), QStringLiteral("AI Chat"), true);
        w.panel(QStringLiteral("news"), QStringLiteral("News"), false);
        QVBoxLayout* front = w.panel(QStringLiteral("markets"), QStringLiteral("Markets"), true);
        QVBoxLayout* closed = w.panel(QStringLiteral("forum"), QStringLiteral("Forum"), false);
        closed->parentWidget()->setProperty("fincept_test_closed", true);
        auto* button = new QPushButton(QStringLiteral("ATTACH"));
        chat->addWidget(button);
        Window other;
        other.panel(QStringLiteral("portfolio"), QStringLiteral("Portfolio"), true);
        w.show();
        other.show();

        const QVector<OpenScreen> open = open_screens(button);
        QStringList ids;
        for (const OpenScreen& s : open)
            ids << s.id;
        QCOMPARE(ids, QStringList({QStringLiteral("markets"), QStringLiteral("news"), QStringLiteral("portfolio")}));
        QVERIFY(open.at(0).in_front && !open.at(1).in_front);
        QCOMPARE(open.at(2).title, QStringLiteral("Portfolio"));
        QCOMPARE(open_screen(QStringLiteral("markets")), front->parentWidget());
        QVERIFY(!open_screen(QStringLiteral("forum")));
    }
};

QTEST_MAIN(TstScreenReadout)
#include "tst_screen_readout.moc"
