"""
EIA Petroleum Data Fetcher
EIA Petroleum data: crude oil inventory, imports/exports, refinery runs, gasoline prices by region.

Commands (without a period the answer covers the last year, or two years for monthly data):
  stocks [district=1] [start] [end]             crude oil stocks excluding the strategic reserve, weekly
  refinery [district=1] [start] [end]           refinery input of crude oil and utilisation, weekly
  gasoline [grade=R] [area=U.S.] [start] [end]  retail prices of gasoline (R, M, P, A = all) or diesel (D), weekly
  imports [country=Canada] [start] [end]        crude oil imports from a country, monthly
  exports [country=Mexico] [start] [end]        exports of crude oil, and of crude oil and products, monthly
  series [series_id=PET.WCRSTUS1.W] [start] [end]   any EIA series by its id
"""
import sys
import json
import os
import re
from typing import Any

import eia_v2
import fincept_json

API_KEY = os.environ.get('EIA_API_KEY', '')

# Petroleum districts (PADD): the number inside the ids of the weekly series; "US" has ids of its own.
DISTRICTS = {"US": "", "1": "1", "2": "2", "3": "3", "4": "4", "5": "5", "East Coast": "1", "Midwest": "2",
             "Gulf Coast": "3", "Rocky Mountain": "4", "West Coast": "5"}
GRADES = {"R": "EMM_EPMR", "M": "EMM_EPMM", "P": "EMM_EPMP", "A": "EMM_EPM0", "D": "EMD_EPD2D",
          "regular": "EMM_EPMR", "midgrade": "EMM_EPMM", "premium": "EMM_EPMP", "all": "EMM_EPM0",
          "diesel": "EMD_EPD2D"}
# EIA prices gasoline in these areas; diesel in the U.S., the districts and California.
AREAS = {"U.S.": "NUS", "1": "R10", "1A": "R1X", "1B": "R1Y", "1C": "R1Z", "2": "R20", "3": "R30", "4": "R40",
         "5": "R50", "East Coast": "R10", "New England": "R1X", "Central Atlantic": "R1Y", "Lower Atlantic": "R1Z",
         "Midwest": "R20", "Gulf Coast": "R30", "Rocky Mountain": "R40", "West Coast": "R50", "CA": "SCA",
         "CO": "SCO", "FL": "SFL", "MA": "SMA", "MN": "SMN", "NY": "SNY", "OH": "SOH", "TX": "STX", "WA": "SWA"}


def get_crude_stocks(pad_district: str, start_period: str = None, end_period: str = None) -> Any:
    n = eia_v2.pick(DISTRICTS, pad_district, "district")
    series_id = f"WCESTP{n}1" if n else "WCESTUS1"
    return eia_v2.rows(API_KEY, "petroleum/stoc/wstk", "weekly", {"series": series_id}, start_period, end_period)


def get_refinery_runs(pad_district: str, start_period: str = None, end_period: str = None) -> Any:
    n = eia_v2.pick(DISTRICTS, pad_district, "district")
    series_ids = [f"WCRRIP{n}2", f"W_NA_YUP_R{n}0_PER"] if n else ["WCRRIUS2", "WPULEUS3"]
    return eia_v2.rows(API_KEY, "petroleum/pnp/wiup", "weekly", {"series": series_ids}, start_period, end_period)


def get_gasoline_prices(grade: str, area: str, start_period: str = None, end_period: str = None) -> Any:
    series_id = f'{eia_v2.pick(GRADES, grade, "grade")}_PTE_{eia_v2.pick(AREAS, area, "area")}_DPG'
    return eia_v2.rows(API_KEY, "petroleum/pri/gnd", "weekly", {"series": series_id}, start_period, end_period)


def _by_country(route: str, facets: dict, words: str, country: str, start_period: str, end_period: str) -> Any:
    """Rows of the U.S. series named "U.S. {words} {country} of ..."; EIA has no filter by country name."""
    result = eia_v2.rows(API_KEY, route, "monthly", facets, start_period, end_period)
    if "error" in result:
        return result
    named = [(re.match(rf"U\.S\. {words} (.+?) of (?:Crude Oil|Total Petroleum)", str(r.get("series-description"))), r)
             for r in result["response"]["data"]]
    data = [r for m, r in named if m and m[1].lower() == country.strip().lower()]
    if not data:
        names = sorted({m[1] for m, _ in named if m})
        return {"error": f"EIA has no {words.lower()} {country!r} in this period. Choose one of: {', '.join(names)}",
                "code": "no_data"}
    result["response"].update({"data": data, "total": len(data)})
    return result


def get_imports(origin: str, start_period: str = None, end_period: str = None) -> Any:
    return _by_country("petroleum/move/impcus", {"product": "EPC0", "process": "IM0"}, "Imports from", origin,
                       start_period, end_period)


def get_exports(destination: str, start_period: str = None, end_period: str = None) -> Any:
    # EP00 = crude oil and petroleum products together, EPC0 = crude oil alone
    return _by_country("petroleum/move/expc", {"product": ["EP00", "EPC0"], "process": "EEX"}, "Exports to",
                       destination, start_period, end_period)


def get_series(series_id: str, start: str = None, end: str = None) -> Any:
    return eia_v2.series(API_KEY, series_id, start, end)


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
    try:
        if command == "stocks":
            pad_district = _arg(args, 1, "1")
            start_period = _arg(args, 2)
            end_period = _arg(args, 3)
            result = get_crude_stocks(pad_district, start_period, end_period)
        elif command == "imports":
            origin = _arg(args, 1, "Canada")
            start_period = _arg(args, 2)
            end_period = _arg(args, 3)
            result = get_imports(origin, start_period, end_period)
        elif command == "refinery":
            pad_district = _arg(args, 1, "1")
            start_period = _arg(args, 2)
            end_period = _arg(args, 3)
            result = get_refinery_runs(pad_district, start_period, end_period)
        elif command == "gasoline":
            grade = _arg(args, 1, "R")
            area = _arg(args, 2, "U.S.")
            start_period = _arg(args, 3)
            end_period = _arg(args, 4)
            result = get_gasoline_prices(grade, area, start_period, end_period)
        elif command == "exports":
            destination = _arg(args, 1, "Mexico")
            start_period = _arg(args, 2)
            end_period = _arg(args, 3)
            result = get_exports(destination, start_period, end_period)
        elif command == "series":
            series_id = _arg(args, 1, "PET.WCRSTUS1.W")
            start = _arg(args, 2)
            end = _arg(args, 3)
            result = get_series(series_id, start, end)
    except ValueError as e:
        result = {"error": str(e), "code": "bad_args"}
    print(fincept_json.dumps(result))


if __name__ == "__main__":
    main()
