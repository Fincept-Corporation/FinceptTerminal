# CFTC (Commodity Futures Trading Commission) Data Wrapper
# Modular, fault-tolerant design - each endpoint works independently
# Focus on Commitment of Traders (COT) reports for market sentiment analysis

import sys
import json
import requests
import pandas as pd
from typing import Dict, Any, List, Optional, Union
from datetime import datetime, timedelta
import traceback
import os

try:
    import fincept_json
except ImportError:  # scripts dir not on sys.path (unusual launcher)
    sys.path.append(os.path.dirname(os.path.abspath(__file__)))
    import fincept_json
import fincept_connector as fc


# The trader classes of each report under the CFTC's own names: key, name, columns with the long and the
# short positions. The classes of one report are not those of another, so they are never merged.
TRADER_CLASSES = {
    "legacy": (
        ("non_commercial", "Non-commercial", "noncomm_positions_long_all", "noncomm_positions_short_all"),
        ("commercial", "Commercial", "comm_positions_long_all", "comm_positions_short_all"),
    ),
    "disaggregated": (
        ("managed_money", "Managed money", "m_money_positions_long_all", "m_money_positions_short_all"),
        ("producer_merchant", "Producers and merchants", "prod_merc_positions_long", "prod_merc_positions_short"),
        ("swap_dealers", "Swap dealers", "swap_positions_long_all", "swap_positions_short_all"),
        ("other_reportables", "Other reportables", "other_rept_positions_long", "other_rept_positions_short"),
    ),
    "tff": (
        ("leveraged_funds", "Leveraged funds", "lev_money_positions_long", "lev_money_positions_short"),
        ("dealers", "Dealers", "dealer_positions_long_all", "dealer_positions_short_all"),
        ("asset_managers", "Asset managers", "asset_mgr_positions_long", "asset_mgr_positions_short"),
        ("other_reportables", "Other reportables", "other_rept_positions_long", "other_rept_positions_short"),
    ),
    "supplemental": (
        ("non_commercial", "Non-commercial excluding index traders",
         "ncomm_postions_long_all_nocit", "ncomm_postions_short_all_nocit"),  # the CFTC's spelling
        ("commercial", "Commercial excluding index traders",
         "comm_positions_long_all_nocit", "comm_positions_short_all_nocit"),
        ("index_traders", "Index traders", "cit_positions_long_all", "cit_positions_short_all"),
    ),
}
_NON_REPORTABLE = ("non_reportable", "Non-reportable", "nonrept_positions_long_all", "nonrept_positions_short_all")

# (hedging class, speculating class) of each report, for the answers with a commercial and a
# non-commercial side
_SIDES = {
    "legacy": ("commercial", "non_commercial"), "disaggregated": ("producer_merchant", "managed_money"),
    "tff": ("dealers", "leveraged_funds"), "supplemental": ("commercial", "non_commercial"),
}


class CFTCError:
    """Custom error class for CFTC API errors"""
    def __init__(self, endpoint: str, error: str, status_code: Optional[int] = None):
        self.endpoint = endpoint
        self.error = error
        self.status_code = status_code
        self.timestamp = int(datetime.now().timestamp())

    def to_dict(self) -> Dict[str, Any]:
        return {
            "endpoint": self.endpoint,
            "error": self.error,
            "status_code": self.status_code,
            "timestamp": self.timestamp,
            "type": "CFTCError"
        }


