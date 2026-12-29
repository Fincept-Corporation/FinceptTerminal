"""
OECD Data Fetcher
Modular, fault-tolerant wrapper for OECD economic data using SDMX RESTful API
Sources: OECD SDMX API (https://sdmx.oecd.org/public/rest/)
Supports both SDMX API v1 and v2 endpoints with automatic fallback

API Documentation:
- Base URLs: https://sdmx.oecd.org/public/rest/ (v1) and https://sdmx.oecd.org/public/rest/v2/ (v2)
- Authentication: No API key required (public data)
- Rate limits: Standard web rate limiting applies
- Formats: Supports SDMX-JSON, SDMX-ML (XML), and SDMX-CSV formats

Each endpoint works independently with isolated error handling and automatic v1/v2 fallback.
Updated to use proper SDMX dataflow structure based on OECD API documentation.
"""

import sys
import json
import requests
import ssl
import urllib3
import pandas as pd
import numpy as np
from datetime import datetime, date, timedelta
from typing import Dict, Any, Optional, List, Union
from io import StringIO
from pathlib import Path
import os
import re
from defusedxml.ElementTree import fromstring

# OECD API Constants
BASE_URL = "https://sdmx.oecd.org/public/rest/"
SDMX_V1_BASE = "https://sdmx.oecd.org/public/rest/"
SDMX_V2_BASE = "https://sdmx.oecd.org/public/rest/v2/"

# Country mappings based on OpenBB constants
COUNTRY_TO_CODE_GDP = {
    "oecd": "OECD",
    "oecd_26": "OECD26",
    "oecd_europe": "OECDE",
    "g7": "G7",
    "g20": "G20",
    "euro_area": "EA20",
    "european_union_27": "EU27_2020",
    "european_union_15": "EU15",
    "nafta": "USMCA",
    "argentina": "ARG",
    "australia": "AUS",
    "austria": "AUT",
    "belgium": "BEL",
    "bulgaria": "BGR",
    "brazil": "BRA",
    "canada": "CAN",
    "chile": "CHL",
    "colombia": "COL",
    "costa_rica": "CRI",
    "croatia": "HRV",
    "czech_republic": "CZE",
    "denmark": "DNK",
    "estonia": "EST",
    "finland": "FIN",
    "france": "FRA",
    "germany": "DEU",
    "greece": "GRC",
    "hungary": "HUN",
    "iceland": "ISL",
    "india": "IND",
    "indonesia": "IDN",
    "ireland": "IRL",
    "israel": "ISR",
    "italy": "ITA",
    "japan": "JPN",
    "korea": "KOR",
    "latvia": "LVA",
    "lithuania": "LTU",
    "luxembourg": "LUX",
    "mexico": "MEX",
    "netherlands": "NLD",
    "new_zealand": "NZL",
    "norway": "NOR",
    "poland": "POL",
    "portugal": "PRT",
    "romania": "ROU",
    "russia": "RUS",
    "saudi_arabia": "SAU",
    "slovak_republic": "SVK",
    "slovenia": "SVN",
    "south_africa": "ZAF",
    "spain": "ESP",
    "sweden": "SWE",
    "switzerland": "CHE",
    "turkey": "TUR",
    "united_kingdom": "GBR",
    "united_states": "USA",
}

CODE_TO_COUNTRY_GDP = {v: k for k, v in COUNTRY_TO_CODE_GDP.items()}

# The country when none is named: the user's own where the OECD has it (the terminal passes it on).
DEFAULT_COUNTRY = CODE_TO_COUNTRY_GDP.get(os.environ.get("FINCEPT_HOME_ISO3", ""), "united_states")

COUNTRY_TO_CODE_CPI = {
    "G20": "G20",
    "G7": "G7",
    "argentina": "ARG",
    "australia": "AUS",
    "austria": "AUT",
    "belgium": "BEL",
    "brazil": "BRA",
    "canada": "CAN",
    "chile": "CHL",
    "china": "CHN",
    "colombia": "COL",
    "costa_rica": "CRI",
    "czech_republic": "CZE",
    "denmark": "DNK",
    "estonia": "EST",
    "euro_area_20": "EA20",
    "europe": "OECDE",
    "european_union_27": "EU27_2020",
    "finland": "FIN",
    "france": "FRA",
    "germany": "DEU",
    "greece": "GRC",
    "hungary": "HUN",
    "iceland": "ISL",
    "india": "IND",
    "indonesia": "IDN",
    "ireland": "IRL",
    "israel": "ISR",
    "italy": "ITA",
    "japan": "JPN",
    "korea": "KOR",
    "latvia": "LVA",
    "lithuania": "LTU",
    "luxembourg": "LUX",
    "mexico": "MEX",
    "netherlands": "NLD",
    "new_zealand": "NZL",
    "norway": "NOR",
    "oecd_total": "OECD",
    "poland": "POL",
    "portugal": "PRT",
    "russia": "RUS",
    "saudi_arabia": "SAU",
    "slovak_republic": "SVK",
    "slovenia": "SVN",
    "south_africa": "ZAF",
    "spain": "ESP",
    "sweden": "SWE",
    "switzerland": "CHE",
    "turkey": "TUR",
    "united_kingdom": "GBR",
    "united_states": "USA",
}

CODE_TO_COUNTRY_CPI = {v: k for k, v in COUNTRY_TO_CODE_CPI.items()}

# Expenditure categories for CPI
EXPENDITURE_DICT = {
    "total": "_T",
    "food_non_alcoholic_beverages": "CP01",
    "alcoholic_beverages_tobacco_narcotics": "CP02",
    "clothing_footwear": "CP03",
    "housing_water_electricity_gas": "CP04",
    "furniture_household_equipment": "CP05",
    "health": "CP06",
    "transport": "CP07",
    "communication": "CP08",
    "recreation_culture": "CP09",
    "education": "CP10",
    "restaurants_hotels": "CP11",
    "miscellaneous_goods_services": "CP12",
    "energy": "CP045_0722",
    "goods": "GD",
    "housing": "CP041T043",
    "housing_excluding_rentals": "CP041T043X042",
    "all_non_food_non_energy": "_TXCP01_NRG",
    "services_less_housing": "SERVXCP041_042_0432",
    "services_less_house_excl_rentals": "SERVXCP041_0432",
    "services": "SERV",
    "overall_excl_energy_food_alcohol_tobacco": "_TXNRG_01_02",
    "residuals": "CPRES",
    "fuels_lubricants_personal": "CP0722",
    "actual_rentals": "CP041",
    "imputed_rentals": "CP042",
    "maintenance_repair_dwelling": "CP043",
    "water_supply_other_services": "CP044",
    "electricity_gas_other_fuels": "CP045",
}

class OECDError:
    """Error handling wrapper for OECD API responses"""
    def __init__(self, endpoint: str, error: str, status_code: Optional[int] = None):
        self.endpoint = endpoint
        self.error = error
        self.status_code = status_code
        self.timestamp = int(datetime.now().timestamp())

    def to_dict(self) -> Dict[str, Any]:
        return {
            "success": False,
            "error": self.error,
            "endpoint": self.endpoint,
            "status_code": self.status_code,
            "timestamp": self.timestamp
        }

