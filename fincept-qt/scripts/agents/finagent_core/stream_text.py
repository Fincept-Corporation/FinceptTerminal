"""
The text of a streamed agent run on its way to the terminal.

The terminal reads this process's stdout line by line, so one chunk is one line
("TOKEN: <text>"): a backslash in the text is written as two, a newline as
backslash-n. src/services/agents/AgentStreamText.h is the reader; both sides are
tested against tests/stream_text_cases.json.
"""

import json
import re
import sys
from contextlib import contextmanager
from typing import Any, Iterator, Optional, TextIO

# Emoji, and nothing else: these ranges are deleted from the answer, so they must
# not touch writing (CJK and Korean text, table borders, arrows and check marks
# all sit between the emoji blocks).
_EMOJI_RE = re.compile(
    "["
    "\U0001F000-\U0001FAFF"  # game tiles, enclosed letters, flags, pictographs
    "\u25FD\u25FE\u2614\u2615\u2648-\u2653\u267F\u2693\u26A1\u26AA\u26AB\u26BD\u26BE"
    "\u26C4\u26C5\u26CE\u26D4\u26EA\u26F2\u26F3\u26F5\u26FA\u26FD\u270A\u270B\u2728"
    "\u2753-\u2755\u2757\u2795-\u2797\u27B0\u27BF\u2B1B\u2B1C\u2B55"
    "\uFE0F"  # "show the symbol before me as a picture"
    "]+"
)

# These carry the content of a table cell (yes / no, a rating), so they become
# their plain symbol instead of an empty cell.
_EMOJI_AS_TEXT = str.maketrans({"\u2705": "\u2713", "\u274C": "\u2717", "\u274E": "\u2717", "\u2B50": "\u2605"})


_host: Optional[TextIO] = None


@contextmanager
def host_output(stream: TextIO) -> Iterator[None]:
    """While active, print_to_host() writes to `stream`, whatever sys.stdout is."""
    global _host
    before, _host = _host, stream
    try:
        yield
    finally:
        _host = before


def print_to_host(line: str) -> None:
    """One line for the terminal, at once."""
    print(line, file=_host or sys.stdout, flush=True)


def strip_emoji(text: str) -> str:
    return _EMOJI_RE.sub("", text.translate(_EMOJI_AS_TEXT))


def escape_chunk(text: str) -> str:
    """`text` as part of one stdout line. The backslash goes first: written
    unescaped, the "\\n" of a path or of a LaTeX command (C:\\new, \\nu) would come
    back as a line break."""
    text = text.replace("\r\n", "\n").replace("\r", "\n")
    return text.replace("\\", "\\\\").replace("\n", "\\n")


def chunk_text(chunk: Any) -> str:
    """The answer text one stream item carries; "" when it carries none.

    A model that thinks first streams items without text (its reasoning, a
    signature, citations): `content` is None there.
    """
    if isinstance(chunk, str):
        return chunk
    content = chunk.get("content") if isinstance(chunk, dict) else getattr(chunk, "content", None)
    return "" if content is None else str(content)


def _clip(text: Any, limit: int) -> str:
    one_line = " ".join(str(text).split())
    return one_line if len(one_line) <= limit else one_line[:limit - 1] + "\u2026"


def tool_started(tool: Any) -> str:
    """One status line for a tool call that begins: "ui_read(ref=t1)"."""
    arguments = getattr(tool, "tool_args", None) or {}
    shown = ", ".join(f"{k}={_clip(v, 40)}" for k, v in arguments.items() if v not in (None, "", [], {}))
    return f"{getattr(tool, 'tool_name', None) or 'tool'}({_clip(shown, 120)})"


def _tool_error(tool: Any) -> Optional[str]:
    """Why a finished tool call failed, else None. The terminal's tools answer
    {"error": ...} instead of raising, so that the model can react to it."""
    result = getattr(tool, "result", None)
    if getattr(tool, "tool_call_error", None):
        return str(result or "error")
    if isinstance(result, str) and result.startswith('{"error"'):
        try:
            return str(json.loads(result)["error"])
        except (ValueError, KeyError, TypeError):
            return None
    return None


def tool_finished(tool: Any) -> str:
    """One status line for a finished tool call: "ui_read done (0.4 s)"."""
    name = getattr(tool, "tool_name", None) or "tool"
    error = _tool_error(tool)
    if error:
        return f"{name} failed: {_clip(error, 120)}"
    seconds = getattr(getattr(tool, "metrics", None), "duration", None)
    return f"{name} done ({seconds:.1f} s)" if isinstance(seconds, (int, float)) else f"{name} done"


def pieces(text: str, size: int = 80):
    """`text` in chunks that join back to exactly the same text."""
    for i in range(0, len(text), size):
        yield text[i:i + size]


class ThinkFilter:
    """Drops <think>...</think> from text that arrives in pieces.

    A piece can end in the middle of a tag, so what may be the beginning of one is
    held back until the next piece settles it.
    """

    OPEN = "<think>"
    CLOSE = "</think>"

    def __init__(self) -> None:
        self._held = ""
        self._thinking = False

    def feed(self, text: str) -> str:
        """The part of the answer that can be shown now."""
        self._held += text
        shown = []
        while True:
            tag = self.CLOSE if self._thinking else self.OPEN
            at = self._held.find(tag)
            if at < 0:
                keep = next((n for n in range(len(tag) - 1, 0, -1) if self._held.endswith(tag[:n])), 0)
                cut = len(self._held) - keep
                if not self._thinking:
                    shown.append(self._held[:cut])
                self._held = self._held[cut:]
                return "".join(shown)
            if not self._thinking:
                shown.append(self._held[:at])
            self._held = self._held[at + len(tag):]
            self._thinking = not self._thinking

    def flush(self) -> str:
        """The rest, once the stream has ended: it only looked like a tag."""
        rest, self._held = self._held, ""
        return "" if self._thinking else rest
