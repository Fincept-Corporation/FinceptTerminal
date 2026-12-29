"""
Whole runs as the terminal starts them (main.py actions), against an
OpenAI-compatible server and a terminal bridge that both live in this process.
The agno runtime, its HTTP client and the tool calls are the real ones; only the
model's answers are scripted. No network, no LLM.
"""
import json
import subprocess
import sys
import textwrap
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

import pytest

pytest.importorskip("agno")
pytest.importorskip("openai")

from finagent_core.main import __file__ as main_file
from finagent_core.main import dispatch_action, dispatch_action_streaming
from finagent_core.run_context import earlier_results, with_terminal_access

UI_READ = {"name": "ui_read", "description": "Read a table on a terminal screen", "serverId": "fincept-terminal",
           "inputSchema": {"type": "object", "properties": {"ref": {"type": "string"}}}, "timeoutMs": 5000}


@pytest.fixture(autouse=True)
def _isolated_data(monkeypatch, tmp_path):
    monkeypatch.setenv("FINAGENT_DATA_DIR", str(tmp_path / "finagent"))
    monkeypatch.setenv("FINCEPT_AGENT_DATA_DIR", str(tmp_path / "agents"))


class _Server:
    """Answers every POST with reply(body, headers) -> (bytes, content type)."""

    def __init__(self, reply):
        self.requests = []
        outer = self

        class Handler(BaseHTTPRequestHandler):
            def log_message(self, *_args):
                pass

            def do_POST(self):
                body = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
                outer.requests.append((body, dict(self.headers)))
                status, data, content_type = reply(body)
                self.send_response(status)
                self.send_header("Content-Type", content_type)
                self.send_header("Content-Length", str(len(data)))
                self.end_headers()
                self.wfile.write(data)

        self._http = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self.url = f"http://127.0.0.1:{self._http.server_port}"
        threading.Thread(target=self._http.serve_forever, args=(0.02,), daemon=True).start()

    def close(self):
        self._http.shutdown()
        self._http.server_close()


def _completion(answer, body):
    """answer: text, (tool name, arguments), or an int for an HTTP error."""
    if isinstance(answer, int):
        return answer, json.dumps({"error": {"message": "refused"}}).encode(), "application/json"
    message, finish = {"role": "assistant", "content": answer}, "stop"
    if isinstance(answer, tuple):
        call = {"index": 0, "id": "call_1", "type": "function",
                "function": {"name": answer[0], "arguments": json.dumps(answer[1])}}
        message, finish = {"role": "assistant", "content": None, "tool_calls": [call]}, "tool_calls"
    base = {"id": "x", "created": 1, "model": body["model"]}
    if not body.get("stream"):
        choice = {"index": 0, "message": message, "finish_reason": finish}
        return 200, json.dumps({**base, "object": "chat.completion", "choices": [choice]}).encode(), "application/json"
    events = [{"index": 0, "delta": message, "finish_reason": None}, {"index": 0, "delta": {}, "finish_reason": finish}]
    lines = [json.dumps({**base, "object": "chat.completion.chunk", "choices": [e]}) for e in events]
    return 200, "".join(f"data: {line}\n\n" for line in [*lines, "[DONE]"]).encode(), "text/event-stream"


def _tools(body):
    return [t["function"]["name"] for t in body.get("tools", [])]


def _tool_result(body):
    return next((m["content"] for m in reversed(body["messages"]) if m["role"] == "tool"), None)


def _text(body):
    return json.dumps(body["messages"])


