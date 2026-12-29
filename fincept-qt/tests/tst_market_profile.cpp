// Unit tests for src/core/market/MarketProfile.{h,cpp}: every region's defaults belong to that
// region, a country finds its region, the user's country is told from the system, presets keep
// their size, and the store keeps region and country together.
//
// SettingsRepository is the in-memory stub of tests/stubs.

#include "core/market/Countries.h"
#include "core/market/InstrumentCurrency.h"
#include "core/market/MarketProfile.h"
#include "core/market/MarketSessions.h"
#include "storage/repositories/SettingsRepository.h"
#include "ui/formatting/CurrencyTable.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QSignalSpy>
#include <QTest>

using namespace fincept::core::market;

namespace {

// The 20 countries the terminal is made for, with the region that must serve them.
const struct {
    const char* country;
    const char* region;
    const char* currency;
} kTmpCountries[] = {
    {"CN", "CN", "CNY"}, {"US", "US", "USD"}, {"ID", "ID", "IDR"}, {"IN", "IN", "INR"}, {"GB", "UK", "GBP"},
    {"HK", "HK", "HKD"}, {"CA", "CA", "CAD"}, {"BR", "BR", "BRL"}, {"DE", "DE", "EUR"}, {"TR", "TR", "TRY"},
    {"FR", "FR", "EUR"}, {"KR", "KR", "KRW"}, {"VN", "VN", "VND"}, {"TW", "TW", "TWD"}, {"IT", "IT", "EUR"},
    {"AU", "AU", "AUD"}, {"ES", "ES", "EUR"}, {"SG", "SG", "SGD"}, {"RU", "RU", "RUB"}, {"MY", "MY", "MYR"},
};

QString tmp_country_of(const QString& symbol) {
    const Venue* v = venue_for_symbol(symbol);
    return v ? v->country : QString();
}

} // namespace

class TstMarketProfile : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase();
    void twenty_countries_have_their_own_profile();
    void profiles_are_complete_data();
    void profiles_are_complete();
    void local_defaults_are_local_data();
    void local_defaults_are_local();
    void world_indices_follow_known_venues();
    void country_to_region_data();
    void country_to_region();
    void country_from_system_hints_data();
    void country_from_system_hints();
    void currencies_of_countries();
    void presets_keep_their_size();
    void pickers_are_sorted();
    void store_keeps_region_and_country_together();
    void home_market_for_scripts_and_assistants();
    void hints_name_the_users_shares();
    void data_panels_open_on_the_users_country();
    void funds_are_local_data();
    void funds_are_local();
};

void TstMarketProfile::initTestCase() {
    // Read once, on first use: a choice from before the regions were split, without a stored country.
    fincept::SettingsRepository::instance().set(QStringLiteral("dashboard.market_region"), QStringLiteral("JP"));
}

void TstMarketProfile::twenty_countries_have_their_own_profile() {
    for (const auto& c : kTmpCountries) {
        const MarketProfile& p = market_profile(region_for_country(QString::fromLatin1(c.country)));
        QCOMPARE(p.id, QString::fromLatin1(c.region));
        QCOMPARE(p.country, QString::fromLatin1(c.country));
        QCOMPARE(p.base_currency, QString::fromLatin1(c.currency));
        QCOMPARE(p.country_iso3.size(), 3);
        QVERIFY2(!p.calling_code.isEmpty() && !p.central_bank.isEmpty(), c.country);
        QVERIFY2(p.corporate_tax_pct > 0, c.country);
    }
    QCOMPARE(market_profile(QStringLiteral("nonsense")).id, QStringLiteral("GLOBAL"));
}

void TstMarketProfile::profiles_are_complete_data() {
    QTest::addColumn<QString>("id");
    for (const auto& p : all_market_profiles())
        QTest::newRow(qPrintable(p.id)) << p.id;
}

