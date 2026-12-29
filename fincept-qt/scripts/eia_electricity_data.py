"""
EIA Electricity Data Fetcher
EIA Electricity: US generation by source, capacity, grid demand, retail prices by state.

Commands (without a period the answer covers the last two years; demand: the last two days):
  generation [source=SUN] [state=CA] [start] [end]     net generation of one energy source, monthly
  mix [state=CA] [year]                                net generation by energy source in a year
  prices [sector=residential] [state=CA] [start] [end] average retail price, monthly
  demand [region=CISO] [start] [end]                   demand on a balancing authority's grid, hourly, UTC
  capacity [source=SUN] [state=CA] [year]              generating capacity at the end of a year
Sources: SUN solar, WND wind, NUC nuclear, NG natural gas; coal and hydro are COW and HYC in generation,
BIT or SUB and WAT in capacity.
"""
import sys
import json
import os
from datetime import date
from typing import Any

import eia_v2
import fincept_json

API_KEY = os.environ.get('EIA_API_KEY', '')
OPERATIONS = "electricity/electric-power-operational-data"
GENERATORS = "electricity/operating-generator-capacity"
SECTORS = {"residential": "RES", "commercial": "COM", "industrial": "IND", "transportation": "TRA", "all": "ALL",
           "RES": "RES", "COM": "COM", "IND": "IND", "TRA": "TRA"}


def get_generation(source: str, state: str, start_period: str = None, end_period: str = None) -> Any:
    # sector 99 = all sectors; without it every sector comes as rows of its own next to their total
    facets = {"fueltypeid": source.upper(), "location": state.upper(), "sectorid": "99"}
    return eia_v2.rows(API_KEY, OPERATIONS, "monthly", facets, start_period, end_period, columns=("generation",))


def get_retail_prices(sector: str, state: str, start_period: str = None, end_period: str = None) -> Any:
    facets = {"sectorid": eia_v2.pick(SECTORS, sector, "sector"), "stateid": state.upper()}
    return eia_v2.rows(API_KEY, "electricity/retail-sales", "monthly", facets, start_period, end_period,
                       columns=("price",))


def get_demand(region: str, start_period: str = None, end_period: str = None) -> Any:
    facets = {"respondent": region.upper(), "type": "D"}
    return eia_v2.rows(API_KEY, "electricity/rto/region-data", "hourly", facets, start_period, end_period)


def get_capacity(source: str, state: str, year: str = None) -> Any:
    """Capacity of the operable generators of one source: EIA lists the generators month by month."""
    info = eia_v2.get(API_KEY, GENERATORS)
    if "error" in info:
        return info
    month = str(info["response"].get("endPeriod") or "")[:7]  # the newest inventory
    if year:
        month = min(eia_v2.period(year, "monthly", last=True), month or "9999-12")
        if month[:4] != str(year)[:4]:
            return {"error": f"EIA has no inventory of generators for {year} yet", "code": "no_data"}
    if not month:
        return {"error": "EIA did not say which month its newest inventory of generators is for: give a year"}
    columns = ("nameplate-capacity-mw", "net-summer-capacity-mw")
    result = eia_v2.rows(API_KEY, GENERATORS, "monthly", {"energy_source_code": source.upper(),
                         "stateid": state.upper()}, month, month, columns=columns)
    if "error" in result:
        return result
    units = result["response"]["data"]
    row = {"period": month, "stateid": state.upper(), "energy_source_code": source.upper(), "generators": len(units)}
    for name in columns:
        row[name] = round(sum(u[name] for u in units if isinstance(u.get(name), (int, float))), 1)
    result["response"].update({"data": [row], "total": 1})
    return result


def get_net_generation_mix(state: str, year: str = None) -> Any:
    # The newest full year: last year's figures come out months after it, so ask for two years.
    start = year or str(date.today().year - 2)
    result = eia_v2.rows(API_KEY, OPERATIONS, "annual", {"location": state.upper(), "sectorid": "99"}, start, year,
                         columns=("generation",))
    if "error" not in result:
        rows = result["response"]["data"]
        newest = max(str(r.get("period")) for r in rows)
        rows = [r for r in rows if str(r.get("period")) == newest]
        result["response"].update({"data": rows, "total": len(rows)})
        result["note"] = "Some rows are totals of others, such as all fuels, fossil fuels or renewables"
    return result


def get_utility_data(utility_id: str = None, start_period: str = None, end_period: str = None) -> Any:
    return {"error": "The EIA API has no figures by utility, only by state. The yearly files by utility are at "
                     "https://www.eia.gov/electricity/data/eia861/", "code": "not_supported"}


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
        if command == "generation":
            source = _arg(args, 1, "SUN")
            state = _arg(args, 2, "CA")
            start_period = _arg(args, 3)
            end_period = _arg(args, 4)
            result = get_generation(source, state, start_period, end_period)
        elif command == "prices":
            sector = _arg(args, 1, "residential")
            state = _arg(args, 2, "CA")
            start_period = _arg(args, 3)
            end_period = _arg(args, 4)
            result = get_retail_prices(sector, state, start_period, end_period)
        elif command == "demand":
            region = _arg(args, 1, "CISO")
            start_period = _arg(args, 2)
            end_period = _arg(args, 3)
            result = get_demand(region, start_period, end_period)
        elif command == "capacity":
            source = _arg(args, 1, "SUN")
            state = _arg(args, 2, "CA")
            year = _arg(args, 3)
            result = get_capacity(source, state, year)
        elif command == "mix":
            state = _arg(args, 1, "CA")
            year = _arg(args, 2)
            result = get_net_generation_mix(state, year)
        elif command == "utility":
            utility_id = _arg(args, 1, "14328")
            start_period = _arg(args, 2)
            end_period = _arg(args, 3)
            result = get_utility_data(utility_id, start_period, end_period)
    except ValueError as e:
        result = {"error": str(e), "code": "bad_args"}
    print(fincept_json.dumps(result))


if __name__ == "__main__":
    main()
