// Unit tests for the user's news rules (keyword monitors, saved news alerts):
//   src/services/news/NewsRuleMatch.h   when a typed word or phrase is in a text
//   src/services/news/NewsRuleEngine.h  which articles fire which rule, and when
//
// Every timestamp is explicit, so the suite does not depend on the clock.

#include "services/news/NewsRuleEngine.h"
#include "services/news/NewsRuleMatch.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <QTest>

#include <limits>

using namespace fincept::services::news_rules;

namespace {

/// The NewsArticle fields the engine reads.
struct TnrArticle {
    QString id;
    QString headline;
    QString summary;
    QString category = QStringLiteral("MARKETS");
    QString region = QStringLiteral("US");
    QString lang = QStringLiteral("en");
    QStringList tickers;
    qint64 sort_ts = 0;
    bool sentiment_scored = false;
    double sentiment_score = 0.0;
    bool undated = false;
};

using TnrEngine = RuleEngine<TnrArticle>;

constexpr qint64 kNow = 1'766'900'000; // any fixed moment
constexpr int kNoon = 12;

TnrArticle tnr_article(const QString& id, const QString& headline, qint64 minutes_old) {
    TnrArticle a;
    a.id = id;
    a.headline = headline;
    a.sort_ts = kNow - minutes_old * 60;
    return a;
}

bool tnr_found(const QString& phrase, const QString& text) {
    return Phrase(phrase).found_in(SearchText(text));
}

Rule tnr_monitor(const QString& id, const QStringList& words) {
    Rule r;
    r.id = id;
    r.label = id;
    r.phrases = PhraseSet(words);
    return r;
}

Rule tnr_alert(const char* json) {
    return saved_alert_rule(QStringLiteral("a1"), QStringLiteral("Alert"),
                            QJsonDocument::fromJson(QByteArray(json)).object());
}

QStringList tnr_ids(const QVector<RuleHit<TnrArticle>>& hits) {
    QStringList out;
    for (const auto& h : hits)
        for (const auto& a : h.articles)
            out.append(h.rule_id + QLatin1Char('/') + a.id);
    return out;
}

} // namespace

class TestNewsRules : public QObject {
    Q_OBJECT

