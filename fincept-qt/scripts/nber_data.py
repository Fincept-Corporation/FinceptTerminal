"""
NBER Data Fetcher
Fetches NBER (National Bureau of Economic Research) business cycle dates,
macroeconomic datasets, and public-use datasets.

Commands:
  cycles
  recession [start_date] [end_date]
  macro <series_id> [start_year] [end_year]
  datasets
  cps [year] [variable]
  unemployment [start_date] [end_date]
"""
import sys
import json
import requests
from typing import Any, Dict, List, Tuple

import fincept_connector as fc

BASE_URL = "https://data.nber.org/data"
MACROHISTORY_URL = "https://data.nber.org/databases/macrohistory"
# FRED's public download of a series (no key).
FRED_CSV = "https://fred.stlouisfed.org/graph/fredgraph.csv"

session = requests.Session()
adapter = requests.adapters.HTTPAdapter(pool_connections=10, pool_maxsize=10, max_retries=3)
session.mount('https://', adapter)
session.mount('http://', adapter)

# The committee's own table, complete to December 2026: used when FRED's monthly indicator cannot be read.
NBER_BUSINESS_CYCLES = [
    {"peak": "1857-06", "trough": "1858-12", "expansion_months": 30, "contraction_months": 18, "recession": "1857-1858"},
    {"peak": "1860-10", "trough": "1861-06", "expansion_months": 22, "contraction_months": 8, "recession": "1860-1861"},
    {"peak": "1865-04", "trough": "1867-12", "expansion_months": 46, "contraction_months": 32, "recession": "1865-1867"},
    {"peak": "1869-06", "trough": "1870-12", "expansion_months": 18, "contraction_months": 18, "recession": "1869-1870"},
    {"peak": "1873-10", "trough": "1879-03", "expansion_months": 34, "contraction_months": 65, "recession": "1873-1879"},
    {"peak": "1882-03", "trough": "1885-05", "expansion_months": 36, "contraction_months": 38, "recession": "1882-1885"},
    {"peak": "1887-03", "trough": "1888-04", "expansion_months": 22, "contraction_months": 13, "recession": "1887-1888"},
    {"peak": "1890-07", "trough": "1891-05", "expansion_months": 27, "contraction_months": 10, "recession": "1890-1891"},
    {"peak": "1893-01", "trough": "1894-06", "expansion_months": 20, "contraction_months": 17, "recession": "1893-1894"},
    {"peak": "1895-12", "trough": "1897-06", "expansion_months": 18, "contraction_months": 18, "recession": "1895-1897"},
    {"peak": "1899-06", "trough": "1900-12", "expansion_months": 24, "contraction_months": 18, "recession": "1899-1900"},
    {"peak": "1902-09", "trough": "1904-08", "expansion_months": 21, "contraction_months": 23, "recession": "1902-1904"},
    {"peak": "1907-05", "trough": "1908-06", "expansion_months": 33, "contraction_months": 13, "recession": "1907-1908"},
    {"peak": "1910-01", "trough": "1912-01", "expansion_months": 19, "contraction_months": 24, "recession": "1910-1912"},
    {"peak": "1913-01", "trough": "1914-12", "expansion_months": 12, "contraction_months": 23, "recession": "1913-1914"},
    {"peak": "1918-08", "trough": "1919-03", "expansion_months": 44, "contraction_months": 7, "recession": "1918-1919"},
    {"peak": "1920-01", "trough": "1921-07", "expansion_months": 10, "contraction_months": 18, "recession": "1920-1921"},
    {"peak": "1923-05", "trough": "1924-07", "expansion_months": 22, "contraction_months": 14, "recession": "1923-1924"},
    {"peak": "1926-10", "trough": "1927-11", "expansion_months": 27, "contraction_months": 13, "recession": "1926-1927"},
    {"peak": "1929-08", "trough": "1933-03", "expansion_months": 21, "contraction_months": 43, "recession": "1929-1933 (Great Depression)"},
    {"peak": "1937-05", "trough": "1938-06", "expansion_months": 50, "contraction_months": 13, "recession": "1937-1938"},
    {"peak": "1945-02", "trough": "1945-10", "expansion_months": 80, "contraction_months": 8, "recession": "1945"},
    {"peak": "1948-11", "trough": "1949-10", "expansion_months": 37, "contraction_months": 11, "recession": "1948-1949"},
    {"peak": "1953-07", "trough": "1954-05", "expansion_months": 45, "contraction_months": 10, "recession": "1953-1954"},
    {"peak": "1957-08", "trough": "1958-04", "expansion_months": 39, "contraction_months": 8, "recession": "1957-1958"},
    {"peak": "1960-04", "trough": "1961-02", "expansion_months": 24, "contraction_months": 10, "recession": "1960-1961"},
    {"peak": "1969-12", "trough": "1970-11", "expansion_months": 106, "contraction_months": 11, "recession": "1969-1970"},
    {"peak": "1973-11", "trough": "1975-03", "expansion_months": 36, "contraction_months": 16, "recession": "1973-1975"},
    {"peak": "1980-01", "trough": "1980-07", "expansion_months": 58, "contraction_months": 6, "recession": "1980"},
    {"peak": "1981-07", "trough": "1982-11", "expansion_months": 12, "contraction_months": 16, "recession": "1981-1982"},
    {"peak": "1990-07", "trough": "1991-03", "expansion_months": 92, "contraction_months": 8, "recession": "1990-1991"},
    {"peak": "2001-03", "trough": "2001-11", "expansion_months": 120, "contraction_months": 8, "recession": "2001"},
    {"peak": "2007-12", "trough": "2009-06", "expansion_months": 73, "contraction_months": 18, "recession": "2007-2009 (Great Recession)"},
    {"peak": "2020-02", "trough": "2020-04", "expansion_months": 128, "contraction_months": 2, "recession": "2020 (COVID-19)"},
]

