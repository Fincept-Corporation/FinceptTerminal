"""
ILOSTAT Data Wrapper
International labour statistics of the International Labour Organization (ILO).

Source: https://rplumber.ilo.org, the ILO's own data service (the one its
Rilostat package reads). The codes are those of https://ilostat.ilo.org/data/.

  Data:        /data/indicator/?id=<code>_<A|Q|M>&ref_area=&sex=&classif1=&classif2=
               &timefrom=<year>&timeto=<year>&type=both&format=.csv
  Catalogue:   /metadata/toc/<indicator|ref_area>?lang=en&format=.csv
  Code lists:  /metadata/dic?var=<ref_area|sex|classif1|classif2|obs_status>&lang=en&format=.csv

Authentication: None required - ILOSTAT is open data, no API key needed.

A key selects the figures, dot-separated:
    REF_AREA.FREQ.MEASURE.SEX.CLASSIF1[.CLASSIF2]
    e.g. "CAN.M.UNE_DEAP_RT.SEX_T.AGE_YTHADULT_YGE15"

    Empty or ALL leaves a dimension open, + joins values: "CAN+USA+GBR".
    Countries are three-letter codes; X01 is the world (see list_countries).

Returns JSON output for C++ integration.
"""

import sys
import csv
import json
import io
import re
import requests
import traceback
from typing import Dict, Any, List, Optional
from datetime import date

import fincept_connector as fc


# ---------------------------------------------------------------------------
# Constants
# ---------------------------------------------------------------------------

BASE_URL        = "https://rplumber.ilo.org"
DEFAULT_TIMEOUT = 60  # seconds

# ---------------------------------------------------------------------------
# Frequency codes
# ---------------------------------------------------------------------------
FREQ_ANNUAL    = "A"
FREQ_QUARTERLY = "Q"
FREQ_MONTHLY   = "M"
FREQ_NAMES     = {FREQ_ANNUAL: "annual", FREQ_QUARTERLY: "quarterly", FREQ_MONTHLY: "monthly"}

# The code of the total ("_T") in each classification.
TOTALS = {
    "SEX": "SEX_T",
    "AGE": "AGE_YTHADULT_YGE15",
    "ECO": "ECO_SECTOR_TOTAL",
    "OCU": "OCU_ISCO08_TOTAL",
    "STE": "STE_ICSE93_TOTAL",
    "SOC": "SOC_CONTIG_TOTAL",
}

# ---------------------------------------------------------------------------
# Common country code groups
# ---------------------------------------------------------------------------
G7_COUNTRIES  = "CAN+USA+GBR+DEU+FRA+ITA+JPN"
G20_COUNTRIES = "CAN+USA+GBR+DEU+FRA+ITA+JPN+AUS+BRA+CHN+IND+IDN+MEX+RUS+SAU+ZAF+KOR+TUR+ARG+X92"  # X92: EU 27
EU_COUNTRIES  = "AUT+BEL+BGR+HRV+CYP+CZE+DNK+EST+FIN+FRA+DEU+GRC+HUN+IRL+ITA+LVA+LTU+LUX+MLT+NLD+POL+PRT+ROU+SVK+SVN+ESP+SWE"


# ---------------------------------------------------------------------------
# Helper utilities
# ---------------------------------------------------------------------------

class ILOStatError(Exception):
    """A failure with a message for the user and one of the connector contract's codes."""

    def __init__(self, message: str, code: str):
        super().__init__(message)
        self.code = code


def _session() -> requests.Session:
    """Return a pre-configured requests Session."""
    s = requests.Session()
    s.headers.update({
        "User-Agent": "Fincept-Terminal/1.0",
        "Accept-Language": "en",
    })
    return s


def _parse_csv_response(text: str) -> List[Dict[str, Any]]:
    """
    Parse a CSV text body into a list of dicts.
    Uses the stdlib csv module to avoid requiring pandas.
    """
    reader = csv.DictReader(io.StringIO(text))
    rows = []
    for row in reader:
        cleaned = {}
        for k, v in row.items():
            k = k.strip().strip('"')
            v = v.strip()
            # Try numeric conversion
            try:
                cleaned[k] = float(v) if "." in v else int(v)
            except (ValueError, TypeError):
                cleaned[k] = v if v != "" else None
        rows.append(cleaned)
    return rows


def _indicator(code: str) -> tuple:
    """'DF_EMP_TEMP_SEX_AGE_NB_Q' -> ('EMP_TEMP_SEX_AGE_NB', 'Q'); no frequency in the code -> None."""
    code = code.strip().upper()
    if code.startswith("DF_"):
        code = code[3:]
    if code[-2:] in ("_A", "_Q", "_M"):
        return code[:-2], code[-1]
    return code, None


def _dimensions(indicator: str) -> List[str]:
    """The dimensions named in an indicator code: EMP_TEMP_SEX_AGE_NB has SEX and AGE, NOC means none."""
    return [part for part in indicator.split("_")[2:-1] if part != "NOC"]


def _values(text: Optional[str]) -> List[str]:
    """'CAN+USA' -> ['CAN', 'USA']; empty or ALL -> [] (everything)."""
    return [v for v in (text or "").strip().split("+") if v and v.upper() != "ALL"]


def _chosen(code: str, wanted: List[str]) -> bool:
    """True when `code` is asked for: by itself, or through its classification (ECO_ISIC4)."""
    return not wanted or any(code == w or code.startswith(w + "_") for w in wanted)


def _months(period: Any) -> Optional[tuple]:
    """First and last month of '2024', '2024-Q3', '2024Q3', '2024-09' or '2024M09'; None for other text."""
    m = re.match(r"^(\d{4})(?:-?(?:Q([1-4])|M?(\d{2})(?:-\d{2})?))?$", str(period or "").strip().upper())
    if not m:
        return None
    year = int(m.group(1)) * 12
    if m.group(2):
        first = year + 3 * int(m.group(2)) - 3
        return first, first + 2
    if m.group(3):
        first = year + int(m.group(3)) - 1
        return first, first
    return year, year + 11


def _period(time: str) -> str:
    """'2026M09' -> '2026-09', '2026Q3' -> '2026-Q3', '2026' as it is."""
    return time.replace("M", "-").replace("Q", "-Q")


def _unit(label: str, rows: List[Dict[str, Any]]) -> str:
    """The unit an indicator's official name gives, e.g. 'Unemployment rate by sex and age (%)'."""
    currencies = {r["CUR_LABEL"] for r in rows if r.get("CUR_LABEL")}
    if currencies:
        return currencies.pop().split(": ")[-1] if len(currencies) == 1 else "see CUR_LABEL"
    m = re.search(r"\(([^()]*)\)\s*$", label)
    if m:
        return "percent" if m.group(1) == "%" else m.group(1)
    return "hours per week" if "weekly hours" in label else ""


# ---------------------------------------------------------------------------
# Queries
# ---------------------------------------------------------------------------

