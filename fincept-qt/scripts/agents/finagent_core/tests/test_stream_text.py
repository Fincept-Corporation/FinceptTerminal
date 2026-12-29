"""The text of a streamed run reaches the terminal unchanged (stream_text.py).

The reader is C++ (src/services/agents/AgentStreamText.h); tests/tst_agent_stream_text.cpp
reads the same stream_text_cases.json, so writer and reader cannot drift apart.
"""

import json
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

import pytest

from finagent_core import main as entry
from finagent_core.core_agent_stream import StreamingCoreAgent
from finagent_core.stream_text import ThinkFilter, chunk_text, escape_chunk, pieces, strip_emoji

CASES = json.loads((Path(__file__).parent / "stream_text_cases.json").read_text(encoding="utf-8"))


def _decode(wire: str) -> str:
    """The reader's rule, one pass from left to right."""
    out, i = [], 0
    while i < len(wire):
        if wire[i] == "\\" and wire[i + 1:i + 2] in ("\\", "n"):
            out.append("\n" if wire[i + 1] == "n" else "\\")
            i += 2
        else:
            out.append(wire[i])
            i += 1
    return "".join(out)


def _lines(out: str, kind: str) -> str:
    """The text of all `kind` lines of a run's stdout, as the terminal puts it together."""
    prefix = f"{kind}: "
    return "".join(_decode(line[len(prefix):]) for line in out.split("\n") if line.startswith(prefix))


# ── the line protocol ────────────────────────────────────────────────────────

@pytest.mark.parametrize("case", CASES, ids=[c["name"] for c in CASES])
def test_every_text_survives_the_trip(case, capsys):
    assert escape_chunk(case["text"]) == case["wire"]
    entry.stream_print("token", case["text"])
    out = capsys.readouterr().out
    assert out == f"TOKEN: {case['wire']}\n"  # one chunk, one line
    assert _decode(case["wire"]) == case["text"]


def test_other_line_ends_become_one_newline():
    assert escape_chunk("a\r\nb\rc") == "a\\nb\\nc"


# ── emoji go, writing stays ──────────────────────────────────────────────────

def test_emoji_are_removed_and_writing_is_not():
    assert strip_emoji("\U0001F680 Growth \u2728strong\U0001F1FA\U0001F1F8 ") == " Growth strong "
    assert strip_emoji("\u26A0\uFE0F Risk") == "\u26A0 Risk"
    for text in ("苹果公司 28 倍", "삼성전자", "トヨタ（7203）", "العربية ﷼", "┌─┐│└┘", "▲▼●■", "≤≥≈∑", "①②", "𝛽 = 1.2"):
        assert strip_emoji(text) == text


def test_yes_no_and_rating_marks_keep_their_meaning():
    assert strip_emoji("| Covenant met | \u2705 | \u274C |") == "| Covenant met | \u2713 | \u2717 |"
    assert strip_emoji("\u2B50\u2B50\u2B50") == "\u2605\u2605\u2605"


# ── <think> blocks, wherever the pieces are cut ──────────────────────────────

@pytest.mark.parametrize("text, answer", [
    ("The answer is 42.", "The answer is 42."),
    ("<think>hm\n1 < 2</think>The answer is 42.", "The answer is 42."),
    ("A<think>x</think>B<think>y</think>C", "ABC"),
    ("a < b and <th> stays", "a < b and <th> stays"),
    ("ends like a tag <thin", "ends like a tag <thin"),
    ("<think>cut off before the end", ""),
])
def test_think_blocks_are_dropped_at_every_cut(text, answer):
    for size in range(1, len(text) + 1):
        think = ThinkFilter()
        shown = "".join(think.feed(p) for p in pieces(text, size)) + think.flush()
        assert shown == answer, size


def test_pieces_join_back_to_the_same_text():
    text = "| a | b |\n|---|---|\n\n    code  \\n\n"
    assert "".join(pieces(text, 7)) == text
    assert list(pieces("")) == []


# ── a stream item without text is not an error ───────────────────────────────

