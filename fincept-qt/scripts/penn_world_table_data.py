"""
Penn World Tables Data Fetcher
Fetches national accounts, productivity, and living standards data from the Penn World
Table for 185 countries from 1950 (no key required). Read from the official workbook on
DataverseNL; the edition and the definitions of the variables come from the workbook itself.
"""
import sys
import json
import os
import re
from typing import Dict, Any, List

import requests

import fincept_connector as fc
import fincept_json

BASE_URL = "https://dataverse.nl/api"
PWT_DATASET_DOI = "doi:10.34894/FABVLR"  # version 11.0
DATASET_PAGE = f"https://dataverse.nl/dataset.xhtml?persistentId={PWT_DATASET_DOI}"

# The variables of the workbook (their definitions are read from it)
PWT_VARIABLES = ("rgdpe", "rgdpo", "pop", "emp", "avh", "hc", "ccon", "cda", "cgdpe", "cgdpo", "cn", "ck", "ctfp",
                 "cwtfp", "rgdpna", "rconna", "rdana", "rnna", "rkna", "rtfpna", "rwtfpna", "labsh", "irr", "delta",
                 "xr", "pl_con", "pl_da", "pl_gdpo", "i_cig", "i_xm", "i_xr", "i_outlier", "i_irr", "cor_exp",
                 "csh_c", "csh_i", "csh_g", "csh_x", "csh_m", "csh_r", "pl_c", "pl_i", "pl_g", "pl_x", "pl_m",
                 "pl_n", "pl_k")

session = fc.http_session()


def _workbook_path() -> str:
    """The downloaded workbook. An edition never changes, so it is downloaded once."""
    import fincept_paths
    path = str(fincept_paths.cache_file("penn_world_table", PWT_DATASET_DOI.rsplit("/", 1)[-1] + ".xlsx"))
    if os.path.exists(path):
        return path
    listing = session.get(f"{BASE_URL}/datasets/:persistentId/", params={"persistentId": PWT_DATASET_DOI}, timeout=30)
    listing.raise_for_status()
    files = listing.json()["data"]["latestVersion"]["files"]
    file_id = next(f["dataFile"]["id"] for f in files if re.fullmatch(r"pwt\d+\.xlsx", f["label"]))
    response = session.get(f"{BASE_URL}/access/datafile/{file_id}", timeout=120)
    response.raise_for_status()
    if not response.content.startswith(b"PK"):
        raise ValueError("the download is not an .xlsx workbook")
    with open(path + ".part", "wb") as f:
        f.write(response.content)
    os.replace(path + ".part", path)
    return path


def _load() -> Dict[str, Any]:
    """{"dataset": edition, "legend": {variable: definition}, "rows": [{variable: value}]}, or {"error": ...}."""
    import openpyxl
    try:
        book = openpyxl.load_workbook(_workbook_path(), read_only=True, data_only=True)
        try:
            edition = next(book["Info"].iter_rows(values_only=True))[0]
            table = book["Data"].iter_rows(values_only=True)
            head = next(table)
            legend = {r[0]: " ".join(str(r[1]).split()) for r in book["Legend"].iter_rows(values_only=True)
                      if r and len(r) > 1 and r[1] and r[0] in head[4:]}  # after country, currency and year
            rows = []
            for r in table:
                if not r or not r[0]:
                    break  # the sheet goes on with a million empty rows
                rows.append(dict(zip(head, r)))
        finally:
            book.close()
    except requests.exceptions.RequestException as e:
        message = fc.request_error("DataverseNL", e)
        return {"error": message, "code": fc.classify_error(message)}
    except (StopIteration, KeyError, ValueError, OSError) as e:
        return {"error": f"Could not read the Penn World Table workbook ({e}). Open it at {DATASET_PAGE}"}
    return {"dataset": str(edition), "legend": legend, "rows": rows}


