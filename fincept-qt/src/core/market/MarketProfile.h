#pragma once
// MarketProfile — what "the market" means for the user's region.
//
// A profile bundles the instruments a market dashboard shows by default for one
// region: its headline indices, FX pairs, commodities, crypto, sector set,
// benchmark, volatility gauges, trading venues (ids of core/market/MarketSessions),
// base currency, the Yahoo screener region(s) and a large-cap floor for movers.
// Every symbol is a Yahoo Finance ticker, so it works on the `market:*` topics.
//
// The user's choice is held by MarketProfileStore: the region (persisted in
// SettingsRepository under "dashboard.market_region") and the home country
// ("general.home_country"), which is kept even when it has no profile of its own
// (Thailand -> GLOBAL, Netherlands -> EU). Until the user picks one, the country
// is the one the system is set to; see country_from_hints().
//
// Nothing outside India and the US may fall back to an Indian or American default:
// take the symbol, venue, currency or benchmark from the current profile, and where
// a list here is empty (option_underlyings, primary_exchanges) say that the feature
// does not cover the market.
//
// Sector sets are what Yahoo carries for the region: SPDR sector ETFs (US),
// iShares STOXX Europe 600 sector ETFs on Xetra (euro countries, UK), NSE sectoral
// indices (India), NEXT FUNDS TOPIX-17 ETFs (Japan), S&P/ASX 200 sector indices
// (Australia), iShares S&P/TSX capped sector ETFs (Canada), CSI 300 sector indices
// (China), TIGER 200 sector ETFs (Korea) and the exchanges' own sector indices for
// Indonesia, Turkey, Brazil and Hong Kong. A region without a dependable set uses
// the global sector ETFs and says so in `sector_set_name`.
// `ProfileInstrument::weight` is an approximate index weight in percent, used
// only to size treemap cells (0 = unknown -> equal areas); it is never shown as data.

#include <QLocale>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>

namespace fincept::core::market {

struct ProfileInstrument {
    QString symbol;  ///< Yahoo ticker
    QString label;   ///< short display name (proper names are not translated)
    QString group;   ///< optional grouping key: "Energy", "Metals", "Americas", ... (translatable via profile_text)
    double weight = 0; ///< approx. index weight in percent (sectors); 0 = unknown
};

struct MarketProfile {
    QString id;            ///< "US", "UK", "DE", "CN" (mainland), "HK", ..., "EU" (other euro countries), "GLOBAL"
    QString name;          ///< English; show market_profile_name()
    QString base_currency; ///< ISO 4217 of the region ("USD", "EUR", ...)
    QStringList countries; ///< ISO 3166-1 alpha-2 codes for calendars / news ("US"); empty = all
    QString benchmark;     ///< headline index ("^GSPC")
    QStringList volatility; ///< volatility gauges, regional first ("^VIX", "^INDIAVIX", ...)
    QStringList screener_regions; ///< Yahoo screener region codes ("us"; "de","fr",... for the Eurozone)
    double large_cap_floor = 2e9; ///< movers floor, in the region's QUOTE units (GBp for the UK)
    QString news_region;   ///< NewsArticle::region value of the region's feeds ("US"); empty = none
    QString rates_curve;   ///< /data rates route for the yield curve: "treasury" or "euro-curve"
    QVector<ProfileInstrument> indices;
    QVector<ProfileInstrument> fx;
    QVector<ProfileInstrument> commodities;
    QVector<ProfileInstrument> crypto;
    QVector<ProfileInstrument> sectors;
    QString sector_set_name;  ///< English, e.g. "S&P 500 sectors (SPDR ETFs)"; show profile_text()
    QStringList movers;       ///< large caps, best known first; the universe where Yahoo has no screener
    QStringList bonds;        ///< the market's bond funds and yields; may be empty
    QStringList etfs;         ///< the market's best known exchange-traded funds
    QStringList venues;       ///< MarketSessions venue ids, primary first

