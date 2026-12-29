"""
Bank Negara Malaysia (BNM) Data Wrapper
Fetches data from the BNM Open API.

API Reference:
  Base URL:  https://api.bnm.gov.my/public
  Format:    JSON
  Auth:      None required — fully public
  Docs:      https://api.bnm.gov.my/

Accept header required: application/vnd.BNM.API.v1+json

Endpoints:
  GET /exchange-rate                    — All currency rates (current session)
    ?session=0900|1130|1200|1700        — Rate session: interbank market rates at 09:00, 12:00 and
                                          17:00; 1130 is the banks' best counter rates, seven
                                          currencies without a middle rate
  GET /exchange-rate/{currency}         — Single currency rate
    ?session=0900|1130|1200|1700
  GET /interest-rate                    — Average interbank interest rates by tenor
  GET /base-rate                        — Base rate and BLR
  GET /kijang-emas                      — Gold coin (Kijang Emas) prices
  GET /interbank-swap                   — Interbank FX swap
  GET /opr                             — OPR (overnight policy rate) latest
  GET /opr/year/{year}                  — OPR decisions of a year

Exchange rates expressed as MYR per foreign currency unit.
Some currencies use unit=100 (AED, HKD, IDR, INR, JPY, KHR, KRW, MMK,
NPR, PHP, PKR, SAR, THB, TWD, VND); the wrapper normalises to MYR per 1 unit.

27 currencies: AED, AUD, BND, CAD, CHF, CNY, EGP, EUR, GBP, HKD, IDR,
               INR, JPY, KHR, KRW, MMK, NOK, NPR, NZD, PHP, PKR, SAR,
               SDR, SGD, THB, TWD, USD, VND

Returns JSON output for C++ integration.
"""

import sys
import json
import ssl
import requests
import requests.adapters
import traceback

import fincept_connector as fc
from typing import Dict, Any, List, Optional
from datetime import datetime, date, timedelta, timezone


BASE_URL        = "https://api.bnm.gov.my/public"
ACCEPT_HEADER   = "application/vnd.BNM.API.v1+json"
DEFAULT_TIMEOUT = 30

SESSION_NAMES = {
    "0900": "interbank rates at 09:00", "1130": "banks' best counter rates at 11:30",
    "1200": "interbank rates at 12:00", "1700": "interbank rates at 17:00",
}
SESSIONS        = list(SESSION_NAMES)
DEFAULT_SESSION = "1700"  # all currencies with their middle rate; until then, the previous day's

MAJOR_CURRENCIES = ["USD", "EUR", "GBP", "JPY", "CHF", "AUD", "CAD",
                    "SGD", "CNY", "HKD", "INR", "NZD"]
ASEAN_CURRENCIES = ["SGD", "IDR", "THB", "PHP", "VND", "KHR", "MMK",
                    "BND", "AUD", "NZD"]

# Unit multipliers per currency (unit=100 → divide by 100 to get MYR per 1 unit)
UNIT_MAP: Dict[str, int] = {
    "AED": 100, "HKD": 100, "IDR": 100, "INR": 100,
    "JPY": 100, "KHR": 100, "KRW": 100, "MMK": 100,
    "NPR": 100, "PHP": 100, "PKR": 100, "SAR": 100,
    "THB": 100, "TWD": 100, "VND": 100,
}


# ---------------------------------------------------------------------------
# Error container
# ---------------------------------------------------------------------------

def _per_currency(rates, date=""):
    """{CODE: rate, "date": ...} -> [{date, currency, rate}]: a snapshot as a row per currency."""
    rates = rates or {}
    d = rates.get("date", date) or date
    return [{"date": d, "currency": k, "rate": v} for k, v in rates.items() if k != "date"]


class BNMError:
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
            "type":        "BNMError",
        }


# ---------------------------------------------------------------------------
# TLS adapter
# ---------------------------------------------------------------------------

class _BnmTlsAdapter(requests.adapters.HTTPAdapter):
    """api.bnm.gov.my only offers RSA key-exchange cipher suites (AES128-GCM-SHA256), which
    Python/OpenSSL 3's default security level refuses to negotiate - every request failed with
    "SSLV3_ALERT_HANDSHAKE_FAILURE" even though curl and browsers connect fine. Relax the cipher
    security level for this one host; certificate and hostname verification stay on."""

    def init_poolmanager(self, *args, **kwargs):
        ctx = ssl.create_default_context()
        ctx.set_ciphers("DEFAULT:@SECLEVEL=1")
        kwargs["ssl_context"] = ctx
        super().init_poolmanager(*args, **kwargs)