class OECDWrapper:
    """Modular OECD API wrapper with fault tolerance"""

    def __init__(self, cache_dir: Optional[str] = None):
        if not cache_dir:
            # The edition's cache folder (fincept_paths), never a fixed folder in the home directory.
            import fincept_paths
            cache_dir = str(fincept_paths.cache_dir("oecd"))
        self.cache_dir = cache_dir
        Path(self.cache_dir).mkdir(parents=True, exist_ok=True)
        self.session = self._get_legacy_session()

    def _get_legacy_session(self):
        """Create a custom session for OECD compatibility"""
        ctx = ssl.create_default_context(ssl.Purpose.SERVER_AUTH)
        ctx.options |= 0x4  # OP_LEGACY_SERVER_CONNECT
        session = requests.Session()
        session.mount("https://", self.CustomHttpAdapter(ctx))
        return session

    class CustomHttpAdapter(requests.adapters.HTTPAdapter):
        """Transport adapter that allows us to use custom ssl_context."""
        def __init__(self, ssl_context=None, **kwargs):
            self.ssl_context = ssl_context
            super().__init__(**kwargs)

        def init_poolmanager(self, connections, maxsize, block=False):
            self.poolmanager = urllib3.poolmanager.PoolManager(
                num_pools=connections,
                maxsize=maxsize,
                block=block,
                ssl_context=self.ssl_context,
            )

    def _make_request(self, url: str, method: str = 'GET', params: Optional[Dict] = None,
                     format_type: str = 'csv', api_version: str = 'v1') -> Dict[str, Any]:
        """Make HTTP request with comprehensive error handling"""
        try:
            # Set proper SDMX Accept headers
            headers = {
                'Accept-Language': 'en',
                'Accept-Encoding': 'gzip, deflate'
            }

            if format_type == 'json':
                if api_version == 'v2':
                    headers['Accept'] = 'application/vnd.sdmx.data+json; charset=utf-8; version=2'
                else:
                    headers['Accept'] = 'application/vnd.sdmx.data+json; charset=utf-8; version=1.0'
            elif format_type == 'xml':
                headers['Accept'] = 'application/vnd.sdmx.structurespecificdata+xml; charset=utf-8; version=2.1'
            elif format_type == 'csv':
                headers['Accept'] = 'application/vnd.sdmx.data+csv; charset=utf-8'
            else:
                # Default to CSV with format parameter
                headers['Accept'] = 'application/vnd.sdmx.data+csv; charset=utf-8'
                if params is None:
                    params = {}
                params['format'] = 'csvfile'

            response = self.session.request(method=method, url=url, params=params, headers=headers, timeout=30)
            response.raise_for_status()

            # Check if response is XML, JSON or CSV
            content_type = response.headers.get('content-type', '').lower()

            if 'json' in content_type or format_type == 'json':
                try:
                    return {"success": True, "data": response.text, "format": "json"}
                except Exception as e:
                    return {"error": f"JSON parsing error: {str(e)}", "json_error": True}
            elif 'xml' in content_type or format_type == 'xml':
                try:
                    return {"success": True, "data": response.text, "format": "xml"}
                except Exception as e:
                    return {"error": f"XML parsing error: {str(e)}", "xml_error": True}
            else:
                try:
                    return {"success": True, "data": response.text, "format": "csv"}
                except Exception as e:
                    return {"error": f"Response parsing error: {str(e)}", "response_error": True}

        except requests.exceptions.Timeout:
            return {"error": "Request timeout", "timeout": True, "status_code": None}
        except requests.exceptions.ConnectionError:
            return {"error": "Connection error", "connection_error": True, "status_code": None}
        except requests.exceptions.HTTPError as e:
            response = locals().get('response')
            if response is None:
                return {"error": f"HTTP error: {e}", "http_error": True, "status_code": None}
            if response.status_code == 404:
                return {"error": "Data not found", "not_found": True, "status_code": response.status_code}
            elif response.status_code == 429:
                return {"error": "Rate limit exceeded", "rate_limit_error": True, "status_code": response.status_code}
            else:
                return {"error": f"HTTP error: {e}", "http_error": True, "status_code": response.status_code}
        except requests.exceptions.RequestException as e:
            return {"error": f"Request error: {e}", "request_error": True, "status_code": None}
        except Exception as e:
            return {"error": f"Unexpected error: {e}", "general_error": True, "status_code": None}

    def _parse_xml_to_dataframe(self, xml_string: str) -> pd.DataFrame:
        """Parse the OECD XML and return a dataframe."""
        try:
            root = fromstring(xml_string)

            namespaces = {
                "message": "http://www.sdmx.org/resources/sdmxml/schemas/v2_1/message",
                "generic": "http://www.sdmx.org/resources/sdmxml/schemas/v2_1/data/generic",
            }

            data = []

            for series in root.findall(".//generic:Series", namespaces=namespaces):
                series_data = {}
                for value in series.findall(".//generic:Value", namespaces=namespaces):
                    series_data[value.get("id")] = value.get("value")
                for obs in series.findall("./generic:Obs", namespaces=namespaces):
                    obs_data = series_data.copy()
                    obs_data["TIME_PERIOD"] = obs.find("./generic:ObsDimension", namespaces=namespaces).get("value")
                    obs_data["VALUE"] = obs.find("./generic:ObsValue", namespaces=namespaces).get("value")
                    data.append(obs_data)

            return pd.DataFrame(data)

        except Exception as e:
            raise ValueError(f"Failed to parse XML: {str(e)}")

    def _oecd_date_to_python_date(self, input_date: Union[str, int]) -> date:
        """Date formatter helper."""
        input_date = str(input_date)
        if "Q" in input_date:
            return pd.to_datetime(input_date).to_period("Q").start_time.date()
        if len(input_date) == 4:
            return date(int(input_date), 1, 1)
        if len(input_date) == 7:
            return pd.to_datetime(input_date).to_period("M").start_time.date()
        raise ValueError("Date not in expected format")

    def _country_string(self, countries: str, country_mapping: Dict[str, str]) -> str:
        """Convert list of countries to OECD codes"""
        if countries == "all":
            return ""
        country_list = countries.split(",")
        return "+".join([country_mapping.get(country.lower(), country) for country in country_list])

    # ===== GDP REAL ENDPOINT =====

    def get_gdp_real(self, countries: str = "united_states",
                     frequency: str = "quarter",
                     start_date: Optional[str] = None,
                     end_date: Optional[str] = None) -> Dict[str, Any]:
        """Get real GDP data"""
        try:
            if frequency not in ["quarter", "annual"]:
                return OECDError('gdp_real', f'Invalid frequency: {frequency}. Must be quarter or annual').to_dict()

            # Set default dates
            if not start_date:
                start_date = "2020-01-01" if countries == "all" else "1947-01-01"
            if not end_date:
                end_date = f"{date.today().year}-12-31"

            freq_code = "Q" if frequency == "quarter" else "A"
            country_codes = self._country_string(countries, COUNTRY_TO_CODE_GDP)
            if not country_codes:
                country_codes = "*"  # SDMX v2 uses * for all

            # Try SDMX v2 first with proper GDP dataflow
            url_v2 = (
                f"{SDMX_V2_BASE}data/dataflow/OECD.SDD.NAD/DSD_NAMAIN1@DF_QNA/1.0/"
                f"{country_codes}.{freq_code}..S1..B1GQ.VOBP...EUR+_T+GBP+USD+JPY.XDC"
            )

            params_v2 = {
                "c[TIME_PERIOD]": f"ge:{start_date}+le:{end_date}",
                "attributes": "dsd",
                "measures": "all"
            }

            result = self._make_request(url_v2, format_type='csv', api_version='v2', params=params_v2)

            if "error" in result:
                # Fallback to SDMX v1 with correct structure
                filter_expr = f"{freq_code}..{country_codes}.S1..B1GQ.VOBP...XDC"
                url_v1 = (
                    f"{SDMX_V1_BASE}data/OECD.SDD.NAD,DSD_NAMAIN1@DF_QNA,1.0/"
                    f"{filter_expr}"
                )

                params_v1 = {
                    "startPeriod": start_date,
                    "endPeriod": end_date,
                    "dimensionAtObservation": "TIME_PERIOD",
                    "detail": "dataonly",
                    "format": "csvfile"
                }

                result = self._make_request(url_v1, format_type='csv', api_version='v1', params=params_v1)

            if "error" in result:
                return OECDError('gdp_real', result['error'], result.get('status_code')).to_dict()

            try:
                df = pd.read_csv(StringIO(result['data'])).get(["REF_AREA", "TIME_PERIOD", "OBS_VALUE"])

                if df.empty:
                    return OECDError('gdp_real', 'No data found for the given parameters').to_dict()

                df = df.rename(columns={
                    "REF_AREA": "country",
                    "TIME_PERIOD": "date",
                    "OBS_VALUE": "value"
                })

                def apply_country_map(x):
                    v = CODE_TO_COUNTRY_GDP.get(x, x)
                    v = v.replace("_", " ").title()
                    return v.replace("Oecd", "OECD")

                df["country"] = df["country"].apply(apply_country_map)
                df["date"] = df["date"].apply(self._oecd_date_to_python_date)
                df = df[(df["date"] <= datetime.strptime(end_date, '%Y-%m-%d').date()) &
                        (df["date"] >= datetime.strptime(start_date, '%Y-%m-%d').date())]
                df["value"] = (df["value"].astype(float) * 1_000_000).astype("int64")

                df = df.sort_values(by=["date", "value"], ascending=[True, False])

                # Convert date objects to strings for JSON serialization
                df["date"] = df["date"].astype(str)

                # Convert to list of dictionaries
                result_data = df.replace({np.nan: None}).to_dict(orient="records")

                return {
                    "success": True,
                    "endpoint": "gdp_real",
                    "parameters": {
                        "countries": countries,
                        "frequency": frequency,
                        "start_date": start_date,
                        "end_date": end_date
                    },
                    "total_records": len(result_data),
                    "data": result_data,
                    "timestamp": int(datetime.now().timestamp())
                }

            except Exception as e:
                return OECDError('gdp_real', f'Failed to process data: {str(e)}').to_dict()

        except Exception as e:
            return OECDError('gdp_real', str(e)).to_dict()

    # ===== CONSUMER PRICE INDEX ENDPOINT =====

    def get_consumer_price_index(self, countries: str = "united_states",
                                 expenditure: str = "total",
                                 frequency: str = "monthly",
                                 units: str = "index",
                                 harmonized: bool = False,
                                 start_date: Optional[str] = None,
                                 end_date: Optional[str] = None) -> Dict[str, Any]:
        """Get Consumer Price Index data"""
        try:
            # Validate parameters
            if frequency not in ["monthly", "quarter", "annual"]:
                return OECDError('cpi', f'Invalid frequency: {frequency}').to_dict()

            if units not in ["index", "yoy", "mom"]:
                return OECDError('cpi', f'Invalid units: {units}').to_dict()

            # Set default dates
            if not start_date:
                start_date = "1950-01-01"
            if not end_date:
                end_date = f"{date.today().year}-12-31"

            methodology = "HICP" if harmonized else "N"
            freq_code = "M" if frequency == "monthly" else ("Q" if frequency == "quarter" else "A")
            unit_code = {"index": "IX", "yoy": "PA", "mom": "PC"}[units]
            expenditure_code = "" if expenditure == "all" else EXPENDITURE_DICT.get(expenditure, "")

            country_codes = self._country_string(countries, COUNTRY_TO_CODE_CPI)
            if not country_codes:
                country_codes = "*"  # SDMX v2 uses * for all

            # Try SDMX v2 first with proper CPI dataflow
            url_v2 = (
                f"{SDMX_V2_BASE}data/dataflow/OECD.SDD.TPS/DSD_PRICES@DF_PRICES_ALL/1.0/"
                f"{country_codes}.{freq_code}.{methodology}.CPI.{unit_code}.{expenditure_code}.N"
            )

            params_v2 = {
                "c[TIME_PERIOD]": f"ge:{start_date}+le:{end_date}",
                "attributes": "dsd",
                "measures": "all"
            }

            result = self._make_request(url_v2, format_type='csv', api_version='v2', params=params_v2)

            if "error" in result:
                # Fallback to SDMX v1 with correct structure
                filter_expr = f"{country_codes}.{freq_code}.{methodology}.CPI.{unit_code}.{expenditure_code}.N"
                url_v1 = (
                    f"{SDMX_V1_BASE}data/OECD.SDD.TPS,DSD_PRICES@DF_PRICES_ALL,1.0/"
                    f"{filter_expr}"
                )

                params_v1 = {
                    "startPeriod": start_date,
                    "endPeriod": end_date,
                    "dimensionAtObservation": "TIME_PERIOD",
                    "detail": "dataonly",
                    "format": "csvfile"
                }

                result = self._make_request(url_v1, format_type='csv', api_version='v1', params=params_v1)

            if "error" in result:
                return OECDError('cpi', result['error'], result.get('status_code')).to_dict()

            try:
                if result['format'] == 'xml':
                    data = self._parse_xml_to_dataframe(result['data'])
                else:
                    # Try to parse as CSV
                    data = pd.read_csv(StringIO(result['data']))

                # Filter data based on query parameters
                query_filter = f"METHODOLOGY=='{methodology}' & UNIT_MEASURE=='{unit_code}' & FREQ=='{freq_code}'"

                if country_codes:
                    if "+" in country_codes:
                        country_list = country_codes.split("+")
                        country_conditions = " or ".join([f"REF_AREA=='{c}'" for c in country_list])
                        query_filter += f" & ({country_conditions})"
                    else:
                        query_filter += f" & REF_AREA=='{country_codes}'"

                if expenditure_code:
                    query_filter += f" & EXPENDITURE=='{expenditure_code}'"

                if hasattr(data, 'query'):
                    data = data.query(query_filter).reset_index(drop=True)

                # Rename columns
                if hasattr(data, 'rename'):
                    data = data[["REF_AREA", "TIME_PERIOD", "VALUE", "EXPENDITURE"]].rename(columns={
                        "REF_AREA": "country",
                        "TIME_PERIOD": "date",
                        "VALUE": "value",
                        "EXPENDITURE": "expenditure"
                    })

                # Apply transformations
                data["country"] = data["country"].map(CODE_TO_COUNTRY_CPI)
                if expenditure_code:
                    reverse_expenditure = {v: k for k, v in EXPENDITURE_DICT.items()}
                    data["expenditure"] = data["expenditure"].map(reverse_expenditure)

                data["date"] = data["date"].apply(self._oecd_date_to_python_date)
                data = data[(data["date"] <= datetime.strptime(end_date, '%Y-%m-%d').date()) &
                        (data["date"] >= datetime.strptime(start_date, '%Y-%m-%d').date())]

                # Convert date objects to strings for JSON serialization
                data["date"] = data["date"].astype(str)

                # Normalize percent values
                if units in ("yoy", "mom"):
                    data["value"] = data["value"].astype(float) / 100

                # Convert to list of dictionaries
                result_data = data.fillna("N/A").replace("N/A", None).to_dict(orient="records")

                return {
                    "success": True,
                    "endpoint": "consumer_price_index",
                    "parameters": {
                        "countries": countries,
                        "expenditure": expenditure,
                        "frequency": frequency,
                        "units": units,
                        "harmonized": harmonized,
                        "start_date": start_date,
                        "end_date": end_date
                    },
                    "total_records": len(result_data),
                    "data": result_data,
                    "timestamp": int(datetime.now().timestamp())
                }

            except Exception as e:
                return OECDError('cpi', f'Failed to process data: {str(e)}').to_dict()

        except Exception as e:
            return OECDError('cpi', str(e)).to_dict()

    # ===== GDP FORECAST ENDPOINT =====

    def get_gdp_forecast(self, countries: str = "united_states",
                          start_date: Optional[str] = None,
                          end_date: Optional[str] = None) -> Dict[str, Any]:
        """Get GDP forecast data from OECD - Economic Outlook forecasts"""
        try:
            # Set default dates
            current_year = date.today().year
            if not start_date:
                start_date = f"{current_year - 1}-01-01"
            if not end_date:
                end_date = f"{current_year + 2}-12-31"

            country_codes = self._country_string(countries, COUNTRY_TO_CODE_GDP)
            if not country_codes:
                country_codes = "*"  # SDMX v2 uses * for all

            # Try SDMX v2 with Economic Outlook forecast dataflow
            url_v2 = (
                f"{SDMX_V2_BASE}data/dataflow/OECD.SDD.STD/AEO/DSD_EO@DF_EO/1.0/"
                f"FORECAST.{country_codes}.AUSGRO.SRWGPAGDP._Z._T.XDC"
            )

            params_v2 = {
                "c[TIME_PERIOD]": f"ge:{start_date}+le:{end_date}",
                "attributes": "dsd",
                "measures": "all"
            }

            result = self._make_request(url_v2, format_type='csv', api_version='v2', params=params_v2)

            if "error" in result:
                # Fallback to SDMX v1 with Economic Outlook
                filter_expr = f"FORECAST.{country_codes}.AUSGRO.SRWGPAGDP._Z._T.XDC"
                url_v1 = (
                    f"{SDMX_V1_BASE}data/OECD.SDD.STD,AEO,DSD_EO@DF_EO,1.0/"
                    f"{filter_expr}"
                )

                params_v1 = {
                    "startPeriod": start_date,
                    "endPeriod": end_date,
                    "dimensionAtObservation": "TIME_PERIOD",
                    "detail": "dataonly",
                    "format": "csvfile"
                }

                result = self._make_request(url_v1, format_type='csv', api_version='v1', params=params_v1)

            if "error" in result:
                # Try alternative forecast structure
                url_v2_alt = (
                    f"{SDMX_V2_BASE}data/dataflow/OECD.SDD.STD/AEO/DSD_EO@DF_EO/1.0/"
                    f"{country_codes}.STP.AUSGRO.SRWGPAGDP._Z._T.XDC"
                )

                result = self._make_request(url_v2_alt, format_type='csv', api_version='v2', params=params_v2)

            if "error" in result:
                # Return a helpful error message explaining the forecast API limitation
                return {
                    "success": False,
                    "endpoint": "gdp_forecast",
                    "error": f"OECD forecast API structure has changed or endpoint unavailable. "
                             f"Original error: {result['error']}. "
                             f"Note: GDP forecast data may require a different API endpoint or is no longer publicly available.",
                    "parameters": {
                        "countries": countries,
                        "start_date": start_date,
                        "end_date": end_date,
                        "note": "Forecast functionality is currently unavailable due to OECD API changes"
                    },
                    "suggestion": "Consider using historical GDP data and external forecast sources",
                    "status_code": result.get('status_code'),
                    "timestamp": int(datetime.now().timestamp())
                }

            try:
                df = pd.read_csv(StringIO(result['data']))

                if df.empty:
                    return OECDError('gdp_forecast', 'No forecast data available').to_dict()

                # Process the forecast data if available
                if "OBS_VALUE" in df.columns:
                    df = df[["REF_AREA", "TIME_PERIOD", "OBS_VALUE"]].rename(columns={
                        "REF_AREA": "country",
                        "TIME_PERIOD": "date",
                        "OBS_VALUE": "value"
                    })

                    def apply_country_map(x):
                        v = CODE_TO_COUNTRY_GDP.get(x, x)
                        return v.replace("_", " ").title() if v else x

                    df["country"] = df["country"].apply(apply_country_map)
                    df["date"] = df["date"].apply(self._oecd_date_to_python_date)
                    df = df[(df["date"] <= datetime.strptime(end_date, '%Y-%m-%d').date()) &
                            (df["date"] >= datetime.strptime(start_date, '%Y-%m-%d').date())]

                    # Convert date objects to strings for JSON serialization
                    df["date"] = df["date"].astype(str)

                    # Convert to millions (OECD typically reports in millions)
                    df["value"] = df["value"].astype(float) * 1_000_000

                    df = df.sort_values(by=["date", "country"])

                    # Convert to list of dictionaries
                    result_data = df.replace({np.nan: None}).to_dict(orient="records")
                else:
                    result_data = []

                return {
                    "success": True,
                    "endpoint": "gdp_forecast",
                    "source": "OECD",
                    "parameters": {
                        "countries": countries,
                        "start_date": start_date,
                        "end_date": end_date
                    },
                    "total_records": len(result_data),
                    "data": result_data,
                    "timestamp": int(datetime.now().timestamp())
                }

            except Exception as e:
                return OECDError('gdp_forecast', f'Failed to process forecast data: {str(e)}').to_dict()

        except Exception as e:
            return OECDError('gdp_forecast', str(e)).to_dict()

    # ===== UNEMPLOYMENT ENDPOINT =====

    def get_unemployment(self, countries: str = "united_states",
                        frequency: str = "quarter",
                        start_date: Optional[str] = None,
                        end_date: Optional[str] = None) -> Dict[str, Any]:
        """Get unemployment rate data from OECD"""
        try:
            if frequency not in ["quarter", "annual", "monthly"]:
                return OECDError('unemployment', f'Invalid frequency: {frequency}').to_dict()

            # Set default dates
            if not start_date:
                start_date = "2000-01-01"
            if not end_date:
                end_date = f"{date.today().year}-12-31"

            freq_code = {"monthly": "M", "quarter": "Q", "annual": "A"}[frequency]
            country_codes = self._country_string(countries, COUNTRY_TO_CODE_GDP)
            if not country_codes:
                country_codes = "*"  # SDMX v2 uses * for all

            # Try SDMX v2 first with proper unemployment dataflow
            url_v2 = (
                f"{SDMX_V2_BASE}data/dataflow/OECD.SDD.STD/AES@DF_AES/1.0/"
                f"{country_codes}.{freq_code}.LRUN64TT.ST.A.SA"
            )

            params_v2 = {
                "c[TIME_PERIOD]": f"ge:{start_date}+le:{end_date}",
                "attributes": "dsd",
                "measures": "all"
            }

            result = self._make_request(url_v2, format_type='csv', api_version='v2', params=params_v2)

            if "error" in result:
                # Fallback to SDMX v1 with unemployment dataflow
                filter_expr1 = f"{country_codes}.{freq_code}.LRUN64TT.ST.A.SA"
                url_v1_1 = (
                    f"{SDMX_V1_BASE}data/OECD.SDD.STD,AES,AES@DF_AES,1.0/"
                    f"{filter_expr1}"
                )

                params_v1 = {
                    "startPeriod": start_date,
                    "endPeriod": end_date,
                    "dimensionAtObservation": "TIME_PERIOD",
                    "detail": "dataonly",
                    "format": "csvfile"
                }

                result = self._make_request(url_v1_1, format_type='csv', api_version='v1', params=params_v1)

            if "error" in result:
                # Try alternative unemployment indicator
                url_v2_alt = (
                    f"{SDMX_V2_BASE}data/dataflow/OECD.SDD.STD/AES@DF_AES/1.0/"
                    f"{country_codes}.{freq_code}.LRUNTTTT.ST.A.SA"
                )

                result = self._make_request(url_v2_alt, format_type='csv', api_version='v2', params=params_v2)

            if "error" in result:
                # Return a helpful error message explaining the unemployment API limitation
                return {
                    "success": False,
                    "endpoint": "unemployment",
                    "error": f"OECD unemployment API structure has changed or endpoint unavailable. "
                             f"Original error: {result['error']}. "
                             f"Note: Unemployment data may require a different API endpoint or is no longer publicly available.",
                    "parameters": {
                        "countries": countries,
                        "frequency": frequency,
                        "start_date": start_date,
                        "end_date": end_date,
                        "note": "Unemployment functionality is currently unavailable due to OECD API changes"
                    },
                    "suggestion": "Consider using alternative sources for unemployment data (e.g., World Bank, FRED)",
                    "status_code": result.get('status_code'),
                    "timestamp": int(datetime.now().timestamp())
                }

            try:
                df = pd.read_csv(StringIO(result['data']))

                if df.empty:
                    return OECDError('unemployment', 'No unemployment data available').to_dict()

                if "OBS_VALUE" in df.columns:
                    df = df[["REF_AREA", "TIME_PERIOD", "OBS_VALUE"]].rename(columns={
                        "REF_AREA": "country",
                        "TIME_PERIOD": "date",
                        "OBS_VALUE": "value"
                    })

                    def apply_country_map(x):
                        v = CODE_TO_COUNTRY_GDP.get(x, x)
                        return v.replace("_", " ").title() if v else x

                    df["country"] = df["country"].apply(apply_country_map)
                    df["date"] = df["date"].apply(self._oecd_date_to_python_date)
                    df = df[(df["date"] <= datetime.strptime(end_date, '%Y-%m-%d').date()) &
                            (df["date"] >= datetime.strptime(start_date, '%Y-%m-%d').date())]

                    # Convert date objects to strings for JSON serialization
                    df["date"] = df["date"].astype(str)

                    # Convert unemployment rate to percentage
                    df["value"] = df["value"].astype(float)

                    df = df.sort_values(by=["date", "country"])

                    # Convert to list of dictionaries
                    result_data = df.replace({np.nan: None}).to_dict(orient="records")
                else:
                    result_data = []

                return {
                    "success": True,
                    "endpoint": "unemployment",
                    "source": "OECD",
                    "parameters": {
                        "countries": countries,
                        "frequency": frequency,
                        "start_date": start_date,
                        "end_date": end_date
                    },
                    "total_records": len(result_data),
                    "data": result_data,
                    "timestamp": int(datetime.now().timestamp())
                }

            except Exception as e:
                return OECDError('unemployment', f'Failed to process unemployment data: {str(e)}').to_dict()

        except Exception as e:
            return OECDError('unemployment', str(e)).to_dict()

    # ===== COMPOSITE METHODS =====

    def get_economic_summary(self, country: str = "united_states",
                            start_date: Optional[str] = None,
                            end_date: Optional[str] = None) -> Dict[str, Any]:
        """Get comprehensive economic summary for a country"""
        result = {
            "success": True,
            "country": country,
            "start_date": start_date,
            "end_date": end_date,
            "timestamp": int(datetime.now().timestamp()),
            "endpoints": {},
            "failed_endpoints": []
        }

        # Define endpoints to try
        rest = [country] + [d for d in (start_date, end_date) if d]
        endpoints = [
            (name, lambda name=name: run_panel_command(name, rest))
            for name in ('gdp_real', 'cpi', 'gdp_forecast', 'unemployment')
        ]

        overall_success = False

        for endpoint_name, endpoint_func in endpoints:
            try:
                endpoint_result = endpoint_func()
                result["endpoints"][endpoint_name] = endpoint_result

                if endpoint_result.get("success"):
                    overall_success = True
                else:
                    result["failed_endpoints"].append({
                        "endpoint": endpoint_name,
                        "error": endpoint_result.get("error", "Unknown error")
                    })

            except Exception as e:
                result["failed_endpoints"].append({
                    "endpoint": endpoint_name,
                    "error": str(e)
                })

        result["success"] = overall_success
        return result

    def get_country_list(self) -> Dict[str, Any]:
        """Get list of available countries"""
        try:
            return {
                "success": True,
                "endpoint": "country_list",
                "available_countries": {
                    "gdp": list(COUNTRY_TO_CODE_GDP.keys()),
                    "cpi": list(COUNTRY_TO_CODE_CPI.keys())
                },
                "country_codes": {
                    "gdp": COUNTRY_TO_CODE_GDP,
                    "cpi": COUNTRY_TO_CODE_CPI
                },
                "expenditure_categories": list(EXPENDITURE_DICT.keys()),
                "timestamp": int(datetime.now().timestamp())
            }
        except Exception as e:
            return OECDError('country_list', str(e)).to_dict()

    # ===== ADDITIONAL OECD DATA ENDPOINTS =====

    def get_interest_rates(self, countries: str = "united_states",
                          frequency: str = "monthly",
                          start_date: Optional[str] = None,
                          end_date: Optional[str] = None) -> Dict[str, Any]:
        """Get short-term interest rates data from OECD"""
        try:
            if frequency not in ["monthly", "quarter", "annual"]:
                return OECDError('interest_rates', f'Invalid frequency: {frequency}').to_dict()

            # Set default dates
            if not start_date:
                start_date = "2000-01-01"
            if not end_date:
                end_date = f"{date.today().year}-12-31"

            freq_code = {"monthly": "M", "quarter": "Q", "annual": "A"}[frequency]
            country_codes = self._country_string(countries, COUNTRY_TO_CODE_GDP)
            if not country_codes:
                country_codes = "*"

            # Try SDMX v2 with interest rates dataflow
            url_v2 = (
                f"{SDMX_V2_BASE}data/dataflow/OECD.SDD.STD/MEI/DP_LIVE/1.0/"
                f"{country_codes}.{freq_code}.IR3TIB.ST.A"
            )

            params_v2 = {
                "c[TIME_PERIOD]": f"ge:{start_date}+le:{end_date}",
                "attributes": "dsd",
                "measures": "all"
            }

            result = self._make_request(url_v2, format_type='csv', api_version='v2', params=params_v2)

            if "error" in result:
                return OECDError('interest_rates', result['error'], result.get('status_code')).to_dict()

            # Process data (similar to other endpoints)
            try:
                if result['format'] == 'xml':
                    data = self._parse_xml_to_dataframe(result['data'])
                else:
                    data = pd.read_csv(StringIO(result['data']))

                # Filter and process data...
                result_data = []  # Placeholder for processed data

                return {
                    "success": True,
                    "endpoint": "interest_rates",
                    "parameters": {
                        "countries": countries,
                        "frequency": frequency,
                        "start_date": start_date,
                        "end_date": end_date
                    },
                    "total_records": len(result_data),
                    "data": result_data,
                    "timestamp": int(datetime.now().timestamp())
                }

            except Exception as e:
                return OECDError('interest_rates', f'Failed to process data: {str(e)}').to_dict()

        except Exception as e:
            return OECDError('interest_rates', str(e)).to_dict()

    def get_trade_balance(self, countries: str = "united_states",
                         frequency: str = "quarter",
                         start_date: Optional[str] = None,
                         end_date: Optional[str] = None) -> Dict[str, Any]:
        """Get trade balance data from OECD"""
        try:
            if frequency not in ["monthly", "quarter", "annual"]:
                return OECDError('trade_balance', f'Invalid frequency: {frequency}').to_dict()

            # Set default dates
            if not start_date:
                start_date = "2000-01-01"
            if not end_date:
                end_date = f"{date.today().year}-12-31"

            freq_code = {"monthly": "M", "quarter": "Q", "annual": "A"}[frequency]
            country_codes = self._country_string(countries, COUNTRY_TO_CODE_GDP)
            if not country_codes:
                country_codes = "*"

            # Try SDMX v2 with trade balance dataflow
            url_v2 = (
                f"{SDMX_V2_BASE}data/dataflow/OECD.SDD.STD/BOP/DSD_BOP6@DF_BAL,1.0/"
                f"{country_codes}.{freq_code}.B6_GI.NMBK_SV.DD._T._T._T._T.XDC"
            )

            params_v2 = {
                "c[TIME_PERIOD]": f"ge:{start_date}+le:{end_date}",
                "attributes": "dsd",
                "measures": "all"
            }

            result = self._make_request(url_v2, format_type='csv', api_version='v2', params=params_v2)

            if "error" in result:
                return OECDError('trade_balance', result['error'], result.get('status_code')).to_dict()

            # Process data (similar to other endpoints)
            try:
                if result['format'] == 'xml':
                    data = self._parse_xml_to_dataframe(result['data'])
                else:
                    data = pd.read_csv(StringIO(result['data']))

                # Filter and process data...
                result_data = []  # Placeholder for processed data

                return {
                    "success": True,
                    "endpoint": "trade_balance",
                    "parameters": {
                        "countries": countries,
                        "frequency": frequency,
                        "start_date": start_date,
                        "end_date": end_date
                    },
                    "total_records": len(result_data),
                    "data": result_data,
                    "timestamp": int(datetime.now().timestamp())
                }

            except Exception as e:
                return OECDError('trade_balance', f'Failed to process data: {str(e)}').to_dict()

        except Exception as e:
            return OECDError('trade_balance', str(e)).to_dict()

