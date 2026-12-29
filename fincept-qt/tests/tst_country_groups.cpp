// CountryGroups: which names in a list of countries are groups of them. The groups below are the ones the
// sources really send; the countries are every territory Qt knows, and long forms used by the UN and others.

#include "services/economics/CountryGroups.h"

#include <QLocale>
#include <QtTest>

using namespace fincept::services::country_groups;

class TstCountryGroups : public QObject {
    Q_OBJECT
  private slots:
    void groups_of_the_sources() {
        const QStringList groups = {
            // World Bank
            "Africa Eastern and Southern", "Africa Western and Central", "Arab World", "Caribbean small states",
            "Central Europe and the Baltics", "Early-demographic dividend", "East Asia & Pacific",
            "East Asia & Pacific (excluding high income)", "East Asia & Pacific (IDA & IBRD countries)", "Euro area",
            "Europe & Central Asia", "European Union", "Fragile and conflict affected situations",
            "Heavily indebted poor countries (HIPC)", "High income", "IBRD only", "IDA & IBRD total", "IDA blend",
            "Latin America & Caribbean", "Least developed countries: UN classification", "Low & middle income",
            "Middle East, North Africa, Afghanistan & Pakistan", "Middle East & North Africa", "North America",
            "Not classified", "OECD members", "Other small states", "Pacific island small states", "Small states",
            "South Asia", "Sub-Saharan Africa", "Sub-Saharan Africa (excluding high income)", "Upper middle income",
            "World",
            // IMF
            "Advanced economies", "ASEAN-5", "Emerging and developing Asia", "Emerging market and developing economies",
            "Major advanced economies (G7)", "Middle East and Central Asia", "Western Hemisphere (Region)",
            "Africa (Region)", "Asia and Pacific",
            // ILO
            "Americas", "Arab States", "Asia and the Pacific", "Northern, Southern and Western Europe",
            "South-Eastern Asia and the Pacific", "World: Low income", "Africa: Upper-middle income", "African Union",
            "Andean Community", "Arab League", "BRICS", "Commonwealth of Independent States", "ECOWAS", "G20", "G7",
            "MENA", "World excluding BRICS", "Northern Africa", "Southern Africa", "Central Africa", "Eastern Asia",
            // Our World in Data
            "Africa", "Asia", "Europe", "Oceania", "South America", "Asia (excl. China and India)",
            "Europe (excl. EU-27)", "European Union (27)", "High-income countries", "Lower-middle-income countries",
            "International aviation", "Kuwaiti oil fires", "Non-OECD (EI)", "Middle East (EI)",
            "Total North America (EI)", "CIS (EI)", "South and Central America (EI)",
            // ADB, WTO, Eurostat
            "Developing Asia", "Central and West Asia", "The Pacific", "Southeast Asia", "Regional Members",
            "Newly Industrialized Economies", "Extra-EU", "Six East Asian traders", "LDCs",
            "South and Central America and the Caribbean", "EU27_2020", "EA20", "EA21", "EEA30_2007", "EU"};
        for (const QString& name : groups)
            QVERIFY2(is_country_group(name), qPrintable(name));
    }

