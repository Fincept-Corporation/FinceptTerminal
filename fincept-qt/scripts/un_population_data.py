"""
UN Population Data Fetcher
UN World Population Prospects: population projections, demographic indicators for all countries 1950-2100.

The indicator endpoints of the UN Data Portal need a personal token now; the same figures are read from
the files of the World Population Prospects 2024 (estimates to 2023, medium-variant projections after).
Each row says whether it is a projection.

Usage:
  population [country=900] [start_year] [end_year] [variant=Medium]
  age_structure [country=900] [year] [sex=Both sexes] [variant=Medium]
  fertility [country=900] [start_year=2000] [end_year]
  life_expectancy [country=900] [start_year=2000] [end_year] [sex=Both sexes]
  migration [country=900] [start_year=2000] [end_year]
  countries
"""
import csv
import gzip
import os
import sys
import json
import requests
from datetime import date
from typing import Dict, Any, List

import fincept_connector as fc

BASE_URL = "https://population.un.org/dataportalapi/api/v1"
FILES_URL = "https://population.un.org/wpp/assets/Excel%20Files/1_Indicator%20(Standard)/CSV_FILES"
INDICATORS_FILE = "WPP2024_Demographic_Indicators_Medium.csv.gz"
AGE_FILE = "WPP2024_PopulationByAge5GroupSex_Medium.csv.gz"
FIRST_PROJECTION = 2024
SOURCE = "United Nations, World Population Prospects 2024"

session = fc.http_session()
session.headers["User-Agent"] = "Fincept-Terminal/1.0"


def _make_request(endpoint: str, params: Dict = None) -> Any:
    try:
        response = session.get(f"{BASE_URL}/{endpoint}", params=params, timeout=30)
        response.raise_for_status()
        return response.json()
    except requests.exceptions.RequestException as e:
        message = fc.request_error("The UN population service", e)
        return {"error": message, "code": fc.classify_error(message)}
    except ValueError:
        return {"error": "The UN population service returned a response that is not JSON", "code": "upstream_down"}


def _file(name: str) -> str:
    """The downloaded file. A revision of the Prospects does not change, so it is downloaded once."""
    import fincept_paths
    path = str(fincept_paths.cache_file("un_population", name))
    if not os.path.exists(path):
        response = session.get(f"{FILES_URL}/{name}", timeout=180)
        response.raise_for_status()
        if not response.content.startswith(b"\x1f\x8b"):
            raise ValueError("the download is not a .gz file")
        with open(path + ".part", "wb") as f:
            f.write(response.content)
        os.replace(path + ".part", path)
    return path


def _rows(name: str, country: str, start_year: int, end_year: int, columns: Dict[str, str], variant: str = "Medium") -> Any:
    """Rows of one location (UN number, ISO code or name) as {year, projection, <column names>}; or {"error": ...}."""
    if variant.strip().lower() != "medium":
        return {"error": f"Only the medium variant is available here, not {variant!r}: the others are at "
                         f"https://population.un.org/wpp/", "code": "not_supported"}
    want = country.strip().lower()
    out: List[Dict] = []
    place = ""
    try:
        with gzip.open(_file(name), "rt", encoding="utf-8-sig", newline="") as f:
            table = csv.reader(f)
            at = {c: i for i, c in enumerate(next(table))}
            loc, iso3, iso2, label, year_at = (at[c] for c in ("LocID", "ISO3_code", "ISO2_code", "Location", "Time"))
            for r in table:
                if want not in (r[loc].lower(), r[iso3].lower(), r[iso2].lower(), r[label].lower()):
                    continue
                place = r[label]
                year = int(r[year_at])
                if start_year <= year <= end_year:
                    out.append({"year": year, "projection": year >= FIRST_PROJECTION,
                                **{k: fc.number(r[at[c]]) for c, k in columns.items()}})
    except requests.exceptions.RequestException as e:
        message = fc.request_error("The UN population service", e)
        return {"error": message, "code": fc.classify_error(message)}
    except (OSError, ValueError, KeyError, StopIteration) as e:
        return {"error": f"The UN population file could not be read: {e}", "code": "upstream_down"}
    if not place:
        return {"error": f"The UN has no location {country!r}: use an ISO code (IN, IND), a name or a UN number (900 = "
                         f"World)", "code": "bad_args"}
    if not out:
        return {"error": f"No data for {place} from {start_year} to {end_year}: the Prospects cover 1950 to 2100",
                "code": "no_data"}
    return {"location": place, "source": SOURCE, "data": out}


