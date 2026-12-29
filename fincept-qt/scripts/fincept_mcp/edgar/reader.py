"""
Filing reader
=============

The text of one SEC filing, split into its items ("Item 1A. Risk Factors"), and what changed in
each item against an earlier filing of the same form. Behind the in-app reader of the Equity
Research FILINGS tab.

read_document(url, form)            the filing: sections of paragraphs, headings and tables
compare_documents(url, old, form)   what was added, removed or reworded, section by section

Only the filing's primary document is downloaded, straight from the SEC archive. Nothing is
summarised or rewritten: running page headers and page numbers are left out, and a sentence the
page break had cut in two is joined again. Tables are shown but not compared, since their figures
change with every period.
"""

import collections
import difflib
import re
import time
from typing import Any, Dict, List, Optional, Tuple

SEC_ARCHIVES = "https://www.sec.gov/Archives/edgar/data/"
MAX_DOCUMENT_BYTES = 60 * 1024 * 1024

# Items by form. A filing's own heading is shown where it has one; this is for "Item 7." alone.
_TITLES_10K = {
    "1": "Business", "1A": "Risk Factors", "1B": "Unresolved Staff Comments", "1C": "Cybersecurity",
    "2": "Properties", "3": "Legal Proceedings", "4": "Mine Safety Disclosures",
    "5": "Market for Registrant's Common Equity", "6": "Reserved",
    "7": "Management's Discussion and Analysis", "7A": "Quantitative and Qualitative Disclosures About Market Risk",
    "8": "Financial Statements and Supplementary Data", "9": "Changes in and Disagreements With Accountants",
    "9A": "Controls and Procedures", "9B": "Other Information",
    "9C": "Disclosure Regarding Foreign Jurisdictions that Prevent Inspections",
    "10": "Directors, Executive Officers and Corporate Governance", "11": "Executive Compensation",
    "12": "Security Ownership", "13": "Certain Relationships and Related Transactions",
    "14": "Principal Accountant Fees and Services", "15": "Exhibits and Financial Statement Schedules",
    "16": "Form 10-K Summary",
}
_TITLES_10Q = {
    ("I", "1"): "Financial Statements", ("I", "2"): "Management's Discussion and Analysis",
    ("I", "3"): "Quantitative and Qualitative Disclosures About Market Risk", ("I", "4"): "Controls and Procedures",
    ("II", "1"): "Legal Proceedings", ("II", "1A"): "Risk Factors",
    ("II", "2"): "Unregistered Sales of Equity Securities", ("II", "3"): "Defaults Upon Senior Securities",
    ("II", "4"): "Mine Safety Disclosures", ("II", "5"): "Other Information", ("II", "6"): "Exhibits",
}

_ITEM = re.compile(r"^(?:part\s+(?P<part>i{1,3}|iv)\b[\s.,:;|\-\u2013\u2014]*)?items?\s+"
                   r"(?P<num>\d{1,2}(?:\.\d{2})?)(?P<letter>[a-k])?(?![a-z0-9])[\s.:;|)\-\u2013\u2014]*(?P<title>.*)$",
                   re.I | re.S)
_PART = re.compile(r"^part\s+(i{1,3}|iv)\b[\s.,:;|\-\u2013\u2014]*(?P<rest>.*)$", re.I | re.S)
# Set at the top of every page of the annual report behind some 10-Ks.
_RUNNING_TITLE = re.compile(r"(?i)(management.s discussion and analysis|notes to (the )?consolidated financial "
                            r"statements)$")
_BLOCK_TAGS = {"p", "div", "h1", "h2", "h3", "h4", "h5", "h6", "li", "ul", "ol", "section", "article", "center",
               "blockquote", "pre", "hr", "body", "html", "tr", "td", "th", "dl", "dt", "dd", "title", "address"}
_SKIP_TAGS = {"script", "style", "head", "ix:header", "noscript"}
_HEADING_TAGS = {"h1", "h2", "h3", "h4", "h5", "h6", "b", "strong", "th"}

Block = Tuple[str, Any]  # ("h" | "p", text) or ("t", [[cell, ...], ...])


class ReaderError(Exception):
    """A failure with a message fit to show the user."""