NBER_DATASETS = {
    "macrohistory": {
        "description": "NBER Macrohistory Database — historical time series for pre-WWII US economy",
        "url": "https://www.nber.org/research/data/nber-macrohistory-database",
        "time_coverage": "1867-1961",
        "categories": ["output", "employment", "prices", "money", "finance", "trade"],
    },
    "cps": {
        "description": "Current Population Survey (CPS) — monthly household survey of labor force",
        "url": "https://www.nber.org/research/data/current-population-survey-cps-merged-outgoing-rotation-groups",
        "frequency": "Monthly",
        "variables": ["earnings", "employment_status", "industry", "occupation", "education", "demographics"],
    },
    "patent_data": {
        "description": "NBER Patent Citations Database — 3M+ US patents 1963-1999",
        "url": "https://www.nber.org/research/data/us-patents-1963-1999",
    },
    "trade_liberalization": {
        "description": "Trade Liberalization Episodes — tariff reductions across countries",
        "url": "https://www.nber.org/research/data/trade-liberalization",
    },
    "international_finance": {
        "description": "International Finance and Macroeconomics datasets",
        "url": "https://www.nber.org/programs-projects/programs-working-groups/international-finance-and-macroeconomics",
    },
    "health_economics": {
        "description": "Health economics datasets — mortality, healthcare utilization",
        "url": "https://www.nber.org/programs-projects/programs-working-groups/health-economics",
    },
    "women_economics": {
        "description": "Gender in the economy — wage gaps, labor participation",
        "url": "https://www.nber.org/programs-projects/programs-working-groups/women-economics",
    },
    "productivity_innovation": {
        "description": "Productivity, Innovation and Entrepreneurship datasets",
        "url": "https://www.nber.org/programs-projects/programs-working-groups/productivity-innovation-and-entrepreneurship",
    },
}

# Ids and titles as the NBER lists them (contents/chapterNN.html); the chapter is the first two digits.
NBER_MACROHISTORY_SERIES = {
    "m13035": "Yields on corporate bonds, highest rating, 1919-1968",
    "m13019": "American railroad bond yields, high grade, 1857-1937",
    "m13023": "Yields of high grade municipal bonds, 1900-1967",
    "m13002": "Commercial paper rates, New York City, 1857-1971",
    "m13001": "Call money rates, mixed collateral, 1857-1970",
    "m04048c": "Wholesale prices, Bureau of Labor Statistics, 1913-1968",
    "m04128": "Consumer price index, all items, 1913-1970",
    "m08005": "Factory employment, 1889-1923",
    "m08292c": "Unemployment rate, 1947-1966",
    "m01175": "Production of manufactures, total, 1919-1969",
    "m07023": "Total exports, 1866-1969",
    "m07028": "Total imports, 1866-1969",
    "a08166": "Gross national product in 1929 prices, 1919-1955",
}


