#!/usr/bin/env python3
"""
WTO (World Trade Organization) Data Wrapper

This script provides access to multiple WTO APIs:
- Quantitative Restrictions (QR) API
- ePing (SPS/TBT notifications) API
- Timeseries API (trade statistics)
- Trade Facilitation Agreement Database (TFAD) API

Data sources:
- https://api.wto.org/qrs - Quantitative Restrictions
- https://api.wto.org/eping - ePing notifications
- https://api.wto.org/timeseries/v1 - Trade statistics
- https://api.wto.org/tfad - Trade Facilitation Agreement

Usage:
    python wto_data.py available_apis
    python wto_data.py qr_members
    python wto_data.py eping_search --language 1 --domainIds 1
    python wto_data.py timeseries_data --i ITS_MTV_AX --r US --ps 2015-2023 --pc TO --p 000 --head M
    python wto_data.py tfad_data --countries 840,124
"""

import sys
import json
import asyncio
import aiohttp
from datetime import datetime
from typing import Dict, List, Optional, Union, Literal
import re
import urllib.parse

try:
    import fincept_connector as fc
except ImportError:  # scripts dir not on sys.path (unusual launcher)
    import os as _os_path
    sys.path.append(_os_path.dirname(_os_path.abspath(__file__)))
    import fincept_connector as fc

WTO_SIGNUP_URL = "https://apiportal.wto.org/"
# Commands that call a WTO data API (subscription key required); available_apis and overview do not.
WTO_KEYED_COMMANDS = {
    "qr_members", "qr_products", "qr_notifications", "qr_details", "qr_list", "qr_hs_versions",
    "eping_members", "eping_search", "timeseries_topics", "timeseries_indicators", "timeseries_data",
    "timeseries_reporters", "tfad_data", "trade_restrictions_analysis", "notifications_analysis",
    "trade_statistics_analysis", "comprehensive_analysis",
}

# Windows DNS fix: aiohttp's default resolver (aiodns/pycares) cannot read the
# system DNS configuration on Windows and fails every request with
# "Timeout while contacting DNS servers". Use the threaded getaddrinfo resolver
# (same fix as scripts/exchange/ws_stream.py). Gated to Windows so Linux/macOS
# keep the native resolver.
if sys.platform == "win32":
    import aiohttp.connector as _aiohttp_connector
    _aiohttp_connector.DefaultResolver = aiohttp.ThreadedResolver