# ── HTML to blocks ────────────────────────────────────────────────────────────

def _clean(text: str) -> str:
    return re.sub(r"\s+", " ", text.replace("\u00a0", " ").replace("\u200b", "").replace("\u00ad", "")).strip()


def _style(el) -> str:
    return (el.get("style") or "").replace(" ", "").lower()


def _hidden(el) -> bool:
    return "display:none" in _style(el)


def _tag(el) -> str:
    return el.tag.lower() if isinstance(el.tag, str) else ""


def _cell_text(el) -> str:
    out = []

    def walk(node):
        tag = _tag(node)
        if not tag or tag in _SKIP_TAGS or _hidden(node):
            return
        if tag == "br" or tag in _BLOCK_TAGS:
            out.append(" ")
        out.append(node.text or "")
        for child in node:
            walk(child)
            out.append(child.tail or "")
        if tag in _BLOCK_TAGS:
            out.append(" ")
    walk(el)
    return _clean("".join(out))


def _table_rows(table) -> List[List[str]]:
    """The cells that say something. A sign or a bracket in a cell of its own ("$", ")", "%") belongs
    to the figure beside it."""
    rows = []
    for tr in table.iter("tr"):
        if _hidden(tr) or next((a for a in tr.iterancestors("table")), None) is not table:
            continue
        cells: List[str] = []
        prefix = ""
        for td in tr:
            if _tag(td) not in ("td", "th") or _hidden(td):
                continue
            text = _cell_text(td)
            if not text:
                continue
            if re.fullmatch(r"[$\u20ac\u00a3\u00a5]", text):
                prefix = text
            elif cells and not prefix and re.fullmatch(r"\)?\s?(%|x|pts|bps)?\)?", text):
                cells[-1] += text
            else:
                cells.append(prefix + text)
                prefix = ""
        if prefix:
            cells.append(prefix)
        if cells:
            rows.append(cells)
    return rows


def _is_layout(rows: List[List[str]]) -> bool:
    """A table that only places text: a bullet and its sentence, "Item 1A." and its title."""
    if all(len(r) == 1 for r in rows):
        return True
    figure = re.compile(r"^[($\u20ac\u00a3\u00a5\-\u2014\u2013]*[\d.,]+[)%]*$|^[\u2014\u2013-]$")
    return all(len(r) <= 2 and len(r[0]) <= 14 for r in rows) and \
        not any(len(r) == 2 and figure.match(r[1]) for r in rows)


def html_blocks(html) -> List[Block]:
    """Paragraphs, headings (all bold) and tables of a document, in reading order."""
    from lxml import html as lxml_html

    if isinstance(html, str):
        html = html.encode("utf-8", "replace")
    root = lxml_html.fromstring(html, parser=lxml_html.HTMLParser(encoding="utf-8", huge_tree=True))
    out: List[Block] = []
    run: List[Tuple[str, bool]] = []  # text of the block being read, and whether it is bold

    def flush():
        text = _clean("".join(t for t, _ in run))
        if text:
            weight = sum(len(t.strip()) for t, bold in run if bold)
            whole = sum(len(t.strip()) for t, _ in run)
            text = re.sub(r"^([\u2022\u25cf\u25aa\u25e6\u00b7])\s*", "\u2022 ", text)
            out.append(("h" if weight >= 0.9 * whole and len(text) <= 300 else "p", text))
        run.clear()

    # An explicit stack: some filings nest deeper than Python's recursion limit.
    stack = [(root, False, False)]
    while stack:
        el, bold, closing = stack.pop()
        tag = _tag(el)
        if closing:
            if tag in _BLOCK_TAGS:
                flush()
            if el.tail:
                run.append((el.tail, bold))
            continue
        if not tag or tag in _SKIP_TAGS or _hidden(el):
            if el.tail and el is not root:
                run.append((el.tail, bold))
            continue
        if tag == "table":
            flush()
            rows = _table_rows(el)
            if rows and _is_layout(rows):
                heavy = "font-weight:700" in _descendant_styles(el) or "font-weight:bold" in _descendant_styles(el) \
                    or any(True for _ in el.iter("b", "strong"))
                for r in rows:
                    out.append(("h" if heavy and len(" ".join(r)) <= 300 else "p", _clean(" ".join(r))))
            elif rows:
                out.append(("t", rows))
            if el.tail:
                run.append((el.tail, bold))
            continue
        if tag == "br":
            run.append((" ", bold))
        if tag in _BLOCK_TAGS:
            flush()
        style = _style(el)
        if tag == "hr" or "page-break-" in style:
            out.append(("/", ""))
        inner = bold or tag in _HEADING_TAGS or "font-weight:bold" in style or "font-weight:700" in style
        if "font-weight:400" in style or "font-weight:normal" in style:
            inner = False
        if el.text:
            run.append((el.text, inner))
        stack.append((el, bold, True))
        for child in reversed(el):
            stack.append((child, inner, False))
    flush()
    return _join_pages(out)


