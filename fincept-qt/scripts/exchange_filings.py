"""What a listed company published at its own exchange or regulator, outside the US and India, and its
financial statements where Yahoo Finance cannot be used.

Commands (one JSON object on stdout, exit code 0 for every handled outcome):
    latest <SYMBOL> [--limit 40] [--days 365] [--isin ISIN] [--name "Company name"]
    statements <SYMBOL> [--period annual|quarter] [--limit 8]
    sources                      what serves which country (no network)

SYMBOL is the Yahoo Finance form (600519.SS, 0700.HK, 2330.TW, PETR4.SA ...). London and Madrid are searched by
legal entity identifier: pass --isin or --name for them, a ticker alone does not lead to one there.

latest: rows are newest first, times carry the exchange's offset. A row has date, title, type (one of TYPES),
form (the exchange's own category), url and language.
statements: `periods` are period ends, newest first, and every line has one value per period, in units of
`currency` x `unit`. Keys are yfinance's names in snake case where the line means the same.

Sources, all without a key (delay: none beyond the site's own unless stated):
    CN  cninfo.com.cn, the disclosure site of both exchanges; statements from Sina Finance
    HK  HKEXnews title search
    TW  open data of TWSE and TPEx (material information of the latest day only); statements from the
        exchange's comparison site mopsfin.twse.com.tw (updated once a day)
    BR  B3 news desk; statement summary of B3's company page (two periods, year to date)
    KR  KIND (KRX), English        TR  KAP                    VN  Ho Chi Minh Stock Exchange
    AU  ASX                        DE  EQS News               IT  1INFO (only issuers that store there)
    GB  FCA National Storage Mechanism                        ES  CNMV
Any other country answers {"ok": false, "status": "not_available"} with the page a person can read.
"""

import argparse
import csv
import html
import io
import json
import re
import sys
import threading
import time
from datetime import date, datetime, timedelta, timezone
from urllib.parse import quote, urljoin, urlsplit

import requests

import fincept_connector as fc
import fincept_json
import fincept_paths
import source_terms

TIMEOUT = 12
HOST_INTERVAL = 0.5  # seconds between two requests to one host
HOUR, DAY = 3600, 86400
TYPES = ("results", "annual_report", "interim_report", "dividend", "meeting", "insider", "buyback", "capital",
         "merger", "halt", "other")

# Yahoo suffix -> country
SUFFIXES = {"SS": "CN", "SZ": "CN", "HK": "HK", "TW": "TW", "TWO": "TW", "KS": "KR", "KQ": "KR", "IS": "TR",
            "SA": "BR", "AX": "AU", "DE": "DE", "PA": "FR", "MI": "IT", "MC": "ES", "L": "GB", "TO": "CA", "V": "CA",
            "NE": "CA", "CN": "CA", "SI": "SG", "KL": "MY", "VN": "VN", "JK": "ID", "ME": "RU"}

# Countries without a source a program may use: why, and where a person reads the filings.
UNAVAILABLE = {
    "FR": ("the official store info-financiere.gouv.fr excludes programs from its interface in robots.txt",
           "https://www.info-financiere.gouv.fr/"),
    "CA": ("SEDAR+ answers programs with a bot check", "https://www.sedarplus.ca/landingpage/"),
    "SG": ("Singapore Exchange refuses programs on its announcements service",
           "https://www.sgx.com/securities/company-announcements"),
    "MY": ("Bursa Malaysia refuses programs",
           "https://www.bursamalaysia.com/market_information/announcements/company_announcement?company={code}"),
    "ID": ("Indonesia Stock Exchange refuses programs",
           "https://www.idx.co.id/en/listed-companies/company-profiles/{code}"),
    "RU": ("the disclosure site e-disclosure.ru refuses programs", "https://www.e-disclosure.ru/poisk-po-kompaniyam"),
}
NO_STATEMENTS = {
    "KR": "Korean statements are only offered through OpenDART, which needs a free key and is not connected yet",
}

# First match wins; tested against the exchange's category first, then the title.
TYPE_RULES = [(kind, re.compile(pattern, re.I)) for kind, pattern in (
    ("halt", r"trading halt|suspension|resumption|停牌|复牌|停止買賣|lifting of susp|tạm ngừng"),
    ("buyback", r"buy-?\s?back|repurchase|treasury (?:stock|share)|own shares|azioni proprie|回购|回購|庫藏股"
                r"|recompra|geri al[ıi]m|cổ phiếu quỹ"),
    ("insider", r"insider|internal dealing|director.{0,3} dealings|dealings|PDMR|holding\(?s?\)? in company|voting rights"
                r"|major sharehold|substantial (?:holder|sharehold)|director.s interest|shares transaction notif"
                r"|增持|减持|持股变动|持股比例|轉讓|权益变动|người nội bộ|người có liên quan|valores mobili[áa]rios negociad"),
    ("dividend", r"dividend|distribution|权益分派|利润分配|股利|股息|除息|dividendo|proventos|juros sobre|cổ tức"
                 r"|k[âa]r pay[ıi]"),
    ("meeting", r"\bAGM\b|\bEGM\b|general (?:shareholders.{0,3} )?meeting|shareholders.{0,3} meeting|股东大会|股东会|股東"
                r"|assemble[ai]|genel kurul|đại hội"),
    ("annual_report", r"annual (?:financial )?report|年度报告|年報|form[ -]?20-?f|báo cáo thường niên"
                      r"|relazion\w+ finanziari\w+ annual"),
    ("interim_report", r"(?:half[- ]year(?:ly)?|interim|quarterly|semi-?annual)[ a-z]*report|季度报告|半年报|中期報告|季報"
                       r"|relazion\w+ .{0,12}semestral"),
    ("results", r"results|earnings|业绩|業績|營業收入|營收|财务报表|財務報告|business performance|financial statement"
                r"|financial report|business and financial situation|trading (?:update|statement)|demonstra[çc]"
                r"|desempenho|báo cáo tài chính|risultati"),
    ("merger", r"acqui|merger|takeover|disposal of|offer (?:for|update)|收购|收購|重组|合併|合并|aquisi[çc]|incorpora[çc]"
               r"|fus[ãi]"),
    ("capital", r"capital|share issue|issue of|placing|placement|rights issue|offering|new shares|quotation of securities"
                r"|monthly return|next day disclosure|增资|增資|发行|發行|可转|公司債|debent|bond|notes due|sermaye|niêm yết"),
)]


def classify(form, title):
    for text in (form, title):
        for kind, rule in TYPE_RULES:
            if text and rule.search(text):
                return kind
    return "other"


# ── Requests ─────────────────────────────────────────────────────────────────────────────

class Unavailable(Exception):
    """An answer without data: status word, sentence, link for a person."""

    def __init__(self, status, message, link=""):
        super().__init__(message)
        self.status, self.message, self.link = status, message, link


session = fc.http_session()
_slots, _slot_lock = {}, threading.Lock()


def request(method, url, **kwargs):
    host = urlsplit(url).netloc
    with _slot_lock:
        start = max(time.monotonic(), _slots.get(host, 0.0))
        _slots[host] = start + HOST_INTERVAL
    time.sleep(max(0.0, start - time.monotonic()))
    response = session.request(method, url, timeout=TIMEOUT, **kwargs)
    response.raise_for_status()
    return response


def cached(name, max_age, load):
    """load() kept as a JSON file for max_age seconds. An old copy is never used in its place."""
    path = fincept_paths.cache_file("exchange_filings", re.sub(r"[^\w.-]+", "_", name) + ".json")
    try:
        if time.time() - path.stat().st_mtime < max_age:
            return json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        pass
    value = load()
    try:
        fincept_paths.atomic_write_text(path, json.dumps(value, ensure_ascii=False))
    except OSError:
        pass  # the cache only saves requests
    return value


def text_of(markup):
    return re.sub(r"\s+", " ", html.unescape(re.sub(r"<[^>]+>", " ", markup or ""))).strip()