  private slots:
    // ── Words and phrases ───────────────────────────────────────────────────
    void phrase_data() {
        QTest::addColumn<QString>("phrase");
        QTest::addColumn<QString>("text");
        QTest::addColumn<bool>("found");
        const auto row = [](const char* name, const char* phrase, const char* text, bool found) {
            QTest::newRow(name) << QString::fromUtf8(phrase) << QString::fromUtf8(text) << found;
        };
        // Whole words
        row("inside a word", "AI", "The minister said rates will fall", false);
        row("start of a word", "AI", "Aide says talks are on", false);
        row("own word", "AI", "New AI chip announced", true);
        row("case", "ai", "New AI chip announced", true);
        row("with hyphen", "AI", "AI-powered trading grows", true);
        row("in brackets", "AI", "Chips (AI) rally", true);
        row("at the end", "AI", "Investors turn to AI", true);
        row("underscore is a word", "AI", "tag my_AI here", false);
        row("plural is another word", "chip", "Chips rally", false);
        row("possessive", "Apple", "Apple's revenue climbs", true);
        row("curly possessive", "Apple", "Apple\u2019s revenue climbs", true);
        row("trade mark sign", "Apple", "Apple\u2122 event", true);
        row("later hit after an inner one", "AI", "Said: AI is next", true);

        // Tickers
        row("cashtag", "NVDA", "Buying $NVDA today", true);
        row("exchange", "NVDA", "Nvidia (NASDAQ:NVDA) jumps", true);
        row("longer ticker", "NVD", "Nvidia (NVDA) jumps", false);
        row("dotted class", "BRK.B", "Berkshire (BRK.B) climbs", true);
        row("dotted class not the other", "BRK.B", "Berkshire (BRK.A) climbs", false);
        row("numeric code", "7203", "Toyota (7203.T) climbs", true);
        row("numeric code inside a number", "7203", "Up 17203 units", false);
        row("ampersand", "AT&T", "AT&T cuts dividend", true);
        row("ampersand 500", "S&P 500", "The S&P 500 ends flat", true);
        row("typed with the sign", "$NVDA", "Buying $NVDA today", true);
        row("ends in punctuation", "OPEC+", "OPEC+ agrees to cut", true);
        row("abbreviation with dots", "U.S.", "The U.S. economy grew", true);
        // An everyday word in capitals is the ticker or the abbreviation.
        row("ON the word", "ON", "Stocks rise on earnings", false);
        row("ON the ticker", "ON", "ON Semiconductor (ON) rises", true);
        row("US the pronoun", "US", "The report tells us little", false);
        row("US the country", "US", "US jobs data due", true);
        row("typed small", "it", "What it means", true);
        row("FED is no everyday word", "FED", "Fed holds rates", true);

        // Phrases, spaces and hyphens
        row("phrase", "interest rate", "The interest rate decision", true);
        row("phrase inside words", "interest rate", "interest rates rise", false);
        row("phrase order", "rate interest", "The interest rate decision", false);
        row("several spaces", "interest  rate", "The interest   rate decision", true);
        row("no-break space", "interest rate", "The interest\u00a0rate decision", true);
        row("space takes a hyphen", "Coca Cola", "Coca-Cola raises prices", true);
        row("hyphen takes a space", "Coca-Cola", "Coca Cola raises prices", true);
        row("no-break hyphen", "Rolls-Royce", "Rolls\u2011Royce wins order", true);
        row("en dash", "US-China", "US\u2013China talks resume", true);
        row("three parts", "buy-now pay-later", "Buy now, pay later grows", false);
        row("three parts joined", "buy now pay later", "The buy-now-pay-later boom", true);
        row("one-letter word keeps its hyphen", "A-share", "Earned 1.20 a share", false);
        row("one-letter word itself", "A-share", "China A-share index falls", true);
        row("T-Mobile", "T-Mobile", "T-Mobile US adds subscribers", true);
        row("number with unit", "10-year", "The 10 year yield fell", true);
        row("spaced dash stays", "Apple - Nvidia", "Apple - Nvidia tie-up", true);
        row("not across a comma", "Apple Nvidia", "Apple, Nvidia rally", false);

        // Numbers
        row("whole number", "Nifty 50", "Nifty 50 at record", true);
        row("not part of a bigger number", "Nifty 50", "Nifty 50,000 seen by 2030", false);
        row("not a decimal", "5", "Up 5.5% today", false);
        row("not the decimals", "50", "Up 1.50 today", false);
        row("end of a sentence", "50", "It fell to 50.", true);
        row("percent", "2%", "Inflation at 2% again", true);

        // Accents, full-width and invisible characters
        row("accent composed or split", "Nestl\u00e9", "Nestle\u0301 lifts outlook", true);
        row("accent is part of the word", "Nestl", "Nestl\u00e9 lifts outlook", false);
        row("umlaut", "M\u00fcnchener R\u00fcck", "M\u00dcNCHENER R\u00dcCK steigt", true);
        row("sharp s", "Stra\u00dfe", "Wall STRASSE", true);
        row("Turkish capitals", "\u0131\u015f\u0131k", "I\u015eIK Holding", true);
        row("Turkish dotted capital", "istanbul", "\u0130stanbul borsas\u0131", true);
        row("soft hyphen", "Volkswagen", "Volks\u00adwagen steigt", true);
        row("full-width letters", "NVDA", "\uff2e\uff36\uff24\uff21 \u4e0a\u6da8", true);

        // Scripts without word breaks
        row("Chinese", "\u534a\u5bfc\u4f53", "\u4e2d\u56fd\u534a\u5bfc\u4f53\u4ea7\u4e1a\u589e\u957f", true);
        row("Chinese absent", "\u534a\u5bfc\u4f53", "\u4e2d\u56fd\u94f6\u884c\u4e1a\u589e\u957f", false);
        row("Latin in Chinese", "AI", "\u751f\u6210AI\u6280\u8853\u304c\u9032\u5316", true);
        row("ticker in Chinese", "NVDA", "\u82f1\u4f1f\u8fbeNVDA\u80a1\u4ef7\u5927\u6da8", true);
        row("Japanese katakana", "\u30bd\u30cb\u30fc", "\u30bd\u30cb\u30fcG\u306e\u682a\u4fa1", true);
        row("Japanese half-width", "\u30c8\u30e8\u30bf", "\uff84\uff96\uff80\u304c\u4e0a\u6607", true);
        row("Japanese mixed", "\u4e09\u83f1UFJ", "\u4e09\u83f1UFJ\u304c\u5897\u76ca", true);
        row("Korean particle", "\uc0bc\uc131\uc804\uc790", "\uc0bc\uc131\uc804\uc790\ub294 \uc624\ub298", true);
        row("Thai", "\u0e2b\u0e38\u0e49\u0e19", "\u0e15\u0e25\u0e32\u0e14\u0e2b\u0e38\u0e49\u0e19\u0e44\u0e17\u0e22",
            true);
        row("Arabic prefix", "\u0646\u0641\u0637", "\u0627\u0644\u0646\u0641\u0637 \u064a\u0631\u062a\u0641\u0639",
            true);
        // Alphabets whose words take endings
        row("Russian ending", "\u0413\u0430\u0437\u043f\u0440\u043e\u043c",
            "\u0410\u043a\u0446\u0438\u0438 \u0413\u0430\u0437\u043f\u0440\u043e\u043c\u0430", true);
        row("Russian inside a word", "\u0431\u0430\u043d\u043a", "\u0421\u0431\u0435\u0440\u0431\u0430\u043d\u043a",
            false);
        row("Hindi ending", "\u092c\u0948\u0902\u0915", "\u092c\u0948\u0902\u0915\u094b\u0902 \u0915\u093e", true);

        // Nothing typed
        row("blank", "   ", "Anything at all", false);
        row("empty text", "AI", "", false);
    }
    void phrase() {
        QFETCH(QString, phrase);
        QFETCH(QString, text);
        QFETCH(bool, found);
        QCOMPARE(tnr_found(phrase, text), found);
    }