def _descendant_styles(el) -> str:
    return " ".join(_style(d) for d in el.iter() if isinstance(d.tag, str))


def text_blocks(text: str) -> List[Block]:
    """Paragraphs of a plain-text filing (before about 2001)."""
    out: List[Block] = []
    for part in re.split(r"\n\s*\n", text.replace("\r", "")):
        if re.search(r"\S {3,}\S", part) and re.search(r"\d", part):
            out.append(("t", [[c for c in re.split(r" {2,}", line.strip()) if c] for line in part.split("\n")
                              if line.strip()]))
        elif _clean(part):
            out.append(("p", _clean(part)))
    return _join_pages(out)


def _join_pages(blocks: List[Block]) -> List[Block]:
    """Without page breaks ("/" blocks) and the running header and footer of every page, and with the
    sentences they cut in two."""
    shapes = collections.defaultdict(set)
    for kind, body in blocks:
        text = " ".join(body[0]) if kind == "t" and len(body) == 1 else body if kind != "t" else ""
        if text and len(text) <= 120 and re.search(r"\d", text):
            shapes[re.sub(r"\d+", "#", text)].add(text)
    counters = {shape for shape, texts in shapes.items()
                if len(texts) >= 5 and re.search(r"(?i)\bform #-[kqf]\b|annual report|\|", shape)}
    out: List[Block] = []
    titled = set()
    cut = False  # a page ended since the last block kept
    for kind, body in blocks:
        text = " ".join(body[0]) if kind == "t" and len(body) == 1 else body if kind != "t" else ""
        if kind == "/":
            cut = True
            continue
        if _RUNNING_TITLE.match(text):
            if text.lower() in titled:
                cut = True
                continue
            titled.add(text.lower())
        if text and (text.lower() == "table of contents" or re.fullmatch(r"[-\u2013\u2014 ]*\d{1,3}[-\u2013\u2014 ]*", text)
                     or re.sub(r"\d+", "#", text) in counters):
            cut = True
            continue
        if cut and kind == "p" and out and out[-1][0] == "p" and body[:1].islower() and \
                not re.search(r"[.!?:;][\"\u201d)]*$", out[-1][1]):
            out[-1] = ("p", out[-1][1] + " " + body)
        else:
            out.append((kind, body))
        cut = False
    return out


# ── Items ─────────────────────────────────────────────────────────────────────

def _rank(part: str, num: str, letter: str) -> float:
    parts = {"": 0, "I": 1, "II": 2, "III": 3, "IV": 4}
    return parts.get(part, 0) * 10000 + float(num) * 100 + (ord(letter) - 64 if letter else 0)


def _candidates(blocks: List[Block], form: str) -> List[Dict[str, Any]]:
    """Every block that could be the heading of an item, tables of contents included."""
    quarterly = form.upper().startswith("10-Q")
    found, part = [], ""
    for i, (kind, body) in enumerate(blocks):
        texts = [(None, " ".join(r)) for r in body] if kind == "t" else [(None, body)]
        for _, text in texts:
            if len(text) > 260:
                continue
            m = _ITEM.match(text)
            if not m:
                p = _PART.match(text)
                if p and len(text) <= 120:
                    part = p.group(1).upper()
                continue
            title = _clean(m.group("title"))
            both = re.match(r"(?:and|&)\s+\d{1,2}[a-c]?[\s.:\-\u2013\u2014]*(.*)$", title, re.I)
            if both:
                title = both.group(1)
            if title[:1].islower() or len(title.split()) > 30:
                continue  # "Item 1A of this report": a sentence, not a heading
            if m.group("part"):
                part = m.group("part").upper()
            letter = (m.group("letter") or "").upper()
            found.append({
                "at": i, "num": m.group("num"), "letter": letter, "part": part if quarterly else "",
                "title": re.sub(r"(?:[\s.|]+\d{1,3})?[\s.|]*$", "", title),
                "rank": _rank(part if quarterly else "", m.group("num"), letter),
            })
    return found