# ---------------------------------------------------------------------------
# Main wrapper
# ---------------------------------------------------------------------------

class BNMWrapper:
    """
    Wrapper for the Bank Negara Malaysia (BNM) Open API.

    Exchange rates are MYR (Malaysian Ringgit) per 1 unit of foreign currency.
    Currencies with unit=100 are normalised by the wrapper.
    Four rate sessions per day, see SESSION_NAMES.
    """

    def __init__(self):
        self.session = requests.Session()
        self.session.headers.update({
            "User-Agent": "Fincept-Terminal/4.0.2",
            "Accept":     ACCEPT_HEADER,
        })
        self.session.mount("https://api.bnm.gov.my", _BnmTlsAdapter())

    # ------------------------------------------------------------------
    # Internal helpers
    # ------------------------------------------------------------------

    def _get(self, path: str, params: Optional[Dict] = None) -> Any:
        url  = f"{BASE_URL}/{path.lstrip('/')}"
        resp = self.session.get(url, params=params or {}, timeout=DEFAULT_TIMEOUT)
        resp.raise_for_status()
        return resp.json()

    def _normalise_rate(self, value: Optional[float],
                        unit: int) -> Optional[float]:
        """Normalise rate: if unit=100, divide by 100 to get per-1-unit."""
        if value is None:
            return None
        return round(value / unit, 6) if unit > 1 else value

    def _parse_fx_item(self, item: Dict[str, Any]) -> Dict[str, Any]:
        """Parse a single FX item from BNM API into clean dict."""
        code   = item.get("currency_code", "")
        raw    = item.get("unit", 1)
        unit   = int(raw) if raw else UNIT_MAP.get(code, 1)
        rate   = item.get("rate", {})
        return {
            "currency":   code,
            "date":       rate.get("date", ""),
            "buying":     self._normalise_rate(rate.get("buying_rate"),  unit),
            "selling":    self._normalise_rate(rate.get("selling_rate"), unit),
            "middle":     self._normalise_rate(rate.get("middle_rate"),  unit),
            "unit":       unit,
        }

    # ------------------------------------------------------------------
    # Public methods
    # ------------------------------------------------------------------

    @staticmethod
    def _note(session: str, currency: str = "") -> str:
        note = f"MYR per 1 {currency or 'unit of foreign currency'}"
        if session in SESSION_NAMES:
            note += f", {SESSION_NAMES[session]}"
        if session == "1130":
            note += " (no middle rate is published: average of buying and selling)"
        return note

    @staticmethod
    def _middle(rate: Dict[str, Any]) -> Optional[float]:
        """The published middle rate, else the average of the buying and selling rates."""
        if rate["middle"] is not None:
            return rate["middle"]
        if rate["buying"] is None or rate["selling"] is None:
            return None
        return round((rate["buying"] + rate["selling"]) / 2, 6)

    def get_exchange_rates(self, session: str = DEFAULT_SESSION) -> Dict[str, Any]:
        """All currency rates vs MYR for the specified daily session."""
        session = session.strip()
        try:
            data    = self._get("exchange-rate", {"session": session})
            items   = data.get("data", [])
            meta    = data.get("meta", {})
            parsed  = [self._parse_fx_item(i) for i in items]
            # Build simple flat dict: {USD: middle_rate, ...}
            flat: Dict[str, Optional[float]] = {}
            for p in parsed:
                flat[p["currency"]] = self._middle(p)
            return {
                "success":    True,
                "session":    session,
                "date":       parsed[0]["date"] if parsed else "",
                "data":       _per_currency(flat, parsed[0]["date"] if parsed else ""),
                "rates":      flat,
                "full_data":  parsed,
                "count":      len(parsed),
                "note":       self._note(session),
                "series_names": {"rate": "MYR per 1 unit"},
                "source":     "Bank Negara Malaysia",
                "url":        f"{BASE_URL}/exchange-rate",
                "meta":       meta,
                "timestamp":  int(datetime.now(timezone.utc).timestamp()),
            }
        except requests.exceptions.RequestException as e:
            sc = e.response.status_code if e.response is not None else None
            return BNMError("exchange-rate", fc.request_error("Bank Negara Malaysia", e), sc).to_dict()
        except Exception as e:
            return BNMError("exchange-rate", str(e)).to_dict()

    def get_currency(self, currency: str, session: str = DEFAULT_SESSION) -> Dict[str, Any]:
        """Current rate for a single currency vs MYR."""
        currency = currency.upper()
        try:
            data   = self._get(f"exchange-rate/{currency}", {"session": session})
            item   = data.get("data", {})
            meta   = data.get("meta", {})
            parsed = self._parse_fx_item(item)
            return {
                "success":   True,
                "session":   session,
                "data":      parsed,
                "note":      self._note(session, currency),
                "source":    "Bank Negara Malaysia",
                "meta":      meta,
                "timestamp": int(datetime.now(timezone.utc).timestamp()),
            }
        except requests.exceptions.RequestException as e:
            sc = e.response.status_code if e.response is not None else None
            return BNMError(f"exchange-rate/{currency}", fc.request_error("Bank Negara Malaysia", e), sc).to_dict()
        except Exception as e:
            return BNMError(f"exchange-rate/{currency}", str(e)).to_dict()

    def get_all_sessions(self, currency: str = "USD") -> Dict[str, Any]:
        """Fetch a currency rate across all daily sessions."""
        currency = currency.upper()
        results: Dict[str, Any] = {}
        rows: List[Dict[str, Any]] = []  # one row per session that answered, like every other command's "data"
        for sess in SESSIONS:
            r = self.get_currency(currency, sess)
            if r.get("success"):
                results[sess] = r.get("data", {})
                rows.append({"session": sess, "description": SESSION_NAMES[sess], **results[sess]})
            else:
                results[sess] = {"error": r.get("error", "failed")}
        if not rows:
            return BNMError(f"exchange-rate/{currency}",
                            "; ".join(f"{s}: {results[s]['error']}" for s in SESSIONS)).to_dict()
        return {
            "success":   True,
            "currency":  currency,
            "data":      rows,
            "sessions":  results,
            "note":      f"MYR per 1 {currency}; the 11:30 counter rates have no middle rate",
            "source":    "Bank Negara Malaysia",
            "timestamp": int(datetime.now(timezone.utc).timestamp()),
        }

    def get_interest_rates(self) -> Dict[str, Any]:
        """Average interbank interest rates by tenor, overnight to one year."""
        try:
            data = self._get("interest-rate")
            return {
                "success":   True,
                "data":      data.get("data", data),
                "source":    "Bank Negara Malaysia",
                "url":       f"{BASE_URL}/interest-rate",
                "timestamp": int(datetime.now(timezone.utc).timestamp()),
            }
        except requests.exceptions.RequestException as e:
            sc = e.response.status_code if e.response is not None else None
            return BNMError("interest-rate", fc.request_error("Bank Negara Malaysia", e), sc).to_dict()
        except Exception as e:
            return BNMError("interest-rate", str(e)).to_dict()

    def get_base_rate(self) -> Dict[str, Any]:
        """Bank lending base rate (BR) and base lending rate (BLR)."""
        try:
            data = self._get("base-rate")
            return {
                "success":   True,
                "data":      data.get("data", data),
                "source":    "Bank Negara Malaysia",
                "url":       f"{BASE_URL}/base-rate",
                "timestamp": int(datetime.now(timezone.utc).timestamp()),
            }
        except requests.exceptions.RequestException as e:
            sc = e.response.status_code if e.response is not None else None
            if sc == 404:
                return {**BNMError("base-rate", "Bank Negara Malaysia's public API has no base-rate records. "
                                                "The 'opr' command has the policy rate.", sc).to_dict(),
                        "code": "no_data"}
            return BNMError("base-rate", fc.request_error("Bank Negara Malaysia", e), sc).to_dict()
        except Exception as e:
            return BNMError("base-rate", str(e)).to_dict()

    def get_opr_history(self, years: int = 10) -> Dict[str, Any]:
        """Overnight Policy Rate (OPR) decisions of the last calendar years, oldest first."""
        rows: List[Dict[str, Any]] = []
        this_year = date.today().year
        try:
            for year in range(this_year - max(1, years) + 1, this_year + 1):
                try:
                    found = self._get(f"opr/year/{year}").get("data") or []
                except requests.exceptions.HTTPError as e:
                    if e.response is None or e.response.status_code != 404:
                        raise
                    continue  # no decision that year (yet)
                rows.extend(found if isinstance(found, list) else [found])
        except requests.exceptions.RequestException as e:
            sc = e.response.status_code if e.response is not None else None
            return BNMError("opr", fc.request_error("Bank Negara Malaysia", e), sc).to_dict()
        rows.sort(key=lambda r: str(r.get("date", "")))
        return {
            "success":      True,
            "data":         rows,
            "count":        len(rows),
            "unit":         "%",
            "frequency":    "per decision",
            "series_names": {"new_opr_level": "Overnight policy rate",
                             "change_in_opr": "Change in percentage points"},
            "note":         "One row per decision; the rate stays until the next one",
            "source":       "Bank Negara Malaysia",
            "url":          f"{BASE_URL}/opr",
            "timestamp":    int(datetime.now(timezone.utc).timestamp()),
        }

    def get_opr(self) -> Dict[str, Any]:
        """The latest Overnight Policy Rate (OPR) decision."""
        try:
            data = self._get("opr")
            return {
                "success":   True,
                "data":      data.get("data", data),
                "note":      "OPR is Bank Negara Malaysia's key monetary policy rate",
                "source":    "Bank Negara Malaysia",
                "url":       f"{BASE_URL}/opr",
                "timestamp": int(datetime.now(timezone.utc).timestamp()),
            }
        except requests.exceptions.RequestException as e:
            sc = e.response.status_code if e.response is not None else None
            return BNMError("opr", fc.request_error("Bank Negara Malaysia", e), sc).to_dict()
        except Exception as e:
            return BNMError("opr", str(e)).to_dict()

    def get_kijang_emas(self) -> Dict[str, Any]:
        """Kijang Emas gold coin buying and selling prices (MYR)."""
        try:
            data = self._get("kijang-emas")
            return {
                "success":   True,
                "data":      data.get("data", data),
                "note":      "Kijang Emas: Malaysian gold investment coin",
                "source":    "Bank Negara Malaysia",
                "url":       f"{BASE_URL}/kijang-emas",
                "timestamp": int(datetime.now(timezone.utc).timestamp()),
            }
        except requests.exceptions.RequestException as e:
            sc = e.response.status_code if e.response is not None else None
            return BNMError("kijang-emas", fc.request_error("Bank Negara Malaysia", e), sc).to_dict()
        except Exception as e:
            return BNMError("kijang-emas", str(e)).to_dict()

    def get_major_currencies(self, session: str = DEFAULT_SESSION) -> Dict[str, Any]:
        """Major currencies vs MYR."""
        result = self.get_exchange_rates(session)
        if not result.get("success"):
            return result
        flat = result.get("rates", {})
        major = {c: flat[c] for c in MAJOR_CURRENCIES if c in flat}
        return {
            "success":    True,
            "session":    session,
            "date":       result.get("date", ""),
            "currencies": MAJOR_CURRENCIES,
            "data":       _per_currency(major, result.get("date", "")),
            "rates":      major,
            "note":       self._note(session),
            "series_names": {"rate": "MYR per 1 unit"},
            "source":     "Bank Negara Malaysia",
            "timestamp":  int(datetime.now(timezone.utc).timestamp()),
        }

    def get_asean_currencies(self, session: str = DEFAULT_SESSION) -> Dict[str, Any]:
        """ASEAN & Asia-Pacific currencies vs MYR."""
        result = self.get_exchange_rates(session)
        if not result.get("success"):
            return result
        flat = result.get("rates", {})
        asean = {c: flat[c] for c in ASEAN_CURRENCIES if c in flat}
        return {
            "success":    True,
            "session":    session,
            "date":       result.get("date", ""),
            "currencies": ASEAN_CURRENCIES,
            "data":       _per_currency(asean, result.get("date", "")),
            "rates":      asean,
            "note":       self._note(session),
            "series_names": {"rate": "MYR per 1 unit"},
            "source":     "Bank Negara Malaysia",
            "timestamp":  int(datetime.now(timezone.utc).timestamp()),
        }

    def get_overview(self) -> Dict[str, Any]:
        """Snapshot: major rates + OPR + gold (Kijang Emas)."""
        fx   = self.get_major_currencies()
        opr  = self.get_opr()
        gold = self.get_kijang_emas()
        errors = [f"{name}: {part.get('error')}" for name, part in
                  (("Exchange rates", fx), ("OPR", opr), ("Kijang Emas", gold)) if not part.get("success")]
        if len(errors) == 3:
            return fx
        return {
            "success":   True,
            "errors":    errors,
            "date":      fx.get("date", ""),
            "data": {
                "exchange_rates": fx.get("rates", {}),  # the {CODE: rate} map next to OPR and gold
                "opr":            opr.get("data", {}),
                "kijang_emas":    gold.get("data", {}),
            },
            "source":    "Bank Negara Malaysia",
            "timestamp": int(datetime.now(timezone.utc).timestamp()),
        }

    def available_currencies(self) -> Dict[str, Any]:
        """List available currencies and their unit multipliers."""
        return {
            "success":          True,
            "all_currencies":   [
                "AED", "AUD", "BND", "CAD", "CHF", "CNY", "EGP", "EUR",
                "GBP", "HKD", "IDR", "INR", "JPY", "KHR", "KRW", "MMK",
                "NOK", "NPR", "NZD", "PHP", "PKR", "SAR", "SDR", "SGD",
                "THB", "TWD", "USD", "VND",
            ],
            "major_currencies": MAJOR_CURRENCIES,
            "asean_currencies": ASEAN_CURRENCIES,
            "unit_100_currencies": list(UNIT_MAP.keys()),
            "sessions":         SESSIONS,
            "note":             "Rates expressed as MYR per 1 unit (unit=100 currencies are normalised)",
            "source":           "Bank Negara Malaysia",
            "timestamp":        int(datetime.now(timezone.utc).timestamp()),
        }


