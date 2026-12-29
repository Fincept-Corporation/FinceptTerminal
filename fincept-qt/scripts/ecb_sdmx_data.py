"""
ECB SDMX REST API Data Fetcher
Official ECB exchange rates, monetary stats, bond yields, balance of payments.
No API key required.
"""
import sys
import json
import os
import requests
from typing import Dict, Any, Optional, List

BASE_URL = "https://data-api.ecb.europa.eu/service/data"
META_URL = "https://data-api.ecb.europa.eu/service"

session = requests.Session()
adapter = requests.adapters.HTTPAdapter(pool_connections=10, pool_maxsize=10, max_retries=3)
session.mount('https://', adapter)
session.mount('http://', adapter)
session.headers.update({"Accept": "application/json"})


def _make_request(endpoint: str, params: Dict = None) -> Any:
    """Make HTTP request with error handling."""
    url = f"{BASE_URL}/{endpoint}" if not endpoint.startswith('http') else endpoint
    try:
        response = session.get(url, params=params, timeout=30)
        response.raise_for_status()
        return response.json()
    except requests.exceptions.HTTPError as e:
        return {"error": f"HTTP {e.response.status_code}: {str(e)}"}
    except requests.exceptions.RequestException as e:
        return {"error": f"Request failed: {str(e)}"}
    except (json.JSONDecodeError, ValueError) as e:
        return {"error": f"JSON decode error: {str(e)}"}


def _parse_sdmx_json(data: Any, series_name: str = "series") -> Any:
    """Parse SDMX-JSON response into a simplified structure."""
    if isinstance(data, dict) and "error" in data:
        return data
    try:
        dataset = data.get("dataSets", [{}])[0]
        structure = data.get("structure", {})
        dimensions = structure.get("dimensions", {}).get("series", [])
        obs_dims = structure.get("dimensions", {}).get("observation", [])
        attributes = structure.get("attributes", {}).get("series", [])

        # Build time periods from observation dimension
        time_periods = []
        for obs_dim in obs_dims:
            if obs_dim.get("id") == "TIME_PERIOD":
                time_periods = [v.get("id") for v in obs_dim.get("values", [])]

        series_list = []
        for series_key, series_data in dataset.get("series", {}).items():
            # Parse dimension values from key
            key_parts = series_key.split(":")
            dim_values = {}
            for i, dim in enumerate(dimensions):
                if i < len(key_parts):
                    idx = int(key_parts[i])
                    values = dim.get("values", [])
                    if idx < len(values):
                        dim_values[dim.get("id")] = values[idx].get("id", "")

            # Extract observations
            observations = []
            for obs_key, obs_val in series_data.get("observations", {}).items():
                idx = int(obs_key)
                period = time_periods[idx] if idx < len(time_periods) else obs_key
                value = obs_val[0] if obs_val else None
                observations.append({"period": period, "value": value})

            series_list.append({
                "dimensions": dim_values,
                "observations": observations,
                "obs_count": len(observations),
            })

        # The same observations as one table, a row per (series, period) with the series'
        # dimensions as columns, for callers that want rows rather than nested series.
        rows = []
        for s in series_list:
            for o in s["observations"]:
                row = {"period": o["period"], "value": o["value"]}
                row.update({k: v for k, v in s["dimensions"].items() if k not in row})
                rows.append(row)
        return {series_name: series_list, "total_series": len(series_list), "data": rows}
    except Exception as e:
        return {"error": f"Parse error: {str(e)}", "raw_keys": list(data.keys()) if isinstance(data, dict) else []}


def get_exchange_rates(currency: str = "USD", freq: str = "D") -> Any:
    """Get ECB reference exchange rates.
    currency: e.g. USD, GBP, JPY, CHF, AUD, CAD, CNY.
    freq: D=daily, M=monthly, A=annual.
    """
    params = {"format": "jsondata", "detail": "dataonly", "lastNObservations": 365}
    key = f"EXR/{freq}.{currency.upper()}.EUR.SP00.A"
    data = _make_request(key, params=params)
    result = _parse_sdmx_json(data, "exchange_rates")
    result["currency"] = currency.upper()
    result["frequency"] = freq
    return result


