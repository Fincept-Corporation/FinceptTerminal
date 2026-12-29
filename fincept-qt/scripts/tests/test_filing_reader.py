"""fincept_mcp/edgar/reader.py: a filing's text split into its items, and what changed against an
earlier one. Small documents written for the case; nothing is downloaded."""

import os
import sys
import types
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, HERE)

# The package's own __init__ loads edgartools, which the reader does not need.
_pkg = types.ModuleType("edgar_reader_under_test")
_pkg.__path__ = [os.path.join(HERE, "fincept_mcp", "edgar")]
sys.modules["edgar_reader_under_test"] = _pkg

import edgar_reader_under_test.reader as rd  # noqa: E402

BOLD = 'style="font-weight:700"'
PARA = "The company sells widgets in many countries and depends on a small number of suppliers. " * 4


def annual(*items, contents=True):
    """A 10-K with a table of contents, each item given as (number, title, body html)."""
    toc = "<table>" + "".join(f"<tr><td>Item {n}.</td><td>{t}</td><td>{i + 3}</td></tr>"
                              for i, (n, t, _) in enumerate(items)) + "</table>" if contents else ""
    body = "".join(f"<div {BOLD}>Item {n}.&#160;&#160;{t}</div>{b}" for n, t, b in items)
    return f"<html><head><title>x</title></head><body><p>ACME CORP annual report</p>{toc}{body}</body></html>"


def texts(blocks):
    return [b[1] for b in blocks if b[0] != "t"]


class Blocks(unittest.TestCase):
    def test_paragraphs_headings_and_hidden_text(self):
        blocks = rd.html_blocks(
            f"<body><ix:header><p>machine data</p></ix:header><div style='display: none'>hidden</div>"
            f"<div><span {BOLD}>Our <i>risks</i></span></div><div><span>One</span> <span {BOLD}>bold</span> word"
            "<br/>next&#160;line.</div><ul><li>&#8226;first</li><li>second</li></ul></body>")
        self.assertEqual(blocks, [("h", "Our risks"), ("p", "One bold word next line."), ("p", "\u2022 first"),
                                  ("p", "second")])

    def test_figures_keep_their_signs_and_brackets(self):
        blocks = rd.html_blocks(
            "<table><tr><td></td><td>2025</td><td></td><td>2024</td></tr>"
            "<tr><td>Net loss</td><td>$</td><td>(12</td><td>)</td><td>$</td><td>7</td><td></td></tr>"
            "<tr><td>Margin</td><td>(3.1</td><td>)%</td><td>2.0</td><td>%</td></tr></table>")
        self.assertEqual(blocks, [("t", [["2025", "2024"], ["Net loss", "$(12)", "$7"], ["Margin", "(3.1)%", "2.0%"]])])

    def test_a_table_that_only_places_text_is_text(self):
        blocks = rd.html_blocks("<table><tr><td>&#8226;</td><td>a supplier fails</td></tr>"
                                "<tr><td>&#8226;</td><td>demand falls</td></tr></table>")
        self.assertEqual(texts(blocks), ["\u2022 a supplier fails", "\u2022 demand falls"])

    def test_page_breaks_do_not_cut_sentences(self):
        pages = "".join(f"<p>Sentence {n} begins and</p><p>Acme Corp | 2025 Form 10-K | {n}</p><p>{n}</p>"
                        f"<p>table of contents</p><p>goes on to its end.</p>" for n in range(1, 7))
        got = texts(rd.html_blocks(f"<body>{pages}</body>"))
        self.assertEqual(got, [f"Sentence {n} begins and goes on to its end." for n in range(1, 7)])

    def test_deep_nesting(self):
        self.assertEqual(texts(rd.html_blocks("<div>" * 3000 + "deep" + "</div>" * 3000)), ["deep"])

    def test_plain_text_filing(self):
        blocks = rd.text_blocks("ITEM 1. BUSINESS\n\nWe make\nwidgets.\n\nSales    100    90\nCosts     80    70\n")
        self.assertEqual(blocks[1], ("p", "We make widgets."))
        self.assertEqual(blocks[2], ("t", [["Sales", "100", "90"], ["Costs", "80", "70"]]))