# ===== CLI INTERFACE =====


# ===== CURRENT SDMX DATAFLOWS ("panel layer") =====
# The OpenBB-era wrapper methods above query dataflow keys the OECD has since retired or reshaped
# (the quarterly national accounts flow is now 13 dimensions, CPI moved to DF_PRICES_ALL, the
# interest-rate / trade / outlook flows were replaced), so each of them ends in HTTP 400/404 today.
# The fetchers below use the current flows (checked against sdmx.oecd.org, 2026-10) and serve the
# six commands the desktop Economics panel issues:
#     <command> <country> <freq A|Q|M>        e.g.  cpi US M
# The legacy argument orders (country names, "quarter"/"monthly", trailing YYYY-MM-DD dates) are
# still understood, and so are the category, unit and "harmonized" options of `cpi`.
# Output keeps the established shape: {success, endpoint, data:[{date,value,...}]}.
# Note the OECD allows only ~60 data queries per hour per IP; a 429 is reported as such.

_PANEL_COMMANDS = ("gdp_real", "cpi", "gdp_forecast", "unemployment", "interest_rates", "trade_balance")

_PANEL_FLOWS = {
    "qna": "OECD.SDD.NAD,DSD_NAMAIN1@DF_QNA,1.1",
    "prices": "OECD.SDD.TPS,DSD_PRICES@DF_PRICES_ALL,1.0",
    "prices_2018": "OECD.SDD.TPS,DSD_PRICES_COICOP2018@DF_PRICES_C2018_ALL,1.0",
    "lfs": "OECD.SDD.TPS,DSD_LFS@DF_IALFS_UNE_M,1.0",
    "kei": "OECD.SDD.STES,DSD_KEI@DF_KEI,4.0",
    "outlook": "OECD.ECO.MAD,DSD_EO@DF_EO,",
}

