// src/ui/formatting/FormatSettingsPanel, "DATES AND TIMES": the time zone and the clock are shown as
// they are set, a choice is applied at once, and text that is no zone is not kept. Offscreen.
#include "ui/formatting/DateFormat.h"
#include "ui/formatting/FormatSettings.h"
#include "ui/formatting/FormatSettingsPanel.h"

#include <QApplication>
#include <QComboBox>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QTimer>
#include <QtTest>

#include <memory>

namespace fmt = fincept::ui::formatting;
using fmt::FormatSettings;
using fmt::FormatSettingsPanel;
using fmt::TimeZoneMode;

class TstFormatSettingsPanel : public QObject {
    Q_OBJECT

    std::unique_ptr<FormatSettingsPanel> panel_;

    QComboBox* combo(const char* name) const {
        for (auto* c : panel_->findChildren<QComboBox*>())
            if (c->accessibleName() == QLatin1String(name))
                return c;
        return nullptr;
    }
    void open() {
        panel_ = std::make_unique<FormatSettingsPanel>();
        panel_->resize(900, 1400);
        panel_->show();
        QCoreApplication::processEvents();
    }
    /// What a click on the entry does.
    static void pick(QComboBox* c, const QString& data) {
        const int i = c->findData(data);
        QVERIFY2(i >= 0, qPrintable(data));
        c->setCurrentIndex(i);
        emit c->activated(i);
        QCoreApplication::processEvents();
    }

  private slots:
    void init() { FormatSettings::instance().set_values(FormatSettings::Values{}); }
    void cleanup() { panel_.reset(); }

    void the_zone_in_use_is_shown() {
        open();
        QComboBox* zone = combo("Time zone");
        QVERIFY(zone);
        QCOMPARE(zone->currentData().toString(), QStringLiteral("local"));
        QVERIFY2(zone->currentText().startsWith(QStringLiteral("This computer")), qPrintable(zone->currentText()));

        QVERIFY(FormatSettings::instance().set_fixed_timezone("America/New_York")); // set elsewhere
        QCoreApplication::processEvents();
        QCOMPARE(zone->currentData().toString(), QStringLiteral("America/New_York"));
        QCOMPARE(zone->currentText(), QStringLiteral("America/New York"));

        panel_.reset();
        FormatSettings::instance().set_timezone_mode(TimeZoneMode::Exchange);
        open();
        QCOMPARE(combo("Time zone")->currentData().toString(), QStringLiteral("exchange"));
    }

    void every_kind_of_zone_can_be_chosen() {
        open();
        QComboBox* zone = combo("Time zone");
        auto& s = FormatSettings::instance();
        pick(zone, QStringLiteral("Asia/Tokyo"));
        QCOMPARE(s.timezone_mode(), TimeZoneMode::Fixed);
        QCOMPARE(s.fixed_timezone_id(), QByteArray("Asia/Tokyo"));
        pick(zone, QStringLiteral("utc"));
        QCOMPARE(s.timezone_mode(), TimeZoneMode::UTC);
        pick(zone, QStringLiteral("exchange"));
        QCOMPARE(s.timezone_mode(), TimeZoneMode::Exchange);
        pick(zone, QStringLiteral("local"));
        QCOMPARE(s.timezone_mode(), TimeZoneMode::Local);
    }

    void a_zone_is_found_by_typing_its_name() {
        open();
        QComboBox* zone = combo("Time zone");
        zone->setFocus();
        zone->lineEdit()->selectAll();
        QTest::keyClicks(zone->lineEdit(), QStringLiteral("europe/berlin"));
        QTest::keyClick(zone->lineEdit(), Qt::Key_Return);
        QCoreApplication::processEvents();
        QCOMPARE(FormatSettings::instance().fixed_timezone_id(), QByteArray("Europe/Berlin"));
        QCOMPARE(zone->currentText(), QStringLiteral("Europe/Berlin"));

        zone->lineEdit()->selectAll();
        QTest::keyClicks(zone->lineEdit(), QStringLiteral("somewhere"));
        QTest::keyClick(zone->lineEdit(), Qt::Key_Return);
        QCoreApplication::processEvents();
        QCOMPARE(FormatSettings::instance().fixed_timezone_id(), QByteArray("Europe/Berlin"));
        QCOMPARE(zone->currentText(), QStringLiteral("Europe/Berlin")); // what is in use
    }

    void a_zone_that_is_not_listed_is_kept() {
        // Set on another computer: a zone's second name ("US/Eastern"), an offset ("Etc/GMT+5").
        const QStringList listed = fmt::zone_ids_to_pick();
        QByteArray other;
        for (const QByteArray& id : QTimeZone::availableTimeZoneIds())
            if (id != "UTC" && id != "Etc/UTC" && !listed.contains(QString::fromLatin1(id)) &&
                FormatSettings::instance().set_fixed_timezone(id)) {
                other = id;
                break;
            }
        QVERIFY(!other.isEmpty());
        open();
        QCOMPARE(combo("Time zone")->currentData().toString().toLatin1(), other);
        QCOMPARE(FormatSettings::instance().fixed_timezone_id(), other);
    }

    void the_clock_can_be_chosen() {
        open();
        QComboBox* clock = combo("Clock");
        QVERIFY(clock);
        QCOMPARE(clock->currentData().toInt(), int(fmt::HourCycle::H24));
        clock->setCurrentIndex(clock->findData(int(fmt::HourCycle::H12)));
        emit clock->activated(clock->currentIndex());
        QCOMPARE(FormatSettings::instance().hour_cycle(), fmt::HourCycle::H12);
        FormatSettings::instance().set_hour_cycle(fmt::HourCycle::Locale);
        QCoreApplication::processEvents();
        QCOMPARE(clock->currentData().toInt(), int(fmt::HourCycle::Locale));
    }

    void reset_includes_them_and_asks_first() {
        auto& s = FormatSettings::instance();
        s.set_timezone_mode(TimeZoneMode::UTC);
        s.set_hour_cycle(fmt::HourCycle::H12);
        open();
        QPushButton* reset = nullptr;
        for (auto* b : panel_->findChildren<QPushButton*>())
            if (b->text() == QLatin1String("Reset to defaults"))
                reset = b;
        QVERIFY(reset);
        const auto answer = [](QMessageBox::StandardButton button) {
            QTimer::singleShot(0, qApp, [button]() {
                auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
                QVERIFY(box);
                box->button(button)->click();
            });
        };
        answer(QMessageBox::No);
        reset->click();
        QCOMPARE(s.timezone_mode(), TimeZoneMode::UTC);
        answer(QMessageBox::Yes);
        reset->click();
        QCOMPARE(s.timezone_mode(), TimeZoneMode::Local);
        QCOMPARE(s.hour_cycle(), fmt::HourCycle::H24);
    }
};

int main(int argc, char** argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    TstFormatSettingsPanel t;
    return QTest::qExec(&t, argc, argv);
}
#include "tst_format_settings_panel.moc"