def _fred_csv(series_id: str, start: str = "") -> List[Tuple[str, float]]:
    """[(YYYY-MM-DD, value)] of a FRED series from its public download. Raises RequestException."""
    params = {"id": series_id}
    if start:
        params["cosd"] = start
    response = session.get(FRED_CSV, params=params, timeout=30)
    response.raise_for_status()
    out = []
    for line in response.text.splitlines()[1:]:
        date, _, value = line.strip().partition(",")
        number = fc.number(value)
        if len(date) == 10 and isinstance(number, (int, float)):
            out.append((date, number))
    return out


def _months(date: str) -> int:
    return int(date[:4]) * 12 + int(date[5:7]) - 1


def _month(count: int) -> str:
    return f"{count // 12}-{count % 12 + 1:02d}"


def _cycles_from_indicator(flags: List[Tuple[str, float]]) -> List[Dict]:
    """Peaks and troughs from the monthly indicator (1 from the month after a peak through the trough).
    A run of ones that reaches the last month has no announced trough yet."""
    names = {c["peak"]: c["recession"] for c in NBER_BUSINESS_CYCLES}
    cycles: List[Dict] = []
    # The series opens in the recession that ended in December 1854, whose peak is not dated
    first = next((i for i, (_, flag) in enumerate(flags) if not flag), len(flags))
    trough = _months(flags[max(first - 1, 0)][0]) if flags else 0
    peak = None
    for i, (date, flag) in enumerate(flags[first:], first):
        month = _months(date)
        if flag and peak is None:
            peak = month - 1
        if peak is not None and (not flag or i == len(flags) - 1):
            end = month - 1 if not flag else None
            name = _month(peak)[:4] + (f"-{_month(end)[:4]}" if end is not None and end // 12 != peak // 12 else "")
            cycles.append({"peak": _month(peak), "trough": _month(end) if end is not None else None,
                           "expansion_months": peak - trough,
                           "contraction_months": end - peak if end is not None else None,
                           "recession": names.get(_month(peak), name)})
            trough, peak = end, None
    return cycles


def _cycles() -> Tuple[List[Dict], str]:
    """(cycles, up to which month they are known). Read off FRED's NBER indicator, so a newly dated
    turning point shows up by itself; the built-in table when FRED cannot be read."""
    try:
        flags = _fred_csv("USREC")
        cycles = _cycles_from_indicator(flags)
        if len(cycles) >= len(NBER_BUSINESS_CYCLES):
            return cycles, flags[-1][0][:7]
    except requests.exceptions.RequestException:
        pass
    return NBER_BUSINESS_CYCLES, "2026-12"


def _average(cycles: List[Dict], field: str) -> float:
    values = [c[field] for c in cycles if c[field] is not None]
    return round(sum(values) / len(values), 1)


def get_business_cycle_dates() -> Dict:
    cycles, known_to = _cycles()
    # As the NBER counts them: the cycles after the trough of October 1945
    post_wwii = [c for c in cycles if c["peak"] > "1945-10"]
    # From the dated cycles, not a literal: the last entry is either a completed cycle (expansion since
    # its trough) or an announced peak without a trough yet (recession since that peak).
    latest = cycles[-1]
    latest_trough = latest["trough"] or next((c["trough"] for c in reversed(cycles) if c["trough"]), None)
    current_status = (f"Expansion since the {latest['trough']} trough (no later NBER-dated peak)" if latest["trough"]
                      else f"Recession since the {latest['peak']} peak (NBER-dated, trough not yet announced)")
    return {
        "source": "NBER Business Cycle Dating Committee",
        "url": "https://www.nber.org/research/business-cycle-dating",
        "total_cycles": len(cycles),
        "known_to": known_to,
        "latest_trough": latest_trough,
        "current_status": current_status,
        "statistics": {
            "all_cycles": {
                "avg_expansion_months": _average(cycles, "expansion_months"),
                "avg_contraction_months": _average(cycles, "contraction_months"),
            },
            "post_wwii": {
                "cycle_count": len(post_wwii),
                "avg_expansion_months": _average(post_wwii, "expansion_months"),
                "avg_contraction_months": _average(post_wwii, "contraction_months"),
            },
        },
        "cycles": cycles,
    }


def get_recession_indicator(start_date: str = "2000-01", end_date: str = "") -> Dict:
    cycles, known_to = _cycles()
    end_date = min(end_date or known_to, known_to)  # a later month has no verdict yet

    def in_recession(date_str: str) -> bool:
        # The NBER counts the peak month as the last of the expansion, the trough month as the last of
        # the recession. An announced peak without a trough: still in recession.
        return any(c["peak"] < date_str <= (c["trough"] or "9999-12") for c in cycles)

    dates = []
    try:
        from datetime import datetime
        start = datetime.strptime(start_date + "-01", "%Y-%m-%d")
        end = datetime.strptime(end_date + "-01", "%Y-%m-%d")
        current = start
        while current <= end:
            date_key = current.strftime("%Y-%m")
            dates.append({"date": date_key, "recession": 1 if in_recession(date_key) else 0})
            if current.month == 12:
                current = current.replace(year=current.year + 1, month=1)
            else:
                current = current.replace(month=current.month + 1)
    except Exception as e:
        return {"error": f"Date processing error: {str(e)}"}
    return {
        "start_date": start_date,
        "end_date": end_date,
        "indicator": "1 = recession, 0 = expansion",
        "source": "NBER Business Cycle Dating Committee",
        "data": dates,
    }


def get_macrohistory_data(series_id: str, start_year: int = 1850, end_year: int = 1975) -> Dict:
    """One series of the NBER Macrohistory Database (1833-1971) with its unit."""
    series_id = series_id.strip().lower()
    chapter = series_id[1:3]
    try:
        response = session.get(f"{MACROHISTORY_URL}/rectdata/{chapter}/{series_id}.dat", timeout=30)
        if response.status_code == 404:
            return {"error": f"The NBER Macrohistory Database has no series {series_id!r}: its lists of series are at "
                             f"{MACROHISTORY_URL}/contents/", "available_series": NBER_MACROHISTORY_SERIES}
        response.raise_for_status()
        notes = session.get(f"{MACROHISTORY_URL}/rectdata/{chapter}/docs/{series_id}.txt", timeout=30)
    except requests.exceptions.RequestException as e:
        return {"error": fc.request_error("The NBER", e), "series_id": series_id}
    # The notes are quoted lines: '"c              UNITS:  PERCENT      "'
    lines = [line.strip().strip('"').lstrip("cC").strip() for line in notes.text.splitlines()] if notes.ok else []
    unit = next((line.split(":", 1)[1].strip().capitalize() for line in lines if line.upper().startswith("UNITS:")), None)
    rows = []
    for line in response.text.splitlines():
        parts = line.split()  # year, [month or quarter], value; "." = no observation
        if len(parts) < 2 or not parts[0].isdigit() or not start_year <= int(parts[0]) <= end_year:
            continue
        value = fc.number(parts[-1])
        if not isinstance(value, (int, float)):
            continue
        date = parts[0]
        if len(parts) == 3:
            date += f"-Q{int(parts[1])}" if series_id.startswith("q") else f"-{int(parts[1]):02d}"
        rows.append({"date": date, "value": value})
    if not rows:
        return {"error": f"No observations of {series_id} between {start_year} and {end_year}", "series_id": series_id}
    return {
        "series_id": series_id,
        "title": NBER_MACROHISTORY_SERIES.get(series_id),
        "unit": unit,
        "start_year": start_year,
        "end_year": end_year,
        "source": "NBER Macrohistory Database",
        "data": rows,
    }


def get_available_datasets() -> Dict:
    return {
        "total_datasets": len(NBER_DATASETS),
        "datasets": NBER_DATASETS,
        "nber_url": "https://www.nber.org",
        "data_url": "https://data.nber.org",
        "working_papers_url": "https://www.nber.org/papers",
        "programs": [
            "Asset Pricing", "Corporate Finance", "Economic Fluctuations and Growth",
            "Health Care", "Industrial Organization", "International Finance and Macroeconomics",
            "International Trade and Investment", "Labor Studies", "Law and Economics",
            "Monetary Economics", "Political Economy", "Productivity, Innovation and Entrepreneurship",
            "Public Economics",
        ],
        "macrohistory_series": NBER_MACROHISTORY_SERIES,
    }


def get_cps_data(year: int = None, variable: str = "earnings") -> Dict:
    cps_variables = {
        "earnings": "Weekly earnings of full-time workers",
        "employment_status": "Employment status (employed, unemployed, not in labor force)",
        "hours_worked": "Usual hours worked per week",
        "industry": "Industry of employment (NAICS)",
        "occupation": "Occupation (SOC codes)",
        "education": "Educational attainment",
        "age": "Age in years",
        "race": "Race and ethnicity",
        "sex": "Sex",
        "union_status": "Union membership and coverage",
        "class_of_worker": "Private sector, government, self-employed",
    }
    return {
        "dataset": "Current Population Survey (CPS)",
        "year": year,
        "variable": variable,
        "variable_description": cps_variables.get(variable, variable),
        "source": "Bureau of Labor Statistics / NBER",
        "cps_url": "https://www.bls.gov/cps/data.htm",
        "nber_cps_url": "https://www.nber.org/research/data/current-population-survey-cps-merged-outgoing-rotation-groups",
        "available_variables": cps_variables,
        "note": "A description only: the CPS microdata are files to download from the NBER or the BLS.",
        "fred_cps_series": {
            "unemployment_rate": "UNRATE",
            "labor_force_participation": "CIVPART",
            "employment_level": "CE16OV",
            "median_weekly_earnings": "LES1252881500Q",
            "avg_hourly_earnings": "CES0500000003",
        },
    }


def get_unemployment_data(start_date: str = "2000-01", end_date: str = "") -> Dict:
    try:
        rows = _fred_csv("UNRATE", f"{start_date}-01" if len(start_date) == 7 else start_date)
    except requests.exceptions.RequestException as e:
        return {"error": fc.request_error("FRED", e)}
    data = [{"date": d, "value": v} for d, v in rows if not end_date or d[:len(end_date)] <= end_date]
    if not data:
        return {"error": f"No unemployment rate between {start_date} and {end_date or 'today'}"}
    return {
        "series": "Unemployment Rate (UNRATE)",
        "source": "BLS via FRED",
        "units": "Percent, Seasonally Adjusted",
        "start_date": start_date,
        "end_date": end_date or "latest",
        "data": data,
    }


def _arg(args, index, default=None):
    """One argument; the default when it is missing or empty."""
    return args[index] if len(args) > index and args[index] else default


def main(args=None):
    if args is None:
        args = sys.argv[1:]
    if not args:
        print(json.dumps({"error": "No command provided"}))
        return
    command = args[0]
    result = {"error": f"Unknown command: {command}"}
    if command == "cycles":
        result = get_business_cycle_dates()
    elif command == "recession":
        start_date = _arg(args, 1, "2000-01")
        end_date = _arg(args, 2, "")
        result = get_recession_indicator(start_date, end_date)
    elif command == "macro":
        series_id = _arg(args, 1, "")
        if not series_id:
            result = {"error": "series_id required", "available_series": NBER_MACROHISTORY_SERIES}
        else:
            start_year = int(_arg(args, 2, 1850))
            end_year = int(_arg(args, 3, 1975))
            result = get_macrohistory_data(series_id, start_year, end_year)
    elif command == "datasets":
        result = get_available_datasets()
    elif command == "cps":
        year = _arg(args, 1)
        variable = _arg(args, 2, "earnings")
        result = get_cps_data(year, variable)
    elif command == "unemployment":
        start_date = _arg(args, 1, "2000-01")
        end_date = _arg(args, 2, "")
        result = get_unemployment_data(start_date, end_date)
    print(json.dumps(result))


if __name__ == "__main__":
    main()