def _table(country: str, variables: List[str], start_year: int, end_year: int = None) -> Dict[str, Any]:
    """The variables of one country (ISO code or name), one row per year."""
    book = _load()
    if "error" in book:
        return book
    want = country.strip().lower()
    own = [r for r in book["rows"] if want in (str(r["countrycode"]).lower(), str(r["country"]).lower())]
    if not own:
        return {"error": f"The Penn World Table has no country {country!r}: use its three-letter code, such as USA",
                "code": "bad_args"}
    rows = [{"year": r["year"], **{v: r.get(v) for v in variables}} for r in own
            if r["year"] >= start_year and (not end_year or r["year"] <= end_year)
            and any(r.get(v) is not None for v in variables)]
    if not rows:
        return {"error": f"No Penn World Table data for {own[0]['country']} in this period", "code": "no_data"}
    return {"country": own[0]["countrycode"], "country_name": own[0]["country"], "start_year": rows[0]["year"],
            "end_year": rows[-1]["year"], "definitions": {v: book["legend"].get(v, v) for v in variables},
            "dataset": book["dataset"], "access_url": DATASET_PAGE, "data": rows}


def get_pwt_data(country: str, indicator: str, start_year: int = 1960, end_year: int = None) -> Dict:
    if indicator not in PWT_VARIABLES:
        return {"error": f"Unknown indicator {indicator!r}. Choose one of: {', '.join(PWT_VARIABLES)}", "code": "bad_args"}
    out = _table(country, [indicator], start_year, end_year)
    if "error" not in out:
        out.update({"indicator": indicator, "indicator_description": out.pop("definitions")[indicator]})
        out["data"] = [{"year": r["year"], "value": r[indicator]} for r in out["data"]]
    return out


def get_gdp_data(country: str, start_year: int = 1960, end_year: int = None) -> Dict:
    return _table(country, ["rgdpe", "rgdpo", "cgdpe", "cgdpo", "rgdpna", "pop"], start_year, end_year)


def get_productivity(country: str, start_year: int = 1960, end_year: int = None) -> Dict:
    return _table(country, ["ctfp", "cwtfp", "rtfpna", "hc", "labsh", "avh"], start_year, end_year)


def get_trade_openness(country: str, start_year: int = 1960, end_year: int = None) -> Dict:
    return _table(country, ["csh_x", "csh_m", "csh_r", "pl_x", "pl_m"], start_year, end_year)


def get_available_indicators() -> Dict:
    book = _load()
    if "error" in book:
        return book
    return {"total_indicators": len(book["legend"]), "dataset": book["dataset"],
            "indicators": [{"indicator": k, "definition": v} for k, v in book["legend"].items()]}


def get_countries() -> Dict:
    book = _load()
    if "error" in book:
        return book
    years: Dict[str, List[int]] = {}
    names = {}
    for r in book["rows"]:
        if r.get("rgdpe") is not None:
            years.setdefault(r["countrycode"], []).append(r["year"])
            names[r["countrycode"]] = r["country"]
    return {"total_countries": len(names), "dataset": book["dataset"],
            "countries": [{"code": c, "country": names[c], "first_year": min(y), "last_year": max(y)}
                          for c, y in years.items()]}


def main(args=None):
    if args is None:
        args = sys.argv[1:]
    if not args:
        print(json.dumps({"error": "No command provided"}))
        return
    command = args[0]
    result = {"error": f"Unknown command: {command}"}
    if command == "data":
        country = args[1] if len(args) > 1 else "USA"
        indicator = args[2] if len(args) > 2 else "rgdpe"
        start_year = int(args[3]) if len(args) > 3 and args[3] else 1960
        end_year = int(args[4]) if len(args) > 4 and args[4] else None
        result = get_pwt_data(country, indicator, start_year, end_year)
    elif command == "gdp":
        country = args[1] if len(args) > 1 else "USA"
        start_year = int(args[2]) if len(args) > 2 and args[2] else 1960
        end_year = int(args[3]) if len(args) > 3 and args[3] else None
        result = get_gdp_data(country, start_year, end_year)
    elif command == "productivity":
        country = args[1] if len(args) > 1 else "USA"
        start_year = int(args[2]) if len(args) > 2 and args[2] else 1960
        end_year = int(args[3]) if len(args) > 3 and args[3] else None
        result = get_productivity(country, start_year, end_year)
    elif command == "trade":
        country = args[1] if len(args) > 1 else "USA"
        start_year = int(args[2]) if len(args) > 2 and args[2] else 1960
        end_year = int(args[3]) if len(args) > 3 and args[3] else None
        result = get_trade_openness(country, start_year, end_year)
    elif command == "indicators":
        result = get_available_indicators()
    elif command == "countries":
        result = get_countries()
    print(fincept_json.dumps(result))


if __name__ == "__main__":
    main()
