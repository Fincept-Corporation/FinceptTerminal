"""
US Government Data Fetcher
Modular, fault-tolerant wrapper for US Treasury data based on OpenBB government_us provider
Sources: TreasuryDirect.gov official APIs
Each endpoint works independently with isolated error handling
"""

import sys
import json
import requests
import pandas as pd
from datetime import datetime, timedelta, date
from typing import Dict, Any, Optional, List, Union
from io import StringIO
import re

import fincept_connector as fc

try:
    from random_user_agent.user_agent import UserAgent

    def get_random_agent() -> str:
        """Generate a random user agent for a request."""
        user_agent_rotator = UserAgent(limit=100)
        user_agent = user_agent_rotator.get_random_user_agent()
        return user_agent
except ImportError:
    def get_random_agent() -> str:
        """Fallback user agent if random_user_agent not available."""
        return 'Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/91.0.4472.124 Safari/537.36'

class GovernmentUSError:
    """Error handling wrapper for government data responses"""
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

class GovernmentUSWrapper:
    """Modular US Government data wrapper with fault tolerance"""

    def __init__(self):
        self.session = requests.Session()
        self.session.headers.update({
            'User-Agent': 'Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/91.0.4472.124 Safari/537.36'
        })
        self.treasury_base_url = "https://www.treasurydirect.gov"
        self.treasury_price_url = "https://treasurydirect.gov/GA-FI/FedInvest/securityPriceDetail"

    def _make_request(self, url: str, method: str = 'GET', headers: Optional[Dict] = None,
                     data: Optional[str] = None, params: Optional[Dict] = None) -> Dict[str, Any]:
        """Make HTTP request with comprehensive error handling"""
        try:
            response = self.session.request(
                method=method,
                url=url,
                headers=headers,
                data=data,
                params=params,
                timeout=30
            )
            response.raise_for_status()
            return {"success": True, "data": response}
        except requests.exceptions.Timeout:
            return {"error": "Request timeout", "timeout": True, "status_code": None}
        except requests.exceptions.ConnectionError:
            return {"error": "Connection error", "connection_error": True, "status_code": None}
        except requests.exceptions.HTTPError as e:
            return {"error": f"HTTP error: {e}", "http_error": True, "status_code": response.status_code}
        except requests.exceptions.RequestException as e:
            return {"error": f"Request error: {e}", "request_error": True, "status_code": None}
        except Exception as e:
            return {"error": f"Unexpected error: {e}", "general_error": True, "status_code": None}

    def _parse_csv_response(self, content: str) -> pd.DataFrame:
        """Parse CSV response from Treasury Direct using pandas (like OpenBB)"""
        try:
            if not content:
                raise ValueError("Empty content")

            # The FedInvest CSV used to start with a header row; the current one starts directly with
            # data (CUSIP,TYPE,RATE,...). Reading it with header=0 silently dropped the first
            # security, so only treat line 1 as a header when it actually is one.
            first_line = content.lstrip().split("\n", 1)[0].strip().lower()
            has_header = first_line.startswith("cusip") or first_line.startswith('"cusip')
            results = pd.read_csv(StringIO(content), header=0 if has_header else None)

            # The source's columns are CUSIP, SECURITY TYPE, RATE, MATURITY DATE, CALL DATE, BUY, SELL and
            # END OF DAY. BUY is what an investor pays, never below SELL: the offer, not the bid.
            results.columns = pd.Index([
                "cusip",
                "security_type",
                "rate",
                "maturity_date",
                "call_date",
                "offer",
                "bid",
                "eod_price",
            ])

            return results

        except Exception as e:
            raise ValueError(f"Failed to parse CSV response: {str(e)}")

    # ===== TREASURY PRICES ENDPOINT =====

    def get_treasury_prices(self, target_date: Optional[str] = None,
                           cusip: Optional[str] = None,
                           security_type: Optional[str] = None) -> Dict[str, Any]:
        """
        Get US Treasury prices for a specific date
        Args:
            target_date: Date in YYYY-MM-DD format (default: last business day)
            cusip: Filter by CUSIP
            security_type: Filter by security type (bill, note, bond, tips, frn)
        """
        try:
            # Set default date to last business day if not provided (exact OpenBB logic)
            if not target_date:
                today = date.today()
                last_bd = (
                    today - timedelta(today.weekday() - 4) if today.weekday() > 4 else today
                )
                date_obj = last_bd
            else:
                date_obj = datetime.strptime(target_date, '%Y-%m-%d').date()

            # FedInvest is now a Spring app with CSRF protection: a bare POST of the CSV form (what
            # OpenBB does, and what this script did) is answered with 403 {"error":"Forbidden"}.
            # The real flow is  GET select page (session cookie + _csrf)  ->  POST the date  ->
            # result page (carries a fresh _csrf in its CSV form)  ->  POST the CSV form.
            fedinvest = "https://www.treasurydirect.gov/GA-FI/FedInvest/"
            token_re = r'name="_csrf"\s+value="([^"]+)"'

            page = self._make_request(url=fedinvest + "selectSecurityPriceDate")
            if "error" in page:
                return GovernmentUSError('treasury_prices', page['error'], page.get('status_code')).to_dict()
            m = re.search(token_re, page['data'].text)
            if not m:
                return GovernmentUSError('treasury_prices', 'FedInvest page layout changed (no CSRF token)').to_dict()

            result = self._make_request(
                url=fedinvest + "selectSecurityPriceDate",
                method='POST',
                data={"priceDate": date_obj.strftime("%Y-%m-%d"), "submit": "Show Prices", "_csrf": m.group(1)},
            )
            if "error" in result:
                return GovernmentUSError('treasury_prices', result['error'], result.get('status_code')).to_dict()

            form = re.search(r'id="CSVFormat".*?name="_csrf"\s+value="([^"]+)"', result['data'].text, re.S)
            if not form:
                # The date form is simply re-shown for weekends / holidays / dates not yet published.
                return GovernmentUSError(
                    'treasury_prices',
                    f'No price data available for {date_obj.strftime("%Y-%m-%d")}. '
                    f'Treasury prices are published end-of-day on business days only. '
                    f'Try a previous business day.'
                ).to_dict()

            result = self._make_request(
                url=fedinvest + "securityPriceDetail",
                method='POST',
                data={
                    "priceDateDay": date_obj.day,
                    "priceDateMonth": date_obj.month,
                    "priceDateYear": date_obj.year,
                    "fileType": "csv",
                    "csv": "CSV FORMAT",
                    "_csrf": form.group(1),
                },
            )

            if "error" in result:
                return GovernmentUSError('treasury_prices', result['error'], result.get('status_code')).to_dict()

            response = result['data']
            if response.status_code != 200:
                return GovernmentUSError('treasury_prices', f'HTTP {response.status_code}', response.status_code).to_dict()

            content = response.content.decode("utf-8", errors="replace").strip()
            if content.lstrip().lower().startswith(("<!doctype", "<html")):
                return GovernmentUSError('treasury_prices', 'FedInvest returned an HTML page instead of CSV').to_dict()

            # Check for empty content (no data for this date — weekend, holiday, or not yet published)
            if not content or len(content) < 10:
                return GovernmentUSError(
                    'treasury_prices',
                    f'No price data available for {date_obj.strftime("%Y-%m-%d")}. '
                    f'Treasury prices are published end-of-day on business days only. '
                    f'Try a previous business day.'
                ).to_dict()

            # Parse CSV data using OpenBB method
            try:
                results = self._parse_csv_response(content)

                # Add date column (OpenBB logic)
                results["date"] = date_obj.strftime("%Y-%m-%d")

                # Process date columns exactly like OpenBB
                for col in ["maturity_date", "call_date"]:
                    results[col] = (
                        pd.to_datetime(results[col], format="%m/%d/%Y").dt.strftime("%Y-%m-%d")
                    ).fillna("-").replace("-", None)

                # Apply filters exactly like OpenBB
                if security_type is not None:
                    results = results[
                        results["security_type"].str.contains(security_type, case=False)
                    ]
                if cusip is not None:
                    results = results[results["cusip"] == cusip]

                # FedInvest writes 0 where it has no quote (EOD price is 0 on every row of the
                # current file, bid on some) — a Treasury never trades at 0, so that is "no price".
                def _price(v):
                    if not pd.notna(v):
                        return None
                    try:
                        p = float(v)
                    except (TypeError, ValueError):
                        return None
                    return p if p > 0 else None

                # Convert to list of dictionaries
                standardized_data = []
                for _, row in results.iterrows():
                    standardized_row = {
                        "cusip": row.get('cusip', ''),
                        "security_type": row.get('security_type', ''),
                        "rate": float(row.get('rate', 0)) if pd.notna(row.get('rate')) else None,
                        "maturity_date": row.get('maturity_date'),
                        "call_date": row.get('call_date'),
                        "bid": _price(row.get('bid')),
                        "offer": _price(row.get('offer')),
                        "eod_price": _price(row.get('eod_price')),
                        "date": row.get('date', target_date)
                    }
                    standardized_data.append(standardized_row)

                return {
                    "success": True,
                    "endpoint": "treasury_prices",
                    "date": date_obj.strftime('%Y-%m-%d'),
                    "total_records": len(standardized_data),
                    "filters": {
                        "cusip": cusip,
                        "security_type": security_type
                    },
                    "data": standardized_data,
                    "timestamp": int(datetime.now().timestamp())
                }

            except Exception as e:
                return GovernmentUSError('treasury_prices', f'Failed to parse data: {str(e)}').to_dict()

        except Exception as e:
            return GovernmentUSError('treasury_prices', str(e)).to_dict()

    def _parse_date(self, date_str: Optional[str]) -> Optional[str]:
        """Parse date string to YYYY-MM-DD format"""
        if not date_str or date_str in ['-', '', 'N/A']:
            return None
        try:
            # Try different date formats
            for fmt in ['%m/%d/%Y', '%Y-%m-%d', '%d-%b-%Y']:
                try:
                    parsed = datetime.strptime(date_str, fmt)
                    return parsed.strftime('%Y-%m-%d')
                except ValueError:
                    continue
            return None
        except:
            return None

    # ===== TREASURY AUCTIONS ENDPOINT =====

    # The service returns at most this many auctions per request, and this module that many in one answer.
    AUCTION_PAGE = 250
    AUCTION_LIMIT = 1000

    def _auctions_issued(self, start: Optional[date], end: Optional[date], security_type: Optional[str],
                         limit: int) -> Dict[str, Any]:
        """Auctions by issue date (the date the service filters on), newest first: {"rows", "more"} or {"error"}."""
        rows: List[Dict[str, Any]] = []
        for page in range(max(1, -(-limit // self.AUCTION_PAGE))):
            params = {"pagesize": min(limit, self.AUCTION_PAGE), "pagenum": page, "format": "json"}
            if start:
                params["startDate"] = start.strftime('%m/%d/%Y')
            if end:
                params["endDate"] = end.strftime('%m/%d/%Y')
            if security_type:
                params["type"] = security_type
            result = self._make_request(url=f"{self.treasury_base_url}/TA_WS/securities/search", params=params)
            if "error" in result:
                return result
            try:
                batch = result['data'].json()
            except ValueError as e:
                return {"error": f"Failed to parse JSON response: {e}"}
            if not isinstance(batch, list):
                return {"error": "Invalid JSON response format"}
            rows.extend(batch)
            if len(batch) < params["pagesize"]:
                return {"rows": rows, "more": False}
        return {"rows": rows, "more": True}

    @staticmethod
    def _auction_day(item: Dict[str, Any]) -> str:
        """The day the bids closed. The records carry an empty auctionDate."""
        for key in ("competitiveAuctionCloseDate", "auctionDate", "issueDate"):
            day = str(item.get(key) or "")[:10]
            if day:
                return day
        return ""

    def get_treasury_auctions(self, start_date: Optional[str] = None,
                             end_date: Optional[str] = None,
                             security_type: Optional[str] = None,
                             page_size: Optional[int] = None,
                             page_num: Optional[int] = None) -> Dict[str, Any]:
        """
        Get US Treasury auction data
        Args:
            start_date: First auction day, YYYY-MM-DD or MM/DD/YYYY
            end_date: Last auction day, the same
            security_type: Security type (Bill, Note, Bond, CMB, TIPS, FRN)
            page_size: Number of results per page; without it every auction of the range
                (100 without a range), up to AUCTION_LIMIT
            page_num: Page number, from 1
        """
        try:
            # Security type mapping
            security_mapping = {
                "bill": "Bill",
                "note": "Note",
                "bond": "Bond",
                "cmb": "CMB",
                "tips": "TIPS",
                "frn": "FRN"
            }

            def _day(text, name):
                if not text:
                    return None
                try:
                    return datetime.strptime(text, '%Y-%m-%d' if '-' in text else '%m/%d/%Y').date()
                except ValueError:
                    raise ValueError(f'Invalid {name} format. Use YYYY-MM-DD or MM/DD/YYYY') from None

            first_day = _day(start_date, 'start_date')
            last_day = _day(end_date, 'end_date')

            # Map security type
            mapped_security_type = security_mapping.get(security_type.lower(), security_type) if security_type else None

            page_size = max(int(page_size), 1) if page_size else None
            page_num = max(int(page_num or 1), 1)
            wanted = page_size * page_num if page_size else None
            if not first_day and not last_day:  # the newest ones
                limit = min(wanted or 100, self.AUCTION_LIMIT)
                found = self._auctions_issued(None, None, mapped_security_type, limit)
            else:
                # The service filters by issue date, which is up to two weeks after the auction: the newest
                # auctions of the range were missing, and some from before it were in.
                found = self._auctions_issued(first_day, last_day + timedelta(days=21) if last_day else None,
                                              mapped_security_type, self.AUCTION_LIMIT)
            if "error" in found:
                return GovernmentUSError('treasury_auctions', found['error'], found.get('status_code')).to_dict()

            try:
                json_data = [r for r in found["rows"]
                             if (not first_day or self._auction_day(r) >= first_day.isoformat())
                             and (not last_day or self._auction_day(r) <= last_day.isoformat())]
                json_data.sort(key=self._auction_day, reverse=True)
                available = len(json_data)
                if page_size:
                    json_data = json_data[page_size * (page_num - 1):wanted]
                truncated = found["more"] or (page_size is not None and available > wanted)

                # Convert to DataFrame and process exactly like OpenBB
                data = pd.DataFrame(json_data)
                results = (
                    data.fillna("N/A").replace("", None).replace("N/A", None).to_dict("records")
                )

                # Apply OpenBB's percentage normalization logic
                processed_data = []
                for item in results:
                    processed_item = {}
                    for k, v in item.items():
                        # OpenBB's exact percentage normalization logic
                        if (
                            k.endswith("Rate")
                            or k.endswith("Yield")
                            or k.endswith("Margin")
                            or k.endswith("Percentage")
                            or "spread" in k.lower()
                        ):
                            if v not in ["Yes", "No", None, ""]:
                                processed_item[k] = round(float(v) / 100, 12) if v else None
                            else:
                                processed_item[k] = v if v in ["Yes", "No"] else None
                        elif v in ['', 'N/A', None]:
                            processed_item[k] = None
                        elif k.endswith(('Amount', 'Accepted', 'Tendered', 'Award', 'Holdings')):
                            try:
                                processed_item[k] = int(float(v)) if v else None
                            except (ValueError, TypeError):
                                processed_item[k] = None
                        elif k.endswith(('Price', 'Ratio', 'Factor')):
                            try:
                                processed_item[k] = float(v) if v else None
                            except (ValueError, TypeError):
                                processed_item[k] = None
                        else:
                            processed_item[k] = v

                    processed_data.append(processed_item)

                # The remaining all-numeric text fields (outstanding amounts, accrued interest,
                # days to maturity, bidder breakdowns) become numbers; the CUSIP stays text.
                fc.numeric_columns(processed_data, skip=("cusip",))

                return {
                    "success": True,
                    "endpoint": "treasury_auctions",
                    "page_num": page_num,
                    "page_size": page_size,
                    "total_records": len(processed_data),
                    # More auctions match than are listed here.
                    "truncated": truncated,
                    "filters": {
                        "start_date": start_date,
                        "end_date": end_date,
                        "security_type": security_type
                    },
                    "data": processed_data,
                    "timestamp": int(datetime.now().timestamp())
                }

            except Exception as e:
                return GovernmentUSError('treasury_auctions', f'Failed to process data: {str(e)}').to_dict()

        except Exception as e:
            return GovernmentUSError('treasury_auctions', str(e)).to_dict()

    # ===== COMPOSITE METHODS =====

    def get_comprehensive_treasury_data(self, target_date: Optional[str] = None,
                                       security_type: Optional[str] = None) -> Dict[str, Any]:
        """Get comprehensive treasury data from multiple endpoints"""
        result = {
            "success": True,
            "target_date": target_date or "latest",
            "security_type": security_type,
            "timestamp": int(datetime.now().timestamp()),
            "endpoints": {},
            "failed_endpoints": []
        }

        # Define endpoints to try
        endpoints = [
            ('treasury_prices', lambda: self.get_treasury_prices(target_date=target_date, security_type=security_type)),
            ('treasury_auctions', lambda: self.get_treasury_auctions(security_type=security_type, page_size=10))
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

    def get_treasury_summary(self, target_date: Optional[str] = None) -> Dict[str, Any]:
        """Get a summary of treasury data with key metrics"""
        try:
            prices_result = self.get_treasury_prices(target_date=target_date)

            if not prices_result.get("success"):
                return GovernmentUSError('treasury_summary', f'Failed to get prices: {prices_result.get("error")}').to_dict()

            data = prices_result.get("data", [])

            # Calculate summary statistics
            summary = {
                "success": True,
                "endpoint": "treasury_summary",
                "date": target_date or prices_result.get("date"),
                "total_securities": len(data),
                "security_types": {},
                "yield_summary": {},
                "price_summary": {},
                "by_type": {},
                "note": "yield_summary (coupons) and price_summary cover notes and bonds with a fixed nominal "
                        "coupon. Bills pay none, the coupon of TIPS is a real rate and that of FRNs floats: "
                        "by_type has them each on their own.",
                "timestamp": int(datetime.now().timestamp())
            }

            # Group by security type
            groups: Dict[str, Dict[str, List[float]]] = {}
            security_counts: Dict[str, int] = {}

            for item in data:
                sec_type = item.get('security_type', 'Unknown')
                security_counts[sec_type] = security_counts.get(sec_type, 0) + 1
                group = groups.setdefault(sec_type, {"rate": [], "price": []})

                # 'rate' is the coupon column; bills carry none (0), so they would pin MIN at 0%.
                rate = item.get('rate')
                if rate is not None and rate > 0:
                    group["rate"].append(rate)

                # EOD price when published, else the offer / bid quote; missing quotes are None.
                price = item.get('eod_price') or item.get('offer') or item.get('bid')
                if price is not None:
                    group["price"].append(price)

            summary["security_types"] = security_counts
            nominal = [g for name, g in groups.items() if name.upper().endswith(("NOTE", "BOND"))]
            all_rates = [v for g in nominal for v in g["rate"]]
            all_prices = [v for g in nominal for v in g["price"]]
            for name, g in groups.items():
                row: Dict[str, Any] = {"count": security_counts[name]}
                for key in ("rate", "price"):
                    values = g[key]
                    row[f"min_{key}"] = min(values) if values else None
                    row[f"max_{key}"] = max(values) if values else None
                    row[f"avg_{key}"] = sum(values) / len(values) if values else None
                summary["by_type"][name] = row

            # Calculate yield statistics
            if all_rates:
                summary["yield_summary"] = {
                    "min_rate": min(all_rates),
                    "max_rate": max(all_rates),
                    "avg_rate": sum(all_rates) / len(all_rates),
                    "total_with_rates": len(all_rates)
                }

            # Calculate price statistics
            if all_prices:
                summary["price_summary"] = {
                    "min_price": min(all_prices),
                    "max_price": max(all_prices),
                    "avg_price": sum(all_prices) / len(all_prices),
                    "total_with_prices": len(all_prices)
                }

            return summary

        except Exception as e:
            return GovernmentUSError('treasury_summary', str(e)).to_dict()

# ===== CLI INTERFACE =====

def main():
    if len(sys.argv) < 2:
        print(json.dumps({
            "success": False,
            "error": "Usage: python government_us_data.py <command> <args>",
            "available_commands": [
                "treasury_prices [date] [cusip] [security_type]",
                "treasury_auctions [start_date] [end_date] [security_type] [page_size] [page_num]",
                "comprehensive [date] [security_type]",
                "summary [date]"
            ]
        }))
        sys.exit(1)

    command = sys.argv[1]
    wrapper = GovernmentUSWrapper()

    try:
        if command == "treasury_prices":
            # An empty positional ("") means "not set": the desktop panel passes an empty CUSIP
            # placeholder before the security type, and "" used to filter out every row.
            date_arg = (sys.argv[2] or None) if len(sys.argv) > 2 else None
            cusip_arg = (sys.argv[3] or None) if len(sys.argv) > 3 else None
            security_type_arg = (sys.argv[4] or None) if len(sys.argv) > 4 else None

            result = wrapper.get_treasury_prices(
                target_date=date_arg,
                cusip=cusip_arg,
                security_type=security_type_arg
            )
            print(json.dumps(result, indent=2))

        elif command == "treasury_auctions":
            start_date_arg = sys.argv[2] if len(sys.argv) > 2 else None
            end_date_arg = sys.argv[3] if len(sys.argv) > 3 else None
            security_type_arg = sys.argv[4] if len(sys.argv) > 4 else None
            page_size_arg = int(sys.argv[5]) if len(sys.argv) > 5 and sys.argv[5] else None
            page_num_arg = int(sys.argv[6]) if len(sys.argv) > 6 and sys.argv[6] else None

            result = wrapper.get_treasury_auctions(
                start_date=start_date_arg,
                end_date=end_date_arg,
                security_type=security_type_arg,
                page_size=page_size_arg,
                page_num=page_num_arg
            )
            print(json.dumps(result, indent=2))

        elif command == "comprehensive":
            date_arg = sys.argv[2] if len(sys.argv) > 2 else None
            security_type_arg = sys.argv[3] if len(sys.argv) > 3 else None

            result = wrapper.get_comprehensive_treasury_data(
                target_date=date_arg,
                security_type=security_type_arg
            )
            print(json.dumps(result, indent=2))

        elif command == "summary":
            date_arg = sys.argv[2] if len(sys.argv) > 2 else None

            result = wrapper.get_treasury_summary(target_date=date_arg)
            print(json.dumps(result, indent=2))

        else:
            print(json.dumps({
                "success": False,
                "error": f"Unknown command: {command}",
                "available_commands": [
                    "treasury_prices [date] [cusip] [security_type]",
                    "treasury_auctions [start_date] [end_date] [security_type] [page_size] [page_num]",
                    "comprehensive [date] [security_type]",
                    "summary [date]"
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