_PANEL_DEFAULT_FREQ = {
    "gdp_real": "Q", "cpi": "M", "gdp_forecast": "A",
    "unemployment": "Q", "interest_rates": "M", "trade_balance": "Q",
}

_PANEL_PERIODS = {"A": "year", "Q": "quarter", "M": "month"}

_PANEL_FREQ_WORDS = {
    "A": "A", "ANNUAL": "A", "YEAR": "A", "YEARLY": "A",
    "Q": "Q", "QUARTER": "Q", "QUARTERLY": "Q",
    "M": "M", "MONTH": "M", "MONTHLY": "M",
}

_PANEL_ISO2_TO_ISO3 = {
    "US": "USA", "DE": "DEU", "JP": "JPN", "FR": "FRA", "GB": "GBR", "UK": "GBR", "CA": "CAN",
    "AU": "AUS", "KR": "KOR", "IT": "ITA", "ES": "ESP", "CN": "CHN", "IN": "IND", "BR": "BRA",
    "MX": "MEX", "RU": "RUS", "ZA": "ZAF", "TR": "TUR", "ID": "IDN", "AR": "ARG", "SA": "SAU",
    "CH": "CHE", "NL": "NLD", "SE": "SWE", "NO": "NOR", "DK": "DNK", "FI": "FIN", "PL": "POL",
    "AT": "AUT", "BE": "BEL", "IE": "IRL", "PT": "PRT", "GR": "GRC", "NZ": "NZL", "CZ": "CZE",
    "HU": "HUN", "IL": "ISR", "CL": "CHL", "CO": "COL", "CR": "CRI", "LT": "LTU", "LV": "LVA",
    "EE": "EST", "SI": "SVN", "SK": "SVK", "LU": "LUX", "IS": "ISL",
}

