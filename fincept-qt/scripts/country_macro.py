"""
The economy of one country, from official sources, in one answer.

    python country_macro.py snapshot <ISO2>   ten indicators with history: policy rate, consumer prices, growth,
                                              unemployment, 10- and 2-year yields, current account, debt, reserves
    python country_macro.py curve <ISO2>      the government yield curve now, a month ago and a year ago
    python country_macro.py sources           which source serves which indicator for which country (no network)

Countries: AU BR CA CN DE ES FR GB HK ID IN IT JP KR MY RU SG TR TW US VN.

Sources, none needs a key: BIS (policy rates, daily, days to weeks late), OECD (key indicators and consumer
prices), IMF (consumer prices, reserves, World Economic Outlook), Eurostat, and the central banks, statistics offices
and finance ministries in FETCHERS. A national source goes on top of the BIS or OECD history when it is fresher.

In an answer
  * dates are period ends for monthly, quarterly and yearly values;
  * "previous" of a policy rate is the rate before the last change and "previous_period" the day of that change (null
    when the source does not say it); of anything else the value of the period before;
  * a value older than 15 months (yearly: 30 months; policy rate: 45 days) is left out and listed under "missing";
  * a source that does not answer is replaced by its saved answer of the last 7 days, and the note says so.
Answers are saved for 12 hours. Every handled outcome is one JSON object and exit code 0.

Not used, because the site refuses programs or its licence does not allow it: Bank of England and UK Debt Management
Office, the ECB's data API (robots.txt names python-requests), SingStat, Hong Kong's Census and Statistics Department,
Bank Negara's website, Canada's benchmark yields (CanDeal).
"""
import csv
import html
import io
import json
import os
import re
import sys
import threading
import time
import xml.etree.ElementTree as ET
from datetime import date, datetime, timedelta, timezone
from urllib.parse import urlsplit

import requests

import fincept_connector as fc
import fincept_json
import fincept_paths
import source_terms

IDS = ("policy_rate", "cpi_yoy", "core_cpi_yoy", "gdp_yoy", "unemployment", "gov10y", "gov2y", "current_account_gdp",
       "public_debt_gdp", "fx_reserves_usd")
COUNTRIES = {  # ISO-2: name, ISO-3, currency
    "AU": ("Australia", "AUS", "AUD"), "BR": ("Brazil", "BRA", "BRL"), "CA": ("Canada", "CAN", "CAD"),
    "CN": ("China", "CHN", "CNY"), "DE": ("Germany", "DEU", "EUR"), "ES": ("Spain", "ESP", "EUR"),
    "FR": ("France", "FRA", "EUR"), "GB": ("United Kingdom", "GBR", "GBP"), "HK": ("Hong Kong", "HKG", "HKD"),
    "ID": ("Indonesia", "IDN", "IDR"), "IN": ("India", "IND", "INR"), "IT": ("Italy", "ITA", "EUR"),
    "JP": ("Japan", "JPN", "JPY"), "KR": ("South Korea", "KOR", "KRW"), "MY": ("Malaysia", "MYS", "MYR"),
    "RU": ("Russia", "RUS", "RUB"), "SG": ("Singapore", "SGP", "SGD"), "TR": ("Turkey", "TUR", "TRY"),
    "TW": ("Taiwan", "TWN", "TWD"), "US": ("United States", "USA", "USD"), "VN": ("Vietnam", "VNM", "VND")}
EURO = ("DE", "ES", "FR", "IT")

TTL_S = 12 * 3600
SAVED_S = 7 * 86400      # how long a saved answer may stand in for a source that does not answer
DEADLINE_S = 13.5        # the whole command; a source that needs longer is reported as not answering
TIMEOUT_S = 12
HOST_GAP_S = 0.5         # at most two requests a second to one host
HISTORY_YEARS = 10
HISTORY_POINTS = 200

_session = fc.http_session()
_hosts = {}
_hosts_lock = threading.Lock()


# ── Requests ─────────────────────────────────────────────────────────────────────────────────────

def _wait_turn(url):
    host = urlsplit(url).netloc
    with _hosts_lock:
        now = time.monotonic()
        turn = max(now, _hosts.get(host, 0))
        _hosts[host] = turn + HOST_GAP_S
    time.sleep(turn - now)


def _get(url, method="GET", **kwargs):
    _wait_turn(url)
    r = _session.request(method, url, timeout=TIMEOUT_S, **kwargs)
    r.raise_for_status()
    return r


def _today():
    return datetime.now(timezone.utc).date()


def _start(years=HISTORY_YEARS):
    return fc.ago(years=years)


# ── Small parsers ────────────────────────────────────────────────────────────────────────────────

