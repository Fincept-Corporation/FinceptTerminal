"""
BEA (Bureau of Economic Analysis) Data Fetcher
Comprehensive wrapper for BEA Data Retrieval API providing access to
National, Regional, Industry and International economic data

API Documentation:
- Base URL: https://apps.bea.gov/api/data/
- Authentication: API key required
- Rate limits: None specified but be reasonable with requests
- Registration: https://www.bea.gov/data/api/register

Supported Datasets:
- NIPA: National Income and Product Accounts
- NIUnderlyingDetail: NIPA Underlying Detail
- FixedAssets: Fixed Assets
- MNE: Multinational Enterprises
- GDPbyIndustry: GDP by Industry
- ITA: International Transactions
- IIP: International Investment Position
- InputOutput: Input-Output Accounts
- UnderlyingGDPbyIndustry: GDP by Industry - Underlying Detail
- IntlServTrade: International Services Trade
- Regional: Regional Economic Accounts
"""

import sys
import json
import os
import requests
from datetime import datetime, timedelta
from typing import Dict, Any, Optional, List, Union
from urllib.parse import urlencode

try:
    import fincept_connector as fc
except ImportError:  # scripts dir not on sys.path (unusual launcher)
    sys.path.append(os.path.dirname(os.path.abspath(__file__)))
    import fincept_connector as fc

BEA_SIGNUP_URL = "https://apps.bea.gov/API/signup/"


def _missing_key(endpoint: str) -> Dict[str, Any]:
    """{"success": false, "error", "code": "missing_key", "env_key": "BEA_API_KEY", "docs_url", "endpoint"}."""
    out = {"success": False}
    out.update(fc.missing_key("BEA", BEA_SIGNUP_URL, "BEA_API_KEY", "a free API key (UserID)"))
    out["endpoint"] = endpoint
    return out


class BEAError:
    """Error handling wrapper for BEA API responses"""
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