def number(text):
    """"1,234.5", "(12)" or "-3" as a number, else None."""
    text = str(text if text is not None else "").replace(",", "").strip()
    negative = text.startswith("(") and text.endswith(")")
    try:
        value = float(text.strip("()"))
    except ValueError:
        return None
    return -value if negative else value


def moment(day, clock="", offset="", zone=""):
    """ISO time of a local day (YYYY-MM-DD) and clock; `offset` is fixed ("+08:00"), `zone` has summer time."""
    if not clock:
        return day
    clock = clock if clock.count(":") == 2 else clock + ":00"
    if zone:
        try:
            from zoneinfo import ZoneInfo
            return datetime.fromisoformat(f"{day}T{clock}").replace(tzinfo=ZoneInfo(zone)).isoformat()
        except (ImportError, KeyError, OSError):
            return f"{day}T{clock}"  # no time zone database on this computer
    return f"{day}T{clock}{offset}"


def iso_day(text):
    """DD/MM/YYYY, DD.MM.YYYY or YYYY.MM.DD as YYYY-MM-DD."""
    a, b, c = re.split(r"[./-]", text.strip())
    return f"{a}-{b}-{c}" if len(a) == 4 else f"{c}-{b}-{a}"


def row(day, title, form, url, language):
    return {"date": day, "title": title, "type": classify(form, title), "form": form, "url": url, "language": language}


def squash(name):
    """A company name for comparison: upper case letters and digits only."""
    return re.sub(r"[\W_]+", "", (name or "").upper())


# ── Latest filings, one function per country: (query) -> dict(company, source, source_url, language, rows, notes) ─

def latest_cn(q):
    def load():
        listed = request("GET", "https://www.cninfo.com.cn/new/data/szse_stock.json").json()["stockList"]
        return {s["code"]: [s["orgId"], s["zwjc"]] for s in listed}

    stocks = cached("cn_stocks", 7 * DAY, load)
    if q.code not in stocks:
        stocks = cached("cn_stocks", HOUR, load)  # a share listed since
    if q.code not in stocks:
        raise Unavailable("unknown_symbol", f"cninfo does not list {q.symbol}.", "https://www.cninfo.com.cn/")
    org, name = stocks[q.code]
    found, page = [], 1
    while len(found) < q.limit:
        answer = request("POST", "https://www.cninfo.com.cn/new/hisAnnouncement/query", data={
            "pageNum": page, "pageSize": 30, "column": "sse" if q.suffix == "SS" else "szse", "tabName": "fulltext",
            "stock": f"{q.code},{org}", "seDate": f"{q.since}~{q.today}", "isHLtitle": "false"}).json()
        found += answer.get("announcements") or []
        if not answer.get("hasMore"):
            break
        page += 1
    return {"company": name, "source": "cninfo", "language": "zh", "rows": parse_cn(found),
            "source_url": f"https://www.cninfo.com.cn/new/disclosure/stock?stockCode={q.code}&orgId={org}"}


def parse_cn(items):
    rows = []
    for a in items:
        when = datetime.fromtimestamp(a["announcementTime"] / 1000, timezone(timedelta(hours=8)))
        # Midnight means that only the day is known
        day = when.date().isoformat() if (when.hour, when.minute) == (0, 0) else when.isoformat()
        title = text_of(a["announcementTitle"])
        rows.append(row(day, title, a.get("announcementTypeName") or "",
                        "https://static.cninfo.com.cn/" + a["adjunctUrl"], "zh"))
    return rows


def latest_hk(q):
    code = q.code.zfill(5)
    stocks = cached("hk_stocks", DAY, lambda: {
        s["c"]: [s["i"], s["n"]]
        for s in request("GET", "https://www1.hkexnews.hk/ncms/script/eds/activestock_sehk_e.json").json()})
    page = "https://www1.hkexnews.hk/search/titlesearch.xhtml?lang=en"
    if code not in stocks:
        raise Unavailable("unknown_symbol", f"HKEXnews does not list {q.symbol} among the active securities.", page)
    stock_id, name = stocks[code]
    answer = request("GET", "https://www1.hkexnews.hk/search/titleSearchServlet.do", params={
        "sortDir": 0, "sortByOptions": "DateTime", "category": 0, "market": "SEHK", "stockId": stock_id,
        "documentType": -1, "fromDate": q.since.replace("-", ""), "toDate": q.today.replace("-", ""), "title": "",
        "searchType": 0, "t1code": -2, "t2Gcode": -2, "t2code": -2, "rowRange": q.limit, "lang": "E"}).json()
    return {"company": name, "source": "HKEXnews", "source_url": page, "language": "en", "rows": parse_hk(answer)}


def parse_hk(answer):
    items = json.loads(answer.get("result") or "null") or []
    rows = []
    for a in items:
        day, clock = a["DATE_TIME"].split()
        rows.append(row(moment(iso_day(day), clock, "+08:00"), text_of(a["TITLE"]), text_of(a["LONG_TEXT"]),
                        urljoin("https://www1.hkexnews.hk", a["FILE_LINK"]), "en"))
    return rows


def latest_tw(q):
    url = ("https://www.tpex.org.tw/openapi/v1/mopsfin_t187ap04_O" if q.suffix == "TWO"
           else "https://openapi.twse.com.tw/v1/opendata/t187ap04_L")
    items = cached("tw_material_" + q.suffix, HOUR, lambda: request("GET", url).json())
    name, rows = parse_tw(items, q.code)
    return {"company": name or q.name, "source": "TPEx open data" if q.suffix == "TWO" else "TWSE open data",
            "source_url": "https://mops.twse.com.tw/mops/#/web/t05st01", "language": "zh-TW", "rows": rows,
            "notes": ["The open data holds the material information of the latest reporting day only; earlier "
                      "announcements are on the MOPS page."]}


def parse_tw(items, code):
    name, rows = "", []
    for raw in items:
        a = {k.strip(): v for k, v in raw.items()}
        if (a.get("公司代號") or a.get("SecuritiesCompanyCode")) != code:
            continue
        name = a.get("公司名稱") or a.get("CompanyName") or ""
        d, t = a["發言日期"], a["發言時間"].zfill(6)
        day = f"{int(d[:-4]) + 1911}-{d[-4:-2]}-{d[-2:]}"
        rows.append(row(moment(day, f"{t[:2]}:{t[2:4]}:{t[4:]}", "+08:00"), text_of(a["主旨"]), a.get("符合條款", ""),
                        "https://mops.twse.com.tw/mops/#/web/t05st01", "zh-TW"))
    return name, rows


B3 = "https://sistemaswebb3-listados.b3.com.br/listedCompaniesProxy/CompanyCall/"


def b3_call(name, **params):
    import base64
    packed = base64.b64encode(json.dumps(params, separators=(",", ":")).encode()).decode()
    return json.loads(request("GET", f"{B3}{name}/{packed}").content.decode("utf-8"))


def b3_company(q):
    issuer = q.code[:4]

    def load():
        found = b3_call("GetInitialCompanies", language="en-us", pageNumber=1, pageSize=20, company=issuer)
        return [c for c in found.get("results") or [] if c.get("issuingCompany") == issuer]

    companies = cached("br_" + issuer, 7 * DAY, load)
    if not companies:
        raise Unavailable("unknown_symbol", f"B3 lists no company for {q.symbol}.",
                          "https://www.b3.com.br/en_us/products-and-services/trading/equities/listed-companies.htm")
    c = companies[0]
    return c, (f"https://sistemaswebb3-listados.b3.com.br/listedCompaniesPage/main/{c['codeCVM']}/{issuer}"
               "/overview?language=en-us")


BR_MAX_DAYS = 180  # the news desk answers for 30 days at a time