    void phrase_does_not_span_headline_and_summary() {
        const SearchText t =
            SearchText::of_article(QStringLiteral("Shares of Apple"), QStringLiteral("Inc. is upbeat"));
        QVERIFY(!Phrase(QStringLiteral("Apple Inc")).found_in(t));
        QVERIFY(Phrase(QStringLiteral("Apple")).found_in(t));
        QVERIFY(Phrase(QStringLiteral("upbeat")).found_in(t));
    }

    void any_phrase_of_a_set_and_no_blank_ones() {
        const PhraseSet set({QStringLiteral(" "), QStringLiteral("oil"), QStringLiteral("OPEC+"), QString()});
        QVERIFY(set.any_in(SearchText(QStringLiteral("Oil slips"))));
        QVERIFY(set.any_in(SearchText(QStringLiteral("OPEC+ meets"))));
        QVERIFY(!set.any_in(SearchText(QStringLiteral("Boiler maker expands"))));
        QVERIFY(PhraseSet({QStringLiteral("  "), QString()}).is_empty());
        QVERIFY(!PhraseSet({QStringLiteral("  ")}).any_in(SearchText(QStringLiteral("anything"))));
    }

    // ── Tickers ─────────────────────────────────────────────────────────────
    void same_security_data() {
        QTest::addColumn<QString>("a");
        QTest::addColumn<QString>("b");
        QTest::addColumn<bool>("same");
        QTest::newRow("equal") << "AAPL" << "aapl" << true;
        QTest::newRow("LVMH is not Moelis") << "MC.PA" << "MC" << false;
        QTest::newRow("Boeing is not BAE Systems") << "BA" << "BA.L" << false;
        QTest::newRow("Santander is not Sanofi") << "SAN" << "SAN.PA" << false;
        QTest::newRow("two Indian exchanges") << "RELIANCE.NS" << "RELIANCE.BO" << true;
        QTest::newRow("two German exchanges") << "SAP.DE" << "SAP.F" << true;
        QTest::newRow("a code on two Chinese boards") << "000002.SZ" << "000002.SS" << false;
        QTest::newRow("one coin, two currencies") << "BTC-USD" << "BTC-EUR" << true;
        QTest::newRow("two coins") << "BTC-USD" << "ETH-USD" << false;
        QTest::newRow("coin is not a fund") << "BTC-USD" << "BTC" << false;
        QTest::newRow("nothing") << "" << "" << false;
    }
    void same_security() {
        QFETCH(QString, a);
        QFETCH(QString, b);
        QFETCH(bool, same);
        QCOMPARE(fincept::services::news_rules::same_security(a, b), same);
        QCOMPARE(fincept::services::news_rules::same_security(b, a), same);
    }

