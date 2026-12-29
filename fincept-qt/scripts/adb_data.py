"""
Asian Development Bank (ADB) Key Indicators Database (KIDB) Data Fetcher
Fetches macroeconomic and social indicators from Asia-Pacific region
Returns JSON output for Qt/C++ integration

API Documentation: https://kidb.adb.org/api
Rate Limit: 30 queries per minute
"""

import sys
import json
import os
import requests
from typing import Dict, List, Optional, Any, Union
from datetime import datetime
import urllib.parse

# --- CONFIGURATION ---
BASE_URL = "https://kidb.adb.org/api/v5/sdmx"
TIMEOUT = 30
RATE_LIMIT_DELAY = 2.1  # ~28 queries per minute to stay under limit

# Common SDMX components
FREQUENCIES = {
    'A': 'Annual',
    'Q': 'Quarterly',
    'M': 'Monthly'
}

# Major dataflow codes (can be expanded). KIDB moved to API v5 and renamed its dataflows
# (the old EO_* / PPL_* ids now answer "Unknown dataflow"); full list: get_dataflows.
DATAFLOWS = {
    'DF_NA': 'National Accounts',
    'DF_PPSI_POP': 'Population',
    'DF_MF_FIN': 'Financial Indicators',
    'DF_GLOB': 'Globalization (trade, balance of payments, FDI, tourism, remittances)',
    'DF_PRI': 'Prices',
    'DF_GOV_FIN': 'Government Finance',
    'DF_EXT': 'External Indebtedness'
}

# Dataflow ids used by the convenience commands below.
DF_NATIONAL_ACCOUNTS = 'DF_NA'
DF_POPULATION = 'DF_PPSI_POP'
DF_FINANCIAL = 'DF_MF_FIN'
DF_TRADE = 'DF_GLOB'

# Common economy codes (ISO 3-letter country codes)
ECONOMIES = {
    'PHI': 'Philippines',
    'SGP': 'Singapore',
    'JPN': 'Japan',
    'CHN': 'China',
    'IND': 'India',
    'KOR': 'Korea',
    'THA': 'Thailand',
    'MYS': 'Malaysia',
    'IDN': 'Indonesia',
    'VNM': 'Vietnam',
    'HKG': 'Hong Kong',
    'TWN': 'Taiwan',
    'AUS': 'Australia',
    'NZL': 'New Zealand',
    # ADB's own economy codes (what the KIDB API actually keys on)
    'SIN': 'Singapore',
    'PRC': 'China',
    'MAL': 'Malaysia',
    'INO': 'Indonesia',
    'VIE': 'Viet Nam',
    'TAP': 'Taipei,China',
    'all': 'All Economies'
}

# KIDB does not use ISO-3 for every economy. Accept the ISO-3 codes this tool has always
# advertised (and the Economics panel sends) and translate them to ADB's codes.
ISO3_TO_ADB = {
    'SGP': 'SIN',
    'CHN': 'PRC',
    'MYS': 'MAL',
    'IDN': 'INO',
    'VNM': 'VIE',
    'TWN': 'TAP',
}


def _adb_economy(code: str) -> str:
    """Normalise a user-supplied economy code (single code or 'A+B+C') to ADB's codes."""
    if not code or str(code).lower() == 'all':
        return ''  # SDMX wildcard = empty key segment
    parts = [p.strip().upper() for p in str(code).split('+')]
    return '+'.join(ISO3_TO_ADB.get(p, p) for p in parts)