def latest_br(q):
    company, page = b3_company(q)
    issuer, today = q.code[:4], date.fromisoformat(q.today)
    days = min(q.days, BR_MAX_DAYS)
    windows = {n: (today - timedelta(days=min(n + 29, days)), today - timedelta(days=n)) for n in range(0, days, 30)}

    def headlines(window):
        return request("GET", "https://sistemasweb.b3.com.br/PlantaoNoticias/Noticias/ListarTitulosNoticias", params={
            "agencia": 18, "palavra": issuer, "dataInicial": window[0].isoformat(),
            "dataFinal": window[1].isoformat()}).json()

    items = [i for part in fc.parallel_map(headlines, windows, 4).values() for i in part]
    notes = [f"The news desk is read back {BR_MAX_DAYS} days."] if q.days > BR_MAX_DAYS else []
    return {"company": company["companyName"], "source": "B3 news desk", "source_url": page, "language": "pt",
            "rows": parse_br(items, issuer), "notes": notes}


def parse_br(items, issuer):
    rows = []
    for item in items:
        a = item["NwsMsg"]
        m = re.match(rf".*?\({re.escape(issuer)}\b[^)]*\)\s*-\s*(.+?)(?:\s*-\s*\d\d/\d\d/\d\d.*)?$", a["headline"])
        if not m:
            continue  # the word was found in another company's headline
        day, clock = a["dateTime"].split()
        rows.append(row(moment(day, clock, "-03:00"), a["headline"], m.group(1),
                        "https://sistemasweb.b3.com.br/PlantaoNoticias/Noticias/Detail?idNoticia="
                        f"{a['id']}&agencia=18&dataNoticia={quote(a['dateTime'])}", "pt"))
    return rows


KIND = "https://engkind.krx.co.kr/disclosure/searchdisclosurebycorp.do"


def latest_kr(q):
    page = request("POST", KIND, data={
        "method": "searchDisclosureByCorpSub", "currentPageSize": 100, "pageIndex": 1, "searchCodeType": "number",
        "orderMode": 1, "orderStat": "D", "repIsuSrtCd": "A" + q.code, "forward": "searchdisclosurebycorp_sub",
        "searchCorpName": q.code, "fromDate": q.since.replace("-", ""), "toDate": q.today.replace("-", "")}).text
    name, rows = parse_kr(page)
    return {"company": name or q.name, "source": "KIND (Korea Exchange)", "language": "en", "rows": rows,
            "source_url": KIND + "?method=searchDisclosureByCorpMain"}


def parse_kr(page):
    name, rows = "", []
    for block in re.findall(r"<tr\b.*?</tr>", page, re.S):
        when = re.search(r"(\d{4}\.\d\d\.\d\d)\s+(\d\d:\d\d)", block)
        link = re.search(r"openDisclsViewer\('(\d+)'[^>]*>(.*?)</a>", block, re.S)
        if not when or not link:
            continue
        who = re.search(r"companysummary_open[^>]*>(.*?)</a>", block, re.S)
        name = name or (text_of(who.group(1)) if who else "")
        rows.append(row(moment(iso_day(when.group(1)), when.group(2), "+09:00"), text_of(link.group(2)), "",
                        "https://engkind.krx.co.kr/common/disclsviewer.do?method=searchInitInfo&acptNo="
                        f"{link.group(1)}&docno=", "en"))
    return name, rows


def latest_tr(q):
    companies = cached("tr_companies", 7 * DAY, lambda: parse_kap_companies(
        request("GET", "https://www.kap.org.tr/en/bist-sirketler").text))
    page = "https://www.kap.org.tr/en/bist-sirketler"
    if q.code not in companies:
        raise Unavailable("unknown_symbol", f"KAP does not list {q.symbol}.", page)
    member, name = companies[q.code]
    items = request("POST", "https://www.kap.org.tr/en/api/disclosure/members/byCriteria", json={
        "fromDate": q.since, "toDate": q.today, "memberType": "IGS", "mkkMemberOidList": [member],
        "inactiveMkkMemberOidList": [], "disclosureClass": "", "subjectList": [], "isLate": "", "mainSector": "",
        "sector": "", "subSector": "", "marketOid": "", "index": "", "bdkReview": "", "bdkMemberOidList": [],
        "year": "", "term": "", "ruleType": "", "period": "", "fromSrc": False, "srcCategory": "",
        "disclosureIndexList": []}).json()
    return {"company": name, "source": "KAP (Public Disclosure Platform)", "source_url": page, "language": "en",
            "rows": parse_tr(items)}


def parse_kap_companies(page):
    found = re.findall(r'mkkMemberOid":"(\w+)","kapMemberTitle":"([^"]*)".*?"stockCode":"([^"]*)"',
                       page.replace('\\"', '"'))
    return {code.strip(): [member, title] for member, title, codes in found for code in codes.split(",")}


def parse_tr(items):
    rows = []
    for a in items:
        day, clock = a["publishDate"].split()
        subject, summary = text_of(a.get("subject")), text_of(a.get("summary"))
        # The subject is English, the summary is as the company wrote it
        title = f"{subject}: {summary}" if subject and summary else subject or summary
        rows.append(row(moment(iso_day(day), clock, "+03:00"), title, subject or a.get("disclosureClass") or "",
                        f"https://www.kap.org.tr/en/Bildirim/{a['disclosureIndex']}", "en" if not summary else "tr"))
    return rows


HOSE = "https://api.hsx.vn/n/api/v1/{}/news/securities/{}/1"


def latest_vn(q):
    found = cached("vn_" + q.code, 7 * DAY, lambda: request("GET", "https://api.hsx.vn/q/api/v1/search", params={
        "indexName": "securities", "field": "code^2,isin,figi,introduction", "query": q.code, "page": 1,
        "pageSize": 20}).json().get("items") or [])
    stock = next((s for s in found if s.get("code") == q.code), None)
    if not stock:
        raise Unavailable("unknown_symbol", f"The Ho Chi Minh Stock Exchange does not list {q.symbol}; shares of the "
                                            "Hanoi exchange are on its own site.", "https://www.hnx.vn/en-gb/")
    params = {"pageIndex": 1, "pageSize": q.limit, "startDate": q.since, "endDate": q.today}
    for language, lang in ((2, "en"), (1, "vi")):
        items = request("GET", HOSE.format(language, stock["id"]), params=params).json()["data"]["list"]
        if items:
            break
    return {"company": q.name, "source": "Ho Chi Minh Stock Exchange", "language": lang, "rows": parse_vn(items, lang),
            "source_url": f"https://www.hsx.vn/quan-ly-niem-yet/co-phieu/{q.code}/{stock['id']}"}


def parse_vn(items, lang):
    rows = []
    for a in items:
        # The exchange stores its local time as if it were UTC
        when = datetime.fromtimestamp(a["postedDate"], timezone.utc).strftime("%Y-%m-%dT%H:%M:%S+07:00")
        rows.append(row(when, text_of(a["title"]), text_of(a.get("catName")),
                        f"https://www.hsx.vn/tin-tuc/n/{a['id']}", lang))
    return rows


def latest_au(q):
    years = range(int(q.today[:4]), int(q.since[:4]) - 1, -1)
    name, rows = "", []
    for year in years:
        page = request("GET", "https://www.asx.com.au/asx/v2/statistics/announcements.do", params={
            "by": "asxCode", "asxCode": q.code, "timeframe": "Y", "year": year}).text
        title, found = parse_au(page)
        name, rows = name or title, rows + found
        if len(rows) >= q.limit:
            break
    return {"company": name, "source": "ASX", "source_url": f"https://www.asx.com.au/markets/company/{q.code}",
            "language": "en", "rows": rows}


def parse_au(page):
    name = re.search(r"Company announcements for\s*(?:<br>)?\s*(.*?)\s*\(", page, re.S)
    rows = []
    for block in re.findall(r"<tr\b.*?</tr>", page, re.S):
        when = re.search(r"(\d\d/\d\d/\d{4}).*?(\d{1,2}):(\d\d)\s*([ap]m)", block, re.S)
        link = re.search(r'href="([^"]*displayAnnouncement[^"]*)"[^>]*>(.*?)<br', block, re.S)
        if when and link:
            hour = int(when.group(2)) % 12 + (12 if when.group(4) == "pm" else 0)
            rows.append(row(moment(iso_day(when.group(1)), f"{hour:02d}:{when.group(3)}", zone="Australia/Sydney"),
                            text_of(link.group(2)), "", urljoin("https://www.asx.com.au", html.unescape(link.group(1))),
                            "en"))
    return text_of(name.group(1)) if name else "", rows