    // ── A saved alert's conditions ──────────────────────────────────────────
    void saved_alert_conditions() {
        const Rule r = tnr_alert(R"({"enabled":true,"symbol":"nvda","keyword":"export","category":"TECH",
                                     "tone_rule":"below","tone":-0.2})");
        TnrArticle a = tnr_article(QStringLiteral("1"), QStringLiteral("Nvidia faces export limits"), 1);
        a.category = QStringLiteral("TECH");
        a.tickers = QStringList{QStringLiteral("NVDA")};
        a.sentiment_scored = true;
        a.sentiment_score = -0.2;
        const auto accepts = [&r](const TnrArticle& x) {
            return r.accepts(x, SearchText::of_article(x.headline, x.summary));
        };
        QVERIFY(accepts(a));
        TnrArticle b = a;
        b.sentiment_score = -0.1;
        QVERIFY(!accepts(b)); // above the limit
        b = a;
        b.sentiment_scored = false;
        QVERIFY(!accepts(b)); // a tone nobody measured is not a low tone
        b = a;
        b.tickers = QStringList{QStringLiteral("AMD")};
        QVERIFY(!accepts(b));
        b = a;
        b.category = QStringLiteral("MARKETS");
        QVERIFY(!accepts(b));
        b = a;
        b.headline = QStringLiteral("Nvidia faces exporters");
        QVERIFY(!accepts(b));
    }

    void saved_alert_without_new_fields_narrows_nothing() {
        // As written by earlier versions: no coverage, region or language.
        const Rule r = tnr_alert(R"({"enabled":true,"symbol":"","keyword":"rates","category":""})");
        TnrArticle a = tnr_article(QStringLiteral("1"), QStringLiteral("Rates on hold"), 1);
        a.region = QStringLiteral("INDIA");
        a.lang = QStringLiteral("hi");
        a.category = QStringLiteral("CRYPTO");
        QVERIFY(r.accepts(a, SearchText::of_article(a.headline, a.summary)));
        QVERIFY(r.on_articles);
        QCOMPARE(r.volume_z, 0.0);
        QVERIFY(!r.quiet_at(3));
    }

    void saved_alert_follows_region_language_and_coverage() {
        const Rule r = tnr_alert(R"({"enabled":true,"keyword":"rates","region":"ASIA-PAC","language":"en",
                                     "coverage":"MACRO"})");
        TnrArticle a = tnr_article(QStringLiteral("1"), QStringLiteral("Rates on hold"), 1);
        a.region = QStringLiteral("INDIA");
        a.category = QStringLiteral("ECONOMIC");
        const auto accepts = [&r](const TnrArticle& x) {
            return r.accepts(x, SearchText::of_article(x.headline, x.summary));
        };
        QVERIFY(accepts(a));
        TnrArticle b = a;
        b.region = QStringLiteral("US");
        QVERIFY(!accepts(b));
        b = a;
        b.lang = QStringLiteral("ja");
        QVERIFY(!accepts(b));
        b = a;
        b.category = QStringLiteral("EARNINGS");
        QVERIFY(!accepts(b));
    }

    void region_filter() {
        QVERIFY(region_matches(QStringLiteral("ALL"), QStringLiteral("KOREA")));
        QVERIFY(region_matches(QStringLiteral("EUROPE"), QStringLiteral("UK")));
        QVERIFY(region_matches(QStringLiteral("MENA"), QStringLiteral("ME")));
        QVERIFY(!region_matches(QStringLiteral("EUROPE"), QStringLiteral("US")));
    }

    void volume_only_alert_ignores_articles() {
        const Rule r = tnr_alert(R"({"enabled":true,"symbol":"","keyword":"","category":"ENERGY","volume_z":3})");
        QVERIFY(!r.on_articles);
        QCOMPARE(r.volume_z, 3.0);
        TnrArticle a = tnr_article(QStringLiteral("1"), QStringLiteral("Oil jumps"), 1);
        a.category = QStringLiteral("ENERGY");
        QVERIFY(!r.accepts(a, SearchText::of_article(a.headline, a.summary)));
    }

    void quiet_hours_wrap_midnight() {
        const Rule r = tnr_alert(R"({"enabled":true,"keyword":"x","quiet_from":22,"quiet_to":7})");
        QVERIFY(r.quiet_at(22));
        QVERIFY(r.quiet_at(0));
        QVERIFY(r.quiet_at(6));
        QVERIFY(!r.quiet_at(7));
        QVERIFY(!r.quiet_at(21));
        const Rule day = tnr_alert(R"({"enabled":true,"keyword":"x","quiet_from":9,"quiet_to":17})");
        QVERIFY(day.quiet_at(9));
        QVERIFY(!day.quiet_at(17));
        QVERIFY(!day.quiet_at(3));
    }

    // ── When a rule fires ───────────────────────────────────────────────────
    void a_backlog_is_not_news_at_launch() {
        TnrEngine e;
        e.set_rules({tnr_monitor(QStringLiteral("m"), {QStringLiteral("oil")})});
        const auto hits = e.look({tnr_article(QStringLiteral("new"), QStringLiteral("Oil jumps"), 5),
                                  tnr_article(QStringLiteral("old"), QStringLiteral("Oil slips"), 31),
                                  tnr_article(QStringLiteral("older"), QStringLiteral("Oil steady"), 600)},
                                 kNow, kNoon);
        QCOMPARE(tnr_ids(hits), QStringList{QStringLiteral("m/new")});
        // The 31-minute-old one stays history on the next look, although the limit is wider then.
        QVERIFY(
            e.look({tnr_article(QStringLiteral("old"), QStringLiteral("Oil slips"), 31)}, kNow + 600, kNoon).isEmpty());
    }

    void what_an_earlier_session_stored_never_fires() {
        TnrEngine e;
        e.set_rules({tnr_monitor(QStringLiteral("m"), {QStringLiteral("oil")})});
        const TnrArticle a = tnr_article(QStringLiteral("stored"), QStringLiteral("Oil jumps"), 5);
        e.mark_known(a.id, a.sort_ts);
        QVERIFY(e.look({a}, kNow, kNoon).isEmpty());
    }

    void every_article_is_looked_at_once() {
        TnrEngine e;
        e.set_rules({tnr_monitor(QStringLiteral("m"), {QStringLiteral("oil")})});
        const TnrArticle a = tnr_article(QStringLiteral("1"), QStringLiteral("Oil and gold jump"), 5);
        QCOMPARE(e.look({a}, kNow, kNoon).size(), 1);
        QVERIFY(e.look({a}, kNow + 600, kNoon).isEmpty());
        // A rule made afterwards hears only of later news.
        e.set_rules({tnr_monitor(QStringLiteral("m"), {QStringLiteral("oil")}),
                     tnr_monitor(QStringLiteral("late"), {QStringLiteral("gold")})});
        QVERIFY(e.look({a}, kNow + 1200, kNoon).isEmpty());
        TnrArticle b = tnr_article(QStringLiteral("2"), QStringLiteral("Gold at record"), 0);
        b.sort_ts = kNow + 1500;
        QCOMPARE(tnr_ids(e.look({b, a}, kNow + 1800, kNoon)), QStringList{QStringLiteral("late/2")});
    }

    void late_feeds_count_while_watching_but_not_after_a_gap() {
        TnrEngine e;
        e.set_rules({tnr_monitor(QStringLiteral("m"), {QStringLiteral("oil")})});
        const TnrArticle first = tnr_article(QStringLiteral("0"), QStringLiteral("Stocks open"), 1);
        (void)e.look({first}, kNow, kNoon);
        // Ten minutes later a feed delivers a story of an hour ago.
        TnrArticle late = tnr_article(QStringLiteral("late"), QStringLiteral("Oil jumps"), 60);
        QCOMPARE(e.look({first, late}, kNow + 600, kNoon).size(), 1);
        // Three hours later (the computer slept) a story of an hour ago is history.
        const qint64 woke = kNow + 3 * 3600;
        TnrArticle slept = tnr_article(QStringLiteral("slept"), QStringLiteral("Oil slips"), 0);
        slept.sort_ts = woke - 3600;
        TnrArticle fresh = tnr_article(QStringLiteral("fresh"), QStringLiteral("Oil steadies"), 0);
        fresh.sort_ts = woke - 300;
        QCOMPARE(tnr_ids(e.look({fresh, slept}, woke, kNoon)), QStringList{QStringLiteral("m/fresh")});
    }

    void a_failed_fetch_is_not_a_look() {
        TnrEngine e;
        e.set_rules({tnr_monitor(QStringLiteral("m"), {QStringLiteral("oil")})});
        QVERIFY(e.look({}, kNow, kNoon).isEmpty());
        // Still the first look: an hour-old story is history.
        const TnrArticle a = tnr_article(QStringLiteral("1"), QStringLiteral("Oil jumps"), 60);
        QVERIFY(e.look({a}, kNow + 60, kNoon).isEmpty());
    }

    void no_time_or_a_future_time_never_fires() {
        TnrEngine e;
        e.set_rules({tnr_monitor(QStringLiteral("m"), {QStringLiteral("oil")})});
        TnrArticle undated = tnr_article(QStringLiteral("u"), QStringLiteral("Oil jumps"), 0);
        undated.undated = true;
        TnrArticle future = tnr_article(QStringLiteral("f"), QStringLiteral("Oil slips"), 0);
        future.sort_ts = kNow + 3600;
        QVERIFY(e.look({undated, future}, kNow, kNoon).isEmpty());
    }

    void one_headline_from_two_feeds_fires_once() {
        TnrEngine e;
        e.set_rules({tnr_monitor(QStringLiteral("m"), {QStringLiteral("oil")}),
                     tnr_monitor(QStringLiteral("n"), {QStringLiteral("jumps")})});
        const auto hits = e.look({tnr_article(QStringLiteral("1"), QStringLiteral("Oil jumps 5%"), 2),
                                  tnr_article(QStringLiteral("2"), QStringLiteral("OIL JUMPS 5%"), 3)},
                                 kNow, kNoon);
        QCOMPARE(tnr_ids(hits), (QStringList{QStringLiteral("m/1"), QStringLiteral("n/1")}));
        QVERIFY(
            e.look({tnr_article(QStringLiteral("3"), QStringLiteral("Oil jumps 5%"), 0)}, kNow + 600, kNoon).isEmpty());
    }

    void a_restart_does_not_repeat() {
        TnrEngine before;
        before.set_rules({tnr_monitor(QStringLiteral("m"), {QStringLiteral("oil")})});
        const TnrArticle a = tnr_article(QStringLiteral("1"), QStringLiteral("Oil jumps"), 2);
        QCOMPARE(before.look({a}, kNow, kNoon).size(), 1);

        TnrEngine after;
        after.set_rules({tnr_monitor(QStringLiteral("m"), {QStringLiteral("oil")})});
        after.restore_notified(before.notified_json(), kNow + 60);
        QVERIFY(after.look({a}, kNow + 60, kNoon).isEmpty());
        // What is remembered for longer than it can matter is dropped; damaged data is no data.
        TnrEngine much_later;
        much_later.restore_notified(before.notified_json(), kNow + 7 * 3600);
        QCOMPARE(much_later.notified_json(), QByteArray("{}"));
        much_later.restore_notified(QByteArray("not json"), kNow);
        QCOMPARE(much_later.notified_json(), QByteArray("{}"));
    }

    void quiet_hours_hold_what_is_still_fresh_afterwards() {
        TnrEngine e;
        Rule r = tnr_monitor(QStringLiteral("q"), {QStringLiteral("oil")});
        r.quiet_from = 22;
        r.quiet_to = 7;
        e.set_rules({r});
        const TnrArticle a = tnr_article(QStringLiteral("1"), QStringLiteral("Oil jumps"), 5);
        QVERIFY(e.look({a}, kNow, 6).isEmpty());
        QCOMPARE(tnr_ids(e.look({a}, kNow + 1200, 7)), QStringList{QStringLiteral("q/1")});
        QVERIFY(e.look({a}, kNow + 1800, 7).isEmpty());

        TnrEngine night;
        night.set_rules({r});
        QVERIFY(night.look({a}, kNow, 23).isEmpty());
        QVERIFY(
            night.look({tnr_article(QStringLiteral("2"), QStringLiteral("Gold"), 0)}, kNow + 9 * 3600, 8).isEmpty());
    }

    void switch_off_leaves_no_backlog() {
        TnrEngine e;
        e.set_rules({tnr_monitor(QStringLiteral("m"), {QStringLiteral("oil")})});
        const TnrArticle a = tnr_article(QStringLiteral("1"), QStringLiteral("Oil jumps"), 5);
        e.pass_over({a}, kNow);
        QVERIFY(e.look({a}, kNow + 60, kNoon).isEmpty());
    }

    void newest_first() {
        TnrEngine e;
        e.set_rules({tnr_monitor(QStringLiteral("m"), {QStringLiteral("oil")})});
        const auto hits = e.look({tnr_article(QStringLiteral("b"), QStringLiteral("Oil two"), 9),
                                  tnr_article(QStringLiteral("a"), QStringLiteral("Oil one"), 3)},
                                 kNow, kNoon);
        QCOMPARE(tnr_ids(hits), (QStringList{QStringLiteral("m/a"), QStringLiteral("m/b")}));
    }

    // ── Volume spikes ───────────────────────────────────────────────────────
    void a_spike_fires_once_until_it_calms_down() {
        TnrEngine e;
        e.set_rules({tnr_alert(R"({"enabled":true,"category":"ENERGY","volume_z":3})")});
        QVERIFY(e.wants_volume());
        const QString energy = QStringLiteral("ENERGY");
        const QString tech = QStringLiteral("TECH");
        auto hits = e.look_at_volume({{tech, 9.0}, {energy, 3.0}}, kNow, kNoon);
        QCOMPARE(hits.size(), 1);
        QCOMPARE(hits.first().category, energy);
        QCOMPARE(hits.first().z, 3.0);
        QVERIFY(e.look_at_volume({{energy, 5.0}}, kNow + 5400, kNoon).isEmpty()); // same spike, over an hour later
        QVERIFY(e.look_at_volume({{energy, 1.0}}, kNow + 6000, kNoon).isEmpty()); // calm again
        QCOMPARE(e.look_at_volume({{energy, 4.0}}, kNow + 6600, kNoon).size(), 1);
        QVERIFY(e.look_at_volume({}, kNow + 6700, kNoon).isEmpty());
        QVERIFY(e.look_at_volume({{energy, 4.0}}, kNow + 6900, kNoon).isEmpty()); // within the hour
        const double nan = std::numeric_limits<double>::quiet_NaN();
        QVERIFY(e.look_at_volume({{energy, nan}}, kNow + 20000, kNoon).isEmpty()); // no baseline, no verdict
    }

    void a_spike_in_quiet_hours_is_told_afterwards_if_it_lasts() {
        TnrEngine e;
        e.set_rules({tnr_alert(R"({"enabled":true,"category":"","volume_z":3,"quiet_from":22,"quiet_to":7})")});
        const QString energy = QStringLiteral("ENERGY");
        QVERIFY(e.look_at_volume({{energy, 4.0}}, kNow, 6).isEmpty());
        QCOMPARE(e.look_at_volume({{energy, 4.0}}, kNow + 3600, 7).size(), 1);
        QVERIFY(e.look_at_volume({{energy, 4.0}}, kNow + 2 * 3600, 22).isEmpty());
        QVERIFY(e.look_at_volume({{energy, 4.0}}, kNow + 12 * 3600, 7).isEmpty()); // the spike already told
    }
};

QTEST_GUILESS_MAIN(TestNewsRules)
#include "tst_news_rules.moc"