class BEAWrapper:
    """Comprehensive BEA API wrapper with fault tolerance"""

    def __init__(self, api_key: Optional[str] = None):
        self.api_key = api_key or os.environ.get('BEA_API_KEY', '')
        self.base_url = "https://apps.bea.gov/api/data/"
        self.session = requests.Session()
        self.session.headers.update({
            'User-Agent': 'Fincept-Terminal/1.0'
        })

    def _make_request(self, method: str, params: Dict[str, Any]) -> Dict[str, Any]:
        """Centralized request handler with comprehensive error handling"""
        if not self.api_key:
            # Without a key BEA answers HTTP 200 with the error tucked under Results, which used to
            # come back as {"success": true, "data": []} (and be cached as a valid empty answer).
            return _missing_key(method)
        try:
            # Add API key to all requests
            params = {k: v for k, v in params.items() if v is not None}
            params['UserID'] = self.api_key
            params['method'] = method
            params['resultformat'] = 'JSON'

            # Most datasets need a list of years. Default to the last five: the current year alone is
            # empty until BEA publishes it. Regional has the same default on BEA's side (LAST5).
            if method == 'GetData' and 'Year' not in params and params.get('DatasetName') != 'Regional':
                current_year = datetime.now().year
                params['Year'] = ','.join(str(y) for y in range(current_year - 4, current_year + 1))

            url = f"{self.base_url}?{urlencode(params)}"

            response = self.session.get(url, timeout=30)
            response.raise_for_status()

            data = response.json()

            # Check for BEA API errors
            if 'BEAAPI' in data:
                if 'Error' in data['BEAAPI']:
                    error_desc = data['BEAAPI']['Error'].get('ErrorDesc', 'Unknown BEA API error')
                    return BEAError(method, error_desc).to_dict()

                # Extract actual data
                results = data['BEAAPI'].get('Results', {})

                # Request errors (invalid UserID, bad parameter, ...) arrive with HTTP 200 under
                # Results.Error: {"APIErrorCode": "1", "APIErrorDescription": "Invalid Request - ..."}.
                results_error = results.get('Error') if isinstance(results, dict) else None
                if results_error:
                    if isinstance(results_error, list):
                        results_error = results_error[0] if results_error else {}
                    if isinstance(results_error, dict):
                        desc = (results_error.get('APIErrorDescription') or results_error.get('ErrorDesc')
                                or 'Unknown BEA API error')
                        detail = results_error.get('ErrorDetail')
                        if isinstance(detail, dict) and detail.get('Description'):
                            desc = f"{desc} ({detail['Description']})"
                    else:
                        desc = str(results_error)
                    return BEAError(method, desc).to_dict()

                # Handle different response structures
                if method == 'GetDatasetList':
                    return {
                        "success": True,
                        "endpoint": method,
                        "data": results.get('Dataset', []),
                        "timestamp": int(datetime.now().timestamp())
                    }

                elif method == 'GetParameterList':
                    return {
                        "success": True,
                        "endpoint": method,
                        "data": results.get('Parameter', []),
                        "dataset_name": params.get('DatasetName', ''),
                        "timestamp": int(datetime.now().timestamp())
                    }

                elif method in ['GetParameterValues', 'GetParameterValuesFiltered']:
                    return {
                        "success": True,
                        "endpoint": method,
                        "data": results.get('ParamValue', []),
                        "parameter": params.get('ParameterName', ''),
                        "dataset_name": params.get('DatasetName', ''),
                        "timestamp": int(datetime.now().timestamp())
                    }

                else:  # GetData methods
                    return {
                        "success": True,
                        "endpoint": method,
                        "data": results.get('Data', []),
                        "dataset_name": params.get('DatasetName', ''),
                        "parameters": {
                            k: v for k, v in params.items()
                            if k not in ['UserID', 'method', 'resultformat']
                        },
                        "notes": results.get('Notes', []),
                        "statistics": results.get('Stat', []),
                        "dimensions": results.get('Dimensions', []),
                        "timestamp": int(datetime.now().timestamp())
                    }

            return BEAError(method, "Unexpected response format").to_dict()

        except requests.exceptions.RequestException as e:
            return BEAError(method, f"Network error: {str(e)}").to_dict()
        except json.JSONDecodeError as e:
            return BEAError(method, f"JSON decode error: {str(e)}").to_dict()
        except Exception as e:
            return BEAError(method, f"Unexpected error: {str(e)}").to_dict()

    # ==================== METADATA ENDPOINTS ====================

    def get_dataset_list(self) -> Dict[str, Any]:
        """Get list of all available datasets"""
        try:
            result = self._make_request('GetDatasetList', {})

            if result.get("success"):
                # Add descriptions for major datasets
                dataset_descriptions = {
                    "NIPA": "National Income and Product Accounts",
                    "NIUnderlyingDetail": "NIPA Underlying Detail",
                    "FixedAssets": "Fixed Assets",
                    "MNE": "Multinational Enterprises",
                    "GDPbyIndustry": "GDP by Industry",
                    "ITA": "International Transactions",
                    "IIP": "International Investment Position",
                    "InputOutput": "Input-Output Accounts",
                    "UnderlyingGDPbyIndustry": "GDP by Industry - Underlying Detail",
                    "IntlServTrade": "International Services Trade",
                    "Regional": "Regional Economic Accounts"
                }

                # Enhance dataset information
                for dataset in result.get("data", []):
                    dataset_name = dataset.get("DatasetName", "")
                    if dataset_name in dataset_descriptions:
                        dataset["Description"] = dataset_descriptions[dataset_name]

            return result

        except Exception as e:
            return BEAError('GetDatasetList', str(e)).to_dict()

    def get_parameter_list(self, dataset_name: str) -> Dict[str, Any]:
        """Get list of parameters for a specific dataset"""
        try:
            if not dataset_name:
                return BEAError('GetParameterList', 'DatasetName is required').to_dict()

            params = {'DatasetName': dataset_name}
            result = self._make_request('GetParameterList', params)

            return result

        except Exception as e:
            return BEAError('GetParameterList', str(e)).to_dict()

    def get_parameter_values(self, dataset_name: str, parameter_name: str) -> Dict[str, Any]:
        """Get all possible values for a specific parameter"""
        try:
            if not dataset_name or not parameter_name:
                return BEAError('GetParameterValues', 'DatasetName and ParameterName are required').to_dict()

            params = {
                'DatasetName': dataset_name,
                'ParameterName': parameter_name
            }
            result = self._make_request('GetParameterValues', params)

            return result

        except Exception as e:
            return BEAError('GetParameterValues', str(e)).to_dict()

    def get_parameter_values_filtered(self, dataset_name: str, parameter_name: str,
                                    target_parameter: str) -> Dict[str, Any]:
        """Get filtered parameter values based on another parameter"""
        try:
            if not dataset_name or not parameter_name or not target_parameter:
                return BEAError('GetParameterValuesFiltered', 'DatasetName, ParameterName, and TargetParameter are required').to_dict()

            params = {
                'DatasetName': dataset_name,
                'ParameterName': parameter_name,
                'TargetParameter': target_parameter
            }
            result = self._make_request('GetParameterValuesFiltered', params)

            return result

        except Exception as e:
            return BEAError('GetParameterValuesFiltered', str(e)).to_dict()

    # ==================== DATA RETRIEVAL ENDPOINTS ====================

    def get_nipa_data(self, table_name: str, frequency: str = 'A', year: str = None,
                     year_range: str = None) -> Dict[str, Any]:
        """Get National Income and Product Accounts data"""
        try:
            if not table_name:
                return BEAError('NIPA', 'TableName is required').to_dict()

            params = {
                'DatasetName': 'NIPA',
                'TableName': table_name,
                'Frequency': frequency
            }

            if year:
                params['Year'] = year
            elif year_range:
                params['Year'] = year_range

            result = self._make_request('GetData', params)
            return result

        except Exception as e:
            return BEAError('NIPA', str(e)).to_dict()

    def get_ni_underlying_detail(self, table_name: str, frequency: str = 'A',
                                year: str = None) -> Dict[str, Any]:
        """Get NIPA Underlying Detail data"""
        try:
            if not table_name:
                return BEAError('NIUnderlyingDetail', 'TableName is required').to_dict()

            params = {
                'DatasetName': 'NIUnderlyingDetail',
                'TableName': table_name,
                'Frequency': frequency
            }

            if year:
                params['Year'] = year

            result = self._make_request('GetData', params)
            return result

        except Exception as e:
            return BEAError('NIUnderlyingDetail', str(e)).to_dict()

    def get_fixed_assets(self, table_name: str, year: str = None) -> Dict[str, Any]:
        """Get Fixed Assets data"""
        try:
            if not table_name:
                return BEAError('FixedAssets', 'TableName is required').to_dict()

            params = {'DatasetName': 'FixedAssets', 'TableName': table_name}

            if year:
                params['Year'] = year

            result = self._make_request('GetData', params)
            return result

        except Exception as e:
            return BEAError('FixedAssets', str(e)).to_dict()

    def get_mne_data(self, series_id: str = None, direction: str = 'Outward',
                    classification: str = 'Country', year: str = None,
                    country: str = None, industry: str = None,
                    state: str = None, ownership_level: str = None,
                    nonbank_affiliates_only: str = None,
                    get_footnotes: str = 'No') -> Dict[str, Any]:
        """Get Multinational Enterprises data"""
        try:
            params = {'DatasetName': 'MNE'}

            # Required parameters
            if direction:
                params['DirectionOfInvestment'] = direction
            else:
                return BEAError('MNE', 'DirectionOfInvestment is required').to_dict()

            # Optional parameters
            if series_id:
                params['SeriesID'] = series_id
            if classification:
                params['Classification'] = classification
            if year:
                params['Year'] = year
            if country:
                params['Country'] = country
            if industry:
                params['Industry'] = industry
            if state:
                params['State'] = state
            if ownership_level:
                params['OwnershipLevel'] = ownership_level
            if nonbank_affiliates_only:
                params['NonBankAffiliatesOnly'] = nonbank_affiliates_only
            if get_footnotes:
                params['GetFootnotes'] = get_footnotes

            result = self._make_request('GetData', params)
            return result

        except Exception as e:
            return BEAError('MNE', str(e)).to_dict()

    def get_gdp_by_industry(self, table_id: str, year: str = None,
                           frequency: str = 'A', industry: str = 'ALL') -> Dict[str, Any]:
        """Get GDP by Industry data"""
        try:
            if not table_id:
                return BEAError('GDPbyIndustry', 'TableID is required').to_dict()

            params = {
                'DatasetName': 'GDPbyIndustry',
                'TableID': table_id,
                'Frequency': frequency,
                'Year': year,
                'Industry': industry
            }

            result = self._make_request('GetData', params)
            return result

        except Exception as e:
            return BEAError('GDPbyIndustry', str(e)).to_dict()

    def get_international_transactions(self, indicator: str = None, area_or_country: str = 'AllCountries',
                                     frequency: str = 'A', year: str = None) -> Dict[str, Any]:
        """Get International Transactions Accounts data"""
        try:
            params = {
                'DatasetName': 'ITA',
                'AreaOrCountry': area_or_country,
                'Frequency': frequency,
                'Year': year
            }

            if indicator:
                params['Indicator'] = indicator

            result = self._make_request('GetData', params)
            return result

        except Exception as e:
            return BEAError('ITA', str(e)).to_dict()

    def get_international_investment_position(self, type_of_investment: str = None,
                                            component: str = None, frequency: str = 'A',
                                            year: str = None) -> Dict[str, Any]:
        """Get International Investment Position data"""
        try:
            params = {
                'DatasetName': 'IIP',
                'Frequency': frequency,
                'Year': year
            }

            if type_of_investment:
                params['TypeOfInvestment'] = type_of_investment
            if component:
                params['Component'] = component

            result = self._make_request('GetData', params)
            return result

        except Exception as e:
            return BEAError('IIP', str(e)).to_dict()

    def get_input_output(self, table_id: str, year: str = None) -> Dict[str, Any]:
        """Get Input-Output Accounts data"""
        try:
            if not table_id:
                return BEAError('InputOutput', 'TableID is required').to_dict()

            params = {'DatasetName': 'InputOutput', 'TableID': table_id}

            if year:
                params['Year'] = year

            result = self._make_request('GetData', params)
            return result

        except Exception as e:
            return BEAError('InputOutput', str(e)).to_dict()

    def get_underlying_gdp_by_industry(self, table_id: str, year: str = None,
                                    frequency: str = 'A', industry: str = 'ALL') -> Dict[str, Any]:
        """Get GDP by Industry - Underlying Detail data"""
        try:
            if not table_id:
                return BEAError('UnderlyingGDPbyIndustry', 'TableID is required').to_dict()

            params = {
                'DatasetName': 'UnderlyingGDPbyIndustry',
                'TableID': table_id,
                'Frequency': frequency,
                'Year': year,
                'Industry': industry
            }

            result = self._make_request('GetData', params)
            return result

        except Exception as e:
            return BEAError('UnderlyingGDPbyIndustry', str(e)).to_dict()

    def get_international_services_trade(self, type_of_service: str = None,
                                       trade_direction: str = None,
                                       affiliation: str = None,
                                       area_or_country: str = 'AllCountries',
                                       year: str = None) -> Dict[str, Any]:
        """Get International Services Trade data"""
        try:
            params = {
                'DatasetName': 'IntlServTrade',
                'AreaOrCountry': area_or_country,
                'Year': year
            }

            if type_of_service:
                params['TypeOfService'] = type_of_service
            if trade_direction:
                params['TradeDirection'] = trade_direction
            if affiliation:
                params['Affiliation'] = affiliation

            result = self._make_request('GetData', params)
            return result

        except Exception as e:
            return BEAError('IntlServTrade', str(e)).to_dict()

    def get_regional_data(self, table_name: str, line_code: str = 'ALL',
                         geo_fips: str = 'STATE', year: str = None) -> Dict[str, Any]:
        """Get Regional Economic Accounts data"""
        try:
            if not table_name:
                return BEAError('Regional', 'TableName is required').to_dict()

            params = {
                'DatasetName': 'Regional',
                'TableName': table_name,
                'LineCode': line_code,
                # 00000 is BEA's code for the whole country
                'GeoFIPS': '00000' if str(geo_fips).upper() in ('US', 'USA') else geo_fips
            }

            if year:
                params['Year'] = year

            result = self._make_request('GetData', params)
            return result

        except Exception as e:
            return BEAError('Regional', str(e)).to_dict()

    # ==================== COMPOSITE METHODS ====================

    def get_economic_overview(self, year: str = None) -> Dict[str, Any]:
        """Get comprehensive economic overview from multiple datasets"""
        result = {
            "success": True,
            "overview_type": "economic_overview",
            "year": year or str(datetime.now().year),
            "timestamp": int(datetime.now().timestamp()),
            "datasets": {},
            "failed_datasets": []
        }

        # Define datasets to include in overview
        overview_datasets = [
            ('NIPA GDP', lambda: self.get_nipa_data('T10101', 'Q', year)),
            ('GDP by Industry', lambda: self.get_gdp_by_industry('1', year, 'A')),
            ('International Transactions', lambda: self.get_international_transactions('BalGds', 'AllCountries', 'A', year)),
            ('Regional Data', lambda: self.get_regional_data('SAINC1', '1', 'STATE', year))
        ]

        overall_success = False

        for dataset_name, dataset_func in overview_datasets:
            try:
                dataset_result = dataset_func()
                result["datasets"][dataset_name] = dataset_result

                if dataset_result.get("success"):
                    overall_success = True
                else:
                    result["failed_datasets"].append({
                        "dataset": dataset_name,
                        "error": dataset_result.get("error", "Unknown error")
                    })

            except Exception as e:
                result["failed_datasets"].append({
                    "dataset": dataset_name,
                    "error": str(e)
                })

        result["success"] = overall_success
        return result

    def get_regional_snapshot(self, geo_fips: str = 'USA', year: str = None) -> Dict[str, Any]:
        """Get comprehensive regional economic snapshot"""
        result = {
            "success": True,
            "snapshot_type": "regional_snapshot",
            "geo_fips": geo_fips,
            "year": year or str(datetime.now().year),
            "timestamp": int(datetime.now().timestamp()),
            "datasets": {},
            "failed_datasets": []
        }

        # Define regional datasets to include
        regional_datasets = [
            ('Personal Income', lambda: self.get_regional_data('SAINC1', '1', geo_fips, year)),
            # Line 1 is "All industry total"; line 2 would be private industries only.
            ('GDP by State', lambda: self.get_regional_data('SAGDP2', '1', geo_fips, year)),
            ('Real GDP', lambda: self.get_regional_data('SAGDP9', '1', geo_fips, year))
        ]

        overall_success = False

        for dataset_name, dataset_func in regional_datasets:
            try:
                dataset_result = dataset_func()
                result["datasets"][dataset_name] = dataset_result

                if dataset_result.get("success"):
                    overall_success = True
                else:
                    result["failed_datasets"].append({
                        "dataset": dataset_name,
                        "error": dataset_result.get("error", "Unknown error")
                    })

            except Exception as e:
                result["failed_datasets"].append({
                    "dataset": dataset_name,
                    "error": str(e)
                })

        result["success"] = overall_success
        return result