class ILOStatWrapper:
    """Reads the ILO's data service. Every method returns a dict or raises ILOStatError / requests' errors."""

    def __init__(self):
        self.session = _session()

    # ------------------------------------------------------------------
    # Internal request helper
    # ------------------------------------------------------------------

    def _get_csv(self, path: str, params: Dict[str, Any]) -> str:
        """The CSV text of one request."""
        resp = self.session.get(f"{BASE_URL}/{path}", params={**params, "format": ".csv"}, timeout=DEFAULT_TIMEOUT)
        resp.raise_for_status()
        return resp.text

    # ------------------------------------------------------------------
    # Catalogue and code lists
    # ------------------------------------------------------------------

    def list_dataflows(self, topic_prefix: Optional[str] = None) -> Dict[str, Any]:
        """
        List all ILOSTAT indicators, one entry each, with the frequencies they come in.

        Args:
            topic_prefix: Optional filter, e.g. "EMP", "UNE", "EAR", "HOW", "LAP"
                          If supplied only indicators whose code contains it are returned.

        Returns dict:
            {
              "success": True,
              "data": [{"id": "DF_EMP_TEMP_SEX_AGE_NB", "name": "...", "agency": "ILO", ...}, ...],
              "count": N,
              "parameters": {"topic_prefix": ...}
            }
        """
        flows: Dict[str, Dict[str, Any]] = {}
        for r in self.get_table_of_contents()["data"]:
            flow = flows.setdefault(r["indicator"], {
                "id":          f"DF_{r['indicator']}",
                "name":        r["indicator.label"],
                "agency":      "ILO",
                "frequencies": "",
                "data_start":  r["data.start"],
                "data_end":    r["data.end"],
                "last_update": r["last.update"],
            })
            flow["frequencies"] = " ".join(filter(None, [flow["frequencies"], r["freq"]]))
        prefix = (topic_prefix or "").upper()
        dataflows = [f for f in flows.values() if prefix in f["id"]]
        return {
            "success":    True,
            "data":       dataflows,
            "count":      len(dataflows),
            "parameters": {"topic_prefix": topic_prefix},
        }

    def get_codelist(self, codelist_id: str) -> Dict[str, Any]:
        """
        Retrieve a code list.

        Common codelist IDs:
            CL_AREA  - country (three letters) and region codes used by ILO
            CL_SEX   - Sex disaggregation codes (SEX_T, SEX_M, SEX_F)
            CL_FREQ  - Frequency codes (A, Q, M)
            CL_ECO   - Economic activity classifications (broad sector, ISIC)
            CL_AGE   - Age group classifications
            CL_OCU   - Occupation classifications (skill level, ISCO)
            CL_STE, CL_CUR, CL_SOC, CL_EDU, ... - any other classification

        Returns dict with list of code entries.
        """
        name = codelist_id.strip().upper()
        name = name[3:] if name.startswith("CL_") else name
        tables = {"AREA": ["ref_area"], "SEX": ["sex"], "OBS_STATUS": ["obs_status"]}
        codes: Dict[str, str] = {}
        if name == "FREQ":
            codes = {k: v.capitalize() for k, v in FREQ_NAMES.items()}
        else:
            for table in tables.get(name, ["classif1", "classif2"]):
                for r in csv.DictReader(io.StringIO(self._get_csv("metadata/dic", {"var": table, "lang": "en"}))):
                    if name in tables or r[table].startswith(name + "_"):
                        codes[r[table]] = r[f"{table}.label"]
        if not codes:
            raise ILOStatError(f"ILOSTAT has no code list {codelist_id}. Use CL_AREA, CL_SEX, CL_FREQ, CL_AGE, "
                               "CL_ECO, CL_OCU, CL_STE, CL_CUR, CL_SOC or CL_EDU.", "bad_args")
        return {
            "success":      True,
            "codelist_id":  codelist_id,
            "agency":       "ILO",
            "data":         [{"id": k, "label": v} for k, v in codes.items()],
            "count":        len(codes),
        }

    def get_table_of_contents(
        self,
        segment:  str = "indicator",
        language: str = "en",
        search:   Optional[str] = None,
    ) -> Dict[str, Any]:
        """
        Download the ILOSTAT table of contents: one row per dataset with its id,
        frequency, unit, time range, last update and number of records.

        Args:
            segment:  "indicator" (default) or "ref_area"
            language: "en" (default), "fr", or "es"
            search:   Optional case-insensitive substring to filter indicator rows.

        Returns dict:
            {
              "success": True,
              "data": [{"id": "EMP_TEMP_SEX_AGE_NB_A", "indicator": "...", ...}, ...],
              "count": N
            }
        """
        if segment not in ("indicator", "ref_area"):
            raise ILOStatError("The table of contents comes by 'indicator' or by 'ref_area'.", "bad_args")
        rows = _parse_csv_response(self._get_csv(f"metadata/toc/{segment}", {"lang": language}))
        if search:
            search_lower = search.lower()
            rows = [
                r for r in rows
                if any(search_lower in str(v).lower() for v in r.values())
            ]
        return {
            "success":    True,
            "data":       rows,
            "count":      len(rows),
            "parameters": {"segment": segment, "language": language, "search": search},
        }

    # ------------------------------------------------------------------
    # Data retrieval
    # ------------------------------------------------------------------

    def get_data(
        self,
        indicator_code: str,
        key:            str = "ALL",
        start_period:   Optional[str] = None,
        end_period:     Optional[str] = None,
        detail:         str = "dataonly",
        whole:          bool = False,
    ) -> Dict[str, Any]:
        """
        Core data query: the figures of one indicator.

        Args:
            indicator_code: The indicator code, e.g. "UNE_DEAP_SEX_AGE_RT". A frequency at its
                            end ("..._Q") is used when the key names none.
            key:            Dot-separated dimension key, see the top of this file. "ALL" leaves
                            everything open. Frequency: annual when nothing names another one.
            start_period:   First year, quarter or month: "2010", "2010-Q1", "2010-01".
            end_period:     Last year, quarter or month.
            detail:         "dataonly" (default), or "full" to add the ILO's notes to each row.
            whole:          Keep all years even when every country and group is asked for.

        Returns:
            {
              "success": True,
              "indicator": "UNE_DEAP_SEX_AGE_RT",
              "indicator_name": "Unemployment rate by sex and age (%)",
              "unit":      "percent",
              "dataflow":  "ILO,DF_UNE_DEAP_SEX_AGE_RT",
              "key":       "USA.A.UNE_DEAP_RT.SEX_T.AGE_YTHADULT_YGE15",
              "source":    "LFS - Current Population Survey",
              "data": [
                {
                  "REF_AREA": "USA", "COUNTRY": "United States of America", "FREQ": "A",
                  "MEASURE": "UNE_DEAP_RT", "SEX": "SEX_T", "AGE": "AGE_YTHADULT_YGE15", ...,
                  "TIME_PERIOD": "2022", "OBS_VALUE": 3.6
                }, ...
              ],
              "count": N,
              "parameters": {...}
            }
        """
        indicator, frequency = _indicator(indicator_code)
        dimensions = _dimensions(indicator)
        parts = [] if key.strip().upper() == "ALL" else key.strip().split(".")
        if len(parts) > 3 + len(dimensions):
            raise ILOStatError(f"The key of {indicator} is {'.'.join(['REF_AREA.FREQ.MEASURE', *dimensions])}: "
                               f"{key} has too many parts.", "bad_args")
        if detail not in ("dataonly", "full"):
            raise ILOStatError("detail is 'dataonly' or 'full'.", "bad_args")
        limits = {"start": start_period, "end": end_period}
        for name, period in limits.items():
            if period and not _months(period):
                raise ILOStatError(f"The {name} is a year (2010), a quarter (2010-Q1) or a month (2010-01), "
                                   f"not '{period}'.", "bad_args")

        parts += [""] * (3 + len(dimensions) - len(parts))
        areas = [a.upper() for a in _values(parts[0])]
        if any(len(a) == 2 for a in areas):
            raise ILOStatError("ILOSTAT uses three-letter country codes: USA, GBR, DEU.", "bad_args")
        frequencies = [f.upper() for f in _values(parts[1])] or [frequency or FREQ_ANNUAL]
        if any(f not in FREQ_NAMES for f in frequencies):
            raise ILOStatError("The frequency is A (annual), Q (quarterly) or M (monthly).", "bad_args")
        wanted = {
            d: [TOTALS.get(d, v) if v == "_T" else v for v in _values(text)]
            for d, text in zip(dimensions, parts[3:])
        }

        note = []
        groups = [d for d in dimensions if d != "SEX"]
        # Two underscores make a code (ECO_ISIC4_C); ECO_ISIC4 names a whole classification.
        is_open = [d for d in groups if not wanted[d] or any(v.count("_") < 2 for v in wanted[d])]
        if not areas and is_open and not limits["start"] and not whole:
            limits["start"] = str(date.today().year - 2)
            note.append(f"All countries and groups: figures since {limits['start']}. "
                        "Name a country or a start year for more.")

        query: Dict[str, Any] = {"lang": "en", "type": "both"}
        if areas:
            query["ref_area"] = "+".join(areas)
        if wanted.get("SEX"):
            query["sex"] = "+".join(wanted["SEX"])
        for i, d in enumerate(groups, 1):
            if d not in is_open:
                query[f"classif{i}"] = "+".join(wanted[d])
        first = _months(limits["start"])
        last = _months(limits["end"])
        if first:
            query["timefrom"] = first[0] // 12
        if last:
            query["timeto"] = last[1] // 12

        rows: List[Dict[str, Any]] = []
        name = ""
        for f in frequencies:
            try:
                text = self._get_csv("data/indicator/", {**query, "id": f"{indicator}_{f}"})
            except requests.exceptions.HTTPError as e:
                # The service answers 400 to an id it does not have.
                if e.response is not None and e.response.status_code == 400:
                    raise ILOStatError(f"ILOSTAT has no {FREQ_NAMES[f]} dataset {indicator}. "
                                       "search_indicators finds the codes.", "bad_args") from None
                raise
            for r in csv.DictReader(io.StringIO(text)):
                try:
                    value = float(r["obs_value"])
                except (TypeError, ValueError):
                    continue
                span = _months(_period(r["time"]))
                if not span or (first and span[1] < first[0]) or (last and span[0] > last[1]):
                    continue
                codes = {"SEX": r.get("sex"), **{d: r.get(f"classif{i}") for i, d in enumerate(groups, 1)}}
                if any(not _chosen(codes[d] or "", wanted[d]) for d in dimensions):
                    continue
                name = name or r["indicator.label"]
                row = {"REF_AREA": r["ref_area"], "COUNTRY": r["ref_area.label"], "FREQ": f,
                       "MEASURE": "_".join(indicator.split("_")[:2] + indicator.split("_")[-1:])}
                for d in dimensions:
                    row[d] = codes[d]
                for i, d in enumerate(groups, 1):
                    row[f"{d}_LABEL"] = r.get(f"classif{i}.label") or None
                row["TIME_PERIOD"] = _period(r["time"])
                row["OBS_VALUE"] = value
                # A figure for a period that has not begun is a projection, whatever else it is.
                future = span[0] > date.today().year * 12 + date.today().month - 1
                row["OBS_STATUS"] = "Projection" if future else r.get("obs_status.label") or None
                row["SOURCE"] = r.get("source.label") or None
                if detail == "full":
                    row["NOTES"] = " | ".join(filter(None, (r.get(f"note_{n}.label") for n in
                                                            ("classif", "indicator", "source")))) or None
                rows.append(row)

        if not rows:
            period = " ".join(f"{word} {limits[k]}" for k, word in (("start", "from"), ("end", "to")) if limits[k])
            raise ILOStatError(" ".join(filter(None, [
                "ILOSTAT has no", "/".join(FREQ_NAMES[f] for f in frequencies), indicator, "figures for",
                "+".join(areas) or "any country", period])) + " with these filters.", "no_data")
        rows.sort(key=lambda r: tuple(str(r.get(c) or "") for c in ("REF_AREA", "FREQ", *dimensions, "TIME_PERIOD")))
        projected = min((r["TIME_PERIOD"] for r in rows if r["OBS_STATUS"] == "Projection"), default=None)
        if projected:
            note.append(f"Figures from {projected} on are projections.")
        sources = sorted({r["SOURCE"] for r in rows if r["SOURCE"]})
        return {
            "success":        True,
            "indicator":      indicator,
            "indicator_name": name,
            "unit":           _unit(name, rows),
            "dataflow":       f"ILO,DF_{indicator}",
            "key":            key,
            "source":         ", ".join(sources) if len(sources) <= 3 else f"{len(sources)} national and ILO sources",
            "note":           " ".join(note),
            "data":           rows,
            "count":          len(rows),
            "parameters": {
                "start_period": limits["start"],
                "end_period":   limits["end"],
                "detail":       detail,
            },
        }

    # ------------------------------------------------------------------
    # High-level, domain-specific convenience methods
    # ------------------------------------------------------------------

    def _topic(self, topic: str, indicator_code: str, key: List[str], start_period, end_period) -> Dict[str, Any]:
        result = self.get_data(indicator_code, ".".join(key), start_period, end_period)
        result["topic"] = topic
        return result

    def get_unemployment(
        self,
        countries:    str = "ALL",
        frequency:    str = FREQ_ANNUAL,
        sex:          str = "SEX_T",
        age_group:    str = "AGE_YTHADULT_YGE15",
        start_period: Optional[str] = None,
        end_period:   Optional[str] = None,
    ) -> Dict[str, Any]:
        """
        Fetch the unemployment rate (percent), as measured by each country's own survey.
        UNE_2EAP_SEX_AGE_RT holds the ILO's modelled estimates instead.

        Args:
            countries:    Three-letter country code(s). Use + for multiple: "USA+DEU+FRA", "ALL" for all.
            frequency:    "A" (annual), "Q" (quarterly), "M" (monthly)
            sex:          "SEX_T" (total), "SEX_M" (male), "SEX_F" (female)
            age_group:    Common values:
                              "AGE_YTHADULT_YGE15"   - 15 and over (standard)
                              "AGE_YTHADULT_Y15-24"  - youth 15-24
                              "AGE_YTHADULT_YGE25"   - adult 25 and over
            start_period: e.g. "2000"
            end_period:   e.g. "2023"

        Returns standard data dict.
        """
        return self._topic("unemployment_rate", "UNE_DEAP_SEX_AGE_RT",
                           [countries, frequency, "UNE_DEAP_RT", sex, age_group], start_period, end_period)

    def get_employment(
        self,
        countries:    str = "ALL",
        frequency:    str = FREQ_ANNUAL,
        sex:          str = "SEX_T",
        age_group:    str = "AGE_YTHADULT_YGE15",
        start_period: Optional[str] = None,
        end_period:   Optional[str] = None,
    ) -> Dict[str, Any]:
        """
        Fetch employment by sex and age (thousands of persons).

        Common age group codes:
            "AGE_YTHADULT_YGE15"    - 15 and over [default, also "_T"]
            "AGE_YTHADULT_Y15-24"   - Youth 15-24
            "AGE_5YRBANDS_YGE65"    - 65 and over
        """
        return self._topic("employment_total", "EMP_TEMP_SEX_AGE_NB",
                           [countries, frequency, "EMP_TEMP_NB", sex, age_group], start_period, end_period)

    def get_employment_to_population_ratio(
        self,
        countries:    str = "ALL",
        frequency:    str = FREQ_ANNUAL,
        sex:          str = "SEX_T",
        age_group:    str = "AGE_YTHADULT_YGE15",
        start_period: Optional[str] = None,
        end_period:   Optional[str] = None,
    ) -> Dict[str, Any]:
        """Fetch the employment-to-population ratio (percent)."""
        return self._topic("employment_to_population_ratio", "EMP_DWAP_SEX_AGE_RT",
                           [countries, frequency, "EMP_DWAP_RT", sex, age_group], start_period, end_period)

    def get_labour_force_participation(
        self,
        countries:    str = "ALL",
        frequency:    str = FREQ_ANNUAL,
        sex:          str = "SEX_T",
        age_group:    str = "AGE_YTHADULT_YGE15",
        start_period: Optional[str] = None,
        end_period:   Optional[str] = None,
    ) -> Dict[str, Any]:
        """Fetch the labour force participation rate (percent)."""
        return self._topic("labour_force_participation_rate", "EAP_DWAP_SEX_AGE_RT",
                           [countries, frequency, "EAP_DWAP_RT", sex, age_group], start_period, end_period)

    def get_wages(
        self,
        countries:        str = "ALL",
        frequency:        str = FREQ_ANNUAL,
        wage_type:        str = "monthly",
        sex:              str = "SEX_T",
        currency:         str = "CUR_TYPE_LCU",
        start_period:     Optional[str] = None,
        end_period:       Optional[str] = None,
    ) -> Dict[str, Any]:
        """
        Fetch average earnings of employees, or the minimum wage (annual figures only).

        Args:
            wage_type: "hourly"  - average hourly earnings (EAR_EHRA_SEX_CUR_NB)
                       "monthly" - average monthly earnings (EAR_EMTA_SEX_CUR_NB) [default]
                       "minimum" - monthly minimum wage (EAR_INEE_CUR_NB, no sex dimension)
            currency:  "CUR_TYPE_LCU"  - local currency [default]
                       "CUR_TYPE_USD"  - US dollars
                       "CUR_TYPE_PPP"  - 2021 PPP dollars
        """
        if wage_type == "minimum":
            code, key = "EAR_INEE_CUR_NB", [countries, frequency, "EAR_INEE_NB", currency]
        elif wage_type == "hourly":
            code, key = "EAR_EHRA_SEX_CUR_NB", [countries, frequency, "EAR_EHRA_NB", sex, currency]
        elif wage_type == "monthly":
            code, key = "EAR_EMTA_SEX_CUR_NB", [countries, frequency, "EAR_EMTA_NB", sex, currency]
        else:
            raise ILOStatError("wage_type is monthly, hourly or minimum.", "bad_args")
        return self._topic(f"wages_{wage_type}", code, key, start_period, end_period)

    def get_gender_wage_gap(
        self,
        countries:    str = "ALL",
        frequency:    str = FREQ_ANNUAL,
        occupation:   str = "OCU_ISCO08_TOTAL",
        start_period: Optional[str] = None,
        end_period:   Optional[str] = None,
    ) -> Dict[str, Any]:
        """
        Fetch the gender wage gap by occupation (percent).

        Args:
            occupation: "OCU_ISCO08_TOTAL" - all occupations [default]
                        "OCU_ISCO08"       - every ISCO-08 major group
        """
        return self._topic("gender_wage_gap", "EAR_GGAP_OCU_RT",
                           [countries, frequency, "EAR_GGAP_RT", occupation], start_period, end_period)

    def get_hours_of_work(
        self,
        countries:      str = "ALL",
        frequency:      str = FREQ_ANNUAL,
        sex:            str = "SEX_T",
        economic_act:   str = "ECO_SECTOR_TOTAL",
        start_period:   Optional[str] = None,
        end_period:     Optional[str] = None,
    ) -> Dict[str, Any]:
        """
        Fetch average weekly hours actually worked per employed person.

        Args:
            economic_act: "ECO_SECTOR_TOTAL" - all activities [default]
                          "ECO_ISIC4"        - every ISIC Rev.4 section, or one of them: "ECO_ISIC4_C"
        """
        return self._topic("hours_of_work_mean_weekly", "HOW_TEMP_SEX_ECO_NB",
                           [countries, frequency, "HOW_TEMP_NB", sex, economic_act], start_period, end_period)

    def get_labour_income_share(
        self,
        countries:    str = "ALL",
        frequency:    str = FREQ_ANNUAL,
        start_period: Optional[str] = None,
        end_period:   Optional[str] = None,
    ) -> Dict[str, Any]:
        """Fetch the labour income share as % of GDP (ILO modelled estimates, SDG 10.4.1)."""
        return self._topic("labour_income_share", "LAP_2GDP_NOC_RT",
                           [countries, frequency, "LAP_2GDP_RT"], start_period, end_period)

    def get_working_poverty(
        self,
        countries:    str = "ALL",
        frequency:    str = FREQ_ANNUAL,
        sex:          str = "SEX_T",
        age_group:    str = "AGE_YTHADULT_YGE15",
        start_period: Optional[str] = None,
        end_period:   Optional[str] = None,
    ) -> Dict[str, Any]:
        """Fetch the working poverty rate: employed persons below the international poverty line (SDG 1.1.1, percent)."""
        return self._topic("working_poverty_rate", "SDG_0111_SEX_AGE_RT",
                           [countries, frequency, "SDG_0111_RT", sex, age_group], start_period, end_period)

    def get_employment_by_sector(
        self,
        countries:      str = "ALL",
        frequency:      str = FREQ_ANNUAL,
        sex:            str = "SEX_T",
        sector:         str = "ECO_ISIC4",
        start_period:   Optional[str] = None,
        end_period:     Optional[str] = None,
    ) -> Dict[str, Any]:
        """
        Fetch employment by economic activity (thousands of persons).

        Args:
            sector: "ECO_ISIC4"        - every ISIC Rev.4 section and the total [default]
                    "ECO_SECTOR"       - agriculture, industry, services and the total
                    "ECO_ISIC4_C"      - one section (list_economic_activity_codes names them)
                    "_T"               - the total only
        """
        return self._topic("employment_by_sector", "EMP_TEMP_SEX_ECO_NB",
                           [countries, frequency, "EMP_TEMP_NB", sex, sector], start_period, end_period)

    def get_employment_by_occupation(
        self,
        countries:      str = "ALL",
        frequency:      str = FREQ_ANNUAL,
        sex:            str = "SEX_T",
        occupation:     str = "OCU_ISCO08",
        start_period:   Optional[str] = None,
        end_period:     Optional[str] = None,
    ) -> Dict[str, Any]:
        """
        Fetch employment by occupation (thousands of persons).

        Args:
            occupation: "OCU_ISCO08"   - every ISCO-08 major group and the total [default]
                        "OCU_SKILL"    - by skill level
                        "OCU_ISCO08_1" - one group (list_occupation_codes names them)
                        "_T"           - the total only
        """
        return self._topic("employment_by_occupation", "EMP_TEMP_SEX_OCU_NB",
                           [countries, frequency, "EMP_TEMP_NB", sex, occupation], start_period, end_period)

    def get_employment_by_status(
        self,
        countries:      str = "ALL",
        frequency:      str = FREQ_ANNUAL,
        sex:            str = "SEX_T",
        status:         str = "STE_ICSE93",
        start_period:   Optional[str] = None,
        end_period:     Optional[str] = None,
    ) -> Dict[str, Any]:
        """
        Fetch employment by status in employment (thousands of persons).

        Args:
            status: "STE_ICSE93"    - employees, employers, own-account workers, ... and the total [default]
                    "STE_AGGREGATE" - employees and self-employed
                    "STE_ICSE93_1"  - one status (get_codelist CL_STE names them)
                    "_T"            - the total only
        """
        return self._topic("employment_by_status_in_employment", "EMP_TEMP_SEX_STE_NB",
                           [countries, frequency, "EMP_TEMP_NB", sex, status], start_period, end_period)

    def get_informal_employment(
        self,
        countries:    str = "ALL",
        frequency:    str = FREQ_ANNUAL,
        sex:          str = "SEX_T",
        start_period: Optional[str] = None,
        end_period:   Optional[str] = None,
    ) -> Dict[str, Any]:
        """Fetch the informal employment rate (percent). Many high-income countries report none."""
        return self._topic("informal_employment", "EMP_NIFL_SEX_RT",
                           [countries, frequency, "EMP_NIFL_RT", sex], start_period, end_period)

    def get_social_protection_coverage(
        self,
        countries:    str = "ALL",
        frequency:    str = FREQ_ANNUAL,
        sex:          str = "SEX_T",
        start_period: Optional[str] = None,
        end_period:   Optional[str] = None,
    ) -> Dict[str, Any]:
        """Fetch the share of people covered by at least one social protection benefit (SDG 1.3.1, percent)."""
        return self._topic("social_protection_coverage", "SDG_0131_SEX_SOC_RT",
                           [countries, frequency, "SDG_0131_RT", sex, "_T"], start_period, end_period)

    def get_country_profile(
        self,
        country:      str,
        start_period: Optional[str] = None,
        end_period:   Optional[str] = None,
    ) -> Dict[str, Any]:
        """
        Fetch a comprehensive labour market profile for a single country.

        Runs multiple queries and bundles results into one response. A topic the
        country has no figures for holds an "error" instead of data.

        Args:
            country:      Three-letter country code, e.g. "DEU", "IND", "BRA"
            start_period: e.g. "2010"
            end_period:   e.g. "2023"

        Returns:
            {
              "success": True,
              "country": "DEU",
              "data": {
                "unemployment_rate": {...},
                "employment_to_pop": {...},
                "labour_force_participation": {...},
                "hours_of_work": {...},
                "wages_monthly": {...},
                "labour_income_share": {...},
              },
              "parameters": {...}
            }
        """
        topics = {
            "unemployment_rate":          self.get_unemployment,
            "employment_to_pop":          self.get_employment_to_population_ratio,
            "labour_force_participation": self.get_labour_force_participation,
            "hours_of_work":              self.get_hours_of_work,
            "wages_monthly":              self.get_wages,
            "labour_income_share":        self.get_labour_income_share,
        }
        profile: Dict[str, Any] = {}
        failure = None
        for topic, fetch in topics.items():
            try:
                profile[topic] = fetch(countries=country, start_period=start_period, end_period=end_period)
            except ILOStatError as exc:
                failure = failure or exc
                profile[topic] = {"error": str(exc)}
        if all("error" in part for part in profile.values()):
            raise failure
        return {
            "success":    True,
            "country":    country,
            "data":       profile,
            "parameters": {
                "country":      country,
                "start_period": start_period,
                "end_period":   end_period,
            },
        }

    def get_sdg_indicator(
        self,
        sdg_code:     str,
        countries:    str = "ALL",
        frequency:    str = FREQ_ANNUAL,
        start_period: Optional[str] = None,
        end_period:   Optional[str] = None,
    ) -> Dict[str, Any]:
        """
        Fetch a specific SDG labour market indicator, with every group it is published for.

        Common SDG codes available in ILOSTAT:
            "SDG_0111_SEX_AGE_RT"   - 1.1.1  Working poverty rate
            "SDG_0131_SEX_SOC_RT"   - 1.3.1  Social protection coverage
            "SDG_0552_NOC_RT"       - 5.5.2  Women in senior and middle management
            "SDG_0821_NOC_RT"       - 8.2.1  Annual growth rate of output per worker
            "SDG_0831_SEX_ECO_RT"   - 8.3.1  Informal employment
            "SDG_0851_SEX_OCU_NB"   - 8.5.1  Average hourly earnings
            "SDG_0852_SEX_AGE_RT"   - 8.5.2  Unemployment rate
            "SDG_0861_SEX_RT"       - 8.6.1  Youth not in education, employment or training (NEET)
            "SDG_A871_SEX_AGE_RT"   - 8.7.1  Children in economic activity
            "SDG_F881_SEX_MIG_RT"   - 8.8.1  Fatal occupational injuries per 100,000 workers
            "SDG_N881_SEX_MIG_RT"   - 8.8.1  Non-fatal occupational injuries per 100,000 workers
            "SDG_0882_NOC_RT"       - 8.8.2  National compliance with labour rights (score)
            "SDG_1041_NOC_RT"       - 10.4.1 Labour income share (% of GDP)

        Args:
            sdg_code:  The full indicator code, e.g. "SDG_0852_SEX_AGE_RT"
            countries: Three-letter country code(s) or "ALL"
            frequency: "A" (the SDG indicators are annual)

        Returns standard data dict.
        """
        return self._topic(f"sdg_{sdg_code}", sdg_code, [countries, frequency], start_period, end_period)

    # ------------------------------------------------------------------
    # Whole datasets
    # ------------------------------------------------------------------

    def get_bulk_data(
        self,
        indicator_id:    str,
        ref_area:        Optional[str] = None,
        start_period:    Optional[str] = None,
        end_period:      Optional[str] = None,
        max_rows:        Optional[int] = None,
    ) -> Dict[str, Any]:
        """
        Download the full dataset of an indicator: every group, every year.

        Args:
            indicator_id: The dataset id of the table of contents, e.g. "EMP_TEMP_SEX_AGE_NB_Q".
                          Without a frequency at the end: annual figures.
            ref_area:     Optional three-letter country code, e.g. "DEU".
                          If omitted, ALL countries are requested.
            start_period: Start year/date, e.g. "2010".
            end_period:   End year/date, e.g. "2023".
            max_rows:     Cap on rows returned in the response (applied after fetch).

        Returns standard data dict.
        """
        result = self.get_data(indicator_id, ref_area or "ALL", start_period, end_period, whole=True)
        if max_rows and result["count"] > max_rows:
            result["note"] = " ".join(filter(None, [result["note"], f"{max_rows} of {result['count']} rows."]))
            result["data"]  = result["data"][:max_rows]
            result["count"] = len(result["data"])
        result["indicator_id"] = indicator_id
        return result

    # ------------------------------------------------------------------
    # Search / discovery helpers
    # ------------------------------------------------------------------

    def search_indicators(self, query: str, language: str = "en") -> Dict[str, Any]:
        """
        Search the ILOSTAT table of contents for matching indicators.

        Wraps get_table_of_contents() with a search filter.

        Args:
            query:    Free-text search string (case-insensitive substring match).
            language: "en", "fr", or "es"

        Returns standard data dict with matching TOC rows.
        """
        return self.get_table_of_contents(segment="indicator", language=language, search=query)

    def list_countries(self) -> Dict[str, Any]:
        """
        Return the ILO area code list (three-letter country codes + ILO region aggregates).
        """
        return self.get_codelist("CL_AREA")

    def list_sex_codes(self) -> Dict[str, Any]:
        """Return sex disaggregation codes (SEX_T, SEX_M, SEX_F)."""
        return self.get_codelist("CL_SEX")

    def list_age_codes(self) -> Dict[str, Any]:
        """Return age group codes used in ILOSTAT."""
        return self.get_codelist("CL_AGE")

    def list_economic_activity_codes(self) -> Dict[str, Any]:
        """Return economic activity codes: broad sectors and ISIC (CL_ECO)."""
        return self.get_codelist("CL_ECO")

    def list_occupation_codes(self) -> Dict[str, Any]:
        """Return occupation codes: skill levels and ISCO (CL_OCU)."""
        return self.get_codelist("CL_OCU")

    def get_available_indicators_summary(self) -> Dict[str, Any]:
        """
        Return a curated static reference of the most commonly used
        ILOSTAT indicator codes, grouped by topic.

        This is a fast local reference - use get_table_of_contents() or
        list_dataflows() for the live, complete catalogue.
        """
        indicators = {
            "employment": [
                {"code": "EMP_TEMP_SEX_AGE_NB",  "freq": ["A", "Q", "M"], "description": "Employment by sex and age (thousands)"},
                {"code": "EMP_TEMP_SEX_ECO_NB",  "freq": ["A", "Q", "M"], "description": "Employment by sex and economic activity (thousands)"},
                {"code": "EMP_TEMP_SEX_OCU_NB",  "freq": ["A", "Q", "M"], "description": "Employment by sex and occupation (thousands)"},
                {"code": "EMP_TEMP_SEX_STE_NB",  "freq": ["A", "Q", "M"], "description": "Employment by sex and status in employment (thousands)"},
                {"code": "EMP_DWAP_SEX_AGE_RT",  "freq": ["A", "Q", "M"], "description": "Employment-to-population ratio by sex and age (%)"},
                {"code": "EMP_2EMP_SEX_AGE_NB",  "freq": ["A"],            "description": "Employment by sex and age, ILO modelled estimates (thousands)"},
                {"code": "EMP_2WAP_SEX_AGE_RT",  "freq": ["A"],            "description": "Employment-to-population ratio, ILO modelled estimates (%)"},
                {"code": "EMP_NIFL_SEX_RT",      "freq": ["A", "Q", "M"], "description": "Informal employment rate by sex (%)"},
            ],
            "unemployment": [
                {"code": "UNE_DEAP_SEX_AGE_RT",  "freq": ["A", "Q", "M"], "description": "Unemployment rate by sex and age, national surveys (%)"},
                {"code": "UNE_2EAP_SEX_AGE_RT",  "freq": ["A"],            "description": "Unemployment rate by sex and age, ILO modelled estimates (%)"},
                {"code": "UNE_TUNE_SEX_AGE_NB",  "freq": ["A", "Q", "M"], "description": "Unemployment by sex and age (thousands)"},
                {"code": "UNE_2UNE_SEX_AGE_NB",  "freq": ["A"],            "description": "Unemployment by sex and age, ILO modelled estimates (thousands)"},
            ],
            "labour_force": [
                {"code": "EAP_DWAP_SEX_AGE_RT",  "freq": ["A", "Q", "M"], "description": "Labour force participation rate by sex and age (%)"},
                {"code": "EAP_2WAP_SEX_AGE_RT",  "freq": ["A"],            "description": "Labour force participation rate, ILO modelled estimates (%)"},
                {"code": "EAP_TEAP_SEX_AGE_NB",  "freq": ["A", "Q", "M"], "description": "Labour force by sex and age (thousands)"},
                {"code": "POP_XWAP_SEX_AGE_NB",  "freq": ["A", "Q", "M"], "description": "Working-age population by sex and age (thousands)"},
            ],
            "wages_earnings": [
                {"code": "EAR_EHRA_SEX_CUR_NB",  "freq": ["A"],            "description": "Average hourly earnings of employees by sex and currency"},
                {"code": "EAR_EMTA_SEX_CUR_NB",  "freq": ["A"],            "description": "Average monthly earnings of employees by sex and currency"},
                {"code": "EAR_INEE_CUR_NB",      "freq": ["A"],            "description": "Monthly minimum wage by currency"},
                {"code": "EAR_GGAP_OCU_RT",      "freq": ["A"],            "description": "Gender wage gap by occupation (%)"},
                {"code": "EAR_XTLP_SEX_RT",      "freq": ["A"],            "description": "Low pay rate by sex (%)"},
                {"code": "SDG_0851_SEX_OCU_NB",  "freq": ["A"],            "description": "SDG 8.5.1 average hourly earnings by sex and occupation (local currency)"},
            ],
            "currency_codes_cur": {
                "CUR_TYPE_LCU": "Local currency",
                "CUR_TYPE_USD": "US dollars",
                "CUR_TYPE_PPP": "2021 PPP dollars",
            },
            "hours_of_work": [
                {"code": "HOW_TEMP_SEX_ECO_NB",  "freq": ["A", "Q", "M"], "description": "Average weekly hours per employed person by sex and economic activity"},
                {"code": "HOW_XEES_SEX_ECO_NB",  "freq": ["A", "Q", "M"], "description": "Average weekly hours per employee by sex and economic activity"},
                {"code": "EMP_TEMP_SEX_HOW_NB",  "freq": ["A", "Q"],       "description": "Employment by sex and weekly hours actually worked (thousands)"},
            ],
            "labour_income_productivity": [
                {"code": "LAP_2GDP_NOC_RT",      "freq": ["A"],            "description": "Labour income share, ILO modelled estimates (% of GDP)"},
                {"code": "LAP_2LID_QTL_RT",      "freq": ["A"],            "description": "Labour income distribution by decile, ILO modelled estimates (%)"},
                {"code": "LAP_2FTM_NOC_RT",      "freq": ["A"],            "description": "Gender income gap, ILO modelled estimates (%)"},
                {"code": "SDG_1041_NOC_RT",      "freq": ["A"],            "description": "SDG 10.4.1 labour income share (% of GDP)"},
            ],
            "social_protection_poverty": [
                {"code": "SDG_0111_SEX_AGE_RT",  "freq": ["A"],            "description": "SDG 1.1.1 working poverty rate (%)"},
                {"code": "SDG_0131_SEX_SOC_RT",  "freq": ["A"],            "description": "SDG 1.3.1 social protection coverage (%)"},
            ],
            "sdg_indicators": [
                {"code": "SDG_0552_NOC_RT",      "freq": ["A"],            "description": "SDG 5.5.2 women in senior and middle management (%)"},
                {"code": "SDG_0821_NOC_RT",      "freq": ["A"],            "description": "SDG 8.2.1 annual growth rate of output per worker (%)"},
                {"code": "SDG_0831_SEX_ECO_RT",  "freq": ["A"],            "description": "SDG 8.3.1 informal employment by sex and economic activity (%)"},
                {"code": "SDG_0852_SEX_AGE_RT",  "freq": ["A"],            "description": "SDG 8.5.2 unemployment rate (%)"},
                {"code": "SDG_0861_SEX_RT",      "freq": ["A"],            "description": "SDG 8.6.1 youth not in education, employment or training (%)"},
                {"code": "SDG_A871_SEX_AGE_RT",  "freq": ["A"],            "description": "SDG 8.7.1 children in economic activity (%)"},
                {"code": "SDG_F881_SEX_MIG_RT",  "freq": ["A"],            "description": "SDG 8.8.1 fatal occupational injuries per 100,000 workers"},
                {"code": "SDG_N881_SEX_MIG_RT",  "freq": ["A"],            "description": "SDG 8.8.1 non-fatal occupational injuries per 100,000 workers"},
                {"code": "SDG_0882_NOC_RT",      "freq": ["A"],            "description": "SDG 8.8.2 national compliance with labour rights (score)"},
            ],
            "country_groups": {
                "G7":  G7_COUNTRIES,
                "G20": G20_COUNTRIES,
                "EU":  EU_COUNTRIES,
            },
            "dimension_notes": {
                "key_order":         "REF_AREA.FREQ.MEASURE.SEX.CLASSIF1[.CLASSIF2]",
                "wildcard":          "Leave a dimension empty, or use ALL",
                "or_operator":       "Use + between values, e.g. CAN+USA+GBR",
                "freq_codes":        {"A": "Annual", "Q": "Quarterly", "M": "Monthly"},
                "sex_codes":         {"SEX_T": "Total", "SEX_M": "Male", "SEX_F": "Female"},
                "common_age_codes":  {
                    "AGE_YTHADULT_YGE15":  "15 and over",
                    "AGE_YTHADULT_Y15-24": "Youth 15-24",
                    "AGE_YTHADULT_YGE25":  "Adults 25+",
                    "_T":                  "Total (15 and over)",
                },
            },
        }
        return {
            "success": True,
            "data":    indicators,
            "sector_codes_eco": {
                "ECO_ISIC4_TOTAL": "Total (all sectors)",
                "ECO_ISIC4_A":     "Agriculture, forestry and fishing",
                "ECO_ISIC4_B":     "Mining and quarrying",
                "ECO_ISIC4_C":     "Manufacturing",
                "ECO_ISIC4_D":     "Electricity, gas, steam supply",
                "ECO_ISIC4_E":     "Water supply, sewerage, waste",
                "ECO_ISIC4_F":     "Construction",
                "ECO_ISIC4_G":     "Wholesale and retail trade",
                "ECO_ISIC4_H":     "Transportation and storage",
                "ECO_ISIC4_I":     "Accommodation and food service",
                "ECO_ISIC4_J":     "Information and communication",
                "ECO_ISIC4_K":     "Financial and insurance activities",
                "ECO_ISIC4_L":     "Real estate activities",
                "ECO_ISIC4_M":     "Professional, scientific and technical",
                "ECO_ISIC4_N":     "Administrative and support services",
                "ECO_ISIC4_O":     "Public administration and defence",
                "ECO_ISIC4_P":     "Education",
                "ECO_ISIC4_Q":     "Human health and social work",
                "ECO_ISIC4_R":     "Arts, entertainment and recreation",
                "ECO_ISIC4_S":     "Other service activities",
            },
            "occupation_codes_ocu": {
                "OCU_ISCO08_TOTAL": "Total all occupations",
                "OCU_ISCO08_1":     "Managers",
                "OCU_ISCO08_2":     "Professionals",
                "OCU_ISCO08_3":     "Technicians and associate professionals",
                "OCU_ISCO08_4":     "Clerical support workers",
                "OCU_ISCO08_5":     "Service and sales workers",
                "OCU_ISCO08_6":     "Skilled agricultural workers",
                "OCU_ISCO08_7":     "Craft and related trades workers",
                "OCU_ISCO08_8":     "Plant and machine operators",
                "OCU_ISCO08_9":     "Elementary occupations",
                "OCU_ISCO08_0":     "Armed forces occupations",
            },
            "status_codes_ste": {
                "STE_ICSE93_TOTAL": "Total",
                "STE_ICSE93_1":     "Employees",
                "STE_ICSE93_2":     "Employers",
                "STE_ICSE93_3":     "Own-account workers",
                "STE_ICSE93_4":     "Members of producers cooperatives",
                "STE_ICSE93_5":     "Contributing family workers",
                "STE_ICSE93_6":     "Workers not classifiable by status",
            },
            "api_info": {
                "base_url":        BASE_URL,
                "toc_url":         f"{BASE_URL}/metadata/toc/indicator",
                "toc_ref_area_url": f"{BASE_URL}/metadata/toc/ref_area",
                "authentication":  "None required - open data",
            },
        }


