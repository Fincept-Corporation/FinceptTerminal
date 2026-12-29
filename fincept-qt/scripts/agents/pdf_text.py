"""Text of a PDF, page by page, for a chat with a model that does not read PDF files itself.

The PDF comes on stdin and nothing is read from the disk. One JSON object goes to stdout:

    {"pages": ["text of page 1", ...], "encrypted": false, "truncated": false}
    {"error": "..."}                      the file could not be read, in words for the user

A scanned page has no text: it is an empty string, so the number of pages is always right.
"encrypted" is true for a file that opens without a password but is protected all the same.
"""

import io
import json
import re
import sys

MAX_PAGES = 2000
MAX_CHARS = 2_000_000


def tidy(text):
    """The text without trailing blanks and runs of empty lines, safe to write as JSON."""
    text = (text or "").replace("\x00", "")
    text = re.sub(r"[ \t\r\f\v]+\n", "\n", text)
    text = re.sub(r"\n{3,}", "\n\n", text).strip()
    return text.encode("utf-8", "replace").decode("utf-8")


def read_pdf(data):
    """The result object for the bytes of a PDF."""
    if not data:
        return {"error": "No file was given."}
    try:
        from pypdf import PdfReader
    except ImportError:
        return {"error": "The PDF reader (pypdf) is not installed. Set up Python again in Settings."}
    try:
        reader = PdfReader(io.BytesIO(data), strict=False)
        encrypted = bool(reader.is_encrypted)
        if encrypted and not reader.decrypt(""):
            return {
                "error": "The PDF is protected with a password. Save it without one and attach it again.",
                "needs_password": True,
            }
        count = len(reader.pages)
    except Exception as exc:  # pypdf raises many kinds of errors for damaged files
        return {"error": f"The PDF could not be read: {type(exc).__name__}: {str(exc)[:200]}"}

    pages = []
    room = MAX_CHARS
    for number in range(min(count, MAX_PAGES)):
        text = ""
        if room > 0:
            try:
                text = tidy(reader.pages[number].extract_text())[:room]
            except Exception as exc:  # one damaged page does not take the others with it
                print(f"page {number + 1}: {type(exc).__name__}: {exc}", file=sys.stderr)
        room -= len(text)
        pages.append(text)
    pages.extend([""] * (count - len(pages)))
    return {"pages": pages, "encrypted": encrypted, "truncated": count > MAX_PAGES or room <= 0}


def main():
    print(json.dumps(read_pdf(sys.stdin.buffer.read())))


if __name__ == "__main__":
    main()
