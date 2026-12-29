// Calendars › My names (real widgets over the real hub; the names, the database and the
// notification services are replaced by tests/calendar_stubs and tests/news_rule_stubs): the rows,
// the filters, and that a reminder or an export is about the row it was asked on, sorted or not.

#include "core/events/EventBus.h"
#include "datahub/DataHub.h"
#include "screens/calendars/CalendarActionBar.h"
#include "screens/calendars/NamesCalendarPanel.h"
#include "services/equity/CalendarReminderService.h"
#include "services/equity/CompanyDates.h"
#include "services/news/NewsSymbolDirectory.h"
#include "storage/repositories/ResearchDeskRepository.h"
#include "ui/widgets/EmptyState.h"
#include "ui/widgets/report/AddToReportButton.h"

#include <QComboBox>
#include <QHeaderView>
#include <QMenu>
#include <QPushButton>
#include <QTableWidget>
#include <QTest>

using namespace fincept;
using namespace fincept::screens;
using namespace fincept::services;
using namespace fincept::services::equity;

namespace {

enum Column { kDate, kWhen, kSymbol, kCompany, kEvent, kNote, kFrom, kReminder };

datahub::DataHub& hub() {
    return datahub::DataHub::instance();
}

QDate in(int days) {
    return QDate::currentDate().addDays(days);
}

void tnp_publish(const char* symbol, const QDate& earnings, const QDate& ex = {}) {
    CompanyDates d;
    d.symbol = QLatin1String(symbol);
    d.name = d.symbol + QStringLiteral(" Inc.");
    d.earnings = earnings;
    d.earnings_estimated = true;
    d.ex_dividend = ex;
    d.dividend_yield_pct = 2.5;
    d.dividends = CompanyDates::Dividends::Known;
    hub().publish(company_dates_topic(d.symbol), QVariant::fromValue(d));
}

} // namespace

class TstNamesCalendarPanel : public QObject {
    Q_OBJECT

    struct Parts {
        QTableWidget* table;
        ui::EmptyState* instead;
        QList<QComboBox*> combos; ///< scope, events, days
        CalendarActionBar* actions;
        explicit Parts(NamesCalendarPanel& p)
            : table(p.findChild<QTableWidget*>()),
              instead(p.findChild<ui::EmptyState*>()),
              combos(p.findChildren<QComboBox*>()),
              actions(p.findChild<CalendarActionBar*>()) {}
        QStringList column(int c) const {
            QStringList out;
            for (int r = 0; r < table->rowCount(); ++r)
                out << table->item(r, c)->text();
            return out;
        }
        /// Opens the reminder menu for the selection and picks an entry.
        bool remind(const QString& entry) const {
            for (auto* b : actions->findChildren<QPushButton*>())
                if (b->text().startsWith(QStringLiteral("REMIND"))) {
                    emit b->menu()->aboutToShow();
                    for (auto* a : b->menu()->actions())
                        if (a->text() == entry && a->isEnabled()) {
                            a->trigger();
                            return true;
                        }
                }
            return false;
        }
    };

  private slots:
    void initTestCase() {
        auto& names = NewsSymbolDirectory::instance();
        names.held = {QStringLiteral("HOLD")};
        names.names = {{QStringLiteral("w1"), QStringLiteral("Ideas")}};
        names.lists = {{QStringLiteral("w1"), {QStringLiteral("AAA"), QStringLiteral("HOLD")}}};
    }

    void before_the_names_are_read() {
        NamesCalendarPanel p;
        const Parts parts(p);
        p.show();
        QVERIFY(NewsSymbolDirectory::instance().reloads > 0);
        QVERIFY(parts.instead->isVisibleTo(&p));
        QVERIFY(parts.instead->spec.primary.isEmpty());
    }

