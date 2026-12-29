#pragma once
// CountryGroups — what in a list of countries is no country: "World", "Euro area", "Sub-Saharan Africa",
// "High-income countries". They are shown beside the countries but never ranked among them.
//
// The one place that decides it, for every source. Each spells its groups in its own way, so the rule goes
// by the words in a name instead of a list of names; the tests hold the groups of the World Bank, IMF, ILO,
// Our World in Data, ADB, WTO and Eurostat, and every country Qt knows.
//
// Qt Core only; any thread. Unit-tested by tests/tst_country_groups.cpp.

#include <QString>

namespace fincept::services::country_groups {

/// "World", "Asia and the Pacific", "OECD members", "Europe (excl. EU-27)", "Low & middle income", "EA20".
/// Of names that sound like one, South Africa is a country.
bool is_country_group(const QString& name);

/// The whole that all others are parts of: "World", "WEOWORLD", "All countries", "Total".
bool is_world(const QString& name);

/// The IMF names groups by codes: "ADVEC" -> "Advanced economies". Empty for any other text.
QString imf_group_name(const QString& code);

/// `text`, a code or a name in the spelling of whatever source ("KOR", "Korea, Rep.", "Republic of Korea"),
/// is the country with these codes and this English name. Knows the spellings of the terminal's markets.
bool is_country(const QString& text, const QString& iso2, const QString& iso3, const QString& english_name);

} // namespace fincept::services::country_groups