_PANEL_AGGREGATES = {"G-7": "G7", "G7": "G7", "OECD": "OECD", "EU": "EU27_2020", "EU27": "EU27_2020",
                     "EA": "EA20", "EA19": "EA19", "EA20": "EA20", "G-20": "G20", "G20": "G20"}

# REF_AREA codes DF_QNA publishes in USD_PPP only (verified against the live API, 2026-11).
_PANEL_PPP_AGGREGATES = {"G7", "OECD", "G20"}


# `cpi` units: our word -> (UNIT_MEASURE, TRANSFORMATION, wording)
_PANEL_CPI_UNITS = {
    "yoy": ("PA", "GY", "% change on a year earlier"),
    "mom": ("PC", "G1", "% change on the previous {period}"),
    "index": ("IX", "_Z", "index"),
}

_PANEL_ADJUSTMENTS = {
    "Y": "Seasonally and calendar adjusted", "S": "Seasonally adjusted", "W": "Calendar adjusted",
    "N": "Not seasonally adjusted",
}


class _PanelError(Exception):
    """A failure that should reach the user as a plain message."""


class _PanelNoData(_PanelError):
    """The dataset has nothing for this query."""

    def __init__(self):
        super().__init__("OECD has no data for this country / frequency")


def _panel_area(countries: str) -> str:
    """Panel/legacy country token(s) -> SDMX REF_AREA expression ("USA", "USA+DEU", "G7", ...)."""
    out = []
    for token in (countries or DEFAULT_COUNTRY).split(","):
        token = token.strip()
        if not token:
            continue
        upper = token.upper()
        if upper in _PANEL_AGGREGATES:
            out.append(_PANEL_AGGREGATES[upper])
        elif upper in _PANEL_ISO2_TO_ISO3:
            out.append(_PANEL_ISO2_TO_ISO3[upper])
        elif token.lower() in COUNTRY_TO_CODE_GDP:
            out.append(COUNTRY_TO_CODE_GDP[token.lower()])
        elif re.fullmatch(r"[A-Za-z0-9_]{3,9}", token):
            out.append(upper)
        else:
            raise _PanelError(f"Unknown country: {token}")
    if not out:
        raise _PanelError("No country given")
    return "+".join(out)