class World:
    """The fake model and bridge of one test, and the config AgentService would send."""

    def __init__(self):
        self.answer = lambda body: "ok"
        self.model = _Server(lambda body: _completion(self.answer(body), body))
        self.bridge = _Server(lambda body: (200, json.dumps({"success": True, "data": "AAPL 100.5"}).encode(),
                                            "application/json"))

    @property
    def asked(self):
        return [body for body, _headers in self.model.requests]

    def llm(self, provider="openai"):
        return {"provider": provider, "model_id": "gpt-4o", "api_key": "profile-key", "base_url": self.model.url + "/v1"}

    def terminal(self, token="run-token"):
        return {"terminal_mcp_endpoint": self.bridge.url, "terminal_mcp_token": token, "terminal_tools": [UI_READ]}

    def config(self, **extra):
        return {"model": self.llm(), **self.terminal(), **extra}


@pytest.fixture
def world():
    w = World()
    yield w
    w.model.close()
    w.bridge.close()


def _read_the_screen(body):
    """Model that calls ui_read when it has it, then answers from the result."""
    if "ui_read" in _tools(body) and _tool_result(body) is None:
        return "ui_read", {"ref": "t1"}
    return f"Price: {_tool_result(body)}"


# ── planner ──────────────────────────────────────────────────────────────────

def _step(step_id, query, *dependencies, step_type="agent", **config):
    return {"id": step_id, "name": f"Step {step_id}", "step_type": step_type, "dependencies": list(dependencies),
            "config": {"query": query, **config}}


def _execute(world, *steps):
    return dispatch_action("execute_plan", {}, {"plan": {"id": "p", "name": "P", "steps": list(steps)}}, world.config())


def test_a_plan_step_gets_the_results_it_depends_on(world):
    world.answer = lambda body: "PRICE 4242" if "Fetch the price" in _text(body) else (
        "NEWS 77" if "Fetch the news" in _text(body) else "done")
    out = _execute(world, _step("a", "Fetch the price"), _step("b", "Fetch the news"), _step("c", "Analyze", "a"))
    assert out["status"] == "completed"
    assert "PRICE 4242" in _text(world.asked[-1])
    assert "NEWS 77" not in _text(world.asked[-1])  # not one of its dependencies


def test_results_reach_a_step_behind_a_checkpoint_once(world):
    world.answer = lambda body: "PRICE 4242" if "Fetch" in _text(body) else "done"
    _execute(world, _step("a", "Fetch"), _step("save", "", "a", step_type="checkpoint"),
             _step("b", "Analyze", "save"), _step("c", "Use {a_result}", "a"))
    behind_checkpoint, placeholder = [_text(b) for b in world.asked[1:]]
    assert behind_checkpoint.count("PRICE 4242") == 1
    assert placeholder.count("PRICE 4242") == 1  # its placeholder is filled; not repeated below


def test_plan_steps_can_use_the_terminal(world):
    world.answer = _read_the_screen
    # A token that was saved with the plan must not be used instead of this run's.
    stale = {"terminal_mcp_token": "stale", "terminal_mcp_endpoint": "http://127.0.0.1:9"}
    out = _execute(world, _step("a", "Price?", agent_config=stale))
    assert out["steps"][0]["result"] == "Price: AAPL 100.5"
    assert [headers["X-Mcp-Token"] for _body, headers in world.bridge.requests] == ["run-token"]


def test_a_tool_step_calls_the_tool(world):
    step = _step("a", "", step_type="tool", tool_name="calculator", tool_args={"function": "add", "a": 1, "b": 2})
    assert json.loads(_execute(world, step)["steps"][0]["result"])["result"] == 3
    unnamed = _step("a", "", step_type="tool", tool_name="calculator", tool_args={"a": 1})
    failed = _execute(world, unnamed)
    assert failed["status"] == "failed" and "needs 'function'" in failed["steps"][0]["error"]


# ── teams ────────────────────────────────────────────────────────────────────

def _team(world, *names, **options):
    members = [{"name": n, "instructions": f"I am {n}", "model": world.llm(), **world.terminal(f"token-{n}")}
               for n in names]
    return {"members": members, "model": world.llm(), "mode": "coordinate", **options}


