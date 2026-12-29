"""
Swiss National Bank (SNB) Data Wrapper
Fetches data from the SNB Data Portal REST API.

API Reference:
  Base URL:  https://data.snb.ch/api
  Format:    Semicolon-delimited CSV
  Auth:      None required — open data
  Docs:      https://data.snb.ch/en/help_api

Data URL pattern:
  GET https://data.snb.ch/api/cube/{cube_id}/data/csv/{lang}
    lang:      en | de | fr | it
    fromDate:  YYYY, YYYY-MM or YYYY-MM-DD, for cubes of any frequency
    toDate:    the same (other names, such as startDate, are ignored without an error)
    dimSel:    D0(code1,code2),D1(code3)  — filter specific dimension values
    Without dates a cube answers with its latest observations only.

Dimensions URL (for discovering series codes):
  GET https://data.snb.ch/api/cube/{cube_id}/dimensions/{lang}
  Returns JSON with all dimension IDs and their allowed values.

CSV structure (semicolons):
  Row 1:  "CubeId";"<id>"
  Row 2:  "PublishingDate";"<date>"
  Row 3:  "Date";"D0"[;"D1"];"Value"   <- column header
  Row 4+: "YYYY-MM";"<code>"[;"<code>"];"<value>"

Multi-dimension cubes produce one row per (date × d0 × d1) combination.
The wrapper pivots these to wide format: date → {d0_d1: value}.

Returns JSON output for C++ integration.
"""

import sys
import json
import io
import csv
import re
import requests
import traceback

import fincept_connector as fc
from typing import Dict, Any, List, Optional, Tuple
from datetime import datetime, timezone


BASE_URL        = "https://data.snb.ch/api"
DEFAULT_LANG    = "en"
DEFAULT_TIMEOUT = 30

# ---------------------------------------------------------------------------
# SNB cube catalogue. The codes and their meaning are those of the /dimensions endpoint. "unit" is
# the unit of the values; "other_units" names codes of the cube that are measured differently.
# ---------------------------------------------------------------------------

CUBES = {
    # --- Monetary policy / interest rates ---
    "snbgwdzid":  {"name": "SNB Policy Rate & Money Market Rates (daily)",
                   "category": "monetary_policy", "freq": "daily", "unit": "%",
                   "other_units": {"ZIABP": "discount in basis points", "FREI": "threshold as a factor"},
                   "series": "LZ=SNB policy rate; SARON=SARON at the close of the trading day; "
                             "ENG=Special rate (liquidity-shortage financing facility); "
                             "ZIGBL/ZIG=Interest on sight deposits up to/above the threshold"},
    "zimoma":     {"name": "Money Market Reference Rates — Monthly",
                   "category": "interest_rates",  "freq": "monthly", "unit": "%",
                   "series": "SARON=SARON; 1TGT=Call money rate (tomorrow next); EG3M=Confederation money "
                             "market debt register claims, 3 months; SOFR, SONIA, ESTR, TONA, EURIBOR"},
    "rendoblid":  {"name": "Confederation Bond Yields — Daily",
                   "category": "interest_rates",  "freq": "daily", "unit": "%",
                   "series": "1J-9J, 10J0, 15J, 20J, 30J=Confederation, 1 to 30 years; 10J1=German "
                             "government, 10 years; E, K, P, GK, IKH, AAA, AA, A=other CHF borrowers, 8 years"},
    "rendoblim":  {"name": "Confederation Bond Yields — Monthly",
                   "category": "interest_rates",  "freq": "monthly", "unit": "%",
                   "series": "1J-10J, 15J, 20J, 30J=Confederation, 1 to 30 years"},
    "snbiprogq":  {"name": "SNB Conditional Inflation Forecast — Quarterly",
                   "category": "inflation",        "freq": "quarterly",
                   "unit": "% change from the same quarter of the previous year",
                   "series": "D0: the monetary policy assessment; D1: BI=observed inflation, P=forecast"},
    # --- Exchange rates ---
    "devkua":     {"name": "CHF Exchange Rates — Annual",
                   "category": "exchange_rates",   "freq": "annual", "unit": "CHF",
                   "series": "CHF per 1 or per 100 units: EUR1, USD1, JPY100, GBP1, CNY100, CAD1, AUD1, etc."},
    "devkum":     {"name": "CHF Exchange Rates — Monthly",
                   "category": "exchange_rates",   "freq": "monthly", "unit": "CHF",
                   "series": "D0: M0=monthly average / M1=end of month; D1: CHF per 1 or per 100 units "
                             "(EUR1, USD1, JPY100, GBP1, CNY100...)"},
    # --- Monetary aggregates ---
    "snbmonagg":  {"name": "Monetary Aggregates M1, M2, M3",
                   "category": "monetary",         "freq": "monthly", "unit": "CHF million",
                   "other_units": {"VV": "changes in %"},
                   "series": "D0: B=level/VV=change from the same month of the previous year; D1: GM1, GM2, "
                             "GM3=M1, M2, M3; B=currency; S0=sight deposits; ET=transaction accounts; "
                             "S1=savings deposits; T=time deposits"},
    # --- External / reserves ---
    "snbimfra":   {"name": "Foreign Exchange Reserves (IMF template)",
                   "category": "external",         "freq": "monthly", "unit": "million",
                   "other_units": {"GF": "gold weight in thousand fine ounces"},
                   "series": "D0: T0=total; T1=official reserve assets; T2=foreign currency reserves; "
                             "T7=gold; 3SSZR=SDRs; D1: T0=in CHF, T1=in USD"},
    # --- Capital market ---
    "capcollvf":  {"name": "Collective Investment Schemes — Assets and Liabilities",
                   "category": "capital_market",   "freq": "quarterly",
                   "series": "D0: I=total, DS=towards Switzerland; D1: VT=total assets, NT=net assets, "
                             "T0=investments, AB=shares, O=bonds, G=money market instruments"},
}

