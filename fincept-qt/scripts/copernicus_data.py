"""
Copernicus Climate Change Service (C3S) Data Fetcher
The dataset catalogue of the Climate Data Store, and the global 2 m air temperature (ERA5, daily) of
ECMWF's Climate Pulse with its anomaly against 1991-2020. No key needed.

Commands (without a month: the last complete one):
  datasets
  info <dataset_name>
  temperature [year] [month]

The fields themselves (ERA5 variables, sea level) are delivered only as NetCDF or GRIB files through the
Data Store's job queue, not as numbers this connector could return.
"""
import sys
import json
import csv
import io
import requests
from typing import Dict, Any

import fincept_connector as fc

BASE_URL = "https://cds.climate.copernicus.eu/api/catalogue/v1"
PULSE_URL = "https://sites.ecmwf.int/data/climatepulse/data/series/era5_daily_series_2t_global.csv"

session = requests.Session()
adapter = requests.adapters.HTTPAdapter(pool_connections=10, pool_maxsize=10, max_retries=3)
session.mount('https://', adapter)
session.mount('http://', adapter)


def _get(url: str) -> Any:
    """The response, or {"error": ...}."""
    try:
        response = session.get(url, timeout=60)
        response.raise_for_status()
        return response
    except requests.exceptions.RequestException as e:
        return {"error": fc.request_error("Copernicus", e)}


def _files_only(dataset: str) -> Dict:
    return {"error": "Copernicus delivers this dataset only as files, through its job queue: download it at "
                     f"https://cds.climate.copernicus.eu/datasets/{dataset} (free account)", "code": "not_supported"}


def _dataset(c: Dict) -> Dict:
    first, last = ((c.get("extent") or {}).get("temporal") or {}).get("interval", [[None, None]])[0]
    return {"id": c["id"], "title": c.get("title"), "data_from": (first or "")[:10] or None,
            "data_to": (last or "")[:10] or None, "updated": (c.get("updated") or "")[:10] or None}


def get_datasets() -> Any:
    """Return all publicly available datasets in the Copernicus CDS catalogue."""
    response = _get(f"{BASE_URL}/collections?limit=1000")
    if isinstance(response, dict):
        return response
    rows = [_dataset(c) for c in response.json()["collections"]]
    return {"datasets": sorted(rows, key=lambda r: r["id"]), "count": len(rows)}


def get_temperature_anomaly(year: int = 0, month: int = 0) -> Any:
    """Global mean 2 m air temperature of a month (mean of its days) and its anomaly, with the daily values."""
    wanted = f"{year}-{month:02d}" if year and month else fc.ago(months=1, fmt="%Y-%m")
    response = _get(PULSE_URL)
    if isinstance(response, dict):
        return response
    lines = [line for line in response.text.splitlines() if not line.startswith("#")]
    days = [{"date": r["date"], "temperature_c": fc.number(r["2t"]), "normal_1991_2020_c": fc.number(r["clim_91-20"]),
             "anomaly_c": fc.number(r["ano_91-20"]), "status": r["status"].lower()}
            for r in csv.DictReader(io.StringIO("\n".join(lines))) if r["date"].startswith(wanted)]
    if not days:
        return {"error": f"Climate Pulse has no days for {wanted}: it covers 1940 to a few days ago", "code": "no_data"}
    note = {"note": "The month is not over: the mean of the days so far."} if wanted == fc.ago(fmt="%Y-%m") else {}
    return {"month": wanted, "days": len(days), "unit": "degrees Celsius", **note,
            "temperature_c": round(sum(d["temperature_c"] for d in days) / len(days), 3),
            "anomaly_c": round(sum(d["anomaly_c"] for d in days) / len(days), 3),
            "reference_period": "1991-2020", "source": "ECMWF Climate Pulse, ERA5",
            "data": days}


def get_dataset_info(dataset_name: str) -> Any:
    """Return title, description, period covered and keywords of a specific CDS dataset."""
    response = _get(f"{BASE_URL}/collections/{dataset_name}")
    if isinstance(response, dict):
        return response
    c = response.json()
    return {"dataset": dataset_name, "info": {**_dataset(c), "description": c.get("description"),
                                              "keywords": "; ".join(c.get("keywords") or []), "license": c.get("license"),
                                              "doi": c.get("sci:doi")}}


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
    if command == "datasets":
        result = get_datasets()
    elif command == "era5":
        result = _files_only("reanalysis-era5-single-levels-monthly-means")
    elif command == "temperature":
        year = int(_arg(args, 1) or 0)
        month = int(_arg(args, 2) or 0)
        result = get_temperature_anomaly(year, month)
    elif command == "sea_level":
        result = _files_only("satellite-sea-level-global")
    elif command == "indices":
        result = {"error": "The Copernicus Data Store has no climate index series (ENSO, NAO, PDO): see "
                           "https://psl.noaa.gov/data/climateindices/list/", "code": "not_supported"}
    elif command == "info":
        dataset_name = args[1] if len(args) > 1 else ""
        if not dataset_name:
            result = {"error": "dataset_name required"}
        else:
            result = get_dataset_info(dataset_name)
    print(json.dumps(result))


if __name__ == "__main__":
    main()