    // ── Facts about the country ──
    QString country;                ///< ISO 3166-1 alpha-2 of a one-country profile ("ID"); empty for EU and GLOBAL
    QString country_iso3;           ///< "IDN" (World Bank, IMF, OECD, DBnomics); empty like `country`
    QStringList primary_exchanges;  ///< Yahoo screener codes of the main venues ("JKT"); empty = no screener there
    QString benchmark_etf;          ///< listed fund on the benchmark ("XIIT.JK"), where a tradable symbol is needed
    QStringList option_underlyings; ///< what the terminal has option chains for, default first; EMPTY = none, say so
    bool red_up = false;            ///< local price colours: red = up (mainland China, Japan, Korea, Taiwan)
    QString calling_code;           ///< "+62"; empty for EU and GLOBAL
    QString central_bank;           ///< English name ("Bank Indonesia")
    int tax_year_month = 1;         ///< first day of the personal income-tax year
    int tax_year_day = 1;
    int long_term_months =
        0; ///< private investors: listed shares held longer than this are taxed less; 0 = no difference
    double corporate_tax_pct = 0; ///< statutory corporate income tax, a preset for valuation forms; 0 = not known
};

/// One headline index of the world, with its region group and the venue whose
/// session it follows (MarketSessions venue id).
struct GlobalIndex {
    QString symbol;
    QString label;
    QString region; ///< English: "Americas", "Europe", "Middle East & Africa", "Asia-Pacific" (profile_text())
    QString venue;
};
/// The world's headline indices, grouped by region (Americas → Asia-Pacific).
const QVector<GlobalIndex>& global_index_universe();

/// Every built-in profile, in display order (GLOBAL last).
const QVector<MarketProfile>& all_market_profiles();
/// Profile by id (case-insensitive); unknown ids give the GLOBAL profile.
const MarketProfile& market_profile(const QString& id);
/// Translated region name ("United States", "Eurozone", ...).
QString market_profile_name(const MarketProfile& profile);
/// Every profile in the order of its translated name, GLOBAL last: for pickers.
QVector<const MarketProfile*> market_profiles_by_name();
/// Translate a profile string marked for translation (sector labels, group names,
/// sector set names). Proper names pass through unchanged.
QString profile_text(const QString& english);
/// Region of a country (ISO 3166-1 alpha-2): its own profile, "EU" for the rest of the euro area
/// and its neighbours, else GLOBAL.
QString region_for_country(const QString& iso2);
/// region_for_country() of a locale's territory (en_US -> US, de_DE -> DE, nl_NL -> EU, th_TH -> GLOBAL).
QString region_for_locale(const QLocale& locale);
/// The user's country from what the system tells (each ISO-2 or empty). Windows stores the country
/// itself; elsewhere it is the locale's. A US locale is also what an untouched system has, so there
/// the time zone decides. Empty when nothing is known.
QString country_from_hints(const QString& os_country, const QString& locale_country, const QString& time_zone_country);
/// country_from_hints() of this computer.
QString system_country();
/// Main currency of a country (ISO 4217), empty when unknown.
QString currency_of_country(const QString& iso2);

/// What an empty screen opens on: the region's best known large cap.
QString default_symbol(const MarketProfile& profile);
/// The first `n` large caps, comma separated, for placeholder texts ("e.g. BBCA.JK, BBRI.JK").
QString example_symbols(const MarketProfile& profile, int n = 2);
/// The same as a translated input hint for the user's own market: "e.g. BBCA.JK, BBRI.JK". GUI thread only.
QString symbol_hint(int n = 2);
/// A comma-separated symbol list a form starts with: `us` as it stands in the US and the global view,
/// elsewhere as many large caps of the user's own market. GUI thread only.
QString home_symbol_list(const QString& us);
/// A text written with US samples ("e.g. AAPL, MSFT", "SPY") with the user's own shares and index fund
/// in their place; as it stands in the US and the global view. GUI thread only.
QString with_home_symbols(QString text);
/// The tradable benchmark a form starts with: the fund on the home index ("XIIT.JK", "SPY").
QString home_benchmark_symbol();
/// Rough, rounded local units per US dollar (1 when unknown). Only for the
/// size of presets and input ranges: 60,000 a year means something in dollars, not in rupiah. Never
/// for conversion.
double currency_scale(const QString& currency);
/// Starting cash of a new paper account in `currency`.
double default_paper_balance(const QString& currency);

/// Symbols of a profile list, in order.
QStringList profile_symbols(const QVector<ProfileInstrument>& list);
/// Label for `symbol` from any list of `profile` (indices, FX, commodities,
/// crypto, sectors); empty when the profile does not list it.
QString profile_label_for(const MarketProfile& profile, const QString& symbol);
/// Label for `symbol` from every built-in profile (first hit); empty if none.
QString any_profile_label_for(const QString& symbol);

/// What code outside the GUI thread, scripts and language models need to know of the user's market.
struct HomeMarket {
    QString region;  ///< profile id ("ID"); empty until the store was read (at start-up)
    QString name;    ///< English: "Indonesia"
    QString country; ///< ISO-2, may be empty (EU, GLOBAL)
    QString country_iso3;
    QString currency;      ///< of the country, else of the region
    QString benchmark;     ///< "^JKSE"
    QString benchmark_etf; ///< "XIIT.JK"
    QStringList suffixes;  ///< Yahoo suffixes of its listings (".JK"); empty in the US
    QStringList examples;  ///< its best known large caps
    QStringList screener_regions;
    QStringList exchanges;
    double large_cap_floor = 0;
};
/// A copy of the current one; safe from any thread.
HomeMarket home_market();
/// home_market() for a language model's instructions, in English; empty in the US.
QString home_market_note();
/// home_market() for scripts: {"FINCEPT_HOME_REGION", "ID"}, _COUNTRY, _ISO3, _CURRENCY, _BENCHMARK,
/// _BENCHMARK_ETF, _SUFFIXES (".SS,.SZ") and _SYMBOLS. Safe from any thread.
QVector<QPair<QString, QString>> home_market_environment();

/// The user's current region and home country. GUI thread only.
class MarketProfileStore : public QObject {
    Q_OBJECT
  public:
    static MarketProfileStore& instance();

    /// Current profile: the persisted choice, else the region of the system's country.
    const MarketProfile& current();
    QString current_id();
    /// True when the user picked the region (false = taken from the system).
    bool is_user_choice();
    /// Persist `id` as the user's region and emit profile_changed() if it changed.
    void set_current(const QString& id);

    /// The user's country (ISO-2): the profile's, else the one they chose or the system has.
    /// Empty when the region was set to GLOBAL or EU by hand.
    QString home_country();
    /// Currency of home_country(), else the profile's.
    QString home_currency();
    /// Persist the user's country: sets the region that covers it and emits profile_changed().
    void set_home_country(const QString& iso2);

  signals:
    void profile_changed(const QString& region_id);

  private:
    MarketProfileStore() = default;
    void ensure_loaded();
    void apply(const QString& region, const QString& country);

    QString id_;
    QString country_;
    bool loaded_ = false;
    bool user_choice_ = false;
};

} // namespace fincept::core::market