void TstMarketProfile::profiles_are_complete() {
    QFETCH(QString, id);
    const MarketProfile& p = market_profile(id);
    QCOMPARE(p.id, id);
    QVERIFY(!p.name.isEmpty());
    QVERIFY(fincept::ui::formatting::is_known_currency(p.base_currency));
    QCOMPARE(profile_symbols(p.indices).value(0), id == QLatin1String("EU") ? QStringLiteral("^STOXX50E") : p.benchmark);
    QVERIFY(profile_symbols(p.indices).contains(p.benchmark));
    QVERIFY(p.indices.size() >= 5 && p.fx.size() >= 5 && p.commodities.size() >= 8 && p.crypto.size() >= 5);
    QVERIFY(!p.sectors.isEmpty() && !p.sector_set_name.isEmpty());
    QVERIFY(p.movers.size() >= 10);
    QVERIFY(!p.volatility.isEmpty());
    QVERIFY(!p.benchmark_etf.isEmpty());
    QVERIFY(p.tax_year_month >= 1 && p.tax_year_month <= 12 && p.tax_year_day >= 1 && p.tax_year_day <= 28);
    // A region with a screener names the exchanges to ask, one without has neither.
    QCOMPARE(p.screener_regions.isEmpty(), p.primary_exchanges.isEmpty());
    for (const QString& v : p.venues)
        QVERIFY2(venue_by_code(v) && venue_by_code(v)->id == v, qPrintable(v));
    // No duplicates in any list.
    for (const auto* list : {&p.indices, &p.fx, &p.commodities, &p.crypto, &p.sectors}) {
        const QStringList syms = profile_symbols(*list);
        QCOMPARE(QSet<QString>(syms.cbegin(), syms.cend()).size(), syms.size());
    }
    QCOMPARE(QSet<QString>(p.movers.cbegin(), p.movers.cend()).size(), p.movers.size());
}

void TstMarketProfile::local_defaults_are_local_data() {
    QTest::addColumn<QString>("id");
    for (const auto& p : all_market_profiles())
        if (!p.country.isEmpty())
            QTest::newRow(qPrintable(p.id)) << p.id;
}

// What an empty screen opens on, what a back-test compares with, what a paper account is booked in:
// all from the country itself, never an Indian or American stand-in.
void TstMarketProfile::local_defaults_are_local() {
    QFETCH(QString, id);
    const MarketProfile& p = market_profile(id);
    QCOMPARE(default_symbol(p), p.movers.first());
    for (const QString& s : p.movers) {
        QCOMPARE(tmp_country_of(s), p.country);
        QCOMPARE(major_currency(currency_for_symbol(s)), p.base_currency);
    }
    QCOMPARE(tmp_country_of(p.benchmark), p.country);
    QCOMPARE(tmp_country_of(p.benchmark_etf), p.country);
    QCOMPARE(venue_by_code(p.venues.first())->country, p.country);
    QCOMPARE(p.countries.first(), p.country);
    QVERIFY(profile_symbols(p.fx).first().contains(p.base_currency) || id == QLatin1String("US"));
    QVERIFY(profile_symbols(p.fx).join(QLatin1Char(' ')).contains(p.base_currency));
    if (id != QLatin1String("US") && id != QLatin1String("IN"))
        QVERIFY2(p.option_underlyings.isEmpty(), "no option chains for this market yet: the list must stay empty");
    QVERIFY(!example_symbols(p, 2).isEmpty());
}

void TstMarketProfile::world_indices_follow_known_venues() {
    QSet<QString> seen;
    for (const GlobalIndex& g : global_index_universe()) {
        QVERIFY2(venue_by_code(g.venue), qPrintable(g.symbol));
        const Venue* by_symbol = venue_for_symbol(g.symbol);
        QVERIFY2(by_symbol && by_symbol->country == venue_by_code(g.venue)->country, qPrintable(g.symbol));
        QVERIFY2(!seen.contains(g.symbol), qPrintable(g.symbol));
        seen.insert(g.symbol);
    }
}

void TstMarketProfile::country_to_region_data() {
    QTest::addColumn<QString>("country");
    QTest::addColumn<QString>("region");
    const char* const rows[][2] = {
        {"nl", "EU"}, {"CH", "EU"}, {"SE", "EU"},     {"PL", "EU"},     {"MC", "FR"},     {"SM", "IT"},
        {"AD", "ES"}, {"MO", "HK"}, {"NZ", "AU"},     {"PR", "US"},     {"JE", "UK"},     {"JP", "JP"},
        {"TH", "GLOBAL"}, {"MX", "GLOBAL"}, {"PH", "GLOBAL"}, {"NG", "GLOBAL"}, {"AR", "GLOBAL"}, {"", "GLOBAL"},
    };
    for (const auto& r : rows)
        QTest::newRow(*r[0] ? r[0] : "unknown") << QString::fromLatin1(r[0]) << QString::fromLatin1(r[1]);
}

