"""
US Treasury FiscalData API Fetcher
US Treasury fiscal data: debt to the penny, interest rates, exchange rates,
and account statements via the FiscalData Treasury API.
"""
import sys
import json
import os
import requests
from typing import Dict, Any, Optional, List

import fincept_connector as fc

API_KEY = os.environ.get('TREASURY_API_KEY', '')
BASE_URL = "https://api.fiscaldata.treasury.gov/services/api/fiscal_service"

session = requests.Session()
adapter = requests.adapters.HTTPAdapter(pool_connections=10, pool_maxsize=10, max_retries=3)
session.mount('https://', adapter)
session.mount('http://', adapter)


def _make_request(endpoint: str, params: Dict = None) -> Any:
    url = f"{BASE_URL}/{endpoint}" if not endpoint.startswith('http') else endpoint
    if params is None:
        params = {}
    params["format"] = "json"
    try:
        response = session.get(url, params=params, timeout=30)
        response.raise_for_status()
        body = response.json()
        # FiscalData sends every value as text and nulls as "null": numbers and null at the source.
        if isinstance(body, dict) and isinstance(body.get("data"), list):
            for r in body["data"]:
                if isinstance(r, dict):
                    for k, v in r.items():
                        if v == "null":
                            r[k] = None
            fc.numeric_columns(body["data"])
        return body
    except requests.exceptions.HTTPError as e:
        return {"error": f"HTTP {e.response.status_code}: {str(e)}"}
    except requests.exceptions.RequestException as e:
        return {"error": f"Request failed: {str(e)}"}
    except (json.JSONDecodeError, ValueError) as e:
        return {"error": f"JSON decode error: {str(e)}"}


MAX_PAGE_SIZE = 10000  # the most rows FiscalData puts on one page


def _get_dataset(endpoint: str, params: Dict, start_date: str = None, end_date: str = None, condition: str = None) -> Any:
    """
    Rows of a dataset, newest first: the latest ones, or the whole period when a date is given.

    FiscalData reads conditions from `filter` only and ignores any other parameter name without an error.
    """
    filters = [condition] if condition else []
    if start_date:
        filters.append(f"record_date:gte:{start_date}")
    if end_date:
        filters.append(f"record_date:lte:{end_date}")
    if filters:
        params["filter"] = ",".join(filters)
    params["sort"] = "-record_date"
    if start_date or end_date:
        params["page[size]"] = str(MAX_PAGE_SIZE)
    body = _make_request(endpoint, params)
    if start_date or end_date:
        for page in range(2, ((body.get("meta") or {}).get("total-pages") or 1) + 1):
            more = _make_request(endpoint, {**params, "page[number]": str(page)})
            if "error" in more:
                return more
            body["data"].extend(more.get("data") or [])
            body["meta"]["count"] = len(body["data"])
    if body.get("data") == []:
        return {"error": "No data for these inputs", "code": "no_data"}
    return body


def get_debt_to_penny(start_date: str = None, end_date: str = None) -> Any:
    params = {"fields": "record_date,tot_pub_debt_out_amt,intragov_hold_amt,debt_held_public_amt", "page[size]": "365"}
    return _get_dataset("v2/accounting/od/debt_to_penny", params, start_date, end_date)


def get_interest_rates(security_type: str = "Treasury Bills", start_date: str = None, end_date: str = None) -> Any:
    params = {"fields": "record_date,security_desc,avg_interest_rate_amt,src_line_nbr", "page[size]": "500"}
    return _get_dataset("v2/accounting/od/avg_interest_rates", params, start_date, end_date,
                        f"security_desc:eq:{security_type}")


def get_exchange_rates(country_currency: str = None, start_date: str = None, end_date: str = None) -> Any:
    params = {"fields": "record_date,country,currency,exchange_rate,effective_date", "page[size]": "500"}
    return _get_dataset("v1/accounting/od/rates_of_exchange", params, start_date, end_date,
                        f"country_currency_desc:eq:{country_currency}" if country_currency else None)


def get_avg_interest_rates(start_date: str = None, end_date: str = None) -> Any:
    params = {"fields": "record_date,security_desc,avg_interest_rate_amt", "page[size]": "500"}
    return _get_dataset("v2/accounting/od/avg_interest_rates", params, start_date, end_date)


def get_record_debt(start_date: str = None, end_date: str = None) -> Any:
    """Records of Treasury auctions by security: lowest and highest rate, largest offering, highest bid-to-cover."""
    return _get_dataset("v2/accounting/od/record_setting_auction", {"page[size]": "500"}, start_date, end_date)


def main(args=None):
    if args is None:
        args = sys.argv[1:]
    if not args:
        print(json.dumps({"error": "No command provided"}))
        return
    command = args[0]
    result = {"error": f"Unknown command: {command}"}

    if command == "debt":
        start_date = args[1] if len(args) > 1 else None
        end_date = args[2] if len(args) > 2 else None
        result = get_debt_to_penny(start_date, end_date)
    elif command == "interest_rates":
        security_type = args[1] if len(args) > 1 else "Treasury Bills"
        start_date = args[2] if len(args) > 2 else None
        end_date = args[3] if len(args) > 3 else None
        result = get_interest_rates(security_type, start_date, end_date)
    elif command == "exchange_rates":
        country_currency = args[1] if len(args) > 1 else None
        start_date = args[2] if len(args) > 2 else None
        end_date = args[3] if len(args) > 3 else None
        result = get_exchange_rates(country_currency, start_date, end_date)
    elif command == "avg_rates":
        start_date = args[1] if len(args) > 1 else None
        end_date = args[2] if len(args) > 2 else None
        result = get_avg_interest_rates(start_date, end_date)
    elif command == "record_debt":
        start_date = args[1] if len(args) > 1 else None
        end_date = args[2] if len(args) > 2 else None
        result = get_record_debt(start_date, end_date)

    print(json.dumps(result))


if __name__ == "__main__":
    main()
