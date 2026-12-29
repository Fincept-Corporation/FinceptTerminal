"""
Core Agent Streaming - the live output of an agent or team run.

Emits, through a callback, what the terminal shows while a run is going on: the
answer as it is written (token), what the run is doing (thinking), each tool call
(tool, tool_result), and the end (done or error). main.py prints them as one line
each; the generators also yield tokens, warnings and errors for the final result.
"""

from typing import Any, Callable, Dict, Generator, List, Optional, Tuple
import logging

from finagent_core.stream_text import ThinkFilter, chunk_text, pieces, strip_emoji, tool_finished, tool_started

logger = logging.getLogger(__name__)

Chunk = Dict[str, Any]

# Providers known to stream. An address of the user's own may not: a run that fails
# there before it did anything is repeated without streaming.
_KNOWN_TO_STREAM = {"openai", "anthropic", "groq", "together", "fireworks", "ollama",
                    "fincept", "google", "deepseek", "openrouter"}


class StreamingCoreAgent:
    """Streaming version of CoreAgent."""

    def __init__(
        self,
        api_keys: Optional[Dict[str, str]] = None,
        user_id: Optional[str] = None,
        stream_callback: Optional[Callable[[str, str, Optional[Dict]], None]] = None
    ):
        self.api_keys = api_keys or {}
        self.user_id = user_id
        self.stream_callback = stream_callback or (lambda chunk_type, content, metadata=None: None)

    def emit(self, chunk_type: str, content: str, metadata: Optional[Dict] = None):
        """Emit a stream chunk"""
        self.stream_callback(chunk_type, content, metadata)

    def _token(self, text: str) -> Chunk:
        self.emit("token", text)
        return {"type": "token", "content": text}

    def _error(self, text: str) -> Chunk:
        self.emit("error", text)
        return {"type": "error", "content": text}

    def _done(self, text: str) -> Chunk:
        self.emit("done", text)
        return {"type": "done", "content": text}

    def _warnings(self, notes: List[str]) -> Generator[Chunk, None, None]:
        """Requested features that are not in effect (a tool whose package is
        missing, ...): said in the stream and passed on for the final result."""
        for note in notes:
            self.emit("thinking", f"Note: {note}")
            yield {"type": "warning", "content": note}

    def _show_tool(self, event: Any, kind: str, who: str = "") -> None:
        """Status line for a tool event; `kind` is the event's name."""
        tool = getattr(event, "tool", None)
        prefix = f"{who}: " if who else ""
        if kind == "ToolCallStarted":
            self.emit("tool", prefix + tool_started(tool))
        else:
            self.emit("tool_result", prefix + tool_finished(tool))

    # ── One agent ─────────────────────────────────────────────────────────────

    def run_streaming(
        self,
        query: str,
        config: Dict[str, Any],
        session_id: Optional[str] = None
    ) -> Generator[Chunk, None, None]:
        """Execute agent with streaming output."""
        from finagent_core.core_agent import CoreAgent

        self.emit("thinking", "Analyzing your request...")
        core = CoreAgent(api_keys=self.api_keys, user_id=self.user_id)
        yield from self._stream_native(core, query, config, session_id)

    def _stream_native(
        self,
        core,
        query: str,
        config: Dict[str, Any],
        session_id: Optional[str]
    ) -> Generator[Chunk, None, None]:
        """Stream the run of the persona `config` describes. It is the persona a run
        without streaming uses: an agent of its own here kept every persona's
        memories in one shared store, readable by all of them."""
        started = False  # text shown or a tool called: the run cannot be repeated unseen
        try:
            runtime = core.runtime_for(config, session_id)
            yield from self._warnings(core.last_warnings)
            self.emit("thinking", "Generating response...")

            think, shown, error = ThinkFilter(), "", None
            for event in runtime.run(query, session_id=session_id, stream=True, stream_events=True):
                kind = getattr(event, "event", None)
                if kind == "RunError":
                    # A failed run (bad/missing API key, provider error): its content is
                    # the error text, never part of the answer.
                    error = str(getattr(event, "content", None) or "Agent run failed")
                    break
                if kind in ("ToolCallStarted", "ToolCallCompleted", "ToolCallError"):
                    started = True
                    self._show_tool(event, kind)
                    continue
                if kind not in (None, "RunContent"):
                    continue  # the other events repeat the answer or describe the run
                visible = strip_emoji(think.feed(chunk_text(event)))
                if visible:
                    started = True
                    shown += visible
                    yield self._token(visible)
        except Exception as e:
            error = str(e) or type(e).__name__

        if error is None:
            rest = strip_emoji(think.flush())
            if rest:
                shown += rest
                yield self._token(rest)
            yield self._done(shown.strip())
            return

        from finagent_core.run_errors import NO_MODEL_MESSAGE, explain_llm_error
        error = explain_llm_error(error)
        provider = str((config.get("model") or {}).get("provider") or "").lower()
        if started or provider in _KNOWN_TO_STREAM or error.startswith(NO_MODEL_MESSAGE):
            yield self._error(error)
            return
        logger.warning("Streaming run failed, running without streaming provider=%s", provider)
        yield from self._stream_simulated(core, query, config, session_id)

    def _stream_simulated(
        self,
        core,
        query: str,
        config: Dict[str, Any],
        session_id: Optional[str]
    ) -> Generator[Chunk, None, None]:
        """The whole answer at once, for an address that does not stream."""
        from finagent_core.run_errors import run_error_text
        try:
            self.emit("thinking", "Processing (non-streaming provider)...")
            response = core.run(query, config, session_id)
            run_err = run_error_text(response)
            if run_err:
                yield self._error(run_err)
                return
            think = ThinkFilter()
            content = strip_emoji(think.feed(core.get_response_content(response)) + think.flush()).strip()
            for piece in pieces(content):
                yield self._token(piece)
            yield self._done(content)
        except Exception as e:
            yield self._error(str(e))

    # ── A team ────────────────────────────────────────────────────────────────

    def run_team_streaming(
        self,
        query: str,
        team_config: Dict[str, Any],
        session_id: Optional[str] = None
    ) -> Generator[Chunk, None, None]:
        """Run a team and show who is working on what. Members' answers are part of
        the text only when the team asks for them ("Show member responses")."""
        from finagent_core.core_agent import CoreAgent
        from finagent_core.run_errors import explain_llm_error, run_error_text

        show_members = bool(team_config.get("show_members_responses", False))
        try:
            core = CoreAgent(api_keys=self.api_keys, user_id=self.user_id)
            team = core.build_team(team_config)
            yield from self._warnings(core.last_warnings)
            members = [m["agent"] for m in team.get_agents()]
            self.emit("thinking", f"Team of {len(members)}: the leader is reading the request...")

            response, streamed, think = None, "", ThinkFilter()
            speaker: Optional[Tuple[str, bool]] = None
            for event in team.stream(query, session_id=session_id, stream_events=True, yield_run_output=True):
                kind = getattr(event, "event", None)
                if kind is None:
                    response = event  # the finished run
                    continue
                of_leader = kind.startswith("Team")
                kind = kind.removeprefix("Team")
                who = "" if of_leader else (getattr(event, "agent_name", None) or "A member")
                if kind == "RunError":
                    text = str(getattr(event, "content", None) or "Team run failed")
                    if of_leader:
                        yield self._error(explain_llm_error(text))
                        return
                    self.emit("thinking", f"{who} failed: {explain_llm_error(text)}")
                elif kind == "ToolCallStarted" and self._delegation(event, members):
                    self.emit("thinking", self._delegation(event, members))
                elif kind in ("ToolCallStarted", "ToolCallCompleted", "ToolCallError"):
                    if not self._delegation(event, members):
                        self._show_tool(event, kind, who)
                elif kind == "RunCompleted" and not of_leader:
                    self.emit("thinking", f"{who} finished")
                elif kind == "RunContent" and (of_leader or show_members):
                    if speaker != (who, of_leader):
                        think = ThinkFilter()
                    text = strip_emoji(think.feed(chunk_text(event)))
                    if not text:
                        continue
                    if speaker != (who, of_leader) and show_members:
                        text = ("\n\n---\n\n" if streamed else "") + f"### {who or 'Summary'}\n" + text
                    speaker = (who, of_leader)
                    streamed += text
                    yield self._token(text)

            run_err = run_error_text(response)
            if run_err:
                yield self._error(run_err)
                return
            answer = core.get_response_content(response, show_members) if response is not None else streamed
            if not streamed.strip():
                for piece in pieces(answer):
                    yield self._token(piece)
            yield self._done(answer)
        except Exception as e:
            yield self._error(explain_llm_error(str(e) or type(e).__name__))

    @staticmethod
    def _delegation(event: Any, members: List[Any]) -> str:
        """"Alpha is working on: ..." when the leader's tool call hands work to a
        member, "" for any other tool."""
        tool = getattr(event, "tool", None)
        name = getattr(tool, "tool_name", None) or ""
        if not name.startswith("delegate_task_to_member"):
            return ""
        arguments = getattr(tool, "tool_args", None) or {}
        member_id = arguments.get("member_id")
        who = "Every member"
        if member_id:
            from agno.utils.team import get_member_id
            who = next((m.name for m in members if m.name and get_member_id(m) == member_id), member_id)
        task = " ".join(str(arguments.get("task") or "").split())
        return f"{who} is working on: {task[:120]}" if task else f"{who} is working"