# ---------------------------------------------------------------------------
# CLI entry point (invoked by C++ Python bridge)
# ---------------------------------------------------------------------------

COMMANDS = {
    # Short aliases (preferred)
    "unemployment":             "[countries] [frequency] [sex] [age_group] [start] [end]",
    "employment":               "[countries] [frequency] [sex] [age_group] [start] [end]",
    "emp_to_pop":               "[countries] [frequency] [sex] [age_group] [start] [end]",
    "lfpr":                     "[countries] [frequency] [sex] [age_group] [start] [end]",
    "wages":                    "[countries] [frequency] [wage_type] [sex] [currency] [start] [end]",
    "gender_wage_gap":          "[countries] [frequency] [occupation] [start] [end]",
    "hours_of_work":            "[countries] [frequency] [sex] [economic_act] [start] [end]",
    "labour_income_share":      "[countries] [frequency] [start] [end]",
    "working_poverty":          "[countries] [frequency] [sex] [age_group] [start] [end]",
    "emp_by_sector":            "[countries] [frequency] [sex] [sector] [start] [end]",
    "emp_by_occupation":        "[countries] [frequency] [sex] [occupation] [start] [end]",
    "emp_by_status":            "[countries] [frequency] [sex] [status] [start] [end]",
    "informal_employment":      "[countries] [frequency] [sex] [start] [end]",
    "social_protection":        "[countries] [frequency] [sex] [start] [end]",
    "country_profile":          "<country> [start] [end]",
    "sdg_indicator":            "<sdg_code> [countries] [frequency] [start] [end]",
    "bulk_data":                "<indicator_id> [ref_area] [start] [end] [max_rows]",
    "search":                   "<query> [language]",
    "dataflows":                "(topic_prefix?)",
    "codelist":                 "<codelist_id>",
    "toc":                      "[segment] [language] [search]",
    "data":                     "<indicator_code> [key] [start] [end] [detail]",
    "countries":                "(no args)",
    "available":                "(no args)",
    # Verbose aliases (also supported)
    "list_dataflows":                   "(topic_prefix?)",
    "get_codelist":                     "<codelist_id>",
    "get_table_of_contents":            "[segment] [language] [search]",
    "get_data":                         "<indicator_code> [key] [start] [end] [detail]",
    "get_unemployment":                 "[countries] [frequency] [sex] [age_group] [start] [end]",
    "get_employment":                   "[countries] [frequency] [sex] [age_group] [start] [end]",
    "get_employment_to_population":     "[countries] [frequency] [sex] [age_group] [start] [end]",
    "get_labour_force_participation":   "[countries] [frequency] [sex] [age_group] [start] [end]",
    "get_wages":                        "[countries] [frequency] [wage_type] [sex] [currency] [start] [end]",
    "get_gender_wage_gap":              "[countries] [frequency] [occupation] [start] [end]",
    "get_hours_of_work":                "[countries] [frequency] [sex] [economic_act] [start] [end]",
    "get_labour_income_share":          "[countries] [frequency] [start] [end]",
    "get_working_poverty":              "[countries] [frequency] [sex] [age_group] [start] [end]",
    "get_employment_by_sector":         "[countries] [frequency] [sex] [sector] [start] [end]",
    "get_employment_by_occupation":     "[countries] [frequency] [sex] [occupation] [start] [end]",
    "get_employment_by_status":         "[countries] [frequency] [sex] [status] [start] [end]",
    "get_informal_employment":          "[countries] [frequency] [sex] [start] [end]",
    "get_social_protection":            "[countries] [frequency] [sex] [start] [end]",
    "get_country_profile":              "<country> [start] [end]",
    "get_sdg_indicator":                "<sdg_code> [countries] [frequency] [start] [end]",
    "get_bulk_data":                    "<indicator_id> [ref_area] [start] [end] [max_rows]",
    "search_indicators":                "<query> [language]",
    "list_countries":                   "(no args)",
    "list_sex_codes":                   "(no args)",
    "list_age_codes":                   "(no args)",
    "list_economic_activity_codes":     "(no args)",
    "list_occupation_codes":            "(no args)",
    "available_indicators":             "(no args)",
}


