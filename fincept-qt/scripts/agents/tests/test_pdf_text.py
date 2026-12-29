"""agents/pdf_text.py: what it answers for good, scanned, protected and damaged PDFs.

pypdf is replaced by a stand-in with the parts of its interface the script uses, so these
tests need no PDF files and run without the package.
"""

import json
import subprocess
import sys
import types
from pathlib import Path

import pytest

SCRIPT = Path(__file__).resolve().parents[1] / "pdf_text.py"
sys.path.insert(0, str(SCRIPT.parent))

import pdf_text  # noqa: E402


class Page:
    def __init__(self, text):
        self.text = text

    def extract_text(self):
        if isinstance(self.text, Exception):
            raise self.text
        return self.text


def use_pypdf(monkeypatch, pages, password=None, broken=None):
    class PdfReader:
        def __init__(self, stream, strict=True):
            assert stream.read(4) == b"%PDF"
            assert strict is False
            if broken:
                raise broken
            self.pages = [Page(p) for p in pages]
            self.is_encrypted = password is not None

        def decrypt(self, given):
            return 1 if given == password else 0

    module = types.ModuleType("pypdf")
    module.PdfReader = PdfReader
    monkeypatch.setitem(sys.modules, "pypdf", module)


def test_pages_in_order_and_scanned_ones_empty(monkeypatch):
    use_pypdf(monkeypatch, ["Revenue  \n\n\n\n 10\x00 ", "", None, "Debt \ud83d"])
    result = pdf_text.read_pdf(b"%PDF-1.7")
    assert result == {"pages": ["Revenue\n\n 10", "", "", "Debt ?"], "encrypted": False, "truncated": False}
    json.dumps(result)


def test_one_damaged_page_does_not_lose_the_others(monkeypatch, capsys):
    use_pypdf(monkeypatch, ["one", KeyError("/Font"), "three"])
    assert pdf_text.read_pdf(b"%PDF")["pages"] == ["one", "", "three"]
    captured = capsys.readouterr()
    assert "page 2" in captured.err and captured.out == ""


def test_protected_files(monkeypatch):
    use_pypdf(monkeypatch, ["text"], password="")  # opens without a password
    assert pdf_text.read_pdf(b"%PDF") == {"pages": ["text"], "encrypted": True, "truncated": False}
    use_pypdf(monkeypatch, ["text"], password="secret")
    refused = pdf_text.read_pdf(b"%PDF")
    assert "password" in refused["error"] and refused["needs_password"] is True


def test_errors_are_told(monkeypatch):
    assert "error" in pdf_text.read_pdf(b"")
    use_pypdf(monkeypatch, [], broken=ValueError("no trailer"))
    assert "no trailer" in pdf_text.read_pdf(b"%PDF")["error"]
    monkeypatch.setitem(sys.modules, "pypdf", None)  # importing it fails
    assert "pypdf" in pdf_text.read_pdf(b"%PDF")["error"]


def test_very_long_documents_are_cut_but_counted(monkeypatch):
    monkeypatch.setattr(pdf_text, "MAX_CHARS", 10)
    use_pypdf(monkeypatch, ["12345678", "abcdefgh", "more"])
    result = pdf_text.read_pdf(b"%PDF")
    assert result["pages"] == ["12345678", "ab", ""]
    assert result["truncated"] is True
    monkeypatch.setattr(pdf_text, "MAX_PAGES", 2)
    monkeypatch.setattr(pdf_text, "MAX_CHARS", 1000)
    result = pdf_text.read_pdf(b"%PDF")
    assert result["pages"] == ["12345678", "abcdefgh", ""]
    assert result["truncated"] is True


@pytest.mark.parametrize("data", [b"", b"not a pdf"])
def test_as_a_program_it_prints_one_json_object(data):
    done = subprocess.run([sys.executable, "-B", str(SCRIPT)], input=data, capture_output=True, timeout=60, check=False)
    assert done.returncode == 0
    assert "error" in json.loads(done.stdout)