# Convenience groups
GROUPS = {
    "policy_rate":    ["snbgwdzid"],
    "interest_rates": ["snbgwdzid", "zimoma", "rendoblim"],
    "exchange_rates": ["devkum"],
    "monetary":       ["snbmonagg"],
    "fx_reserves":    ["snbimfra"],
    "inflation":      ["snbiprogq"],
    "bond_yields":    ["rendoblid"],
    "overview":       ["snbgwdzid", "devkum", "snbmonagg", "snbimfra"],
}


# ---------------------------------------------------------------------------
# Error container
# ---------------------------------------------------------------------------

class SNBError:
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
            "type":        "SNBError",
        }


# ---------------------------------------------------------------------------
# Main wrapper
# ---------------------------------------------------------------------------

class SNBWrapper:
    """
    Wrapper for the Swiss National Bank (SNB) Data Portal REST API.

    No authentication required. Data is in semicolon-delimited CSV.
    Cubes may have 1 or 2 dimension columns (D0, optionally D1).
    Multi-dimension data is pivoted to wide format: {date: {dim_key: value}}.
    """

    def __init__(self, lang: str = DEFAULT_LANG):
        self.lang    = lang
        self.session = requests.Session()
        self.session.headers.update({
            "User-Agent": "Fincept-Terminal/4.0.2 (SNB-wrapper)",
            "Accept":     "text/csv,text/plain,*/*",
        })

    # ------------------------------------------------------------------
    # Internal helpers
    # ------------------------------------------------------------------

    def _fetch_csv(self, cube_id: str, start_date: Optional[str] = None,
                   end_date: Optional[str] = None,
                   dim_sel: Optional[str] = None) -> str:
        url    = f"{BASE_URL}/cube/{cube_id}/data/csv/{self.lang}"
        params: Dict[str, str] = {}
        if start_date:
            params["fromDate"] = start_date
        if end_date:
            params["toDate"] = end_date
        if dim_sel:
            params["dimSel"] = dim_sel
        resp = self.session.get(url, params=params, timeout=DEFAULT_TIMEOUT)
        resp.raise_for_status()
        return resp.text

    def _get_dimensions(self, cube_id: str) -> Dict[str, Any]:
        """Return dimension metadata JSON for a cube."""
        url  = f"{BASE_URL}/cube/{cube_id}/dimensions/{self.lang}"
        resp = self.session.get(url, timeout=DEFAULT_TIMEOUT)
        resp.raise_for_status()
        return resp.json()

    @staticmethod
    def _labels(dimension: Dict[str, Any], codes: List[str], fx: bool) -> Dict[str, str]:
        """
        {code: name} from one dimension of a cube, whose items form a tree of headings. A name is the
        item's own text, with as many of its headings as it takes to tell the codes apart; a bare
        "3-month" always gets its heading, and "Total" is named by it.
        """
        paths: Dict[str, List[str]] = {}

        def walk(items: Any, above: List[str]) -> None:
            for item in items or []:
                path = above + [" ".join(str(item.get("name") or "").split())]
                walk(item.get("dimensionItems"), path)
                if item.get("id") is not None:
                    paths[str(item["id"])] = path

        walk(dimension.get("dimensionItems"), [])
        used: Dict[str, List[str]] = {}
        for code in codes:
            path = paths.get(code) or [code]
            quote = re.search(r"\b([A-Z]{3}) (\d+)$", path[-1]) if fx else None
            if quote:  # "Japan – JPY 100"
                path = [f"CHF per {quote.group(2)} {quote.group(1)}"]
            elif len(path) > 1 and path[-1] == "Total":
                path = path[:-1]
            used[code] = path
        depth = {code: 2 if len(path) > 1 and re.match(r"\d+[ -](day|week|month|year)s?$", path[-1]) else 1
                 for code, path in used.items()}
        while True:
            names = {code: ", ".join(path[-depth[code]:]) for code, path in used.items()}
            texts = list(names.values())
            twice = [c for c in names if texts.count(names[c]) > 1 and depth[c] < len(used[c])]
            if not twice:
                return names
            for code in twice:
                depth[code] += 1

    @classmethod
    def _series_names(cls, dimensions: Dict[str, Any], keys: List[str],
                      fx: bool = False) -> Tuple[Dict[str, str], List[str]]:
        """
        Plain names for the columns ("M0__USD1" is "CHF per 1 USD"), and apart from them the texts of
        the dimensions that are the same for every column ("Monthly average").
        """
        dims  = dimensions.get("dimensions") or []
        parts = {key: key.split("__") for key in keys}
        if not dims or not keys or any(len(p) != len(dims) for p in parts.values()):
            return {}, []
        codes   = [list(dict.fromkeys(p[i] for p in parts.values())) for i in range(len(dims))]
        labels  = [cls._labels(dim, codes[i], fx) for i, dim in enumerate(dims)]
        varying = [i for i in range(len(dims)) if len(codes[i]) > 1] or [len(dims) - 1]
        names   = {key: ", ".join(labels[i][p[i]] for i in varying) for key, p in parts.items()}
        return names, [labels[i][codes[i][0]] for i in range(len(dims)) if i not in varying]

    def _describe(self, cube_id: str, keys: List[str]) -> Dict[str, Any]:
        """Names, unit and shared description of the columns; without names if the lookup fails."""
        info = CUBES.get(cube_id, {})
        out: Dict[str, Any] = {}
        if info.get("unit"):
            codes = {code for key in keys for code in key.split("__")}
            out["unit"] = "; ".join([info["unit"]] + [text for code, text in info.get("other_units", {}).items()
                                                      if code in codes])
        try:
            names, shared = self._series_names(self._get_dimensions(cube_id), keys,
                                               info.get("category") == "exchange_rates")
        except (requests.exceptions.RequestException, ValueError):
            names, shared = {}, []
        if names:
            out["series_names"] = names
        if shared:
            out["note"] = ", ".join(shared)
        return out

    def _parse_csv(self, text: str) -> Dict[str, Any]:
        """
        Parse SNB semicolon CSV into wide-format rows.

        Handles 1-dim (Date;D0;Value) and 2-dim (Date;D0;D1;Value) layouts.
        Pivot: key = D0  for 1-dim, or  D0__D1  for 2-dim.
        """
        lines = text.strip().splitlines()
        cube_id  = ""
        pub_date = ""
        data_start = 0
        num_dims   = 1  # default

        for i, line in enumerate(lines):
            stripped = line.strip().strip('"')
            if line.startswith('"CubeId"') or line.startswith('CubeId'):
                parts = line.split(";")
                cube_id = parts[1].strip().strip('"') if len(parts) > 1 else ""
            elif line.startswith('"PublishingDate"') or line.startswith('PublishingDate'):
                parts = line.split(";")
                pub_date = parts[1].strip().strip('"') if len(parts) > 1 else ""
            elif line.startswith('"Date"') or line.startswith('Date'):
                # Count dimension columns
                header_parts = line.split(";")
                num_dims = len(header_parts) - 2  # subtract Date and Value
                data_start = i + 1
                break

        reader = csv.reader(lines[data_start:], delimiter=";")
        wide: Dict[str, Dict[str, Any]] = {}
        series_set: List[str] = []

        for row in reader:
            if len(row) < 3:
                continue
            date_str = row[0].strip().strip('"')
            if not date_str:
                continue

            raw_val = row[-1].strip().strip('"')  # last column always Value

            # Build pivot key from dimension columns
            if num_dims == 1:
                d0       = row[1].strip().strip('"')
                dim_key  = d0
            else:
                dims     = [row[j].strip().strip('"') for j in range(1, num_dims + 1)]
                dim_key  = "__".join(dims)

            if dim_key and dim_key not in series_set:
                series_set.append(dim_key)

            if date_str not in wide:
                wide[date_str] = {"date": date_str}

            if raw_val in ("", "..", "N/a", "N/A", "na", "NA", "-"):
                wide[date_str][dim_key] = None
            else:
                try:
                    wide[date_str][dim_key] = float(raw_val.replace(",", ""))
                except ValueError:
                    wide[date_str][dim_key] = raw_val

        rows = sorted(wide.values(), key=lambda r: r["date"])
        return {
            "cube_id":         cube_id,
            "publishing_date": pub_date,
            "series":          series_set,
            "data":            rows,
            "count":           len(rows),
        }

    @staticmethod
    def _period_end(text: str) -> Optional[datetime]:
        """First day after the period "2026-12-24", "2026-12", "2026-Q4" or "2026" (a day itself)."""
        try:
            if len(text) >= 10:
                return datetime.strptime(text[:10], "%Y-%m-%d")
            if len(text) == 7:
                year = int(text[:4])
                month = 3 * int(text[6]) if text[5] == "Q" else int(text[5:7])
                return datetime(year + (month == 12), 1 if month == 12 else month + 1, 1)
            if len(text) == 4:
                return datetime(int(text) + 1, 1, 1)
        except ValueError:
            pass
        return None

    @classmethod
    def _staleness(cls, rows: List[Dict[str, Any]], freq: str, pub_date: str,
                   end_date: Optional[str] = None) -> Dict[str, Any]:
        """
        Flag a cube whose newest observation is far older than its frequency allows. The SNB stopped
        updating some cubes (rendoblid / rendoblim end in July 2025, last published 2025-09-01)
        while still serving them, so the panel would present year-old yields as current. A request for
        a past range is measured against the end of that range.
        """
        latest = ""
        for row in rows:
            if any(isinstance(v, (int, float)) for k, v in row.items() if k != "date"):
                d = str(row.get("date", ""))
                if d > latest:
                    latest = d
        end = cls._period_end(latest)
        if end is None:
            return {}
        asked = cls._period_end((end_date or "").strip())
        until = min(datetime.now(), asked) if asked else datetime.now()
        max_age = {"daily": 30, "monthly": 120, "quarterly": 200, "annual": 550}.get(freq, 120)
        age_days = (until - end).days
        if age_days <= max_age:
            return {}
        notice = f"Latest SNB observation is {latest}"
        if pub_date:
            notice += f" (cube last published {pub_date})"
        notice += "; the SNB no longer updates this series, values are not current."
        return {"stale": True, "latest_observation": latest, "notice": notice}

    def _fetch_cube(self, cube_id: str, start_date: Optional[str] = None,
                    end_date: Optional[str] = None,
                    dim_sel: Optional[str] = None) -> Dict[str, Any]:
        try:
            text   = self._fetch_csv(cube_id, start_date, end_date, dim_sel)
            parsed = self._parse_csv(text)
            info   = CUBES.get(cube_id, {})
            stale  = self._staleness(parsed["data"], info.get("freq", ""), parsed["publishing_date"], end_date)
            return {
                **stale,
                **self._describe(cube_id, parsed["series"]),
                "success":         True,
                "cube":            cube_id,
                "cube_name":       info.get("name", cube_id),
                "category":        info.get("category", ""),
                "frequency":       info.get("freq", ""),
                "publishing_date": parsed["publishing_date"],
                "series":          parsed["series"],
                "series_notes":    info.get("series", ""),
                "data":            parsed["data"],
                "count":           parsed["count"],
                "source":          "Swiss National Bank",
                "url":             f"{BASE_URL}/cube/{cube_id}/data/csv/{self.lang}",
                "timestamp":       int(datetime.now(timezone.utc).timestamp()),
            }
        except requests.exceptions.RequestException as e:
            sc = e.response.status_code if e.response is not None else None
            return SNBError(cube_id, fc.request_error("The Swiss National Bank", e), sc).to_dict()
        except Exception as e:
            return SNBError(cube_id, str(e)).to_dict()

    # ------------------------------------------------------------------
    # Public convenience methods
    # ------------------------------------------------------------------

    def get_policy_rate(self, start_date: Optional[str] = None,
                        end_date: Optional[str] = None) -> Dict[str, Any]:
        """SNB policy rate, SARON, special rate and sight deposit rate (cube: snbgwdzid), one year by
        default: without a start this daily cube answers with its last few days only."""
        return self._fetch_cube("snbgwdzid", start_date or (None if end_date else fc.ago(years=1)), end_date,
                                dim_sel="D0(LZ,SARON,ENG,ZIGBL)")

    def get_money_market_rates(self, start_date: Optional[str] = None,
                               end_date: Optional[str] = None) -> Dict[str, Any]:
        """SARON and money market reference rates — monthly (cube: zimoma)."""
        return self._fetch_cube("zimoma", start_date, end_date,
                                dim_sel="D0(SARON,1TGT,EG3M)")

    def get_bond_yields_daily(self, start_date: Optional[str] = None,
                              end_date: Optional[str] = None) -> Dict[str, Any]:
        """Swiss Confederation bond yields — daily (cube: rendoblid)."""
        return self._fetch_cube("rendoblid", start_date, end_date,
                                dim_sel="D0(2J,5J,10J0,20J,30J)")

    def get_bond_yields_monthly(self, start_date: Optional[str] = None,
                                end_date: Optional[str] = None) -> Dict[str, Any]:
        """Swiss Confederation bond yields — monthly (cube: rendoblim)."""
        return self._fetch_cube("rendoblim", start_date, end_date,
                                dim_sel="D0(2J,5J,10J,20J,30J)")

    def get_exchange_rates_monthly(self, start_date: Optional[str] = None,
                                   end_date: Optional[str] = None) -> Dict[str, Any]:
        """CHF exchange rates vs major currencies — monthly averages (cube: devkum)."""
        return self._fetch_cube("devkum", start_date, end_date,
                                dim_sel="D0(M0),D1(EUR1,USD1,JPY100,GBP1,CNY100,CAD1,AUD1,SEK100,NOK100)")

    def get_exchange_rates_annual(self, start_date: Optional[str] = None,
                                  end_date: Optional[str] = None) -> Dict[str, Any]:
        """CHF exchange rates vs major currencies — annual (cube: devkua)."""
        return self._fetch_cube("devkua", start_date, end_date)

    def get_monetary_aggregates(self, start_date: Optional[str] = None,
                                end_date: Optional[str] = None) -> Dict[str, Any]:
        """M1, M2, M3 monetary aggregates — levels (cube: snbmonagg)."""
        return self._fetch_cube("snbmonagg", start_date, end_date,
                                dim_sel="D0(B),D1(GM1,GM2,GM3)")

    def get_monetary_aggregates_full(self, start_date: Optional[str] = None,
                                     end_date: Optional[str] = None) -> Dict[str, Any]:
        """Full monetary aggregates with all sub-components (cube: snbmonagg)."""
        return self._fetch_cube("snbmonagg", start_date, end_date)

    def get_fx_reserves(self, start_date: Optional[str] = None,
                        end_date: Optional[str] = None) -> Dict[str, Any]:
        """Foreign exchange reserves — IMF template (cube: snbimfra)."""
        return self._fetch_cube("snbimfra", start_date, end_date)

    def get_inflation_forecast(self, start_date: Optional[str] = None,
                               end_date: Optional[str] = None) -> Dict[str, Any]:
        """SNB conditional inflation forecast (cube: snbiprogq)."""
        return self._fetch_cube("snbiprogq", start_date, end_date)

    def get_overview(self, start_date: Optional[str] = None,
                     end_date: Optional[str] = None) -> Dict[str, Any]:
        """Key snapshot: policy rate, FX, M3, reserves."""
        results: Dict[str, Any] = {}
        for name, cube, ds in [
            ("policy_rate",   "snbgwdzid", "D0(LZ,SARON)"),
            ("exchange_rates","devkum",    "D0(M0),D1(EUR1,USD1,GBP1,JPY100)"),
            ("monetary_m3",   "snbmonagg", "D0(B),D1(GM3)"),
            ("fx_reserves",   "snbimfra",  None),
        ]:
            r = self._fetch_cube(cube, start_date, end_date, dim_sel=ds)
            results[name] = {
                "success": r.get("success"),
                "count":   r.get("count"),
                "latest":  r.get("data", [{}])[-1] if r.get("data") else None,
                "unit":    r.get("unit"),
                "series_names": r.get("series_names"),
            }
        return {
            "success":   True,
            "data":      results,
            "source":    "Swiss National Bank",
            "timestamp": int(datetime.now(timezone.utc).timestamp()),
        }

    def get_cube(self, cube_id: str, start_date: Optional[str] = None,
                 end_date: Optional[str] = None,
                 dim_sel: Optional[str] = None) -> Dict[str, Any]:
        """Fetch any SNB cube by ID with optional dimSel filter."""
        return self._fetch_cube(cube_id, start_date, end_date, dim_sel)

    def get_dimensions(self, cube_id: str) -> Dict[str, Any]:
        """Return all dimension codes for a cube (use to discover series codes)."""
        try:
            data = self._get_dimensions(cube_id)
            return {"success": True, "cube": cube_id, "data": data,
                    "source": "Swiss National Bank"}
        except requests.exceptions.RequestException as e:
            sc = e.response.status_code if e.response is not None else None
            return SNBError(cube_id, fc.request_error("The Swiss National Bank", e), sc).to_dict()
        except Exception as e:
            return SNBError(cube_id, str(e)).to_dict()

    def available_cubes(self) -> Dict[str, Any]:
        """Return catalogue of all known SNB cubes."""
        by_category: Dict[str, List] = {}
        for cid, info in CUBES.items():
            cat = info["category"]
            by_category.setdefault(cat, []).append({
                "cube":      cid,
                "name":      info["name"],
                "frequency": info["freq"],
                "series":    info.get("series", ""),
            })
        return {
            "success":   True,
            "data":      by_category,
            "groups":    GROUPS,
            "base_url":  BASE_URL,
            "source":    "Swiss National Bank",
            "timestamp": int(datetime.now(timezone.utc).timestamp()),
        }


