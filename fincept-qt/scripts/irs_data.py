"""
IRS Statistics of Income Data Fetcher
US individual income tax statistics from the files of the IRS Statistics of Income (SOI)
program: returns, income and tax by state and income class, and the shares of the top earners.

Usage:
  individual [state] [year] [income_bracket]   returns, income and tax by income class (Historic Table 2)
  burden [state=CA] [year]                     federal income tax as a share of income, by income class
  distribution [year]                          shares of income and of tax by percentile (Table 4.1)
  estate [year]                                federal estate tax exemption
  corporate [industry] [year]
  datasets
"""
import csv
import io
import sys
import json
import requests
from datetime import date
from typing import Dict, Any, Optional

import fincept_connector as fc

FILES = "https://www.irs.gov/pub/irs-soi"
SOI_URL = "https://www.irs.gov/statistics/soi-tax-stats-statistics-of-income"

session = fc.http_session()
session.headers["User-Agent"] = "Fincept-Terminal/1.0"

IRS_DATASETS_CATALOG = {
    "individual_returns": {
        "description": "Individual Income Tax Returns (Form 1040)",
        "irs_url": "https://www.irs.gov/statistics/soi-tax-stats-individual-statistical-tables-by-size-of-adjusted-gross-income",
    },
    "corporate_returns": {
        "description": "Corporate Income Tax Returns (Form 1120)",
        "irs_url": "https://www.irs.gov/statistics/soi-tax-stats-corporation-tax-statistics",
    },
    "estate_tax": {
        "description": "Estate Tax Returns (Form 706)",
        "irs_url": "https://www.irs.gov/statistics/soi-tax-stats-estate-tax-statistics-filing-year-table",
    },
    "gift_tax": {
        "description": "Gift Tax Returns (Form 709)",
        "irs_url": "https://www.irs.gov/statistics/soi-tax-stats-gift-tax-statistics",
    },
    "partnership_returns": {
        "description": "Partnership Returns (Form 1065)",
        "irs_url": "https://www.irs.gov/statistics/soi-tax-stats-partnership-tax-statistics",
    },
    "s_corporation_returns": {
        "description": "S Corporation Returns (Form 1120S)",
        "irs_url": "https://www.irs.gov/statistics/soi-tax-stats-s-corporation-statistics",
    },
    "nonprofit_returns": {
        "description": "Tax-Exempt Organizations (Form 990)",
        "irs_url": "https://www.irs.gov/statistics/soi-tax-stats-exempt-organizations",
    },
}

US_STATES = {
    "AL": "Alabama", "AK": "Alaska", "AZ": "Arizona", "AR": "Arkansas",
    "CA": "California", "CO": "Colorado", "CT": "Connecticut", "DE": "Delaware",
    "FL": "Florida", "GA": "Georgia", "HI": "Hawaii", "ID": "Idaho",
    "IL": "Illinois", "IN": "Indiana", "IA": "Iowa", "KS": "Kansas",
    "KY": "Kentucky", "LA": "Louisiana", "ME": "Maine", "MD": "Maryland",
    "MA": "Massachusetts", "MI": "Michigan", "MN": "Minnesota", "MS": "Mississippi",
    "MO": "Missouri", "MT": "Montana", "NE": "Nebraska", "NV": "Nevada",
    "NH": "New Hampshire", "NJ": "New Jersey", "NM": "New Mexico", "NY": "New York",
    "NC": "North Carolina", "ND": "North Dakota", "OH": "Ohio", "OK": "Oklahoma",
    "OR": "Oregon", "PA": "Pennsylvania", "RI": "Rhode Island", "SC": "South Carolina",
    "SD": "South Dakota", "TN": "Tennessee", "TX": "Texas", "UT": "Utah",
    "VT": "Vermont", "VA": "Virginia", "WA": "Washington", "WV": "West Virginia",
    "WI": "Wisconsin", "WY": "Wyoming", "DC": "District of Columbia",
}

# Income classes of Historic Table 2 (its AGI_STUB codes)
INCOME_BRACKETS = {
    "0": "All returns",
    "1": "Under $1",
    "2": "$1 under $10,000",
    "3": "$10,000 under $25,000",
    "4": "$25,000 under $50,000",
    "5": "$50,000 under $75,000",
    "6": "$75,000 under $100,000",
    "7": "$100,000 under $200,000",
    "8": "$200,000 under $500,000",
    "9": "$500,000 under $1,000,000",
    "10": "$1,000,000 or more",
}