class Sections(unittest.TestCase):
    def split(self, html, form="10-K"):
        return rd.split_sections(rd.html_blocks(html), form)

    def test_items_not_the_table_of_contents(self):
        s = self.split(annual(("1", "Business", f"<p>{PARA}</p>"), ("1A", "Risk Factors", f"<p>{PARA}</p><p>More.</p>"),
                              ("1B", "Unresolved Staff Comments", "<p>None.</p>"),
                              ("7", "", f"<p {BOLD}>Management&#8217;s Discussion</p><p>{PARA}</p>")))
        self.assertEqual([(x["id"], x["title"]) for x in s],
                         [("cover", ""), ("1", "Business"), ("1A", "Risk Factors"), ("1B", "Unresolved Staff Comments"),
                          ("7", "Management\u2019s Discussion")])
        self.assertEqual(texts(s[2]["blocks"]), [PARA.strip(), "More."])
        self.assertEqual(texts(s[3]["blocks"]), ["None."])
        self.assertEqual(s[2]["item"], "Item 1A")

    def test_a_reference_is_not_a_heading(self):
        s = self.split(annual(("1", "Business", f"<p>{PARA}</p><p>Item 1A of this report lists risks.</p>"
                                                f"<p>Item 7 and other parts</p><p>{PARA}</p>"),
                              ("2", "Properties", "<p>Owned.</p>"), ("3", "Legal Proceedings", "<p>None.</p>")))
        self.assertEqual([x["id"] for x in s], ["cover", "1", "2", "3"])
        self.assertEqual(len(s[1]["blocks"]), 4)

    def test_the_heading_of_every_page_is_one_heading(self):
        page = f"<p>{PARA}</p><div {BOLD}>Item 1A. Risk Factors</div>"
        s = self.split(annual(("1", "Business", f"<p>{PARA}</p>"), ("1A", "Risk Factors", page * 3 + f"<p>{PARA}</p>"),
                              ("2", "Properties", "<p>Owned.</p>")))
        self.assertEqual([x["id"] for x in s], ["cover", "1", "1A", "2"])
        self.assertEqual(texts(s[2]["blocks"]).count(PARA.strip()), 4)

    def test_quarterly_items_belong_to_their_part(self):
        body = "".join(f"<p>PART {p}</p>" + "".join(f"<p>Item {n}. {t}</p><p>{PARA}</p>" for n, t in items)
                       for p, items in (("I", [("1", "Financial Statements"), ("2", "")]),
                                        ("II", [("1", "Legal Proceedings"), ("1A", "Risk Factors")])))
        s = self.split(f"<body>{body}</body>", "10-Q")
        self.assertEqual([x["id"] for x in s], ["I-1", "I-2", "II-1", "II-1A"])
        self.assertEqual(s[3]["item"], "Part II, Item 1A")

    def test_other_documents_are_one_section(self):
        s = self.split(f"<body><p>Notice of annual meeting</p><p>{PARA}</p></body>", "DEF 14A")
        self.assertEqual([(x["id"], len(x["blocks"])) for x in s], [("", 2)])
        s = self.split(f"<body><p>Item 2.02 Results of Operations</p><p>{PARA}</p>"
                       "<p>Item 9.01 Exhibits</p><p>99.1</p></body>", "8-K")
        self.assertEqual([(x["id"], x["title"]) for x in s], [("2.02", "Results of Operations"), ("9.01", "Exhibits")])

    def test_long_sections_come_in_parts(self):
        blocks = [("h", f"Note {i}") if i % 4 == 0 else ("p", "x" * 1000) for i in range(80)]
        parts = rd._parts(blocks, 10000)
        self.assertEqual([b for p in parts for b in p], blocks)
        self.assertTrue(all(p[0][0] == "h" for p in parts))
        self.assertLessEqual(max(sum(rd._size(b) for b in p) for p in parts), 15000)


