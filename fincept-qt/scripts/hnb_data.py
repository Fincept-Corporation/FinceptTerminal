"""
Hrvatska Narodna Banka (HNB) — Croatian National Bank Data Wrapper
Fetches exchange rate data from the HNB public REST API.

API Reference:
  Base URL:  https://api.hnb.hr
  Format:    JSON (UTF-8)
  Auth:      None required — fully public
  Docs:      https://api.hnb.hr/

Endpoints:
  GET /tecajn-eur/v3                         — Latest EUR-based exchange rate list
    ?valuta=XXX                               — Filter by currency code (ISO 4217)
    ?datum-primjene=YYYY-MM-DD                — Rates valid on date
    ?datum-primjene-od=...&datum-primjene-do=... — Rates valid on each day of a range (ignored
                                                when a currency is given in the same request)

Notes:
  - Croatia joined the Eurozone on 1 Jan 2023; EUR is the base currency.
  - HRK (Kuna) rates available via /tecajn/v2 (legacy endpoint, EUR fixed at 7.5345).
  - "tecajnica" = rate bulletin; numbered sequentially per year starting from 1.
  - Rates are units of foreign currency per 1 EUR (USD 1.0695: 1 EUR = 1.0695 USD).
  - Published every business day; 13 currencies:
      AUD, CAD, CZK, DKK, HUF, JPY, NOK, SEK, CHF, GBP, USD, BAM, PLN

Fields per item:
  broj_tecajnice  — bulletin number
  datum_primjene  — date rates apply (YYYY-MM-DD)
  drzava          — country name (Croatian)
  drzava_iso      — ISO 3166-1 alpha-3 country code
  sifra_valute    — ISO 4217 numeric currency code
  valuta          — ISO 4217 alpha currency code
  kupovni_tecaj   — buying rate  (comma decimal)
  prodajni_tecaj  — selling rate
  srednji_tecaj   — middle/reference rate

Returns JSON output for C++ integration.
"""

import sys
import json
import requests
import traceback

import fincept_connector as fc
from typing import Dict, Any, List, Optional
from datetime import datetime, date, timedelta, timezone


BASE_URL        = "https://api.hnb.hr"
DEFAULT_TIMEOUT = 30

ALL_CURRENCIES = ["AUD", "CAD", "CZK", "DKK", "HUF", "JPY", "NOK",
                  "SEK", "CHF", "GBP", "USD", "BAM", "PLN"]
MAJOR_CURRENCIES = ["USD", "GBP", "CHF", "JPY", "CAD", "AUD", "NOK",
                    "SEK", "DKK", "CZK", "PLN", "HUF"]

QUOTE_NOTE = "Units of foreign currency per 1 EUR"
_KINDS     = {"mid": "middle rate", "buy": "buying rate", "sell": "selling rate"}


# ---------------------------------------------------------------------------
# Error container
# ---------------------------------------------------------------------------

def _per_currency(rates, date=""):
    """{CODE: rate, "date": ...} -> [{date, currency, rate}]: a snapshot as a row per currency."""
    rates = rates or {}
    d = rates.get("date", date) or date
    return [{"date": d, "currency": k, "rate": v} for k, v in rates.items() if k != "date"]


class HNBError:
    def __init__(self, endpoint: str, error: str, status_code: Optional[int] = None):
        self.endpoint    = endpoint
        self.error       = error
        self.status_code = status_code
        self.timestamp   = int(datetime.now(timezone.utc).timestamp())

    def to_dict(self) -> Dict[str, Any]:
        return {
            "success":     False,
            "endpoint":    self.endpoint,
            "error":       self.error,
            "status_code": self.status_code,
            "timestamp":   self.timestamp,
            "type":        "HNBError",
        }


# ---------------------------------------------------------------------------
# Main wrapper
# ---------------------------------------------------------------------------