void TstMarketProfile::country_to_region() {
    QFETCH(QString, country);
    QFETCH(QString, region);
    QCOMPARE(region_for_country(country), region);
    if (!country.isEmpty())
        QCOMPARE(region_for_locale(QLocale(QLocale::AnyLanguage, QLocale::codeToTerritory(country.toUpper()))), region);
}

void TstMarketProfile::country_from_system_hints_data() {
    QTest::addColumn<QString>("os");
    QTest::addColumn<QString>("locale");
    QTest::addColumn<QString>("zone");
    QTest::addColumn<QString>("country");
    // Windows knows the country whatever the number format says.
    QTest::newRow("Windows in Jakarta with US formats") << "ID" << "US" << "TH" << "ID";
    QTest::newRow("Windows in the US") << "US" << "US" << "US" << "US";
    // Elsewhere the locale decides, unless it is the untouched US one.
    QTest::newRow("Linux in Istanbul, en_US") << "" << "US" << "TR" << "TR";
    QTest::newRow("Mac in New York, en_US") << "" << "US" << "US" << "US";
    QTest::newRow("Brazilian in Portugal, pt_BR") << "" << "BR" << "PT" << "BR";
    QTest::newRow("C locale, Hanoi") << "" << "" << "VN" << "VN";
    QTest::newRow("no time zone country (UTC)") << "" << "US" << "" << "US";
    QTest::newRow("numeric region code") << "001" << "DE" << "" << "DE";
    QTest::newRow("nothing") << "" << "" << "" << "";
}

void TstMarketProfile::country_from_system_hints() {
    QFETCH(QString, os);
    QFETCH(QString, locale);
    QFETCH(QString, zone);
    QFETCH(QString, country);
    QCOMPARE(country_from_hints(os, locale, zone), country);
}

void TstMarketProfile::currencies_of_countries() {
    for (const auto& c : kTmpCountries)
        QCOMPARE(currency_of_country(QString::fromLatin1(c.country)), QString::fromLatin1(c.currency));
    QCOMPARE(currency_of_country(QStringLiteral("th")), QStringLiteral("THB"));
    QCOMPARE(currency_of_country(QStringLiteral("CH")), QStringLiteral("CHF"));
    QCOMPARE(currency_of_country(QStringLiteral("NL")), QStringLiteral("EUR"));
    QCOMPARE(currency_of_country(QStringLiteral("MX")), QStringLiteral("MXN"));
    QVERIFY(currency_of_country(QString()).isEmpty());
    QVERIFY(currency_of_country(QStringLiteral("ZZ")).isEmpty());
}