def _make_request(endpoint: str, params: Optional[Dict[str, Any]] = None, format_type: str = "sdmx-json") -> Dict[str, Any]:
    """
    Centralized request handler with comprehensive error handling

    Args:
        endpoint: API endpoint path
        params: Query parameters
        format_type: Response format (sdmx-json, sdmx-csv, or xml)

    Returns:
        Dict with consistent structure: {"data": [...], "metadata": {...}, "error": None/error_msg}
    """
    try:
        url = f"{BASE_URL}/{endpoint}"

        # Add format parameter if not already present
        if params is None:
            params = {}
        if 'format' not in params:
            params['format'] = format_type

        # Make request with timeout
        response = requests.get(url, params=params, timeout=TIMEOUT)
        response.raise_for_status()

        # Check if response is an XML error (ADB returns XML for errors even when JSON requested)
        if response.text.strip().startswith('<?xml') or response.text.strip().startswith('<'):
            # Extract error message from XML
            import re
            error_match = re.search(r'<com:Text>([^<]+)</com:Text>', response.text)
            error_msg = error_match.group(1) if error_match else "Unknown API error"
            return {
                "data": [],
                "metadata": {
                    "source": "Asian Development Bank (ADB) - Key Indicators Database",
                    "endpoint": endpoint,
                    "parameters": params
                },
                "error": f"ADB API Error: {error_msg}"
            }

        # Process response based on format
        if format_type == "sdmx-json":
            data = response.json()
        else:
            data = response.text

        # Return structured success response
        return {
            "data": data,
            "metadata": {
                "source": "Asian Development Bank (ADB) - Key Indicators Database",
                "endpoint": endpoint,
                "parameters": params,
                "last_updated": datetime.now().isoformat(),
                "url": response.url
            },
            "error": None
        }

    except requests.exceptions.HTTPError as e:
        return {
            "data": [],
            "metadata": {
                "source": "Asian Development Bank (ADB) - Key Indicators Database",
                "endpoint": endpoint,
                "parameters": params,
                "http_status": e.response.status_code
            },
            "error": f"HTTP Error: {e.response.status_code} - {e.response.text}"
        }
    except requests.exceptions.Timeout:
        return {
            "data": [],
            "metadata": {
                "source": "Asian Development Bank (ADB) - Key Indicators Database",
                "endpoint": endpoint,
                "parameters": params
            },
            "error": "Request timeout. The ADB API is taking too long to respond."
        }
    except requests.exceptions.ConnectionError:
        return {
            "data": [],
            "metadata": {
                "source": "Asian Development Bank (ADB) - Key Indicators Database",
                "endpoint": endpoint,
                "parameters": params
            },
            "error": "Connection error. Could not connect to ADB API."
        }
    except requests.exceptions.RequestException as e:
        return {
            "data": [],
            "metadata": {
                "source": "Asian Development Bank (ADB) - Key Indicators Database",
                "endpoint": endpoint,
                "parameters": params
            },
            "error": f"Request error: {str(e)}"
        }
    except json.JSONDecodeError:
        return {
            "data": [],
            "metadata": {
                "source": "Asian Development Bank (ADB) - Key Indicators Database",
                "endpoint": endpoint,
                "parameters": params
            },
            "error": "Invalid JSON response from ADB API."
        }
    except Exception as e:
        return {
            "data": [],
            "metadata": {
                "source": "Asian Development Bank (ADB) - Key Indicators Database",
                "endpoint": endpoint,
                "parameters": params
            },
            "error": f"An unexpected error occurred: {str(e)}"
        }