XETRA_LIST = ("https://www.cashmarket.deutsche-boerse.com/resource/blob/1528/813e7057cf8c671034ab2acc0ca514a1/data/"
              "t7-xetr-allTradableInstruments.csv")


def parse_xetra(text):
    """{mnemonic: ISIN} of the shares."""
    lines = text.splitlines()
    head = next(i for i, line in enumerate(lines) if line.startswith("Product Status;"))
    table = csv.DictReader(lines[head:], delimiter=";")
    return {r["Mnemonic"]: r["ISIN"] for r in table if r.get("Instrument Type") == "CS" and r.get("Mnemonic")}


def latest_de(q):
    site = "https://www.eqs-news.com/"
    isin = q.isin or cached("xetra_isins", 7 * DAY, lambda: parse_xetra(request("GET", XETRA_LIST).text)).get(q.code)
    if not isin:
        raise Unavailable("unknown_symbol", f"The Xetra list has no share {q.symbol}.", site)
    search = f"{site}search-results/?searchtype=company&searchword={isin}"
    link = cached("eqs_" + isin, 7 * DAY, lambda: re.findall(
        r'href="(https://www\.eqs-news\.com/company/[^"]+/news/[^"]+)"', request("GET", search).text)[:1])
    if not link:
        raise Unavailable("not_available", f"{q.symbol} does not publish through EQS News; its filings are in the German "
                                           "company register.", "https://www.unternehmensregister.de/en")
    page = request("GET", link[0]).text
    name, rows = parse_de(page)
    return {"company": name, "source": "EQS News", "source_url": link[0], "language": "en", "rows": rows,
            "notes": ["EQS News is the distributor of most German issuers; the newest 30 notices are read."]}


def parse_de(page):
    name, rows, day = "", [], ""
    parts = re.split(r"(<p class=\"news__date[^>]*>.*?</p>)", page, flags=re.S)
    for part in parts:
        if part.startswith('<p class="news__date'):
            day = datetime.strptime(text_of(part), "%d %B %Y").date().isoformat()
            continue
        for a in re.finditer(r'<a\s+href="([^"]+)"[^>]*data-wio="news-feed-list-item"(.*?)</a>', part, re.S):
            body = a.group(2)

            def cell(css):
                m = re.search(rf'class="{css}"[^>]*>(.*?)</', body, re.S)
                return text_of(m.group(1)) if m else ""

            name = name or cell("news__company")
            if day:
                rows.append(row(moment(day, cell("news__time"), zone="Europe/Berlin"), cell("news__heading") or cell("news__type"),
                                cell("news__type"), a.group(1), a.group(1).rsplit("_", 1)[-1]))
    return name, rows


ONEINFO = "https://www.1info.it/PORTALE1INFO"


def parse_euronext(text):
    """{symbol: [ISIN, name, market]} of Euronext's price list."""
    table = csv.reader(io.StringIO(text.lstrip("\ufeff")), delimiter=";")
    return {r[2]: [r[1], r[0], r[3]] for r in table if len(r) > 3 and re.fullmatch(r"[A-Z]{2}\w{10}", r[1])}


def latest_it(q):
    listed = {} if source_terms.refusal("euronext") else cached("milan", DAY, lambda: parse_euronext(request(
        "GET", "https://live.euronext.com/en/pd_es/data/stocks/download", params={"mics": "MTAA,EXGM"}).content
        .decode("utf-8")))
    names = {n for n in (q.name, listed.get(q.code, ["", ""])[1]) if n}
    issuers = cached("oneinfo", DAY, lambda: request("GET", ONEINFO + "/API/companies/comunicatistoccati").json())

    def short(name):
        return squash(re.sub(r"(?i)\bs\.?\s?p\.?\s?a\.?(?=\W|$)", "", name))

    wanted = {short(n) for n in names}
    issuer = next((i for i in issuers if short(i["descrizione"]) in wanted), None)
    if not issuer:
        raise Unavailable("not_available", f"{q.symbol} does not store its notices at 1INFO; most other Italian issuers "
                                           "use eMarket Storage, which excludes programs.",
                          "https://www.emarketstorage.it/en/documenti")
    form = {"draw": 1, "start": 0, "length": q.limit, "order[0][column]": 2, "order[0][dir]": "desc",
            "search[value]": "", "search[regex]": "false", "SearchFilter[emittente][0]": issuer["ndg"]}
    for i, column in enumerate(("", "mittente", "dataDiffusione", "oggetto", "")):
        form.update({f"columns[{i}][data]": column, f"columns[{i}][searchable]": "true",
                     f"columns[{i}][orderable]": "true"})
    items = request("POST", ONEINFO + "/API/Comunicati", data=form).json()["data"]
    return {"company": issuer["descrizione"].strip(), "source": "1INFO", "source_url": ONEINFO, "language": "it",
            "rows": parse_it(items), "notes": ["Times are as 1INFO shows them, without an offset."]}


# Categories of the EU transparency directive, as 1INFO numbers them
IT_FORMS = {"1.1": "Annual financial report", "1.2": "Half-yearly financial report", "2.2": "Inside information",
            "2.3": "Major shareholdings", "2.4": "Purchase or sale of own shares", "2.5": "Total voting rights and capital",
            "3.1": "Additional regulated information", "MANTRA": "Internal dealing", "REGEM": "Issuer regulation"}


def parse_it(items):
    rows = []
    for a in items:
        when = datetime.fromtimestamp(a["dataDiffusione"], timezone.utc)
        code = a.get("categoria") or ""
        title = text_of(a["oggetto"])
        r = row(when.strftime("%Y-%m-%dT%H:%M:%S"), title, IT_FORMS.get(code, code),
                f"https://www.1info.it/PdfViewer/PdfShow.aspx?service=&type={a['filetype']}&year={when.year}"
                f"&file={quote(a['pdf'])}.pdf", "it")
        if code == "3.1":
            r["type"] = classify("", title)
        rows.append(r)
    return rows


NSM_PAGE = "https://data.fca.org.uk/#/nsm/nationalstoragemechanism"


def nsm(index, **query):
    body = {"from": 0, "sortorder": "desc", **query}
    hits = request("POST", "https://api.data.fca.org.uk/search", params={"index": index}, json=body).json()["hits"]
    return [h["_source"] for h in hits["hits"]]


def legal_entity(q, page):
    """(LEI, legal name) from GLEIF by ISIN, else by exact legal name."""
    if not q.isin and not q.name:
        raise Unavailable("needs_name", f"The filings of {q.symbol} are found by company, not by ticker: pass the "
                                        "company's name or ISIN.", page)
    query = {"filter[isin]": q.isin} if q.isin else {"filter[entity.legalName]": q.name, "page[size]": 10}
    found = [(r["id"], r["attributes"]["entity"]["legalName"]["name"]) for r in cached(
        "lei_" + (q.isin or squash(q.name)), 30 * DAY,
        lambda: request("GET", "https://api.gleif.org/api/v1/lei-records", params=query).json()["data"])]
    if not q.isin:
        found = [f for f in found if squash(f[1]) == squash(q.name)]
    if len(found) != 1:
        raise Unavailable("unknown_symbol", f"No single company was found for {q.isin or q.name}.", page)
    return found[0]


def latest_gb(q):
    lei, name = legal_entity(q, NSM_PAGE)
    items = nsm("nsm-search", size=q.limit, primarySearch=[{"name": "lei", "value": lei}], latestFlag="Y",
                criteriaObj={"criteria": [], "dateCriteria": [{"name": "publication_date", "value": {
                    "from": q.since + "T00:00:00Z", "to": q.today + "T23:59:59Z"}}]}, sort="publication_date")
    return {"company": name, "source": "FCA National Storage Mechanism", "source_url": NSM_PAGE, "language": "en",
            "rows": parse_gb(items)}


