// core/i18n/MessageTexts: English sentences of services and scripts, shown in the user's language.
#include "core/i18n/MessageTexts.h"

#include <QCoreApplication>
#include <QTranslator>
#include <QtTest>

using fincept::i18n::message_text;

namespace {

/// "<text>" for every sentence of the context: enough to see what was recognised.
class Marked : public QTranslator {
  public:
    bool isEmpty() const override { return false; }
    QString translate(const char* context, const char* source, const char*, int) const override {
        if (qstrcmp(context, "MessageTexts") != 0)
            return {};
        const QString s = QString::fromUtf8(source);
        return known.contains(s) ? QLatin1Char('<') + s + QLatin1Char('>') : QString();
    }
    QStringList known;
};

} // namespace

class TstMessageTexts : public QObject {
    Q_OBJECT
  private slots:
    void initTestCase();
    void english_stays();
    void whole_sentence();
    void inserted_values();
    void several_sentences();
    void unknown_text();

  private:
    Marked marked_;
};

void TstMessageTexts::initTestCase() {
    // Sentences that are in the list (a change of their wording in the code must reach the list).
    marked_.known = {QStringLiteral("The source did not answer. Try again in a moment."),
                     QStringLiteral("No free source was found"), QStringLiteral("Order rejected: %1"),
                     QStringLiteral("The connector returned no data"),
                     QStringLiteral("The terms of use of %1 do not allow programs to read this data without written "
                                    "permission.")};
}

void TstMessageTexts::english_stays() {
    QCOMPARE(message_text(QStringLiteral("No free source was found")), QStringLiteral("No free source was found"));
    QVERIFY(QCoreApplication::installTranslator(&marked_));
}

void TstMessageTexts::whole_sentence() {
    QCOMPARE(message_text(QStringLiteral("No free source was found")), QStringLiteral("<No free source was found>"));
}

void TstMessageTexts::inserted_values() {
    QCOMPARE(message_text(QStringLiteral("The terms of use of Euronext do not allow programs to read this data without "
                                         "written permission.")),
             QStringLiteral("<The terms of use of Euronext do not allow programs to read this data without written "
                            "permission.>"));
    // A value is not read for places of its own, and a known sentence inside another one is translated too.
    QCOMPARE(message_text(QStringLiteral("The terms of use of %2 100%1 do not allow programs to read this data without "
                                         "written permission.")),
             QStringLiteral("<The terms of use of %2 100%1 do not allow programs to read this data without written "
                            "permission.>"));
}

void TstMessageTexts::several_sentences() {
    QCOMPARE(message_text(QStringLiteral("The connector returned no data. Something nobody listed.")),
             QStringLiteral("The connector returned no data. Something nobody listed."));
    QCOMPARE(message_text(QStringLiteral("Something nobody listed. The source did not answer. Try again in a moment.")),
             QStringLiteral("Something nobody listed. The source did not answer. Try again in a moment."));
    QCOMPARE(message_text(QStringLiteral("Something nobody listed. The terms of use of B3 do not allow programs to read "
                                         "this data without written permission. The page below has the filings.")),
             QStringLiteral("Something nobody listed. <The terms of use of B3 do not allow programs to read this data "
                            "without written permission.> The page below has the filings."));
}

void TstMessageTexts::unknown_text() {
    const QString s = QStringLiteral("Nobody has ever written this sentence");
    QCOMPARE(message_text(s), s);
    QCOMPARE(message_text(QString()), QString());
}

QTEST_GUILESS_MAIN(TstMessageTexts)
#include "tst_message_texts.moc"