def _parse_sdmx_data(sdmx_data: Dict[str, Any]) -> List[Dict[str, Any]]:
    """
    Parse SDMX-JSON data into a more usable format

    Args:
        sdmx_data: Raw SDMX-JSON response

    Returns:
        List of parsed data points with date and value
    """
    if not sdmx_data or 'data' not in sdmx_data:
        return []

    parsed_data = []

    try:
        data_section = sdmx_data.get('data', {})
        datasets = data_section.get('datasets', [])
        structures = data_section.get('structures', [])

        if not datasets:
            return parsed_data

        # Extract time periods from structure
        time_periods = []
        series_dims = []
        series_attrs = []
        observation_attrs = []
        if structures:
            struct = structures[0]
            obs_dims = struct.get('dimensions', {}).get('observation', [])
            for od in obs_dims:
                if od.get('id') == 'TIME_PERIOD':
                    time_periods = [v.get('value') or v.get('id') for v in od.get('values', [])]
                    break
            series_dims = struct.get('dimensions', {}).get('series', [])
            series_attrs = struct.get('attributes', {}).get('series', [])
            observation_attrs = struct.get('attributes', {}).get('observation', [])

        def _named(descriptors: List[Dict[str, Any]], indexes: Any, attribute: str) -> str:
            """The words behind an attribute: the answer holds positions in the structure's lists."""
            for descriptor, index in zip(descriptors, indexes or []):
                if descriptor.get('id') == attribute:
                    values = descriptor.get('values', [])
                    if isinstance(index, int) and 0 <= index < len(values):
                        return str(values[index].get('name') or values[index].get('id') or '')
            return ''

        def _unit(indexes: Any) -> str:
            """What one unit of the value is: "Indian Rupee, billions", "percent"."""
            unit = _named(series_attrs, indexes, 'UNIT')
            scale = _named(series_attrs, indexes, 'UNIT_MULT')
            return ', '.join(part for part in (unit, '' if scale == 'Units' else scale.lower()) if part)

        def _series_labels(series_key: str) -> Dict[str, Any]:
            """Resolve a positional series key ("0.2.0") to indicator / economy ids and names."""
            labels: Dict[str, Any] = {}
            for pos, v_idx in enumerate(str(series_key).replace(':', '.').split('.')):
                if pos >= len(series_dims):
                    break
                try:
                    val = series_dims[pos].get('values', [])[int(v_idx)]
                except (ValueError, IndexError):
                    continue
                dim_id = series_dims[pos].get('id')
                if dim_id == 'INDICATOR':
                    labels['indicator'] = val.get('id')
                    labels['indicator_name'] = val.get('name')
                elif dim_id == 'ECONOMY_CODE':
                    labels['economy'] = val.get('id')
                    labels['economy_name'] = val.get('name')
            return labels

        # Parse datasets
        for dataset in datasets:
            series_dict = dataset.get('series', {})

            for series_key, series_data in series_dict.items():
                observations = series_data.get('observations', {})
                series_labels = _series_labels(series_key)
                unit = _unit(series_data.get('attributes'))

                # Parse each observation
                for obs_idx, obs_value in observations.items():
                    if obs_value and len(obs_value) > 0:
                        # Get time period from index
                        idx = int(obs_idx)
                        if idx >= len(time_periods):
                            continue  # no date for this figure
                        time_period = time_periods[idx]

                        # First element is the value
                        value = obs_value[0] if isinstance(obs_value, list) else obs_value

                        # Convert value to float
                        try:
                            numeric_value = float(value) if value is not None else None
                        except (ValueError, TypeError):
                            numeric_value = None

                        if numeric_value is not None:
                            data_point = {
                                "time_period": time_period,
                                "date": time_period,
                                "value": numeric_value,
                                "unit": unit,
                                "series_key": series_key
                            }
                            data_point.update(series_labels)
                            status = _named(observation_attrs, obs_value[1:], 'OBS_STATUS') \
                                if isinstance(obs_value, list) else ''
                            if status and status != 'Normal value':
                                data_point["status"] = status
                            parsed_data.append(data_point)

        # Sort by time period
        parsed_data.sort(key=lambda x: x.get('time_period', ''))

    except Exception as e:
        print(f"Error parsing SDMX data: {e}", file=sys.stderr)

    return parsed_data

# --- CORE API FUNCTIONS ---

