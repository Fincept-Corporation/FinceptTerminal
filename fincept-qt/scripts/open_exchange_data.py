"""
Open Exchange Rates Data Fetcher
Open Exchange Rates free tier: 170+ currency rates, historical rates,
time-series, and OHLC data.

Commands (without dates: yesterday, or the last 30 days):
  latest [base=USD] [symbols]
  historical [date] [base=USD] [symbols]
  series [start] [end] [base=USD] [symbols]
  ohlc [start_time] [period=1m] [base=USD] [symbols]
  convert [from_currency=USD] [to_currency=EUR] [amount=1]
  currencies
"""
import sys
import json
import os
import requests
from typing import Dict, Any, Optional, List

import fincept_connector as fc

API_KEY = os.environ.get('OPENEXCHANGERATES_API_KEY', '')
BASE_URL = "https://openexchangerates.org/api"

SERVICE = "Open Exchange Rates"
KEY_ENV = "OPENEXCHANGERATES_API_KEY"

session = fc.http_session()


def _make_request(endpoint: str, params: Dict = None) -> Any:
    if not API_KEY:
        return fc.missing_key(SERVICE, "https://openexchangerates.org/signup/free", KEY_ENV)
    url = f"{BASE_URL}/{endpoint}" if not endpoint.startswith('http') else endpoint
    if params is None:
        params = {}
    params["app_id"] = API_KEY
    try:
        response = session.get(url, params=params, timeout=30)
        response.raise_for_status()
        return response.json()
    except requests.exceptions.RequestException as e:
        return {"error": fc.request_error(SERVICE, e, KEY_ENV, API_KEY)}
    except ValueError:
        return {"error": f"{SERVICE} returned a response that is not JSON"}


def get_latest(base: str = "USD", symbols: str = None) -> Any:
    params = {}
    if base and base != "USD":
        params["base"] = base.upper()
    if symbols:
        params["symbols"] = symbols.upper()
    return _make_request("latest.json", params)


def get_historical(date: str, base: str = "USD", symbols: str = None) -> Any:
    params = {}
    if base and base != "USD":
        params["base"] = base.upper()
    if symbols:
        params["symbols"] = symbols.upper()
    return _make_request(f"historical/{date}.json", params)


def get_currencies() -> Any:
    return _make_request("currencies.json")


def get_time_series(start: str, end: str, base: str = "USD", symbols: str = None) -> Any:
    params = {"start": start, "end": end}
    if base and base != "USD":
        params["base"] = base.upper()
    if symbols:
        params["symbols"] = symbols.upper()
    return _make_request("time-series.json", params)


def get_ohlc(start_time: str, period: str = "1m", base: str = "USD", symbols: str = None) -> Any:
    params = {"start_time": start_time, "period": period}
    if base and base != "USD":
        params["base"] = base.upper()
    if symbols:
        params["symbols"] = symbols.upper()
    return _make_request("ohlc.json", params)


def convert(from_currency: str, to_currency: str, amount: str = "1") -> Any:
    params = {"from": from_currency.upper(), "to": to_currency.upper(), "amount": amount}
    return _make_request("convert.json", params)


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

    if command == "latest":
        base = args[1] if len(args) > 1 else "USD"
        symbols = args[2] if len(args) > 2 else None
        result = get_latest(base, symbols)
    elif command == "historical":
        date = _arg(args, 1, fc.ago(days=1))
        base = _arg(args, 2, "USD")
        symbols = _arg(args, 3)
        result = get_historical(date, base, symbols)
    elif command == "currencies":
        result = get_currencies()
    elif command == "series":
        start = _arg(args, 1, fc.ago(days=30))
        end = _arg(args, 2, fc.ago())
        base = _arg(args, 3, "USD")
        symbols = _arg(args, 4)
        result = get_time_series(start, end, base, symbols)
    elif command == "ohlc":
        start_time = _arg(args, 1, fc.ago(days=1) + "T00:00:00Z")
        period = _arg(args, 2, "1m")
        base = _arg(args, 3, "USD")
        symbols = _arg(args, 4)
        result = get_ohlc(start_time, period, base, symbols)
    elif command == "convert":
        from_currency = args[1] if len(args) > 1 else "USD"
        to_currency = args[2] if len(args) > 2 else "EUR"
        amount = args[3] if len(args) > 3 else "1"
        result = convert(from_currency, to_currency, amount)

    print(json.dumps(result))


if __name__ == "__main__":
    main()
