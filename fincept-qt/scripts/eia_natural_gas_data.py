"""
EIA Natural Gas Data Fetcher
EIA Natural Gas: Henry Hub prices, storage levels, production, consumption, LNG exports.

Commands (without a period the answer covers the last year, or two years for monthly data):
  henry_hub [start] [end]                    Henry Hub spot price, daily
  storage [region=national] [start] [end]    working gas in underground storage, weekly
  production [state=TX] [start] [end]        marketed production, monthly
  consumption [sector=residential] [start] [end]   deliveries to a sector, monthly
  lng [terminal] [start] [end]               exports of liquefied natural gas from a terminal, or all, monthly
  spot [series=RNGWHHD] [start] [end]        a daily price series of EIA's spot and futures table
"""
import sys
import json
import os
from typing import Any

import eia_v2
import fincept_json

API_KEY = os.environ.get('EIA_API_KEY', '')

STORAGE = {"national": "NW2_EPG0_SWO_R48_BCF", "East": "NW2_EPG0_SWO_R31_BCF", "Midwest": "NW2_EPG0_SWO_R32_BCF",
           "South Central": "NW2_EPG0_SWO_R33_BCF", "South Central salt": "NW2_EPG0_SSO_R33_BCF",
           "South Central nonsalt": "NW2_EPG0_SNO_R33_BCF", "Mountain": "NW2_EPG0_SWO_R34_BCF",
           "Pacific": "NW2_EPG0_SWO_R35_BCF", "Lower 48": "NW2_EPG0_SWO_R48_BCF"}
CONSUMPTION = {"residential": "N3010US2", "commercial": "N3020US2", "industrial": "N3035US2", "vehicle": "N3025US2",
               "electric power": "N3045US2", "lease and plant": "N9160US2", "pipeline": "N9170US2",
               "total": "N9140US2"}
LNG_TERMINALS = {"Sabine Pass": "YSPL", "Plaquemines": "YPLAQ", "Corpus Christi": "YCRP", "Freeport": "YFPT",
                 "Cameron": "YCAM", "Calcasieu Pass": "YCCPL", "Cove Point": "YCPT", "Elba Island": "YELBA",
                 "Golden Pass": "YGPT", "all": ""}


def get_henry_hub_price(start_period: str = None, end_period: str = None) -> Any:
    return get_spot_prices("RNGWHHD", start_period, end_period)


def get_storage_levels(region: str, start_period: str = None, end_period: str = None) -> Any:
    series_id = eia_v2.pick(STORAGE, region, "storage region")
    return eia_v2.rows(API_KEY, "natural-gas/stor/wkly", "weekly", {"series": series_id}, start_period, end_period)


def get_production(state: str, start_period: str = None, end_period: str = None) -> Any:
    code = "FX" if "offshore" in state.lower() else state.replace(".", "").strip().upper()
    if len(code) != 2 or not code.isalpha():
        raise ValueError(f"Unknown state {state!r}: use its two letters (TX), US, or offshore for the Gulf")
    return eia_v2.rows(API_KEY, "natural-gas/prod/sum", "monthly", {"series": f"N9050{code}2"}, start_period,
                       end_period)


def get_consumption(sector: str, start_period: str = None, end_period: str = None) -> Any:
    series_id = eia_v2.pick(CONSUMPTION, sector, "sector")
    return eia_v2.rows(API_KEY, "natural-gas/cons/sum", "monthly", {"series": series_id}, start_period, end_period)


def get_lng_exports(terminal: str, start_period: str = None, end_period: str = None) -> Any:
    port = eia_v2.pick(LNG_TERMINALS, terminal, "terminal")
    route, series_id = (("natural-gas/move/poe2", f"NGM_EPG0_ENG_{port}-Z00_MMCF") if port
                        else ("natural-gas/move/expc", "N9133US2"))
    return eia_v2.rows(API_KEY, route, "monthly", {"series": series_id}, start_period, end_period)


def get_spot_prices(location: str, start_period: str = None, end_period: str = None) -> Any:
    return eia_v2.rows(API_KEY, "natural-gas/pri/fut", "daily", {"series": location}, start_period, end_period)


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
        if command == "henry_hub":
            start_period = _arg(args, 1)
            end_period = _arg(args, 2)
            result = get_henry_hub_price(start_period, end_period)
        elif command == "storage":
            region = _arg(args, 1, "national")
            start_period = _arg(args, 2)
            end_period = _arg(args, 3)
            result = get_storage_levels(region, start_period, end_period)
        elif command == "production":
            state = _arg(args, 1, "TX")
            start_period = _arg(args, 2)
            end_period = _arg(args, 3)
            result = get_production(state, start_period, end_period)
        elif command == "consumption":
            sector = _arg(args, 1, "residential")
            start_period = _arg(args, 2)
            end_period = _arg(args, 3)
            result = get_consumption(sector, start_period, end_period)
        elif command == "lng":
            terminal = _arg(args, 1, "Sabine Pass")
            start_period = _arg(args, 2)
            end_period = _arg(args, 3)
            result = get_lng_exports(terminal, start_period, end_period)
        elif command == "spot":
            location = _arg(args, 1, "RNGWHHD")
            start_period = _arg(args, 2)
            end_period = _arg(args, 3)
            result = get_spot_prices(location, start_period, end_period)
    except ValueError as e:
        result = {"error": str(e), "code": "bad_args"}
    print(fincept_json.dumps(result))


if __name__ == "__main__":
    main()