def _get_structure_list(path: str, element: str, description: str) -> Dict[str, Any]:
    """
    Fetch an SDMX-ML structure message (v5 serves structures as XML only) and list its
    <element> entries as [{"id", "agency", "version", "name"}].
    """
    import xml.etree.ElementTree as ET

    url = f"{BASE_URL}/{path}"
    metadata = {
        "source": "Asian Development Bank (ADB) - Key Indicators Database",
        "endpoint": path,
        "description": description,
        "last_updated": datetime.now().isoformat()
    }
    try:
        response = requests.get(url, timeout=TIMEOUT)
        response.raise_for_status()
        root = ET.fromstring(response.content)
    except requests.exceptions.RequestException as e:
        return {"data": [], "metadata": metadata, "error": f"Request error: {str(e)}"}
    except ET.ParseError as e:
        return {"data": [], "metadata": metadata, "error": f"Invalid XML response from ADB API: {str(e)}"}

    items = []
    for node in root.iter():
        if node.tag.split('}')[-1] != element:
            continue
        name = ''
        for child in node:
            if child.tag.split('}')[-1] == 'Name':
                name = child.text or ''
                break
        items.append({
            "id": node.attrib.get('id'),
            "agency": node.attrib.get('agencyID'),
            "version": node.attrib.get('version'),
            "name": name
        })
    metadata["total_count"] = len(items)
    return {"data": items, "metadata": metadata, "error": None}

def get_all_dataflows() -> Dict[str, Any]:
    """
    Get all available dataflows from ADB KIDB
    Returns: {"data": [...], "metadata": {...}, "error": None/error_msg}
    """
    result = _get_structure_list("structure/dataflow/all/all/", "Dataflow",
                                 "All available dataflows in ADB Key Indicators Database")
    result['metadata']['total_dataflows'] = len(result['data'])
    return result

def get_all_codelists() -> Dict[str, Any]:
    """
    Get all available codelists from ADB KIDB
    Returns: {"data": [...], "metadata": {...}, "error": None/error_msg}
    """
    result = _get_structure_list("structure/codelist/all/all/", "Codelist",
                                 "All available codelists in ADB Key Indicators Database")
    result['metadata']['total_codelists'] = len(result['data'])
    return result

def get_dataflow_details(dataflow_code: str) -> Dict[str, Any]:
    """
    Get detailed information for a specific dataflow
    Args:
        dataflow_code: Dataflow code (e.g., 'DF_NA', 'DF_PPSI_POP')
    Returns: {"data": [...], "metadata": {...}, "error": None/error_msg}
    """
    result = _get_structure_list(f"structure/dataflow/ADB/{dataflow_code}/", "Dataflow",
                                 f"Details for dataflow {dataflow_code}")
    result['metadata']['dataflow_code'] = dataflow_code
    result['metadata']['dataflow_name'] = DATAFLOWS.get(dataflow_code, 'Unknown')
    return result

def get_population_data(economy: str = "all", indicator: Optional[str] = None, start_period: Optional[str] = None, end_period: Optional[str] = None) -> Dict[str, Any]:
    """
    Get population data for specified economy/economies
    Args:
        economy: Economy code (e.g., 'PHI', 'SGP', or 'all')
        indicator: Optional indicator code (e.g., 'LP_PE_NUM_MOP' for total population)
        start_period: Start year (e.g., '2010')
        end_period: End year (e.g., '2020')
    Returns: {"data": [...], "metadata": {...}, "error": None/error_msg}
    """
    # Build SDMX key: A.INDICATOR.ECONOMY or A..ECONOMY for all indicators
    adb_economy = _adb_economy(economy)
    if indicator:
        sdmx_key = f"A.{indicator}.{adb_economy}"
    else:
        sdmx_key = f"A..{adb_economy}"
    endpoint = f"data/ADB,{DF_POPULATION}/{sdmx_key}"

    params = {}
    if start_period:
        params['startPeriod'] = start_period
    if end_period:
        params['endPeriod'] = end_period

    result = _make_request(endpoint, params)

    # Parse and enhance data
    if result['data'] and not result['error']:
        parsed_data = _parse_sdmx_data(result['data'])
        result['data'] = parsed_data

    if result['metadata']:
        result['metadata']['economy'] = economy
        result['metadata']['economy_name'] = ECONOMIES.get(economy, 'Unknown')
        result['metadata']['indicator'] = indicator
        result['metadata']['start_period'] = start_period
        result['metadata']['end_period'] = end_period
        result['metadata']['dataflow'] = DF_POPULATION
        result['metadata']['description'] = f"Population data for {ECONOMIES.get(economy, economy)}" + (f" - {indicator}" if indicator else "")
        result['metadata']['total_records'] = len(result['data']) if isinstance(result['data'], list) else 0

    return result