class HNBWrapper:
    """
    Wrapper for the Hrvatska Narodna Banka (HNB) public REST API.

    All exchange rates are units of foreign currency per 1 EUR
    (e.g. USD = 1.0695 means 1 EUR = 1.0695 USD).
    Decimal separator in raw JSON is a comma; wrapper converts to float.
    Data is published every Croatian business day.
    """

    def __init__(self):
        self.session = requests.Session()
        self.session.headers.update({
            "User-Agent": "Fincept-Terminal/4.0.2",
            "Accept":     "application/json",
        })

    # ------------------------------------------------------------------
    # Internal helpers
    # ------------------------------------------------------------------

    def _get(self, path: str, params: Optional[Dict] = None) -> Any:
        url  = f"{BASE_URL}/{path.lstrip('/')}"
        resp = self.session.get(url, params=params or {}, timeout=DEFAULT_TIMEOUT)
        resp.raise_for_status()
        return resp.json()

    def _parse_rate(self, text: str) -> Optional[float]:
        """Convert comma-decimal rate string to float."""
        if not text or text.strip() in ("", "N/A"):
            return None
        try:
            return float(text.strip().replace(",", "."))
        except ValueError:
            return None

    def _normalise(self, items: List[Dict]) -> List[Dict[str, Any]]:
        """
        Convert raw HNB list to clean list with float rates.
        Groups by date into wide-format rows when multiple currencies returned.
        """
        wide: Dict[str, Dict[str, Any]] = {}
        for item in items:
            d    = item.get("datum_primjene", "")
            code = item.get("valuta", "")
            if d not in wide:
                wide[d] = {
                    "date":             d,
                    "broj_tecajnice":   item.get("broj_tecajnice", ""),
                }
            if code:
                wide[d][f"{code}_buy"]  = self._parse_rate(item.get("kupovni_tecaj", ""))
                wide[d][f"{code}_sell"] = self._parse_rate(item.get("prodajni_tecaj", ""))
                wide[d][f"{code}_mid"]  = self._parse_rate(item.get("srednji_tecaj", ""))
        return sorted(wide.values(), key=lambda r: r["date"])

    def _normalise_single(self, items: List[Dict]) -> List[Dict[str, Any]]:
        """For single-currency queries: return [{date, buy, sell, mid}, ...]."""
        rows = []
        for item in items:
            rows.append({
                "date":             item.get("datum_primjene", ""),
                "broj_tecajnice":   item.get("broj_tecajnice", ""),
                "currency":         item.get("valuta", ""),
                "buy":              self._parse_rate(item.get("kupovni_tecaj", "")),
                "sell":             self._parse_rate(item.get("prodajni_tecaj", "")),
                "mid":              self._parse_rate(item.get("srednji_tecaj", "")),
            })
        return sorted(rows, key=lambda r: r["date"])

    def _bulletins(self, first: date, last: date, currency: Optional[str] = None) -> List[Dict]:
        """
        Raw items of the rates valid on the weekdays from `first` to `last`. The currency is picked
        out here: with a currency in the request the API ignores the dates and answers with the
        latest rate only. On weekends the last bulletin stays valid; those days are left out.
        """
        items = self._get("tecajn-eur/v3", {"datum-primjene-od": first.isoformat(),
                                            "datum-primjene-do": last.isoformat()})
        return [i for i in items if (not currency or i.get("valuta") == currency)
                and date.fromisoformat(i["datum_primjene"]).weekday() < 5]

    def _recent_bulletins(self, count: int, currency: Optional[str] = None) -> List[Dict]:
        """Raw items of the last `count` weekdays."""
        today = date.today()
        items = self._bulletins(today - timedelta(days=count * 7 // 5 + 4), today, currency)
        days  = set(sorted({i["datum_primjene"] for i in items})[-count:])
        return [i for i in items if i["datum_primjene"] in days]

    def _numbered_bulletins(self, from_num: int, to_num: int, currency: Optional[str] = None) -> List[Dict]:
        """
        Raw items of the current year's bulletins from_num to to_num. Bulletin n is that of about the
        n-th business day of the year; public holidays (some 14 a year) push it back.
        """
        today = date.today()
        new_year = date(today.year, 1, 1)
        first = max(new_year, new_year + timedelta(days=(from_num - 1) * 7 // 5 - 5))
        last  = min(today, new_year + timedelta(days=to_num * 7 // 5 + 35))
        if first > last:
            return []
        return [i for i in self._bulletins(first, last, currency)
                if from_num <= int(i.get("broj_tecajnice") or 0) <= to_num]

    @staticmethod
    def _names(rows: List[Dict[str, Any]], currency: str = "") -> Dict[str, str]:
        """Plain names for the columns of either row form ("USD_mid", or "mid" of one currency)."""
        names = {"broj_tecajnice": "Bulletin number"}
        for column in {c: None for row in rows for c in row}:
            code, _, kind = column.rpartition("_")
            if column in _KINDS and currency:
                code, kind = currency, column
            if code and kind in _KINDS:
                names[column] = f"{code} per 1 EUR, {_KINDS[kind]}"
        return names

    # ------------------------------------------------------------------
    # Public methods
    # ------------------------------------------------------------------

    def get_today(self) -> Dict[str, Any]:
        """Latest exchange rate bulletin — all 13 currencies vs EUR."""
        try:
            items = self._get("tecajn-eur/v3", {"broj_tecajnice": 1})
            rows  = self._normalise(items)
            latest = rows[-1] if rows else {}
            # Also build a simple flat dict: {USD: mid, EUR: 1, GBP: mid, ...}
            flat: Dict[str, Any] = {}
            for item in items:
                code = item.get("valuta", "")
                mid  = self._parse_rate(item.get("srednji_tecaj", ""))
                if code and mid is not None:
                    flat[code] = mid
            return {
                "success":        True,
                "date":           latest.get("date", ""),
                "broj_tecajnice": latest.get("broj_tecajnice", ""),
                "data":           _per_currency(flat, latest.get("date", "")),
                "rates":          flat,
                "full_data":      latest,
                "note":           QUOTE_NOTE,
                "source":         "Hrvatska Narodna Banka",
                "url":            f"{BASE_URL}/tecajn-eur/v3",
                "timestamp":      int(datetime.now(timezone.utc).timestamp()),
            }
        except requests.exceptions.RequestException as e:
            sc = e.response.status_code if e.response is not None else None
            return HNBError("tecajn-eur/v3", fc.request_error("The Croatian National Bank", e), sc).to_dict()
        except Exception as e:
            return HNBError("tecajn-eur/v3", str(e)).to_dict()

    def get_currency(self, currency: str,
                     start_bulletin: Optional[int] = None,
                     end_bulletin: Optional[int] = None,
                     date_from: Optional[str] = None) -> Dict[str, Any]:
        """
        Historical rates for a single currency: a span of the current year's bulletin numbers
        (1 = the first of the year), everything since date_from, or the last 20 weekdays.
        """
        currency = currency.upper()
        try:
            if start_bulletin and end_bulletin:
                items = self._numbered_bulletins(start_bulletin, end_bulletin, currency)
            elif date_from and not (start_bulletin or end_bulletin):
                items = self._bulletins(date.fromisoformat(date_from), date.today(), currency)
            else:
                # no usable range given (or only a count, as usd/gbp pass): last N bulletins
                # (this used to return only today's single bulletin)
                count = end_bulletin or start_bulletin or 20
                items = self._recent_bulletins(count, currency)
            rows  = self._normalise_single(items)
            if date_from:
                rows = [r for r in rows if r["date"] >= date_from]
            if not rows:
                error, code = (("The Croatian National Bank has no rates for that period", "no_data")
                               if currency in ALL_CURRENCIES else
                               (f"The Croatian National Bank has no rate for {currency}. It has: "
                                f"{', '.join(sorted(ALL_CURRENCIES))}", "bad_args"))
                return {**HNBError(f"currency/{currency}", error).to_dict(), "code": code}
            return {
                "success":    True,
                "currency":   currency,
                "data":       rows,
                "count":      len(rows),
                "note":       f"{currency} per 1 EUR",
                "series_names": self._names(rows, currency),
                "source":     "Hrvatska Narodna Banka",
                "timestamp":  int(datetime.now(timezone.utc).timestamp()),
            }
        except requests.exceptions.RequestException as e:
            sc = e.response.status_code if e.response is not None else None
            return HNBError(f"currency/{currency}", fc.request_error("The Croatian National Bank", e), sc).to_dict()
        except Exception as e:
            return HNBError(f"currency/{currency}", str(e)).to_dict()

    def get_bulletin_range(self, from_num: int, to_num: int) -> Dict[str, Any]:
        """
        All currencies for a range of the current year's bulletin numbers.
        Returns wide-format rows keyed by date.
        """
        try:
            items = self._numbered_bulletins(from_num, to_num)
            rows  = self._normalise(items)
            return {
                "success":    True,
                "from_num":   from_num,
                "to_num":     to_num,
                "data":       rows,
                "count":      len(rows),
                "note":       QUOTE_NOTE,
                "series_names": self._names(rows),
                "source":     "Hrvatska Narodna Banka",
                "timestamp":  int(datetime.now(timezone.utc).timestamp()),
            }
        except requests.exceptions.RequestException as e:
            sc = e.response.status_code if e.response is not None else None
            return HNBError("bulletin_range", fc.request_error("The Croatian National Bank", e), sc).to_dict()
        except Exception as e:
            return HNBError("bulletin_range", str(e)).to_dict()

    def get_usd_eur(self, bulletins: int = 20) -> Dict[str, Any]:
        """USD per 1 EUR — last N weekdays."""
        return self.get_currency("USD", end_bulletin=bulletins)

    def get_gbp_eur(self, bulletins: int = 20) -> Dict[str, Any]:
        """GBP per 1 EUR — last N weekdays."""
        return self.get_currency("GBP", end_bulletin=bulletins)

    def get_overview(self) -> Dict[str, Any]:
        """Snapshot: today's middle rates for all currencies vs EUR."""
        return self.get_today()

    def available_currencies(self) -> Dict[str, Any]:
        """List of currencies published by HNB."""
        return {
            "success":          True,
            "currencies":       ALL_CURRENCIES,
            "major_currencies": MAJOR_CURRENCIES,
            "base_currency":    "EUR",
            "note":             QUOTE_NOTE,
            "source":           "Hrvatska Narodna Banka",
            "timestamp":        int(datetime.now(timezone.utc).timestamp()),
        }


# ---------------------------------------------------------------------------
# CLI
# ---------------------------------------------------------------------------

COMMANDS = {
    "today":    "                               — Latest bulletin (all currencies vs EUR)",
    "currency": "<CCY> [from_bulletin] [to_bul] [date_from] — Single currency history (bulletins of this year)",
    "range":    "[from_bulletin] [to_bulletin]  — This year's bulletins (wide format); default last 20 days",
    "usd":      "[bulletins=20]                 — USD per 1 EUR, last N weekdays",
    "gbp":      "[bulletins=20]                 — GBP per 1 EUR, last N weekdays",
    "overview": "                               — Today's rates snapshot",
    "available":"                               — List available currencies",
}


def _a(n: int, d: Any = None) -> Any:
    return sys.argv[n] if len(sys.argv) > n and sys.argv[n] else d


def main() -> None:
    if len(sys.argv) < 2:
        print(json.dumps({
            "error":    "No command provided.",
            "usage":    "python hnb_data.py <command> [args...]",
            "commands": COMMANDS,
        }, indent=2))
        sys.exit(1)

    cmd     = sys.argv[1].lower()
    wrapper = HNBWrapper()

    try:
        if cmd == "today":
            result = wrapper.get_today()
        elif cmd == "currency":
            if len(sys.argv) < 3:
                result = {"error": "currency requires <CCY>"}
            else:
                from_b = int(_a(3)) if _a(3) else None
                to_b   = int(_a(4)) if _a(4) else None
                result = wrapper.get_currency(sys.argv[2], from_b, to_b, _a(5))
        elif cmd == "range":
            if len(sys.argv) < 4:
                # no bulletin numbers given: last 20 bulletins, all currencies
                items = wrapper._recent_bulletins(20)
                rows = wrapper._normalise(items)
                result = {"success": True, "data": rows, "count": len(rows),
                          "note": QUOTE_NOTE, "series_names": wrapper._names(rows),
                          "source": "Hrvatska Narodna Banka",
                          "timestamp": int(datetime.now(timezone.utc).timestamp())}
            else:
                result = wrapper.get_bulletin_range(int(sys.argv[2]), int(sys.argv[3]))
        elif cmd == "usd":
            result = wrapper.get_usd_eur(int(_a(2, 20)))
        elif cmd == "gbp":
            result = wrapper.get_gbp_eur(int(_a(2, 20)))
        elif cmd == "overview":
            result = wrapper.get_overview()
        elif cmd in ("available", "currencies"):
            result = wrapper.available_currencies()
        else:
            result = {"error": f"Unknown command: {cmd}", "commands": COMMANDS}

        print(json.dumps(result, indent=2, ensure_ascii=True))

    except Exception as exc:
        print(json.dumps({
            "success":   False,
            "error":     str(exc),
            "traceback": traceback.format_exc(),
        }, indent=2))
        sys.exit(1)


if __name__ == "__main__":
    main()