class Comparison(unittest.TestCase):
    def test_added_removed_reworded_and_moved(self):
        a = "We depend on one supplier for our most important component."
        b = "Demand for widgets may fall in the coming years."
        c = "We may lose key employees to competitors in our industry."
        new = "A new tariff on widgets was announced this year."
        old = [("p", a), ("p", b), ("p", c), ("t", [["1", "2"]])]
        r = rd.compare_blocks(old, [("p", c), ("p", new), ("p", a.replace("one supplier", "two suppliers"))])
        self.assertEqual({k: r[k] for k in ("added", "removed", "changed", "figures", "same")},
                         {"added": 1, "removed": 1, "changed": 1, "figures": 0, "same": 1})
        kinds = [op[0] for op in r["ops"]]
        self.assertEqual(sorted(kinds), sorted(["=", "+", "-", "~"]))
        changes = next(op[1] for op in r["ops"] if op[0] == "~")
        self.assertEqual("".join(t for k, t in changes if k != "+"), a)
        self.assertEqual([t.strip() for k, t in changes if k == "-"], ["one supplier"])
        self.assertEqual([t.strip() for k, t in changes if k == "+"], ["two suppliers"])

    def test_figures_and_dates_alone(self):
        old = [("p", "Net sales were $94.9 billion in the fourth quarter ended September 28, 2024.")]
        new = [("p", "Net sales were $102.5 billion in the first quarter ended March 27, 2025.")]
        r = rd.compare_blocks(old, new)
        self.assertEqual((r["figures"], r["changed"]), (1, 0))
        r = rd.compare_blocks(old, [("p", "Net sales rose to $102.5 billion in the first quarter ended March 27, 2025.")])
        self.assertEqual((r["figures"], r["changed"]), (0, 1))

    def test_what_is_gone_stands_where_it_stood(self):
        names = ["Alpha paragraph text here", "Bravo sentence of words", "Charlie closing remark now"]
        r = rd.compare_blocks([("p", t) for t in names], [("p", names[0]), ("p", names[2])])
        self.assertEqual(r["ops"], [["=", 1], ["-", names[1]], ["=", 1]])

    def test_sections_of_either_filing(self):
        s = lambda i, *p: {"id": i, "item": "Item " + i, "title": i, "blocks": [("p", t) for t in p]}  # noqa: E731
        r = rd.compare_sections([s("1", "Same text."), s("6", "Selected data.")], [s("1", "Same text."), s("1C", "Cyber.")])
        self.assertEqual([(x["id"], x["state"], x["added"], x["removed"], x["same"]) for x in r],
                         [("1", "both", 0, 0, 1), ("1C", "new", 1, 0, 0), ("6", "gone", 0, 1, 0)])

    def test_documents(self):
        html = {"new": annual(("1", "Business", f"<p>{PARA}</p>"), ("2", "Properties", "<p>We own a plant.</p>"),
                              ("3", "Legal Proceedings", "<p>None.</p>")),
                "old": annual(("1", "Business", f"<p>{PARA}</p>"), ("2", "Properties", "<p>None.</p>"),
                              ("3", "Legal Proceedings", "<p>None.</p>"))}
        url = rd.SEC_ARCHIVES + "1/2/{}.htm"
        with mock.patch.object(rd, "_download", side_effect=lambda u: html[u.split("/")[-1][:3]].encode()):
            doc = rd.read_document(url.format("new"), "10-K")["data"]
            cmp = rd.compare_documents(url.format("new"), url.format("old"), "10-K")["data"]
        self.assertTrue(doc["itemised"])
        self.assertEqual([(x["id"], x["part"], x["parts"]) for x in doc["sections"]][1:3], [("1", 1, 1), ("2", 1, 1)])
        self.assertEqual([x["id"] for x in cmp["sections"] if x["added"] or x["removed"] or x["changed"]], ["2"])


class Addresses(unittest.TestCase):
    def test_only_the_archive_and_only_text(self):
        for url, why in (("https://example.com/a.htm", "SEC archive"), ("", "text document"),
                         (rd.SEC_ARCHIVES + "1/2/form4.xml", "text document")):
            r = rd.read_document(url, "10-K")
            self.assertFalse(r["success"])
            self.assertIn(why, r["error"])


if __name__ == "__main__":
    unittest.main()