def get_gdp_data(economy: str, indicator: str = "NGDP_XDC", start_period: Optional[str] = None, end_period: Optional[str] = None) -> Dict[str, Any]:
    """
    Get GDP data for specified economy and indicator
    Args:
        economy: Economy code (e.g., 'PHI', 'SGP')
        indicator: Indicator code (default: 'NGDP_XDC' - Gross Domestic Product, current prices)
        start_period: Start year (e.g., '2010')
        end_period: End year (e.g., '2020')
    Returns: {"data": [...], "metadata": {...}, "error": None/error_msg}
    """
    # Build SDMX key (dataflow DF_NA): A.INDICATOR.ECONOMY
    sdmx_key = f"A.{indicator}.{_adb_economy(economy)}"
    endpoint = f"data/ADB,{DF_NATIONAL_ACCOUNTS}/{sdmx_key}"

    params = {}
    if start_period:
        params['startPeriod'] = start_period
    if end_period:
        params['endPeriod'] = end_period

    result = _make_request(endpoint, params)

    # Parse and enhance data
    if result['data'] and not result['error']:
        parsed_data = _parse_sdmx_data(result['data'])
        result['data'] = parsed_data

    if result['metadata']:
        result['metadata']['economy'] = economy
        result['metadata']['economy_name'] = ECONOMIES.get(economy, 'Unknown')
        result['metadata']['indicator'] = indicator
        result['metadata']['start_period'] = start_period
        result['metadata']['end_period'] = end_period
        result['metadata']['dataflow'] = DF_NATIONAL_ACCOUNTS
        result['metadata']['description'] = f"GDP data for {ECONOMIES.get(economy, economy)} - {indicator}"
        result['metadata']['total_records'] = len(result['data']) if isinstance(result['data'], list) else 0

    return result

def get_multiple_indicators(economy: str, indicators: List[str], start_period: Optional[str] = None, end_period: Optional[str] = None) -> Dict[str, Any]:
    """
    Get multiple indicators for specified economy
    Args:
        economy: Economy code (e.g., 'PHI', 'SGP')
        indicators: List of indicator codes (e.g., ['NGDP_XDC', 'NGDPVA_XDC'])
        start_period: Start year (e.g., '2010')
        end_period: End year (e.g., '2020')
    Returns: {"data": [...], "metadata": {...}, "error": None/error_msg}
    """
    if not indicators:
        return {
            "data": [],
            "metadata": {},
            "error": "At least one indicator must be specified"
        }

    # Build SDMX key (dataflow DF_NA): A.INDICATOR1+INDICATOR2.ECONOMY
    indicators_str = "+".join(indicators)
    sdmx_key = f"A.{indicators_str}.{_adb_economy(economy)}"
    endpoint = f"data/ADB,{DF_NATIONAL_ACCOUNTS}/{sdmx_key}"

    params = {}
    if start_period:
        params['startPeriod'] = start_period
    if end_period:
        params['endPeriod'] = end_period

    result = _make_request(endpoint, params)

    # Parse and enhance data
    if result['data'] and not result['error']:
        parsed_data = _parse_sdmx_data(result['data'])
        result['data'] = parsed_data

    if result['metadata']:
        result['metadata']['economy'] = economy
        result['metadata']['economy_name'] = ECONOMIES.get(economy, 'Unknown')
        result['metadata']['indicators'] = indicators
        result['metadata']['indicators_count'] = len(indicators)
        result['metadata']['start_period'] = start_period
        result['metadata']['end_period'] = end_period
        result['metadata']['dataflow'] = DF_NATIONAL_ACCOUNTS
        result['metadata']['description'] = f"Multiple indicators for {ECONOMIES.get(economy, economy)}: {', '.join(indicators)}"
        result['metadata']['total_records'] = len(result['data']) if isinstance(result['data'], list) else 0

    return result