# ---------------------------------------------------------------------------
# CLI
# ---------------------------------------------------------------------------

COMMANDS = {
    "fx":        "[session=1700]               — All exchange rates vs MYR",
    "currency":  "<CCY> [session=1700]          — Single currency vs MYR",
    "sessions":  "<CCY>                         — Currency across all 4 daily sessions",
    "major":     "[session=1700]               — Major currencies vs MYR",
    "asean":     "[session=1700]               — ASEAN/APAC currencies vs MYR",
    "opr":       "[years=10]                   — Overnight Policy Rate decisions",
    "base_rate": "                             — Base rate and BLR",
    "interest":  "                             — Average interbank interest rates by tenor",
    "gold":      "                             — Kijang Emas gold coin prices",
    "overview":  "                             — Snapshot: FX + OPR + gold",
    "available": "                             — List available currencies",
}


def _a(n: int, d: Any = None) -> Any:
    return sys.argv[n] if len(sys.argv) > n and sys.argv[n] else d


def main() -> None:
    if len(sys.argv) < 2:
        print(json.dumps({
            "error":    "No command provided.",
            "usage":    "python bnm_data.py <command> [args...]",
            "commands": COMMANDS,
        }, indent=2))
        sys.exit(1)

    cmd     = sys.argv[1].lower()
    wrapper = BNMWrapper()

    try:
        if cmd in ("fx", "exchange_rates"):
            result = wrapper.get_exchange_rates(_a(2, DEFAULT_SESSION))
        elif cmd == "currency":
            if len(sys.argv) < 3:
                result = {"error": "currency requires <CCY>"}
            else:
                result = wrapper.get_currency(sys.argv[2], _a(3, DEFAULT_SESSION))
        elif cmd == "sessions":
            if len(sys.argv) < 3:
                result = {"error": "sessions requires <CCY>"}
            else:
                result = wrapper.get_all_sessions(sys.argv[2])
        elif cmd == "major":
            result = wrapper.get_major_currencies(_a(2, DEFAULT_SESSION))
        elif cmd == "asean":
            result = wrapper.get_asean_currencies(_a(2, DEFAULT_SESSION))
        elif cmd == "opr":
            result = wrapper.get_opr_history(int(_a(2) or 10))
        elif cmd in ("base_rate", "base"):
            result = wrapper.get_base_rate()
        elif cmd in ("interest", "interest_rates"):
            result = wrapper.get_interest_rates()
        elif cmd in ("gold", "kijang_emas"):
            result = wrapper.get_kijang_emas()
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