# The Timeseries API identifies economies by WTO reporter/partner codes: ISO 3166-1 numeric for
# countries (840 = United States, 156 = China), except Serbia (892), Montenegro (893) and Sudan
# (736), plus WTO aggregates such as 000 (World) and 918 (European Union). Users type ISO codes,
# so translate alpha-2 / alpha-3 here. Packed as <alpha2><alpha3><WTO code>.
_ISO_TO_WTO_PACKED = (
    "ADAND020 AEARE784 AFAFG004 AGATG028 AIAIA660 ALALB008 AMARM051 AOAGO024 AQATA010 ARARG032 "
    "ASASM016 ATAUT040 AUAUS036 AWABW533 AXALA248 AZAZE031 BABIH070 BBBRB052 BDBGD050 BEBEL056 "
    "BFBFA854 BGBGR100 BHBHR048 BIBDI108 BJBEN204 BLBLM652 BMBMU060 BNBRN096 BOBOL068 BQBES535 "
    "BRBRA076 BSBHS044 BTBTN064 BVBVT074 BWBWA072 BYBLR112 BZBLZ084 CACAN124 CCCCK166 CDCOD180 "
    "CFCAF140 CGCOG178 CHCHE756 CICIV384 CKCOK184 CLCHL152 CMCMR120 CNCHN156 COCOL170 CRCRI188 "
    "CUCUB192 CVCPV132 CWCUW531 CXCXR162 CYCYP196 CZCZE203 DEDEU276 DJDJI262 DKDNK208 DMDMA212 "
    "DODOM214 DZDZA012 ECECU218 EEEST233 EGEGY818 EHESH732 ERERI232 ESESP724 ETETH231 FIFIN246 "
    "FJFJI242 FKFLK238 FMFSM583 FOFRO234 FRFRA250 GAGAB266 GBGBR826 GDGRD308 GEGEO268 GFGUF254 "
    "GGGGY831 GHGHA288 GIGIB292 GLGRL304 GMGMB270 GNGIN324 GPGLP312 GQGNQ226 GRGRC300 GSSGS239 "
    "GTGTM320 GUGUM316 GWGNB624 GYGUY328 HKHKG344 HMHMD334 HNHND340 HRHRV191 HTHTI332 HUHUN348 "
    "IDIDN360 IEIRL372 ILISR376 IMIMN833 ININD356 IOIOT086 IQIRQ368 IRIRN364 ISISL352 ITITA380 "
    "JEJEY832 JMJAM388 JOJOR400 JPJPN392 KEKEN404 KGKGZ417 KHKHM116 KIKIR296 KMCOM174 KNKNA659 "
    "KPPRK408 KRKOR410 KWKWT414 KYCYM136 KZKAZ398 LALAO418 LBLBN422 LCLCA662 LILIE438 LKLKA144 "
    "LRLBR430 LSLSO426 LTLTU440 LULUX442 LVLVA428 LYLBY434 MAMAR504 MCMCO492 MDMDA498 MEMNE893 "
    "MFMAF663 MGMDG450 MHMHL584 MKMKD807 MLMLI466 MMMMR104 MNMNG496 MOMAC446 MPMNP580 MQMTQ474 "
    "MRMRT478 MSMSR500 MTMLT470 MUMUS480 MVMDV462 MWMWI454 MXMEX484 MYMYS458 MZMOZ508 NANAM516 "
    "NCNCL540 NENER562 NFNFK574 NGNGA566 NINIC558 NLNLD528 NONOR578 NPNPL524 NRNRU520 NUNIU570 "
    "NZNZL554 OMOMN512 PAPAN591 PEPER604 PFPYF258 PGPNG598 PHPHL608 PKPAK586 PLPOL616 PMSPM666 "
    "PNPCN612 PRPRI630 PSPSE275 PTPRT620 PWPLW585 PYPRY600 QAQAT634 REREU638 ROROU642 RSSRB892 "
    "RURUS643 RWRWA646 SASAU682 SBSLB090 SCSYC690 SDSDN736 SESWE752 SGSGP702 SHSHN654 SISVN705 "
    "SJSJM744 SKSVK703 SLSLE694 SMSMR674 SNSEN686 SOSOM706 SRSUR740 SSSSD728 STSTP678 SVSLV222 "
    "SXSXM534 SYSYR760 SZSWZ748 TCTCA796 TDTCD148 TFATF260 TGTGO768 THTHA764 TJTJK762 TKTKL772 "
    "TLTLS626 TMTKM795 TNTUN788 TOTON776 TRTUR792 TTTTO780 TVTUV798 TWTWN158 TZTZA834 UAUKR804 "
    "UGUGA800 UMUMI581 USUSA840 UYURY858 UZUZB860 VAVAT336 VCVCT670 VEVEN862 VGVGB092 VIVIR850 "
    "VNVNM704 VUVUT548 WFWLF876 WSWSM882 YEYEM887 YTMYT175 ZAZAF710 ZMZMB894 ZWZWE716 "
)
_WTO_ECONOMY_CODES: Dict[str, str] = {"EU": "918", "EUN": "918", "WLD": "000", "WORLD": "000"}
for _tok in _ISO_TO_WTO_PACKED.split():
    _WTO_ECONOMY_CODES[_tok[:2]] = _tok[5:]
    _WTO_ECONOMY_CODES[_tok[2:5]] = _tok[5:]


def wto_economy_codes(value: str) -> str:
    """Comma-separated economies (ISO alpha-2/alpha-3, WTO numeric codes, 'all', 'default') ->
    WTO codes. Raises WTOError for an entry that is none of those."""
    out = []
    for part in str(value).split(","):
        token = part.strip()
        if not token:
            continue
        if token.lower() in ("all", "default") or token.isdigit():
            out.append(token.lower() if not token.isdigit() else token)
            continue
        code = _WTO_ECONOMY_CODES.get(token.upper())
        if code is None:
            raise WTOError(f"Unknown economy '{token}': use an ISO code (US, USA) or a WTO code (840)")
        out.append(code)
    return ",".join(out) if out else "all"


def wto_periods(value: str) -> str:
    """The API takes 'default', 'all' or a comma-separated list of years; expand YYYY-YYYY ranges."""
    out = []
    for part in str(value).split(","):
        token = part.strip()
        m = re.fullmatch(r"(\d{4})\s*-\s*(\d{4})", token)
        if m:
            lo, hi = sorted((int(m.group(1)), int(m.group(2))))
            out.extend(str(y) for y in range(lo, hi + 1))
        elif token:
            out.append(token)
    return ",".join(out) if out else "default"


class WTOError(Exception):
    """Custom exception for WTO data errors"""
    pass