def get_multiple_economies_data(indicator: str, economies: List[str], start_period: Optional[str] = None, end_period: Optional[str] = None) -> Dict[str, Any]:
    """
    Get specific indicator for multiple economies
    Args:
        indicator: Indicator code (e.g., 'NGDP_XDC')
        economies: List of economy codes (e.g., ['PHI', 'SGP', 'JPN'])
        start_period: Start year (e.g., '2010')
        end_period: End year (e.g., '2020')
    Returns: {"data": [...], "metadata": {...}, "error": None/error_msg}
    """
    if not economies:
        return {
            "data": [],
            "metadata": {},
            "error": "At least one economy must be specified"
        }

    # Build SDMX key (dataflow DF_NA): A.INDICATOR.ECONOMY1+ECONOMY2
    economies_str = _adb_economy("+".join(economies))
    sdmx_key = f"A.{indicator}.{economies_str}"
    endpoint = f"data/ADB,{DF_NATIONAL_ACCOUNTS}/{sdmx_key}"

    params = {}
    if start_period:
        params['startPeriod'] = start_period
    if end_period:
        params['endPeriod'] = end_period

    result = _make_request(endpoint, params)

    # Parse and enhance data
    if result['data'] and not result['error']:
        parsed_data = _parse_sdmx_data(result['data'])
        result['data'] = parsed_data

    if result['metadata']:
        result['metadata']['indicator'] = indicator
        result['metadata']['economies'] = economies
        result['metadata']['economies_count'] = len(economies)
        result['metadata']['economy_names'] = [ECONOMIES.get(econ, econ) for econ in economies]
        result['metadata']['start_period'] = start_period
        result['metadata']['end_period'] = end_period
        result['metadata']['dataflow'] = DF_NATIONAL_ACCOUNTS
        result['metadata']['description'] = f"Indicator {indicator} for economies: {', '.join([ECONOMIES.get(econ, econ) for econ in economies])}"
        result['metadata']['total_records'] = len(result['data']) if isinstance(result['data'], list) else 0

    return result

def get_financial_indicators(economy: str, start_period: Optional[str] = None, end_period: Optional[str] = None) -> Dict[str, Any]:
    """
    Get financial indicators for specified economy
    Args:
        economy: Economy code (e.g., 'PHI', 'SGP')
        start_period: Start year (e.g., '2010')
        end_period: End year (e.g., '2020')
    Returns: {"data": [...], "metadata": {...}, "error": None/error_msg}
    """
    # Build SDMX key (dataflow DF_MF_FIN): A..ECONOMY
    sdmx_key = f"A..{_adb_economy(economy)}"
    endpoint = f"data/ADB,{DF_FINANCIAL}/{sdmx_key}"

    params = {}
    if start_period:
        params['startPeriod'] = start_period
    if end_period:
        params['endPeriod'] = end_period

    result = _make_request(endpoint, params)

    # Parse and enhance data
    if result['data'] and not result['error']:
        parsed_data = _parse_sdmx_data(result['data'])
        result['data'] = parsed_data

    if result['metadata']:
        result['metadata']['economy'] = economy
        result['metadata']['economy_name'] = ECONOMIES.get(economy, 'Unknown')
        result['metadata']['start_period'] = start_period
        result['metadata']['end_period'] = end_period
        result['metadata']['dataflow'] = DF_FINANCIAL
        result['metadata']['description'] = f"Financial indicators for {ECONOMIES.get(economy, economy)}"
        result['metadata']['total_records'] = len(result['data']) if isinstance(result['data'], list) else 0

    return result