    void rows_filters_and_reminders() {
        NewsSymbolDirectory::instance().is_loaded = true;
        NamesCalendarPanel p;
        p.resize(1200, 600);
        const Parts parts(p);
        QCOMPARE(parts.combos.size(), 3);
        p.show();
        QCOMPARE(hub().subscribers(company_dates_topic(QStringLiteral("HOLD"))).size(), 1);
        QVERIFY(parts.instead->spec.title.contains(QStringLiteral("Loading")));
        tnp_publish("HOLD", in(12), in(3));
        tnp_publish("AAA", in(5));
        QTRY_COMPARE(parts.column(kSymbol),
                     (QStringList{QStringLiteral("HOLD"), QStringLiteral("AAA"), QStringLiteral("HOLD")}));
        QCOMPARE(parts.column(kWhen),
                 (QStringList{QStringLiteral("in 3 days"), QStringLiteral("in 5 days"), QStringLiteral("in 12 days")}));
        QCOMPARE(parts.column(kEvent).first(), QStringLiteral("Ex-dividend"));
        QCOMPARE(parts.column(kFrom), (QStringList{QStringLiteral("Holdings, Ideas"), QStringLiteral("Ideas"),
                                                   QStringLiteral("Holdings, Ideas")}));

        // Sorted by company, the menu is still about the row that is selected.
        parts.table->horizontalHeader()->sectionClicked(kCompany);
        QCOMPARE(parts.column(kSymbol).first(), QStringLiteral("AAA"));
        QVERIFY(!parts.remind(QStringLiteral("2 days before"))); // nothing selected
        parts.table->selectRow(0);
        QVERIFY(parts.remind(QStringLiteral("2 days before")));
        QCOMPARE(ResearchDeskRepository::instance().table.size(), 1);
        QCOMPARE(ResearchDeskRepository::instance().table.first().symbol, QStringLiteral("AAA"));
        QCOMPARE(ResearchDeskRepository::instance().table.first().event_date, in(5).toString(Qt::ISODate));
        QTRY_COMPARE(parts.column(kReminder).first(), QStringLiteral("2 days before"));
        QCOMPARE(parts.column(kSymbol).first(), QStringLiteral("AAA")); // the order is kept
        parts.table->selectRow(0);
        QVERIFY(parts.remind(QStringLiteral("No reminder")));
        QTRY_VERIFY(parts.column(kReminder).first().isEmpty());

        // What a report gets is what the table shows.
        const auto payload = report_of(p);
        QCOMPARE(payload.tables.size(), 1);
        QCOMPARE(payload.tables.first().rows.size(), 3);
        QCOMPARE(payload.tables.first().rows.first().value(kSymbol), QStringLiteral("AAA"));

        parts.combos[0]->setCurrentIndex(parts.combos[0]->findData(QStringLiteral("held")));
        QCOMPARE(parts.table->rowCount(), 2);
        parts.combos[1]->setCurrentIndex(parts.combos[1]->findData(QStringLiteral("earnings")));
        QCOMPARE(parts.table->rowCount(), 1);
        parts.combos[2]->setCurrentIndex(parts.combos[2]->findData(7));
        QCOMPARE(parts.table->rowCount(), 0);
        QVERIFY(parts.instead->isVisibleTo(&p));
        emit parts.instead->primary_clicked(); // ALL KNOWN DAYS
        QCOMPARE(parts.table->rowCount(), 1);

        // Kept for the next time, also when the lists are read later.
        const QVariantMap state = p.save_state();
        NamesCalendarPanel again;
        again.restore_state(state);
        QCOMPARE(again.save_state(), state);

        emit parts.table->cellDoubleClicked(0, kCompany);
        QCOMPARE(EventBus::instance().published.last().second.value(QStringLiteral("symbol")).toString(),
                 QStringLiteral("HOLD"));
        p.hide();
        QCOMPARE(hub().subscribers(company_dates_topic(QStringLiteral("HOLD"))).size(), 0);
    }

    void nobody_there() {
        auto& names = NewsSymbolDirectory::instance();
        names.held.clear();
        names.lists.clear();
        NamesCalendarPanel p;
        const Parts parts(p);
        p.show();
        QVERIFY(parts.instead->isVisibleTo(&p));
        QCOMPARE(parts.instead->spec.primary, QStringLiteral("OPEN WATCHLIST"));
    }

  private:
    static report::ReportPayload report_of(NamesCalendarPanel& p) {
        for (auto* w : p.findChildren<QWidget*>())
            if (auto* b = dynamic_cast<ui::AddToReportButton*>(w))
                return b->provider();
        return {};
    }
};

QTEST_MAIN(TstNamesCalendarPanel)
#include "tst_names_calendar_panel.moc"
