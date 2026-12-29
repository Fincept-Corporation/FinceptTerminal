"""
FRED Extended Economic Data Fetcher
Broader macro coverage from FRED — yield curves, money supply, credit conditions,
financial stress, consumer sentiment, PCE inflation, and more.
"""
import sys
import json
import os
from typing import Dict, Any

import fincept_connector as fc
import fred_data

API_KEY = os.environ.get('FRED_API_KEY', '')

YIELD_CURVE_SERIES = {
    "1m": "DGS1MO",
    "3m": "DGS3MO",
    "6m": "DGS6MO",
    "1y": "DGS1",
    "2y": "DGS2",
    "3y": "DGS3",
    "5y": "DGS5",
    "7y": "DGS7",
    "10y": "DGS10",
    "20y": "DGS20",
    "30y": "DGS30",
    "10y_2y_spread": "T10Y2Y",
    "10y_3m_spread": "T10Y3M",
}

MONEY_SUPPLY_SERIES = {
    "m1": "M1SL",
    "m2": "M2SL",
    "m1_velocity": "M1V",
    "m2_velocity": "M2V",
    "monetary_base": "BOGMBASE",
    "reserves": "TOTRESNS",
}

CREDIT_CONDITION_SERIES = {
    "commercial_credit": "TOTCI",  # commercial and industrial loans; DPSACBW027SBOG is bank deposits
    "consumer_credit": "TOTALSL",
    "mortgage_rate_30y": "MORTGAGE30US",
    "mortgage_rate_15y": "MORTGAGE15US",
    "prime_rate": "DPRIME",
    "fed_funds_rate": "FEDFUNDS",
    "sofr": "SOFR",
    # libor_3m (USD3MTD156N) removed: USD LIBOR ended in 2023 and FRED no longer serves it.
    "bank_credit": "TOTBKCR",
    "charge_off_rate": "CORCCACBS",
    "delinquency_rate": "DRCCLACBS",
}

# TEDRATE (discontinued 2022) and MOVEINDEX (not a FRED series) returned no data and were dropped
# silently by the panel.
FINANCIAL_STRESS_SERIES = {
    "stlfsi": "STLFSI4",
    "kansas_city_fsi": "KCFSI",
    "vix": "VIXCLS",
    "nfci": "NFCI",
    "anfci": "ANFCI",
}

# FRED has no Conference Board index. The OECD's confidence figure for the US is another measure.
CONSUMER_SENTIMENT_SERIES = {
    "umich_sentiment": "UMCSENT",
    "oecd_consumer_confidence": "USACSCICP02STSAM",
}

# Keys say what each series is: PCEPI / PCEPILFE are price-index LEVELS (2017=100), not
# year-over-year rates, and CPILFESL is core CPI, not core PCE. "pce" is spending in dollars; the
# four parts at the end are price indices like PCEPI.
PCE_SERIES = {
    "pce": "PCE",
    "pce_price_index": "PCEPI",
    "core_pce_price_index": "PCEPILFE",
    "core_cpi_index": "CPILFESL",
    "pce_services": "DSERRG3M086SBEA",
    "pce_goods": "DGDSRG3M086SBEA",
    "pce_energy": "DNRGRG3M086SBEA",
    "pce_food": "DFXARG3M086SBEA",
}


def _get_series_observations(series_id: str, start_date: str = "", end_date: str = "") -> Dict:
    """One series with its title, units and frequency; missing values are left out."""
    params = {"series_id": series_id}
    if start_date:
        params["observation_start"] = start_date
    if end_date:
        params["observation_end"] = end_date
    data = fred_data.make_fred_request("series/observations", params)
    if "error" in data:
        return data
    # The observations say "units": "lin" (no transformation), not what the numbers are.
    info = (fred_data.make_fred_request("series", {"series_id": series_id}).get("seriess") or [{}])[0]
    obs = [{"date": o["date"], "value": float(o["value"])} for o in data.get("observations", []) if o["value"] != "."]
    return {
        "series_id": series_id,
        "title": info.get("title", ""),
        "count": len(obs),
        "start": data.get("observation_start", ""),
        "end": data.get("observation_end", ""),
        "units": info.get("units", ""),
        "frequency": info.get("frequency", ""),
        "seasonal_adjustment": info.get("seasonal_adjustment", ""),
        "observations": obs,
    }


def _get_group(table: Dict[str, str], start_date: str = "", end_date: str = "") -> Dict[str, Any]:
    """{name: series} for every entry of `table`."""
    return fc.parallel_map(lambda series_id: _get_series_observations(series_id, start_date, end_date), table, 5)


def _all_failed(group: Dict[str, Any]) -> bool:
    """No series came: the answer is then the failure itself, not a table without rows."""
    return all("error" in v for v in group.values())


def get_yield_curve(start_date: str = "", end_date: str = "") -> Dict:
    if not API_KEY:
        return {"error": "FRED_API_KEY is not set: save it in Settings > Credentials", "error_code": "MISSING_API_KEY"}
    series = _get_group(YIELD_CURVE_SERIES, start_date, end_date)
    if _all_failed(series):
        return next(iter(series.values()))
    result = {"yield_curve": {k: v for k, v in series.items() if "spread" not in k},
              "spreads": {k: v for k, v in series.items() if "spread" in k},
              "start_date": start_date, "end_date": end_date}
    result["available_tenors"] = list(YIELD_CURVE_SERIES.keys())
    return result


