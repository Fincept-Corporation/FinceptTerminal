// src/services/equity/SectorBenchmark.cpp
#include "services/equity/SectorBenchmark.h"

#include "core/market/InstrumentCurrency.h"
#include "core/market/MarketProfile.h"
#include "core/market/MarketSessions.h"

#include <QStringList>

namespace fincept::services::equity {

namespace {

namespace sb_mk = ::fincept::core::market;

/// A series of a market's sector set, by its label or, where the set tells it better, by its symbol.
struct SbSeries {
    const char* label = nullptr;
    const char* symbol = nullptr;
};

struct SbRule {
    const char* sector;
    const char* industries; ///< beginnings of the industries it is for, "|" between them; "" = the others
    SbSeries series[4];     ///< the closest first
};

/// Yahoo's sectors and industries in the words of the sector sets. The first rule that fits counts.
const SbRule kSbRules[] = {
    {"Technology",
     "Semiconductor|Consumer Electronics|Electronic Components|Computer Hardware|Scientific",
     {{"Electric Appliances & Precision"}, {"Technology"}, {"IT"}}},
    {"Technology", "", {{"Technology"}, {"IT"}, {"IT & Services"}}},
    {"Financial Services", "Banks", {{"Banks"}, {"Financials"}}},
    {"Financial Services",
     "Insurance",
     {{"Insurance"}, {"Financials (ex Banks)"}, {"Financials"}, {"Financial Services"}}},
    {"Financial Services", "", {{"Financials (ex Banks)"}, {"Financial Services"}, {"Financials"}}},
    {"Healthcare", "Drug Manufacturers|Biotechnology", {{"Pharma"}, {"Pharmaceutical"}, {"Health Care"}}},
    {"Healthcare", "", {{"Health Care"}}},
    {"Consumer Cyclical",
     "Auto Manufacturers|Auto Parts",
     {{"Automobiles & Parts"}, {"Auto"}, {"Automobiles & Transport Equipment"}, {"Consumer Discretionary"}}},
    {"Consumer Cyclical",
     "Lodging|Travel|Resorts|Restaurants|Gambling|Leisure",
     {{"Travel & Leisure"}, {"Consumer Discretionary"}}},
    {"Consumer Cyclical",
     "Apparel Retail|Department Stores|Internet Retail|Specialty Retail|Home Improvement Retail",
     {{"Retail"}, {"Retail Trade"}, {"Consumer Discretionary"}}},
    {"Consumer Cyclical",
     "Luxury Goods|Apparel Manufacturing|Footwear|Furnishings",
     {{"Personal & Household Goods", "EXH7.DE"}, {"Consumer Discretionary"}}},
    {"Consumer Cyclical", "", {{"Consumer Discretionary"}}},
    {"Consumer Defensive",
     "Beverages|Packaged Foods|Confectioners|Farm Products",
     {{"Food & Beverage"}, {"Foods"}, {"FMCG"}, {"Consumer Staples"}}},
    {"Consumer Defensive", "Household", {{"Personal & Household Goods", "EXH7.DE"}, {"FMCG"}, {"Consumer Staples"}}},
    {"Consumer Defensive", "Grocery|Discount Stores", {{"Retail"}, {"Retail Trade"}, {"Consumer Staples"}}},
    {"Consumer Defensive", "", {{"FMCG"}, {"Consumer Staples"}}},
    {"Energy", "Oil", {{"Oil & Gas"}, {"Energy"}, {"Energy Resources"}}},
    {"Energy", "", {{"Energy"}, {"Energy Resources"}}},
    {"Utilities", "", {{"Utilities"}, {"Electric Power & Gas"}, {"Energy", "^CNXENERGY"}}}, // NSE: oil, gas and power
    {"Basic Materials",
     "Steel|Aluminum|Copper|Other Industrial Metals",
     {{"Metal"}, {"Steel & Nonferrous Metals"}, {"Basic Resources"}, {"Materials"}}},
    {"Basic Materials",
     "Chemicals|Specialty Chemicals|Agricultural Inputs",
     {{"Chemicals"}, {"Raw Materials & Chemicals"}, {"Materials"}}},
    {"Basic Materials", "Building Materials", {{"Construction & Materials"}, {"Materials"}}},
    {"Basic Materials", "", {{"Basic Resources"}, {"Materials"}}},
    {"Real Estate", "", {{"Real Estate"}, {"Realty"}, {"Real Estate (A-REIT)"}}},
    {"Communication Services", "Telecom", {{"Telecommunications"}, {"IT & Services"}, {"Communication Services"}}},
    {"Communication Services",
     "Advertising|Publishing|Broadcasting|Entertainment",
     {{"Media", "EXH6.DE"}, {"Media", "^CNXMEDIA"}, {"Communication Services"}}},
    {"Communication Services", "", {{"Communication Services"}, {"IT & Services"}}},
    {"Industrials", "Engineering & Construction|Building Products", {{"Construction & Materials"}, {"Industrials"}}},
    {"Industrials", "Airlines", {{"Travel & Leisure"}, {"Transportation & Logistics"}, {"Industrials"}}},
    {"Industrials",
     "Railroads|Trucking|Marine Shipping|Integrated Freight",
     {{"Transportation & Logistics"}, {"Industrial Goods & Services"}, {"Industrials"}}},
    {"Industrials",
     "Specialty Industrial Machinery|Farm & Heavy|Tools",
     {{"Machinery"}, {"Industrial Goods & Services"}, {"Industrials"}}},
    {"Industrials",
     "Electrical Equipment",
     {{"Electric Appliances & Precision"}, {"Industrial Goods & Services"}, {"Industrials"}}},
    {"Industrials",
     "Conglomerates|Industrial Distribution",
     {{"Commercial & Wholesale Trade"}, {"Industrial Goods & Services"}, {"Industrials"}}},
    {"Industrials", "", {{"Industrial Goods & Services"}, {"Industrials"}}},
};

bool sb_fits(const SbRule& rule, const QString& sector, const QString& industry) {
    if (sector.compare(QLatin1String(rule.sector), Qt::CaseInsensitive) != 0)
        return false;
    const QStringList beginnings = QString::fromLatin1(rule.industries).split(QLatin1Char('|'), Qt::SkipEmptyParts);
    for (const QString& b : beginnings)
        if (industry.startsWith(b, Qt::CaseInsensitive))
            return true;
    return beginnings.isEmpty();
}

/// The market a share quoted in `currency` belongs to: the one of its exchange's country, else one
/// with the money of its exchange (Lisbon: the euro area). Null when no market covers the exchange.
const sb_mk::MarketProfile* sb_market(const QString& symbol, const QString& currency) {
    const sb_mk::Venue* venue = sb_mk::venue_for_symbol(symbol);
    if (!venue)
        return nullptr;
    const sb_mk::MarketProfile* found = nullptr;
    for (const auto& p : sb_mk::all_market_profiles()) {
        if (p.id == QLatin1String("GLOBAL") || p.base_currency != currency)
            continue;
        if (p.countries.contains(venue->country))
            return &p;
        if (!found && sb_mk::major_currency(venue->currency) == currency)
            found = &p;
    }
    return found;
}

/// The currency a sector series counts in: an index has none, it moves with the shares of its market.
bool sb_counts_in(const QString& series, const QString& currency) {
    const QString own = sb_mk::major_currency(sb_mk::currency_for_symbol(series));
    return own.isEmpty() || own == currency;
}

} // namespace

QString SectorBenchmark::name() const {
    return QStringLiteral("%1 (%2)").arg(sb_mk::profile_text(label), symbol);
}

QString SectorBenchmark::set_name() const {
    return sb_mk::profile_text(set);
}

SectorBenchmark sector_benchmark(const QString& symbol, const QString& currency, const QString& sector,
                                 const QString& industry) {
    const QString ccy = sb_mk::major_currency(currency);
    const auto* market = sector.isEmpty() || ccy.isEmpty() ? nullptr : sb_market(symbol, ccy);
    if (!market)
        return {};
    for (const SbRule& rule : kSbRules) {
        if (!sb_fits(rule, sector, industry))
            continue;
        for (const SbSeries& s : rule.series)
            for (const auto& i : market->sectors) {
                if (!s.label || !sb_counts_in(i.symbol, ccy) || i.symbol == symbol)
                    continue;
                if (s.symbol ? i.symbol == QLatin1String(s.symbol) : i.label == QLatin1String(s.label))
                    return {i.symbol, QString::fromLatin1(s.label), market->sector_set_name};
            }
        return {};
    }
    return {};
}

} // namespace fincept::services::equity