def split_sections(blocks: List[Block], form: str) -> List[Dict[str, Any]]:
    """[{"id", "item", "title", "blocks"}] in the order of the filing.

    The same headings come in the table of contents and in the text (often once a page). The real ones are
    those with the text behind them: the longest run of items in rising order. A document without
    items (a proxy statement, a press release) is one section without an id."""
    found = _candidates(blocks, form)
    # The heading repeated on every page is one heading.
    runs: List[Dict[str, Any]] = []
    for c in found:
        if runs and runs[-1]["rank"] == c["rank"]:
            continue
        runs.append(dict(c))
    size = [len(b[1]) if b[0] != "t" else sum(len(x) for r in b[1] for x in r) for b in blocks]
    for i, c in enumerate(runs):
        end = runs[i + 1]["at"] if i + 1 < len(runs) else len(blocks)
        c["weight"] = sum(size[c["at"]:end]) + 1
    best: List[Tuple[int, Optional[int]]] = []  # weight of the best chain ending here, and the one before it
    for i, c in enumerate(runs):
        weight, before = c["weight"], None
        for j in range(i):
            if runs[j]["rank"] < c["rank"] and runs[j]["at"] < c["at"] and best[j][0] + c["weight"] > weight:
                weight, before = best[j][0] + c["weight"], j
        best.append((weight, before))
    chain: List[Dict[str, Any]] = []
    at = max(range(len(best)), key=lambda i: best[i][0]) if best else None
    while at is not None:
        chain.append(runs[at])
        at = best[at][1]
    chain.reverse()
    if len(chain) < (1 if form.upper().startswith("8-K") else 3):
        return [{"id": "", "item": "", "title": "", "blocks": blocks}]

    def without_next_part(body):  # "PART II" stands before the item it begins with
        while body and body[-1][0] != "t" and len(body[-1][1]) <= 120 and _PART.match(body[-1][1]):
            body = body[:-1]
        return body

    base = form.upper().split("/")[0]
    sections = []
    cover = without_next_part(blocks[:chain[0]["at"]])
    if cover:
        sections.append({"id": "cover", "item": "", "title": "", "blocks": cover})
    for i, c in enumerate(chain):
        end = chain[i + 1]["at"] if i + 1 < len(chain) else len(blocks)
        body = without_next_part(blocks[c["at"] + 1:end])
        number = c["num"] + c["letter"]
        title = c["title"]
        if not title and body and body[0][0] != "t" and len(body[0][1]) <= 160:
            title, body = body[0][1], body[1:]
        known = _TITLES_10Q.get((c["part"], number)) if base.startswith("10-Q") else \
            _TITLES_10K.get(number) if base.startswith("10-K") else None
        sections.append({
            "id": (c["part"] + "-" if c["part"] else "") + number,
            "item": (f"Part {c['part']}, " if c["part"] else "") + f"Item {number}",
            "title": title or known or "", "blocks": body,
        })
    return sections


# ── Download ──────────────────────────────────────────────────────────────────

def _download(url: str) -> bytes:
    import requests

    from . import base

    if not str(url or "").startswith(SEC_ARCHIVES):
        raise ReaderError("Only documents of the SEC archive can be read here.")
    headers = {"User-Agent": base.resolve_sec_identity(), "Accept-Encoding": "gzip, deflate"}
    for attempt in range(3):
        try:
            resp = requests.get(url, headers=headers, timeout=(10, 60))
        except requests.RequestException as exc:
            raise ReaderError(f"The SEC archive could not be reached ({type(exc).__name__}).") from exc
        if resp.status_code != 429 and resp.status_code < 500:
            break
        time.sleep(1.0 + 2.0 * attempt)
    if resp.status_code == 404:
        raise ReaderError("The SEC archive has no such document.")
    if resp.status_code != 200:
        raise ReaderError(f"The SEC archive answered with HTTP {resp.status_code}. Try again in a few minutes.")
    if len(resp.content) > MAX_DOCUMENT_BYTES:
        raise ReaderError("This document is too large to be shown here. Open it on SEC.gov.")
    return resp.content