def get_trade_data(economy: str, start_period: Optional[str] = None, end_period: Optional[str] = None) -> Dict[str, Any]:
    """
    Get trade data for specified economy
    Args:
        economy: Economy code (e.g., 'PHI', 'SGP')
        start_period: Start year (e.g., '2010')
        end_period: End year (e.g., '2020')
    Returns: {"data": [...], "metadata": {...}, "error": None/error_msg}
    """
    # Build SDMX key (dataflow DF_GLOB): A..ECONOMY
    sdmx_key = f"A..{_adb_economy(economy)}"
    endpoint = f"data/ADB,{DF_TRADE}/{sdmx_key}"

    params = {}
    if start_period:
        params['startPeriod'] = start_period
    if end_period:
        params['endPeriod'] = end_period

    result = _make_request(endpoint, params)

    # Parse and enhance data
    if result['data'] and not result['error']:
        parsed_data = _parse_sdmx_data(result['data'])
        result['data'] = parsed_data

    if result['metadata']:
        result['metadata']['economy'] = economy
        result['metadata']['economy_name'] = ECONOMIES.get(economy, 'Unknown')
        result['metadata']['start_period'] = start_period
        result['metadata']['end_period'] = end_period
        result['metadata']['dataflow'] = DF_TRADE
        result['metadata']['description'] = f"Trade data for {ECONOMIES.get(economy, economy)}"
        result['metadata']['total_records'] = len(result['data']) if isinstance(result['data'], list) else 0

    return result

def search_datasets(keyword: str) -> Dict[str, Any]:
    """
    Search for datasets containing keyword (basic implementation)
    Args:
        keyword: Search keyword
    Returns: {"data": [...], "metadata": {...}, "error": None/error_msg}
    """
    # This is a basic search - in reality would need more sophisticated logic
    # For now, we'll get all dataflows and filter by keyword
    dataflows_result = get_all_dataflows()

    if dataflows_result['error']:
        return dataflows_result

    # Filter dataflows by keyword
    matching_dataflows = []
    all_dataflows = dataflows_result['data']
    if isinstance(all_dataflows, dict):
        all_dataflows = all_dataflows.get('dataflows', [])
    for dataflow in all_dataflows:
        needle = keyword.lower()
        haystack = " ".join(str(dataflow.get(k, '')) for k in ('name', 'id', 'description')).lower()
        if needle in haystack:
            matching_dataflows.append(dataflow)

    return {
        "data": matching_dataflows,
        "metadata": {
            "source": "Asian Development Bank (ADB) - Key Indicators Database",
            "search_keyword": keyword,
            "total_matches": len(matching_dataflows),
            "description": f"Dataflows matching keyword: {keyword}",
            "last_updated": datetime.now().isoformat()
        },
        "error": None
    }

# --- CLI INTERFACE ---