class WTODataWrapper:
    """World Trade Organization data wrapper"""

    def __init__(self, subscription_key: str = None):
        self.subscription_key = subscription_key
        self.headers = {}

        if subscription_key:
            self.headers['Ocp-Apim-Subscription-Key'] = subscription_key

        # API base URLs
        self.qr_url = "https://api.wto.org/qrs"
        self.eping_url = "https://api.wto.org/eping"
        self.timeseries_url = "https://api.wto.org/timeseries/v1"
        self.tfad_url = "https://api.wto.org/tfad"

    async def fetch_data(self, session: aiohttp.ClientSession, url: str, params: Dict = None) -> Union[Dict, List]:
        """Fetch data from WTO API"""
        try:
            async with session.get(url, params=params, headers=self.headers) as response:
                if response.status == 200:
                    content_type = response.headers.get('content-type', '')
                    if 'application/json' in content_type:
                        data = await response.json()
                        # Timeseries API returns JSON string in 'data', parse it
                        if isinstance(data, str):
                            try:
                                import json
                                return json.loads(data)
                            except:
                                return data
                        return data
                    else:
                        text = await response.text()
                        # Try to parse as JSON anyway (some endpoints return JSON without correct content-type)
                        try:
                            import json
                            return json.loads(text)
                        except:
                            return text
                else:
                    error_text = await response.text()
                    raise WTOError(f"HTTP {response.status}: Failed to fetch data from {url}. Error: {error_text}")
        except aiohttp.ClientError as e:
            raise WTOError(f"Network error: {str(e)}")
        except Exception as e:
            raise WTOError(f"Unexpected error: {str(e)}")

    # QUANTITATIVE RESTRICTIONS (QR) API

    async def get_qr_members(self, member_code: str = None, name: str = None, page: int = None) -> Dict:
        """Get QR members list"""
        params = {}
        if member_code:
            params['member_code'] = member_code
        if name:
            params['name'] = name
        if page:
            params['page'] = page

        try:
            async with aiohttp.ClientSession(trust_env=True) as session:
                result = await self.fetch_data(session, f"{self.qr_url}/members", params)
                return {
                    "success": True,
                    "data": result,
                    "source": "WTO QR API",
                    "description": "WTO Quantitative Restrictions members list"
                }
        except Exception as e:
            return {"success": False, "error": str(e)}

    async def get_qr_products(self, hs_version: str, code: str = None, description: str = None, page: int = None) -> Dict:
        """Get QR products list"""
        params = {'hs_version': hs_version}
        if code:
            params['code'] = code
        if description:
            params['description'] = description
        if page:
            params['page'] = page

        try:
            async with aiohttp.ClientSession(trust_env=True) as session:
                result = await self.fetch_data(session, f"{self.qr_url}/products", params)
                return {
                    "success": True,
                    "data": result,
                    "source": "WTO QR API",
                    "description": f"WTO Quantitative Restrictions products - HS {hs_version}"
                }
        except Exception as e:
            return {"success": False, "error": str(e)}

    async def get_qr_notifications(self, reporter_member_code: str = None, notification_year: int = None, page: int = None) -> Dict:
        """Get QR notifications list"""
        params = {}
        if reporter_member_code:
            params['reporter_member_code'] = reporter_member_code
        if notification_year:
            params['notification_year'] = notification_year
        if page:
            params['page'] = page

        try:
            async with aiohttp.ClientSession(trust_env=True) as session:
                result = await self.fetch_data(session, f"{self.qr_url}/notifications", params)
                return {
                    "success": True,
                    "data": result,
                    "source": "WTO QR API",
                    "description": "WTO Quantitative Restrictions notifications"
                }
        except Exception as e:
            return {"success": False, "error": str(e)}

    async def get_qr_details(self, qr_id: int) -> Dict:
        """Get QR details by ID"""
        try:
            async with aiohttp.ClientSession(trust_env=True) as session:
                result = await self.fetch_data(session, f"{self.qr_url}/qrs/{qr_id}")
                return {
                    "success": True,
                    "data": result,
                    "source": "WTO QR API",
                    "description": f"WTO Quantitative Restrictions details - ID {qr_id}"
                }
        except Exception as e:
            return {"success": False, "error": str(e)}

    async def get_qr_list(self, reporter_member_code: str = None, in_force_only: bool = None,
                          year_of_entry_into_force: int = None, product_codes: str = None,
                          product_ids: str = None, page: int = None) -> Dict:
        """Get QR list with filters"""
        params = {}
        if reporter_member_code:
            params['reporter_member_code'] = reporter_member_code
        if in_force_only is not None:
            params['in_force_only'] = str(in_force_only).lower()
        if year_of_entry_into_force:
            params['year_of_entry_into_force'] = year_of_entry_into_force
        if product_codes:
            params['product_codes'] = product_codes
        if product_ids:
            params['product_ids'] = product_ids
        if page:
            params['page'] = page

        try:
            async with aiohttp.ClientSession(trust_env=True) as session:
                result = await self.fetch_data(session, f"{self.qr_url}/qrs", params)
                return {
                    "success": True,
                    "data": result,
                    "source": "WTO QR API",
                    "description": "WTO Quantitative Restrictions list"
                }
        except Exception as e:
            return {"success": False, "error": str(e)}

    async def get_qr_hs_versions(self) -> Dict:
        """Get QR HS versions"""
        try:
            async with aiohttp.ClientSession(trust_env=True) as session:
                result = await self.fetch_data(session, f"{self.qr_url}/hs-versions")
                return {
                    "success": True,
                    "data": result,
                    "source": "WTO QR API",
                    "description": "WTO Quantitative Restrictions HS versions"
                }
        except Exception as e:
            return {"success": False, "error": str(e)}

    # EPING (SPS/TBT NOTIFICATIONS) API

    async def get_eping_members(self, language: int = 1) -> Dict:
        """Get ePing members list"""
        params = {'language': str(language)}

        try:
            async with aiohttp.ClientSession(trust_env=True) as session:
                result = await self.fetch_data(session, f"{self.eping_url}/members", params)
                return {
                    "success": True,
                    "data": result,
                    "source": "WTO ePing API",
                    "description": "WTO ePing members list"
                }
        except Exception as e:
            return {"success": False, "error": str(e)}

    async def search_eping_notifications(self, language: int = 1, domain_ids: int = None,
                                       document_symbol: str = None, distribution_date_from: str = None,
                                       distribution_date_to: str = None, country_ids: List[str] = None,
                                       hs_codes: str = None, ics_codes: str = None,
                                       free_text: str = None, page: int = None, page_size: int = None) -> Dict:
        """Search ePing notifications"""
        params = {'language': str(language)}

        if domain_ids:
            params['domainIds'] = domain_ids
        if document_symbol:
            params['documentSymbol'] = document_symbol
        if distribution_date_from:
            params['distributionDateFrom'] = distribution_date_from
        if distribution_date_to:
            params['distributionDateTo'] = distribution_date_to
        if country_ids:
            params['countryIds'] = ','.join(country_ids)
        if hs_codes:
            params['hs'] = hs_codes
        if ics_codes:
            params['ics'] = ics_codes
        if free_text:
            params['freeText'] = free_text
        if page:
            params['page'] = page
        if page_size:
            params['pageSize'] = page_size

        try:
            async with aiohttp.ClientSession(trust_env=True) as session:
                result = await self.fetch_data(session, f"{self.eping_url}/notifications/search", params)
                return {
                    "success": True,
                    "data": result,
                    "source": "WTO ePing API",
                    "description": "WTO ePing notifications search results"
                }
        except Exception as e:
            return {"success": False, "error": str(e)}

    # TIMESERIES API

    async def get_timeseries_topics(self, language: int = 1) -> Dict:
        """Get timeseries topics"""
        params = {'lang': str(language)}

        try:
            async with aiohttp.ClientSession(trust_env=True) as session:
                result = await self.fetch_data(session, f"{self.timeseries_url}/topics", params)
                return {
                    "success": True,
                    "data": result,
                    "source": "WTO Timeseries API",
                    "description": "WTO Timeseries topics"
                }
        except Exception as e:
            return {"success": False, "error": str(e)}

    async def get_timeseries_indicators(self, indicator: str = "all", name: str = None,
                                       topics: str = None, product_classifications: str = None,
                                       trade_partner: str = None, frequency: str = None,
                                       language: int = 1) -> Dict:
        """Get timeseries indicators"""
        params = {'i': indicator, 'lang': str(language)}

        if name:
            params['name'] = name
        if topics:
            params['t'] = topics
        if product_classifications:
            params['pc'] = product_classifications
        if trade_partner:
            params['tp'] = trade_partner
        if frequency:
            params['frq'] = frequency

        try:
            async with aiohttp.ClientSession(trust_env=True) as session:
                result = await self.fetch_data(session, f"{self.timeseries_url}/indicators", params)
                return {
                    "success": True,
                    "data": result,
                    "source": "WTO Timeseries API",
                    "description": "WTO Timeseries indicators"
                }
        except Exception as e:
            return {"success": False, "error": str(e)}

    async def get_timeseries_data(self, indicator: str, reporters: str = "all", partners: str = "default",
                                 periods: str = "default", products: str = "default",
                                 include_sub_products: bool = False, format_type: str = "json",
                                 mode: str = "full", decimals: str = "default", offset: int = 0,
                                 max_records: int = 500, heading_style: str = "H",
                                 language: int = 1, include_metadata: bool = False) -> Dict:
        """Get timeseries data points"""
        try:
            params = {
                'i': indicator,
                'r': wto_economy_codes(reporters),
                'p': wto_economy_codes(partners),
                'ps': wto_periods(periods),
                'pc': products,
                'spc': str(include_sub_products).lower(),
                'fmt': format_type,
                'mode': mode,
                'dec': decimals,
                'off': str(offset),
                'max': str(max_records),
                'head': heading_style,
                'lang': str(language),
                'meta': str(include_metadata).lower()
            }
            async with aiohttp.ClientSession(trust_env=True) as session:
                result = await self.fetch_data(session, f"{self.timeseries_url}/data", params)
                return {
                    "success": True,
                    "data": result,
                    "source": "WTO Timeseries API",
                    "description": f"WTO Timeseries data - {indicator}"
                }
        except Exception as e:
            return {"success": False, "error": str(e)}

    async def get_timeseries_data_count(self, indicator: str, reporters: str = "all", partners: str = "default",
                                       periods: str = "default", products: str = "default",
                                       include_sub_products: bool = False) -> Dict:
        """Get timeseries data count"""
        try:
            params = {
                'i': indicator,
                'r': wto_economy_codes(reporters),
                'p': wto_economy_codes(partners),
                'ps': wto_periods(periods),
                'pc': products,
                'spc': str(include_sub_products).lower()
            }
            async with aiohttp.ClientSession(trust_env=True) as session:
                result = await self.fetch_data(session, f"{self.timeseries_url}/data_count", params)
                return {
                    "success": True,
                    "data": result,
                    "source": "WTO Timeseries API",
                    "description": f"WTO Timeseries data count - {indicator}"
                }
        except Exception as e:
            return {"success": False, "error": str(e)}

    async def get_timeseries_reporters(self, name: str = None, individual_group: str = None,
                                      regions: str = None, groups: str = None, language: int = 1) -> Dict:
        """Get timeseries reporting economies"""
        params = {'lang': str(language)}

        if name:
            params['name'] = name
        if individual_group:
            params['ig'] = individual_group
        if regions:
            params['reg'] = regions
        if groups:
            params['gp'] = groups

        try:
            async with aiohttp.ClientSession(trust_env=True) as session:
                result = await self.fetch_data(session, f"{self.timeseries_url}/reporters", params)
                return {
                    "success": True,
                    "data": result,
                    "source": "WTO Timeseries API",
                    "description": "WTO Timeseries reporting economies"
                }
        except Exception as e:
            return {"success": False, "error": str(e)}

    async def get_timeseries_partners(self, name: str = None, individual_group: str = None,
                                     regions: str = None, groups: str = None, language: int = 1) -> Dict:
        """Get timeseries partner economies"""
        params = {'lang': str(language)}

        if name:
            params['name'] = name
        if individual_group:
            params['ig'] = individual_group
        if regions:
            params['reg'] = regions
        if groups:
            params['gp'] = groups

        try:
            async with aiohttp.ClientSession(trust_env=True) as session:
                result = await self.fetch_data(session, f"{self.timeseries_url}/partners", params)
                return {
                    "success": True,
                    "data": result,
                    "source": "WTO Timeseries API",
                    "description": "WTO Timeseries partner economies"
                }
        except Exception as e:
            return {"success": False, "error": str(e)}

    # TRADE FACILITATION AGREEMENT DATABASE (TFAD) API

    async def get_tfad_data(self, countries: List[str] = None) -> Dict:
        """Get TFAD transparency procedures, contacts, and single window data"""
        params = {}
        if countries:
            params['countries[]'] = countries

        try:
            async with aiohttp.ClientSession(trust_env=True) as session:
                result = await self.fetch_data(session, f"{self.tfad_url}/transparency/procedures_contacts_single_window", params)
                return {
                    "success": True,
                    "data": result,
                    "source": "WTO TFAD API",
                    "description": "WTO Trade Facilitation Agreement Database - procedures, contacts, single window"
                }
        except Exception as e:
            return {"success": False, "error": str(e)}

    # REFERENCE DATA

    def get_available_apis(self) -> Dict:
        """Get list of available WTO APIs and their endpoints"""
        return {
            "success": True,
            "data": {
                "apis": {
                    "quantitative_restrictions": {
                        "name": "Quantitative Restrictions API",
                        "base_url": self.qr_url,
                        "endpoints": [
                            "members", "products", "notifications", "qrs", "qrs/{id}", "hs-versions"
                        ]
                    },
                    "eping": {
                        "name": "ePing Notifications API",
                        "base_url": self.eping_url,
                        "endpoints": [
                            "members", "notifications/search"
                        ]
                    },
                    "timeseries": {
                        "name": "Timeseries API",
                        "base_url": self.timeseries_url,
                        "endpoints": [
                            "topics", "frequencies", "periods", "units", "indicators",
                            "reporters", "partners", "products", "data", "data_count", "metadata"
                        ]
                    },
                    "tfad": {
                        "name": "Trade Facilitation Agreement Database API",
                        "base_url": self.tfad_url,
                        "endpoints": [
                            "transparency/procedures_contacts_single_window"
                        ]
                    }
                },
                "authentication": "API Key (Ocp-Apim-Subscription-Key header or subscription-key query)",
                "data_types": [
                    "Trade restrictions and prohibitions",
                    "SPS/TBT notifications",
                    "Trade statistics and indicators",
                    "Trade facilitation procedures"
                ]
            }
        }

    # OVERVIEW AND ANALYSIS COMMANDS

    async def get_wto_overview(self) -> Dict:
        """Get overview of WTO data across all APIs"""
        try:
            results = {}

            # Get QR members
            qr_members = await self.get_qr_members(page=1)
            results['qr_members'] = qr_members

            # Get ePing members
            eping_members = await self.get_eping_members()
            results['eping_members'] = eping_members

            # Get timeseries topics
            timeseries_topics = await self.get_timeseries_topics()
            results['timeseries_topics'] = timeseries_topics

            # Get available APIs info
            available_apis = self.get_available_apis()
            results['available_apis'] = available_apis

            overview = {
                "success": True,
                "data": results,
                "source": "WTO APIs",
                "description": "WTO comprehensive data overview",
                "timestamp": datetime.now().isoformat()
            }

            return overview

        except Exception as e:
            return {"success": False, "error": str(e)}

    async def get_trade_restrictions_analysis(self, member_code: str = None) -> Dict:
        """Get comprehensive trade restrictions analysis"""
        try:
            results = {}

            # Get QR data
            if member_code:
                qr_list = await self.get_qr_list(reporter_member_code=member_code, page=1)
                qr_notifications = await self.get_qr_notifications(reporter_member_code=member_code, page=1)
                results['qr_list'] = qr_list
                results['qr_notifications'] = qr_notifications
            else:
                qr_list = await self.get_qr_list(page=1)
                qr_notifications = await self.get_qr_notifications(page=1)
                results['qr_list'] = qr_list
                results['qr_notifications'] = qr_notifications

            # Get HS versions for context
            hs_versions = await self.get_qr_hs_versions()
            results['hs_versions'] = hs_versions

            return {
                "success": True,
                "data": results,
                "source": "WTO QR API",
                "description": "WTO trade restrictions analysis",
                "member_filter": member_code
            }

        except Exception as e:
            return {"success": False, "error": str(e)}

    async def get_notifications_analysis(self, language: int = 1, domain_ids: int = None,
                                       date_from: str = None, date_to: str = None) -> Dict:
        """Get comprehensive notifications analysis"""
        try:
            results = {}

            # Search recent notifications
            recent_notifications = await self.search_eping_notifications(
                language=language,
                domain_ids=domain_ids,
                distribution_date_from=date_from,
                distribution_date_to=date_to,
                page=1,
                page_size=50
            )
            results['recent_notifications'] = recent_notifications

            return {
                "success": True,
                "data": results,
                "source": "WTO ePing API",
                "description": "WTO notifications analysis",
                "filters": {
                    "language": language,
                    "domain_ids": domain_ids,
                    "date_from": date_from,
                    "date_to": date_to
                }
            }

        except Exception as e:
            return {"success": False, "error": str(e)}

    async def get_trade_statistics_analysis(self, indicator: str = "TP_A_0010",
                                           reporter: str = "US", years: Optional[str] = None) -> Dict:
        """Get trade statistics analysis (without years: the last five complete ones)"""
        try:
            results = {}
            if not years:
                this_year = datetime.now().year
                years = f"{this_year - 5}-{this_year - 1}"

            # Get data for specified indicator and period
            trade_data = await self.get_timeseries_data(
                indicator=indicator,
                reporters=reporter,
                periods=years,
                max_records=1000
            )
            results['trade_data'] = trade_data

            # Get data count
            data_count = await self.get_timeseries_data_count(
                indicator=indicator,
                reporters=reporter,
                periods=years
            )
            results['data_count'] = data_count

            # Get indicator info
            indicator_info = await self.get_timeseries_indicators(indicator=indicator)
            results['indicator_info'] = indicator_info

            return {
                "success": True,
                "data": results,
                "source": "WTO Timeseries API",
                "description": "WTO trade statistics analysis",
                "parameters": {
                    "indicator": indicator,
                    "reporter": reporter,
                    "years": years
                }
            }

        except Exception as e:
            return {"success": False, "error": str(e)}

    async def get_comprehensive_wto_analysis(self, member_code: str = None,
                                           indicator: str = "TP_A_0010") -> Dict:
        """Get comprehensive WTO analysis across all APIs"""
        try:
            results = {}

            # Trade restrictions analysis
            trade_restrictions = await self.get_trade_restrictions_analysis(member_code)
            results['trade_restrictions'] = trade_restrictions

            # Notifications analysis
            notifications = await self.get_notifications_analysis()
            results['notifications'] = notifications

            # Trade statistics analysis
            trade_stats = await self.get_trade_statistics_analysis(
                indicator=indicator,
                reporter=member_code if member_code else "US"
            )
            results['trade_statistics'] = trade_stats

            # TFAD data if member specified
            if member_code:
                tfad_data = await self.get_tfad_data([member_code])
                results['tfad_data'] = tfad_data

            return {
                "success": True,
                "data": results,
                "source": "WTO APIs",
                "description": "WTO comprehensive analysis",
                "member_focus": member_code,
                "timestamp": datetime.now().isoformat()
            }

        except Exception as e:
            return {"success": False, "error": str(e)}