def get_hicp_inflation(country: str = "U2", freq: str = "M") -> Any:
    """Get HICP inflation data.
    country: U2=Eurozone, DE, FR, IT, ES, NL, etc.
    freq: M=monthly (change on the same month a year earlier), A=annual (average rate of the year).
    """
    # Dataset HICP; its predecessor ICP stopped at December 2025. Annual figures are published as an
    # average rate of change (AVR), not as ANR.
    measure = {"M": "ANR", "A": "AVR"}.get(str(freq).upper())
    if measure is None:
        return {"error": f"Unknown frequency {freq!r}: use M (monthly) or A (annual)", "code": "bad_args"}
    params = {"format": "jsondata", "detail": "dataonly", "lastNObservations": 60}
    key = f"HICP/{str(freq).upper()}.{country.upper()}.N.000000.4D0.{measure}"
    data = _make_request(key, params=params)
    if isinstance(data, dict) and "error" in data and "404" in str(data["error"]):
        return {"error": f"The ECB has no HICP inflation series for {country.upper()!r}: use U2 for the euro "
                         f"area or the code of an EU country (DE, FR, IT, ES, ...)", "code": "bad_args"}
    result = _parse_sdmx_json(data, "inflation")
    result["country"] = country.upper()
    result["frequency"] = str(freq).upper()
    result["unit"] = "Annual rate of change, %" if measure == "ANR" else "Annual average rate of change, %"
    return result


EURO_AREA = {"U2", "EA", "EZ", "EUR", "EURO", "EUROAREA"}
YC_MATURITIES = {"3M", "6M", "1Y", "2Y", "3Y", "5Y", "7Y", "10Y", "15Y", "20Y", "30Y"}


def get_bond_yields(country: str = "DE", maturity: str = "10Y") -> Any:
    """Get government bond yields.
    country: an EU member (DE, FR, IT, ES, NL, AT, BE, PT, GR, FI, IE, ...) -> its 10-year
             benchmark yield (ECB IRS dataset, monthly; other maturities are not published per
             country), or U2 / EA -> the euro-area AAA government yield curve at `maturity`
             (ECB YC dataset, daily).
    maturity: 3M, 6M, 1Y, 2Y, 3Y, 5Y, 7Y, 10Y, 15Y, 20Y, 30Y.
    """
    c = country.upper()
    m = maturity.upper()
    if c in EURO_AREA:
        if m not in YC_MATURITIES:
            return {"error": f"Unknown maturity {maturity!r}: use one of {', '.join(sorted(YC_MATURITIES))}",
                    "code": "bad_args"}
        params = {"format": "jsondata", "detail": "dataonly", "lastNObservations": 260}
        data = _make_request(f"YC/B.U2.EUR.4F.G_N_A.SV_C_YM.SR_{m}", params=params)
        source = "ECB YC: euro-area AAA government bond yield curve (spot rate)"
    else:
        if m != "10Y":
            return {"error": f"Per-country yields are published for the 10-year maturity only; use "
                             f"maturity 10Y for {c}, or country U2 for the euro-area curve at {maturity}",
                    "code": "bad_args"}
        params = {"format": "jsondata", "detail": "dataonly", "lastNObservations": 120}
        data = _make_request(f"IRS/M.{c}.L.L40.CI.0000.EUR.N.Z", params=params)
        source = "ECB IRS: long-term (10-year) government bond yield, monthly"
    if isinstance(data, dict) and "error" in data and "404" in str(data["error"]):
        return {"error": f"No ECB bond-yield series for country {c!r}: use an EU member code (DE, FR, IT, "
                         f"...) or U2 for the euro area", "code": "bad_args"}
    result = _parse_sdmx_json(data, "bond_yields")
    if isinstance(result, dict) and "error" not in result:
        result["country"] = c
        result["maturity"] = m
        result["source"] = source
    return result