def _delegate_to(member_id):
    def answer(body):
        hand_over = next((n for n in _tools(body) if n.startswith("delegate")), None)
        if hand_over and _tool_result(body) is None:
            return hand_over, {"member_id": member_id, "task": "find the price"}
        return "Summary: 100.5" if hand_over else _read_the_screen(body)
    return answer


def _run_team(world, capsys, team):
    out = dispatch_action_streaming("run_team", {}, {"query": "price?", "team_config": team}, {})
    return out, capsys.readouterr().out.splitlines()


def test_every_team_member_is_its_own_agent_with_its_own_tools(world, capsys):
    world.answer = _delegate_to("beta")
    out, lines = _run_team(world, capsys, _team(world, "Alpha", "Beta"))
    leader, member = world.asked[0], world.asked[1]
    assert 'name="Alpha"' in leader["messages"][0]["content"] and 'name="Beta"' in leader["messages"][0]["content"]
    assert "I am Beta" in member["messages"][0]["content"]
    assert [headers["X-Mcp-Token"] for _body, headers in world.bridge.requests] == ["token-Beta"]
    assert out == {"success": True, "response": "Summary: 100.5"}
    # What the terminal shows on the way there.
    assert "THINKING: Beta is working on: find the price" in lines
    assert "TOOL: Beta: ui_read(ref=t1)" in lines
    assert "THINKING: Beta finished" in lines
    assert not [line for line in lines if line.startswith("TOKEN") and "AAPL" in line]


def test_team_shows_member_answers_when_asked_to(world, capsys):
    world.answer = _delegate_to("beta")
    out, lines = _run_team(world, capsys, _team(world, "Alpha", "Beta", show_members_responses=True))
    assert out["response"] == "### Beta\nPrice: AAPL 100.5\n\n---\n\n### Summary\nSummary: 100.5"
    streamed = "".join(line.removeprefix("TOKEN: ") for line in lines if line.startswith("TOKEN"))
    assert streamed.replace("\\n", "\n") == out["response"]


@pytest.mark.parametrize("show_members", [False, True])
def test_route_mode_returns_the_members_answer(world, capsys, show_members):
    world.answer = _delegate_to("alpha")
    out, _lines = _run_team(world, capsys, _team(world, "Alpha", "Beta", mode="route",
                                                 show_members_responses=show_members))
    assert out["success"] is True and out["response"].count("Price: AAPL 100.5") == 1
    assert "Summary" not in out["response"]
    assert len(world.asked) == 3  # leader, member, member: the leader does not rewrite the answer


def test_a_team_without_a_working_model_fails(world, capsys):
    world.answer = lambda body: 401
    out, lines = _run_team(world, capsys, _team(world, "Alpha"))
    assert out["success"] is False and out["error"]
    assert [line for line in lines if line.startswith("ERROR:")] and not [ln for ln in lines if ln.startswith("DONE")]


# ── chat ─────────────────────────────────────────────────────────────────────

def _chat(world, capsys, query="price?", **config):
    out = dispatch_action_streaming("run", {}, {"query": query, "user_id": "u"}, world.config(**config))
    return out, capsys.readouterr().out.splitlines()


def test_chat_shows_the_tool_calls(world, capsys):
    world.answer = _read_the_screen
    out, lines = _chat(world, capsys)
    assert out == {"success": True, "response": "Price: AAPL 100.5"}
    assert "TOOL: ui_read(ref=t1)" in lines
    assert [line for line in lines if line.startswith("TOOL_RESULT: ui_read done")]
    # The tool's own event text must not end up in the answer.
    assert [line for line in lines if line.startswith("TOKEN")] == ["TOKEN: Price: AAPL 100.5"]


