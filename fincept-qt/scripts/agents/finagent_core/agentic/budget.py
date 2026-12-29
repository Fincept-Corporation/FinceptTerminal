"""
BudgetGuard — layered ceilings for an agentic task.

Four independent caps; the first to breach aborts the task with a `budget_stop`
event. Caps come from the task config (`budget`). The defaults are a safety net for
a task that runs away, not a ration: ordinary work must not come near them.

  max_tokens     int   cumulative prompt + completion tokens (default 10_000_000)
  max_cost_usd   float dollar ceiling (default: the user's setting, else 25.0)
  max_wall_s     int   wall-clock seconds (default 21600 = 6 hr)
  max_steps      int   total step count (default 200)

Tokens come from the run's own metrics, else they are estimated from the text.
Dollars are what the provider reports for the call, else its published price
(model_facts.request_cost). A price that is not known is not guessed: `cost_known`
turns false, `cost_used` holds only what could be priced, and the other caps go
on working.
"""
from __future__ import annotations

import math
import os
import time
from dataclasses import dataclass, field
from typing import Any, Dict, List, NamedTuple, Optional, Tuple

from finagent_core.model_facts import normalize_provider, request_cost

# The dollar cap the user chose (Agents > SETTINGS); the terminal sets it for every
# agent process. Read at run time and not stored with a task, so a resumed task
# follows the setting of the day.
MAX_COST_ENV = "FINCEPT_AGENT_MAX_COST_USD"
_DEFAULT_MAX_COST_USD = 25.0  # AgentService.cpp: kAgentSvcDefaultMaxCostUsd


def _default_max_cost() -> float:
    try:
        cap = float(os.environ.get(MAX_COST_ENV, ""))
    except ValueError:
        return _DEFAULT_MAX_COST_USD
    return cap if math.isfinite(cap) and cap > 0 else _DEFAULT_MAX_COST_USD