class CFTCDataWrapper:
    """Modular CFTC data wrapper with fault-tolerant endpoints"""

    def __init__(self, app_token: Optional[str] = None):
        self.base_url = "https://publicreporting.cftc.gov"
        self.app_token = app_token or os.environ.get('CFTC_APP_TOKEN', '')
        self.session = requests.Session()
        self.session.headers.update({
            'User-Agent': 'Fincept Terminal - financial analysis tool (support@finceptterminal.ai)',
            'Accept': 'application/json'
        })

        # Report type mappings
        self.reports_dict = {
            "legacy_futures_only": "6dca-aqww",
            "legacy_combined": "jun7-fc8e",
            "disaggregated_futures_only": "72hh-3qpy",
            "disaggregated_combined": "kh3c-gbw2",
            "tff_futures_only": "gpe5-46if",
            "tff_combined": "yw9f-hn96",
            "supplemental": "4zgm-a668",
        }

        # Report type descriptions
        self.report_descriptions = {
            "legacy": "Legacy reports with commercial, non-commercial and non-reportable classifications",
            "disaggregated": "Disaggregated reports with Producer/Merchant, Swap Dealers, Managed Money classifications",
            "financial": "Traders in Financial Futures (TFF) reports for financial contracts",
            "supplemental": "Supplemental reports for 13 agricultural markets, with index traders shown separately"
        }

        # Sample COT contract codes (curated from the full list)
        self.cot_codes = {
            # Agricultural
            "corn": "002602",
            "wheat": "001602",
            "soybeans": "005602",
            "cotton": "033661",
            "cocoa": "073732",
            "coffee": "083731",
            "sugar": "080732",
            "live_cattle": "057642",
            "lean_hogs": "054642",

            # Energy
            "crude_oil": "067651",
            "natural_gas": "023651",
            "gasoline": "111659",
            "heating_oil": "022651",

            # Metals
            "gold": "088691",
            "silver": "084691",
            "copper": "085692",
            "platinum": "076651",
            "palladium": "075651",

            # Financial
            "euro": "099741",
            "jpy": "097741",
            "british_pound": "096742",
            "swiss_franc": "092741",
            "canadian_dollar": "090741",
            "australian_dollar": "232741",

            # Index Futures
            "s&p_500": "13874A",
            "nasdaq_100": "209742",
            "dow_jones": "124603",
            "nikkei": "240743",
            "vix": "1170E1",

            # Interest Rates
            "treasury_bonds": "020601",
            "treasury_notes_2y": "042601",
            "treasury_notes_5y": "044601",
            "treasury_notes_10y": "043602",
            "fed_funds": "045601",

            # Crypto
            "bitcoin": "133741",
            "ether": "146021",

            # Other
            "us_dollar_index": "098662"
        }

        # Markets of the financial (TFF) report; the disaggregated one covers physical commodities only
        self.financial_codes = {self.cot_codes[k] for k in (
            "euro", "jpy", "british_pound", "swiss_franc", "canadian_dollar", "australian_dollar",
            "s&p_500", "nasdaq_100", "dow_jones", "nikkei", "vix", "treasury_bonds", "treasury_notes_2y",
            "treasury_notes_5y", "treasury_notes_10y", "fed_funds", "bitcoin", "ether", "us_dollar_index")}

        # Common market codes and names for search
        self.market_mappings = {
            "gold": ["GOLD", "088691"],
            "silver": ["SILVER", "084691"],
            "crude": ["CRUDE OIL", "067651"],
            "wti": ["WTI-PHYSICAL", "067651"],
            "brent": ["BRENT LAST DAY", "06765T"],
            "natural_gas": ["NAT GAS NYME", "023651"],
            "corn": ["CORN", "002602"],
            "wheat": ["WHEAT-SRW", "001602"],
            "s&p": ["E-MINI S&P 500", "13874A"],
            "sp500": ["E-MINI S&P 500", "13874A"],
            "nasdaq": ["NASDAQ MINI", "209742"],
            "bitcoin": ["BITCOIN", "133741"],
            "btc": ["BITCOIN", "133741"],
            "ether": ["ETHER CASH SETTLED", "146021"],
            "eth": ["ETHER CASH SETTLED", "146021"],
            "euro": ["EURO FX", "099741"],
            "yen": ["JAPANESE YEN", "097741"],
            "pound": ["BRITISH POUND", "096742"],
            "vix": ["VIX FUTURES", "1170E1"],
            "treasury": ["UST BOND", "020601"],
            "dollar": ["USD INDEX", "098662"]
        }

    def _make_request(self, resource_id: str, params: Dict[str, Any]) -> List[Dict[str, Any]]:
        """Rows of one CFTC dataset; a failure raises with a plain message (never the app token)."""
        # The token travels as a header: in the URL it would be part of every error message
        headers = {"X-App-Token": self.app_token} if self.app_token else {}
        try:
            response = self.session.get(f"{self.base_url}/resource/{resource_id}.json", params=params,
                                        headers=headers, timeout=30)
            response.raise_for_status()
            data = response.json()
        except requests.exceptions.RequestException as e:
            raise RuntimeError(fc.request_error("CFTC", e, "CFTC_APP_TOKEN", self.app_token)) from None
        if isinstance(data, dict):
            raise RuntimeError(f"CFTC API error: {data.get('message') or data.get('error') or 'unexpected answer'}")
        return data

    def _format_date(self, date_str: str) -> str:
        """Format date string to CFTC format (YYYY-MM-DD)"""
        try:
            if not date_str:
                return ""

            # Handle different date formats
            if '-' in date_str:
                # Already in YYYY-MM-DD format
                return date_str
            elif len(date_str) == 8 and date_str.isdigit():
                # Convert YYYYMMDD to YYYY-MM-DD
                return f"{date_str[:4]}-{date_str[4:6]}-{date_str[6:8]}"
            else:
                # Try to parse and format
                date_obj = pd.to_datetime(date_str)
                return date_obj.strftime('%Y-%m-%d')

        except (ValueError, TypeError, AttributeError):
            return date_str

    @staticmethod
    def _contracts(value) -> Optional[int]:
        """A number of contracts; None when the report has none"""
        try:
            return int(str(value).replace(',', ''))
        except ValueError:
            return None

    @staticmethod
    def _report(report_type: str) -> str:
        """Key of a report in TRADER_CLASSES"""
        key = (report_type or "").lower()
        return "tff" if key == "financial" else key

    def _detailed_report(self, identifier: str) -> str:
        """The report with the finest trader classes that covers a market"""
        return "financial" if self._build_search_query(identifier) in self.financial_codes else "disaggregated"

    def _build_search_query(self, identifier: str) -> str:
        """Build search query for CFTC identifier"""
        if not identifier or identifier.lower() == "all":
            return ""

        # Curated identifiers resolve to the exact CFTC contract-market code. A name search
        # ("GOLD") also matches micro/mini variants, which interleave with the main contract
        # on every report date and corrupt "latest report" / net-position calculations.
        identifier_lower = identifier.strip().lower().replace(" ", "_")
        if identifier_lower in self.cot_codes:
            return self.cot_codes[identifier_lower]

        # Check if identifier is in our mappings
        if identifier_lower in self.market_mappings:
            return self.market_mappings[identifier_lower][1]

        # Check if identifier is a 6-digit code
        if identifier.isdigit() and len(identifier) == 6:
            return identifier

        # Otherwise use as wildcard search
        return f"%{identifier}%"

    # COMMITMENT OF TRADERS (COT) ENDPOINTS

    def get_cot_data(self, identifier: str = "all", report_type: str = "legacy",
                     futures_only: bool = False, start_date: Optional[str] = None,
                     end_date: Optional[str] = None, limit: Optional[int] = 1000) -> Dict[str, Any]:
        """Get Commitment of Traders (COT) data"""
        try:
            # Default dates
            if not start_date:
                # COT reports are WEEKLY (as-of Tuesday, published Friday). Default to a year for a
                # specific market; for "all" use two weeks so the window always contains the latest
                # report (a strict 7-day window is empty on most days of the week).
                if identifier and identifier.lower() != "all":
                    start_date = (datetime.now() - timedelta(days=365)).strftime("%Y-%m-%d")
                else:
                    start_date = (datetime.now() - timedelta(days=14)).strftime("%Y-%m-%d")

            if not end_date:
                end_date = datetime.now().strftime("%Y-%m-%d")

            # Format dates
            start_formatted = self._format_date(start_date)
            end_formatted = self._format_date(end_date)

            # Build report type
            report = self._report(report_type)
            report_type_key = report

            # Add futures_only/combined suffix
            if report_type_key != "supplemental":
                if futures_only:
                    report_type_key += "_futures_only"
                else:
                    report_type_key += "_combined"

            # Validate report type
            if report_type_key not in self.reports_dict:
                return {"error": CFTCError("cot_data", f"Invalid report type: {report_type}. Use legacy, disaggregated, "
                                                       "financial or supplemental.").to_dict(), "code": "bad_args"}

            # Build base URL
            resource_id = self.reports_dict[report_type_key]

            # Build the where clause
            where_clause = f"Report_Date_as_YYYY_MM_DD between '{start_formatted}' AND '{end_formatted}'"

            # Add search filter if identifier is provided
            search_query = self._build_search_query(identifier).replace("'", "''")
            if search_query and search_query != "all":
                where_clause += f" AND (UPPER(contract_market_name) like UPPER('{search_query}') OR UPPER(commodity) like UPPER('{search_query}') OR UPPER(cftc_contract_market_code) like UPPER('{search_query}') OR UPPER(commodity_group_name) like UPPER('{search_query}') OR UPPER(commodity_subgroup_name) like UPPER('{search_query}'))"

            # Newest first, so that the limit cuts off the oldest reports and never the latest one
            data = self._make_request(resource_id, {"$limit": limit, "$where": where_clause,
                                                    "$order": "Report_Date_as_YYYY_MM_DD DESC"})

            if not data:
                message = (f"The CFTC's {report_type} report has no positions for '{identifier}' between "
                           f"{start_formatted} and {end_formatted}.")
                if report in ("disaggregated", "supplemental"):
                    message += " It covers commodities only: ask for the 'financial' or the 'legacy' report."
                elif report == "tff":
                    message += " It covers financial markets only: ask for the 'disaggregated' or the 'legacy' report."
                return {"error": CFTCError("cot_data", message).to_dict(), "code": "no_data"}
            truncated = len(data) >= int(limit)
            data.reverse()

            # Process and clean data
            processed_data = []
            for record in data:
                # Clean up record
                clean_record = {}
                for key, value in record.items():
                    # Convert keys to lowercase
                    clean_key = key.lower().replace("__", "_")

                    # Handle different data types
                    if isinstance(value, str):
                        if clean_key == "report_date_as_yyyy_mm_dd":
                            # Clean up date
                            clean_record[clean_key] = value.split("T")[0] if "T" in value else value
                        else:
                            clean_record[clean_key] = value
                    elif value is not None:
                        clean_record[clean_key] = value

                processed_data.append(clean_record)

            # Socrata sends every number as text: positions, open interest and changes become
            # numbers; market/contract codes (cftc_*_code, *_id) stay text.
            fc.numeric_columns(processed_data)

            return {
                "success": True,
                "data": processed_data,
                # what the position columns of this report hold; the last class is the unidentified rest
                "trader_classes": [{"key": key, "name": name, "long": long_column, "short": short_column}
                                   for key, name, long_column, short_column in
                                   TRADER_CLASSES[report] + (_NON_REPORTABLE,)],
                "speculators": _SIDES[report][1],
                "unit": "contracts",
                "note": "Futures only" if futures_only else "Futures and options combined",
                "truncated": truncated,
                "parameters": {
                    "identifier": identifier,
                    "report_type": report_type,
                    "futures_only": futures_only,
                    "start_date": start_formatted,
                    "end_date": end_formatted,
                    "limit": limit
                }
            }

        except Exception as e:
            return {"error": CFTCError("cot_data", str(e)).to_dict()}

    def search_cot_markets(self, query: str) -> Dict[str, Any]:
        """Search the markets of the CFTC's reports by name, commodity or code"""
        try:
            if not query:
                return {"error": CFTCError("cot_search", "Search query is required").to_dict()}

            code = self._build_search_query(query)  # a curated name ("wti") finds its contract
            text = query.strip().replace("'", "''")
            since = (datetime.now() - timedelta(days=60)).strftime("%Y-%m-%d")
            columns = ("cftc_contract_market_code, contract_market_name, market_and_exchange_names, "
                       "commodity_group_name, commodity_subgroup_name")
            rows = self._make_request(self.reports_dict["legacy_combined"], {
                "$select": f"{columns}, max(report_date_as_yyyy_mm_dd) AS last_report, max(open_interest_all) AS oi",
                "$where": f"report_date_as_yyyy_mm_dd > '{since}' AND (UPPER(market_and_exchange_names) like "
                          f"UPPER('%{text}%') OR UPPER(commodity_name) like UPPER('%{text}%') OR "
                          f"UPPER(cftc_contract_market_code) like UPPER('{code.replace(chr(39), chr(39) * 2)}'))",
                "$group": columns, "$order": "oi DESC", "$limit": 200})

            if not rows:
                return {"error": CFTCError("cot_search", f"No markets found for query: {query}").to_dict(),
                        "code": "no_data"}

            keys = {v: k for k, v in reversed(self.cot_codes.items())}
            results = []
            for row in rows:
                market, name = row.get("cftc_contract_market_code", ""), row.get("market_and_exchange_names", "")
                results.append({
                    "search_key": keys.get(market, market),
                    "cftc_code": market,
                    "market_name": name,
                    "category": (row.get("commodity_subgroup_name") or row.get("commodity_group_name") or "").capitalize(),
                    "last_report": str(row.get("last_report", "")).split("T")[0],
                    "description": f"{name} ({market})"
                })

            return {
                "success": True,
                "data": results,
                "parameters": {"query": query}
            }

        except Exception as e:
            return {"error": CFTCError("cot_search", str(e)).to_dict()}

    def get_available_report_types(self) -> Dict[str, Any]:
        """Get information about available COT report types"""
        try:
            report_info = {}

            for report_type, description in self.report_descriptions.items():
                report_info[report_type] = {
                    "description": description,
                    "has_futures_only_option": report_type != "supplemental"
                }

            return {
                "success": True,
                "data": report_info,
                "parameters": {}
            }

        except Exception as e:
            return {"error": CFTCError("available_report_types", str(e)).to_dict()}

    # MARKET SENTIMENT ANALYSIS ENDPOINTS

    def _positions(self, record: Dict[str, Any], report: str) -> List[Dict[str, Any]]:
        """Long, short and net contracts of every trader class of one COT record; a class the record
        has no figures for keeps None"""
        out = []
        for key, name, long_column, short_column in TRADER_CLASSES[report] + (_NON_REPORTABLE,):
            long_, short_ = self._contracts(record.get(long_column)), self._contracts(record.get(short_column))
            known = long_ is not None and short_ is not None
            out.append({"key": key, "name": name, "long": long_, "short": short_,
                        "net": long_ - short_ if known else None})
        return out

    def _latest_reports(self, identifier: str, report_type: Optional[str], days: int, endpoint: str) -> Dict[str, Any]:
        """The newest reports of ONE market, newest first; {"error": ...} otherwise"""
        if not identifier:
            return {"error": CFTCError(endpoint, "Name a market, e.g. gold, crude_oil, euro or a CFTC code").to_dict(),
                    "code": "bad_args"}
        report_type = report_type or self._detailed_report(identifier)
        result = self.get_cot_data(identifier=identifier, report_type=report_type, limit=1000,
                                   start_date=(datetime.now() - timedelta(days=days)).strftime("%Y-%m-%d"))
        if not result.get("success"):
            return result
        rows = result["data"][::-1]
        # A name can match several contracts of a report date: their positions are not one series
        markets = {r.get("cftc_contract_market_code"): r.get("market_and_exchange_names", "") for r in rows}
        if len(markets) > 1:
            listed = "; ".join(f"{code} {name}" for code, name in list(markets.items())[:8])
            return {"error": CFTCError(endpoint, f"'{identifier}' matches {len(markets)} markets. Ask for one of them by "
                                                 f"its code: {listed}{' ...' if len(markets) > 8 else ''}").to_dict(),
                    "code": "bad_args"}
        return {"success": True, "data": rows, "report": self._report(report_type), "report_type": report_type,
                "note": result["note"]}

    @staticmethod
    def _side(classes: List[Dict[str, Any]], key: str) -> Dict[str, Any]:
        return dict(next(c for c in classes if c["key"] == key))

    @staticmethod
    def _direction(value: Optional[float], up: str, down: str, none: str) -> str:
        return "unknown" if value is None else up if value > 0 else down if value < 0 else none

    def analyze_market_sentiment(self, identifier: str, report_type: Optional[str] = None) -> Dict[str, Any]:
        """Analyze market sentiment from COT data"""
        try:
            found = self._latest_reports(identifier, report_type, 90, "market_sentiment")
            if not found.get("success"):
                return found
            cot_data, report = found["data"], found["report"]
            latest_data = cot_data[0]
            previous_data = cot_data[1] if len(cot_data) > 1 else None

            classes = self._positions(latest_data, report)
            open_interest = self._contracts(latest_data.get("open_interest_all"))
            change_in_oi = None
            if previous_data:
                for now, before in zip(classes, self._positions(previous_data, report)):
                    for side in ("long", "short", "net"):
                        if now[side] is not None and before[side] is not None:
                            now[f"{side}_change"] = now[side] - before[side]
                previous_oi = self._contracts(previous_data.get("open_interest_all"))
                if open_interest is not None and previous_oi is not None:
                    change_in_oi = open_interest - previous_oi

            hedgers, speculators = (self._side(classes, key) for key in _SIDES[report])
            rest = self._side(classes, "non_reportable")
            sentiment_analysis = {
                "latest_report": latest_data.get("report_date_as_yyyy_mm_dd"),
                "previous_report": previous_data.get("report_date_as_yyyy_mm_dd") if previous_data else None,
                "market_name": latest_data.get("market_and_exchange_names", ""),
                "open_interest": open_interest,
                "change_in_oi": change_in_oi,
                "commercial_positions": hedgers,
                "non_commercial_positions": speculators,
                "non_reportable_positions": rest,
                "trader_classes": classes,
            }

            if open_interest:
                for name, side in (("commercial", hedgers), ("non_commercial", speculators), ("non_reportable", rest)):
                    if side["long"] is not None:
                        sentiment_analysis[f"{name}_long_pct"] = side["long"] / open_interest * 100

            # Relative to the week before, as every growth rate
            oi_change_pct = None
            if change_in_oi is not None and open_interest - change_in_oi > 0:
                oi_change_pct = change_in_oi / (open_interest - change_in_oi) * 100

            sentiment_analysis["overall_sentiment"] = {
                "commercial_bias": self._direction(hedgers["net"], "bullish", "bearish", "neutral"),
                "non_commercial_bias": self._direction(speculators["net"], "bullish", "bearish", "neutral"),
                "oi_trend": self._direction(change_in_oi, "increasing", "decreasing", "unchanged"),
                "activity_level": ("unknown" if oi_change_pct is None else "high" if abs(oi_change_pct) > 5
                                   else "moderate" if abs(oi_change_pct) > 1 else "low")
            }

            return {
                "success": True,
                "data": sentiment_analysis,
                "unit": "contracts",
                "note": found["note"],
                "parameters": {
                    "identifier": identifier,
                    "report_type": found["report_type"]
                }
            }

        except Exception as e:
            return {"error": CFTCError("market_sentiment", str(e)).to_dict()}

    def get_position_summary(self, identifier: str, report_type: Optional[str] = None) -> Dict[str, Any]:
        """Get summary of current positions for a market"""
        try:
            found = self._latest_reports(identifier, report_type, 30, "position_summary")
            if not found.get("success"):
                return found
            latest_data = found["data"][0]
            open_interest = self._contracts(latest_data.get("open_interest_all"))

            def with_share(position: Dict[str, Any]) -> Dict[str, Any]:
                position["pct_of_oi"] = {
                    side: position[side] / open_interest * 100 if open_interest and position[side] is not None else None
                    for side in ("long", "short")}
                return position

            classes = [with_share(c) for c in self._positions(latest_data, found["report"])]
            hedgers, speculators = (self._side(classes, key) for key in _SIDES[found["report"]])

            # Build position summary
            summary = {
                "report_date": latest_data.get("report_date_as_yyyy_mm_dd"),
                "market_name": latest_data.get("market_and_exchange_names", ""),
                "open_interest": open_interest,
                "positions": {
                    "commercial": hedgers,
                    "non_commercial": speculators,
                    "non_reportable": self._side(classes, "non_reportable")
                },
                "trader_classes": classes
            }

            return {
                "success": True,
                "data": summary,
                "unit": "contracts",
                "note": found["note"],
                "parameters": {
                    "identifier": identifier,
                    "report_type": found["report_type"]
                }
            }

        except Exception as e:
            return {"error": CFTCError("position_summary", str(e)).to_dict()}

    # COMPREHENSIVE DATA ENDPOINTS

    def get_comprehensive_cot_overview(self, identifiers: List[str] = None, report_type: Optional[str] = None) -> Dict[str, Any]:
        """Get comprehensive COT overview for multiple markets"""
        try:
            if not identifiers:
                # Default to major markets
                identifiers = ["gold", "crude_oil", "euro", "s&p_500", "bitcoin"]

            results = {}

            for identifier in identifiers:
                # Get position summary
                summary_result = self.get_position_summary(identifier, report_type)
                results[identifier] = summary_result

                # Get sentiment analysis
                sentiment_result = self.analyze_market_sentiment(identifier, report_type)
                results[f"{identifier}_sentiment"] = sentiment_result

            # Check if we have any successful data
            has_data = any(
                result.get("success") and result.get("data")
                for result in results.values()
            )

            if not has_data:
                return {"error": CFTCError("comprehensive_cot_overview", "No COT data found for any markets").to_dict()}

            return {
                "success": True,
                "data": results,
                "parameters": {
                    "identifiers": identifiers,
                    "report_type": report_type
                }
            }

        except Exception as e:
            return {"error": CFTCError("comprehensive_cot_overview", str(e)).to_dict()}

    def get_cot_historical_trend(self, identifier: str, report_type: Optional[str] = None,
                                period: int = 52) -> Dict[str, Any]:
        """Get historical COT trend data for analysis"""
        try:
            found = self._latest_reports(identifier, report_type, 7 * (period + 1), "cot_historical_trend")
            if not found.get("success"):
                return found

            # The hedging and the speculating class keep the names "commercial" and "non_commercial"
            # in the columns, whatever the report calls them; series_names says who they are
            report = found["report"]
            names = {key: name for key, name, _, _ in TRADER_CLASSES[report] + (_NON_REPORTABLE,)}
            columns = dict(zip(_SIDES[report], ("commercial", "non_commercial")))
            series_names = {"open_interest": "Open interest"}
            for key, name in names.items():
                for side in ("long", "short", "net"):
                    series_names[f"{columns.get(key, key)}_{side}"] = f"{name} {side}"

            trend_data = []
            for record in found["data"][:period][::-1]:
                point = {"date": record.get("report_date_as_yyyy_mm_dd"),
                         "open_interest": self._contracts(record.get("open_interest_all"))}
                for position in self._positions(record, report):
                    for side in ("long", "short", "net"):
                        point[f"{columns.get(position['key'], position['key'])}_{side}"] = position[side]
                trend_data.append(point)

            return {
                "success": True,
                "data": trend_data,
                "series_names": series_names,
                "unit": "contracts",
                "note": found["note"],
                "parameters": {
                    "identifier": identifier,
                    "report_type": found["report_type"],
                    "period": period
                }
            }

        except Exception as e:
            return {"error": CFTCError("cot_historical_trend", str(e)).to_dict()}


