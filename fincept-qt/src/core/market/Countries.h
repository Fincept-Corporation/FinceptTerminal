#pragma once
// Countries.h — the country codes data sources ask for, and the country a data panel opens on.
//
// Codes are ISO 3166-1, passed around as alpha-2 ("ID"). Qt Core only.

#include <QString>

namespace fincept::core::market {

/// "ID" -> "IDN"; empty when unknown.
QString iso3_of_country(const QString& iso2);
/// The plain English name data sources use: "Indonesia", "South Korea", "Turkey", "Russia".
QString english_country_name(const QString& iso2);

/// The user's market when the terminal has no option chains for it ("Indonesia"); empty for India,
/// the US and the global view. Option screens then say so instead of opening on US or Indian options.
QString uncovered_option_market();

/// The country a data panel opens on (alpha-2): the user's own; Germany, the largest economy, where
/// the region is the euro area as a whole, and the United States for the global view. Never empty.
/// GUI thread only, like the store behind it.
QString data_country();
/// data_country() as alpha-3 ("IDN").
QString data_country_iso3();
/// data_country() as english_country_name() ("Indonesia").
QString data_country_name();

} // namespace fincept::core::market