def main():
    """Main function for CLI interface"""
    # Check if API key is provided as last argument
    api_key = None
    if len(sys.argv) > 2 and not sys.argv[-1].startswith('--'):
        # Last argument is likely the API key if it's not a flag
        potential_key = sys.argv[-1]
        if len(potential_key) == 32 and not potential_key.startswith('--'):  # API key format check
            api_key = potential_key
            sys.argv = sys.argv[:-1]  # Remove API key from args

    # The desktop panel never appends a key to the command line (its notice says "Requires
    # WTO_API_KEY"), so the environment variable was the only route — and it was never read.
    if not api_key:
        import os as _os
        api_key = _os.environ.get("WTO_API_KEY") or None

    wrapper = WTODataWrapper(subscription_key=api_key)

    if len(sys.argv) < 2:
        print(json.dumps({
            "success": False,
            "error": "Usage: python wto_data.py <command> [options]",
            "commands": [
                "available_apis",
                "qr_members", "qr_products", "qr_notifications", "qr_details", "qr_list", "qr_hs_versions",
                "eping_members", "eping_search",
                "timeseries_topics", "timeseries_indicators", "timeseries_data", "timeseries_reporters",
                "tfad_data",
                "overview", "trade_restrictions_analysis", "notifications_analysis",
                "trade_statistics_analysis", "comprehensive_analysis"
            ]
        }))
        sys.exit(1)

    command = sys.argv[1]

    # Every WTO data API (QR, ePing, timeseries, TFAD) answers HTTP 401 without a subscription
    # key: say so before any request, with the code the terminal turns into "add key".
    # available_apis (a local description) and overview (keyless summary) need none.
    if not api_key and command in WTO_KEYED_COMMANDS:
        out = {"success": False}
        out.update(fc.missing_key("WTO", WTO_SIGNUP_URL, "WTO_API_KEY", "an API subscription key"))
        print(json.dumps(out))
        return

    # Parse command line arguments
    args = {}
    for i, arg in enumerate(sys.argv[2:], 2):
        if arg.startswith('--'):
            if '=' in arg:
                key, value = arg[2:].split('=', 1)
                args[key] = value
            elif i + 1 < len(sys.argv) and not sys.argv[i + 1].startswith('--'):
                key = arg[2:]
                value = sys.argv[i + 1]
                args[key] = value
                i += 1
            else:
                args[arg[2:]] = True

    try:
        # REFERENCE COMMANDS
        if command == "available_apis":
            result = wrapper.get_available_apis()

        # QUANTITATIVE RESTRICTIONS COMMANDS
        elif command == "qr_members":
            result = asyncio.run(wrapper.get_qr_members(
                args.get("member_code"),
                args.get("name"),
                int(args.get("page")) if args.get("page") else None
            ))

        elif command == "qr_products":
            result = asyncio.run(wrapper.get_qr_products(
                args["hs_version"],
                args.get("code"),
                args.get("description"),
                int(args.get("page")) if args.get("page") else None
            ))

        elif command == "qr_notifications":
            result = asyncio.run(wrapper.get_qr_notifications(
                args.get("reporter_member_code"),
                int(args.get("notification_year")) if args.get("notification_year") else None,
                int(args.get("page")) if args.get("page") else None
            ))

        elif command == "qr_details":
            if "qr_id" not in args:
                raise ValueError("qr_id parameter is required")
            result = asyncio.run(wrapper.get_qr_details(int(args["qr_id"])))

        elif command == "qr_list":
            result = asyncio.run(wrapper.get_qr_list(
                args.get("reporter_member_code"),
                args.get("in_force_only") == "true" if args.get("in_force_only") else None,
                int(args.get("year_of_entry_into_force")) if args.get("year_of_entry_into_force") else None,
                args.get("product_codes"),
                args.get("product_ids"),
                int(args.get("page")) if args.get("page") else None
            ))

        elif command == "qr_hs_versions":
            result = asyncio.run(wrapper.get_qr_hs_versions())

        # EPING COMMANDS
        elif command == "eping_members":
            result = asyncio.run(wrapper.get_eping_members(
                int(args.get("language", 1))
            ))

        elif command == "eping_search":
            result = asyncio.run(wrapper.search_eping_notifications(
                int(args.get("language", 1)),
                int(args.get("domainIds")) if args.get("domainIds") else None,
                args.get("document_symbol"),
                args.get("distribution_date_from"),
                args.get("distribution_date_to"),
                args.get("country_ids", "").split(",") if args.get("country_ids") else None,
                args.get("hs_codes"),
                args.get("ics_codes"),
                args.get("free_text"),
                int(args.get("page")) if args.get("page") else None,
                int(args.get("page_size")) if args.get("page_size") else None
            ))

        # TIMESERIES COMMANDS
        elif command == "timeseries_topics":
            result = asyncio.run(wrapper.get_timeseries_topics(
                int(args.get("language", 1))
            ))

        elif command == "timeseries_indicators":
            result = asyncio.run(wrapper.get_timeseries_indicators(
                args.get("indicator", "all"),
                args.get("name"),
                args.get("topics"),
                args.get("product_classifications"),
                args.get("trade_partner"),
                args.get("frequency"),
                int(args.get("language", 1))
            ))

        elif command == "timeseries_data":
            # Long names, or the API's own parameter names (--i --r --p --ps --pc --head ...),
            # which is what the usage line above and the desktop panel use.
            def ts_arg(long_name, api_name, default):
                return args.get(long_name, args.get(api_name, default))
            indicator = ts_arg("indicator", "i", None)
            if not indicator:
                raise ValueError("i (indicator) parameter is required")
            result = asyncio.run(wrapper.get_timeseries_data(
                indicator,
                ts_arg("reporters", "r", "all"),
                ts_arg("partners", "p", "default"),
                ts_arg("periods", "ps", "default"),
                ts_arg("products", "pc", "default"),
                ts_arg("include_sub_products", "spc", "false") == "true",
                ts_arg("format_type", "fmt", "json"),
                ts_arg("mode", "mode", "full"),
                ts_arg("decimals", "dec", "default"),
                int(ts_arg("offset", "off", 0)),
                int(ts_arg("max_records", "max", 500)),
                ts_arg("heading_style", "head", "H"),
                int(ts_arg("language", "lang", 1)),
                ts_arg("include_metadata", "meta", "false") == "true"
            ))

        elif command == "timeseries_reporters":
            result = asyncio.run(wrapper.get_timeseries_reporters(
                args.get("name"),
                args.get("individual_group"),
                args.get("regions"),
                args.get("groups"),
                int(args.get("language", 1))
            ))

        # TFAD COMMANDS
        elif command == "tfad_data":
            result = asyncio.run(wrapper.get_tfad_data(
                args.get("countries", "").split(",") if args.get("countries") else None
            ))

        # ANALYSIS COMMANDS
        elif command == "overview":
            result = asyncio.run(wrapper.get_wto_overview())

        elif command == "trade_restrictions_analysis":
            result = asyncio.run(wrapper.get_trade_restrictions_analysis(
                args.get("member_code")
            ))

        elif command == "notifications_analysis":
            result = asyncio.run(wrapper.get_notifications_analysis(
                int(args.get("language", 1)),
                int(args.get("domain_ids")) if args.get("domain_ids") else None,
                args.get("date_from"),
                args.get("date_to")
            ))

        elif command == "trade_statistics_analysis":
            result = asyncio.run(wrapper.get_trade_statistics_analysis(
                args.get("indicator", "TP_A_0010"),
                args.get("reporter", "US"),
                args.get("years")
            ))

        elif command == "comprehensive_analysis":
            result = asyncio.run(wrapper.get_comprehensive_wto_analysis(
                args.get("member_code"),
                args.get("indicator", "TP_A_0010")
            ))

        else:
            result = {
                "success": False,
                "error": f"Unknown command: {command}"
            }

        # One line: the host reads the last stdout line as the payload (indent=2 split it).
        print(json.dumps(result))

    except Exception as e:
        print(json.dumps({
            "success": False,
            "error": str(e)
        }))

if __name__ == "__main__":
    main()