# Columns of Historic Table 2 -> what they are. Amounts are in thousands of dollars there.
_COLUMNS = {
    "N1": "returns", "A00100": "adjusted_gross_income", "A00200": "salaries_and_wages",
    "A00900": "business_income", "A01000": "capital_gains", "A04800": "taxable_income",
    "A06500": "income_tax_after_credits", "A10300": "total_tax_liability",
}

# Basic exclusion amount for deaths in the year (IRS, "What's new - estate and gift tax")
ESTATE_TAX_EXEMPTION = {
    2017: 5490000, 2018: 11180000, 2019: 11400000, 2020: 11580000, 2021: 11700000, 2022: 12060000,
    2023: 12920000, 2024: 13610000, 2025: 13990000, 2026: 15000000, 2027: 15480000,
}


def _newest(name: str, year: Optional[int], oldest: int) -> Any:
    """(tax year, content) of the file `name` ("{yy}in55cmcsv.csv") for `year`, or the newest there is:
    the figures of a tax year come out about two and a half years after it. {"error": ...} on failure."""
    last = date.today().year - 1
    for y in [year] if year else range(last, max(oldest, last - 6) - 1, -1):
        try:
            response = session.get(f"{FILES}/{name.format(yy=f'{y % 100:02d}')}", timeout=60)
            if response.status_code == 404:
                continue
            response.raise_for_status()
        except requests.exceptions.RequestException as e:
            message = fc.request_error("The IRS", e)
            return {"error": message, "code": fc.classify_error(message)}
        return y, response.content
    return {"error": f"The IRS has no such file for tax year {year}" if year else "The IRS file was not found",
            "code": "no_data"}


def _state_rows(state: str, year: Optional[int]) -> Any:
    """(tax year, state code, rows by income class) from Historic Table 2, or {"error": ...}."""
    code = state.strip().upper() or "US"
    if code != "US" and code not in US_STATES:
        code = next((k for k, v in US_STATES.items() if v.upper() == code), "")
        if not code:
            return {"error": f"Unknown state {state!r}: use its two letters, such as CA", "code": "bad_args"}
    found = _newest("{yy}in55cmcsv.csv", year, 2012)
    if isinstance(found, dict):
        return found
    tax_year, content = found
    rows = []
    for r in csv.DictReader(io.StringIO(content.decode("latin-1"))):
        if r.get("STATE") != code or r.get("AGI_STUB") not in INCOME_BRACKETS:
            continue
        row = {"income_class": INCOME_BRACKETS[r["AGI_STUB"]], "class_code": int(r["AGI_STUB"])}
        for column, name in _COLUMNS.items():
            value = fc.number((r.get(column) or "").replace(",", "").strip())
            row[name] = (value if column.startswith("N") else value * 1000) if isinstance(value, (int, float)) else None
        rows.append(row)
    if not rows:
        return {"error": f"The IRS file for {tax_year} has no rows for {code}", "code": "no_data"}
    return tax_year, code, sorted(rows, key=lambda r: r["class_code"])


def get_individual_returns(state: str = "", year: Optional[int] = None, income_bracket: str = "") -> Dict:
    if income_bracket and income_bracket not in INCOME_BRACKETS:
        return {"error": f"Unknown income class {income_bracket!r}. Choose one of: "
                         + ", ".join(f"{k} ({v})" for k, v in INCOME_BRACKETS.items()), "code": "bad_args"}
    found = _state_rows(state, year)
    if isinstance(found, dict):
        return found
    tax_year, code, rows = found
    return {
        "dataset": "IRS Individual Income Tax Returns, Historic Table 2",
        "year": tax_year,
        "state": code,
        "state_name": US_STATES.get(code, "United States"),
        "unit": "US dollars; returns are counts",
        "source": f"{FILES}/{tax_year % 100:02d}in55cmcsv.csv",
        "data": [r for r in rows if not income_bracket or str(r["class_code"]) == income_bracket],
    }


def get_tax_burden(state: str, year: Optional[int] = None) -> Dict:
    """Federal tax liability as a share of adjusted gross income, by income class. State and local taxes are
    not in the IRS figures."""
    found = _state_rows(state, year)
    if isinstance(found, dict):
        return found
    tax_year, code, rows = found
    return {
        "dataset": "Federal income tax burden, from IRS Historic Table 2",
        "year": tax_year,
        "state": code,
        "state_name": US_STATES.get(code, "United States"),
        "source": f"{FILES}/{tax_year % 100:02d}in55cmcsv.csv",
        "note": "Federal tax only: total tax liability divided by adjusted gross income",
        "data": [{"income_class": r["income_class"], "returns": r["returns"],
                  "adjusted_gross_income": r["adjusted_gross_income"], "total_tax_liability": r["total_tax_liability"],
                  "effective_rate_pct": round(100 * r["total_tax_liability"] / r["adjusted_gross_income"], 2)
                  if r["total_tax_liability"] is not None and (r["adjusted_gross_income"] or 0) > 0 else None}
                 for r in rows],
    }