def get_money_supply(measure: str = "m2", start_date: str = "", end_date: str = "") -> Dict:
    if not API_KEY:
        return {"error": "FRED_API_KEY is not set: save it in Settings > Credentials", "error_code": "MISSING_API_KEY"}
    if measure == "all":
        result = {"money_supply": {}}
        result["money_supply"] = _get_group(MONEY_SUPPLY_SERIES, start_date, end_date)
        if _all_failed(result["money_supply"]):
            return next(iter(result["money_supply"].values()))
        result["available_measures"] = list(MONEY_SUPPLY_SERIES.keys())
        return result
    series_id = MONEY_SUPPLY_SERIES.get(measure, measure)
    data = _get_series_observations(series_id, start_date, end_date)
    data["measure"] = measure
    data["available_measures"] = list(MONEY_SUPPLY_SERIES.keys())
    return data


def get_credit_conditions(series_id: str = "fed_funds_rate", start_date: str = "", end_date: str = "") -> Dict:
    if not API_KEY:
        return {"error": "FRED_API_KEY is not set: save it in Settings > Credentials", "error_code": "MISSING_API_KEY"}
    resolved_id = CREDIT_CONDITION_SERIES.get(series_id, series_id)
    data = _get_series_observations(resolved_id, start_date, end_date)
    data["requested_series"] = series_id
    data["available_series"] = list(CREDIT_CONDITION_SERIES.keys())
    return data


def get_financial_stress_index(start_date: str = "", end_date: str = "") -> Dict:
    if not API_KEY:
        return {"error": "FRED_API_KEY is not set: save it in Settings > Credentials", "error_code": "MISSING_API_KEY"}
    result = {"stress_indices": {}, "start_date": start_date, "end_date": end_date}
    result["stress_indices"] = _get_group(FINANCIAL_STRESS_SERIES, start_date, end_date)
    if _all_failed(result["stress_indices"]):
        return next(iter(result["stress_indices"].values()))
    result["available_indices"] = list(FINANCIAL_STRESS_SERIES.keys())
    return result


def get_consumer_sentiment(start_date: str = "", end_date: str = "") -> Dict:
    if not API_KEY:
        return {"error": "FRED_API_KEY is not set: save it in Settings > Credentials", "error_code": "MISSING_API_KEY"}
    result = {"sentiment": {}, "start_date": start_date, "end_date": end_date}
    result["sentiment"] = _get_group(CONSUMER_SENTIMENT_SERIES, start_date, end_date)
    if _all_failed(result["sentiment"]):
        return next(iter(result["sentiment"].values()))
    result["available_series"] = list(CONSUMER_SENTIMENT_SERIES.keys())
    return result


def get_pce_inflation(start_date: str = "", end_date: str = "") -> Dict:
    if not API_KEY:
        return {"error": "FRED_API_KEY is not set: save it in Settings > Credentials", "error_code": "MISSING_API_KEY"}
    result = {"pce": {}, "start_date": start_date, "end_date": end_date}
    result["pce"] = _get_group(PCE_SERIES, start_date, end_date)
    if _all_failed(result["pce"]):
        return next(iter(result["pce"].values()))
    result["available_series"] = list(PCE_SERIES.keys())
    return result


def main(args=None):
    if args is None:
        args = sys.argv[1:]
    if not args:
        print(json.dumps({"error": "No command provided"}))
        return
    command = args[0]
    result = {"error": f"Unknown command: {command}"}
    if command == "yield_curve":
        start_date = args[1] if len(args) > 1 else ""
        end_date = args[2] if len(args) > 2 else ""
        result = get_yield_curve(start_date, end_date)
    elif command == "money_supply":
        measure = args[1] if len(args) > 1 else "m2"
        start_date = args[2] if len(args) > 2 else ""
        end_date = args[3] if len(args) > 3 else ""
        result = get_money_supply(measure, start_date, end_date)
    elif command == "credit":
        series_id = args[1] if len(args) > 1 else "fed_funds_rate"
        start_date = args[2] if len(args) > 2 else ""
        end_date = args[3] if len(args) > 3 else ""
        result = get_credit_conditions(series_id, start_date, end_date)
    elif command == "stress":
        start_date = args[1] if len(args) > 1 else ""
        end_date = args[2] if len(args) > 2 else ""
        result = get_financial_stress_index(start_date, end_date)
    elif command == "sentiment":
        start_date = args[1] if len(args) > 1 else ""
        end_date = args[2] if len(args) > 2 else ""
        result = get_consumer_sentiment(start_date, end_date)
    elif command == "pce":
        start_date = args[1] if len(args) > 1 else ""
        end_date = args[2] if len(args) > 2 else ""
        result = get_pce_inflation(start_date, end_date)
    print(json.dumps(result))


if __name__ == "__main__":
    main()
