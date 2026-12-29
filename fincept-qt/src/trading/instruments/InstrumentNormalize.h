#pragma once
// InstrumentNormalize — the single source of truth for the CANONICAL instrument
// format shared by every broker parser ("equalize"). Every broker's master is
// reduced to native fields, then these pure functions synthesise the identical
// canonical `symbol` / `exchange` regardless of which broker produced the row.
//
// Canonical forms (mirrors OpenAlgo):
//   FUT     NAME + DDMMMYY + "FUT"                e.g. NIFTY28MAR24FUT
//   CE/PE   NAME + DDMMMYY + STRIKE + "CE"|"PE"   e.g. NIFTY28MAR2425000CE
//   EQ      trading symbol without its series suffix (-EQ, -BE, …)
//   INDEX   mapped underlying name (alias map → spaces/hyphens stripped)
//   expiry stored "DD-MMM-YY" (upper); in-symbol form is "DDMMMYY".

#include "trading/instruments/InstrumentTypes.h"

#include <QDate>
#include <QString>

namespace fincept::trading::norm {

/// The date in any of the brokers' expiry formats: "2024-03-28", "28MAR2024", "28-MAR-2026",
/// "28-MAR-26", "28MAR26", "28/07/26", "yyyy-MM-dd HH:mm:ss". Invalid if it is none of them.
QDate expiry_date(const QString& raw);

/// The same as the compact in-symbol form "28MAR24", "" if there is no date.
QString expiry_to_nodash(const QString& raw);

/// "28MAR24" → "28-MAR-24". Returns "" unless input is exactly 7 chars.
QString nodash_to_display(const QString& nd);

/// Convenience: raw broker expiry → display "28-MAR-24" ("" if unparseable).
QString expiry_display(const QString& raw);

/// 25000.0 → "25000"; 287.5 → "287.5"; 133.75 → "133.75". Whole numbers drop the
/// decimal; fractional values are trimmed of trailing zeros.
QString format_strike(double strike);

/// Human-friendly expiry for symbol pickers: "07-JUL-26" → "7 Jul 26".
/// Returns the input unchanged if it isn't the stored DD-MMM-YY form.
QString expiry_friendly(const QString& display_expiry);

/// Human-readable picker label so users aren't shown the raw canonical symbol
/// (e.g. NIFTY07JUL2618250CE). Built from the catalog fields:
///   FUT   → "NIFTY 30 Jun 26 FUT"
///   CE/PE → "NIFTY 7 Jul 26 18250 CE"
///   EQ    → the trading symbol (already clean, e.g. RELIANCE)
///   INDEX → the underlying name (e.g. NIFTY)
/// `fallback_symbol` is used for EQ / when fields are missing.
QString display_name(const QString& name, InstrumentType itype, const QString& expiry, double strike,
                     const QString& fallback_symbol);

/// "RELIANCE-EQ" → "RELIANCE", by the series of shares and fund units, and state loans' SG.
QString strip_eq_suffix(const QString& trading_symbol);

/// Underlying/index name → canonical ("NIFTY 50"→"NIFTY", "Nifty Bank"→"BANKNIFTY",
/// "SNSX50"→"SENSEX50", "METAL INDEX"→"METAL").
QString normalise_index_symbol(const QString& raw_name);

/// The series in an NSE trading symbol: "656MH32-SG" → "SG"; empty for an ordinary share
/// ("RELIANCE", "BAJAJ-AUTO"). A series always has two characters.
QString nse_series(const QString& trading_symbol);

/// An exchange's own name of a contract, taken apart with the help of its expiry:
/// "SENSEX2710777000CE" → SENSEX, 77000; "CANBK26DEC137.5CE" → CANBK, 137.5. Both empty if it
/// is no such name. For lists that give BSE's internal codes ("BSXOPT") or round the strike.
struct ContractName {
    QString underlying;
    double strike = 0.0;
};
ContractName parse_contract_name(const QString& trading_symbol, const QDate& expiry);

/// The type of a contract by the text of an option column: "CE", "PE", else a future.
InstrumentType contract_type(const QString& option);

/// Build the canonical symbol. `expiry_nd` is the compact "28MAR24" form (""
/// for EQ/INDEX). `eq_or_index_fallback` is the broker trading symbol (EQ) or
/// raw index name (INDEX) used when no synthesis applies.
QString synthesize_symbol(const QString& name, InstrumentType itype, const QString& expiry_nd, double strike,
                          const QString& eq_or_index_fallback);

/// Fill in what every list yields the same way for a contract or an index: expiry text,
/// exchange and canonical symbol. `inst` has its name, type and strike; `exchange` is ours
/// ("NFO", "NSE").
void complete(Instrument& inst, const QString& exchange, const QDate& expiry, const QString& index_name = {});

/// Type, exchange and canonical symbol of a share, fund or bond. `series` is its NSE series or
/// BSE group; when the list has none, the ticker may carry it ("656MH32-SG").
void complete_cash(Instrument& inst, const QString& exchange, const QString& ticker, const QString& series = {});

/// Canonical exchange. Brokers pass an already-broker-mapped exchange (NSE/BSE/
/// NFO/BFO/CDS/BCD/MCX). For INDEX types the "_INDEX" suffix is ensured.
QString normalise_exchange(const QString& exchange, InstrumentType itype);

/// Stable numeric token for brokers whose native token is non-numeric (Upstox
/// "NSE_EQ|INE...", Samco "758960_NSE"). Uses the leading integer when present,
/// else a positive 63-bit FNV-1a hash of the full key. Guarantees a non-zero,
/// per-key-distinct value so UNIQUE(instrument_token, broker_id) never collapses.
qint64 stable_token(const QString& broker_native_token);

} // namespace fincept::trading::norm
