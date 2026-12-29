"""
EIA Short-Term Energy Outlook (STEO) Data Fetcher
Monthly energy history and forecasts: oil, natural gas, electricity and coal
via EIA API v2 (free key required via EIA_API_KEY). Each row says whether it is a forecast.

Commands (without a period: the last three years and the whole forecast):
  oil [product=crude_price_wti] [start] [end]     crude_production, crude_price_wti, crude_price_brent, crude_net_imports, refinery_runs
  natural_gas [start] [end]                       production, consumption, Henry Hub price, exports, imports
  electricity [sector=total] [start] [end]        use by sector (residential, commercial, industrial, total) or retail_price
  coal [start] [end]                              production, consumption, exports, price
  series [series_id=WTIPUUS] [start] [end]        any series of the outlook by its id
  available
"""
import sys
import json
import os
from typing import Any, Dict

import eia_v2
import fincept_connector as fc
import fincept_json

API_KEY = os.environ.get('EIA_API_KEY', '')

# Series ids of the outlook, as in EIA's bulk file STEO.zip.
OIL_SERIES = {
    "crude_production": "COPRPUS",
    "crude_price_wti": "WTIPUUS",
    "crude_price_brent": "BREPUUS",
    "crude_net_imports": "CONIPUS",
    "refinery_runs": "CORIPUS"
}

GAS_SERIES = {
    "production": "NGPRPUS",
    "consumption": "NGTCPUS",
    "price_henry_hub": "NGHHUUS",
    "exports": "NGEXPUS",
    "imports": "NGIMPUS"
}

ELEC_SERIES = {
    "residential": "ELRCP_US",
    "commercial": "ELCCP_US",
    "industrial": "ELICP_US",
    "total": "ELTCP_US",
    "retail_price": "ESTCU_US"
}

COAL_SERIES = {
    "production": "CLPRPUS_TON",
    "consumption": "CLTCPUS_TON",
    "exports": "CLEXPUS_TON",
    "price": "CLEUDUS"
}


def _get(series_ids: Any, start_period: str = None, end_period: str = None) -> Dict[str, Any]:
    """The rows of one or more series, each marked as forecast or not."""
    if not start_period and not end_period:
        start_period = fc.ago(years=3)
    data = eia_v2.steo(API_KEY, series_ids, "monthly", start_period, end_period)
    if "error" not in data:
        data["note"] = "The latest one to three months before the forecast are EIA estimates for some series"
    return data


def get_steo_series(series_id: str, start_period: str = None, end_period: str = None) -> Any:
    data = _get(series_id, start_period, end_period)
    if "error" in data:
        return {"series_id": series_id, **data}
    return {"series_id": series_id, "start": start_period, "end": end_period, "data": data}


def _get_group(name: str, table: Dict[str, str], start: str = None, end: str = None) -> Any:
    data = _get(list(table.values()), start, end)
    if "error" in data:
        return {"forecast_type": name, **data}
    rows = data["response"]["data"]
    series = {}
    for key, series_id in table.items():
        own = [r for r in rows if r.get("seriesId") == series_id]
        series[key] = {"series_id": series_id, "start": start, "end": end,
                       "data": {"response": {"total": len(own), "data": own}}}
    return {"forecast_type": name, "start": start, "end": end, "first_forecast": data["first_forecast"],
            "note": data["note"], "series": series}


def get_oil_forecast(product: str = "crude_price_wti", start: str = None, end: str = None) -> Any:
    if product.lower() in ("crude_imports", "crude_exports"):
        raise ValueError("The outlook forecasts net imports of crude oil only, not imports and exports "
                         "separately: use crude_net_imports")
    series_id = OIL_SERIES.get(product.lower(), product)
    return get_steo_series(series_id, start, end)


def get_natural_gas_forecast(start: str = None, end: str = None) -> Any:
    return _get_group("natural_gas", GAS_SERIES, start, end)


def get_electricity_forecast(sector: str = "total", start: str = None, end: str = None) -> Any:
    series_id = ELEC_SERIES.get(sector.lower(), sector)
    return get_steo_series(series_id, start, end)


def get_coal_forecast(start: str = None, end: str = None) -> Any:
    return _get_group("coal", COAL_SERIES, start, end)


def get_available_series() -> Any:
    return {
        "oil": OIL_SERIES,
        "natural_gas": GAS_SERIES,
        "electricity": ELEC_SERIES,
        "coal": COAL_SERIES,
        "description": "EIA STEO series IDs — use with 'series' command",
        "api_response": eia_v2.get(API_KEY, "steo")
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
    try:
        if command == "series":
            series_id = _arg(args, 1, "WTIPUUS")
            start_period = _arg(args, 2)
            end_period = _arg(args, 3)
            result = get_steo_series(series_id, start_period, end_period)
        elif command == "oil":
            product = _arg(args, 1, "crude_price_wti")
            start = _arg(args, 2)
            end = _arg(args, 3)
            result = get_oil_forecast(product, start, end)
        elif command == "natural_gas":
            start = _arg(args, 1)
            end = _arg(args, 2)
            result = get_natural_gas_forecast(start, end)
        elif command == "electricity":
            sector = _arg(args, 1, "total")
            start = _arg(args, 2)
            end = _arg(args, 3)
            result = get_electricity_forecast(sector, start, end)
        elif command == "coal":
            start = _arg(args, 1)
            end = _arg(args, 2)
            result = get_coal_forecast(start, end)
        elif command == "available":
            result = get_available_series()
    except ValueError as e:
        result = {"error": str(e), "code": "bad_args"}
    print(fincept_json.dumps(result))


if __name__ == "__main__":
    main()