def load(url: str, form: str) -> List[Dict[str, Any]]:
    path = str(url or "").lower()
    if not path.endswith((".htm", ".html", ".txt")):
        raise ReaderError("This filing is not a text document. Open it on SEC.gov.")
    raw = _download(url)
    blocks = text_blocks(raw.decode("utf-8", "replace")) if path.endswith(".txt") else html_blocks(raw)
    if not blocks:
        raise ReaderError("The document has no text (it may be a scan or a form). Open it on SEC.gov.")
    return split_sections(blocks, form)


def _size(block: Block) -> int:
    return len(block[1]) if block[0] != "t" else sum(len(c) + 4 for row in block[1] for c in row)


def _parts(blocks: List[Block], limit: int = 40000) -> List[List[Block]]:
    """A long section in readable lengths, cut before a heading. Some companies file their whole annual
    report under one item."""
    out: List[List[Block]] = [[]]
    size = 0
    for block in blocks:
        if out[-1] and (size >= 1.5 * limit or (size >= limit and block[0] == "h")):
            out.append([])
            size = 0
        out[-1].append(block)
        size += _size(block)
    return out


def read_document(url: str, form: str) -> Dict[str, Any]:
    try:
        sections = load(url, form)
    except ReaderError as exc:
        return {"success": False, "error": str(exc)}
    out = []
    for s in sections:
        parts = _parts(s["blocks"])
        for n, blocks in enumerate(parts, start=1):
            out.append({"id": s["id"], "item": s["item"], "title": s["title"], "part": n, "parts": len(parts),
                        # What a part is about: the heading it begins with.
                        "heading": next((b[1] for b in blocks[:12] if b[0] == "h"), "") if len(parts) > 1 else "",
                        "blocks": blocks})
    return {"success": True, "data": {"url": url, "form": form, "itemised": bool(sections[0]["id"]),
                                      "sections": out}}


# ── Comparison ────────────────────────────────────────────────────────────────

def _words(text: str) -> List[str]:
    return re.findall(r"\s*\S+", text)


def _without_figures(text: str) -> str:
    """For telling a reworded sentence from one that only moved on by a period."""
    months = r"january|february|march|april|may|june|july|august|september|october|november|december"
    text = re.sub(rf"\b(?:{months})\b", "@", text.lower())
    text = re.sub(r"\b(?:first|second|third|fourth)\s+quarters?\b", "@", text)
    return re.sub(r"[\d.,]*\d[\d.,]*", "@", text)


def word_changes(old: str, new: str) -> List[List[str]]:
    """[["=" | "-" | "+", text], ...] turning `old` into `new`."""
    a, b = _words(old), _words(new)
    key_a, key_b = [w.strip() for w in a], [w.strip() for w in b]
    out: List[List[str]] = []

    def put(op, words):
        text = "".join(words)
        if text:
            if out and out[-1][0] == op:
                out[-1][1] += text
            else:
                out.append([op, text])
    for op, i1, i2, j1, j2 in difflib.SequenceMatcher(None, key_a, key_b, autojunk=False).get_opcodes():
        if op == "equal":
            put("=", b[j1:j2])
        else:
            put("-", a[i1:i2])
            put("+", b[j1:j2])
    return out