def test_streamed_chat_keeps_each_agents_memories_apart(world, capsys):
    pytest.importorskip("sqlalchemy")

    def answer(body):
        if "remember" in str(body["messages"][-1]["content"]) and "update_user_memory" in _tools(body):
            return "update_user_memory", {"task": "add: likes gold"}
        if "add_memory" in _tools(body) and _tool_result(body) is None:
            return "add_memory", {"memory": "likes gold", "topics": ["x"]}
        return "ok"
    world.answer = answer
    _chat(world, capsys, "please remember I like gold", agent_id="a", memory=True)
    first = len(world.asked)
    _chat(world, capsys, "hello", agent_id="b", memory=True)
    second = len(world.asked)
    dispatch_action("run", {}, {"query": "hello", "user_id": "u"}, world.config(agent_id="a", memory=True))
    assert "likes gold" not in json.dumps(world.asked[first:second])
    assert "likes gold" in json.dumps(world.asked[second:])  # and a run without streaming has them too


def test_an_address_that_does_not_stream_still_answers(world, capsys):
    world.answer = lambda body: 422 if body.get("stream") else "whole answer"
    own = {"model": world.llm(provider="my-server")}
    out, lines = _chat(world, capsys, **own)
    assert out == {"success": True, "response": "whole answer"}
    assert not [line for line in lines if line.startswith("ERROR:")]
    out, _lines = _chat(world, capsys)  # a provider that streams: the error is the error
    assert out["success"] is False


def test_only_the_run_itself_is_on_stdout(world):
    """The terminal parses every stdout line; agno logs its errors there."""
    world.answer = lambda body: 401
    payload = {"action": "run", "params": {"query": "hi"}, "config": world.config()}
    done = subprocess.run([sys.executable, main_file, "--stdin", "--stream"], input=json.dumps(payload),
                          capture_output=True, text=True, encoding="utf-8", timeout=60)
    lines = [line for line in done.stdout.splitlines() if line]
    assert json.loads(lines[-1])["success"] is False
    assert [line for line in lines[:-1] if not line.startswith(("THINKING: ", "ERROR: "))] == []
    assert "Incorrect" in done.stderr or "refused" in done.stderr  # the log is kept, on stderr


def test_a_follow_up_question_comes_with_the_conversation(world, capsys):
    history = [{"role": "user", "content": "Price of AAPL?"}, {"role": "assistant", "content": "100.5"},
               {"role": "system", "content": "not a turn"}, "junk"]
    _chat(world, capsys, "And its debt?", history=history)
    turns = [(m["role"], m["content"]) for m in world.asked[0]["messages"][1:]]
    assert turns == [("user", "Price of AAPL?"), ("assistant", "100.5"), ("user", "And its debt?")]


def test_agents_know_the_date(world, capsys):
    from datetime import date
    _chat(world, capsys)
    assert date.today().isoformat() in world.asked[0]["messages"][0]["content"]


# ── routed queries and workflows ─────────────────────────────────────────────

def test_a_routed_query_can_use_the_terminal(world):
    world.answer = _read_the_screen
    out = dispatch_action("execute_query", {}, {"query": "analyze AAPL"}, world.config(tools=["calculator"]))
    assert out["success"] is True and out["response"] == "Price: AAPL 100.5"


def test_workflows_use_the_profiles_address_and_key(world):
    pytest.importorskip("fastapi")  # agno.workflow imports it
    out = dispatch_action("stock_analysis", {}, {"symbol": "AAPL"}, world.config())
    assert out["success"] is True
    assert {headers["Authorization"] for _body, headers in world.model.requests} == {"Bearer profile-key"}


def test_risk_workflow_follows_the_risk_that_was_named_first(world):
    pytest.importorskip("fastapi")
    world.answer = lambda body: ("Liquidity\nIt outweighs credit and market risk."
                                 if "Identify the primary risk" in _text(body) else "report")
    dispatch_action("risk_assessment", {}, {"portfolio_data": {"holding": "ZZTOP"}}, world.config())
    analysis = _text(world.asked[1])
    assert "Analyze liquidity risk" in analysis and "ZZTOP" in analysis


# ── MCP servers of an agent ──────────────────────────────────────────────────