def _estimate_tokens(text: str) -> int:
    """~4 chars per token is the OpenAI rule of thumb; close enough for budgets."""
    return max(1, len(text or "") // 4)


def _metric(metrics: Any, name: str) -> Any:
    """One value of agno's metrics object, or of the dict older versions return."""
    value = metrics.get(name) if isinstance(metrics, dict) else getattr(metrics, name, None)
    return value if isinstance(value, (int, float)) and not isinstance(value, bool) else None


class Tokens(NamedTuple):
    """What was billed: every prompt token, and the part of them that came from or went
    to the provider's prompt cache, which has prices of its own."""
    prompt: int
    reply: int
    cache_read: int = 0
    cache_write: int = 0


def _tokens(metrics: Any, provider: str) -> Tokens:
    """Claude reports cached prompt tokens apart, Gemini and Grok their thinking; the others
    include both in the two totals."""
    def count(name: str) -> int:
        return max(0, int(_metric(metrics, name) or 0))

    prompt, reply = count("input_tokens"), count("output_tokens")
    read, written = count("cache_read_tokens"), count("cache_write_tokens")
    if provider == "anthropic":
        prompt += read + written
    elif provider in ("google", "vertexai"):
        reply += count("reasoning_tokens")
    elif provider == "xai":  # its thinking is in the total, and on the bill, but not in the reply
        reply = max(reply, count("total_tokens") - prompt)
    return Tokens(prompt, reply, min(read, prompt), min(written, prompt))


def _requests(response_obj: Any, provider: str, total: Tokens) -> List[Tuple[Tokens, int]]:
    """The model requests of one run, each with the prompt length its price depends on.
    A run with tools sends many, and long prompts can have a price of their own."""
    out: List[Tuple[Tokens, int]] = []
    for message in getattr(response_obj, "messages", None) or []:
        if getattr(message, "from_history", False):
            continue
        used = _tokens(getattr(message, "metrics", None), provider)
        if used.prompt or used.reply:
            out.append((used, used.prompt))
    # Requests without a message of their own (memory, summaries): their lengths are not known.
    rest = Tokens(*(max(0, whole - sum(used[i] for used, _ in out)) for i, whole in enumerate(total)))
    if rest.prompt or rest.reply:
        out.append((rest, 0))
    return out


@dataclass
class BudgetGuard:
    max_tokens: int = 10_000_000
    max_cost_usd: float = _DEFAULT_MAX_COST_USD
    max_wall_s: int = 6 * 3600
    max_steps: int = 200

    tokens_used: int = 0
    cost_used: float = 0.0  # while cost_known is false: only what could be priced
    cost_known: bool = True
    steps_used: int = 0
    started_at: float = field(default_factory=time.time)
    _models: Tuple[Dict[str, Any], ...] = ()

    @classmethod
    def from_config(cls, config: Dict[str, Any]) -> "BudgetGuard":
        b = config.get("budget") or {}
        max_cost = b.get("max_cost_usd")
        guard = cls(
            max_tokens=int(b.get("max_tokens", cls.max_tokens)),
            max_cost_usd=_default_max_cost() if max_cost is None else float(max_cost),
            max_wall_s=int(b.get("max_wall_s", cls.max_wall_s)),
            max_steps=int(b.get("max_steps", cls.max_steps)),
        )
        # The task's own model first; the critic and the distiller can have another one.
        agentic = config.get("agentic") or {}
        models = (config.get("model"), agentic.get("reflector_model"), agentic.get("distill_model"))
        guard._models = tuple(m for m in models if isinstance(m, dict))
        return guard

    def _model_of(self, response_obj: Any) -> Dict[str, Any]:
        """Settings of the model that answered; without a provider when it is none of ours."""
        answered = getattr(response_obj, "model", None)
        own = self._models[0] if self._models else {}
        if not isinstance(answered, str) or not answered:
            return own
        for model in self._models:
            if model.get("model_id") == answered:
                return model
        return {"model_id": answered} if own.get("model_id") else {**own, "model_id": answered}

    # ── Recording ────────────────────────────────────────────────────────────

    def record_llm_call(self, prompt_text: str, response_obj: Any) -> None:
        """Add one agent run: its tokens, and its dollars where they are known."""
        metrics = getattr(response_obj, "metrics", None)
        model = self._model_of(response_obj)
        provider = normalize_provider(model.get("provider"))

        used = _tokens(metrics, provider)
        measured = bool(used.prompt or used.reply)
        if not measured:
            used = Tokens(_estimate_tokens(prompt_text),
                          _estimate_tokens(str(getattr(response_obj, "content", "") or "")))
        self.tokens_used += used.prompt + used.reply

        reported = _metric(metrics, "cost")  # OpenRouter bills in dollars and says how many
        if reported is not None and math.isfinite(reported) and reported >= 0:
            self.cost_used += reported
            return
        requests = _requests(response_obj, provider, used) if measured else [(used, used.prompt)]
        for tokens, length in requests:
            cost = request_cost(provider, model.get("model_id"), *tokens, prompt_length=length,
                                base_url=model.get("base_url"))
            if cost is None:
                self.cost_known = False
                continue
            self.cost_used += cost
            if cost and not measured:
                self.cost_known = False  # the estimate sees neither the tool rounds nor the instructions

    def record_step(self) -> None:
        self.steps_used += 1

    # ── Checks ───────────────────────────────────────────────────────────────

    def wall_elapsed_s(self) -> int:
        return int(time.time() - self.started_at)

    def breach(self, before_step: bool = True) -> Optional[str]:
        """Return the breached cap name, or None. The step cap only stands in the way
        of another step: a task that used its last one may still be reviewed and answered."""
        if self.tokens_used >= self.max_tokens:
            return "tokens"
        if self.cost_used >= self.max_cost_usd:
            return "cost"
        if self.wall_elapsed_s() >= self.max_wall_s:
            return "wall_clock"
        if before_step and self.steps_used >= self.max_steps:
            return "steps"
        return None

    # ── Reporting ────────────────────────────────────────────────────────────

    def snapshot(self) -> Dict[str, Any]:
        return {
            "tokens_used": self.tokens_used,
            "max_tokens": self.max_tokens,
            "cost_used": round(self.cost_used, 4),
            "cost_known": self.cost_known,
            "max_cost_usd": self.max_cost_usd,
            "wall_s": self.wall_elapsed_s(),
            "max_wall_s": self.max_wall_s,
            "steps_used": self.steps_used,
            "max_steps": self.max_steps,
        }