def _arg(args, index, default=None):
    """One argument; the default when it is missing or empty."""
    return args[index] if len(args) > index and args[index] else default


def main(args=None):
    
    if args is None:
        args = sys.argv[1:]
    """Main function for CLI interface"""
    if len(args) + 1 < 2:
        print(json.dumps({
            "error": "Usage: python cftc_data.py <command> [args...]",
            "commands": [
                "cot_data [identifier] [report_type] [futures_only] [start_date] [end_date] [limit]",
                "search_cot_markets [query]",
                "available_report_types",
                "market_sentiment [identifier] [report_type]",
                "position_summary [identifier] [report_type]",
                "comprehensive_cot_overview [identifiers] [report_type]",
                "cot_historical_trend [identifier] [report_type] [period]"
            ],
            "report_types": "legacy, disaggregated (commodities), financial (TFF) or supplemental; empty: the detailed "
                            "report of the market",
            "note": "CFTC app token optional but recommended for rate limiting. Set CFTC_APP_TOKEN environment variable.",
            "identifier_examples": ["all", "gold", "crude_oil", "euro", "bitcoin", "002602", "088691"]
        }))
        sys.exit(1)

    command = args[0]
    wrapper = CFTCDataWrapper()

    try:
        if command == "cot_data":
            identifier = _arg(args, 1, "all")
            report_type = _arg(args, 2, "legacy")
            futures_only = _arg(args, 3, "false").lower() == "true"
            start_date = _arg(args, 4)
            end_date = _arg(args, 5)
            limit = int(_arg(args, 6) or 1000)
            result = wrapper.get_cot_data(identifier, report_type, futures_only, start_date, end_date, limit)

        elif command == "search_cot_markets":
            query = _arg(args, 1)
            result = wrapper.search_cot_markets(query)

        elif command == "available_report_types":
            result = wrapper.get_available_report_types()

        elif command == "market_sentiment":
            identifier = _arg(args, 1)
            report_type = _arg(args, 2)
            result = wrapper.analyze_market_sentiment(identifier, report_type)

        elif command == "position_summary":
            identifier = _arg(args, 1)
            report_type = _arg(args, 2)
            result = wrapper.get_position_summary(identifier, report_type)

        elif command == "comprehensive_cot_overview":
            identifiers_str = _arg(args, 1)
            identifiers = identifiers_str.split(',') if identifiers_str else None
            report_type = _arg(args, 2)
            result = wrapper.get_comprehensive_cot_overview(identifiers, report_type)

        elif command == "cot_historical_trend":
            identifier = _arg(args, 1)
            report_type = _arg(args, 2)
            period = int(_arg(args, 3) or 52)
            result = wrapper.get_cot_historical_trend(identifier, report_type, period)

        else:
            result = {"error": CFTCError(command, f"Unknown command: {command}").to_dict()}

        # fincept_json: a non-finite number prints null, never the bare NaN token that makes
        # the terminal discard the whole payload.
        print(fincept_json.dumps(result, indent=2, ensure_ascii=True))

    except Exception as e:
        print(json.dumps({"error": CFTCError(command, str(e)).to_dict()}, indent=2))


if __name__ == "__main__":
    main()