def _mcp_server(tmp_path):
    folder = tmp_path / "with space"
    folder.mkdir()
    script = folder / "toy server.py"
    script.write_text(textwrap.dedent('''
        from mcp.server.fastmcp import FastMCP
        server = FastMCP("toy")

        @server.tool()
        def ping(x: str) -> str:
            """ping"""
            return "pong-" + x

        server.run()
    '''))
    return {"id": "toy-1", "name": "Toy", "command": sys.executable, "args": [str(script)], "transport": "stdio"}


def _ping(body):
    if "toy_1_ping" in _tools(body) and _tool_result(body) is None:
        return "toy_1_ping", {"x": "7"}
    return f"got {_tool_result(body)}"


def test_an_agent_can_use_its_mcp_server(world, tmp_path):
    pytest.importorskip("mcp")
    world.answer = _ping
    server = _mcp_server(tmp_path)
    out = dispatch_action("run", {}, {"query": "q"}, {"model": world.llm(), "mcp_servers": [server]})
    assert out == {"success": True, "response": "got pong-7"}
    # The terminal already offers this server's tools: it is not started a second time.
    on_bridge = {**world.terminal(), "terminal_tools": [{**UI_READ, "name": "ping", "serverId": "toy-1"}]}
    dispatch_action("run", {}, {"query": "q"}, {"model": world.llm(), "mcp_servers": [server], **on_bridge})
    assert "toy_1_ping" not in _tools(world.asked[-1]) and "ping" in _tools(world.asked[-1])


def test_an_mcp_server_that_does_not_start_is_reported(world):
    pytest.importorskip("mcp")
    server = {"id": "x", "name": "Broken", "command": "no-such-program-zz", "args": ["a"]}
    out = dispatch_action("run", {}, {"query": "q"}, {"model": world.llm(), "mcp_servers": [server]})
    assert out["success"] is True
    assert len(out["limitations"]) == 1 and out["limitations"][0].startswith("MCP server 'Broken' is unavailable: ")


def test_compression_shortens_old_tool_results(world):
    def answer(body):
        if "ui_read" not in _tools(body):
            return "SHORT"  # the request that compresses a result
        calls = [m for m in body["messages"] if m["role"] == "tool"]
        return ("ui_read", {"ref": str(len(calls))}) if len(calls) < 5 else "done"
    world.answer = answer
    out = dispatch_action("run", {}, {"query": "q"}, world.config(compression=True))
    assert out["success"] is True
    assert "SHORT" in _text(world.asked[-1])


# ── helpers ──────────────────────────────────────────────────────────────────

def test_a_swap_for_a_free_tool_is_no_limitation():
    from finagent_core.main import _add_warnings
    from finagent_core.registries import ToolsRegistry
    swap = ToolsRegistry.TOOL_FALLBACKS["tavily"][1]
    missing = "Tool 'x' is unavailable: not a known tool"
    assert _add_warnings({}, [swap]) == {"warnings": [swap]}
    assert _add_warnings({}, [swap, missing]) == {"warnings": [swap, missing], "limitations": [missing]}
    assert _add_warnings({}, None) == {}


def test_earlier_results_say_when_they_are_cut():
    text = earlier_results([("Long", "x" * 5000), ("Table", {"a": 1})], max_chars=2000)
    assert "**Long**\n" + "x" * 1000 + "\n... [truncated for length]" in text
    assert text.endswith('**Table**\n{"a": 1}')


def test_terminal_access_comes_only_from_the_run():
    config = {"tools": ["a"], "terminal_mcp_token": "saved", "terminal_tools": [1]}
    assert with_terminal_access(config, None) == {"tools": ["a"]}
    assert with_terminal_access(config, {"terminal_mcp_token": "live", "tools_dry_run": True}) == {
        "tools": ["a"], "terminal_mcp_token": "live", "tools_dry_run": True}
    assert config["terminal_mcp_token"] == "saved"