    void every_country_is_one() {
        // All that Qt knows; the names among them that are no country are the only ones taken for a group.
        QStringList taken;
        int seen = 0;
        for (int t = int(QLocale::AnyTerritory) + 1; t <= int(QLocale::LastTerritory); ++t) {
            const QString name = QLocale::territoryToString(QLocale::Territory(t));
            ++seen;
            if (is_country_group(name))
                taken << name;
        }
        QVERIFY(seen > 240);
        taken.sort();
        QCOMPARE(taken, (QStringList{"Europe", "European Union", "Latin America", "Outlying Oceania", "world"}));

        const QStringList long_forms = {"South Africa",
                                        "Central African Republic",
                                        "United States of America",
                                        "United States",
                                        "United Arab Emirates",
                                        "Micronesia (Federated States of)",
                                        "Micronesia (country)",
                                        "Micronesia, Fed. Sts.",
                                        "American Samoa",
                                        "Korea, Dem. People's Rep.",
                                        "Korea (the Republic of)",
                                        "Iran, Islamic Rep.",
                                        "Egypt, Arab Rep.",
                                        "Congo (the Democratic Republic of the)",
                                        "Venezuela, RB",
                                        "Bolivia (Plurinational State of)",
                                        "Western Sahara",
                                        "Palestine, State of",
                                        "West Bank and Gaza",
                                        "Northern Mariana Islands",
                                        "Timor-Leste",
                                        "East Timor",
                                        "North Macedonia",
                                        "South Sudan",
                                        "Côte d'Ivoire",
                                        "Hong Kong SAR, China",
                                        "Taipei,China",
                                        "Taiwan Province of China",
                                        "Türkiye",
                                        "Lao People's Democratic Republic",
                                        "St. Vincent and the Grenadines",
                                        "Virgin Islands (U.S.)",
                                        "Channel Islands",
                                        "Isle of Man",
                                        "Gambia, The",
                                        "Bahamas, The",
                                        "Libya",
                                        "Oman",
                                        "Guinea-Bissau",
                                        "Papua New Guinea",
                                        "Equatorial Guinea",
                                        "Netherlands (Kingdom of the)"};
        for (const QString& name : long_forms)
            QVERIFY2(!is_country_group(name), qPrintable(name));
        QVERIFY(!is_country_group(QString()));
        QVERIFY(!is_country_group("  ()  "));
    }

    void the_whole() {
        for (const char* name : {"World", "world", "World (EI)", "WEOWORLD", "All countries", "Total", "World total"})
            QVERIFY2(is_world(name), name);
        for (const char* name :
             {"World: Low income", "Euro area", "Germany", "Total North America", "World excluding BRICS", ""})
            QVERIFY2(!is_world(name), name);
    }

    void codes_of_the_imf() {
        QCOMPARE(imf_group_name("WEOWORLD"), QStringLiteral("World"));
        QCOMPARE(imf_group_name(" ADVEC "), QStringLiteral("Advanced economies"));
        QVERIFY(imf_group_name("DEU").isEmpty());
        QVERIFY(imf_group_name("advec").isEmpty()); // a code is written in capitals
        // A name taken for the code is a group by the rule as well.
        for (const char* code : {"WEOWORLD", "ADVEC", "OEMDC", "MAE", "OAE", "EURO", "EU", "AS5", "DA", "EDE", "SSA"})
            QVERIFY2(is_country_group(imf_group_name(code)), code);
    }

    void one_country_in_many_spellings() {
        for (const char* text :
             {"KR", "kor", "South Korea", "Korea, Rep.", "Republic of Korea", "Korea (the Republic of)", "Korea"})
            QVERIFY2(is_country(text, "KR", "KOR", "South Korea"), text);
        QVERIFY(!is_country("Korea, Dem. People's Rep.", "KR", "KOR", "South Korea"));
        QVERIFY(!is_country("North Korea", "KR", "KOR", "South Korea"));
        for (const char* text : {"TR", "Turkey", "Türkiye", "Turkiye"})
            QVERIFY2(is_country(QString::fromUtf8(text), "TR", "TUR", "Turkey"), text);
        for (const char* text : {"Taiwan", "Taipei,China", "Chinese Taipei", "Taiwan Province of China"})
            QVERIFY2(is_country(text, "TW", "TWN", "Taiwan"), text);
        QVERIFY(!is_country("China", "TW", "TWN", "Taiwan"));
        QVERIFY(!is_country("Hong Kong SAR, China", "CN", "CHN", "China"));
        QVERIFY(is_country("Viet Nam", "VN", "VNM", "Vietnam"));
        QVERIFY(is_country("Indonesia", "ID", "IDN", "Indonesia")); // no spelling of its own needed
        QVERIFY(!is_country("Germany", "ID", "IDN", "Indonesia"));
        QVERIFY(!is_country("", "ID", "IDN", "Indonesia"));
        QVERIFY(!is_country("Indonesia", "", "", "")); // no home known
    }
};

QTEST_APPLESS_MAIN(TstCountryGroups)
#include "tst_country_groups.moc"
