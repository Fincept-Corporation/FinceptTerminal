// VenueRules — see the header. Every figure below was read in the exchange's rule book, a tax law or
// the source named for it in docs/COUNTRY_COVERAGE.md, and the lots, steps and limits were then
// compared with three months of closing prices. A rule starts on the first day it is known to have
// been in force; before that the answer is "unknown".

#include "core/market/VenueRules.h"

#include "core/market/MarketSessions.h"

#include <QStringList>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>

namespace fincept::core::market {
namespace {

using VrKind = Listing::Kind;

constexpr double kVrTop = std::numeric_limits<double>::infinity();

// First day of the price comparison: rules that are in force today, but whose start is not known.
constexpr int kVrSeen = 20260928;

int vr_ymd(const QDate& d) {
    return d.year() * 10000 + d.month() * 100 + d.day();
}

bool vr_same(double a, double b) {
    return std::fabs(a - b) <= 1e-9 * std::max({1.0, std::fabs(a), std::fabs(b)});
}

// ── The share ────────────────────────────────────────────────────────────────

struct VrRef {
    const Venue* venue = nullptr; // nullptr: not covered
    QString id;
    QString code; // without the suffix
    VrKind kind = VrKind::Unknown;

    bool is(const char* venue_id) const { return id == QLatin1String(venue_id); }
    bool china() const { return is("SSE") || is("SZSE"); }
    bool taiwan() const { return is("TWSE") || is("TPEX"); }
    bool vietnam() const { return is("HOSE") || is("HNX") || is("UPCOM"); }
    bool star() const {
        return is("SSE") && (code.startsWith(QLatin1String("688")) || code.startsWith(QLatin1String("689")));
    }
    bool chinext() const { return is("SZSE") && code.startsWith(QLatin1String("30")); }
};

VrRef vr_read(const Listing& l) {
    VrRef r;
    const Venue* v = venue_for_symbol(l.symbol, l.exchange);
    if (!v || v->kind != VenueKind::Equity)
        return r;
    r.code = l.symbol.trimmed().toUpper();
    r.code = r.code.mid(r.code.indexOf(QLatin1Char(':')) + 1);
    if (const auto dot = r.code.lastIndexOf(QLatin1Char('.')); dot > 0 && v->suffixes.contains(r.code.mid(dot + 1)))
        r.code.truncate(dot);
    r.id = v->id;
    r.kind = l.kind;
    if (r.china()) {
        // B shares (900…, 200…) trade in dollars under rules of their own.
        const bool fund = r.is("SSE")
                              ? r.code.startsWith(QLatin1Char('5'))
                              : r.code.startsWith(QLatin1String("15")) || r.code.startsWith(QLatin1String("16")) ||
                                    r.code.startsWith(QLatin1String("18"));
        const bool share =
            r.is("SSE") ? r.code.startsWith(QLatin1Char('6')) : r.code.startsWith(QLatin1String("00")) || r.chinext();
        if (!fund && !share)
            return r;
        r.kind = fund ? VrKind::Fund : VrKind::Share;
    } else if (r.taiwan()) {
        if (r.code.startsWith(QLatin1String("00")))
            r.kind = VrKind::Fund;
        else if (r.kind == VrKind::Unknown && !r.code.startsWith(QLatin1Char('0'))) // 02…: notes
            r.kind = VrKind::Share;
    }
    r.venue = v;
    return r;
}

// ── Lots ─────────────────────────────────────────────────────────────────────

struct VrLot {
    const char* venue;
    double share; // 0: differs from share to share
    double fund;
    bool odd_lots; // smaller orders are taken too, in a book or by a dealer of their own
};
constexpr VrLot kVrLots[] = {
    {"SSE", 100, 100, false},   {"SZSE", 100, 100, false},  {"IDX", 100, 100, false},  {"HKEX", 0, 0, true},
    {"TWSE", 1000, 1000, true}, {"TPEX", 1000, 1000, true}, {"HOSE", 100, 100, true},  {"HNX", 100, 100, true},
    {"UPCOM", 100, 100, true},  {"KRX", 1, 1, false},       {"B3", 100, 1, true},      {"TSX", 100, 100, true},
    {"TSXV", 100, 100, true},   {"LSE", 1, 1, false},       {"XETRA", 1, 1, false},    {"PARIS", 1, 1, false},
    {"MILAN", 1, 1, false},     {"BME", 1, 1, false},       {"ISTANBUL", 1, 1, false}, {"MOEX", 0, 0, true},
    {"ASX", 1, 1, false},       {"SGX", 100, 1, true},      {"MYX", 100, 100, true},
};

const VrLot* vr_lot(const VrRef& r) {
    const auto it =
        std::find_if(std::begin(kVrLots), std::end(kVrLots), [&r](const VrLot& x) { return r.is(x.venue); });
    return r.venue && it != std::end(kVrLots) ? it : nullptr;
}

// Singapore: shares above ten dollars that trade in lots of 10 since 5 October 2026. The exchange
// reviews the list every quarter.
constexpr const char* kVrSgxTens = "D05 G07 H02 C07 J36 BN4 O39 K6S S68 U11 V03";

// ── Price steps ──────────────────────────────────────────────────────────────

struct VrBand {
    double below; // prices below this …
    double step;  // … go in this step
};
// clang-format off
constexpr VrBand kVrStepCent[]     = {{kVrTop, 0.01}};
constexpr VrBand kVrStepMil[]      = {{kVrTop, 0.001}};
constexpr VrBand kVrStepOne[]      = {{kVrTop, 1}};
constexpr VrBand kVrStepTen[]      = {{kVrTop, 10}};
constexpr VrBand kVrStepHundred[]  = {{kVrTop, 100}};
constexpr VrBand kVrStepTwentieth[] = {{kVrTop, 0.05}};
constexpr VrBand kVrStepIdx[]      = {{200, 1}, {500, 2}, {2000, 5}, {5000, 10}, {kVrTop, 25}};
constexpr VrBand kVrStepHk2025[]   = {{0.25, 0.001}, {0.5, 0.005}, {20, 0.01}, {50, 0.02}, {100, 0.05}, {200, 0.1},
                                      {500, 0.2}, {1000, 0.5}, {2000, 1}, {5000, 2}, {kVrTop, 5}};
constexpr VrBand kVrStepHk2026[]   = {{0.25, 0.001}, {10, 0.005}, {20, 0.01}, {50, 0.02}, {100, 0.05}, {200, 0.1},
                                      {500, 0.2}, {1000, 0.5}, {2000, 1}, {5000, 2}, {kVrTop, 5}};
constexpr VrBand kVrStepHkFund[]   = {{1, 0.001}, {5, 0.002}, {10, 0.005}, {20, 0.01}, {100, 0.02}, {200, 0.05},
                                      {500, 0.1}, {1000, 0.2}, {2000, 0.5}, {kVrTop, 1}};
constexpr VrBand kVrStepTw[]       = {{10, 0.01}, {50, 0.05}, {100, 0.1}, {500, 0.5}, {1000, 1}, {kVrTop, 5}};
constexpr VrBand kVrStepTw2027[]   = {{10, 0.01}, {50, 0.05}, {100, 0.1}, {500, 0.5}, {kVrTop, 1}};
constexpr VrBand kVrStepTwFund[]   = {{50, 0.01}, {kVrTop, 0.05}};
constexpr VrBand kVrStepHose[]     = {{10000, 10}, {50000, 50}, {kVrTop, 100}};
constexpr VrBand kVrStepKrx[]      = {{2000, 1}, {5000, 5}, {20000, 10}, {50000, 50}, {200000, 100}, {500000, 500},
                                      {kVrTop, 1000}};
constexpr VrBand kVrStepKrxFund[]  = {{2000, 1}, {kVrTop, 5}};
constexpr VrBand kVrStepCanada[]   = {{0.5, 0.005}, {kVrTop, 0.01}};
constexpr VrBand kVrStepIst[]      = {{20, 0.01}, {50, 0.02}, {100, 0.05}, {250, 0.1}, {500, 0.25}, {1000, 0.5},
                                      {2500, 1}, {kVrTop, 2.5}};
constexpr VrBand kVrStepIstFund[]  = {{50, 0.01}, {100, 0.02}, {250, 0.05}, {500, 0.1}, {1000, 0.25}, {2500, 0.5},
                                      {kVrTop, 1}};
constexpr VrBand kVrStepAsx[]      = {{0.1, 0.001}, {2, 0.005}, {kVrTop, 0.01}};
constexpr VrBand kVrStepSgx[]      = {{0.2, 0.001}, {1, 0.005}, {kVrTop, 0.01}};
constexpr VrBand kVrStepMyx[]      = {{1, 0.005}, {10, 0.01}, {100, 0.02}, {kVrTop, 0.1}};
constexpr VrBand kVrStepMyxFund[]  = {{1, 0.001}, {3, 0.005}, {kVrTop, 0.01}};
// The two finest of the six steps in the European table (RTS 11, liquidity bands 6 and 5). Which one
// a share has depends on how often it trades; the four others are multiples of one of these.
constexpr VrBand kVrStepEurope[]   = {{1, 0.0001}, {2, 0.0002}, {5, 0.0005}, {10, 0.001}, {20, 0.002}, {50, 0.005},
                                      {100, 0.01}, {200, 0.02}, {500, 0.05}, {1000, 0.1}, {2000, 0.2}, {5000, 0.5},
                                      {10000, 1}, {20000, 2}, {50000, 5}, {kVrTop, 10}};
constexpr VrBand kVrStepEurope5[]  = {{0.5, 0.0001}, {1, 0.0002}, {2, 0.0005}, {5, 0.001}, {10, 0.002}, {20, 0.005},
                                      {50, 0.01}, {100, 0.02}, {200, 0.05}, {500, 0.1}, {1000, 0.2}, {2000, 0.5},
                                      {5000, 1}, {10000, 2}, {20000, 5}, {50000, 10}, {kVrTop, 20}};
// clang-format on

enum class VrRole : quint8 {
    Step,   // the step
    Other,  // a step some shares or funds there have instead
    Finest, // no share has a finer one, but which one it has is not known
};
struct VrSteps {
    const char* venue;
    VrKind kind;
    int from;
    VrRole role;
    bool closed; // a price of exactly `below` still belongs to the band (Hong Kong)
    const VrBand* bands;
    int count;
};
template <std::size_t N>
constexpr VrSteps vr_steps(const char* venue, VrKind kind, int from, const VrBand (&bands)[N],
                           VrRole role = VrRole::Step, bool closed = false) {
    return {venue, kind, from, role, closed, bands, int(N)};
}
// Of several rows for the same venue, kind and role the last one that has started counts.
constexpr VrSteps kVrSteps[] = {
    vr_steps("SSE", VrKind::Share, 20260706, kVrStepCent),
    vr_steps("SSE", VrKind::Fund, 20260706, kVrStepMil),
    vr_steps("SZSE", VrKind::Share, 20260706, kVrStepCent),
    vr_steps("SZSE", VrKind::Fund, 20260706, kVrStepMil),
    vr_steps("IDX", VrKind::Share, kVrSeen, kVrStepIdx),
    vr_steps("IDX", VrKind::Fund, 20260422, kVrStepOne),
    vr_steps("HKEX", VrKind::Share, 20250804, kVrStepHk2025, VrRole::Step, true),
    vr_steps("HKEX", VrKind::Share, 20260803, kVrStepHk2026, VrRole::Step, true),
    vr_steps("HKEX", VrKind::Fund, kVrSeen, kVrStepHkFund, VrRole::Step, true),
    vr_steps("HKEX", VrKind::Fund, kVrSeen, kVrStepTwentieth, VrRole::Other), // 48 bond and money funds
    vr_steps("TWSE", VrKind::Share, 20050301, kVrStepTw),
    vr_steps("TWSE", VrKind::Share, 20270705, kVrStepTw2027),
    vr_steps("TWSE", VrKind::Fund, kVrSeen, kVrStepTwFund),
    vr_steps("TPEX", VrKind::Share, 20050301, kVrStepTw),
    vr_steps("TPEX", VrKind::Share, 20270705, kVrStepTw2027),
    vr_steps("TPEX", VrKind::Fund, kVrSeen, kVrStepTwFund),
    vr_steps("HOSE", VrKind::Share, kVrSeen, kVrStepHose),
    vr_steps("HOSE", VrKind::Fund, kVrSeen, kVrStepTen),
    // The shares listed in Hanoi moved to Ho Chi Minh City on 28 December 2026.
    vr_steps("HNX", VrKind::Share, kVrSeen, kVrStepHundred),
    vr_steps("HNX", VrKind::Share, 20261228, kVrStepHose),
    vr_steps("UPCOM", VrKind::Share, kVrSeen, kVrStepHundred),
    vr_steps("KRX", VrKind::Share, 20230125, kVrStepKrx),
    vr_steps("KRX", VrKind::Fund, 20240101, kVrStepKrxFund),
    vr_steps("B3", VrKind::Share, kVrSeen, kVrStepCent),
    vr_steps("B3", VrKind::Fund, kVrSeen, kVrStepCent),
    vr_steps("TSX", VrKind::Share, 20120224, kVrStepCanada),
    vr_steps("TSX", VrKind::Fund, 20120224, kVrStepCanada),
    vr_steps("TSXV", VrKind::Share, 20120402, kVrStepCanada),
    vr_steps("TSXV", VrKind::Fund, 20120402, kVrStepCanada),
    vr_steps("ISTANBUL", VrKind::Share, 20231106, kVrStepIst),
    vr_steps("ISTANBUL", VrKind::Fund, 20231106, kVrStepIstFund),
    vr_steps("ASX", VrKind::Share, 20240219, kVrStepAsx),
    vr_steps("ASX", VrKind::Fund, 20240219, kVrStepAsx),
    vr_steps("SGX", VrKind::Share, 20260715, kVrStepSgx),
    vr_steps("SGX", VrKind::Fund, 20260715, kVrStepMil),
    vr_steps("MYX", VrKind::Share, 20090803, kVrStepMyx),
    vr_steps("MYX", VrKind::Fund, kVrSeen, kVrStepMyxFund),
    vr_steps("MYX", VrKind::Fund, kVrSeen, kVrStepMil, VrRole::Other), // bond funds
    vr_steps("LSE", VrKind::Share, 20180103, kVrStepEurope, VrRole::Finest),
    vr_steps("LSE", VrKind::Share, 20180103, kVrStepEurope5, VrRole::Other),
    vr_steps("XETRA", VrKind::Share, 20180103, kVrStepEurope, VrRole::Finest),
    vr_steps("XETRA", VrKind::Share, 20180103, kVrStepEurope5, VrRole::Other),
    vr_steps("PARIS", VrKind::Share, 20180103, kVrStepEurope, VrRole::Finest),
    vr_steps("PARIS", VrKind::Share, 20180103, kVrStepEurope5, VrRole::Other),
    vr_steps("MILAN", VrKind::Share, 20180103, kVrStepEurope, VrRole::Finest),
    vr_steps("MILAN", VrKind::Share, 20180103, kVrStepEurope5, VrRole::Other),
    vr_steps("BME", VrKind::Share, 20180103, kVrStepEurope, VrRole::Finest),
    vr_steps("BME", VrKind::Share, 20180103, kVrStepEurope5, VrRole::Other),
};

/// 0: no such row on that day.
double vr_step(const VrRef& r, VrKind kind, VrRole role, double price, int day) {
    const VrSteps* best = nullptr;
    for (const VrSteps& s : kVrSteps)
        if (s.kind == kind && s.role == role && s.from <= day && r.is(s.venue))
            best = &s;
    if (!best || !r.venue)
        return 0;
    for (int i = 0; i < best->count; ++i) {
        const VrBand& b = best->bands[i];
        if (price < b.below && !vr_same(price, b.below))
            return b.step;
        if (best->closed && vr_same(price, b.below))
            return b.step;
    }
    return best->bands[best->count - 1].step;
}

// Quotes arrive as 32-bit floats (1243.880005): that much noise is no other price.
bool vr_on_grid(double price, double step) {
    const double n = price / step;
    return std::fabs(n - std::round(n)) <= std::clamp(n * 1.2e-7, 1e-6, 0.05);
}

double vr_tidy(double price) {
    return std::round(price * 1e6) / 1e6;
}
double vr_floor_to(double price, double step) {
    return step > 0 ? vr_tidy(std::floor(price / step + 1e-7) * step) : price;
}
double vr_ceil_to(double price, double step) {
    return step > 0 ? vr_tidy(std::ceil(price / step - 1e-7) * step) : price;
}

// ── Daily limits ─────────────────────────────────────────────────────────────

struct VrLimit {
    const char* venue;
    int from;
    int to;
    double above; // for reference prices above this …
    double up;    // percent; an amount when negative
    double down;
    bool share_certain;
    bool fund_certain;
};
// The last matching row counts. China's 20 % boards are handled in day_limits().
constexpr VrLimit kVrLimits[] = {
    {"SSE", 20260706, 99991231, 0, 10, 10, true, false}, // funds on 20 % shares: 20 %
    {"SZSE", 20260706, 99991231, 0, 10, 10, true, false},
    // Jakarta: the special monitoring and acceleration boards have limits of their own.
    {"IDX", 20260928, 20261018, 0, -1, -1, false, false},
    {"IDX", 20260928, 20261018, 10, 35, 15, false, false},
    {"IDX", 20260928, 20261018, 200, 25, 15, false, false},
    {"IDX", 20260928, 20261018, 5000, 20, 15, false, false},
    {"IDX", 20261019, 20270630, 0, -1, -1, false, false},
    {"IDX", 20261020, 20270630, 10, 35, -1, false, false},
    {"IDX", 20261019, 20261019, 10, 35, 7, false, false},
    {"IDX", 20261019, 20270630, 14, 35, 7, false, false},
    {"IDX", 20261019, 20270630, 200, 25, 7, false, false},
    {"IDX", 20261019, 20270630, 5000, 20, 7, false, false},
    {"TWSE", 20150601, 99991231, 0, 10, 10, true, false},  // funds on foreign shares have none, 2x funds 20 %
    {"TPEX", 20150601, 99991231, 0, 10, 10, false, false}, // nor has the emerging stock board
    {"HOSE", 20260928, 99991231, 0, 7, 7, true, true},
    {"HNX", 20260928, 20261227, 0, 10, 10, true, true},
    {"HNX", 20261228, 99991231, 0, 7, 7, true, true},
    {"UPCOM", 20260928, 99991231, 0, 15, 15, false, false}, // of the average price, not of the close
    {"KRX", 20150615, 99991231, 0, 30, 30, true, false},    // 2x funds: 60 %
    {"ISTANBUL", 20201001, 99991231, 0, 10, 10, true, true},
    {"MYX", 20210531, 99991231, 0, -0.3, -0.3, true, true},
    {"MYX", 20210531, 99991231, 0.9999, 30, 30, true, true},
};
constexpr const char* kVrNoLimit = "HKEX LSE XETRA PARIS MILAN BME B3 TSX TSXV ASX SGX";

// ── Settlement ───────────────────────────────────────────────────────────────

struct VrSettle {
    const char* venue;
    int from;
    int days;
};
constexpr VrSettle kVrSettle[] = {
    {"SSE", 20260706, 1},   {"SZSE", 20260706, 1},  {"IDX", 20260615, 2},   {"HKEX", 20250804, 2},
    {"TWSE", kVrSeen, 2},   {"TPEX", kVrSeen, 2},   {"HOSE", kVrSeen, 2},   {"HNX", kVrSeen, 2},
    {"UPCOM", kVrSeen, 2},  {"KRX", kVrSeen, 2},    {"B3", 20250801, 2},    {"TSX", 20240527, 1},
    {"TSXV", 20240527, 1},  {"LSE", 20180103, 2},   {"LSE", 20271011, 1},   {"XETRA", 20180103, 2},
    {"XETRA", 20271011, 1}, {"PARIS", 20180103, 2}, {"PARIS", 20271011, 1}, {"MILAN", 20180103, 2},
    {"MILAN", 20271011, 1}, {"BME", 20180103, 2},   {"BME", 20271011, 1},   {"ISTANBUL", 20231106, 2},
    {"MOEX", 20230731, 1},  {"ASX", 20240219, 2},   {"SGX", kVrSeen, 2},    {"MYX", 20210531, 2},
};

QDate vr_trading_days_later(const Venue& venue, QDate day, int count) {
    for (int guard = 0; count > 0 && guard < 60; ++guard) {
        day = day.addDays(1);
        if (is_trading_day(venue, day))
            --count;
    }
    return count > 0 ? QDate() : day;
}

// ── Taxed companies ──────────────────────────────────────────────────────────
// The lists of the French and Spanish tax offices, by the year the trade settles in; new ones come
// every December. Italy publishes the companies that are exempt because they are small, without
// tickers; the ones seated abroad are here.

constexpr const char* kVrParis =
    "74SW ABVX AC ACA ADP AF AI AKE ALO ALTA AM AMUN ANTIN ARG ARTO ATE AYV BB BIM BN BNP BOL BVI CA CAP CARM CBDG "
    "CDI CLARI COFA COV COVH CS DEC DG DIM DSY EDEN EL ELEC ELIS EMEIS EN ENGI ETL EXA EXENS FDJU FGR FII FMONC FR "
    "FRVIA GET GFC GLE GTT HO ICAD IDL IPN IPS ITP KER LI LOUP LR MC MF ML MMB MMT NEX NK ODET OPM OR ORA OVH PEUG "
    "PLNW PUB RBT RCO RF RI RMS RNO RUI RXL SAF SAN SCR SGO SK SOP SPIE STF SU SW TEP TFI TKO TRI TTE URW VCT VIE VIL "
    "VIRP VIV VK VRLA VU";
constexpr const char* kVrParis2026 = "WAVE ERA NRO CDA LTA MERY TKTT";
constexpr const char* kVrParis2027 = "FREY NANO MEDCL VETO MAU DBG SOI";
constexpr const char* kVrMadrid = "ITX SAN IBE BBVA CABK AENA ELE AMS NTGY IAG ACS TEF REP CLNX SAB MAP BKT EDPR ANA "
                                  "RED IDR MRL ANE UNI GRF GRF-P FCC "
                                  "FDR LOG ENG CIE COL ROVI SCYR ACX VID EBRO ALM PUIG ENO VIS CIRSA TRE SLR GRE CMO "
                                  "CAF HOME DIA MVC GEST MEL IMC PSG "
                                  "FAE RLIA PHM LDA A3M AEDAS";
constexpr const char* kVrMadrid2026 = "GCO";
constexpr const char* kVrMadrid2027 = "DIGIS ART";
constexpr const char* kVrMilanAbroad = "RACE STMMI TEN CPR STLAM IVG BRE CEM MFEA MFEB ARIS DIS";

bool vr_listed(const char* list, const QString& code) {
    return QLatin1String(list).contains(code) && QString::fromLatin1(list).split(QLatin1Char(' ')).contains(code);
}

struct VrTaxed {
    bool taxed = true;
    bool certain = false;
};
VrTaxed vr_taxed(const VrRef& r, const Listing& l, int year) {
    if (r.kind == VrKind::Fund)
        return {false, true};
    if (l.taxed)
        return {*l.taxed, true};
    const bool known_year = year == 2026 || year == 2027;
    if (r.is("PARIS"))
        return {vr_listed(kVrParis, r.code) || vr_listed(year < 2027 ? kVrParis2026 : kVrParis2027, r.code),
                known_year};
    if (r.is("BME"))
        return {vr_listed(kVrMadrid, r.code) || vr_listed(year < 2027 ? kVrMadrid2026 : kVrMadrid2027, r.code),
                known_year};
    if (r.is("MILAN") && vr_listed(kVrMilanAbroad, r.code))
        return {false, true};
    return {true, false};
}

} // namespace

// ── Size ─────────────────────────────────────────────────────────────────────

std::optional<BoardLot> board_lot(const Listing& listing, double last_price) {
    const VrRef r = vr_read(listing);
    const VrLot* row = vr_lot(r);
    if (!row)
        return std::nullopt;
    if (listing.lot > 0)
        return BoardLot{listing.lot, listing.lot};
    if (r.star())
        return BoardLot{200, 1};
    if (r.is("TSX") || r.is("TSXV")) {
        if (!(last_price > 0))
            return std::nullopt;
        const double lot = last_price >= 1 ? 100 : last_price >= 0.1 ? 500 : 1000;
        return BoardLot{lot, lot};
    }
    if (r.is("SGX") && r.kind != VrKind::Fund && vr_listed(kVrSgxTens, r.code))
        return BoardLot{10, 10};
    const double lot = r.kind == VrKind::Fund ? row->fund : row->share;
    if (!(lot > 0))
        return std::nullopt;
    return BoardLot{lot, lot};
}

OrderFit quantity_fits(const Listing& listing, bool buy, double quantity, double held, double last_price) {
    const VrRef r = vr_read(listing);
    const VrLot* row = vr_lot(r);
    if (!row)
        return OrderFit::Unknown;
    if (!(quantity > 0) || std::floor(quantity) != quantity)
        return OrderFit::Refused;
    if (r.is("ASX") && buy && !(held > 0) && last_price > 0 && quantity * last_price < 500)
        return OrderFit::Refused;
    const auto lot = board_lot(listing, last_price);
    if (!lot)
        return OrderFit::Unknown;
    const double rest = std::fmod(quantity, lot->step);
    if (quantity >= lot->minimum && rest == 0)
        return OrderFit::Fits;
    if (row->odd_lots)
        return OrderFit::OddLot;
    if (buy)
        return OrderFit::Refused;
    if (held < quantity)
        return OrderFit::Unknown; // how many are held was not said
    const bool whole_rest = r.star() ? quantity == held : rest == std::fmod(held, lot->step);
    if (!whole_rest)
        return OrderFit::Refused;
    return r.china() ? OrderFit::Fits : OrderFit::OddLot;
}

// ── Price ────────────────────────────────────────────────────────────────────

std::optional<double> price_step(const Listing& listing, double price, const QDate& day) {
    if (listing.price_step > 0)
        return listing.price_step;
    const VrRef r = vr_read(listing);
    const double step =
        vr_step(r, r.kind == VrKind::Fund ? VrKind::Fund : VrKind::Share, VrRole::Step, price, vr_ymd(day));
    if (!(step > 0))
        return std::nullopt;
    return step;
}

OrderFit price_fits(const Listing& listing, double price, const QDate& day) {
    if (!(price > 0) || !std::isfinite(price))
        return OrderFit::Refused;
    if (listing.price_step > 0)
        return vr_on_grid(price, listing.price_step) ? OrderFit::Fits : OrderFit::Refused;
    const VrRef r = vr_read(listing);
    const int ymd = vr_ymd(day);
    const VrKind kind = r.kind == VrKind::Fund ? VrKind::Fund : VrKind::Share;
    if (const double finest = vr_step(r, kind, VrRole::Finest, price, ymd); finest > 0) {
        // Funds in Europe can have finer steps than any share.
        const bool possible =
            vr_on_grid(price, finest) || vr_on_grid(price, vr_step(r, kind, VrRole::Other, price, ymd));
        return possible || r.kind == VrKind::Unknown ? OrderFit::Unknown : OrderFit::Refused;
    }
    const double step = vr_step(r, kind, VrRole::Step, price, ymd);
    if (!(step > 0))
        return OrderFit::Unknown;
    if (vr_on_grid(price, step))
        return OrderFit::Fits;
    // Another kind of fund, or a fund the caller did not know to be one, may take it.
    const auto taken = [&](VrKind k, VrRole role) {
        const double other = vr_step(r, k, role, price, ymd);
        return other > 0 && vr_on_grid(price, other);
    };
    if (r.kind != VrKind::Share && (taken(VrKind::Fund, VrRole::Step) || taken(VrKind::Fund, VrRole::Other)))
        return OrderFit::Unknown;
    return OrderFit::Refused;
}

DayLimits day_limits(const Listing& listing, double reference, const QDate& day, double seen_low, double seen_high) {
    DayLimits out;
    const VrRef r = vr_read(listing);
    if (!r.venue || !(reference > 0) || !std::isfinite(reference))
        return out;
    if (vr_listed(kVrNoLimit, r.id)) {
        out.state = DayLimits::State::None;
        return out;
    }
    const int ymd = vr_ymd(day);
    const VrLimit* row = nullptr;
    for (const VrLimit& x : kVrLimits)
        if (x.from <= ymd && ymd <= x.to && reference > x.above && r.is(x.venue))
            row = &x;
    if (!row)
        return out;

    const bool twenty = r.star() || r.chinext();
    const double up = twenty ? 20 : row->up;
    const double down = twenty ? 20 : row->down;
    out.certain = r.kind == VrKind::Share  ? row->share_certain
                  : r.kind == VrKind::Fund ? row->fund_certain
                                           : row->share_certain && row->fund_certain;
    double high = up < 0 ? reference - up : reference * (1 + up / 100);
    double low = down < 0 ? reference + down : reference * (1 - down / 100);
    const VrKind kind = r.kind == VrKind::Fund ? VrKind::Fund : VrKind::Share;
    const auto step_at = [&](double price) {
        return listing.price_step > 0 ? listing.price_step : vr_step(r, kind, VrRole::Step, price, ymd);
    };
    if (r.china()) {
        // Rounded half up, and at least one step from the reference.
        const double step = step_at(reference);
        high = std::max(vr_tidy(std::floor(high / step + 0.5 + 1e-7) * step), vr_tidy(reference + step));
        low = std::min(vr_tidy(std::floor(low / step + 0.5 + 1e-7) * step), vr_tidy(reference - step));
    } else {
        if (r.is("KRX")) {
            const double width = vr_floor_to(reference * up / 100, step_at(reference));
            high = reference + width;
            low = reference - width;
        }
        high = vr_floor_to(high, step_at(high));
        low = vr_ceil_to(low, step_at(low));
    }
    low = std::max(low, step_at(std::max(low, 1e-6)));
    if ((seen_low > 0 && seen_low < low * (1 - 1e-6)) || seen_high > high * (1 + 1e-6))
        return DayLimits{};
    out.state = DayLimits::State::Known;
    out.low = low;
    out.high = high;
    return out;
}

// ── Selling and settlement ───────────────────────────────────────────────────

std::optional<QDateTime> sellable_from(const Listing& listing, const QDateTime& bought_utc) {
    const VrRef r = vr_read(listing);
    if (!vr_lot(r) || !bought_utc.isValid())
        return std::nullopt;
    if (r.china()) {
        // Bond, money, gold and cross-border funds can be sold at once, others cannot.
        if (r.kind == VrKind::Fund)
            return std::nullopt;
        const QDate next = vr_trading_days_later(*r.venue, trading_date(*r.venue, bought_utc), 1);
        return next.isValid() ? std::optional<QDateTime>(session_open_utc(*r.venue, next)) : std::nullopt;
    }
    if (r.vietnam()) {
        const QDate arrives = vr_trading_days_later(*r.venue, trading_date(*r.venue, bought_utc), 2);
        return arrives.isValid()
                   ? std::optional<QDateTime>(QDateTime(arrives, QTime(13, 0), venue_timezone(*r.venue)).toUTC())
                   : std::nullopt;
    }
    return bought_utc;
}

ShortSale short_sale(const Listing& listing) {
    const VrRef r = vr_read(listing);
    if (!vr_lot(r))
        return ShortSale::Unknown;
    return r.vietnam() ? ShortSale::Refused : ShortSale::Borrowed;
}

std::optional<int> settlement_days(const Listing& listing, const QDate& trade_day) {
    const VrRef r = vr_read(listing);
    std::optional<int> days;
    if (r.venue)
        for (const VrSettle& x : kVrSettle)
            if (x.from <= vr_ymd(trade_day) && r.is(x.venue))
                days = x.days;
    return days;
}

std::optional<QDate> settlement_date(const Listing& listing, const QDate& trade_day) {
    const auto days = settlement_days(listing, trade_day);
    if (!days)
        return std::nullopt;
    const QDate d = vr_trading_days_later(*vr_read(listing).venue, trade_day, *days);
    return d.isValid() ? std::optional<QDate>(d) : std::nullopt;
}

// ── Costs ────────────────────────────────────────────────────────────────────

std::optional<VenueCosts> trade_costs(const Listing& listing, const VenueTrade& t) {
    const VrRef r = vr_read(listing);
    if (!vr_lot(r) || !(t.quantity > 0) || !(t.price > 0) || !t.day.isValid())
        return std::nullopt;
    const int day = vr_ymd(t.day);
    // London shares are quoted in pence.
    const double value = t.quantity * t.price / (r.is("LSE") ? 100.0 : 1.0);
    const double same_day = std::clamp(t.same_day, 0.0, t.quantity) / t.quantity; // share of it
    const bool fund = r.kind == VrKind::Fund;
    const auto pct = [value](double percent) { return value * percent / 100.0; };

    VenueCosts c;
    // Where funds are not taxed, a listing that may be one is only taken to be a share.
    c.certain = r.kind != VrKind::Unknown;

    if (r.china() && day >= 20230828) {
        if (!fund) {
            c.tax = t.buy ? 0 : pct(0.05);
            c.clearing = pct(0.001);
        }
        return c;
    }
    if (r.is("IDX") && day >= kVrSeen) {
        // The stamp of Rp10,000 on a day's confirmation above Rp10 million is not a cost of one trade.
        c.exchange = pct(0.018);
        c.clearing = pct(0.022); // clearing 0.009, guarantee fund 0.010, settlement 0.003
        c.vat = pct(0.0033);
        c.tax = t.buy || fund ? 0 : pct(0.1);
        c.certain = c.certain || t.buy;
        return c;
    }
    if (r.is("HKEX") && day >= 20250701) {
        const VrTaxed taxed = vr_taxed(r, listing, 0);
        c.tax = taxed.taxed ? std::ceil(pct(0.1) - 1e-9) : 0; // to the next whole dollar, both sides
        c.certain = c.certain || taxed.certain;
        c.regulator = pct(0.0027) + pct(0.00015);
        c.exchange = pct(0.00565);
        c.clearing = pct(0.0042);
        return c;
    }
    if (r.taiwan() && day >= kVrSeen) {
        if (t.buy) {
            c.certain = true;
        } else if (!fund) {
            const double day_trade = day <= 20271231 ? 0.15 : 0.3;
            c.tax = pct(day_trade) * same_day + pct(0.3) * (1 - same_day);
        } else if (r.code.endsWith(QLatin1Char('B'))) {
            c.certain = day <= 20261231; // bond funds: the exemption from 2027 on was passed, not yet published
        } else {
            c.tax = pct(0.1);
        }
        return c;
    }
    if (r.vietnam() && day >= 20260701) {
        c.tax = t.buy ? 0 : pct(0.1);
        c.certain = t.buy || r.kind == VrKind::Share; // whether funds are taxed is not said anywhere
        return c;
    }
    if (r.is("KRX") && day >= 20260101) {
        c.tax = t.buy || fund ? 0 : pct(0.2);
        c.certain = c.certain || t.buy;
        return c;
    }
    if (r.is("B3") && day >= 20250801) {
        // Without the 0.005 % withheld on sales: a prepayment of the income tax, not a cost.
        c.certain = true;
        const bool from_march = day >= 20270301;
        c.exchange = pct(from_march ? 0.0043 : 0.005);
        c.clearing = from_march ? pct(0.0191) : pct(0.018) * same_day + pct(0.0224) * (1 - same_day);
        c.clearing += pct(0.0026) * (1 - same_day);
        return c;
    }
    if ((r.is("TSX") || r.is("TSXV")) && day >= 20260101) {
        c.certain = true;
        return c;
    }
    if (r.is("LSE") && day >= 20241202) {
        if (fund)
            return c;
        const VrTaxed taxed = vr_taxed(r, listing, 0);
        c.tax = t.buy && taxed.taxed ? pct(0.5) : 0;
        c.regulator = value > 10000 ? 1.5 : 0; // Takeover Panel levy
        c.certain = taxed.certain || (!t.buy && value <= 10000);
        return c;
    }
    if (r.is("XETRA")) {
        c.certain = true;
        return c;
    }
    if (const double rate = r.is("PARIS") && day >= 20250401   ? 0.4
                            : r.is("MILAN") && day >= 20260101 ? 0.2
                            : r.is("BME") && day >= 20210116   ? 0.2
                                                               : 0;
        rate > 0) {
        // On what is left at the end of the day; the list of the year it settles in counts.
        const auto settles = settlement_date(listing, t.day);
        const VrTaxed taxed = vr_taxed(r, listing, settles ? settles->year() : t.day.year());
        c.tax = t.buy && taxed.taxed ? pct(rate) * (1 - same_day) : 0;
        c.certain = taxed.certain || !t.buy;
        return c;
    }
    if (r.is("ISTANBUL") && day >= kVrSeen) {
        c.certain = true;
        c.exchange = pct(0.0025);
        c.vat = t.commission * 0.05;
        return c;
    }
    if (r.is("MOEX") && day >= 20221101) {
        c.certain = true;
        if (!t.resting) {
            c.exchange = std::max(0.01, pct(0.01725));
            c.clearing = std::max(0.01, pct(0.01275));
        }
        return c;
    }
    if (r.is("ASX") && day >= 20010701) {
        c.certain = true;
        return c;
    }
    if (r.is("SGX") && day >= 20240101) {
        c.certain = true;
        c.clearing = pct(0.0325);
        c.exchange = pct(0.0075);
        c.vat = (c.clearing + c.exchange + t.commission) * 0.09;
        return c;
    }
    if (r.is("MYX") && day >= 20230713) {
        c.clearing = std::min(1000.0, pct(0.03));
        if (fund) {
            c.certain = day <= 20281231;
            c.vat = day >= 20251001 ? (t.commission + c.clearing) * 0.08 : 0;
        } else {
            c.tax = std::min(1000.0, std::ceil(value / 1000.0 - 1e-9)); // one ringgit for every started 1,000
        }
        return c;
    }
    return std::nullopt;
}

std::optional<CommissionSample> sample_commission(const Listing& listing, double value) {
    const VrRef r = vr_read(listing);
    if (!vr_lot(r) || !(value > 0))
        return std::nullopt;
    const auto rate = [value](double percent, double minimum = 0, double maximum = kVrTop) {
        return std::clamp(value * percent / 100.0, minimum, maximum);
    };
    const auto sample = [](const char* broker, double amount) {
        return CommissionSample{QString::fromLatin1(broker), amount};
    };
    if (r.china())
        return sample("", rate(0.025, 5));
    if (r.is("IDX"))
        return sample("Stockbit", rate(0.1067));
    if (r.is("HKEX"))
        return sample("HSBC", rate(0.25, 100));
    if (r.taiwan())
        return sample("", rate(0.1425, 20));
    if (r.vietnam())
        return sample("SSI", rate(0.15));
    if (r.is("KRX"))
        return sample("Kiwoom", rate(0.015));
    if (r.is("B3"))
        return sample("Banco do Brasil", 0);
    if (r.is("TSX") || r.is("TSXV"))
        return sample("TD Direct Investing", 9.99);
    if (r.is("LSE"))
        return sample("Hargreaves Lansdown", 6.95);
    if (r.is("XETRA"))
        return sample("comdirect", std::clamp(4.9 + value * 0.0025, 9.9, 59.9) + std::max(2.5, value * 0.000025));
    if (r.is("PARIS"))
        return sample("BoursoBank", value <= 500 ? 1.99 : rate(0.6));
    if (r.is("MILAN"))
        return sample("Fineco", rate(0.19, 2.95, 19));
    if (r.is("BME"))
        return sample("Bankinter", value <= 2000 ? 3.95 : value <= 60000 ? 8 : rate(0.07, 0, 200));
    if (r.is("ISTANBUL"))
        return sample("Garanti BBVA", rate(0.195, 5));
    if (r.is("MOEX"))
        return sample("Sberbank", rate(0.06));
    if (r.is("ASX"))
        return sample("CommSec", value <= 1000    ? 5
                                 : value <= 3000  ? 10
                                 : value <= 10000 ? 19.95
                                 : value <= 25000 ? 29.95
                                                  : rate(0.12));
    if (r.is("SGX"))
        return sample("POEMS", rate(0.08));
    if (r.is("MYX"))
        return sample("Maybank", rate(0.1, 8));
    return std::nullopt;
}

QDate venue_rules_checked() {
    return QDate(2026, 12, 28);
}

} // namespace fincept::core::market
