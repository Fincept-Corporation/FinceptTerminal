"""
OpenSecrets Data Fetcher
OpenSecrets: US campaign finance, lobbying data, PAC contributions, revolving door.
OpenSecrets closed this API in April 2025 and gives out no new keys.

Commands (without a cycle or year: the current one):
  candidates [cycle] [state=CA]
  candidate [cid=N00007360] [cycle]
  lobby [lobiid=D000000082] [year]
  industry [ind=F10] [cycle]
  pac [cmte_id=C00000935] [cycle]
  congress [cid=N00007360]
"""
import sys
import json
import os
import requests
from typing import Dict, Any

import fincept_connector as fc

API_KEY = os.environ.get('OPENSECRETS_API_KEY', '')
BASE_URL = "https://www.opensecrets.org/api"

session = requests.Session()
adapter = requests.adapters.HTTPAdapter(pool_connections=10, pool_maxsize=10, max_retries=3)
session.mount('https://', adapter)
session.mount('http://', adapter)


def _make_request(endpoint: str, params: Dict = None) -> Any:
    url = f"{BASE_URL}/{endpoint}" if not endpoint.startswith('http') else endpoint
    if params is None:
        params = {}
    params["output"] = "json"
    if API_KEY:
        params["apikey"] = API_KEY
    try:
        response = session.get(url, params=params, timeout=30)
        response.raise_for_status()
        return response.json()
    except requests.exceptions.RequestException as e:
        return {"error": fc.request_error("OpenSecrets", e, "OPENSECRETS_API_KEY", API_KEY)}
    except ValueError:
        return {"error": "OpenSecrets returned a response that is not JSON"}


def _cycle() -> str:
    """The two-year election cycle we are in, named after its even year."""
    year = int(fc.ago(fmt="%Y"))
    return str(year + year % 2)


def get_candidates(cycle: str, state: str = "CA") -> Any:
    params = {
        "method": "getCandidates",
        "cycle": cycle,
        "state": state
    }
    return _make_request("", params=params)


def get_candidate_summary(cid: str, cycle: str) -> Any:
    params = {
        "method": "candSummary",
        "cid": cid,
        "cycle": cycle
    }
    return _make_request("", params=params)


def get_lobby_firms(lobiid: str, year: str) -> Any:
    params = {
        "method": "lobbyFirm",
        "lobiid": lobiid,
        "year": year
    }
    return _make_request("", params=params)


def get_industry_summary(ind: str, cycle: str) -> Any:
    params = {
        "method": "getIndustries",
        "ind": ind,
        "cycle": cycle
    }
    return _make_request("", params=params)


def get_pac_contributions(cmte_id: str, cycle: str) -> Any:
    params = {
        "method": "pacSummary",
        "cmte_id": cmte_id,
        "cycle": cycle
    }
    return _make_request("", params=params)


def get_congress_member(cid: str) -> Any:
    params = {
        "method": "getLegislators",
        "id": cid
    }
    return _make_request("", params=params)


def _arg(args, index, default=None):
    """One argument; the default when it is missing or empty."""
    return args[index] if len(args) > index and args[index] else default


def main(args=None):
    if args is None:
        args = sys.argv[1:]
    if not args:
        print(json.dumps({"error": "No command provided"}))
        return
    if not API_KEY:
        print(json.dumps({"error": "OpenSecrets closed its API in April 2025 and gives out no new keys. Campaign finance "
                                   "is free from the FEC (https://api.open.fec.gov), lobbying from the Senate "
                                   "(https://lda.gov/api/)", "code": "not_supported"}))
        return
    command = args[0]
    result = {"error": f"Unknown command: {command}"}
    if command == "candidates":
        cycle = _arg(args, 1, _cycle())
        state = _arg(args, 2, "CA")
        result = get_candidates(cycle, state)
    elif command == "candidate":
        cid = _arg(args, 1, "N00007360")
        cycle = _arg(args, 2, _cycle())
        result = get_candidate_summary(cid, cycle)
    elif command == "lobby":
        lobiid = _arg(args, 1, "D000000082")
        year = _arg(args, 2, fc.ago(fmt="%Y"))
        result = get_lobby_firms(lobiid, year)
    elif command == "industry":
        ind = _arg(args, 1, "F10")
        cycle = _arg(args, 2, _cycle())
        result = get_industry_summary(ind, cycle)
    elif command == "pac":
        cmte_id = _arg(args, 1, "C00000935")
        cycle = _arg(args, 2, _cycle())
        result = get_pac_contributions(cmte_id, cycle)
    elif command == "congress":
        cid = args[1] if len(args) > 1 else "N00007360"
        result = get_congress_member(cid)
    print(json.dumps(result))


if __name__ == "__main__":
    main()