def _this_year() -> int:
    return date.today().year


def get_countries() -> Any:
    return _make_request("locations", params={"pageSize": 500})


def get_population(country: str, start_year: int = None, end_year: int = None, variant: str = "Medium") -> Any:
    """Mid-year population in thousands; by default from ten years ago to five years ahead."""
    out = _rows(INDICATORS_FILE, country, start_year or _this_year() - 10, end_year or _this_year() + 5,
                {"TPopulation1July": "population_thousands", "PopGrowthRate": "growth_rate_pct",
                 "MedianAgePop": "median_age", "PopDensity": "per_km2"}, variant)
    return out if "error" in out else {**out, "unit": "Thousands of persons, 1 July"}


def get_age_structure(country: str, year: int = None, sex: str = "Both sexes", variant: str = "Medium") -> Any:
    """Population by five-year age group, in thousands."""
    column = {"both sexes": "PopTotal", "male": "PopMale", "female": "PopFemale"}.get(sex.strip().lower())
    if column is None:
        return {"error": f"Unknown sex {sex!r}: use Both sexes, Male or Female", "code": "bad_args"}
    year = year or _this_year()
    out = _rows(AGE_FILE, country, year, year, {"AgeGrp": "age_group", column: "population_thousands"}, variant)
    return out if "error" in out else {**out, "sex": sex, "unit": "Thousands of persons, 1 July"}


def get_fertility_rate(country: str, start_year: int = 2000, end_year: int = None) -> Any:
    out = _rows(INDICATORS_FILE, country, start_year, end_year or _this_year(), {"TFR": "births_per_woman"})
    return out if "error" in out else {**out, "unit": "Live births per woman"}


def get_life_expectancy(country: str, start_year: int = 2000, end_year: int = None, sex: str = "Both sexes") -> Any:
    column = {"both sexes": "LEx", "male": "LExMale", "female": "LExFemale"}.get(sex.strip().lower())
    if column is None:
        return {"error": f"Unknown sex {sex!r}: use Both sexes, Male or Female", "code": "bad_args"}
    out = _rows(INDICATORS_FILE, country, start_year, end_year or _this_year(), {column: "life_expectancy"})
    return out if "error" in out else {**out, "sex": sex, "unit": "Years at birth"}


def get_migration(country: str, start_year: int = 2000, end_year: int = None) -> Any:
    out = _rows(INDICATORS_FILE, country, start_year, end_year or _this_year(),
                {"NetMigrations": "net_migrants_thousands", "CNMR": "net_migrants_per_1000"})
    return out if "error" in out else {**out, "unit": "Thousands of persons (positive: more arrive than leave)"}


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
    if command == "countries":
        result = get_countries()
    elif command == "population":
        country = _arg(args, 1, "900")
        start_year = _arg(args, 2)
        end_year = _arg(args, 3)
        variant = _arg(args, 4, "Medium")
        result = get_population(country, int(start_year) if start_year else None, int(end_year) if end_year else None, variant)
    elif command == "age_structure":
        country = _arg(args, 1, "900")
        year = _arg(args, 2)
        sex = _arg(args, 3, "Both sexes")
        variant = _arg(args, 4, "Medium")
        result = get_age_structure(country, int(year) if year else None, sex, variant)
    elif command == "fertility":
        country = _arg(args, 1, "900")
        start_year = int(_arg(args, 2, 2000))
        end_year = _arg(args, 3)
        result = get_fertility_rate(country, start_year, int(end_year) if end_year else None)
    elif command == "life_expectancy":
        country = _arg(args, 1, "900")
        start_year = int(_arg(args, 2, 2000))
        end_year = _arg(args, 3)
        sex = _arg(args, 4, "Both sexes")
        result = get_life_expectancy(country, start_year, int(end_year) if end_year else None, sex)
    elif command == "migration":
        country = _arg(args, 1, "900")
        start_year = int(_arg(args, 2, 2000))
        end_year = _arg(args, 3)
        result = get_migration(country, start_year, int(end_year) if end_year else None)
    print(json.dumps(result))


if __name__ == "__main__":
    main()
