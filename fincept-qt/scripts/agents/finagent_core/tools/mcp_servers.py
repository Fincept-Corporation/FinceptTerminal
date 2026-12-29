"""
MCP servers chosen for an agent (CREATE tab > MCP SERVERS), as ordinary tools.

agno's MCP tools are coroutines and it refuses them in the synchronous runs this
module makes, so an agent with an MCP server failed on every query. Here each
server lives on one background event loop, and the agent gets plain functions
that wait for the answer.
"""

import asyncio
import atexit
import os
import shlex
import shutil
import threading
from concurrent.futures import Future
from typing import Any, Dict, List, Optional

_CONNECT_TIMEOUT_S = 30
# Same budget as the terminal's own bridge gives a tool of an external server.
_CALL_TIMEOUT_S = 120

_loop: Optional[asyncio.AbstractEventLoop] = None
_open_servers: List["_Server"] = []


def _background_loop() -> asyncio.AbstractEventLoop:
    global _loop
    if _loop is None:
        _loop = asyncio.new_event_loop()
        threading.Thread(target=_loop.run_forever, name="mcp-servers", daemon=True).start()
        atexit.register(_close_all)
    return _loop


def _toolkit(server: Dict[str, Any]) -> Any:
    from agno.tools.mcp import MCPTools

    options = {
        "tool_name_prefix": str(server.get("id") or "").replace("-", "_") or None,
        "timeout_seconds": _CALL_TIMEOUT_S,
    }
    transport = server.get("transport") or "stdio"
    if transport != "stdio":
        if not server.get("url"):
            raise ValueError("no URL is set")
        return MCPTools(url=server["url"], transport=transport, **options)

    from mcp import StdioServerParameters
    command, args = str(server.get("command") or "").strip(), server.get("args") or []
    if isinstance(args, str):
        args = args.split()
    if not command:
        raise ValueError("no command is set")
    if not args and not shutil.which(command):
        command, *args = shlex.split(command, posix=os.name != "nt")  # "npx -y some-server"
    # Program and arguments stay apart: joined into one line, a path with a space
    # ("C:\Program Files\...") is cut in two.
    params = StdioServerParameters(command=command, args=[str(a) for a in args], env=server.get("env") or None)
    return MCPTools(server_params=params, transport="stdio", **options)


class _Server:
    """One connection. It is opened and closed by the same task, as the MCP client requires."""

    def __init__(self, server: Dict[str, Any]):
        self._toolkit = _toolkit(server)
        self._stop = asyncio.Event()
        self._ready: Future = Future()
        self._task = asyncio.run_coroutine_threadsafe(self._serve(), _background_loop())

    async def _serve(self) -> None:
        try:
            async with self._toolkit:
                self._ready.set_result(None)
                await self._stop.wait()
        except BaseException as e:
            if not self._ready.done():
                self._ready.set_exception(RuntimeError(_reason(e)))

    def functions(self) -> List[Any]:
        try:
            self._ready.result(_CONNECT_TIMEOUT_S)
        except TimeoutError:
            self._task.cancel()
            raise RuntimeError(f"it did not answer within {_CONNECT_TIMEOUT_S} s") from None
        return [_sync_function(f) for f in self._toolkit.functions.values()]

    def close(self) -> None:
        _background_loop().call_soon_threadsafe(self._stop.set)
        try:
            self._task.result(3)
        except BaseException:
            pass  # the process is ending; the server sees its input close


def _reason(error: BaseException) -> str:
    while isinstance(error, BaseExceptionGroup) and error.exceptions:
        error = error.exceptions[0]
    return str(error) or type(error).__name__


def _sync_function(function: Any) -> Any:
    from agno.tools import Function

    def call(**arguments: Any) -> Any:
        answer = asyncio.run_coroutine_threadsafe(function.entrypoint(**arguments), _background_loop())
        try:
            return answer.result(_CALL_TIMEOUT_S)
        except TimeoutError:
            answer.cancel()
            raise RuntimeError(f"{function.name} did not answer within {_CALL_TIMEOUT_S} s") from None

    return Function(name=function.name, description=function.description, parameters=function.parameters,
                    entrypoint=call, skip_entrypoint_processing=True)


def _close_all() -> None:
    while _open_servers:
        _open_servers.pop().close()


def load_mcp_tools(servers: List[Dict[str, Any]], problems: List[str]) -> List[Any]:
    """The tools of the given servers. A server that cannot be used is skipped,
    and `problems` gets a line that says why."""
    tools: List[Any] = []
    for server in servers:
        name = server.get("name") or server.get("id") or "MCP server"
        try:
            connection = _Server(server)
            tools.extend(connection.functions())
            _open_servers.append(connection)
        except Exception as e:
            problems.append(f"MCP server '{name}' is unavailable: {_reason(e)}")
    return tools