def parse_gb(items):
    rows = []
    for a in items:
        when = re.sub(r"\.\d+Z$|Z$", "+00:00", a["publication_date"])
        rows.append(row(when, text_of(a["headline"]), a.get("type") or "",
                        "https://data.fca.org.uk/artefacts/" + (a.get("html_link") or a["download_link"]), "en"))
    return rows


def latest_es(q):
    base = "https://www.cnmv.es/Portal/"
    lei, name = legal_entity(q, base + "Otra-Informacion-Relevante/Consulta-OIR?lang=en")
    since, today = ("/".join(reversed(d.split("-"))) for d in (q.since, q.today))
    lists = ["Informacion-Privilegiada/Resultado-IP"] + ["Otra-Informacion-Relevante/Resultado-OIR"] * 4
    jobs = {i: (path, max(0, i - 1)) for i, path in enumerate(lists) if i - 1 < max(1, -(-q.limit // 10))}

    def load(job):
        return parse_es(request("GET", base + job[0], params={"lei": lei, "fechaDesde": since, "fechaHasta": today,
                                                              "page": job[1], "lang": "en"}).text)

    rows = {r["url"]: r for part in fc.parallel_map(load, jobs, 4).values() for r in part}
    return {"company": name, "source": "CNMV", "language": "en", "rows": list(rows.values()),
            "source_url": f"{base}Otra-Informacion-Relevante/Resultado-OIR?lei={lei}&fechaDesde={since}"
                          f"&fechaHasta={today}&lang=en"}


def parse_es(page):
    rows = []
    for block in re.split(r'<li id="[^"]*elementoPrimerNivel"', page)[1:]:
        day = re.search(r'class="fecha-con-hora">\s*([\d/]+)', block)
        clock = re.search(r'class="time">\s*([\d:]+)', block)
        form = re.search(r'descripcionSubtituloCabecera"[^>]*>(.*?)</span>', block, re.S)
        link = re.search(r'subtituloRegistroEnlace" href="([^"]+)"[^>]*>(.*?)</a>', block, re.S)
        if day and link:
            rows.append(row(moment(iso_day(day.group(1)), clock.group(1) if clock else "", zone="Europe/Madrid"),
                            text_of(link.group(2)), text_of(form.group(1)) if form else "",
                            urljoin("https://www.cnmv.es/Portal/Consultas/", html.unescape(link.group(1))), "en"))
    return rows


LATEST = {"CN": latest_cn, "HK": latest_hk, "TW": latest_tw, "BR": latest_br, "KR": latest_kr, "TR": latest_tr,
          "VN": latest_vn, "AU": latest_au, "DE": latest_de, "IT": latest_it, "GB": latest_gb, "ES": latest_es}


# ── Statements ───────────────────────────────────────────────────────────────────────────

# Per statement: the source's line -> (key, English label). The same line name can mean different things in two
# statements. Lines without an entry keep the source's own name as their key; None leaves a line out.
CN_INCOME = {
    "BIZTOTINCO": ("total_revenue", "Total revenue"), "BIZINCO": ("operating_revenue", "Operating revenue"),
    "BIZTOTCOST": ("total_expenses", "Total expenses"), "BIZCOST": ("cost_of_revenue", "Cost of revenue"),
    "BIZTAX": ("taxes_and_surcharges", "Taxes and surcharges"),
    "DEVEEXPE": ("research_and_development", "Research and development"),
    "SALESEXPE": ("selling_and_marketing_expense", "Selling expense"),
    "MANAEXPE": ("general_and_administrative_expense", "Administrative expense"),
    "FINEXPE": ("finance_expense", "Finance expense"), "INTERESTEXPENSE": ("interest_expense", "Interest expense"),
    "INVEINCO": ("investment_income", "Investment income"), "PERPROFIT": ("operating_income", "Operating profit"),
    "TOTPROFIT": ("pretax_income", "Profit before tax"), "INCOTAXEXPE": ("tax_provision", "Income tax"),
    "NETPROFIT": ("net_income_including_noncontrolling_interests", "Net profit including minorities"),
    "PARENETP": ("net_income", "Net profit of the parent's shareholders"),
    "MINYSHARRIGH": ("minority_interests", "Profit of minority shareholders"),
    "COMPINCOAMT": ("comprehensive_income", "Total comprehensive income"),
    # Banks and insurers
    "NETINTEINCO": ("net_interest_income", "Net interest income"), "OPERPROFIT": ("operating_income", "Operating profit"),
    "INCOTAX": ("tax_provision", "Income tax"),
    "NETPARECOMPPROF": ("net_income", "Net profit of the parent's shareholders"),
    "NETPARESHARPROF": ("net_income", "Net profit of the parent's shareholders"),
    # Appropriation of profit: balances of retained earnings, not income
    "EARLYUNDIPROF": None, "UNDIPROF": None, "AVAIDISTPROF": None, "AVAIDISTSHAREPROF": None,
    "BASICEPS": ("basic_eps", "Basic EPS"), "DILUTEDEPS": ("diluted_eps", "Diluted EPS"),
}
# Interest of banks. Elsewhere the same fields are the small lending business of an industrial group.
CN_BANK_INTEREST = {"INTEINCO": ("interest_income", "Interest income"),
                    "INTEEXPE": ("interest_expense", "Interest expense")}
CN_BALANCE = {
    "CURFDS": ("cash_and_cash_equivalents", "Cash and bank balances"),
    "ACCORECE": ("accounts_receivable", "Accounts receivable"), "INVE": ("inventory", "Inventory"),
    "PREP": ("prepaid_assets", "Prepayments"), "TOTCURRASSET": ("current_assets", "Current assets"),
    "FIXEDASSECLEATOT": ("net_ppe", "Property, plant and equipment"),
    "CONSPROGTOT": ("construction_in_progress", "Construction in progress"),
    "INTAASSET": ("other_intangible_assets", "Intangible assets"), "GOODWILL": ("goodwill", "Goodwill"),
    "TOTALNONCASSETS": ("total_non_current_assets", "Non-current assets"),
    "TOTASSET": ("total_assets", "Total assets"), "SHORTTERMBORR": ("short_term_borrowings", "Short-term borrowings"),
    "ACCOPAYA": ("accounts_payable", "Accounts payable"), "TOTALCURRLIAB": ("current_liabilities", "Current liabilities"),
    "LONGBORR": ("long_term_borrowings", "Long-term borrowings"), "BDSPAYA": ("bonds_payable", "Bonds payable"),
    "DEVEEXPE": ("capitalized_development_costs", "Capitalised development costs"),
    "DUENONCLIAB": ("current_portion_of_non_current_liabilities", "Non-current liabilities due within a year"),
    "LEASELIAB": ("long_term_capital_lease_obligation", "Lease liabilities"),
    "TOTALNONCLIAB": ("total_non_current_liabilities", "Non-current liabilities"),
    "TOTLIAB": ("total_liabilities", "Total liabilities"),
    "PARESHARRIGH": ("stockholders_equity", "Equity of the parent's shareholders"),
    "MINYSHARRIGH": ("minority_interest", "Minority share of equity"),
    "RIGHAGGR": ("total_equity_gross_minority_interest", "Total equity"),
    # Banks and insurers
    "FIXEDASSETOT": ("net_ppe", "Property, plant and equipment"),
    "CLIEDEPO": ("total_deposits", "Customer deposits"), "CLIEDEPOSIT": ("total_deposits", "Customer deposits"),
    "PARECOMPSHARRIGHT": ("stockholders_equity", "Equity of the parent's shareholders"),
    "TOTSHAREQUI": ("total_equity_gross_minority_interest", "Total equity"),
}
CN_CASHFLOW = {
    "MANANETR": ("operating_cash_flow", "Operating cash flow"),
    "ACQUASSETCASH": ("capital_expenditure", "Purchase of fixed and intangible assets"),
    "INVNETCASHFLOW": ("investing_cash_flow", "Investing cash flow"),
    "DIVIPROFPAYCASH": ("dividends_paid", "Dividends, profit and interest paid"),
    "FINNETCFLOW": ("financing_cash_flow", "Financing cash flow"),
    "CASHNETR": ("changes_in_cash", "Change in cash"),
    "INICASHBALA": ("beginning_cash_position", "Cash and equivalents at the start of the period"),
    "FINALCASHBALA": ("end_cash_position", "Cash and equivalents at the end of the period"),
    "CASHOPENBALA": ("beginning_cash", "Cash at the start of the period"),
    "CASHFINALBALA": ("end_cash", "Cash at the end of the period"),
    "EQUOPENBALA": ("beginning_cash_equivalents", "Cash equivalents at the start of the period"),
    "EQUFINALBALA": ("end_cash_equivalents", "Cash equivalents at the end of the period"),
    # Banks and insurers
    "CASHEQUINETINCR": ("changes_in_cash", "Change in cash"),
    "CASHEQUIOPENBALA": ("beginning_cash_position", "Cash and equivalents at the start of the period"),
    "CASHEQUFINBALA": ("end_cash_position", "Cash and equivalents at the end of the period"),
    "EQAOPENBALA": ("beginning_cash_equivalents", "Cash equivalents at the start of the period"),
    "CASHEQUIBEGI": ("beginning_cash_equivalents", "Cash equivalents at the start of the period"),
    "CASHEQUIENDBALA": ("end_cash_equivalents", "Cash equivalents at the end of the period"),
}
TW_INCOME = {
    "營業收入合計": ("total_revenue", "Total revenue"), "淨收益": ("total_revenue", "Net revenue"),
    "收益合計": ("total_revenue", "Total revenue"), "收入合計": ("total_revenue", "Total revenue"),
    "營業成本合計": ("cost_of_revenue", "Cost of revenue"),
    "營業毛利（毛損）淨額": ("gross_profit", "Gross profit"),
    "推銷費用": ("selling_and_marketing_expense", "Selling expense"),
    "管理費用": ("general_and_administrative_expense", "Administrative expense"),
    "研究發展費用": ("research_and_development", "Research and development"),
    "營業費用合計": ("operating_expense", "Operating expense"),
    "營業利益（損失）": ("operating_income", "Operating income"), "利息收入": ("interest_income", "Interest income"),
    "財務成本淨額": ("interest_expense", "Finance costs"), "稅前淨利（淨損）": ("pretax_income", "Profit before tax"),
    "所得稅費用（利益）合計": ("tax_provision", "Income tax"),
    "本期淨利（淨損）": ("net_income_including_noncontrolling_interests", "Net profit including minorities"),
    "母公司業主（淨利∕損）": ("net_income", "Net profit of the parent's shareholders"),
    "非控制權益（淨利∕損）": ("minority_interests", "Profit of minority shareholders"),
    "本期綜合損益總額": ("comprehensive_income", "Total comprehensive income"),
    "基本每股盈餘": ("basic_eps", "Basic EPS"), "稀釋每股盈餘": ("diluted_eps", "Diluted EPS"),
}
TW_BALANCE = {
    "現金及約當現金": ("cash_and_cash_equivalents", "Cash and cash equivalents"),
    "應收帳款淨額": ("accounts_receivable", "Accounts receivable"), "存貨": ("inventory", "Inventory"),
    "流動資產合計": ("current_assets", "Current assets"),
    "不動產、廠房及設備": ("net_ppe", "Property, plant and equipment"),
    "無形資產": ("goodwill_and_other_intangible_assets", "Intangible assets"),
    "非流動資產合計": ("total_non_current_assets", "Non-current assets"),
    "資產總額": ("total_assets", "Total assets"), "資產總計": ("total_assets", "Total assets"),
    "短期借款": ("short_term_borrowings", "Short-term borrowings"),
    "應付帳款": ("accounts_payable", "Accounts payable"), "流動負債合計": ("current_liabilities", "Current liabilities"),
    "應付公司債": ("bonds_payable", "Bonds payable"), "長期借款": ("long_term_borrowings", "Long-term borrowings"),
    "非流動負債合計": ("total_non_current_liabilities", "Non-current liabilities"),
    "負債總額": ("total_liabilities", "Total liabilities"), "負債總計": ("total_liabilities", "Total liabilities"),
    "保留盈餘合計": ("retained_earnings", "Retained earnings"),
    "歸屬於母公司業主之權益合計": ("stockholders_equity", "Equity of the parent's shareholders"),
    "非控制權益": ("minority_interest", "Minority share of equity"),
    "權益總額": ("total_equity_gross_minority_interest", "Total equity"),
    "權益總計": ("total_equity_gross_minority_interest", "Total equity"),
}
TW_CASHFLOW = {
    "營業活動之淨現金流入（流出）": ("operating_cash_flow", "Operating cash flow"),
    "取得不動產、廠房及設備": ("capital_expenditure", "Purchase of property, plant and equipment"),
    "投資活動之淨現金流入（流出）": ("investing_cash_flow", "Investing cash flow"),
    "發放現金股利": ("dividends_paid", "Cash dividends paid"),
    "籌資活動之淨現金流入（流出）": ("financing_cash_flow", "Financing cash flow"),
    "本期現金及約當現金增加（減少）數": ("changes_in_cash", "Change in cash"),
    "期初現金及約當現金餘額": ("beginning_cash_position", "Cash and equivalents at the start of the period"),
    "期末現金及約當現金餘額": ("end_cash_position", "Cash and equivalents at the end of the period"),
    "資產負債表帳列之現金及約當現金": ("balance_sheet_cash", "Cash and equivalents in the balance sheet"),
}
BR_LINES = {
    "Sales Revenue": "total_revenue", "Gross Revenue": "gross_profit",
    "Net Earnings from Ongoing Operations": "net_income_continuous_operations",
    "Profit (Loss) for the Period": "net_income_including_noncontrolling_interests",
    "Profit (Loss) for the Period Attributed to the Parent Company": "net_income",
    "Total Assets": "total_assets", "Net Equity": "total_equity_gross_minority_interest",
    "Net Equity Attributed to the Parent Company": "stockholders_equity", "Operating Activities": "operating_cash_flow",
    "Investing Activities": "investing_cash_flow", "Financing Activities": "financing_cash_flow",
    "Increase (Decrease) of Cash and Equivalents": "changes_in_cash",
}


def table_lines(tables, names):
    """[{key, label, label_local, values}] from one {local id: (label, value)} per period; empty lines are left out.
    Local names with the same key are one line: a source names it differently from report to report."""
    order = []
    for t in tables:
        order += [k for k in t if k not in order]
    lines = {}
    for local in order:
        values = [t.get(local, ("", None))[1] for t in tables]
        if all(v is None for v in values) or (local in names and names[local] is None):
            continue
        label_local = next(t[local][0] for t in tables if local in t)
        key, label = names.get(local, (local, label_local))
        if key in lines:
            known = lines[key]["values"]
            lines[key]["values"] = [new if old is None else old for old, new in zip(known, values)]
        else:
            lines[key] = {"key": key, "label": label, "label_local": label_local, "values": values}
    return list(lines.values())


# Balances inside the cash flow statement. Opening balance -> the closing balance it continues.
CASH_OPENING = {"beginning_cash_position": "end_cash_position", "beginning_cash": "end_cash",
                "beginning_cash_equivalents": "end_cash_equivalents"}
CASH_CLOSING = {*CASH_OPENING.values(), "balance_sheet_cash"}
QUARTER_BEFORE = {"06-30": "03-31", "09-30": "06-30", "12-31": "09-30"}


def single_quarters(periods, lines):
    """Year-to-date lines as single quarters: a quarter is its cumulative value less that of the quarter before.
    Closing cash is a balance and stays as it is; opening cash is the closing cash of the quarter before. Without
    that quarter the value is unknown; per-share values cannot be subtracted."""
    reported = {line["key"]: line["values"] for line in lines}
    out = []
    for line in lines:
        key, values = line["key"], line["values"]
        earlier_values = reported.get(CASH_OPENING.get(key, key), [None] * len(periods))
        single = []
        for period, value in zip(periods, values):
            before = QUARTER_BEFORE.get(period[5:])
            if key in CASH_CLOSING or before is None:  # the first quarter is already single
                single.append(value)
                continue
            before = f"{period[:5]}{before}"
            earlier = earlier_values[periods.index(before)] if before in periods else None
            if key in CASH_OPENING:
                single.append(earlier)
            else:
                unknown = value is None or earlier is None or key.endswith("eps")
                single.append(None if unknown else round(value - earlier, 2))
        if any(v is not None for v in single):
            out.append({**line, "values": single})
    return out


def deduct_minorities(income):
    """The profit of minority shareholders as a deduction, the sign yfinance gives it."""
    for line in income:
        if line["key"] == "minority_interests":
            line["values"] = [None if v is None else -v for v in line["values"]]
    return income


def complete(cashflow):
    """Spending as negative numbers, as yfinance has it, and the free cash flow that follows."""
    by_key = {line["key"]: line for line in cashflow}
    for key in ("capital_expenditure", "dividends_paid"):
        if key in by_key:
            by_key[key]["values"] = [None if v is None else -abs(v) for v in by_key[key]["values"]]
    if {"operating_cash_flow", "capital_expenditure"} <= set(by_key):
        pairs = zip(by_key["operating_cash_flow"]["values"], by_key["capital_expenditure"]["values"])
        cashflow.append({"key": "free_cash_flow", "label": "Free cash flow (operating cash flow less capital expenditure)",
                         "label_local": "", "values": [None if None in p else round(sum(p), 2) for p in pairs]})
    return cashflow


CN_NAMES = {"lrb": CN_INCOME, "fzb": CN_BALANCE, "llb": CN_CASHFLOW}  # Sina's name of each statement
SINA = "https://quotes.sina.cn/cn/api/openapi.php/CompanyFinanceService.getFinanceReport2022"


def statements_cn(q):
    paper = ("sh" if q.suffix == "SS" else "sz") + q.code
    annual = q.period == "annual"
    count = q.limit if annual else q.limit + 3  # the quarters before, to subtract

    def load(source):
        return request("GET", SINA, params={"paperCode": paper, "source": source, "type": 4 if annual else 0,
                                            "page": 1, "num": count}).json()["result"]["data"]

    reports = {part: cached(f"cn_{paper}_{part}_{q.period}_{count}", 6 * HOUR, lambda p=part: load(p))
               for part in CN_NAMES}
    parsed = {part: parse_sina(data) for part, data in reports.items()}
    dates = sorted({d for tables, _ in parsed.values() for d in tables}, reverse=True)[:count]
    if not dates:
        raise Unavailable("no_data", f"Sina Finance has no statements for {q.symbol}.",
                          f"https://finance.sina.com.cn/realstock/company/{paper}/nc.shtml")
    names = dict(CN_NAMES)
    if any(t.get("NETINTEINCO", ("", None))[1] is not None for t in parsed["lrb"][0].values()):
        names["lrb"] = {**CN_INCOME, **CN_BANK_INTEREST}
    parts = {p: table_lines([tables.get(d, {}) for d in dates], names[p]) for p, (tables, _) in parsed.items()}
    return finish(q, dates, parts["lrb"], parts["fzb"], parts["llb"], currency=parsed["lrb"][1] or "CNY",
                  source="Sina Finance",
                  source_url=f"https://finance.sina.com.cn/realstock/company/{paper}/nc.shtml")


def parse_sina(data):
    tables, currency = {}, ""
    for day, report in (data.get("report_list") or {}).items():
        currency = currency or report.get("rCurrency") or ""
        tables[f"{day[:4]}-{day[4:6]}-{day[6:]}"] = {
            line["item_field"]: (line["item_title"], number(line["item_value"]))
            for line in report["data"] if line["item_field"]}
    return tables, currency


QUARTER_ENDS = {1: "03-31", 2: "06-30", 3: "09-30", 4: "12-31"}
TW_NAMES = {"IncomeStatement": TW_INCOME, "BalanceSheet": TW_BALANCE, "CashflowStatement": TW_CASHFLOW}
TW_MAX_PERIODS = 5  # three requests a period at two a second


def tw_periods(today, annual, count):
    """The newest `count` (year, quarter) whose filing deadline has passed."""
    deadlines = {1: (0, 5, 15), 2: (0, 8, 14), 3: (0, 11, 14), 4: (1, 3, 31)}
    found = []
    for year in range(today.year, today.year - 10, -1):
        for quarter in ((4,) if annual else (4, 3, 2, 1)):
            after, month, day = deadlines[quarter]
            if date(year + after, month, day) <= today:
                found.append((year, quarter))
    return found[:count]


def statements_tw(q):
    annual = q.period == "annual"
    count = min(q.limit if annual else q.limit + 1, TW_MAX_PERIODS)  # the quarter before, to subtract
    periods = tw_periods(date.fromisoformat(q.today), annual, count)
    jobs = {(item, y, s): (item, y, s) for y, s in periods
            for item in TW_NAMES}

    def load(job):
        item, year, quarter = job
        age = DAY if (year, quarter) == periods[0] else 30 * DAY
        return parse_mopsfin(cached(f"tw_{q.code}_{item}_{year}{quarter}", age, lambda: request(
            "POST", "https://mopsfin.twse.com.tw/compare/report", data={
                "compareItem": item, "quarter": "true", "ylabel": "", "ys": f"{year}{quarter}", "revenue": "true",
                "bcodeAvg": "false", "companyAvg": "false", "qnumber": "", "companyId": q.code}).text))

    reports = fc.parallel_map(load, jobs, 6)
    periods = [p for p in periods if reports[("IncomeStatement", *p)] or reports[("BalanceSheet", *p)]]
    page = "https://mopsfin.twse.com.tw/"
    if not periods:
        raise Unavailable("no_data", f"The Taiwan exchange has no statements for {q.symbol}.", page)
    income, balance, cashflow = (table_lines([reports[(item, *p)] for p in periods], names)
                                 for item, names in TW_NAMES.items())
    notes = [f"At most {TW_MAX_PERIODS} periods are read."] if q.limit > count else []
    return finish(q, [f"{y}-{QUARTER_ENDS[s]}" for y, s in periods], income, balance, cashflow, currency="TWD",
                  unit=1000, source="TWSE financial comparison site (MOPS)", source_url=page, notes=notes)


def parse_mopsfin(page):
    """{account: (account, value)}: the names are one table and the figures of the company the next one."""
    cells = [text_of(c) for c in re.findall(r"<tr\b[^>]*>(.*?)</tr>", page, re.S)]
    if "會計科目" not in cells or len(cells) % 2:
        return {}
    half = len(cells) // 2
    return {name: (name, number(value)) for name, value in zip(cells[2:half], cells[half + 2:])}


def statements_br(q):
    company, page = b3_company(q)
    data = cached(f"br_fin_{company['codeCVM']}", 6 * HOUR, lambda: b3_call(
        "GetListedFinancial", codeCVM=company["codeCVM"], language="en-us"))
    parsed = parse_b3(data)
    if not parsed:
        raise Unavailable("no_data", f"B3 shows no financial data for {q.symbol}.", page)
    dates, unit, income, balance, cashflow = parsed
    return finish(q, dates, income, balance, cashflow, currency="BRL", unit=unit, source="B3 company page",
                  source_url=page, cumulative=True, notes=[
                      "B3 shows a summary of the latest report: income and cash flow run from 1 January to the period "
                      "end, against the same months of the year before; the balance sheet is compared with the last "
                      "year end. Full annual and quarterly statements are in CVM's open data, which refuses programs."])


def parse_b3(data):
    groups = data.get("consolidated") or data.get("unconsolidated") or []
    tables = {}
    for g in groups:
        part = next((p for p, w in (("balance", "Balance"), ("income", "Income"), ("cashflow", "Cash"))
                     if w in g["title"]), None)
        ends = [iso_day(d.split(" a ")[-1]) for d in (g["dateInicial"], g["dateFinal"])]
        if part:
            tables[part] = (ends, g["results"])
    if not tables:
        return None
    dates = sorted({d for ends, _ in tables.values() for d in ends}, reverse=True)
    out = []
    for part in ("income", "balance", "cashflow"):
        ends, results = tables.get(part, ([], []))
        lines = []
        for r in results:
            values = dict(zip(ends, (number(r["value"]), number(r["value2"]))))
            label = r["describle"].strip()
            key = BR_LINES.get(label) or re.sub(r"\W+", "_", label.lower()).strip("_")
            lines.append({"key": key, "label": label, "label_local": "", "values": [values.get(d) for d in dates]})
        out.append(lines)
    return (dates, 1000 if "thousand" in data.get("titleInitial", "") else 1, *out)


def finish(q, periods, income, balance, cashflow, currency, source, source_url, unit=1, notes=(), cumulative=False):
    notes = list(notes)
    if q.period == "quarter" and not cumulative:
        income, cashflow = single_quarters(periods, income), single_quarters(periods, cashflow)
        notes.append("Reports are cumulative; single quarters are the difference between two reports. Earnings per "
                     "share are given for the first quarter only.")
    income, cashflow = deduct_minorities(income), complete(cashflow)
    periods = periods[:q.limit]
    for line in income + balance + cashflow:
        line["values"] = line["values"][:q.limit]
    income, balance, cashflow = ([x for x in part if any(v is not None for v in x["values"])]
                                 for part in (income, balance, cashflow))
    missing = [{"what": name, "reason": f"{source} gives no figures for it"}
               for name, part in (("income", income), ("balance", balance), ("cashflow", cashflow)) if not part]
    return {"currency": currency, "unit": unit, "period": "year_to_date" if cumulative else q.period,
            "source": source, "source_url": source_url, "periods": periods, "income": income, "balance": balance,
            "cashflow": cashflow, "missing": missing, "notes": notes}


STATEMENTS = {"CN": statements_cn, "TW": statements_tw, "BR": statements_br}


# ── Commands ─────────────────────────────────────────────────────────────────────────────

class Query:
    def __init__(self, args, today=None):
        self.symbol = args.symbol.strip().upper()
        self.code, _, self.suffix = self.symbol.rpartition(".")
        self.country = SUFFIXES.get(self.suffix) if self.code else None
        self.limit = max(1, min(args.limit, 100))
        self.isin = (getattr(args, "isin", "") or "").strip().upper()
        self.name = (getattr(args, "name", "") or "").strip()
        self.period = getattr(args, "period", "annual")
        self.days = max(1, min(getattr(args, "days", 365), 1095))
        # "Today" at the exchanges east of Greenwich may already be tomorrow here
        day = today or (datetime.now(timezone.utc) + timedelta(hours=10)).date()
        self.today, self.since = day.isoformat(), (day - timedelta(days=self.days)).isoformat()


def refused(q, status, message, link=""):
    return {"ok": False, "status": status, "symbol": q.symbol, "message": message, "link": link}


for _country, _owner in (("HK", "hkex"), ("AU", "asx"), ("GB", "fca")):
    if source_terms.refusal(_owner):  # off, not removed: see source_terms.py
        LATEST.pop(_country, None)
        STATEMENTS.pop(_country, None)
if source_terms.refusal("sina"):
    STATEMENTS.pop("CN", None)

LINKS = {
    "CN": "https://www.cninfo.com.cn/", "HK": "https://www1.hkexnews.hk/search/titlesearch.xhtml?lang=en",
    "TW": "https://mops.twse.com.tw/mops/#/web/t05st01", "KR": KIND + "?method=searchDisclosureByCorpMain",
    "BR": "https://www.b3.com.br/en_us/products-and-services/trading/equities/listed-companies.htm",
    "TR": "https://www.kap.org.tr/en/bist-sirketler", "VN": "https://www.hsx.vn/",
    "AU": "https://www.asx.com.au/markets/company/{code}", "DE": "https://www.eqs-news.com/", "IT": ONEINFO,
    "GB": NSM_PAGE, "ES": "https://www.cnmv.es/Portal/Otra-Informacion-Relevante/Consulta-OIR?lang=en",
    **{country: link for country, (_, link) in UNAVAILABLE.items()},
}


def answer(q, handlers, kind):
    if not q.country:
        return refused(q, "unknown_symbol", f"{q.symbol} has no exchange suffix this command covers, such as .HK or .SS.")
    link = LINKS[q.country].format(code=q.code)
    if q.country not in handlers:
        reason = UNAVAILABLE.get(q.country, ("",))[0] or source_terms.refusal(
            {"HK": "hkex", "AU": "asx", "GB": "fca"}.get(q.country)) or ""
        if kind == "statements":
            reason = NO_STATEMENTS.get(q.country, "no source of structured statements is connected for this exchange")
        return refused(q, "not_available", reason[:1].upper() + reason[1:].rstrip(".") + ". The page below has the filings.", link)
    try:
        return handlers[q.country](q)
    except Unavailable as e:
        return refused(q, e.status, e.message, e.link or link)
    except requests.exceptions.RequestException as e:
        return refused(q, "source_unavailable", fc.request_error("The filings site", e), link)
    except (KeyError, ValueError, TypeError, IndexError, AttributeError) as e:
        print(f"{type(e).__name__}: {e}", file=sys.stderr)
        return refused(q, "source_changed", "The filings site answered in a form this script does not know.", link)


def now():
    return datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def latest(q):
    found = answer(q, LATEST, "latest")
    if found.get("ok") is False:
        return found
    rows = [r for r in found["rows"] if r["date"][:10] >= q.since]
    rows.sort(key=lambda r: r["date"], reverse=True)
    rows = rows[:q.limit]
    return {"ok": True, "symbol": q.symbol, "company": found["company"], "source": found["source"],
            "source_url": found["source_url"], "language": found["language"], "fetched_at": now(), "rows": rows,
            "count": len(rows), "notes": found.get("notes", [])}


def statements(q):
    found = answer(q, STATEMENTS, "statements")
    return found if found.get("ok") is False else {"ok": True, "symbol": q.symbol, **found, "fetched_at": now()}


def sources():
    countries = {}
    for suffix, country in SUFFIXES.items():
        c = countries.setdefault(country, {
            "country": country, "suffixes": [], "latest": country in LATEST, "statements": country in STATEMENTS,
            "needs": "isin or name" if country in ("GB", "ES") else "name" if country == "IT" else "",
            "reason": UNAVAILABLE.get(country, ("",))[0], "link": LINKS[country]})
        c["suffixes"].append("." + suffix)
    return {"ok": True, "countries": list(countries.values())}


def main(argv=None):
    parser = argparse.ArgumentParser(description="Company filings from exchanges and regulators")
    commands = parser.add_subparsers(dest="command", required=True)
    p = commands.add_parser("latest")
    p.add_argument("symbol")
    p.add_argument("--limit", type=int, default=40)
    p.add_argument("--days", type=int, default=365)
    p.add_argument("--isin", default="")
    p.add_argument("--name", default="")
    p = commands.add_parser("statements")
    p.add_argument("symbol")
    p.add_argument("--period", choices=("annual", "quarter"), default="annual")
    p.add_argument("--limit", type=int, default=8)
    commands.add_parser("sources")
    args = parser.parse_args(argv)
    if args.command == "sources":
        return sources()
    return {"latest": latest, "statements": statements}[args.command](Query(args))


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8")
    fincept_json.emit(main())