def get_money_supply(aggregate: str = "M3") -> Any:
    """Get ECB money supply aggregates.
    aggregate: M1, M2, M3.
    """
    # BSI item codes: M10 = M1, M20 = M2, M30 = M3. The key used to be hard-coded to M20, so the
    # "M3" series was really M2 (verified against the ECB series TITLE attribute).
    item = {"M1": "M10", "M2": "M20", "M3": "M30"}.get(str(aggregate).upper())
    if item is None:
        return {"error": f"Unknown aggregate {aggregate!r}: use M1, M2 or M3"}
    params = {"format": "jsondata", "detail": "dataonly", "lastNObservations": 120}
    key = f"BSI/M.U2.Y.V.{item}.X.1.U2.2300.Z01.E"
    data = _make_request(key, params=params)
    result = _parse_sdmx_json(data, "money_supply")
    if isinstance(result, dict):
        result["aggregate"] = str(aggregate).upper()
        # Outstanding stocks, EUR millions, working-day and seasonally adjusted (ECB BSI attributes).
        result["unit"] = "EUR millions"
        result["seasonal_adjustment"] = "Working-day and seasonally adjusted"
    return result


def get_interest_rates(rate_type: str = "MRO") -> Any:
    """Get ECB key interest rates.
    rate_type: MRO (main refinancing), DFR (deposit facility), MLF (marginal lending).
    One observation per change: a rate stays in force until the next date.
    """
    # Frequency B is the only one these series exist at (F answers 404).
    rate_map = {
        "MRO": "B.U2.EUR.4F.KR.MRR_FR.LEV",
        "DFR": "B.U2.EUR.4F.KR.DFR.LEV",
        "MLF": "B.U2.EUR.4F.KR.MLFR.LEV",
    }
    series_key = rate_map.get(rate_type.upper())
    if series_key is None:
        return {"error": f"Unknown rate {rate_type!r}: use MRO, DFR or MLF", "code": "bad_args"}
    params = {"format": "jsondata", "detail": "dataonly", "lastNObservations": 200}
    key = f"FM/{series_key}"
    data = _make_request(key, params=params)
    result = _parse_sdmx_json(data, "interest_rates")
    result["rate_type"] = rate_type.upper()
    result["unit"] = "% per annum"
    return result


def get_datasets() -> Any:
    """Get list of available ECB data flow/dataset IDs."""
    url = f"{META_URL}/dataflow/ECB"
    # The structure endpoints only speak SDMX-ML (asking for JSON gets HTTP 406).
    headers = {"Accept": "application/vnd.sdmx.structure+xml;version=2.1"}
    try:
        import xml.etree.ElementTree as ET

        response = session.get(url, headers=headers, timeout=30)
        response.raise_for_status()
        root = ET.fromstring(response.content)
        datasets = []
        for el in root.iter():
            if el.tag.endswith("}Dataflow") and el.get("id"):
                name = ""
                for child in el:
                    if child.tag.endswith("}Name") and (child.get("{http://www.w3.org/XML/1998/namespace}lang")
                                                        in (None, "en")):
                        name = (child.text or "").strip()
                        break
                datasets.append({"id": el.get("id"), "name": name})
        return {"datasets": datasets, "total_count": len(datasets)}
    except requests.exceptions.RequestException as e:
        return {"error": f"Request failed: {str(e)}"}
    except ET.ParseError as e:
        return {"error": f"The ECB answered with something that is not SDMX-ML: {e}"}


def main(args=None):
    if args is None:
        args = sys.argv[1:]
    if not args:
        print(json.dumps({"error": "No command provided. Available: exchange_rates, inflation, bond_yields, money_supply, interest_rates, datasets"}))
        return

    command = args[0]

    if command == "exchange_rates":
        currency = args[1] if len(args) > 1 else "USD"
        freq = args[2] if len(args) > 2 else "D"
        result = get_exchange_rates(currency, freq)
    elif command == "inflation":
        country = args[1] if len(args) > 1 else "U2"
        freq = args[2] if len(args) > 2 else "M"
        result = get_hicp_inflation(country, freq)
    elif command == "bond_yields":
        country = args[1] if len(args) > 1 else "DE"
        maturity = args[2] if len(args) > 2 else "10Y"
        result = get_bond_yields(country, maturity)
    elif command == "money_supply":
        aggregate = args[1] if len(args) > 1 else "M3"
        result = get_money_supply(aggregate)
    elif command == "interest_rates":
        rate_type = args[1] if len(args) > 1 else "MRO"
        result = get_interest_rates(rate_type)
    elif command == "datasets":
        result = get_datasets()
    else:
        result = {"error": f"Unknown command: {command}. Available: exchange_rates, inflation, bond_yields, money_supply, interest_rates, datasets"}

    print(json.dumps(result))


if __name__ == "__main__":
    main()