def _panel_period_to_date(period: Any) -> str:
    """SDMX period (2026-Q2 / 2026-08 / 2026) -> ISO date of the period start."""
    p = str(period)
    if "-Q" in p:
        year, quarter = p.split("-Q")
        return f"{year}-{(int(quarter) - 1) * 3 + 1:02d}-01"
    if len(p) == 4:
        return f"{p}-01-01"
    if len(p) == 7:
        return f"{p}-01"
    return p[:10]


def _panel_sdmx_period(iso_date: str, freq: str) -> str:
    d = datetime.strptime(iso_date[:10], "%Y-%m-%d")
    if freq == "A":
        return f"{d.year}"
    if freq == "Q":
        return f"{d.year}-Q{(d.month - 1) // 3 + 1}"
    return f"{d.year}-{d.month:02d}"


def _panel_default_start(freq: str) -> str:
    years = {"A": 40, "Q": 30, "M": 15}[freq]
    return f"{date.today().year - years}-01-01"


def _panel_fetch(flow: str, key: str, freq: str, start: Optional[str], end: Optional[str]) -> pd.DataFrame:
    params = {"dimensionAtObservation": "AllDimensions"}
    params["startPeriod"] = _panel_sdmx_period(start or _panel_default_start(freq), freq)
    if end:
        params["endPeriod"] = _panel_sdmx_period(end, freq)
    headers = {
        "Accept": "application/vnd.sdmx.data+csv; charset=utf-8",
        "Accept-Language": "en",
        "User-Agent": "Mozilla/5.0 (Windows NT 10.0; Win64; x64) FinceptTerminal/4",
    }
    try:
        response = requests.get(f"{BASE_URL}data/{flow}/{key}", params=params, headers=headers, timeout=60)
    except requests.exceptions.Timeout:
        raise _PanelError("OECD request timed out")
    except requests.exceptions.RequestException as e:
        raise _PanelError(f"Could not reach the OECD API: {e}")
    if response.status_code == 429:
        raise _PanelError("OECD rate limit reached (about 60 data queries per hour) - try again later")
    if response.status_code == 404:
        raise _PanelNoData()
    if response.status_code == 400:
        raise _PanelError(f"OECD rejected the query: {response.text.strip()[:200]}")
    if response.status_code != 200:
        raise _PanelError(f"OECD API error: HTTP {response.status_code}")
    df = pd.read_csv(StringIO(response.text))
    if df.empty or "OBS_VALUE" not in df.columns:
        raise _PanelNoData()
    df["TIME_PERIOD"] = df["TIME_PERIOD"].astype(str)
    return df


def _panel_prefer_adjusted(df: pd.DataFrame) -> pd.DataFrame:
    """Per country keep the seasonally/calendar adjusted series when there is one (never mix the two)."""
    if "ADJUSTMENT" not in df.columns:
        return df
    keep = []
    for _, grp in df.groupby("REF_AREA", sort=False):
        adjusted = grp[grp["ADJUSTMENT"] == "Y"]
        keep.append(adjusted if not adjusted.empty else grp)
    return pd.concat(keep) if keep else df


def _panel_adjustment(df: pd.DataFrame) -> Optional[str]:
    """The seasonal adjustment all rows share, in words."""
    kinds = set(df["ADJUSTMENT"].dropna()) if "ADJUSTMENT" in df.columns else set()
    return _PANEL_ADJUSTMENTS.get(kinds.pop()) if len(kinds) == 1 else None


def _panel_country_name(code: str) -> str:
    if code == "EA":
        return "Euro Area"
    name = CODE_TO_COUNTRY_GDP.get(code, code).replace("_", " ").title()
    return name.replace("Oecd", "OECD")


def _panel_scaled(df: pd.DataFrame, divisor: float) -> pd.Series:
    """OBS_VALUE in absolute units (UNIT_MULT applied) divided by `divisor`."""
    mult = pd.to_numeric(df["UNIT_MULT"], errors="coerce").fillna(0) if "UNIT_MULT" in df.columns else 0
    return pd.to_numeric(df["OBS_VALUE"], errors="coerce") * (10.0 ** mult) / divisor


_PANEL_EXTRA_COLS = ("overnight_rate", "long_term_yield", "exports", "imports")
_PANEL_TEXT_COLS = ("currency", "status")


def _panel_rows(df: pd.DataFrame) -> List[Dict[str, Any]]:
    df = df.copy()
    df["date"] = df["TIME_PERIOD"].apply(_panel_period_to_date)
    df["country"] = df["REF_AREA"].apply(_panel_country_name)
    df = df.sort_values(by=["country", "date"], ascending=[True, True])
    for numeric in ("value",) + _PANEL_EXTRA_COLS:
        if numeric in df.columns:
            df[numeric] = pd.to_numeric(df[numeric], errors="coerce").round(4)
    cols = ["date", "value", "country"] + [c for c in _PANEL_EXTRA_COLS + _PANEL_TEXT_COLS if c in df.columns]
    df = df[[c for c in cols if c in df.columns]]
    return df.astype(object).where(df.notna(), None).to_dict(orient="records")


