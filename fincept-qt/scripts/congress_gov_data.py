"""
Congress.gov Data Fetcher
Modular, fault-tolerant wrapper for US Congressional data based on OpenBB congress_gov provider
Sources: Congress.gov API
Each endpoint works independently with isolated error handling
"""

import os
import sys
import json
import requests
import asyncio
import base64
from datetime import datetime, timedelta, date
from typing import Dict, Any, Optional, List, Union
from io import BytesIO
import re
import math

try:
    import fincept_connector as fc
except ImportError:  # scripts dir not on sys.path (unusual launcher)
    sys.path.append(os.path.dirname(os.path.abspath(__file__)))
    import fincept_connector as fc

# Congress.gov API Constants
BASE_URL = "https://api.congress.gov/v3/"
SIGNUP_URL = "https://api.congress.gov/sign-up/"


def _gateway_code(response) -> str:
    """The api.data.gov error code of a refused request ("API_KEY_INVALID", "OVER_RATE_LIMIT"), or ""."""
    try:
        err = (response.json() or {}).get("error")
        return str(err.get("code") or "") if isinstance(err, dict) else ""
    except Exception:
        return ""
BILL_TYPES = ["hr", "s", "hjres", "sjres", "hconres", "sconres", "hres", "sres"]

BILL_TYPE_OPTIONS = [
    {"label": "House Bill", "value": "hr"},
    {"label": "Senate Bill", "value": "s"},
    {"label": "House Joint Resolution", "value": "hjres"},
    {"label": "Senate Joint Resolution", "value": "sjres"},
    {"label": "House Concurrent Resolution", "value": "hconres"},
    {"label": "Senate Concurrent Resolution", "value": "sconres"},
    {"label": "House Simple Resolution", "value": "hres"},
    {"label": "Senate Simple Resolution", "value": "sres"},
]

# What an upstream failure says the user can do about it - "code" (missing_key / auth_failed /
# rate_limited, see fincept_connector.ERROR_CODES), the key to fix ("env_key"), where to get one
# ("docs_url") and how long to wait ("retry_after_s"). A wrapped error keeps them: without them a bad
# key read as a generic failure and the terminal could not offer "add key" or a retry time.
_ERROR_DETAIL_KEYS = ("code", "env_key", "docs_url", "retry_after_s")


class CongressGovError:
    """Error handling wrapper for Congress.gov API responses"""
    def __init__(self, endpoint: str, error: str, status_code: Optional[int] = None,
                 upstream: Optional[Dict[str, Any]] = None):
        self.endpoint = endpoint
        self.error = error
        self.status_code = status_code
        self.timestamp = int(datetime.now().timestamp())
        self.details = {k: upstream[k] for k in _ERROR_DETAIL_KEYS
                        if isinstance(upstream, dict) and upstream.get(k) is not None}

    @classmethod
    def from_result(cls, endpoint: str, result: Dict[str, Any]) -> "CongressGovError":
        """Wrap a failed _make_request() / public-method result, keeping its code, env_key, docs_url
        and retry_after_s."""
        return cls(endpoint, result.get("error", "Unknown error"), result.get("status_code"), result)

    def to_dict(self) -> Dict[str, Any]:
        out = {
            "success": False,
            "error": self.error,
            "endpoint": self.endpoint,
            "status_code": self.status_code,
            "timestamp": self.timestamp
        }
        out.update(self.details)
        return out