def compare_blocks(old: List[Block], new: List[Block]) -> Dict[str, Any]:
    """What `new` says that `old` did not, and the other way round, paragraph by paragraph.

    ops: ["=", n] n unchanged paragraphs, ["+", text], ["-", text], ["~", changes] reworded,
    ["#", changes] the same but for its figures and dates. A paragraph that only moved is unchanged."""
    a = [b[1] for b in old if b[0] != "t"]
    b = [x[1] for x in new if x[0] != "t"]
    matched: Dict[int, int] = {}  # new -> old
    for op, i1, i2, j1, j2 in difflib.SequenceMatcher(None, a, b, autojunk=False).get_opcodes():
        if op == "equal":
            matched.update(zip(range(j1, j2), range(i1, i2)))
    left = collections.defaultdict(list)
    used = set(matched.values())
    for i, text in enumerate(a):
        if i not in used:
            left[text].append(i)
    for j, text in enumerate(b):  # moved
        if j not in matched and left.get(text):
            matched[j] = left[text].pop(0)
    # Reworded: the unmatched paragraph that shares most of its words.
    used = set(matched.values())
    def bag_of(text):
        return collections.Counter(re.findall(r"\w+|@", _without_figures(text)))

    bags = {i: bag_of(a[i]) for i in range(len(a)) if i not in used}
    holders = collections.defaultdict(list)  # word -> the old paragraphs that have it
    for i, bag in bags.items():
        for word in bag:
            holders[word].append(i)
    reworded: Dict[int, int] = {}
    pairs = []
    for j, text in enumerate(b):
        if j in matched:
            continue
        bag = bag_of(text)
        total = sum(bag.values())
        if total < 4:
            continue
        # Only paragraphs that share its less common words can share most of them.
        rare = sorted((w for w in bag if w in holders), key=lambda w: len(holders[w]))[:12]
        near = collections.Counter(i for w in rare for i in holders[w][:60])
        for i, _ in near.most_common(12):
            size = total + sum(bags[i].values())
            shared = 2.0 * sum((bag & bags[i]).values()) / size
            if shared >= 0.6:
                pairs.append((-shared, abs(i - j), j, i))
    for _, _, j, i in sorted(pairs):
        if j not in reworded and i in bags:
            reworded[j] = i
            del bags[i]
    # In the order of the new text; what is gone stands where it stood.
    ops: List[List[Any]] = []
    gone = sorted(bags)
    counts = {"added": 0, "removed": 0, "changed": 0, "figures": 0, "same": 0}

    def same():
        counts["same"] += 1
        if ops and ops[-1][0] == "=":
            ops[-1][1] += 1
        else:
            ops.append(["=", 1])

    def drop_before(position):
        while gone and gone[0] < position:
            ops.append(["-", a[gone.pop(0)]])
            counts["removed"] += 1
    for j, text in enumerate(b):
        if j in matched:
            drop_before(matched[j])
            same()
        elif j in reworded:
            i = reworded[j]
            drop_before(i)
            only_figures = _without_figures(a[i]) == _without_figures(text)
            counts["figures" if only_figures else "changed"] += 1
            ops.append(["#" if only_figures else "~", word_changes(a[i], text)])
        else:
            counts["added"] += 1
            ops.append(["+", text])
    drop_before(len(a) + 1)
    return {**counts, "ops": ops}


def compare_sections(old: List[Dict[str, Any]], new: List[Dict[str, Any]]) -> List[Dict[str, Any]]:
    """compare_blocks() for every section of either filing, matched by item."""
    before = {s["id"]: s for s in old}
    out = []
    for s in new:
        o = before.pop(s["id"], None)
        out.append({"id": s["id"], "item": s["item"], "title": s["title"], "state": "both" if o else "new",
                    **compare_blocks(o["blocks"] if o else [], s["blocks"])})
    for s in old:
        if s["id"] in before:
            out.append({"id": s["id"], "item": s["item"], "title": s["title"], "state": "gone",
                        **compare_blocks(s["blocks"], [])})
    return out


def compare_documents(url: str, old_url: str, form: str) -> Dict[str, Any]:
    try:
        new, old = load(url, form), load(old_url, form)
    except ReaderError as exc:
        return {"success": False, "error": str(exc)}
    if bool(new[0]["id"]) != bool(old[0]["id"]):
        # Items were found in one of the two only: compared as a whole.
        def whole(sections):
            return [{"id": "", "item": "", "title": "", "blocks": [b for s in sections for b in s["blocks"]]}]
        new, old = whole(new), whole(old)
    return {"success": True, "data": {"url": url, "old_url": old_url, "form": form,
                                      "sections": compare_sections(old, new)}}