def _panel_cpi(area: str, freq: str, start: Optional[str], end: Optional[str],
               expenditure: str = "total", units: str = "yoy", harmonized: bool = False):
    """
    Consumer prices, each country from the dataset that is still updated.

    The OECD moves countries from its COICOP 1999 dataset to a COICOP 2018 one: the old series simply stops
    (Japan's in June 2021, most of Europe's in December 2025) and the new one has the history as well, except
    for a few countries that start in January 2026.
    """
    unit_code, change, wording = _PANEL_CPI_UNITS[units]
    category = EXPENDITURE_DICT[expenditure]
    tail = f"{freq}.{'HICP' if harmonized else 'N'}.CPI.{unit_code}.{category}.N.{change}"
    queries = [("prices", area)]
    if category != "CP12":  # "Insurance and financial services" in COICOP 2018, no longer "Miscellaneous"
        queries.append(("prices_2018", "+".join("EA" if a in ("EA19", "EA20") else a for a in area.split("+"))))
    frames = []
    for flow, areas in queries:
        try:
            frame = _panel_fetch(_PANEL_FLOWS[flow], f"{areas}.{tail}", freq, start, end)
        except _PanelNoData:
            continue
        frame["REF_AREA"] = frame["REF_AREA"].replace({"EA19": "EA", "EA20": "EA"})
        frames.append(frame)
    if not frames:
        raise _PanelNoData()

    kept, joined = [], []
    for code in sorted({a for frame in frames for a in frame["REF_AREA"]}):
        parts = [frame[frame["REF_AREA"] == code] for frame in frames if (frame["REF_AREA"] == code).any()]
        current = max(parts, key=lambda part: part["TIME_PERIOD"].max())
        first = current["TIME_PERIOD"].min()
        kept.append(current)
        for part in parts:
            older = part[part["TIME_PERIOD"] < first]
            # "All items" is one index in both classifications; the categories are not.
            if category == "_T" and not older.empty:
                kept.append(older)
                joined.append(f"{_panel_country_name(code)} before {first}")
    df = pd.concat(kept, ignore_index=True)
    df["value"] = pd.to_numeric(df["OBS_VALUE"], errors="coerce")

    label = "all items" if category == "_T" else expenditure.replace("_", " ")
    unit = f"Consumer prices{' (harmonised, HICP)' if harmonized else ''}, {label} - "
    unit += wording.format(period=_PANEL_PERIODS[freq])
    if units == "index":
        bases = {str(int(b)) for b in pd.to_numeric(df["BASE_PER"], errors="coerce").dropna()} if "BASE_PER" in df else set()
        unit += f", {bases.pop()} = 100" if len(bases) == 1 else ""
    info = {"seasonal_adj": _panel_adjustment(df)}
    if joined:
        info["note"] = "Older classification (COICOP 1999): " + "; ".join(joined)
    return df, unit, info


def _panel_first_projection(today: date) -> int:
    """
    First year the OECD Economic Outlook still projects. It appears in December and around the start of June, and
    the June edition is the first to see the previous year complete. The data carries no projection flag.
    """
    return today.year if today.month >= 6 else today.year - 1


def _panel_dispatch(command: str, area: str, freq: str, start: Optional[str], end: Optional[str],
                    options: Optional[Dict[str, Any]] = None):
    """Returns (dataframe with `REF_AREA`, `TIME_PERIOD`, `value` [+ extras], unit text, further output keys)."""
    period = _PANEL_PERIODS[freq]
    if command == "gdp_real":
        # Multi-country aggregates have no national currency: DF_QNA publishes G7 / OECD / G20 real
        # GDP only in US dollars at PPP (chain-linked volume, annualised levels) - the XDC key
        # answered "no data" for them.
        tokens = [t for t in area.split("+") if t]
        ppp_areas = [t for t in tokens if t in _PANEL_PPP_AGGREGATES]
        xdc_areas = [t for t in tokens if t not in _PANEL_PPP_AGGREGATES]
        frames = []
        if xdc_areas:
            frames.append(_panel_fetch(_PANEL_FLOWS["qna"],
                                       f"{freq}..{'+'.join(xdc_areas)}.S1.S1.B1GQ._Z._Z._Z.XDC.L.N.T0102",
                                       freq, start, end))
        if ppp_areas:
            frames.append(_panel_fetch(_PANEL_FLOWS["qna"],
                                       f"{freq}..{'+'.join(ppp_areas)}.S1.S1.B1GQ._Z._Z._Z.USD_PPP.LR.LA.T0102",
                                       freq, start, end))
        df = pd.concat(frames, ignore_index=True) if len(frames) > 1 else frames[0]
        df = _panel_prefer_adjusted(df)
        df["value"] = _panel_scaled(df, 1e9)
        years = set(df["REF_YEAR_PRICE"].dropna().astype(int)) if "REF_YEAR_PRICE" in df.columns else set()
        ref = f" (reference year {years.pop()})" if len(years) == 1 else ""
        national = df[~df["REF_AREA"].isin(_PANEL_PPP_AGGREGATES)]
        currencies = set(national["CURRENCY"].dropna()) if "CURRENCY" in df.columns else set()
        ppp_unit = "USD billions at purchasing power parity, annual rate"
        if ppp_areas and not xdc_areas:
            unit = ppp_unit
        elif len(currencies) == 1:
            unit = f"{currencies.pop()} billions per {period}"
        else:
            unit = f"Billions of national currency per {period}"
        if ppp_areas and xdc_areas:
            unit += f"; aggregates: {ppp_unit}"
        if "CURRENCY" in df.columns and "+" in area:
            df["currency"] = df["CURRENCY"].where(~df["REF_AREA"].isin(_PANEL_PPP_AGGREGATES), "USD (PPP)")
        return df, f"{unit}, chain-linked volume{ref}", {"seasonal_adj": _panel_adjustment(df)}

    if command == "cpi":
        return _panel_cpi(area, freq, start, end, **(options or {}))

    if command == "unemployment":
        df = _panel_fetch(_PANEL_FLOWS["lfs"], f"{area}.UNE_LF_M.PT_LF_SUB._Z.._T.Y_GE15._Z.{freq}", freq, start, end)
        df = _panel_prefer_adjusted(df)
        df["value"] = pd.to_numeric(df["OBS_VALUE"], errors="coerce")
        return df, "Unemployment rate - % of labour force, age 15+", {"seasonal_adj": _panel_adjustment(df)}

    if command == "gdp_forecast":
        df = _panel_fetch(_PANEL_FLOWS["outlook"], f"{area}.GDPV_ANNPCT.A", "A", start, end)
        df["value"] = pd.to_numeric(df["OBS_VALUE"], errors="coerce")
        first = _panel_first_projection(date.today())
        df["status"] = ["projection" if int(p[:4]) >= first else "actual or estimate" for p in df["TIME_PERIOD"]]
        return df, "OECD Economic Outlook - real GDP growth, % per year (includes projections)", {
            "projections_from": first}

    if command == "interest_rates":
        raw = _panel_fetch(_PANEL_FLOWS["kei"], f"{area}.{freq}.IR3TIB+IRSTCI+IRLT.PA._Z._Z._Z", freq, start, end)
        wide = raw.pivot_table(index=["REF_AREA", "TIME_PERIOD"], columns="MEASURE", values="OBS_VALUE",
                               aggfunc="first").reset_index()
        # Three different rates: a missing 3-month rate is never filled with the overnight one.
        for column, measure in (("value", "IR3TIB"), ("overnight_rate", "IRSTCI"), ("long_term_yield", "IRLT")):
            wide[column] = pd.to_numeric(wide[measure], errors="coerce") if measure in wide.columns else np.nan
        wide = wide[wide["value"].notna() | wide["overnight_rate"].notna() | wide["long_term_yield"].notna()]
        if wide.empty:
            raise _PanelError("OECD has no interest-rate data for this country / frequency")
        return wide, ("3-month interbank rate, % per annum; overnight_rate = overnight interbank (call money) rate; "
                      "long_term_yield = 10-year government bond yield"), {}

    if command == "trade_balance":
        raw = _panel_fetch(_PANEL_FLOWS["kei"], f"{area}.{freq}.EX+IM.USD._T.._Z", freq, start, end)
        raw = _panel_prefer_adjusted(raw)
        raw = raw.copy()
        raw["amount"] = _panel_scaled(raw, 1e9)
        wide = raw.pivot_table(index=["REF_AREA", "TIME_PERIOD"], columns="MEASURE", values="amount",
                               aggfunc="first").reset_index()
        if "EX" not in wide.columns or "IM" not in wide.columns:
            raise _PanelError("OECD has no trade data for this country / frequency")
        wide["exports"] = wide["EX"]
        wide["imports"] = wide["IM"]
        wide["value"] = wide["EX"] - wide["IM"]
        wide = wide[wide["value"].notna()]
        return (wide, f"Goods trade balance (exports - imports), USD billions per {period}",
                {"seasonal_adj": _panel_adjustment(raw)})

    raise _PanelError(f"Unsupported command: {command}")