class CongressGovWrapper:
    """Modular Congress.gov API wrapper with fault tolerance"""

    def __init__(self, api_key: Optional[str] = None):
        self.api_key = api_key or os.environ.get('CONGRESS_GOV_API_KEY', '')
        self.session = requests.Session()
        self.session.headers.update({
            'User-Agent': 'Fincept-Terminal/1.0',
            'Accept': 'application/json'
        })

    def _make_request(self, url: str, method: str = 'GET', params: Optional[Dict] = None) -> Dict[str, Any]:
        """Make HTTP request with comprehensive error handling"""
        try:
            if not self.api_key:
                out = fc.missing_key("Congress.gov", SIGNUP_URL, "CONGRESS_GOV_API_KEY")
                out["api_key_required"] = True
                return out

            # Add API key to URL
            if '?' in url:
                url += f"&api_key={self.api_key}"
            else:
                url += f"?api_key={self.api_key}"

            response = self.session.request(method=method, url=url, params=params, timeout=30)
            response.raise_for_status()

            try:
                data = response.json()
                return {"success": True, "data": data}
            except json.JSONDecodeError:
                return {"error": "Invalid JSON response", "json_error": True}

        except requests.exceptions.Timeout:
            return {"error": "Request timeout", "timeout": True, "status_code": None}
        except requests.exceptions.ConnectionError:
            return {"error": "Connection error", "connection_error": True, "status_code": None}
        except requests.exceptions.HTTPError as e:
            # api.data.gov (the gateway in front of Congress.gov) answers a wrong, disabled or
            # missing key with HTTP 403 (body code API_KEY_INVALID / API_KEY_DISABLED ...) and only
            # the rate limit with 429 (OVER_RATE_LIMIT). 403 used to be reported as "Rate limit
            # exceeded", so a bad key read as "wait a minute".
            if response.status_code in (401, 403) and _gateway_code(response) != "OVER_RATE_LIMIT":
                return {"error": fc.http_error("Congress.gov", response, "CONGRESS_GOV_API_KEY", self.api_key),
                        "code": "auth_failed", "env_key": "CONGRESS_GOV_API_KEY", "docs_url": SIGNUP_URL,
                        "auth_error": True, "status_code": response.status_code}
            elif response.status_code in (403, 429):
                out = {"error": "Congress.gov is rate-limiting requests (HTTP %d) - wait a minute and try again"
                                % response.status_code,
                       "code": "rate_limited", "rate_limit_error": True, "status_code": response.status_code}
                retry = response.headers.get("Retry-After", "")
                if retry.isdigit():
                    out["retry_after_s"] = int(retry)
                return out
            elif response.status_code == 404:
                return {"error": "Resource not found", "not_found": True, "status_code": response.status_code}
            else:
                return {"error": f"HTTP error: {e}", "http_error": True, "status_code": response.status_code}
        except requests.exceptions.RequestException as e:
            return {"error": f"Request error: {e}", "request_error": True, "status_code": None}
        except Exception as e:
            return {"error": f"Unexpected error: {e}", "general_error": True, "status_code": None}

    def _year_to_congress(self, year: int) -> int:
        """Map a year (1935-present) to the corresponding U.S. Congress number."""
        if year < 1935:
            raise ValueError("Year must be 1935 or later.")
        # 74th Congress started in 1935
        congress_number = 74 + ((year - 1935) // 2)
        return congress_number

    def _get_congress_from_params(self, start_date: Optional[str] = None,
                                end_date: Optional[str] = None,
                                congress: Optional[int] = None) -> int:
        """Determine congress number from various parameters"""
        if congress:
            return congress

        current_year = datetime.now().year
        current_congress = self._year_to_congress(current_year)

        if start_date and not end_date:
            try:
                start_year = datetime.fromisoformat(start_date).year
                return self._year_to_congress(start_year)
            except:
                return current_congress
        elif end_date and not start_date:
            try:
                end_year = datetime.fromisoformat(end_date).year
                return self._year_to_congress(end_year)
            except:
                return current_congress
        else:
            return current_congress

    # ===== CONGRESS BILLS ENDPOINT =====

    def get_congress_bills(self, congress: Optional[int] = None,
                          bill_type: Optional[str] = None,
                          start_date: Optional[str] = None,
                          end_date: Optional[str] = None,
                          limit: Optional[int] = None,
                          offset: Optional[int] = 0,
                          sort_by: str = "desc",
                          get_all: bool = False) -> Dict[str, Any]:
        """
        Get US Congressional bills

        Args:
            congress: Congress number (e.g., 118 for 118th Congress)
            bill_type: Bill type (hr, s, hjres, sjres, hconres, sconres, hres, sres)
            start_date: Start date in ISO format (YYYY-MM-DD)
            end_date: End date in ISO format (YYYY-MM-DD)
            limit: Maximum number of bills to return (default 100, max 250)
            offset: Number of results to skip
            sort_by: Sort order (asc/desc)
            get_all: If True, fetch all bills (ignores limit)
        """
        try:
            if bill_type and bill_type not in BILL_TYPES:
                return CongressGovError('congress_bills', f'Invalid bill_type: {bill_type}. Must be one of: {", ".join(BILL_TYPES)}').to_dict()

            # Determine congress number
            congress_num = self._get_congress_from_params(start_date, end_date, congress)

            # Build URL
            if bill_type:
                url = f"{BASE_URL}bill/{congress_num}/{bill_type}"
            else:
                url = f"{BASE_URL}bill/{congress_num}"

            # Build query parameters
            params = []

            if start_date:
                params.append(f"fromDateTime={start_date}T00:00:00Z")
            if end_date:
                params.append(f"toDateTime={end_date}T23:59:59Z")

            if get_all and bill_type and congress_num:
                # Fetch all bills for this type and congress
                return self._get_all_bills_by_type(congress_num, bill_type, start_date, end_date)

            limit_value = limit if limit is not None else 100
            if limit_value > 250:
                limit_value = 250

            params.append(f"limit={limit_value}")
            params.append(f"offset={offset}")
            params.append(f"sort=updateDate+{sort_by}")
            params.append("format=json")

            if params:
                url += "?" + "&".join(params)

            result = self._make_request(url)

            if "error" in result:
                return CongressGovError.from_result('congress_bills', result).to_dict()

            data = result.get('data', {})
            bills = data.get('bills', [])

            # Transform bills data
            transformed_bills = []
            for bill in bills:
                latest_action = bill.get('latestAction', {})
                transformed_bill = {
                    "congress": bill.get('congress'),
                    "bill_type": bill.get('type'),
                    "bill_number": bill.get('number'),
                    "bill_url": bill.get('url'),
                    "title": bill.get('title'),
                    "origin_chamber": bill.get('originChamber'),
                    "origin_chamber_code": bill.get('originChamberCode'),
                    "update_date": bill.get('updateDate'),
                    "update_date_including_text": bill.get('updateDateIncludingText'),
                    "latest_action_date": latest_action.get('actionDate'),
                    "latest_action": latest_action.get('text')
                }
                transformed_bills.append(transformed_bill)

            pagination = data.get('pagination', {}) or {}
            # pagination.count is how many bills match; len(transformed_bills) is only this page.
            try:
                total_matching = int(pagination.get('count', len(transformed_bills)))
            except (TypeError, ValueError):
                total_matching = len(transformed_bills)

            return {
                "success": True,
                "endpoint": "congress_bills",
                "congress": congress_num,
                "filters": {
                    "bill_type": bill_type,
                    "start_date": start_date,
                    "end_date": end_date,
                    "limit": limit_value,
                    "offset": offset,
                    "sort_by": sort_by,
                    "get_all": get_all
                },
                "total_bills": total_matching,
                "returned_bills": len(transformed_bills),
                "pagination": pagination,
                "bills": transformed_bills,
                "timestamp": int(datetime.now().timestamp())
            }

        except Exception as e:
            return CongressGovError('congress_bills', str(e)).to_dict()

    def _get_all_bills_by_type(self, congress: int, bill_type: str,
                             start_date: Optional[str] = None,
                             end_date: Optional[str] = None) -> Dict[str, Any]:
        """Fetch all bills of a specific type for a given congress"""
        try:
            all_bills = []
            limit = 250  # Max per request
            offset = 0
            total_fetched = 0
            matching = None  # how many the API says there are
            stopped = None

            while True:
                # Build URL for pagination
                url = f"{BASE_URL}bill/{congress}/{bill_type}"
                params = []

                if start_date:
                    params.append(f"fromDateTime={start_date}T00:00:00Z")
                if end_date:
                    params.append(f"toDateTime={end_date}T23:59:59Z")

                params.append(f"limit={limit}")
                params.append(f"offset={offset}")
                params.append("sort=updateDate+desc")
                params.append("format=json")

                if params:
                    url += "?" + "&".join(params)

                result = self._make_request(url)

                if "error" in result:
                    if total_fetched == 0:
                        return CongressGovError.from_result('congress_bills', result).to_dict()
                    stopped = str(result["error"])
                    break

                data = result.get('data', {})
                bills = data.get('bills', [])

                if not bills:
                    break

                # Transform bills
                for bill in bills:
                    latest_action = bill.get('latestAction', {})
                    transformed_bill = {
                        "congress": bill.get('congress'),
                        "bill_type": bill.get('type'),
                        "bill_number": bill.get('number'),
                        "bill_url": bill.get('url'),
                        "title": bill.get('title'),
                        "origin_chamber": bill.get('originChamber'),
                        "origin_chamber_code": bill.get('originChamberCode'),
                        "update_date": bill.get('updateDate'),
                        "update_date_including_text": bill.get('updateDateIncludingText'),
                        "latest_action_date": latest_action.get('actionDate'),
                        "latest_action": latest_action.get('text')
                    }
                    all_bills.append(transformed_bill)

                total_fetched += len(bills)

                # Check if we have all bills
                pagination = data.get('pagination', {})
                count = pagination.get('count', 0)
                matching = count or matching

                if total_fetched >= count or len(bills) < limit:
                    break

                offset += limit

            answer = {
                "success": True,
                "endpoint": "congress_bills",
                "congress": congress,
                "bill_type": bill_type,
                "total_bills": max(matching or 0, len(all_bills)),
                "returned_bills": len(all_bills),
                "bills": all_bills,
                "timestamp": int(datetime.now().timestamp())
            }
            if stopped:
                answer["note"] = (f"Only the {len(all_bills)} most recently updated bills: "
                                  f"reading the rest failed ({stopped})")
            return answer

        except Exception as e:
            return CongressGovError('congress_bills', str(e)).to_dict()

    # ===== BILL INFO ENDPOINT =====

    def get_bill_info(self, bill_url: str) -> Dict[str, Any]:
        """
        Get detailed information about a specific bill

        Args:
            bill_url: Bill URL or bill identifier (e.g., "119/s/1947" or full URL)
        """
        try:
            # Normalize bill URL
            if bill_url[0].isdigit() or (bill_url[0] == "/" and len(bill_url) > 1 and bill_url[1].isdigit()):
                # Bill identifier provided (e.g., "119/s/1947")
                clean_identifier = bill_url[1:] if bill_url[0] == '/' else bill_url
                url = f"{BASE_URL}bill/{clean_identifier}?format=json"
            elif not bill_url.startswith(BASE_URL):
                # Relative URL provided
                url = f"{BASE_URL}bill/{bill_url}?format=json"
            else:
                # Full URL provided
                url = bill_url if '?' in bill_url else f"{bill_url}?format=json"

            # Get base bill info
            result = self._make_request(url)

            if "error" in result:
                return CongressGovError.from_result('bill_info', result).to_dict()

            data = result.get('data', {})
            bill_data = data.get('bill', {})

            if not bill_data:
                return CongressGovError('bill_info', 'Bill not found', 404).to_dict()

            # Fetch additional related data
            additional_data = {}

            # Fetch cosponsors
            cosponsors_data = bill_data.get('cosponsors', {})
            if cosponsors_data.get('count', 0) > 0:
                cosponsors_url = cosponsors_data.get('url', '')
                cosponsors_result = self._make_request(cosponsors_url)
                if cosponsors_result.get('success'):
                    additional_data['cosponsors'] = cosponsors_result['data'].get('cosponsors', [])

            # Fetch subjects
            subjects_data = bill_data.get('subjects', {})
            if subjects_data.get('count', 0) > 0:
                subjects_url = subjects_data.get('url', '')
                subjects_result = self._make_request(subjects_url)
                if subjects_result.get('success'):
                    additional_data['subjects'] = subjects_result['data'].get('subjects', {}).get('legislativeSubjects', [])

            # Fetch summaries
            summaries_data = bill_data.get('summaries', {})
            if summaries_data.get('count', 0) > 0:
                summaries_url = summaries_data.get('url', '')
                summaries_result = self._make_request(summaries_url)
                if summaries_result.get('success'):
                    additional_data['summaries'] = summaries_result['data'].get('summaries', [])

            # Fetch committees
            committees_data = bill_data.get('committees', {})
            if committees_data.get('count', 0) > 0:
                committees_url = committees_data.get('url', '')
                committees_result = self._make_request(committees_url)
                if committees_result.get('success'):
                    additional_data['committees'] = committees_result['data'].get('committees', [])

            # Fetch actions
            actions_data = bill_data.get('actions', {})
            if actions_data.get('count', 0) > 0:
                actions_url = actions_data.get('url', '')
                actions_result = self._make_request(actions_url)
                if actions_result.get('success'):
                    additional_data['actions'] = actions_result['data'].get('actions', [])

            # Fetch titles
            titles_data = bill_data.get('titles', {})
            if titles_data.get('count', 0) > 0:
                titles_url = titles_data.get('url', '')
                titles_result = self._make_request(titles_url)
                if titles_result.get('success'):
                    additional_data['titles'] = titles_result['data'].get('titles', [])

            # Merge additional data
            bill_data.update(additional_data)

            # Generate markdown content
            markdown_content = self._generate_bill_markdown(bill_data)

            return {
                "success": True,
                "endpoint": "bill_info",
                "bill_url": url,
                "bill_data": bill_data,
                "markdown_content": markdown_content,
                "timestamp": int(datetime.now().timestamp())
            }

        except Exception as e:
            return CongressGovError('bill_info', str(e)).to_dict()

    def _generate_bill_markdown(self, bill_data: Dict[str, Any]) -> str:
        """Generate markdown content for bill info.

        Sub-resources (cosponsors, summaries, actions, ...) are lists only when their follow-up
        request succeeded; otherwise they are still the API's {count, url} stub and are skipped.
        Returns "" on failure so the caller's own summary is shown instead of an error string.
        """
        def items(key: str) -> List[Dict[str, Any]]:
            value = bill_data.get(key)
            return [v for v in value if isinstance(v, dict)] if isinstance(value, list) else []

        try:
            title = bill_data.get('title', 'Unknown Title')
            congress = bill_data.get('congress', 'Unknown')
            number = bill_data.get('number', 'Unknown')
            bill_type = bill_data.get('type', 'Unknown')
            chamber = bill_data.get('originChamber', 'Unknown')
            introduced_date = bill_data.get('introducedDate', 'Unknown')
            update_date = bill_data.get('updateDate', 'Unknown')

            latest_action = bill_data.get('latestAction') or {}
            latest_action_date = latest_action.get('actionDate', 'Unknown')
            latest_action_text = latest_action.get('text', 'No action taken')

            markdown = f"""# {title}

## Basic Information
- **Congress**: {congress}
- **Bill Number**: {number}
- **Type**: {bill_type}
- **Chamber**: {chamber}
- **Introduced**: {introduced_date}
- **Last Updated**: {update_date}
- **Latest Action**: {latest_action_date} - {latest_action_text}
"""

            # Policy Area
            policy_area = (bill_data.get('policyArea') or {}).get('name', '')
            if policy_area:
                markdown += f"- **Policy Area**: {policy_area}\n"

            # Sponsors
            sponsors = items('sponsors')
            if sponsors:
                markdown += "\n## Sponsors\n\n"
                for sponsor in sponsors:
                    sponsor_name = sponsor.get('fullName', 'Unknown')
                    markdown += f"- **{sponsor_name}**\n"

            # Cosponsors
            cosponsors = items('cosponsors')
            if cosponsors:
                markdown += "\n## Cosponsors\n\n"
                for cosponsor in cosponsors:
                    cosponsor_name = cosponsor.get('fullName', 'Unknown')
                    is_original = cosponsor.get('isOriginalCosponsor', False)
                    sponsorship_date = cosponsor.get('sponsorshipDate', 'Unknown')
                    if is_original:
                        cosponsor_name += " (Original Cosponsor)"
                    markdown += f"- **{cosponsor_name}** ({sponsorship_date})\n"

            # Summaries
            summaries = items('summaries')
            if summaries:
                markdown += "\n## Summaries\n\n"
                for summary in summaries:
                    summary_text = self._html_to_markdown(summary.get('text', ''))
                    markdown += f"{summary_text}\n\n"

            # Actions
            actions = items('actions')
            if actions:
                markdown += "\n## Actions\n\n"
                for action in actions:
                    action_date = action.get('actionDate', 'Unknown')
                    action_text = action.get('text', 'Unknown')
                    action_type = action.get('type', 'Unknown')
                    markdown += f"- **{action_date}**: ({action_type})\n  - {action_text}\n"

            return markdown

        except Exception as e:
            print(f"congress_gov_data: bill markdown failed: {e}", file=sys.stderr)
            return ""

    def _html_to_markdown(self, html_text: str) -> str:
        """Convert HTML to Markdown"""
        if not html_text:
            return ""

        try:
            # Simple HTML to Markdown conversion
            text = re.sub(r'<[^>]+>', '', html_text)  # Remove HTML tags
            text = re.sub(r'\s+', ' ', text).strip()  # Clean up whitespace
            return text
        except:
            return html_text

    # ===== BILL TEXT ENDPOINT =====

    def get_bill_text(self, bill_url: str) -> Dict[str, Any]:
        """
        Get available text versions for a bill

        Args:
            bill_url: Bill URL
        """
        try:
            # Build text endpoint URL
            if '?' in bill_url:
                text_url = bill_url.replace('?', '/text?')
            else:
                text_url = f"{bill_url.rstrip('/')}/text?format=json"

            result = self._make_request(text_url)

            if "error" in result:
                return CongressGovError.from_result('bill_text', result).to_dict()

            data = result.get('data', {})
            text_versions = data.get('textVersions', [])

            if not text_versions:
                return {
                    "success": True,
                    "endpoint": "bill_text",
                    "bill_url": bill_url,
                    "message": "No text available for this bill currently.",
                    "text_versions": [],
                    "timestamp": int(datetime.now().timestamp())
                }

            # Process text versions
            processed_versions = []
            for version in text_versions:
                processed_version = {
                    "version_type": version.get('type', ''),
                    "version_date": version.get('date', ''),
                    "formats": {}
                }

                formats = version.get('formats', [])
                for fmt in formats:
                    doc_type = fmt.get('type', '').replace('Formatted ', '').lower()
                    doc_url = fmt.get('url', '')
                    processed_version['formats'][doc_type] = doc_url

                processed_versions.append(processed_version)

            return {
                "success": True,
                "endpoint": "bill_text",
                "bill_url": bill_url,
                "text_versions": processed_versions,
                "timestamp": int(datetime.now().timestamp())
            }

        except Exception as e:
            return CongressGovError('bill_text', str(e)).to_dict()

    def download_bill_text(self, text_url: str) -> Dict[str, Any]:
        """
        Download bill text document

        Args:
            text_url: Direct URL to bill text document
        """
        try:
            if "congress.gov" not in text_url:
                return CongressGovError('download_bill_text', f'Invalid URL: {text_url}. Must be a valid Congress.gov URL.').to_dict()

            # Download the document
            response = self.session.get(text_url, timeout=30)
            response.raise_for_status()

            filename = text_url.split("/")[-1]
            content_type = response.headers.get('content-type', '')

            if 'pdf' in content_type.lower() or filename.lower().endswith('.pdf'):
                # PDF content
                pdf_content = base64.b64encode(response.content).decode('utf-8')
                return {
                    "success": True,
                    "endpoint": "download_bill_text",
                    "content": pdf_content,
                    "filename": filename,
                    "data_format": {
                        "data_type": "pdf",
                        "filename": filename
                    },
                    "timestamp": int(datetime.now().timestamp())
                }
            else:
                # Text content
                text_content = response.text
                return {
                    "success": True,
                    "endpoint": "download_bill_text",
                    "content": text_content,
                    "filename": filename,
                    "data_format": {
                        "data_type": "text",
                        "filename": filename
                    },
                    "timestamp": int(datetime.now().timestamp())
                }

        except Exception as e:
            return CongressGovError('download_bill_text', str(e)).to_dict()

    # ===== COMPOSITE METHODS =====

    def get_comprehensive_bill_data(self, bill_url: str) -> Dict[str, Any]:
        """Get comprehensive data for a bill from multiple endpoints"""
        result = {
            "success": True,
            "bill_url": bill_url,
            "timestamp": int(datetime.now().timestamp()),
            "endpoints": {},
            "failed_endpoints": []
        }

        # Define endpoints to try
        endpoints = [
            ('bill_info', lambda: self.get_bill_info(bill_url)),
            ('bill_text', lambda: self.get_bill_text(bill_url))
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
        if not overall_success and result["failed_endpoints"]:
            # Nothing worked: say why at the top, with what the first failure says to do about it.
            first = result["endpoints"].get(result["failed_endpoints"][0]["endpoint"]) or {}
            result["error"] = result["failed_endpoints"][0]["error"]
            result.update(CongressGovError.from_result("comprehensive", first).details)
        return result

    def get_bill_summary_by_congress(self, congress: Optional[int] = None,
                                    limit: int = 5) -> Dict[str, Any]:
        """Get a summary of bills by type for a given congress.

        The count per type is the API's pagination count (all matching bills); only the latest
        `limit` bills are fetched, since only the top 5 are kept.
        """
        try:
            if not self.api_key:
                return CongressGovError.from_result(
                    'bill_summary', fc.missing_key("Congress.gov", SIGNUP_URL, "CONGRESS_GOV_API_KEY")).to_dict()

            if not congress:
                congress = self._year_to_congress(datetime.now().year)

            result = {
                "success": True,
                "endpoint": "bill_summary",
                "congress": congress,
                "bill_types": {},
                "timestamp": int(datetime.now().timestamp())
            }

            total_bills = 0
            first_failure = None  # the first failed type's whole result (code, env_key, retry_after_s)

            for bill_type in BILL_TYPES:
                try:
                    bills_result = self.get_congress_bills(
                        congress=congress,
                        bill_type=bill_type,
                        limit=limit,
                        sort_by="desc"
                    )

                    if bills_result.get("success"):
                        bills_count = bills_result.get("total_bills", 0)
                        result["bill_types"][bill_type] = {
                            "count": bills_count,
                            "latest_bills": bills_result.get("bills", [])[:5]  # Top 5 latest
                        }
                        total_bills += bills_count
                    else:
                        if first_failure is None:
                            first_failure = bills_result
                        result["bill_types"][bill_type] = {
                            "error": bills_result.get("error", "Unknown error"),
                            "count": None  # not known, which is not the same as no bills
                        }

                except Exception as e:
                    result["bill_types"][bill_type] = {
                        "error": str(e),
                        "count": None
                    }

            # Every type failed: that is an error (bad key, outage), not eight counts of 0.
            per_type = list(result["bill_types"].values())
            if per_type and all("error" in v for v in per_type):
                if first_failure is not None:
                    return CongressGovError.from_result('bill_summary', first_failure).to_dict()
                return CongressGovError('bill_summary', per_type[0].get("error", "Unknown error")).to_dict()

            result["total_bills"] = total_bills
            missing = [t for t, v in result["bill_types"].items() if "error" in v]
            if missing:
                result["note"] = "No answer for " + ", ".join(missing) + ": the total does not include them."
            return result

        except Exception as e:
            return CongressGovError('bill_summary', str(e)).to_dict()

# ===== CLI INTERFACE =====

def main():
    if len(sys.argv) < 2:
        print(json.dumps({
            "success": False,
            "error": "Usage: python congress_gov_data.py <command> <args>",
            "available_commands": [
                "congress_bills [congress] [bill_type] [start_date] [end_date] [limit] [offset] [sort_by] [get_all]",
                "bill_info <bill_url>",
                "bill_text <bill_url>",
                "download_text <text_url>",
                "comprehensive <bill_url>",
                "summary [congress] [limit]"
            ],
            "note": "Requires CONGRESS_GOV_API_KEY environment variable"
        }))
        sys.exit(1)

    command = sys.argv[1]

    # Aliases used by the C++ GovDataCongressPanel
    if command == "bills":
        command = "congress_bills"

    wrapper = CongressGovWrapper()

    try:
        if command == "congress_bills":
            congress = int(sys.argv[2]) if len(sys.argv) > 2 and sys.argv[2] else None
            bill_type = sys.argv[3] if len(sys.argv) > 3 else None
            start_date = sys.argv[4] if len(sys.argv) > 4 else None
            end_date = sys.argv[5] if len(sys.argv) > 5 else None
            limit = int(sys.argv[6]) if len(sys.argv) > 6 and sys.argv[6] else None
            offset = int(sys.argv[7]) if len(sys.argv) > 7 and sys.argv[7] else 0
            sort_by = sys.argv[8] if len(sys.argv) > 8 else "desc"
            get_all = sys.argv[9].lower() == "true" if len(sys.argv) > 9 else False

            result = wrapper.get_congress_bills(
                congress=congress,
                bill_type=bill_type,
                start_date=start_date,
                end_date=end_date,
                limit=limit,
                offset=offset,
                sort_by=sort_by,
                get_all=get_all
            )
            print(json.dumps(result, indent=2))

        elif command == "bill_info":
            if len(sys.argv) < 3:
                print(json.dumps({"success": False, "error": "Usage: python congress_gov_data.py bill_info <bill_url_or_congress> [type] [number]"}))
                sys.exit(1)

            # C++ sends: bill_info <congress> <bill_type> <bill_number>
            # Script expects: bill_info <bill_url>
            # Build the API URL from the 3-arg form if the first arg is a number
            if sys.argv[2].isdigit() and len(sys.argv) >= 5:
                congress_num = sys.argv[2]
                bill_type = sys.argv[3].lower()
                bill_number = sys.argv[4]
                bill_url = f"https://api.congress.gov/v3/bill/{congress_num}/{bill_type}/{bill_number}"
            else:
                bill_url = sys.argv[2]
            result = wrapper.get_bill_info(bill_url)
            print(json.dumps(result, indent=2))

        elif command == "bill_text":
            if len(sys.argv) < 3:
                print(json.dumps({"success": False, "error": "Usage: python congress_gov_data.py bill_text <bill_url>"}))
                sys.exit(1)

            bill_url = sys.argv[2]
            result = wrapper.get_bill_text(bill_url)
            print(json.dumps(result, indent=2))

        elif command == "download_text":
            if len(sys.argv) < 3:
                print(json.dumps({"success": False, "error": "Usage: python congress_gov_data.py download_text <text_url>"}))
                sys.exit(1)

            text_url = sys.argv[2]
            result = wrapper.download_bill_text(text_url)
            print(json.dumps(result, indent=2))

        elif command == "comprehensive":
            if len(sys.argv) < 3:
                print(json.dumps({"success": False, "error": "Usage: python congress_gov_data.py comprehensive <bill_url>"}))
                sys.exit(1)

            bill_url = sys.argv[2]
            result = wrapper.get_comprehensive_bill_data(bill_url)
            print(json.dumps(result, indent=2))

        elif command == "summary":
            congress = int(sys.argv[2]) if len(sys.argv) > 2 and sys.argv[2] else None
            # Only the latest 5 bills per type are kept; the counts come from the API's pagination.
            limit = int(sys.argv[3]) if len(sys.argv) > 3 and sys.argv[3] else 5

            result = wrapper.get_bill_summary_by_congress(congress=congress, limit=limit)
            print(json.dumps(result, indent=2))

        else:
            print(json.dumps({
                "success": False,
                "error": f"Unknown command: {command}",
                "available_commands": [
                    "congress_bills [congress] [bill_type] [start_date] [end_date] [limit] [offset] [sort_by] [get_all]",
                    "bill_info <bill_url>",
                    "bill_text <bill_url>",
                    "download_text <text_url>",
                    "comprehensive <bill_url>",
                    "summary [congress] [limit]"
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