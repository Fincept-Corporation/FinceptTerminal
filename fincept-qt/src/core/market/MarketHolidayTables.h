#pragma once
// Holiday tables of the exchanges whose closures follow no computable rule: lunar and Islamic
// calendars, substitute days set by government notice, typhoons. Included by MarketSessions.cpp only.
//
// 2026 was checked against the days the exchange really traded, 2027 is the published calendar.
// To extend: add the rows of the new year, add the year to kYears, and complete the full-year lists
// in tests/tst_market_sessions.cpp.

#include <QtGlobal>

namespace fincept::core::market::holiday_tables {

constexpr int hm(int hour, int minute) {
    return hour * 60 + minute;
}

constexpr int kClosed = -1;       ///< no session at all
constexpr int kRegularClose = -2; ///< only the open differs

struct FixedDay {
    int y;
    int m;
    int d;
    int close_min;     ///< kClosed, kRegularClose or minutes after local midnight
    const char* name;  ///< English, translated in context "MarketSessions"
    int open_min = -1; ///< a later open than usual; -1 = regular open
};

inline constexpr int kYears[] = {2026, 2027};

// Borsa Istanbul: 2026 and 2027 calendars (notice of 22 December 2026, Annex 3). On the eve of a religious feast
// and of Republic Day trading ends at 12:40.
inline constexpr FixedDay kIstanbul[] = {
    {2026, 1, 1, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "New Year's Day")},
    {2026, 3, 19, hm(12, 40), QT_TRANSLATE_NOOP("MarketSessions", "Eid al-Fitr Eve")},
    {2026, 3, 20, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Eid al-Fitr")},
    {2026, 4, 23, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "National Sovereignty and Children's Day")},
    {2026, 5, 1, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Labour Day")},
    {2026, 5, 19, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Youth and Sports Day")},
    {2026, 5, 26, hm(12, 40), QT_TRANSLATE_NOOP("MarketSessions", "Eid al-Adha Eve")},
    {2026, 5, 27, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Eid al-Adha")},
    {2026, 5, 28, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Eid al-Adha")},
    {2026, 5, 29, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Eid al-Adha")},
    {2026, 7, 15, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Democracy and National Unity Day")},
    {2026, 10, 28, hm(12, 40), QT_TRANSLATE_NOOP("MarketSessions", "Republic Day Eve")},
    {2026, 10, 29, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Republic Day")},
    {2027, 1, 1, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "New Year's Day")},
    {2027, 3, 8, hm(12, 40), QT_TRANSLATE_NOOP("MarketSessions", "Eid al-Fitr Eve")},
    {2027, 3, 9, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Eid al-Fitr")},
    {2027, 3, 10, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Eid al-Fitr")},
    {2027, 3, 11, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Eid al-Fitr")},
    {2027, 4, 23, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "National Sovereignty and Children's Day")},
    {2027, 5, 17, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Eid al-Adha")},
    {2027, 5, 18, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Eid al-Adha")},
    {2027, 5, 19, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Youth and Sports Day")},
    {2027, 7, 15, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Democracy and National Unity Day")},
    {2027, 8, 30, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Victory Day")},
    {2027, 10, 28, hm(12, 40), QT_TRANSLATE_NOOP("MarketSessions", "Republic Day Eve")},
    {2027, 10, 29, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Republic Day")},
};

// SGX: Ministry of Manpower lists 2026 and 2027. Half days on the eves of New Year, Lunar New Year and Christmas
// (12:00).
inline constexpr FixedDay kSingapore[] = {
    {2026, 1, 1, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "New Year's Day")},
    {2026, 2, 16, hm(12, 0), QT_TRANSLATE_NOOP("MarketSessions", "Lunar New Year's Eve")},
    {2026, 2, 17, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Lunar New Year")},
    {2026, 2, 18, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Lunar New Year")},
    {2026, 4, 3, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Good Friday")},
    {2026, 5, 1, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Labour Day")},
    {2026, 5, 27, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Eid al-Adha")},
    {2026, 6, 1, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Vesak Day")},
    {2026, 8, 10, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "National Day")},
    {2026, 11, 9, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Deepavali")},
    {2026, 12, 24, hm(12, 0), QT_TRANSLATE_NOOP("MarketSessions", "Christmas Eve")},
    {2026, 12, 25, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Christmas Day")},
    {2026, 12, 31, hm(12, 0), QT_TRANSLATE_NOOP("MarketSessions", "New Year's Eve")},
    {2027, 1, 1, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "New Year's Day")},
    {2027, 2, 5, hm(12, 0), QT_TRANSLATE_NOOP("MarketSessions", "Lunar New Year's Eve")},
    {2027, 2, 8, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Lunar New Year")},
    {2027, 3, 10, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Eid al-Fitr")},
    {2027, 3, 26, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Good Friday")},
    {2027, 5, 17, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Eid al-Adha")},
    {2027, 5, 20, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Vesak Day")},
    {2027, 8, 9, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "National Day")},
    {2027, 10, 28, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Deepavali")},
    {2027, 12, 24, hm(12, 0), QT_TRANSLATE_NOOP("MarketSessions", "Christmas Eve")},
    {2027, 12, 31, hm(12, 0), QT_TRANSLATE_NOOP("MarketSessions", "New Year's Eve")},
};

// KRX: closures of 2026 as traded; 2027 from the government's calendar notice of 29 June 2026 plus the year-end
// closing. The first trading day of the year opens at 10:00, and the day of the college entrance exam runs 10:00-16:30.
inline constexpr FixedDay kKorea[] = {
    {2026, 1, 1, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "New Year's Day")},
    {2026, 1, 2, kRegularClose, QT_TRANSLATE_NOOP("MarketSessions", "First Trading Day of the Year"), hm(10, 0)},
    {2026, 2, 16, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Lunar New Year")},
    {2026, 2, 17, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Lunar New Year")},
    {2026, 2, 18, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Lunar New Year")},
    {2026, 3, 2, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Independence Movement Day")},
    {2026, 5, 1, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Labour Day")},
    {2026, 5, 5, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Children's Day")},
    {2026, 5, 25, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Birthday of the Buddha")},
    {2026, 6, 3, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Local Elections")},
    {2026, 7, 17, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Constitution Day")},
    {2026, 8, 17, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Liberation Day")},
    {2026, 9, 24, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Chuseok")},
    {2026, 9, 25, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Chuseok")},
    {2026, 10, 5, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "National Foundation Day")},
    {2026, 10, 9, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Hangeul Day")},
    {2026, 11, 19, hm(16, 30), QT_TRANSLATE_NOOP("MarketSessions", "College Entrance Exam Day"), hm(10, 0)},
    {2026, 12, 25, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Christmas Day")},
    {2026, 12, 31, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Year-End Closing")},
    {2027, 1, 1, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "New Year's Day")},
    {2027, 1, 4, kRegularClose, QT_TRANSLATE_NOOP("MarketSessions", "First Trading Day of the Year"), hm(10, 0)},
    {2027, 2, 8, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Lunar New Year")},
    {2027, 2, 9, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Lunar New Year")},
    {2027, 3, 1, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Independence Movement Day")},
    {2027, 5, 3, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Labour Day")},
    {2027, 5, 5, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Children's Day")},
    {2027, 5, 13, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Birthday of the Buddha")},
    {2027, 7, 19, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Constitution Day")},
    {2027, 8, 16, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Liberation Day")},
    {2027, 9, 14, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Chuseok")},
    {2027, 9, 15, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Chuseok")},
    {2027, 9, 16, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Chuseok")},
    {2027, 10, 4, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "National Foundation Day")},
    {2027, 10, 11, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Hangeul Day")},
    {2027, 11, 18, hm(16, 30), QT_TRANSLATE_NOOP("MarketSessions", "College Entrance Exam Day"), hm(10, 0)},
    {2027, 12, 27, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Christmas Day")},
    {2027, 12, 31, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Year-End Closing")},
};

// TWSE / TPEx: holiday schedules 2026 and 2027. In 2026 the market also closed for two typhoons (10 July, 23 October).
inline constexpr FixedDay kTaiwan[] = {
    {2026, 1, 1, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "New Year's Day")},
    {2026, 2, 12, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Lunar New Year")},
    {2026, 2, 13, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Lunar New Year")},
    {2026, 2, 16, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Lunar New Year")},
    {2026, 2, 17, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Lunar New Year")},
    {2026, 2, 18, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Lunar New Year")},
    {2026, 2, 19, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Lunar New Year")},
    {2026, 2, 20, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Lunar New Year")},
    {2026, 2, 27, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Peace Memorial Day")},
    {2026, 4, 3, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Children's Day")},
    {2026, 4, 6, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Tomb Sweeping Day")},
    {2026, 5, 1, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Labour Day")},
    {2026, 6, 19, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Dragon Boat Festival")},
    {2026, 7, 10, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Typhoon Closure")},
    {2026, 9, 25, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Mid-Autumn Festival")},
    {2026, 9, 28, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Teachers' Day")},
    {2026, 10, 9, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "National Day")},
    {2026, 10, 23, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Typhoon Closure")},
    {2026, 10, 26, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Taiwan Restoration Day")},
    {2026, 12, 25, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Constitution Day")},
    {2027, 1, 1, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "New Year's Day")},
    {2027, 2, 2, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Lunar New Year")},
    {2027, 2, 3, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Lunar New Year")},
    {2027, 2, 4, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Lunar New Year")},
    {2027, 2, 5, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Lunar New Year")},
    {2027, 2, 8, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Lunar New Year")},
    {2027, 2, 9, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Lunar New Year")},
    {2027, 2, 10, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Lunar New Year")},
    {2027, 3, 1, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Peace Memorial Day")},
    {2027, 4, 5, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Tomb Sweeping Day")},
    {2027, 4, 6, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Children's Day")},
    {2027, 4, 30, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Labour Day")},
    {2027, 6, 9, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Dragon Boat Festival")},
    {2027, 9, 15, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Mid-Autumn Festival")},
    {2027, 9, 28, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Teachers' Day")},
    {2027, 10, 11, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "National Day")},
    {2027, 10, 25, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Taiwan Restoration Day")},
    {2027, 12, 24, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Constitution Day")},
    {2027, 12, 31, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "New Year's Day")},
};

// IDX: closures of 2026 as traded; 2027 from announcement Peng-00169/BEI.POP/09-2026.
inline constexpr FixedDay kIndonesia[] = {
    {2026, 1, 1, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "New Year's Day")},
    {2026, 1, 16, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Isra Mi'raj")},
    {2026, 2, 16, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Lunar New Year")},
    {2026, 2, 17, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Lunar New Year")},
    {2026, 3, 18, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Nyepi")},
    {2026, 3, 19, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Nyepi")},
    {2026, 3, 20, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Eid al-Fitr")},
    {2026, 3, 23, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Eid al-Fitr")},
    {2026, 3, 24, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Eid al-Fitr")},
    {2026, 4, 3, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Good Friday")},
    {2026, 5, 1, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Labour Day")},
    {2026, 5, 14, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Ascension Day")},
    {2026, 5, 15, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Ascension Day")},
    {2026, 5, 27, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Eid al-Adha")},
    {2026, 5, 28, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Eid al-Adha")},
    {2026, 6, 1, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Pancasila Day")},
    {2026, 6, 16, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Islamic New Year")},
    {2026, 8, 17, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Independence Day")},
    {2026, 8, 25, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Birthday of the Prophet Muhammad")},
    {2026, 12, 24, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Christmas Eve")},
    {2026, 12, 25, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Christmas Day")},
    {2026, 12, 31, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Market Holiday")},
    {2027, 1, 1, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "New Year's Day")},
    {2027, 1, 5, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Isra Mi'raj")},
    {2027, 2, 5, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Lunar New Year")},
    {2027, 3, 8, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Nyepi")},
    {2027, 3, 9, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Eid al-Fitr")},
    {2027, 3, 10, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Eid al-Fitr")},
    {2027, 3, 11, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Eid al-Fitr")},
    {2027, 3, 12, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Eid al-Fitr")},
    {2027, 3, 15, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Eid al-Fitr")},
    {2027, 3, 25, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Good Friday")},
    {2027, 3, 26, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Good Friday")},
    {2027, 5, 6, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Ascension Day")},
    {2027, 5, 17, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Eid al-Adha")},
    {2027, 5, 18, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Eid al-Adha")},
    {2027, 5, 19, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Vesak Day")},
    {2027, 5, 20, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Vesak Day")},
    {2027, 6, 1, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Pancasila Day")},
    {2027, 8, 17, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Independence Day")},
    {2027, 12, 24, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Christmas Eve")},
    {2027, 12, 31, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Market Holiday")},
};

// HOSE / HNX: closures of 2026 as traded; 2027 from Government Office letter 10065/VPCP-KGVX (Tet, National Day) and
// the Labour Code (public holidays that fall on a weekend move to the next weekday).
inline constexpr FixedDay kVietnam[] = {
    {2026, 1, 1, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "New Year's Day")},
    {2026, 1, 2, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "New Year's Day")},
    {2026, 2, 16, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Lunar New Year")},
    {2026, 2, 17, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Lunar New Year")},
    {2026, 2, 18, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Lunar New Year")},
    {2026, 2, 19, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Lunar New Year")},
    {2026, 2, 20, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Lunar New Year")},
    {2026, 4, 27, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Hung Kings' Commemoration Day")},
    {2026, 4, 30, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Reunification Day")},
    {2026, 5, 1, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Labour Day")},
    {2026, 8, 31, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "National Day")},
    {2026, 9, 1, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "National Day")},
    {2026, 9, 2, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "National Day")},
    {2026, 11, 24, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Vietnam Culture Day")},
    {2027, 1, 1, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "New Year's Day")},
    {2027, 2, 4, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Lunar New Year")},
    {2027, 2, 5, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Lunar New Year")},
    {2027, 2, 8, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Lunar New Year")},
    {2027, 2, 9, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Lunar New Year")},
    {2027, 2, 10, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Lunar New Year")},
    {2027, 4, 16, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Hung Kings' Commemoration Day")},
    {2027, 4, 30, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Reunification Day")},
    {2027, 5, 3, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Labour Day")},
    {2027, 9, 2, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "National Day")},
    {2027, 9, 3, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "National Day")},
    {2027, 11, 24, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Vietnam Culture Day")},
};

// Bursa Malaysia: closures of 2026 as traded; 2027 from the federal list (Kuala Lumpur, Sunday holidays move to
// Monday).
inline constexpr FixedDay kMalaysia[] = {
    {2026, 1, 1, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "New Year's Day")},
    {2026, 2, 2, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Thaipusam")},
    {2026, 2, 17, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Lunar New Year")},
    {2026, 2, 18, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Lunar New Year")},
    {2026, 3, 20, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Eid al-Fitr")},
    {2026, 3, 23, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Eid al-Fitr")},
    {2026, 5, 1, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Labour Day")},
    {2026, 5, 27, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Eid al-Adha")},
    {2026, 6, 1, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "King's Birthday")},
    {2026, 6, 2, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Vesak Day")},
    {2026, 6, 17, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Islamic New Year")},
    {2026, 8, 25, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Birthday of the Prophet Muhammad")},
    {2026, 8, 31, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "National Day")},
    {2026, 9, 16, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Malaysia Day")},
    {2026, 11, 9, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Deepavali")},
    {2026, 12, 25, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Christmas Day")},
    {2027, 1, 1, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "New Year's Day")},
    {2027, 1, 22, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Thaipusam")},
    {2027, 2, 1, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Federal Territory Day")},
    {2027, 2, 8, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Lunar New Year")},
    {2027, 2, 24, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Nuzul Al-Quran")},
    {2027, 3, 10, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Eid al-Fitr")},
    {2027, 3, 11, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Eid al-Fitr")},
    {2027, 5, 17, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Eid al-Adha")},
    {2027, 5, 20, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Vesak Day")},
    {2027, 6, 7, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "King's Birthday")},
    {2027, 6, 8, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Islamic New Year")},
    {2027, 8, 16, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Birthday of the Prophet Muhammad")},
    {2027, 8, 31, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "National Day")},
    {2027, 9, 16, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Malaysia Day")},
    {2027, 10, 28, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Deepavali")},
};

// Moscow Exchange, main session: the exchange's trading calendar 2026 and 2027. On most of these days a short extra
// session runs with weekend rules; it is not modelled, like the Saturday and Sunday sessions.
inline constexpr FixedDay kMoscow[] = {
    {2026, 1, 1, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "New Year's Day")},
    {2026, 1, 2, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "New Year's Day")},
    {2026, 1, 7, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Orthodox Christmas")},
    {2026, 2, 23, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Defender of the Fatherland Day")},
    {2026, 5, 1, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Labour Day")},
    {2026, 6, 12, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Russia Day")},
    {2026, 11, 4, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Unity Day")},
    {2026, 12, 31, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "New Year's Eve")},
    {2027, 1, 1, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "New Year's Day")},
    {2027, 1, 7, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Orthodox Christmas")},
    {2027, 2, 23, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Defender of the Fatherland Day")},
    {2027, 3, 8, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "International Women's Day")},
    {2027, 11, 4, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "Unity Day")},
    {2027, 12, 31, kClosed, QT_TRANSLATE_NOOP("MarketSessions", "New Year's Eve")},
};

} // namespace fincept::core::market::holiday_tables