def _panel_parse(command: str, rest: List[str]):
    """Accepts both `<country> <A|Q|M> [start end]` (panel) and the legacy per-command orders."""
    countries = rest[0] if rest and rest[0] else DEFAULT_COUNTRY
    freq = None
    dates: List[str] = []
    options: Dict[str, Any] = {}
    for token in rest[1:]:
        token = (token or "").strip()
        if not token:
            continue
        if re.fullmatch(r"\d{4}-\d{2}-\d{2}", token):
            dates.append(token)
        elif freq is None and token.upper() in _PANEL_FREQ_WORDS:
            freq = _PANEL_FREQ_WORDS[token.upper()]
        elif command == "cpi" and token.lower() in EXPENDITURE_DICT:
            options["expenditure"] = token.lower()
        elif command == "cpi" and token.lower() in _PANEL_CPI_UNITS:
            options["units"] = token.lower()
        elif command == "cpi" and token.lower() in ("true", "false"):
            options["harmonized"] = token.lower() == "true"
        else:
            raise _PanelError(f"Unknown option: {token}")
    freq = freq or _PANEL_DEFAULT_FREQ[command]
    if command == "gdp_forecast":
        freq = "A"
    start = dates[0] if dates else None
    end = dates[1] if len(dates) > 1 else None
    return countries, freq, start, end, options


def run_panel_command(command: str, rest: List[str]) -> Dict[str, Any]:
    try:
        countries, freq, start, end, options = _panel_parse(command, rest)
        area = _panel_area(countries)
        df, unit, info = _panel_dispatch(command, area, freq, start, end, options)
        rows = _panel_rows(df)
        if not rows:
            raise _PanelError("OECD has no data for this country / frequency")
        return {
            "success": True,
            "endpoint": command,
            "parameters": {"countries": countries, "frequency": freq, "start_date": start, "end_date": end, **options},
            "unit": unit,
            **{key: value for key, value in info.items() if value is not None},
            "total_records": len(rows),
            "data": rows,
            "source": "OECD SDMX API (sdmx.oecd.org)",
            "timestamp": int(datetime.now().timestamp()),
        }
    except _PanelError as e:
        return OECDError(command, str(e)).to_dict()
    except Exception as e:
        return OECDError(command, f"Failed to process OECD data: {e}").to_dict()


def main(args=None):
    
    if args is None:
        args = sys.argv[1:]
    if len(args) + 1 < 2:
        print(json.dumps({
            "success": False,
            "error": "Usage: python oecd_data.py <command> <args>",
            "available_commands": [
                "gdp_real [countries] [frequency] [start_date] [end_date]",
                "cpi [countries] [expenditure] [frequency] [units] [harmonized] [start_date] [end_date]",
                "gdp_forecast [countries] [start_date] [end_date]",
                "unemployment [countries] [frequency] [start_date] [end_date]",
                "interest_rates [countries] [frequency] [start_date] [end_date]",
                "trade_balance [countries] [frequency] [start_date] [end_date]",
                "economic_summary [country] [start_date] [end_date]",
                "country_list"
            ],
            "examples": [
                "python oecd_data.py gdp_real united_states quarter 2020-01-01 2024-12-31",
                "python oecd_data.py cpi united_states total monthly index false 2020-01-01 2024-12-31",
                "python oecd_data.py unemployment united_states quarter 2020-01-01 2024-12-31",
                "python oecd_data.py country_list"
            ],
            "notes": [
                "No API key required - OECD data is publicly available",
                "Countries: Use country names like 'united_states', 'germany', 'japan' or ISO codes",
                "Frequency: 'monthly', 'quarter', 'annual' (varies by endpoint)",
                "Date format: YYYY-MM-DD",
                "The API supports both SDMX v1 and v2 endpoints with automatic fallback"
            ]
        }))
        sys.exit(1)

    command = args[0]

    # Panel commands go through the current-dataflow fetchers above (the wrapper methods below
    # query retired dataflows); everything else keeps using the wrapper.
    if command in _PANEL_COMMANDS:
        print(json.dumps(run_panel_command(command, args[1:]), indent=2))
        return

    wrapper = OECDWrapper()

    try:
        if command == "gdp_real":
            countries = args[1] if len(args) + 1 > 2 else DEFAULT_COUNTRY
            frequency = args[2] if len(args) + 1 > 3 else "quarter"
            start_date = args[3] if len(args) + 1 > 4 else None
            end_date = args[4] if len(args) + 1 > 5 else None

            result = wrapper.get_gdp_real(
                countries=countries,
                frequency=frequency,
                start_date=start_date,
                end_date=end_date
            )
            print(json.dumps(result, indent=2))

        elif command == "cpi":
            countries = args[1] if len(args) + 1 > 2 else DEFAULT_COUNTRY
            expenditure = args[2] if len(args) + 1 > 3 else "total"
            frequency = args[3] if len(args) + 1 > 4 else "monthly"
            units = args[4] if len(args) + 1 > 5 else "yoy"
            harmonized = sys.argv[6].lower() == "true" if len(args) + 1 > 6 else False
            start_date = sys.argv[7] if len(args) + 1 > 7 else None
            end_date = sys.argv[8] if len(args) + 1 > 8 else None

            result = wrapper.get_consumer_price_index(
                countries=countries,
                expenditure=expenditure,
                frequency=frequency,
                units=units,
                harmonized=harmonized,
                start_date=start_date,
                end_date=end_date
            )
            print(json.dumps(result, indent=2))

        elif command == "gdp_forecast":
            countries = args[1] if len(args) + 1 > 2 else DEFAULT_COUNTRY
            start_date = args[2] if len(args) + 1 > 3 else None
            end_date = args[3] if len(args) + 1 > 4 else None

            result = wrapper.get_gdp_forecast(
                countries=countries,
                start_date=start_date,
                end_date=end_date
            )
            print(json.dumps(result, indent=2))

        elif command == "unemployment":
            countries = args[1] if len(args) + 1 > 2 else DEFAULT_COUNTRY
            frequency = args[2] if len(args) + 1 > 3 else "quarter"
            start_date = args[3] if len(args) + 1 > 4 else None
            end_date = args[4] if len(args) + 1 > 5 else None

            result = wrapper.get_unemployment(
                countries=countries,
                frequency=frequency,
                start_date=start_date,
                end_date=end_date
            )
            print(json.dumps(result, indent=2))

        elif command == "economic_summary":
            country = args[1] if len(args) + 1 > 2 else DEFAULT_COUNTRY
            start_date = args[2] if len(args) + 1 > 3 else None
            end_date = args[3] if len(args) + 1 > 4 else None

            result = wrapper.get_economic_summary(
                country=country,
                start_date=start_date,
                end_date=end_date
            )
            print(json.dumps(result, indent=2))

        elif command == "interest_rates":
            countries = args[1] if len(args) + 1 > 2 else DEFAULT_COUNTRY
            frequency = args[2] if len(args) + 1 > 3 else "monthly"
            start_date = args[3] if len(args) + 1 > 4 else None
            end_date = args[4] if len(args) + 1 > 5 else None

            result = wrapper.get_interest_rates(
                countries=countries,
                frequency=frequency,
                start_date=start_date,
                end_date=end_date
            )
            print(json.dumps(result, indent=2))

        elif command == "trade_balance":
            countries = args[1] if len(args) + 1 > 2 else DEFAULT_COUNTRY
            frequency = args[2] if len(args) + 1 > 3 else "quarter"
            start_date = args[3] if len(args) + 1 > 4 else None
            end_date = args[4] if len(args) + 1 > 5 else None

            result = wrapper.get_trade_balance(
                countries=countries,
                frequency=frequency,
                start_date=start_date,
                end_date=end_date
            )
            print(json.dumps(result, indent=2))

        elif command == "country_list":
            result = wrapper.get_country_list()
            print(json.dumps(result, indent=2))

        else:
            print(json.dumps({
                "success": False,
                "error": f"Unknown command: {command}",
                "available_commands": [
                    "gdp_real [countries] [frequency] [start_date] [end_date]",
                    "cpi [countries] [expenditure] [frequency] [units] [harmonized] [start_date] [end_date]",
                    "gdp_forecast [countries] [start_date] [end_date]",
                    "unemployment [countries] [frequency] [start_date] [end_date]",
                    "interest_rates [countries] [frequency] [start_date] [end_date]",
                    "trade_balance [countries] [frequency] [start_date] [end_date]",
                    "economic_summary [country] [start_date] [end_date]",
                    "country_list"
                ]
            }))
            sys.exit(1)

    except KeyboardInterrupt:
        print(json.dumps({"success": False, "error": "Operation cancelled by user"}))
        sys.exit(1)
    except Exception as e:
        print(json.dumps({"success": False, "error": f"Unexpected error: {str(e)}"}))
        sys.exit(1)

if __name__ == "__main__":
    main()