def main(args=None):
    
    if args is None:
        args = sys.argv[1:]
    """Main CLI entry point for ADB KIDB Data Fetcher"""

    if len(args) + 1 < 2:
        print(json.dumps({
            "error": "Usage: python adb_data.py <command> <args>",
            "available_commands": [
                "get_dataflows",
                "get_codelists",
                "get_dataflow_details <dataflow_code>",
                "get_population <economy_code> [indicator] [start_year] [end_year]",
                "get_gdp <economy_code> [indicator] [start_year] [end_year]",
                "get_multiple_indicators <economy_code> <indicator1,indicator2,...> [start_year] [end_year]",
                "get_multiple_economies <indicator> <economy1,economy2,...> [start_year] [end_year]",
                "get_financial <economy_code> [start_year] [end_year]",
                "get_trade <economy_code> [start_year] [end_year]",
                "search <keyword>"
            ],
            "examples": [
                "python adb_data.py get_dataflows",
                "python adb_data.py get_population PHI LP_PE_NUM_MOP 2010 2020",
                "python adb_data.py get_gdp SGP NGDP_XDC 2015 2020",
                "python adb_data.py get_multiple_indicators PHI NGDP_XDC,NGDPVA_XDC 2010 2020",
                "python adb_data.py get_multiple_economies NGDP_XDC PHI,SGP,JPN 2015 2020",
                "python adb_data.py search population"
            ]
        }))
        sys.exit(1)

    command = args[0]

    try:
        if command == "get_dataflows":
            result = get_all_dataflows()

        elif command == "get_codelists":
            result = get_all_codelists()

        elif command == "get_dataflow_details":
            if len(args) + 1 < 3:
                print(json.dumps({"error": "Usage: python adb_data.py get_dataflow_details <dataflow_code>"}))
                sys.exit(1)
            dataflow_code = args[1]
            result = get_dataflow_details(dataflow_code)

        elif command == "get_population":
            economy = args[1] if len(args) + 1 > 2 else "all"
            indicator = args[2] if len(args) + 1 > 3 else None
            start_period = args[3] if len(args) + 1 > 4 else None
            end_period = args[4] if len(args) + 1 > 5 else None
            result = get_population_data(economy, indicator, start_period, end_period)

        elif command == "get_gdp":
            economy = args[1] if len(args) + 1 > 2 else None
            indicator = args[2] if len(args) + 1 > 3 else "NGDP_XDC"
            start_period = args[3] if len(args) + 1 > 4 else None
            end_period = args[4] if len(args) + 1 > 5 else None
            if not economy:
                print(json.dumps({"error": "Economy code is required for GDP data"}))
                sys.exit(1)
            result = get_gdp_data(economy, indicator, start_period, end_period)

        elif command == "get_multiple_indicators":
            economy = args[1] if len(args) + 1 > 2 else None
            indicators_str = args[2] if len(args) + 1 > 3 else None
            start_period = args[3] if len(args) + 1 > 4 else None
            end_period = args[4] if len(args) + 1 > 5 else None
            if not economy or not indicators_str:
                print(json.dumps({"error": "Economy code and indicators are required"}))
                sys.exit(1)
            indicators = [ind.strip() for ind in indicators_str.split(',')]
            result = get_multiple_indicators(economy, indicators, start_period, end_period)

        elif command == "get_multiple_economies":
            indicator = args[1] if len(args) + 1 > 2 else None
            economies_str = args[2] if len(args) + 1 > 3 else None
            start_period = args[3] if len(args) + 1 > 4 else None
            end_period = args[4] if len(args) + 1 > 5 else None
            if not indicator or not economies_str:
                print(json.dumps({"error": "Indicator and economies are required"}))
                sys.exit(1)
            economies = [econ.strip() for econ in economies_str.split(',')]
            result = get_multiple_economies_data(indicator, economies, start_period, end_period)

        elif command == "get_financial":
            economy = args[1] if len(args) + 1 > 2 else None
            start_period = args[2] if len(args) + 1 > 3 else None
            end_period = args[3] if len(args) + 1 > 4 else None
            if not economy:
                print(json.dumps({"error": "Economy code is required for financial data"}))
                sys.exit(1)
            result = get_financial_indicators(economy, start_period, end_period)

        elif command == "get_trade":
            economy = args[1] if len(args) + 1 > 2 else None
            start_period = args[2] if len(args) + 1 > 3 else None
            end_period = args[3] if len(args) + 1 > 4 else None
            if not economy:
                print(json.dumps({"error": "Economy code is required for trade data"}))
                sys.exit(1)
            result = get_trade_data(economy, start_period, end_period)

        elif command == "search":
            keyword = args[1] if len(args) + 1 > 2 else None
            if not keyword:
                print(json.dumps({"error": "Search keyword is required"}))
                sys.exit(1)
            result = search_datasets(keyword)

        else:
            print(json.dumps({
                "error": f"Unknown command: {command}",
                "available_commands": [
                    "get_dataflows", "get_codelists", "get_dataflow_details",
                    "get_population", "get_gdp", "get_multiple_indicators",
                    "get_multiple_economies", "get_financial", "get_trade", "search"
                ]
            }))
            sys.exit(1)

        # Output result as JSON
        print(json.dumps(result, indent=2, ensure_ascii=False))

    except Exception as e:
        print(json.dumps({
            "error": f"Command execution failed: {str(e)}",
            "command": command,
            "timestamp": datetime.now().isoformat()
        }))
        sys.exit(1)

if __name__ == "__main__":
    main()