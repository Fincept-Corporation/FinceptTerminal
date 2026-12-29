// Widget tests for src/ui/widgets/CountryPicker: the terminal's countries are listed and found in
// either language, a choice sets region and country, and nothing but a choice changes them.

#include "core/market/MarketProfile.h"
#include "ui/widgets/CountryPicker.h"

#include <QCompleter>
#include <QLineEdit>
#include <QTest>
#include <QWheelEvent>

using fincept::core::market::MarketProfileStore;
using fincept::ui::CountryPicker;

class TstCountryPicker : public QObject {
    Q_OBJECT

  private slots:
    void init();
    void lists_the_countries_the_terminal_is_made_for();
    void finds_by_native_name();
    void a_choice_sets_the_region();
    void follows_the_region_selector();
    void half_typed_text_and_the_wheel_change_nothing();
    void confirm_keeps_the_proposal();
};

void TstCountryPicker::init() {
    MarketProfileStore::instance().set_home_country(QStringLiteral("DE"));
}

void TstCountryPicker::lists_the_countries_the_terminal_is_made_for() {
    CountryPicker p;
    for (const char* c : {"CN", "US", "ID", "IN", "GB", "HK", "CA", "BR", "DE", "TR", "FR", "KR", "VN", "TW", "IT", "AU", "ES",
                          "SG", "RU", "MY", "TH", "MX", "CH", "NG"})
        QVERIFY2(p.findData(QString::fromLatin1(c)) >= 0, c);
    QVERIFY(p.count() > 200);
    QCOMPARE(p.country(), QStringLiteral("DE"));
    QVERIFY(p.currentText().contains(QStringLiteral("Deutschland")));
    QVERIFY(p.findData(QStringLiteral("AQ")) < 0);
}

void TstCountryPicker::finds_by_native_name() {
    CountryPicker p;
    QCompleter* c = p.completer();
    const struct {
        const char* typed;
        const char* code;
    } rows[] = {{"\xe4\xb8\xad\xe5\x9b\xbd", "CN"}, {"viet", "VN"}, {"T\xc3\xbcrkiye", "TR"}, {"brasil", "BR"}};
    for (const auto& r : rows) {
        c->setCompletionPrefix(QString::fromUtf8(r.typed));
        QVERIFY2(c->completionCount() > 0, r.code);
        bool hit = false;
        for (int i = 0; c->setCurrentRow(i); ++i)
            hit = hit || p.itemData(p.findText(c->currentCompletion())).toString() == QLatin1String(r.code);
        QVERIFY2(hit, r.code);
    }
}

void TstCountryPicker::a_choice_sets_the_region() {
    CountryPicker p;
    const int i = p.findData(QStringLiteral("ID"));
    p.setCurrentIndex(i);
    QCOMPARE(MarketProfileStore::instance().home_country(), QStringLiteral("DE")); // shown is not chosen
    emit p.activated(i);
    QCOMPARE(MarketProfileStore::instance().current_id(), QStringLiteral("ID"));
    // A country without a market profile is kept too.
    const int th = p.findData(QStringLiteral("TH"));
    p.setCurrentIndex(th);
    emit p.activated(th);
    QCOMPARE(MarketProfileStore::instance().current_id(), QStringLiteral("GLOBAL"));
    QCOMPARE(MarketProfileStore::instance().home_country(), QStringLiteral("TH"));
    QCOMPARE(p.country(), QStringLiteral("TH"));
}

void TstCountryPicker::follows_the_region_selector() {
    CountryPicker p;
    MarketProfileStore::instance().set_current(QStringLiteral("KR"));
    QCOMPARE(p.country(), QStringLiteral("KR"));
    MarketProfileStore::instance().set_current(QStringLiteral("GLOBAL"));
    QVERIFY(p.country().isEmpty());
    QVERIFY(p.lineEdit()->text().isEmpty());
}

void TstCountryPicker::half_typed_text_and_the_wheel_change_nothing() {
    CountryPicker p;
    QLineEdit other;
    p.show();
    other.show();
    p.lineEdit()->setText(QStringLiteral("Indo"));
    QFocusEvent out(QEvent::FocusOut);
    QCoreApplication::sendEvent(&p, &out);
    QCOMPARE(p.country(), QStringLiteral("DE"));
    QVERIFY(p.lineEdit()->text().contains(QStringLiteral("Germany")));
    QWheelEvent wheel(QPointF(5, 5), QPointF(5, 5), QPoint(), QPoint(0, -120), Qt::NoButton, Qt::NoModifier,
                      Qt::NoScrollPhase, false);
    QCoreApplication::sendEvent(&p, &wheel);
    QCOMPARE(p.country(), QStringLiteral("DE"));
    QCOMPARE(MarketProfileStore::instance().home_country(), QStringLiteral("DE"));
}

void TstCountryPicker::confirm_keeps_the_proposal() {
    CountryPicker p;
    p.setCurrentIndex(p.findData(QStringLiteral("BR")));
    p.confirm();
    QVERIFY(MarketProfileStore::instance().is_user_choice());
    QCOMPARE(MarketProfileStore::instance().home_currency(), QStringLiteral("BRL"));
}

QTEST_MAIN(TstCountryPicker)
#include "tst_country_picker.moc"