def get_income_distribution(year: Optional[int] = None) -> Dict:
    """Shares of adjusted gross income and of income tax of the top 1, 5, 10, 25 and 50 percent (Table 4.1).
    The newest edition holds every year since 2001."""
    import openpyxl

    found = _newest("{yy}in41ts.xlsx", None, 2023)
    if isinstance(found, dict):
        return found
    edition, content = found
    sheet = openpyxl.load_workbook(io.BytesIO(content), read_only=True, data_only=True).worksheets[0]
    columns: Dict[int, str] = {}
    section, shares = "", {}
    for r in sheet.iter_rows(values_only=True):
        first = r[0] if r else None
        if not columns:
            columns = {i: " ".join(str(c).split()).lower() for i, c in enumerate(r) if str(c or "").startswith("Top")}
        elif isinstance(first, str):
            section = first.lower()
        elif isinstance(first, int) and 2000 < first < 2100:
            kind = "income_share_pct" if section.startswith("adjusted gross income share") else \
                "tax_share_pct" if section.startswith("total income tax share") else None
            if kind:
                for i, group in columns.items():
                    if i < len(r) and isinstance(r[i], (int, float)):
                        shares.setdefault((first, group), {})[kind] = r[i]
    years = sorted({y for y, _ in shares})
    if not years:
        return {"error": f"The layout of IRS Table 4.1 ({edition}) is not the expected one: open it at {SOI_URL}",
                "code": "upstream_down"}
    year = year or years[-1]
    if year not in years:
        return {"error": f"IRS Table 4.1 has the years {years[0]} to {years[-1]}, not {year}", "code": "no_data"}
    return {
        "dataset": "IRS Table 4.1: shares by percentile of returns, by adjusted gross income",
        "year": year,
        "available_years": years,
        "source": f"{FILES}/{edition % 100:02d}in41ts.xlsx",
        "data": [{"group": group, **values} for (y, group), values in shares.items() if y == year],
    }


def get_estate_tax(year: Optional[int] = None) -> Dict:
    year = year or date.today().year
    page = "https://www.irs.gov/businesses/small-businesses-self-employed/whats-new-estate-and-gift-tax"
    if year not in ESTATE_TAX_EXEMPTION:
        return {"error": f"The exemption for {year} is not known here: see {page}", "code": "no_data"}
    return {
        "dataset": "Federal estate tax",
        "year": year,
        "exemption_amount": ESTATE_TAX_EXEMPTION[year],
        "exemption_by_year": ESTATE_TAX_EXEMPTION,
        "top_rate_pct": 40,
        "unit": "US dollars per person",
        "source": page,
        "returns_url": IRS_DATASETS_CATALOG["estate_tax"]["irs_url"],
    }


def get_corporate_returns(industry: str = "", year: Optional[int] = None) -> Dict:
    return {"error": "The IRS publishes corporation tax statistics only as separate workbooks by table: open them at "
                     + IRS_DATASETS_CATALOG["corporate_returns"]["irs_url"], "code": "not_supported"}


def get_available_datasets() -> Dict:
    return {
        "total_datasets": len(IRS_DATASETS_CATALOG),
        "datasets": IRS_DATASETS_CATALOG,
        "soi_url": SOI_URL,
        "publication_lag": "about two and a half years after the tax year",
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
    if command == "individual":
        state = _arg(args, 1, "")
        year = _arg(args, 2)
        income_bracket = _arg(args, 3, "")
        result = get_individual_returns(state, int(year) if year else None, income_bracket)
    elif command == "corporate":
        industry = _arg(args, 1, "")
        year = _arg(args, 2)
        result = get_corporate_returns(industry, int(year) if year else None)
    elif command == "estate":
        year = _arg(args, 1)
        result = get_estate_tax(int(year) if year else None)
    elif command == "burden":
        state = _arg(args, 1, "CA")
        year = _arg(args, 2)
        result = get_tax_burden(state, int(year) if year else None)
    elif command == "distribution":
        year = _arg(args, 1)
        result = get_income_distribution(int(year) if year else None)
    elif command == "datasets":
        result = get_available_datasets()
    print(json.dumps(result))


if __name__ == "__main__":
    main()