# ---------------------------------------------------------------------------
# CLI entry point
# ---------------------------------------------------------------------------

COMMANDS = {
    "policy_rate":      "[start] [end]              — SNB policy rate + SARON",
    "saron":            "[start] [end]              — Money market reference rates (monthly)",
    "bond_yields":      "[start] [end]              — Confederation bond yields (monthly)",
    "bond_yields_d":    "[start] [end]              — Confederation bond yields (daily)",
    "exchange_rates":   "[start] [end]              — CHF per foreign currency, monthly averages",
    "exchange_rates_a": "[start] [end]              — CHF per foreign currency, annual averages",
    "monetary":         "[start] [end]              — M1/M2/M3 aggregates",
    "monetary_full":    "[start] [end]              — All monetary aggregate components",
    "fx_reserves":      "[start] [end]              — Foreign exchange reserves",
    "inflation":        "[start] [end]              — SNB inflation forecast",
    "overview":         "[start] [end]              — Key indicators snapshot",
    "cube":             "<cube_id> [start] [end] [dimSel]  — Any cube by ID",
    "dimensions":       "<cube_id>                  — Show dimension codes for a cube",
    "available":        "                           — List all cubes and groups",
}


def _a(n: int, d: Any = None) -> Any:
    return sys.argv[n] if len(sys.argv) > n and sys.argv[n] else d