BILLIONS_USD = "Billions $"


def indicator_unit(name: str) -> str:
    """The unit an INDICATOR_MAP name states: "Nominal GDP (Billions $)" -> "Billions $"."""
    if "Billions" in name:
        return BILLIONS_USD
    if "%" in name:
        return "%"
    return "$ per person" if "per Capita" in name else "Index"


def indicator_value(row: Dict[str, Any], unit: str) -> Optional[float]:
    """
    The value of a NIPA row in `unit`; None for a blank cell. BEA states a dollar level in units of
    10**UNIT_MULT dollars (6 = millions), so an amount in billions has to be scaled.
    """
    text = str(row.get('DataValue') or '').replace(',', '').strip()
    if not text or text in ('...', '---', '(NA)', '(D)', 'n.a.'):
        return None
    value = float(text)
    if unit != BILLIONS_USD:
        return value
    if row.get('UNIT_MULT') in (None, ''):
        raise ValueError("BEA did not state the unit of this table")
    shift = int(row['UNIT_MULT']) - 9
    return value * 10 ** shift if shift >= 0 else value / 10 ** -shift


def main(args=None):
    
    if args is None:
        args = sys.argv[1:]
    """CLI interface for BEA Data Fetcher"""
    if len(args) + 1 < 2:
        print(json.dumps({
            "error": "Usage: python bea_data.py <command> <args>",
            "available_commands": [
                "dataset_list",
                "parameter_list <dataset_name>",
                "parameter_values <dataset_name> <parameter_name>",
                "parameter_values_filtered <dataset_name> <parameter_name> <target_parameter>",
                "nipa <table_name> [frequency] [year]",
                "ni_underlying <table_name> [frequency] [year]",
                "fixed_assets <table_name> [year]",
                "mne <direction> [classification] [year] [country] [industry] [state] [ownership_level] [nonbank_affiliates_only] [get_footnotes]",
                "gdp_by_industry <table_id> [year] [frequency] [industry]",
                "international_transactions [indicator] [area_or_country] [frequency] [year]",
                "international_investment [type_of_investment] [component] [frequency] [year]",
                "input_output <table_id> [year]",
                "underlying_gdp_industry <table_id> [year] [frequency] [industry]",
                "international_services [type_of_service] [trade_direction] [affiliation] [area_or_country] [year]",
                "regional <table_name> [line_code] [geo_fips] [year]",
                "economic_overview [year]",
                "regional_snapshot [geo_fips] [year]"
            ]
        }))
        sys.exit(1)

    command = args[0]
    wrapper = BEAWrapper()

    # Every BEA command calls the API, which needs the UserID: say so before any request, as a
    # handled outcome (exit 0, one JSON line) the terminal can turn into "add key".
    if not wrapper.api_key:
        print(json.dumps(_missing_key(command)))
        return

    try:
        if command == "fetch":
            # Frontend integration command: fetch <indicator_id> <start_date> <end_date>
            if len(args) < 4:
                print(json.dumps({"success": False, "error": "Usage: bea_data.py fetch <indicator_id> <start_date> <end_date>"}))
                sys.exit(1)

            indicator_id = args[1]
            start_date = args[2]  # YYYY-MM-DD
            end_date = args[3]    # YYYY-MM-DD

            # Map indicator IDs to NIPA table + line number
            INDICATOR_MAP = {
                "gdp_growth": {"table": "T10101", "line": "1", "name": "Real GDP Growth (% Change)"},
                "nominal_gdp": {"table": "T10105", "line": "1", "name": "Nominal GDP (Billions $)"},
                "real_gdp": {"table": "T10106", "line": "1", "name": "Real GDP (Chained 2017 $, Billions)"},
                "gdp_deflator": {"table": "T10104", "line": "1", "name": "GDP Price Index"},
                "gdp_price_change": {"table": "T10107", "line": "1", "name": "GDP Price Change (%)"},
                "pce": {"table": "T10105", "line": "2", "name": "Personal Consumption Expenditures (Billions $)"},
                "pce_goods": {"table": "T10105", "line": "3", "name": "PCE Goods (Billions $)"},
                "pce_services": {"table": "T10105", "line": "6", "name": "PCE Services (Billions $)"},
                "gross_investment": {"table": "T10105", "line": "7", "name": "Gross Private Domestic Investment (Billions $)"},
                "fixed_investment": {"table": "T10105", "line": "8", "name": "Fixed Investment (Billions $)"},
                "net_exports": {"table": "T10105", "line": "15", "name": "Net Exports (Billions $)"},
                "exports": {"table": "T10105", "line": "16", "name": "Exports of Goods & Services (Billions $)"},
                "imports": {"table": "T10105", "line": "19", "name": "Imports of Goods & Services (Billions $)"},
                "govt_spending": {"table": "T10105", "line": "22", "name": "Government Spending (Billions $)"},
                "federal_spending": {"table": "T10105", "line": "23", "name": "Federal Government Spending (Billions $)"},
                "defense_spending": {"table": "T10105", "line": "24", "name": "National Defense Spending (Billions $)"},
                "personal_income": {"table": "T20100", "line": "1", "name": "Personal Income (Billions $)"},
                "compensation": {"table": "T20100", "line": "2", "name": "Compensation of Employees (Billions $)"},
                "wages_salaries": {"table": "T20100", "line": "3", "name": "Wages and Salaries (Billions $)"},
                "disposable_income": {"table": "T20100", "line": "27", "name": "Disposable Personal Income (Billions $)"},
                "personal_saving": {"table": "T20100", "line": "34", "name": "Personal Saving (Billions $)"},
                "saving_rate": {"table": "T20100", "line": "35", "name": "Personal Saving Rate (%)"},
                # Table 2.3.7 is the change in PCE prices; 2.3.1 is the change in real PCE (volume).
                "pce_inflation": {"table": "T20307", "line": "1", "name": "PCE Price Index (% Change)"},
                "core_pce_inflation": {"table": "T20307", "line": "25", "name": "Core PCE Price Index (% Change, ex Food & Energy)"},
                "gdp_per_capita": {"table": "T70100", "line": "1", "name": "GDP per Capita (Current $)"},
                "govt_receipts": {"table": "T30100", "line": "1", "name": "Government Current Receipts (Billions $)"},
                "personal_taxes": {"table": "T30100", "line": "3", "name": "Personal Current Taxes (Billions $)"},
                "corporate_taxes": {"table": "T30100", "line": "5", "name": "Taxes on Corporate Income (Billions $)"},
                "current_account": {"table": "T40100", "line": "33", "name": "Current Account Balance (Billions $)"},
                "gross_saving": {"table": "T50100", "line": "1", "name": "Gross Saving (Billions $)"},
                "net_saving": {"table": "T50100", "line": "2", "name": "Net Saving (Billions $)"},
                "gdi": {"table": "T11000", "line": "1", "name": "Gross Domestic Income (Billions $)"},
            }

            if indicator_id not in INDICATOR_MAP:
                print(json.dumps({"success": False, "error": f"Unknown indicator: {indicator_id}", "available": list(INDICATOR_MAP.keys())}))
                sys.exit(1)

            config = INDICATOR_MAP[indicator_id]
            start_year = int(start_date[:4])
            end_year = int(end_date[:4])

            # Build year list
            years = ','.join(str(y) for y in range(start_year, end_year + 1))

            params = {
                'DatasetName': 'NIPA',
                'TableName': config['table'],
                'Frequency': 'A',
                'Year': years,
            }
            result = wrapper._make_request('GetData', params)

            if not result.get('success'):
                print(json.dumps(result))
                sys.exit(1)

            # Filter by LineNumber
            target_line = config['line']
            unit = indicator_unit(config['name'])
            data_points = []
            for row in result.get('data', []):
                if row.get('LineNumber') == target_line:
                    value = indicator_value(row, unit)
                    if value is not None:
                        data_points.append({"date": row.get('TimePeriod', ''), "value": value})

            # Sort by date
            data_points.sort(key=lambda x: x['date'])

            print(json.dumps({
                "success": True,
                "data": data_points,
                "metadata": {
                    "indicator": indicator_id,
                    "indicator_name": config['name'],
                    "country": "United States",
                    "source": "BEA NIPA",
                    "unit": unit,
                    "frequency": "annual",
                    "table": config['table'],
                    "line": config['line'],
                }
            }))
            sys.exit(0)

        elif command == "dataset_list":
            result = wrapper.get_dataset_list()
            print(json.dumps(result, indent=2))

        elif command == "parameter_list":
            if len(args) + 1 < 3:
                print(json.dumps({"error": "Usage: python bea_data.py parameter_list <dataset_name>"}))
                sys.exit(1)

            dataset_name = args[1]
            result = wrapper.get_parameter_list(dataset_name)
            print(json.dumps(result, indent=2))

        elif command == "parameter_values":
            if len(args) + 1 < 4:
                print(json.dumps({"error": "Usage: python bea_data.py parameter_values <dataset_name> <parameter_name>"}))
                sys.exit(1)

            dataset_name = args[1]
            parameter_name = args[2]
            result = wrapper.get_parameter_values(dataset_name, parameter_name)
            print(json.dumps(result, indent=2))

        elif command == "parameter_values_filtered":
            if len(args) + 1 < 5:
                print(json.dumps({"error": "Usage: python bea_data.py parameter_values_filtered <dataset_name> <parameter_name> <target_parameter>"}))
                sys.exit(1)

            dataset_name = args[1]
            parameter_name = args[2]
            target_parameter = args[3]
            result = wrapper.get_parameter_values_filtered(dataset_name, parameter_name, target_parameter)
            print(json.dumps(result, indent=2))

        elif command == "nipa":
            if len(args) + 1 < 3:
                print(json.dumps({"error": "Usage: python bea_data.py nipa <table_name> [frequency] [year]"}))
                sys.exit(1)

            table_name = args[1]
            frequency = args[2] if len(args) + 1 > 3 else 'A'
            year = args[3] if len(args) + 1 > 4 else None
            result = wrapper.get_nipa_data(table_name, frequency, year)
            print(json.dumps(result, indent=2))

        elif command == "ni_underlying":
            if len(args) + 1 < 3:
                print(json.dumps({"error": "Usage: python bea_data.py ni_underlying <table_name> [frequency] [year]"}))
                sys.exit(1)

            table_name = args[1]
            frequency = args[2] if len(args) + 1 > 3 else 'A'
            year = args[3] if len(args) + 1 > 4 else None
            result = wrapper.get_ni_underlying_detail(table_name, frequency, year)
            print(json.dumps(result, indent=2))

        elif command == "fixed_assets":
            if len(args) + 1 < 3:
                print(json.dumps({"error": "Usage: python bea_data.py fixed_assets <table_name> [year]"}))
                sys.exit(1)

            table_name = args[1]
            year = args[2] if len(args) + 1 > 3 else None
            result = wrapper.get_fixed_assets(table_name, year)
            print(json.dumps(result, indent=2))

        elif command == "mne":
            if len(args) + 1 < 3:
                print(json.dumps({"error": "Usage: python bea_data.py mne <direction> [classification] [year] [country] [industry] [state] [ownership_level] [nonbank_affiliates_only] [get_footnotes]"}))
                sys.exit(1)

            direction = args[1]
            classification = args[2] if len(args) + 1 > 3 else 'Country'
            year = args[3] if len(args) + 1 > 4 else None
            country = args[4] if len(args) + 1 > 5 else None
            industry = sys.argv[6] if len(args) + 1 > 6 else None
            state = sys.argv[7] if len(args) + 1 > 7 else None
            ownership_level = sys.argv[8] if len(args) + 1 > 8 else None
            nonbank_affiliates_only = sys.argv[9] if len(args) + 1 > 9 else None
            get_footnotes = sys.argv[10] if len(args) + 1 > 10 else 'No'
            result = wrapper.get_mne_data(None, direction, classification, year, country, industry, state, ownership_level, nonbank_affiliates_only, get_footnotes)
            print(json.dumps(result, indent=2))

        elif command == "gdp_by_industry":
            if len(args) + 1 < 3:
                print(json.dumps({"error": "Usage: python bea_data.py gdp_by_industry <table_id> [year] [frequency] [industry]"}))
                sys.exit(1)

            table_id = args[1]
            year = args[2] if len(args) + 1 > 3 else None
            frequency = args[3] if len(args) + 1 > 4 else 'A'
            industry = args[4] if len(args) + 1 > 5 else 'ALL'
            result = wrapper.get_gdp_by_industry(table_id, year, frequency, industry)
            print(json.dumps(result, indent=2))

        elif command == "international_transactions":
            indicator = args[1] if len(args) + 1 > 2 else None
            area_or_country = args[2] if len(args) + 1 > 3 else 'AllCountries'
            frequency = args[3] if len(args) + 1 > 4 else 'A'
            year = args[4] if len(args) + 1 > 5 else None
            result = wrapper.get_international_transactions(indicator, area_or_country, frequency, year)
            print(json.dumps(result, indent=2))

        elif command == "international_investment":
            type_of_investment = args[1] if len(args) + 1 > 2 else None
            component = args[2] if len(args) + 1 > 3 else None
            frequency = args[3] if len(args) + 1 > 4 else 'A'
            year = args[4] if len(args) + 1 > 5 else None
            result = wrapper.get_international_investment_position(type_of_investment, component, frequency, year)
            print(json.dumps(result, indent=2))

        elif command == "input_output":
            if len(args) + 1 < 3:
                print(json.dumps({"error": "Usage: python bea_data.py input_output <table_id> [year]"}))
                sys.exit(1)

            table_id = args[1]
            year = args[2] if len(args) + 1 > 3 else None
            result = wrapper.get_input_output(table_id, year)
            print(json.dumps(result, indent=2))

        elif command == "underlying_gdp_industry":
            if len(args) + 1 < 3:
                print(json.dumps({"error": "Usage: python bea_data.py underlying_gdp_industry <table_id> [year] [frequency] [industry]"}))
                sys.exit(1)

            table_id = args[1]
            year = args[2] if len(args) + 1 > 3 else None
            frequency = args[3] if len(args) + 1 > 4 else 'A'
            industry = args[4] if len(args) + 1 > 5 else 'ALL'
            result = wrapper.get_underlying_gdp_by_industry(table_id, year, frequency, industry)
            print(json.dumps(result, indent=2))

        elif command == "international_services":
            type_of_service = args[1] if len(args) + 1 > 2 else None
            trade_direction = args[2] if len(args) + 1 > 3 else None
            affiliation = args[3] if len(args) + 1 > 4 else None
            area_or_country = args[4] if len(args) + 1 > 5 else 'AllCountries'
            year = sys.argv[6] if len(args) + 1 > 6 else None
            result = wrapper.get_international_services_trade(type_of_service, trade_direction, affiliation, area_or_country, year)
            print(json.dumps(result, indent=2))

        elif command == "regional":
            if len(args) + 1 < 3:
                print(json.dumps({"error": "Usage: python bea_data.py regional <table_name> [line_code] [geo_fips] [year]"}))
                sys.exit(1)

            table_name = args[1]
            line_code = args[2] if len(args) + 1 > 3 else 'ALL'
            geo_fips = args[3] if len(args) + 1 > 4 else 'STATE'
            year = args[4] if len(args) + 1 > 5 else None
            result = wrapper.get_regional_data(table_name, line_code, geo_fips, year)
            print(json.dumps(result, indent=2))

        elif command == "economic_overview":
            year = args[1] if len(args) + 1 > 2 else None
            result = wrapper.get_economic_overview(year)
            print(json.dumps(result, indent=2))

        elif command == "regional_snapshot":
            geo_fips = args[1] if len(args) + 1 > 2 else 'USA'
            year = args[2] if len(args) + 1 > 3 else None
            result = wrapper.get_regional_snapshot(geo_fips, year)
            print(json.dumps(result, indent=2))

        else:
            print(json.dumps({
                "error": f"Unknown command: {command}",
                "available_commands": [
                    "dataset_list",
                    "parameter_list <dataset_name>",
                    "parameter_values <dataset_name> <parameter_name>",
                    "parameter_values_filtered <dataset_name> <parameter_name> <target_parameter>",
                    "nipa <table_name> [frequency] [year]",
                    "ni_underlying <table_name> [frequency] [year]",
                    "fixed_assets <table_name> [year]",
                    "mne <direction> [classification] [year] [country] [industry] [state] [ownership_level] [nonbank_affiliates_only] [get_footnotes]",
                    "gdp_by_industry <table_id> [year] [frequency] [industry]",
                    "international_transactions [indicator] [area_or_country] [frequency] [year]",
                    "international_investment [type_of_investment] [component] [frequency] [year]",
                    "input_output <table_id> [year]",
                    "underlying_gdp_industry <table_id> [year] [frequency] [industry]",
                    "international_services [type_of_service] [trade_direction] [affiliation] [area_or_country] [year]",
                    "regional <table_name> [line_code] [geo_fips] [year]",
                    "economic_overview [year]",
                    "regional_snapshot [geo_fips] [year]"
                ]
            }))
            sys.exit(1)

    except KeyboardInterrupt:
        print(json.dumps({"error": "Operation cancelled by user"}))
        sys.exit(1)
    except Exception as e:
        print(json.dumps({"error": f"Unexpected error: {str(e)}"}))
        sys.exit(1)


if __name__ == "__main__":
    main()