void TstMarketProfile::presets_keep_their_size() {
    const struct {
        const char* ccy;
        double balance;
    } rows[] = {
        // as before the profiles carried it
        {"USD", 100'000}, {"INR", 1'000'000}, {"JPY", 10'000'000}, {"KRW", 100'000'000}, {"CNY", 1'000'000},
        {"HKD", 1'000'000}, {"IDR", 1'000'000'000}, {"BRL", 500'000}, {"ZAR", 1'000'000}, {"TWD", 3'000'000},
        {"THB", 3'000'000}, {"EUR", 100'000}, {"GBP", 100'000},
        // 100,000 dong or lira used to be the whole account
        {"VND", 2'000'000'000}, {"TRY", 5'000'000}, {"RUB", 10'000'000}, {"MYR", 500'000}, {"SGD", 100'000},
        {"XXX", 100'000},
    };
    for (const auto& r : rows)
        QCOMPARE(default_paper_balance(QString::fromLatin1(r.ccy)), r.balance);
}

void TstMarketProfile::pickers_are_sorted() {
    const auto list = market_profiles_by_name();
    QCOMPARE(list.size(), all_market_profiles().size());
    QCOMPARE(list.last()->id, QStringLiteral("GLOBAL"));
    for (int i = 2; i < list.size(); ++i)
        QVERIFY(QString::localeAwareCompare(market_profile_name(*list[i - 2]), market_profile_name(*list[i - 1])) <= 0);
}

void TstMarketProfile::store_keeps_region_and_country_together() {
    auto& store = MarketProfileStore::instance();
    const auto saved = [](const char* key) {
        return fincept::SettingsRepository::instance().get(QString::fromLatin1(key)).value();
    };
    QCOMPARE(store.current_id(), QStringLiteral("JP")); // an earlier choice stays
    QVERIFY(store.is_user_choice());
    QCOMPARE(store.home_country(), QStringLiteral("JP"));
    QCOMPARE(store.home_currency(), QStringLiteral("JPY"));

    QSignalSpy changed(&store, &MarketProfileStore::profile_changed);
    store.set_home_country(QStringLiteral("id"));
    QCOMPARE(store.current_id(), QStringLiteral("ID"));
    QCOMPARE(store.home_currency(), QStringLiteral("IDR"));
    QCOMPARE(changed.size(), 1);
    QCOMPARE(saved("dashboard.market_region"), QStringLiteral("ID"));
    QCOMPARE(saved("general.home_country"), QStringLiteral("ID"));

    // A country without a profile keeps its name and currency.
    store.set_home_country(QStringLiteral("TH"));
    QCOMPARE(store.current_id(), QStringLiteral("GLOBAL"));
    QCOMPARE(store.home_country(), QStringLiteral("TH"));
    QCOMPARE(store.home_currency(), QStringLiteral("THB"));
    store.set_home_country(QStringLiteral("PH")); // same region, other country: still a change
    QCOMPARE(changed.size(), 3);

    // Picking a region by hand: a member country stays, a foreign one is dropped.
    store.set_home_country(QStringLiteral("CH"));
    QCOMPARE(store.current_id(), QStringLiteral("EU"));
    store.set_current(QStringLiteral("EU"));
    QCOMPARE(store.home_country(), QStringLiteral("CH"));
    QCOMPARE(store.home_currency(), QStringLiteral("CHF"));
    store.set_current(QStringLiteral("GLOBAL"));
    QVERIFY(store.home_country().isEmpty());
    QCOMPARE(store.home_currency(), QStringLiteral("USD"));
    store.set_current(QStringLiteral("KR"));
    QCOMPARE(store.home_country(), QStringLiteral("KR"));

    const auto before = changed.size();
    store.set_current(QStringLiteral("KR"));
    QCOMPARE(changed.size(), before); // nothing changed, no signal
}

void TstMarketProfile::hints_name_the_users_shares() {
    auto& store = MarketProfileStore::instance();
    const QString hint = QStringLiteral("e.g. AAPL, MSFT ($AAPL) or SPY:60, not AAPLX");
    store.set_home_country(QStringLiteral("US"));
    QCOMPARE(with_home_symbols(hint), hint);
    store.set_home_country(QStringLiteral("ID"));
    const auto& id = store.current();
    QCOMPARE(with_home_symbols(hint), QStringLiteral("e.g. %1, %2 ($%1) or %3:60, not AAPLX")
                                          .arg(id.movers.value(0), id.movers.value(1), id.benchmark_etf));
    // Every sample is replaced, by different shares, in every region.
    for (const char* country : {"CN", "BR", "GB", "TW", "VN", "IN", "RU"}) {
        store.set_home_country(QString::fromLatin1(country));
        const QStringList shown =
            with_home_symbols(QStringLiteral("AAPL MSFT NVDA GOOGL TSLA AMD KO JNJ")).split(QLatin1Char(' '));
        QCOMPARE(shown, store.current().movers.mid(0, 8));
    }
}

void TstMarketProfile::home_market_for_scripts_and_assistants() {
    auto& store = MarketProfileStore::instance();
    store.set_home_country(QStringLiteral("ID"));
    HomeMarket h = home_market();
    QCOMPARE(h.region, QStringLiteral("ID"));
    QCOMPARE(h.name, QStringLiteral("Indonesia"));
    QCOMPARE(h.country_iso3, QStringLiteral("IDN"));
    QCOMPARE(h.currency, QStringLiteral("IDR"));
    QCOMPARE(h.suffixes, QStringList{QStringLiteral(".JK")});
    const QString note = home_market_note();
    for (const char* part : {"Indonesia", "IDR", "^JKSE", ".JK", "BBCA.JK", "screener_data"})
        QVERIFY2(note.contains(QLatin1String(part)), qPrintable(note));
    // The movers recipe holds valid JSON once the shell-style escapes are undone.
    const qsizetype from = note.indexOf(QStringLiteral("{\\\"region"));
    const qsizetype to = note.indexOf(QStringLiteral("}]}"), from) + 3;
    QVERIFY(from > 0 && to > from);
    QString json = note.mid(from, to - from);
    json.replace(QStringLiteral("\\\""), QStringLiteral("\""));
    const QJsonObject screen = QJsonDocument::fromJson(json.toUtf8()).object();
    QCOMPARE(screen.value(QStringLiteral("region")).toArray().first().toString(), QStringLiteral("id"));

    store.set_home_country(QStringLiteral("CN"));
    QCOMPARE(home_market().suffixes, (QStringList{QStringLiteral(".SS"), QStringLiteral(".SZ")}));
    store.set_home_country(QStringLiteral("KR"));
    QCOMPARE(home_market().suffixes, (QStringList{QStringLiteral(".KS"), QStringLiteral(".KQ")}));
    store.set_home_country(QStringLiteral("GB"));
    QCOMPARE(home_market().suffixes, QStringList{QStringLiteral(".L")});
    store.set_home_country(QStringLiteral("VN")); // no screener: its large caps instead
    QVERIFY(home_market_note().contains(QStringLiteral("batch_quotes")));
    store.set_home_country(QStringLiteral("CH")); // covered by the euro-area neighbours' region
    QCOMPARE(home_market().currency, QStringLiteral("CHF"));
    QCOMPARE(home_market().name, QStringLiteral("Switzerland"));
    store.set_home_country(QStringLiteral("US"));
    QVERIFY(home_market_note().isEmpty());
    for (const auto& [name, value] : home_market_environment())
        QVERIFY2(name.startsWith(QStringLiteral("FINCEPT_HOME_")), qPrintable(name));
}

void TstMarketProfile::data_panels_open_on_the_users_country() {
    auto& store = MarketProfileStore::instance();
    for (const auto& c : kTmpCountries) {
        const QString iso2 = QString::fromLatin1(c.country);
        QCOMPARE(iso3_of_country(iso2), market_profile(QString::fromLatin1(c.region)).country_iso3);
        QVERIFY2(!english_country_name(iso2).isEmpty(), c.country);
        store.set_home_country(iso2);
        QCOMPARE(data_country(), iso2);
        // Options: India and the US have chains, every other market says it has none.
        const bool covered = iso2 == QLatin1String("US") || iso2 == QLatin1String("IN");
        QCOMPARE(uncovered_option_market().isEmpty(), covered);
    }
    QCOMPARE(english_country_name(QStringLiteral("KR")), QStringLiteral("South Korea"));
    QCOMPARE(english_country_name(QStringLiteral("TR")), QStringLiteral("Turkey"));
    QCOMPARE(english_country_name(QStringLiteral("RU")), QStringLiteral("Russia"));
    QCOMPARE(english_country_name(QStringLiteral("VN")), QStringLiteral("Vietnam"));
    QCOMPARE(english_country_name(QStringLiteral("GB")), QStringLiteral("United Kingdom"));
    QCOMPARE(english_country_name(QStringLiteral("US")), QStringLiteral("United States"));
    store.set_current(QStringLiteral("EU"));
    QCOMPARE(data_country(), QStringLiteral("DE"));
    store.set_current(QStringLiteral("GLOBAL"));
    QCOMPARE(data_country(), QStringLiteral("US"));
    QVERIFY(uncovered_option_market().isEmpty());
    QVERIFY(iso3_of_country(QStringLiteral("??")).isEmpty());
}

void TstMarketProfile::funds_are_local_data() {
    QTest::addColumn<QString>("id");
    for (const auto& p : all_market_profiles())
        if (p.id != QLatin1String("GLOBAL"))
            QTest::newRow(qPrintable(p.id)) << p.id;
}

void TstMarketProfile::funds_are_local() {
    QFETCH(QString, id);
    const MarketProfile& p = market_profile(id);
    QVERIFY(!p.etfs.isEmpty());
    QStringList all = p.etfs + p.bonds;
    all.append(p.benchmark_etf);
    for (const QString& s : std::as_const(all)) {
        if (id == QLatin1String("US") && s.startsWith(QLatin1Char('^')))
            continue; // Treasury yields
        const Venue* v = venue_for_symbol(s);
        QVERIFY2(v, qPrintable(s));
        const QString ccy = major_currency(v->currency);
        QVERIFY2(ccy == p.base_currency, qPrintable(s + QStringLiteral(" trades in ") + ccy));
    }
}

QTEST_GUILESS_MAIN(TstMarketProfile)
#include "tst_market_profile.moc"
