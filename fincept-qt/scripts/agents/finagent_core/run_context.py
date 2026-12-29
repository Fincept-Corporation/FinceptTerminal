"""
What one step of a larger run (a plan step, a routed query, a task step) gets
from that run: access to the terminal's tools, and the results of earlier steps.
"""

import json
from typing import Any, Dict, Optional, Sequence, Tuple

# Config keys the terminal mints fresh for every run (AgentService::build_payload):
# the bridge endpoint, the run-scoped bridge token (dead once that run's process
# exits), the destructive capability token and the tool catalogue of that run.
TERMINAL_KEYS = (
    "terminal_mcp_endpoint",
    "terminal_mcp_token",
    "terminal_mcp_destructive_token",
    "terminal_tools",
)

# Characters of earlier results one step's prompt carries (about 4000 tokens).
STEP_CONTEXT_CHARS = 16_000


def with_terminal_access(config: Dict[str, Any], run_config: Optional[Dict[str, Any]]) -> Dict[str, Any]:
    """`config` with the run's access to the terminal's tools, and no other: a
    token that came with a saved plan or card is dropped. Returns a new dict."""
    out = {k: v for k, v in config.items() if k not in TERMINAL_KEYS}
    for key in (*TERMINAL_KEYS, "tools_dry_run"):
        if key in (run_config or {}):
            out[key] = run_config[key]
    return out


def earlier_results(results: Sequence[Tuple[str, Any]], max_chars: int = STEP_CONTEXT_CHARS) -> str:
    """(title, result) pairs as one block of prompt text. A result that does not
    fit is cut, and says so: a model takes a cut table for a complete one."""
    per_result = max(500, max_chars // max(len(results), 1))
    blocks = []
    for title, result in results:
        text = result if isinstance(result, str) else json.dumps(result, default=str, ensure_ascii=False)
        if len(text) > per_result:
            text = text[:per_result] + "\n... [truncated for length]"
        blocks.append(f"**{title}**\n{text}")
    return "\n\n".join(blocks)