def main() -> None:
    if len(sys.argv) < 2:
        print(json.dumps({
            "error":    "No command provided.",
            "usage":    "python snb_data.py <command> [args...]",
            "commands": COMMANDS,
        }, indent=2))
        sys.exit(1)

    cmd     = sys.argv[1].lower()
    wrapper = SNBWrapper()

    try:
        if cmd == "policy_rate":
            result = wrapper.get_policy_rate(_a(2), _a(3))
        elif cmd in ("saron", "money_market"):
            result = wrapper.get_money_market_rates(_a(2), _a(3))
        elif cmd == "bond_yields":
            result = wrapper.get_bond_yields_monthly(_a(2), _a(3))
        elif cmd == "bond_yields_d":
            result = wrapper.get_bond_yields_daily(_a(2), _a(3))
        elif cmd in ("exchange_rates", "fx"):
            result = wrapper.get_exchange_rates_monthly(_a(2), _a(3))
        elif cmd in ("exchange_rates_a", "fx_annual"):
            result = wrapper.get_exchange_rates_annual(_a(2), _a(3))
        elif cmd in ("monetary", "monetary_aggregates"):
            result = wrapper.get_monetary_aggregates(_a(2), _a(3))
        elif cmd == "monetary_full":
            result = wrapper.get_monetary_aggregates_full(_a(2), _a(3))
        elif cmd == "fx_reserves":
            result = wrapper.get_fx_reserves(_a(2), _a(3))
        elif cmd == "inflation":
            result = wrapper.get_inflation_forecast(_a(2), _a(3))
        elif cmd == "overview":
            result = wrapper.get_overview(_a(2), _a(3))
        elif cmd == "cube":
            if len(sys.argv) < 3:
                result = {"error": "cube requires <cube_id>"}
            else:
                result = wrapper.get_cube(sys.argv[2], _a(3), _a(4), _a(5))
        elif cmd == "dimensions":
            if len(sys.argv) < 3:
                result = {"error": "dimensions requires <cube_id>"}
            else:
                result = wrapper.get_dimensions(sys.argv[2])
        elif cmd in ("available", "cubes"):
            result = wrapper.available_cubes()
        else:
            result = {"error": f"Unknown command: {cmd}", "commands": COMMANDS}

        print(json.dumps(result, indent=2, ensure_ascii=False))

    except Exception as exc:
        print(json.dumps({
            "success":   False,
            "error":     str(exc),
            "traceback": traceback.format_exc(),
        }, indent=2))
        sys.exit(1)


if __name__ == "__main__":
    main()