def test_chunk_text():
    assert chunk_text(SimpleNamespace(content="x")) == "x"
    assert chunk_text(SimpleNamespace(content=None, reasoning_content="hm")) == ""
    assert chunk_text(SimpleNamespace(reason="cancelled")) == ""  # an event, not its repr
    assert chunk_text({"content": "x"}) == "x"
    assert chunk_text({"tool": "x"}) == ""
    assert chunk_text("x") == "x"


class _Core:
    """Stands in for CoreAgent: its agent streams the given items."""

    last_warnings = []

    def __init__(self, items):
        self._items = items

    def runtime_for(self, _config, _session_id=None):
        return SimpleNamespace(run=lambda _query, **_kw: iter(self._items))


def _stream(items):
    seen = []
    agent = StreamingCoreAgent(stream_callback=lambda kind, text, _meta=None: seen.append((kind, text)))
    chunks = list(agent._stream_native(_Core(items), "q", {}, None))
    return seen, chunks


def test_a_model_that_thinks_first_still_answers():
    # What agno yields for a Claude model that hides its thinking: a signature, then text.
    seen, chunks = _stream([
        SimpleNamespace(event="RunContent", content=None, model_provider_data={"signature": "s"}),
        SimpleNamespace(event="RunContent", content=None, reasoning_content="Let me see"),
        SimpleNamespace(event="RunContent", content="P/E is "),
        SimpleNamespace(event="RunContent", content="28."),
        SimpleNamespace(event="RunContent", content="", citations=[]),
    ])
    assert [c for c in chunks if c["type"] == "error"] == []
    assert [text for kind, text in seen if kind == "token"] == ["P/E is ", "28."]
    assert seen[-1] == ("done", "P/E is 28.")


def test_a_failed_run_is_still_an_error():
    seen, chunks = _stream([SimpleNamespace(event="RunError", content="invalid api key")])
    assert chunks[-1]["type"] == "error" and "invalid api key" in chunks[-1]["content"]
    assert not [kind for kind, _ in seen if kind == "done"]


# ── the whole run, as the terminal reads it ──────────────────────────────────

ANSWER = "## Risk\n\n| Item | OK |\n|---|---|\n| $\\nu$ | ✓ |\n\n```\nC:\\new\\table\n```\n삼성전자 "


def test_streamed_run_prints_the_answer_unchanged(capsys):
    def fake_stream(self, query, config, session_id=None):
        for piece in pieces(ANSWER, 5):
            self.emit("token", piece)
            yield {"type": "token", "content": piece}

    with patch.object(StreamingCoreAgent, "run_streaming", fake_stream):
        result = entry.dispatch_action_streaming("run", {}, {"query": "q"}, {})
    out = capsys.readouterr().out
    assert result == {"success": True, "response": ANSWER}
    assert _lines(out, "TOKEN") == ANSWER
    assert _lines(out, "DONE") == ANSWER


def test_a_run_without_an_answer_does_not_invent_one(capsys):
    def fake_stream(self, query, config, session_id=None):
        yield {"type": "done", "content": ""}

    with patch.object(StreamingCoreAgent, "run_streaming", fake_stream):
        result = entry.dispatch_action_streaming("run", {}, {"query": "q"}, {})
    assert result["response"] == ""
    assert _lines(capsys.readouterr().out, "DONE") == ""


def test_streamed_team_keeps_the_layout_of_its_answer(capsys):
    # What agno yields for a team: the leader's text, then the finished run.
    events = [SimpleNamespace(event="TeamRunContent", content=piece) for piece in pieces(ANSWER, 5)]
    events.append(SimpleNamespace(content=ANSWER, status=None))
    team = SimpleNamespace(get_agents=lambda: [], stream=lambda *_a, **_kw: iter(events))

    with patch("finagent_core.core_agent.CoreAgent.build_team", return_value=team):
        result = entry.dispatch_action_streaming("run_team", {}, {"query": "q", "team_config": {"members": []}}, {})
    out = capsys.readouterr().out
    assert result["success"] is True and result["response"] == ANSWER
    assert _lines(out, "TOKEN") == ANSWER  # line breaks and table included
    assert _lines(out, "DONE") == ANSWER