def _arg(args: List[str], index: int, default: Any = None) -> Any:
    """Safe list index access with default."""
    try:
        val = args[index]
        return val if val else default
    except IndexError:
        return default


def main(args: Optional[List[str]] = None) -> None:
    if args is None:
        args = sys.argv[1:]

    if not args:
        print(json.dumps({
            "error": "No command provided.",
            "usage": "python ilostat_data.py <command> [args...]",
            "commands": COMMANDS,
        }, indent=2))
        sys.exit(1)

    command = args[0]
    rest    = args[1:]
    wrapper = ILOStatWrapper()

    # Normalize short aliases to canonical names
    _ALIASES = {
        "unemployment":        "get_unemployment",
        "employment":          "get_employment",
        "emp_to_pop":          "get_employment_to_population",
        "lfpr":                "get_labour_force_participation",
        "wages":               "get_wages",
        "gender_wage_gap":     "get_gender_wage_gap",
        "hours_of_work":       "get_hours_of_work",
        "labour_income_share": "get_labour_income_share",
        "working_poverty":     "get_working_poverty",
        "emp_by_sector":       "get_employment_by_sector",
        "emp_by_occupation":   "get_employment_by_occupation",
        "emp_by_status":       "get_employment_by_status",
        "informal_employment": "get_informal_employment",
        "social_protection":   "get_social_protection",
        "country_profile":     "get_country_profile",
        "sdg_indicator":       "get_sdg_indicator",
        "bulk_data":           "get_bulk_data",
        "search":              "search_indicators",
        "dataflows":           "list_dataflows",
        "codelist":            "get_codelist",
        "toc":                 "get_table_of_contents",
        "data":                "get_data",
        "countries":           "list_countries",
        "available":           "available_indicators",
    }
    command = _ALIASES.get(command, command)

    try:
        if command == "list_dataflows":
            result = wrapper.list_dataflows(topic_prefix=_arg(rest, 0))

        elif command == "get_codelist":
            if not rest:
                result = {"error": "get_codelist requires <codelist_id>"}
            else:
                result = wrapper.get_codelist(codelist_id=rest[0])

        elif command == "get_table_of_contents":
            result = wrapper.get_table_of_contents(
                segment  = _arg(rest, 0, "indicator"),
                language = _arg(rest, 1, "en"),
                search   = _arg(rest, 2),
            )

        elif command == "get_data":
            if not rest:
                result = {"error": "get_data requires <indicator_code>"}
            else:
                result = wrapper.get_data(
                    indicator_code = rest[0],
                    key            = _arg(rest, 1, "ALL"),
                    start_period   = _arg(rest, 2),
                    end_period     = _arg(rest, 3),
                    detail         = _arg(rest, 4, "dataonly"),
                )

        elif command == "get_unemployment":
            result = wrapper.get_unemployment(
                countries    = _arg(rest, 0, "ALL"),
                frequency    = _arg(rest, 1, FREQ_ANNUAL),
                sex          = _arg(rest, 2, "SEX_T"),
                age_group    = _arg(rest, 3, "AGE_YTHADULT_YGE15"),
                start_period = _arg(rest, 4),
                end_period   = _arg(rest, 5),
            )

        elif command == "get_employment":
            result = wrapper.get_employment(
                countries    = _arg(rest, 0, "ALL"),
                frequency    = _arg(rest, 1, FREQ_ANNUAL),
                sex          = _arg(rest, 2, "SEX_T"),
                age_group    = _arg(rest, 3, "AGE_YTHADULT_YGE15"),
                start_period = _arg(rest, 4),
                end_period   = _arg(rest, 5),
            )

        elif command == "get_employment_to_population":
            result = wrapper.get_employment_to_population_ratio(
                countries    = _arg(rest, 0, "ALL"),
                frequency    = _arg(rest, 1, FREQ_ANNUAL),
                sex          = _arg(rest, 2, "SEX_T"),
                age_group    = _arg(rest, 3, "AGE_YTHADULT_YGE15"),
                start_period = _arg(rest, 4),
                end_period   = _arg(rest, 5),
            )

        elif command == "get_labour_force_participation":
            result = wrapper.get_labour_force_participation(
                countries    = _arg(rest, 0, "ALL"),
                frequency    = _arg(rest, 1, FREQ_ANNUAL),
                sex          = _arg(rest, 2, "SEX_T"),
                age_group    = _arg(rest, 3, "AGE_YTHADULT_YGE15"),
                start_period = _arg(rest, 4),
                end_period   = _arg(rest, 5),
            )

        elif command == "get_wages":
            result = wrapper.get_wages(
                countries    = _arg(rest, 0, "ALL"),
                frequency    = _arg(rest, 1, FREQ_ANNUAL),
                wage_type    = _arg(rest, 2, "monthly"),
                sex          = _arg(rest, 3, "SEX_T"),
                currency     = _arg(rest, 4, "CUR_TYPE_LCU"),
                start_period = _arg(rest, 5),
                end_period   = _arg(rest, 6),
            )

        elif command == "get_gender_wage_gap":
            result = wrapper.get_gender_wage_gap(
                countries    = _arg(rest, 0, "ALL"),
                frequency    = _arg(rest, 1, FREQ_ANNUAL),
                occupation   = _arg(rest, 2, "OCU_ISCO08_TOTAL"),
                start_period = _arg(rest, 3),
                end_period   = _arg(rest, 4),
            )

        elif command == "get_hours_of_work":
            result = wrapper.get_hours_of_work(
                countries     = _arg(rest, 0, "ALL"),
                frequency     = _arg(rest, 1, FREQ_ANNUAL),
                sex           = _arg(rest, 2, "SEX_T"),
                economic_act  = _arg(rest, 3, "ECO_SECTOR_TOTAL"),
                start_period  = _arg(rest, 4),
                end_period    = _arg(rest, 5),
            )

        elif command == "get_labour_income_share":
            result = wrapper.get_labour_income_share(
                countries    = _arg(rest, 0, "ALL"),
                frequency    = _arg(rest, 1, FREQ_ANNUAL),
                start_period = _arg(rest, 2),
                end_period   = _arg(rest, 3),
            )

        elif command == "get_working_poverty":
            result = wrapper.get_working_poverty(
                countries    = _arg(rest, 0, "ALL"),
                frequency    = _arg(rest, 1, FREQ_ANNUAL),
                sex          = _arg(rest, 2, "SEX_T"),
                age_group    = _arg(rest, 3, "AGE_YTHADULT_YGE15"),
                start_period = _arg(rest, 4),
                end_period   = _arg(rest, 5),
            )

        elif command == "get_employment_by_sector":
            result = wrapper.get_employment_by_sector(
                countries    = _arg(rest, 0, "ALL"),
                frequency    = _arg(rest, 1, FREQ_ANNUAL),
                sex          = _arg(rest, 2, "SEX_T"),
                sector       = _arg(rest, 3, "ECO_ISIC4"),
                start_period = _arg(rest, 4),
                end_period   = _arg(rest, 5),
            )

        elif command == "get_employment_by_occupation":
            result = wrapper.get_employment_by_occupation(
                countries    = _arg(rest, 0, "ALL"),
                frequency    = _arg(rest, 1, FREQ_ANNUAL),
                sex          = _arg(rest, 2, "SEX_T"),
                occupation   = _arg(rest, 3, "OCU_ISCO08"),
                start_period = _arg(rest, 4),
                end_period   = _arg(rest, 5),
            )

        elif command == "get_employment_by_status":
            result = wrapper.get_employment_by_status(
                countries    = _arg(rest, 0, "ALL"),
                frequency    = _arg(rest, 1, FREQ_ANNUAL),
                sex          = _arg(rest, 2, "SEX_T"),
                status       = _arg(rest, 3, "STE_ICSE93"),
                start_period = _arg(rest, 4),
                end_period   = _arg(rest, 5),
            )

        elif command == "get_informal_employment":
            result = wrapper.get_informal_employment(
                countries    = _arg(rest, 0, "ALL"),
                frequency    = _arg(rest, 1, FREQ_ANNUAL),
                sex          = _arg(rest, 2, "SEX_T"),
                start_period = _arg(rest, 3),
                end_period   = _arg(rest, 4),
            )

        elif command == "get_social_protection":
            result = wrapper.get_social_protection_coverage(
                countries    = _arg(rest, 0, "ALL"),
                frequency    = _arg(rest, 1, FREQ_ANNUAL),
                sex          = _arg(rest, 2, "SEX_T"),
                start_period = _arg(rest, 3),
                end_period   = _arg(rest, 4),
            )

        elif command == "get_country_profile":
            if not rest:
                result = {"error": "get_country_profile requires <country>"}
            else:
                result = wrapper.get_country_profile(
                    country      = rest[0],
                    start_period = _arg(rest, 1),
                    end_period   = _arg(rest, 2),
                )

        elif command == "get_sdg_indicator":
            if not rest:
                result = {"error": "get_sdg_indicator requires <sdg_code>"}
            else:
                result = wrapper.get_sdg_indicator(
                    sdg_code     = rest[0],
                    countries    = _arg(rest, 1, "ALL"),
                    frequency    = _arg(rest, 2, FREQ_ANNUAL),
                    start_period = _arg(rest, 3),
                    end_period   = _arg(rest, 4),
                )

        elif command == "get_bulk_data":
            if not rest:
                result = {"error": "get_bulk_data requires <indicator_id>"}
            else:
                max_rows = _arg(rest, 4)
                if max_rows and not max_rows.isdigit():
                    raise ILOStatError("max_rows is a whole number.", "bad_args")
                result = wrapper.get_bulk_data(
                    indicator_id = rest[0],
                    ref_area     = _arg(rest, 1),
                    start_period = _arg(rest, 2),
                    end_period   = _arg(rest, 3),
                    max_rows     = int(max_rows) if max_rows else None,
                )

        elif command == "search_indicators":
            if not rest:
                result = {"error": "search_indicators requires <query>"}
            else:
                result = wrapper.search_indicators(
                    query    = rest[0],
                    language = _arg(rest, 1, "en"),
                )

        elif command == "list_countries":
            result = wrapper.list_countries()

        elif command == "list_sex_codes":
            result = wrapper.list_sex_codes()

        elif command == "list_age_codes":
            result = wrapper.list_age_codes()

        elif command == "list_economic_activity_codes":
            result = wrapper.list_economic_activity_codes()

        elif command == "list_occupation_codes":
            result = wrapper.list_occupation_codes()

        elif command == "available_indicators":
            result = wrapper.get_available_indicators_summary()

        else:
            result = {
                "error":    f"Unknown command: {command}",
                "commands": COMMANDS,
            }

        print(json.dumps(result, indent=2, ensure_ascii=False))

    except ILOStatError as exc:
        print(json.dumps({"error": str(exc), "code": exc.code}, indent=2, ensure_ascii=False))
    except requests.exceptions.RequestException as exc:
        message = fc.request_error("ILOSTAT", exc)
        print(json.dumps({"error": message, "code": fc.classify_error(message)}, indent=2, ensure_ascii=False))
    except Exception as exc:
        print(json.dumps({
            "error":     str(exc),
            "traceback": traceback.format_exc(),
        }, indent=2))
        sys.exit(1)


if __name__ == "__main__":
    main()