def period_end(text):
    """The last day of a period: 2026, 2026-11, 2026-M11, 2026M11, 2026-Q3, 2026Q3; a full date stays."""
    text = str(text).strip()
    if re.fullmatch(r"\d{4}-\d\d-\d\d", text):
        return text
    m = re.fullmatch(r"(\d{4})(?:-?Q([1-4])|(?:-M?|M)(\d{1,2}))?", text)
    if not m:
        raise ValueError(f"unknown period {text!r}")
    year, month = int(m[1]), int(m[2]) * 3 if m[2] else int(m[3] or 12)
    if not 1 <= month <= 12:
        raise ValueError(f"unknown period {text!r}")
    first_of_next = date(year + month // 12, month % 12 + 1, 1)
    return (first_of_next - timedelta(days=1)).isoformat()


def _num(text):
    """A published figure, or None for a blank, "-", "." or "NA" cell."""
    try:
        value = float(str(text).replace(",", "").replace("%", "").strip())
    except ValueError:
        return None
    return value if abs(value) != float("inf") and value == value else None


def _series(pairs):
    """[[date, value]] in order, one value per date, without gaps."""
    return [[d, v] for d, v in sorted({d: v for d, v in pairs if v is not None}.items())]


def _day(text, *formats):
    for fmt in formats:
        try:
            return datetime.strptime(text.strip(), fmt).date().isoformat()
        except ValueError:
            continue
    return None


def _page_text(page):
    page = re.sub(r"(?is)<(script|style)\b.*?</\1>", " ", page)
    return re.sub(r"\s+", " ", html.unescape(re.sub(r"<[^>]+>", " ", page))).strip()


def _html_rows(page):
    """The cells of every table row of a page."""
    return [[_page_text(c) for c in re.findall(r"(?is)<t[dh]\b[^>]*>(.*?)</t[dh]>", row)]
            for row in re.findall(r"(?is)<tr\b[^>]*>(.*?)</tr>", page)]


def _changes(points):
    """A daily rate as its first value, every change and its last value."""
    return [p for i, p in enumerate(points) if i in (0, len(points) - 1) or p[1] != points[i - 1][1]]


def _yoy(points):
    """Change on the same period a year earlier, in percent."""
    values = {d[:7]: v for d, v in points}
    out = []
    for d, v in points:
        base = values.get(f"{int(d[:4]) - 1}{d[4:7]}")
        if base:
            out.append([d, (v / base - 1) * 100])
    return out


def _ratio4(flows, gdp):
    """The last four quarters of a flow in percent of the last four quarters of GDP."""
    base = dict(map(tuple, gdp))
    rows = [(d, v, base[d]) for d, v in flows if base.get(d)]
    return [[rows[i][0], sum(r[1] for r in rows[i - 3:i + 1]) / sum(r[2] for r in rows[i - 3:i + 1]) * 100]
            for i in range(3, len(rows)) if _months(rows[i - 3][0], rows[i][0]) == 9]


def _months(a, b):
    return (int(b[:4]) - int(a[:4])) * 12 + int(b[5:7]) - int(a[5:7])


# ── Sources used by many countries ───────────────────────────────────────────────────────────────

def bis_policy():
    import bis_bulk

    _wait_turn(bis_bulk.URL)
    r = bis_bulk.session.get(bis_bulk.URL.format("WS_CBPOL"), timeout=TIMEOUT_S)
    r.raise_for_status()
    return parse_bis(r.content)


def parse_bis(content):
    import bis_bulk
    from sdmx_json import flatten

    codes = "+".join([c for c in COUNTRIES if c not in EURO] + ["XM"])
    out = {}
    for s in flatten(bis_bulk.parse(content, f"D.{codes}", start=_start())):
        points = _series((o["period"], _num(o["value"])) for o in s["observations"])
        if points:
            out[s["key"].split(".")[1]] = _changes(points)
    return out


OECD = "https://sdmx.oecd.org/public/rest/data/"
KEI_COUNTRIES = "AUS+BRA+CAN+CHN+DEU+ESP+FRA+GBR+IDN+IND+ITA+JPN+KOR+TUR+USA"
KEI = {"B1GQ_Q": "gdp", "CA_GDP": "ca", "UNEMP": "une", "IRLT": "10"}


def _oecd(flow, key):
    r = _get(f"{OECD}{flow}/{key}?startPeriod={int(_start()[:4]) - 1}-12&dimensionAtObservation=AllDimensions"
             "&format=csvfile")
    return r.content.decode("utf-8-sig")


def parse_oecd(text, column, names):
    """{"AUS.gdp": points} from a csvfile answer: `names` maps the codes in `column` to our short names."""
    found = {}
    for row in csv.DictReader(io.StringIO(text)):
        name = names.get(row[column])
        if name:
            found.setdefault(f"{row['REF_AREA']}.{name}", []).append((period_end(row["TIME_PERIOD"]),
                                                                       _num(row["OBS_VALUE"])))
    if not found:
        raise ValueError("no data in the answer")
    return {k: _series(v) for k, v in found.items()}


def oecd_kei():
    text = _oecd("OECD.SDD.STES,DSD_KEI@DF_KEI,4.0",
                 f"{KEI_COUNTRIES}.M+Q.{'+'.join(KEI)}.GR+PT_B1GQ+PT_LF+PA..._Z+GY")
    # Rates come monthly and quarterly: keep the monthly rows of those.
    lines = text.splitlines()
    head = lines[0].split(",")
    freq, measure = head.index("FREQ"), head.index("MEASURE")
    kept = [ln for ln in lines[1:] if (ln.split(",")[freq] == "Q") == (ln.split(",")[measure] in ("B1GQ_Q", "CA_GDP"))]
    return parse_oecd("\n".join([lines[0]] + kept), "MEASURE", KEI)


def oecd_cpi(flow, countries):
    text = _oecd(flow, f"{countries}.M.N.CPI.PA._T+_TXCP01_NRG.N.GY")
    return parse_oecd(text, "EXPENDITURE", {"_T": "cpi", "_TXCP01_NRG": "core"})


IMF = "https://api.imf.org/external/sdmx/"


def parse_imf(content, by):
    """{key: points} of an SDMX 2.1 answer: the key is made of the series attributes in `by`."""
    out = {}
    for s in ET.fromstring(content).iter():
        if s.tag.rsplit("}", 1)[-1] == "Series":
            points = _series((period_end(o.get("TIME_PERIOD")), _num(o.get("OBS_VALUE"))) for o in s
                             if o.tag.rsplit("}", 1)[-1] == "Obs")
            if points:
                out[".".join(s.get(a) for a in by)] = points
    if not out:
        raise ValueError("no data in the answer")
    return out


def _imf(flow, key, by, start=None):
    return parse_imf(_get(f"{IMF}2.1/data/{flow}/{key}?startPeriod={start or _start()[:7]}").content, by)


def imf_reserves():
    from sdmx_json import flatten

    codes = "+".join(v[1] for c, v in COUNTRIES.items() if c not in ("TW", "VN"))
    r = _get(f"{IMF}3.0/data/dataflow/IMF.STA/IRFCL/+/{codes}.IRFCLDT1_IRFCL65_USD.S1XS1311.M?lastNObservations=120",
             headers={"Accept": "application/vnd.sdmx.data+json;version=2.0.0"})
    return {s["dimensions"]["COUNTRY"]["id"]: _series((period_end(o["period"]), o["value"]) for o in s["observations"])
            for s in flatten(r.json())}


def imf_outlook():
    codes = "+".join(v[1] for v in COUNTRIES.values())
    found = _imf("WEO", f"{codes}.NGDP_RPCH+LUR+BCA_NGDPD+GGXWDG_NGDP.A", ("COUNTRY", "INDICATOR"), _start()[:4])
    # The outlook runs five years ahead: only years that are over count.
    return {k: [p for p in points if p[0] < _today().isoformat()] for k, points in found.items()}


def imf_russia():
    gdp = _imf("QNEA", "RUS.B1GQ.Q.NSA.XDC.Q", ("COUNTRY",), fc.ago(years=HISTORY_YEARS + 1, fmt="%Y"))
    return {"gdp": _yoy(gdp["RUS"])}


# ── Central banks, statistics offices, finance ministries ────────────────────────────────────────

def parse_eurostat(answer):
    """{country: points} of a JSON-stat answer with the dimensions geo and time."""
    size, dims = answer["size"], answer["dimension"]
    geo, times = (sorted(dims[d]["category"]["index"].items(), key=lambda kv: kv[1]) for d in ("geo", "time"))
    n = size[answer["id"].index("time")]
    return {g: _series((period_end(t), _num(answer["value"].get(str(i * n + j)))) for t, j in times) for g, i in geo}


def eurostat_10y():
    return parse_eurostat(_get("https://ec.europa.eu/eurostat/api/dissemination/statistics/1.0/data/irt_lt_mcby_m",
                               params={"geo": ["DE", "ES", "FR", "IT"], "sinceTimePeriod": _start()[:7],
                                       "lang": "EN"}).json())


BDE = "https://www.bde.es/webbe/es/estadisticas/compartido/datos/csv/"
SPANISH_MONTHS = {m: i for i, m in enumerate("ENE FEB MAR ABR MAY JUN JUL AGO SEP OCT NOV DIC".split(), 1)}


def parse_bde(content, columns):
    """`columns`: series code in the first line -> our key."""
    rows = list(csv.reader(io.StringIO(content.decode("latin-1"))))
    at = {i: columns[c] for i, c in enumerate(rows[0]) if c in columns}
    out = {k: [] for k in at.values()}
    start = _start()
    for row in rows[1:]:
        m = re.fullmatch(r"(\d\d) ([A-Z]{3}) (\d{4})", row[0]) if row else None
        if m and m[2] in SPANISH_MONTHS:
            day = f"{m[3]}-{SPANISH_MONTHS[m[2]]:02d}-{m[1]}"
            if day >= start:
                for i, k in at.items():
                    out[k].append((day, _num(row[i])))
    return {k: _series(v) for k, v in out.items()}


def bde_ecb():
    return {"rate": _changes(parse_bde(_get(BDE + "ti_1_1.csv").content, {"D_DNBCEB72": "rate"})["rate"])}


def bde_yields():
    return parse_bde(_get(BDE + "ti_1_3.csv").content, {"D_DTES00U7": "1", "D_G0B1F0ZN": "3", "D_G0B1F0ZO": "5",
                                                        "D_G0B1F0ZP": "10", "D_G0B1F0ZQ": "15"})


def parse_aft(page):
    found = re.findall(r"Date (\d\d \w+ \d{4}) Value ([\d.]+)%", _page_text(page))
    if not found:
        raise ValueError("no TEC 10 values on the page")
    return {"10": _series((_day(d, "%d %B %Y"), _num(v)) for d, v in found)}


def aft_tec10():
    return parse_aft(_get("https://www.aft.gouv.fr/en/today-tec-10-index").text)


BUNDESBANK = "https://api.statistiken.bundesbank.de/rest/data/BBSIS/D.I.ZST.ZI.EUR.S1311.B.A604.{}.R.A.A._Z._Z.A"


def bundesbank_curve():
    from sdmx_json import flatten

    terms = "+".join(f"R{y:02d}XX" for y in (1, 2, 3, 5, 7, 10, 15, 20, 30))
    r = _get(BUNDESBANK.format(terms), params={"startPeriod": _start(), "detail": "dataonly"},
             headers={"Accept": "application/vnd.sdmx.data+json;version=1.0.0"})
    out = {}
    for s in flatten(r.json()):
        years = re.search(r"\.R(\d\d)XX\.", s["key"])
        out[str(int(years[1]))] = _series((o["period"], _num(o["value"])) for o in s["observations"])
    return out


def parse_boc_curve(text):
    """Zero-coupon rates: decimals in columns named by hundredths of a year (ZC1000YR is ten years)."""
    rows = list(csv.reader(io.StringIO(text)))
    at = {}
    for i, name in enumerate(rows[0]):
        m = re.fullmatch(r"ZC(\d+)YR", name.strip())
        if m and int(m[1]) / 100 in (0.25, 0.5, 1, 2, 3, 5, 7, 10, 15, 20, 30):
            at[i] = f"{int(m[1]) / 100:g}"
    return {k: _series((r[0], None if _num(r[i]) is None else _num(r[i]) * 100) for r in rows[1:] if len(r) > i)
            for i, k in at.items()}


def boc_curve():
    return parse_boc_curve(_get("https://www.bankofcanada.ca/stats/results/csv", params={
        "lookupPage": "lookup_yield_curve.php", "startRange": "1986-01-01", "searchRange": "",
        "dFrom": fc.ago(months=14), "dTo": _today().isoformat(), "submit": "Submit"}).text)


def boc_rate():
    rows = _get("https://www.bankofcanada.ca/valet/observations/V39079/json", params={"recent": 60}).json()
    return {"rate": _series((o["d"], _num(o["V39079"]["v"])) for o in rows["observations"] if "V39079" in o)}


def _bcb(series, start):
    rows = _get(f"https://api.bcb.gov.br/dados/serie/bcdata.sgs.{series}/dados", params={
        "formato": "json", "dataInicial": start, "dataFinal": _today().strftime("%d/%m/%Y")}).json()
    return [(_day(r["data"], "%d/%m/%Y"), _num(r["valor"])) for r in rows]


def bcb_rate():
    return {"rate": _series(_bcb(432, fc.ago(days=90, fmt="%d/%m/%Y")))}


def bcb_unemployment():
    return {"une": _series((period_end(d[:7]), v) for d, v in _bcb(24369, fc.ago(years=HISTORY_YEARS, fmt="%d/%m/%Y")))}


def rba_yields():
    import rba_data

    rows = list(csv.reader(io.StringIO(_get(rba_data.BASE_URL + "/f2-data.csv").content.decode("utf-8-sig", "replace"))))
    return parse_rba(rows)


def parse_rba(rows):
    title = next(r for r in rows if r and r[0] == "Title")
    at = {i: m[1] for i, t in enumerate(title) if (m := re.fullmatch(r"Australian Government (\d+) year bond", t.strip()))}
    out = {k: [] for k in at.values()}
    for r in rows:
        day = _day(r[0], "%d-%b-%Y") if r else None
        if day and day >= _start():
            for i, k in at.items():
                out[k].append((day, _num(r[i]) if i < len(r) else None))
    return {k: _series(v) for k, v in out.items()}


MOF = "https://www.mof.go.jp/english/policy/jgbs/reference/interest_rate/"


def parse_mof(text):
    rows = list(csv.reader(io.StringIO(text)))
    head = next(r for r in rows if r and r[0] == "Date")
    out = {h[:-1]: [] for h in head[1:] if re.fullmatch(r"\d+Y", h)}
    for r in rows:
        day = _day(r[0], "%Y/%m/%d") if r else None
        if day and day >= _start():
            for h, cell in zip(head[1:], r[1:]):
                if h[:-1] in out:
                    out[h[:-1]].append((day, _num(cell)))
    return {k: _series(v) for k, v in out.items()}


def mof_history():
    return parse_mof(_get(MOF + "historical/jgbcme_all.csv").content.decode("cp932", "replace"))


def mof_month():
    return parse_mof(_get(MOF + "jgbcme.csv").content.decode("cp932", "replace"))


UST_TERMS = {"month_1": 1 / 12, "month_3": 0.25, "month_6": 0.5, "year_1": 1, "year_2": 2, "year_3": 3, "year_5": 5,
             "year_7": 7, "year_10": 10, "year_20": 20, "year_30": 30}


def us_yields():
    from federal_reserve_data import FederalReserveWrapper

    return parse_us(FederalReserveWrapper().get_treasury_rates(fc.ago(months=14)))


def parse_us(answer):
    if not answer.get("success"):
        raise ValueError(answer.get("error") or "no yields")
    return {f"{years:.4g}": _series((r["date"], None if r[name] is None else r[name] * 100) for r in answer["data"])
            for name, years in UST_TERMS.items()}


def parse_chinamoney(answer):
    records = answer.get("records") or []
    if not records:
        raise ValueError("no data in the answer")
    return {k: _series((_day(r["dateString"], "%d %b %Y"), _num(r[f])) for r in records)
            for k, f in (("1", "oneRate"), ("10", "tenRate"))}


def chinamoney_yields():
    return parse_chinamoney(_get(
        "https://www.chinamoney.com.cn/ags/ms/cm-u-bk-currency/SddsIntrRateGovYldHis", "POST",
        params={"lang": "EN", "startDate": fc.ago(days=30), "endDate": _today().isoformat(), "pageNum": 1,
                "pageSize": 50}).json())


HKMA = "https://api.hkma.gov.hk/public/market-data-and-statistics/"
HKMA_BULLETIN = HKMA + "monthly-statistical-bulletin/"


def _hkma(url, **params):
    return _get(url, params=params).json()["result"]["records"]


def hkma_rate():
    return {"rate": _series((r["end_of_date"], _num(r["disc_win_base_rate"])) for r in _hkma(
        HKMA + "daily-monetary-statistics/daily-figures-interbank-liquidity", pagesize=60))}


def parse_hkma_economy(records):
    records = [r for r in records if not r["end_of_month"].endswith("-00")]  # yearly totals

    def column(name):
        return _series((period_end(r["end_of_month"]), _num(r[name])) for r in records)

    return {"gdp": _yoy(column("real_gdp")), "une": column("unemploy_rate"),
            "ca": _ratio4(column("curr_acc_bal"), column("nominal_gdp"))}


def hkma_economy():
    return parse_hkma_economy(_hkma(HKMA_BULLETIN + "financial/economic-statistics", pagesize=100))


def hkma_notes():
    daily = [(r["end_of_day"], _num(r["efn_2y"])) for r in _hkma(HKMA_BULLETIN + "efbn/efbn-yield-daily", pagesize=300)]
    now = [(r["end_of_date"], _num(r["yield"])) for r in _hkma(
        HKMA + "daily-monetary-statistics/efbn-indicative-price", segment="IndicativePrice", pagesize=7)
        if r["term"] == "2 YR"]
    return {"2": _series(daily + now)}


HK_BONDS = ("https://www.hkma.gov.hk/media/eng/doc/market-data-and-statistics/monthly-statistical-bulletin/"
            "T10040301.xls")
HK_TERMS = ("3", "5", "7", "10", "15", "20")


def parse_hk_bonds(rows):
    """The benchmark sheet: a date in the third column, then the indicative yields in the order of HK_TERMS."""
    out = {k: [] for k in HK_TERMS}
    for r in rows:
        if len(r) > 8 and isinstance(r[2], datetime):
            for k, v in zip(HK_TERMS, r[3:9]):
                out[k].append((r[2].date().isoformat(), _num(v) or None))
    return {k: _series(v) for k, v in out.items()}


def hk_bonds():
    import pandas as pd  # an old .xls workbook: nothing in the standard library reads it

    sheet = pd.read_excel(io.BytesIO(_get(HK_BONDS).content), sheet_name=0, header=None)
    return parse_hk_bonds([[c.to_pydatetime() if isinstance(c, pd.Timestamp) else c for c in row]
                           for row in sheet.values.tolist()])


MAS = "https://eservices.mas.gov.sg/statistics/api/v1/bondsandbills/m/pricesandyields_chart"
MAS_COLUMNS = {"bid_6m_tbill_yield": "0.5", "bid_1y_tbill_yield": "1", "bid_2y_bond_yield": "2", "bid_5y_bond_yield": "5",
               "bid_10y_bond_yield": "10", "bid_15y_bond_yield": "15", "bid_20y_bond_yield": "20",
               "bid_30y_bond_yield": "30", "bid_50y_bond_yield": "50"}


def parse_mas(answer):
    records = answer["result"]["records"]
    return {k: _series((r["end_of_period"], _num(r[c])) for r in records) for c, k in MAS_COLUMNS.items()}


def mas_yields():
    return parse_mas(_get(MAS, params={"rows": 2600, "sort": "end_of_period desc", "filters": "product_type:B"}).json())


def _data_gov_my(dataset, column, **params):
    rows = _get("https://api.data.gov.my/data-catalogue", params={"id": dataset, "sort": "-date", "limit": 121,
                                                                  **params}).json()
    return [(r["date"][:7], _num(r[column])) for r in rows]


def malaysia_cpi():
    return {name: _series((period_end(d), v) for d, v in _data_gov_my(f"cpi_{dataset}_inflation", "inflation_yoy",
                                                                    filter="overall@division"))
            for name, dataset in (("cpi", "headline"), ("core", "core"))}


def malaysia_activity():
    gdp = _data_gov_my("gdp_qtr_real", "value", filter="growth_yoy@series")
    # A quarter is dated by its first month.
    return {"gdp": _series((period_end(f"{d[:4]}-{int(d[5:7]) + 2:02d}"), v) for d, v in gdp),
            "une": _series((period_end(d), v) for d, v in _data_gov_my("lfs_month_sa", "u_rate"))}


def bnm_rate():
    d = _get("https://api.bnm.gov.my/public/opr", headers={"Accept": "application/vnd.BNM.API.v1+json"}).json()["data"]
    return {"rate": [[d["date"], _num(d["new_opr_level"])]]}


CBR = "https://www.cbr.ru/eng/hd_base/"


def _cbr(page, start):
    return _get(CBR + page, params={"UniDbQuery.Posted": "True", "UniDbQuery.From": start,
                                    "UniDbQuery.To": _today().strftime("%d.%m.%Y")}).text


def parse_cbr_rate(page):
    return {"rate": _series((_day(r[0], "%d.%m.%Y"), _num(r[1])) for r in _html_rows(page)
                            if len(r) == 2 and _day(r[0], "%d.%m.%Y"))}


def cbr_rate():
    return parse_cbr_rate(_cbr("KeyRate/", fc.ago(days=60, fmt="%d.%m.%Y")))


def parse_cbr_curve(page):
    terms, out = [], {}
    for r in _html_rows(page):
        numbers = [_num(c.replace(",", ".")) for c in r]
        if len(r) >= 12 and all(n is not None for n in numbers):
            terms = [f"{n:g}" for n in numbers]
        elif terms and len(r) == len(terms) + 1 and _day(r[0], "%d.%m.%Y"):
            for k, cell in zip(terms, r[1:]):
                out.setdefault(k, []).append((_day(r[0], "%d.%m.%Y"), _num(cell)))
    if not out:
        raise ValueError("no curve on the page")
    return {k: _series(v) for k, v in out.items()}


def cbr_curve():
    return parse_cbr_curve(_cbr("zcyc_params/", fc.ago(months=14, fmt="%d.%m.%Y")))


def parse_rbi(page):
    """Repo rate and the ten-year benchmark ("6.94% GS 2036 : 7.2689% #", dated by "# as on ...")."""
    text = _page_text(page)
    rate = re.search(r"Policy Repo Rate\s*:\s*([\d.]+)%", text)
    asof = re.search(r"\(As at [^)]*? of (\w+ \d{1,2}, \d{4})\)", text)
    out = {}
    if rate and asof:
        out["rate"] = [[_day(asof[1], "%B %d, %Y"), _num(rate[1])]]
    bonds = re.search(r"# as on (\w+ \d{1,2}, \d{4})", text)
    if bonds:
        day = _day(bonds[1], "%B %d, %Y")
        for matures, value in re.findall(r"GS (\d{4})\s*:\s*([\d.]+)%", text):
            if int(matures) - int(day[:4]) == 10:
                out["10"] = [[day, _num(value)]]
    if not out:
        raise ValueError("no rates on the page")
    return out


def rbi_home():
    return parse_rbi(_get("https://www.rbi.org.in/").text)


CBC_TW = "https://cpx.cbc.gov.tw/API/DataAPI/Get"


def parse_cbc_home(page):
    text = _page_text(page)
    rate = re.search(r"Discount Rate (\d{4}-\d\d-\d\d) ([\d.]+)%", text)
    seen = re.search(r"Overnight Call-loan Rate (\d{4}-\d\d-\d\d) ", text)
    fx = re.search(r"Foreign Exchange Reserves (\d{4}-\d\d-\d\d) ?\(US\$ Billion\) ([\d.]+)", text)
    out = {}
    if rate:  # in force since the first date, still shown on the second
        value = _num(rate[2])
        out["rate"] = _series([(rate[1], value)] + ([(seen[1], value)] if seen and seen[1] > rate[1] else []))
    if fx:
        out["fx"] = [[fx[1], _num(fx[2]) * 1e9]]
    if not out:
        raise ValueError("no key indicators on the page")
    return out


def cbc_home():
    return parse_cbc_home(_get("https://www.cbc.gov.tw/en/mp-2.html").text)


def parse_cbc(answer, column, scale=1):
    """One column (1 = the first after the period) of a CBC item."""
    out = []
    for r in answer["data"]["dataSets"]:
        day = _day(r[0], "%Y%m%d") if re.fullmatch(r"\d{8}", r[0]) else period_end(r[0])
        value = _num(r[column])
        if value is not None:
            out.append((day, value * scale))
    return _series(out)


def _cbc(item):
    return _get(CBC_TW, params={"FileName": item}).json()


def cbc_series():
    return {"rate": parse_cbc(_cbc("EG28D01en"), 1), "10": parse_cbc(_cbc("EG43M01en"), 20),
            "fx": parse_cbc(_cbc("EF07M01en"), 4, 1e6)}


DGBAS = "https://nstatdb.dgbas.gov.tw/dgbasAll/webMain.aspx?sdmx/"


def parse_dgbas(answer):
    """{field number: points}; periods still to come are filled with zeros."""
    body = answer["data"]
    dims = body["structure"]["dimensions"]
    periods = [v["id"] for v in dims["observation"][0]["values"]]
    out = {}
    for key, s in body["dataSets"][0]["series"].items():
        points = _series((period_end(periods[int(i)]), _num(v[0])) for i, v in s["observations"].items())
        while points and points[-1][1] == 0:
            points.pop()
        out[dims["series"][0]["values"][int(key.split(":")[0])]["id"]] = points
    return out


def _dgbas(query, start, end):
    return parse_dgbas(_get(f"{DGBAS}{query}&startTime={start}&endTime={end}").json())


def taiwan_statistics():
    year = _today().year
    first = year - HISTORY_YEARS - 1
    accounts = _dgbas("a018101010/3+5...Q.", f"{first}-Q1", f"{year}-Q4")
    balance = parse_cbc(_cbc("BPP2Q01en"), 1)
    return {"cpi": _yoy(_dgbas("a030101015/1...M.", f"{first}-01", f"{year}-12")["1"]),
            "une": _dgbas("a040107010/12.1..M.", f"{first}-01", f"{year}-12")["12"],
            "gdp": accounts["3"], "ca": _ratio4(balance, accounts["5"])}


def parse_sbv(page):
    text = _page_text(page)
    rate = re.search(r"Lãi suất tái cấp vốn\s+([\d,.]+)%", text)
    day = re.search(r"Ngày áp dụng:\s*(\d\d/\d\d/\d{4})", text)
    if not (rate and day):
        raise ValueError("no refinancing rate on the page")
    return {"rate": [[_day(day[1], "%d/%m/%Y"), float(rate[1].replace(",", "."))]]}


def sbv_rate():
    return parse_sbv(_get("https://sbv.gov.vn/vi/l%C3%A3i-su%E1%BA%A5t1").text)


HNX = "https://www.hnx.vn/ModuleReportBonds/Bond_YieldCurve/SearchAndNextPageYieldCurveData"


def parse_hnx(page):
    """{years: par yield}: "10 năm" is ten years, "6 tháng" six months; empty for a day without a curve."""
    out = {}
    for r in _html_rows(page):
        m = re.fullmatch(r"(\d+) (năm|tháng)", r[0]) if len(r) >= 3 else None
        value = _num(r[2].replace(",", ".")) if m else None
        if value is not None:
            out[f"{int(m[1]) / (12 if m[2] == 'tháng' else 1):g}"] = value
    return out


def hnx_curve():
    today, out = _today(), {}
    for back in (0, 30, 365):
        day = today - timedelta(days=back)
        for _ in range(5):  # the last trading day on or before it
            while day.weekday() > 4:
                day -= timedelta(days=1)
            curve = parse_hnx(_get(HNX, "POST", data={"pDate": day.strftime("%d/%m/%Y")}).text)
            if curve:
                break
            day -= timedelta(days=1)
        for k, v in curve.items():
            out.setdefault(k, []).append((day.isoformat(), v))
    return {k: _series(v) for k, v in out.items()}


# ── Tables: who serves what ──────────────────────────────────────────────────────────────────────

FETCHERS = {  # name: function, source shown to the user, its page
    "bis": (bis_policy, "BIS", "https://data.bis.org/topics/CBPOL"),
    "kei": (oecd_kei, "OECD", "https://data-explorer.oecd.org/vis?df[id]=DSD_KEI@DF_KEI"),
    "cpi99": (lambda: oecd_cpi("OECD.SDD.TPS,DSD_PRICES@DF_PRICES_ALL,1.0", "AUS+BRA+CHN+DEU+GBR+IDN+IND+KOR+USA"),
              "OECD", "https://data-explorer.oecd.org/vis?df[id]=DSD_PRICES@DF_PRICES_ALL"),
    "cpi18": (lambda: oecd_cpi("OECD.SDD.TPS,DSD_PRICES_COICOP2018@DF_PRICES_C2018_ALL,1.0", "CAN+ESP+FRA+ITA+JPN+TUR"),
              "OECD", "https://data-explorer.oecd.org/vis?df[id]=DSD_PRICES_COICOP2018@DF_PRICES_C2018_ALL"),
    "imf_cpi": (lambda: _imf("CPI", "HKG+RUS+SGP+VNM.CPI._T.YOY_PCH_PA_PT.M", ("COUNTRY",)), "IMF",
                "https://data.imf.org/en/datasets/IMF.STA:CPI"),
    "imf_fx": (imf_reserves, "IMF", "https://data.imf.org/en/datasets/IMF.STA:IRFCL"),
    "weo": (imf_outlook, "IMF WEO", "https://data.imf.org/en/datasets/IMF.RES:WEO"),
    "imf_ru": (imf_russia, "IMF", "https://data.imf.org/en/datasets/IMF.STA:QNEA"),
    "imf_ru_une": (lambda: _imf("LS", "RUS.U.PT.M", ("COUNTRY",)), "IMF", "https://data.imf.org/en/datasets/IMF.STA:LS"),
    "eurostat": (eurostat_10y, "Eurostat", "https://ec.europa.eu/eurostat/databrowser/view/irt_lt_mcby_m"),
    "ecb": (bde_ecb, "ECB, via Bank of Spain", "https://www.bde.es/webbe/en/estadisticas/temas/tipos-interes.html"),
    "bde": (bde_yields, "Bank of Spain", "https://www.bde.es/webbe/en/estadisticas/temas/tipos-interes.html"),
    "aft": (aft_tec10, "Agence France Trésor", "https://www.aft.gouv.fr/en/today-tec-10-index"),
    "buba": (bundesbank_curve, "Bundesbank", "https://www.bundesbank.de/en/statistics/money-and-capital-markets"),
    "boc": (boc_rate, "Bank of Canada", "https://www.bankofcanada.ca/core-functions/monetary-policy/key-interest-rate/"),
    "boc_curve": (boc_curve, "Bank of Canada", "https://www.bankofcanada.ca/rates/interest-rates/bond-yield-curves/"),
    "bcb": (bcb_rate, "Banco Central do Brasil", "https://www.bcb.gov.br/en/monetarypolicy/interestrates"),
    "bcb_une": (bcb_unemployment, "IBGE, via Banco Central do Brasil", "https://www3.bcb.gov.br/sgspub"),
    "rba": (rba_yields, "Reserve Bank of Australia", "https://www.rba.gov.au/statistics/tables/"),
    "mof_all": (mof_history, "Ministry of Finance Japan", MOF + "index.htm"),
    "mof": (mof_month, "Ministry of Finance Japan", MOF + "index.htm"),
    "ust": (us_yields, "US Treasury", "https://home.treasury.gov/resource-center/data-chart-center/interest-rates"),
    "cfets": (chinamoney_yields, "ChinaMoney (CFETS)", "https://www.chinamoney.com.cn/english/"),
    "hkma": (hkma_rate, "HKMA", "https://apidocs.hkma.gov.hk/"),
    "hkma_eco": (hkma_economy, "HKMA", "https://apidocs.hkma.gov.hk/"),
    "hkma_efn": (hkma_notes, "HKMA", "https://apidocs.hkma.gov.hk/"),
    "hkma_gov": (hk_bonds, "HKMA", HK_BONDS),
    "mas": (mas_yields, "MAS", "https://eservices.mas.gov.sg/statistics/fdanet/BenchmarkPricesAndYields.aspx"),
    "my_cpi": (malaysia_cpi, "DOSM (data.gov.my)", "https://data.gov.my/data-catalogue/cpi_headline_inflation"),
    "my_eco": (malaysia_activity, "DOSM (data.gov.my)", "https://data.gov.my/data-catalogue/gdp_qtr_real"),
    "bnm": (bnm_rate, "Bank Negara Malaysia", "https://api.bnm.gov.my/"),
    "cbr": (cbr_rate, "Bank of Russia", CBR + "KeyRate/"),
    "cbr_curve": (cbr_curve, "Bank of Russia", CBR + "zcyc_params/"),
    "rbi": (rbi_home, "Reserve Bank of India", "https://www.rbi.org.in/"),
    "cbc": (cbc_home, "Central Bank, Taiwan", "https://www.cbc.gov.tw/en/mp-2.html"),
    "cbc_api": (cbc_series, "Central Bank, Taiwan", "https://cpx.cbc.gov.tw/"),
    "dgbas": (taiwan_statistics, "DGBAS", "https://nstatdb.dgbas.gov.tw/"),
    "sbv": (sbv_rate, "State Bank of Vietnam", "https://sbv.gov.vn/vi/l%C3%A3i-su%E1%BA%A5t1"),
    "hnx": (hnx_curve, "Hanoi Stock Exchange", "https://www.hnx.vn/en-gb/trai-phieu/duong-cong-loi-suat.html"),
}

UNDATED = {"rbi", "sbv"}  # pages that show the rate in force without the day it was set

POLICY_NAMES = {
    "AU": "RBA cash rate target", "BR": "Selic target", "CA": "Overnight rate target", "CN": "Loan prime rate, 1 year",
    "GB": "Bank Rate", "HK": "HKMA base rate", "ID": "BI-Rate", "IN": "RBI repo rate", "JP": "BoJ overnight call rate target",
    "KR": "Bank of Korea base rate", "MY": "Overnight policy rate", "RU": "Bank of Russia key rate",
    "TR": "One-week repo rate", "TW": "CBC discount rate", "US": "Federal funds target, midpoint",
    "VN": "SBV refinancing rate", **{c: "ECB deposit facility rate" for c in EURO}}
NAMES = {"cpi_yoy": "Consumer prices, yearly change", "core_cpi_yoy": "Core consumer prices, yearly change",
         "gdp_yoy": "Real GDP, yearly change", "unemployment": "Unemployment rate", "gov10y": "10-year government yield",
         "gov2y": "2-year government yield", "current_account_gdp": "Current account, % of GDP",
         "public_debt_gdp": "Government gross debt, % of GDP", "fx_reserves_usd": "Official reserve assets"}
UNITS = {"current_account_gdp": "% of GDP", "public_debt_gdp": "% of GDP", "fx_reserves_usd": "USD"}

ADJUSTED = "Seasonally adjusted; the national headline figure may differ"
ZERO = "Zero-coupon yield"
FOUR_QUARTERS = "Last four quarters"
ESTIMATE = "IMF estimate"


def _build_table():
    """{id: {country: [(source, key, frequency, note)]}}, from the long history to the freshest values."""
    table = {i: {} for i in IDS}
    kei = {v[1] for v in COUNTRIES.values()} & set(KEI_COUNTRIES.split("+"))
    cpi18 = {"CA", "ES", "FR", "IT", "JP", "TR"}
    for c, (_, iso3, _) in COUNTRIES.items():
        table["policy_rate"][c] = [("bis", "XM" if c in EURO else c, "D", "")]
        if iso3 in kei:
            table["cpi_yoy"][c] = [("cpi18" if c in cpi18 else "cpi99", f"{iso3}.cpi", "M", "")]
            table["gdp_yoy"][c] = [("kei", f"{iso3}.gdp", "Q", ADJUSTED)]
            table["current_account_gdp"][c] = [("kei", f"{iso3}.ca", "Q", "One quarter, seasonally adjusted")]
            table["unemployment"][c] = [("kei", f"{iso3}.une", "M", "Seasonally adjusted")]
            table["gov10y"][c] = [("kei", f"{iso3}.10", "M", "Monthly average")]
        else:
            for i, code in (("gdp_yoy", "NGDP_RPCH"), ("current_account_gdp", "BCA_NGDPD"), ("unemployment", "LUR")):
                table[i][c] = [("weo", f"{iso3}.{code}", "A", ESTIMATE)]
            table["cpi_yoy"][c] = [("imf_cpi", iso3, "M", "")]
        table["public_debt_gdp"][c] = [("weo", f"{iso3}.GGXWDG_NGDP", "A", ESTIMATE)]
        table["fx_reserves_usd"][c] = [("imf_fx", iso3, "M", "Including gold")]
    for c in ("AU", "CA", "DE", "ES", "FR", "GB", "IT", "JP", "KR", "TR", "US"):
        table["core_cpi_yoy"][c] = [("cpi18" if c in cpi18 else "cpi99", f"{COUNTRIES[c][1]}.core", "M",
                                     "Without food and energy")]
    for c in ("CN", "ID", "IN"):
        table["unemployment"][c] = [("weo", f"{COUNTRIES[c][1]}.LUR", "A", ESTIMATE)]
    for c in ("BR", "ID", "TR"):  # Brazil's OECD series is the TJLP, a subsidised lending rate; the others ended
        table["gov10y"].pop(c, None)
    for c in EURO:
        table["policy_rate"][c].append(("ecb", "rate", "D", ""))
    for c in ("ES", "FR", "IT"):
        table["gov10y"][c] = [("eurostat", c, "M", "Monthly average")]
    for c, name in {"BR": "bcb", "CA": "boc", "HK": "hkma", "IN": "rbi", "MY": "bnm", "RU": "cbr"}.items():
        table["policy_rate"][c].append((name, "rate", "D", ""))
    table["policy_rate"]["TW"] = [("cbc_api", "rate", "D", ""), ("cbc", "rate", "D", "")]
    table["policy_rate"]["VN"] = [("sbv", "rate", "D", "")]
    del table["policy_rate"]["SG"]
    for c, name, note in (("AU", "rba", ""), ("CA", "boc_curve", ZERO), ("DE", "buba", ZERO), ("ES", "bde", ""),
                          ("FR", "aft", "TEC 10 index"), ("IN", "rbi", "10-year benchmark bond"),
                          *([] if source_terms.refusal("cfets") else [("CN", "cfets", "")]),
                          ("JP", "mof_all", ""), ("JP", "mof", ""), ("US", "ust", "Par yield")):
        table["gov10y"][c].append((name, "10", "D", note))
    table["gov10y"].update({
        "HK": [("hkma_gov", "10", "D", "Indicative, published monthly")], "SG": [("mas", "10", "D", "")],
        "RU": [("cbr_curve", "10", "D", ZERO)], "TW": [("cbc_api", "10", "M", "Monthly average")],
        "VN": [("hnx", "10", "D", "Par yield")]})
    table["gov2y"] = {
        "AU": [("rba", "2", "D", "")], "CA": [("boc_curve", "2", "D", ZERO)], "DE": [("buba", "2", "D", ZERO)],
        "HK": [("hkma_efn", "2", "D", "Exchange Fund Notes of the HKMA")], "SG": [("mas", "2", "D", "")],
        "JP": [("mof_all", "2", "D", ""), ("mof", "2", "D", "")], "RU": [("cbr_curve", "2", "D", ZERO)],
        "US": [("ust", "2", "D", "Par yield")], "VN": [("hnx", "2", "D", "Par yield")]}
    table["cpi_yoy"]["MY"] = [("my_cpi", "cpi", "M", "")]
    table["core_cpi_yoy"]["MY"] = [("my_cpi", "core", "M", "")]
    table["gdp_yoy"].update({"MY": [("my_eco", "gdp", "Q", "")], "HK": [("hkma_eco", "gdp", "Q", "")],
                             "RU": [("imf_ru", "gdp", "Q", "")], "TW": [("dgbas", "gdp", "Q", "")]})
    table["unemployment"].update({
        "MY": [("my_eco", "une", "M", "Seasonally adjusted")], "TW": [("dgbas", "une", "M", "")],
        "HK": [("hkma_eco", "une", "M", "Three-month average, seasonally adjusted")],
        "RU": [("imf_ru_une", "RUS", "M", "")], "BR": [("bcb_une", "une", "M", "Three-month average")]})
    table["current_account_gdp"].update({"HK": [("hkma_eco", "ca", "Q", FOUR_QUARTERS)],
                                         "TW": [("dgbas", "ca", "Q", FOUR_QUARTERS)]})
    table["cpi_yoy"]["TW"] = [("dgbas", "cpi", "M", "")]
    table["fx_reserves_usd"]["TW"] = [("cbc_api", "fx", "M", "Foreign exchange only"),
                                      ("cbc", "fx", "M", "Foreign exchange only")]
    del table["fx_reserves_usd"]["VN"]
    return table


TABLE = _build_table()

NO_SOURCE = {  # (id, country): why there is nothing
    ("policy_rate", "SG"): "MAS steers the exchange rate and sets no policy interest rate",
    ("gov10y", "BR"): "No free daily or monthly series found that answered; the OECD's long rate is a lending rate",
    ("gov10y", "ID"): "The central bank and finance ministry do not answer programs; the OECD series ended in 2024",
    ("gov10y", "TR"): "The central bank publishes yields only through its database, which needs a key",
    ("gov10y", "MY"): "Bank Negara's yield page refuses programs; the IMF series is not the 10-year bond",
    ("gov2y", "GB"): "The Bank of England and the Debt Management Office refuse programs",
    ("fx_reserves_usd", "VN"): "Vietnam does not report current reserves to the IMF",
}
NO_SOURCE_BY_ID = {"core_cpi_yoy": "No free source with a current core rate was found",
                   "gov2y": "No free official source with a 2-year yield was found"}

CURVES = {  # country: kind, sources, note
    "AU": ("par", ["rba"], "Interpolated yields of government bonds"),
    "CA": ("zero", ["boc_curve"], "Published every week, two to four weeks late"),
    "DE": ("zero", ["buba"], "Svensson curve of listed federal securities"),
    "ES": ("par", ["bde"], "Average market yields by residual maturity"),
    "HK": ("par", ["hkma_gov"], "Indicative yields, published monthly"),
    "JP": ("par", ["mof_all", "mof"], "Constant maturity"),
    "RU": ("zero", ["cbr_curve"], "Curve of the Moscow Exchange, published by the Bank of Russia"),
    "SG": ("par", ["mas"], "Benchmark issues"),
    "US": ("par", ["ust"], "Daily par yield curve"),
    "VN": ("par", ["hnx"], "Par yields"),
}


# ── Saved answers ────────────────────────────────────────────────────────────────────────────────

class SourceError(Exception):
    """A source did not deliver; the message says which and why, for the user."""


def load(name):
    """{"at": when it was fetched, "data": {key: points}, "saved": True when the source failed just now}."""
    fetch, title, _ = FETCHERS[name]
    path = fincept_paths.cache_file("country_macro", name + ".json")
    saved, age = None, None
    try:
        saved = json.loads(path.read_text(encoding="utf-8"))
        age = (datetime.now(timezone.utc) - datetime.fromisoformat(saved["at"])).total_seconds()
    except (OSError, ValueError, KeyError, TypeError):
        saved = None
    if saved and age < TTL_S:
        return saved
    try:
        data = {k: v for k, v in fetch().items() if v}
        if not data:
            raise ValueError("no data in the answer")
    except requests.exceptions.RequestException as e:
        problem = fc.request_error(title, e)
    except Exception as e:  # a changed page or file must not take the other sources with it
        problem = f"{title} sent an answer that could not be read ({type(e).__name__})"
    else:
        answer = {"at": datetime.now(timezone.utc).isoformat(timespec="seconds"), "data": data}
        try:
            fincept_paths.atomic_write_text(path, fincept_json.dumps(answer))
        except OSError:
            pass  # a full disk costs only the saved copy
        return answer
    if saved and age < SAVED_S:
        return {**saved, "saved": True}
    raise SourceError(problem)


def load_all(names):
    """{name: answer or SourceError} within DEADLINE_S; a source that is still busy then counts as silent."""
    out, queue, lock = {}, list(dict.fromkeys(names)), threading.Lock()

    def work():
        while True:
            with lock:
                if not queue:
                    return
                name = queue.pop(0)
            try:
                answer = load(name)
            except SourceError as e:
                answer = e
            with lock:
                out[name] = answer

    end = time.monotonic() + DEADLINE_S
    threads = [threading.Thread(target=work, daemon=True) for _ in range(min(8, len(queue)))]
    for t in threads:
        t.start()
    for t in threads:
        t.join(max(0, end - time.monotonic()))
    with lock:
        return {n: out.get(n) or SourceError(f"{FETCHERS[n][1]} did not answer in time") for n in dict.fromkeys(names)}


# ── Answers ──────────────────────────────────────────────────────────────────────────────────────

def splice(older, newer):
    """(points, newer_is_last): `newer` with the older points before it; `older` alone when it reaches further."""
    if not older or not newer:
        return (newer or older), bool(newer)
    if older[-1][0] > newer[-1][0]:
        return older, False
    return [p for p in older if p[0] < newer[0][0]] + newer, True


def thin(points, keep_changes=False):
    """At most HISTORY_POINTS points of the last ten years, always with the last one."""
    points = [p for p in points if p[0] >= _start()]
    if keep_changes:
        points = _changes(points)
    if len(points) <= HISTORY_POINTS:
        return points
    step = -(-len(points) // HISTORY_POINTS)
    return points[(len(points) - 1) % step::step]


def _round(value, indicator):
    return round(value) if indicator == "fx_reserves_usd" else round(value, 3)


def _too_old(indicator, freq, day):
    age = (_today() - date.fromisoformat(day)).days
    return age > (45 if indicator == "policy_rate" else 913 if freq == "A" else 457)


def last_change(points):
    """(rate before the last change, first day with the present rate)."""
    for i in range(len(points) - 1, 0, -1):
        if points[i - 1][1] != points[i][1]:
            return points[i - 1][1], points[i][0]
    return None, None


def indicator_of(country, indicator, answers):
    """(indicator object, None) or (None, reason)."""
    specs = TABLE[indicator].get(country)
    if not specs:
        return None, NO_SOURCE.get((indicator, country)) or NO_SOURCE_BY_ID.get(indicator, "No free source was found")
    points, used, problems, monthly_until = [], None, [], None
    for spec in specs:
        name, key, freq, _ = spec
        answer = answers[name]
        if isinstance(answer, SourceError):
            problems.append(str(answer))
            continue
        series = answer["data"].get(key)
        if not series:
            problems.append(f"{FETCHERS[name][1]} has no value for this country now")
            continue
        before = used
        points, newest = splice(points, series)
        if newest or not used:
            used = spec
            if before and before[2] == "M" and freq == "D" and series[0][0][:7] > _start()[:7]:
                monthly_until = series[0][0]
    if not points:
        return None, problems[0]
    name, _, freq, note = used
    if _too_old(indicator, freq, points[-1][0]):
        return None, f"The newest value at {FETCHERS[name][1]} is of {points[-1][0]}, too old to show"
    notes = [note] if note else []
    policy = indicator == "policy_rate"
    if policy:
        previous, since = last_change(points)
        if name in UNDATED and since == points[-1][0]:  # only the day the page was read
            since = None
            notes.append("The source does not give the day of the last change")
    else:
        previous, since = (points[-2][1], points[-2][0]) if len(points) > 1 else (None, None)
    if monthly_until:
        notes.append(f"Monthly averages before {monthly_until}")
    if answers[name].get("saved"):
        notes.append(f"Saved on {answers[name]['at'][:10]}; the source did not answer now")
    out = {"id": indicator, "name": POLICY_NAMES[country] if policy else NAMES[indicator],
           "value": _round(points[-1][1], indicator), "unit": UNITS.get(indicator, "%"), "period": points[-1][0],
           "previous": None if previous is None else _round(previous, indicator), "previous_period": since,
           "frequency": freq, "source": FETCHERS[name][1], "source_url": FETCHERS[name][2]}
    if notes:
        out["note"] = "; ".join(notes)
    out["history"] = [[d, _round(v, indicator)] for d, v in thin(points, policy)]
    return out, None


def _bad_country(code):
    return {"ok": False, "status": "bad_args",
            "message": f"Unknown country {code!r}: use one of {' '.join(sorted(COUNTRIES))}."}


def _fetched_at(answers):
    """When the oldest part of the answer was fetched."""
    times = [a["at"] for a in answers.values() if not isinstance(a, SourceError)]
    return datetime.fromisoformat(min(times)).strftime("%Y-%m-%dT%H:%M:%SZ")


def snapshot(country):
    if country not in COUNTRIES:
        return _bad_country(country)
    names = [spec[0] for i in IDS for spec in TABLE[i].get(country, [])]
    answers = load_all(names)
    if all(isinstance(a, SourceError) for a in answers.values()):
        return {"ok": False, "status": "unavailable", "country": country,
                "message": f"No source answered. {next(iter(answers.values()))}"}
    indicators, missing = [], []
    for i in IDS:
        found, reason = indicator_of(country, i, answers)
        if found:
            indicators.append(found)
        else:
            missing.append({"id": i, "reason": reason})
    return {"ok": True, "country": country, "name": COUNTRIES[country][0], "currency": COUNTRIES[country][2],
            "fetched_at": _fetched_at(answers), "indicators": indicators, "missing": missing}


def _curve_at(series, day):
    """The curve of the last day on or before `day` that has at least three points, at most 14 days back."""
    days = sorted({p[0] for points in series.values() for p in points if p[0] <= day}, reverse=True)
    oldest = (date.fromisoformat(day) - timedelta(days=14)).isoformat()
    for d in days:
        if d < oldest:
            break
        points = sorted((float(k), v) for k, pts in series.items() for x, v in pts if x == d)
        if len(points) >= 3:
            return {"date": d, "points": [{"years": round(y, 3), "rate": round(v, 3)} for y, v in points]}
    return None


def curve(country):
    if country not in COUNTRIES:
        return _bad_country(country)
    if country not in CURVES:
        return {"ok": False, "status": "not_available", "country": country,
                "message": f"No free official yield curve was found for {COUNTRIES[country][0]}."}
    kind, names, note = CURVES[country]
    answers = load_all(names)
    good = [a for a in answers.values() if not isinstance(a, SourceError)]
    if not good:
        return {"ok": False, "status": "unavailable", "country": country, "message": f"{next(iter(answers.values()))}."}
    series = {}
    for a in good:
        for k, points in a["data"].items():
            series[k] = splice(series.get(k, []), points)[0]
    last = max(points[-1][0] for points in series.values())
    now = _curve_at(series, last)
    if not now or _too_old("gov10y", "D", now["date"]):
        return {"ok": False, "status": "not_available", "country": country,
                "message": f"{FETCHERS[names[0]][1]} has no current yield curve."}
    out = {"ok": True, "country": country, "kind": kind, **now}
    base = date.fromisoformat(now["date"])
    for name, back in (("month_ago", 30), ("year_ago", 365)):
        then = _curve_at(series, (base - timedelta(days=back)).isoformat())
        if then:
            out[name] = then
    if any(a.get("saved") for a in good):
        note += f". Saved on {min(a['at'] for a in good)[:10]}; the source did not answer now"
    out.update(source=FETCHERS[names[0]][1], source_url=FETCHERS[names[0]][2], note=note,
               fetched_at=_fetched_at(answers))
    return out


def sources():
    def names(specs):
        return list(dict.fromkeys(FETCHERS[s[0]][1] for s in reversed(specs)))

    rows = [{"country": c, "id": i, "sources": names(TABLE[i][c])} if c in TABLE[i] else
            {"country": c, "id": i, "sources": [],
             "reason": NO_SOURCE.get((i, c)) or NO_SOURCE_BY_ID.get(i, "No free source was found")}
            for c in COUNTRIES for i in IDS]
    return {"ok": True, "indicators": rows,
            "curves": [{"country": c, "kind": k, "source": FETCHERS[n[0]][1]} for c, (k, n, _) in CURVES.items()]}


def main(args=None):
    args = sys.argv[1:] if args is None else args
    command = args[0] if args else ""
    if command == "sources":
        return sources()
    if command in ("snapshot", "curve") and len(args) > 1:
        return (snapshot if command == "snapshot" else curve)(args[1].strip().upper())
    return {"ok": False, "status": "bad_args", "message": "Use: snapshot <ISO2>, curve <ISO2> or sources."}


if __name__ == "__main__":
    try:
        sys.stdout.reconfigure(encoding="utf-8")
    except AttributeError:
        pass
    fincept_json.emit(main())
    sys.stdout.flush()
    os._exit(0)  # do not wait for a source that is still busy after the deadline
