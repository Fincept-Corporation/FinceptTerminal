"""
What a model accepts and what it costs, as its provider documents it.

The agents need this before a call: does the model take a temperature, how long
may one reply be, what does a token cost. A model that is not covered is unknown
(None), never "probably like its neighbour": the parameter is then left out, or
the price is reported as unknown.

Read from the providers' public documentation on 2026-12-28. The reply limits
mirror src/services/llm/ModelCatalog.cpp; change both together. The prices are in
model_prices.json.
"""
from __future__ import annotations

import json
import logging
import os
import re
from datetime import datetime, timezone
from typing import Any, Dict, Optional, Tuple
from urllib.parse import urlparse

# stderr only (main.py routes logging there): stdout is the JSON result channel.
logger = logging.getLogger(__name__)

# What the terminal stores for a temperature nobody has touched. A request that
# carries it does not say that the user chose it.
APP_DEFAULT_TEMPERATURE = 0.7

_PROVIDER_ALIASES = {
    "gemini": "google",
    "claude": "anthropic",
    "gpt": "openai",
    "moonshot": "kimi",
    "qwen": "dashscope",
}

# The provider's own API. Any other address is a gateway or a local server: the
# model behind it may be another one, and its price is not the provider's.
_OFFICIAL_HOSTS = {
    "openai": "api.openai.com",
    "anthropic": "api.anthropic.com",
    "google": "generativelanguage.googleapis.com",
    "groq": "api.groq.com",
    "deepseek": "api.deepseek.com",
    "xai": "api.x.ai",
    "openrouter": "openrouter.ai",
}

# Providers whose API takes a temperature for every model they serve (OpenRouter
# ignores a parameter the model does not know). The model rules in
# accepts_temperature() come first.
_TAKES_TEMPERATURE = frozenset({
    "groq", "deepseek", "xai", "cohere", "perplexity", "openrouter",
    "mistral", "dashscope", "zai", "together", "fireworks", "cerebras", "sambanova",
    "ollama", "lmstudio", "llama_cpp", "vllm",
})

# Where a provider's own temperature scale ends, from its API reference: a higher
# value is refused. 2 for everyone else.
_TEMPERATURE_ENDS = {
    "zai": 1.0, "cohere": 1.0, "nvidia": 1.0, "together": 1.0, "mistral": 1.5, "dashscope": 1.99,
}

# Models on this computer: no token is billed.
_LOCAL_PROVIDERS = frozenset({"ollama", "lmstudio", "llama_cpp", "vllm"})

# Longest reply (tokens) one request may ask for.
_CLAUDE_CAPS = {
    "claude-fable-5-2": 128000, "claude-fable-5-1": 128000, "claude-fable-5": 128000,
    "claude-mythos-5-2": 128000, "claude-mythos-5-1": 128000, "claude-mythos-5": 128000,
    "claude-opus-5-6": 128000, "claude-opus-5-5": 128000, "claude-opus-5": 128000,
    "claude-opus-4-8": 128000, "claude-opus-4-7": 128000, "claude-opus-4-6": 128000,
    "claude-opus-4-5": 64000, "claude-opus-4-1": 32000, "claude-opus-4": 32000,
    "claude-sonnet-5-6": 128000, "claude-sonnet-5-5": 128000, "claude-sonnet-5": 128000,
    "claude-sonnet-4-6": 128000, "claude-sonnet-4-5": 64000, "claude-sonnet-4": 64000,
    "claude-haiku-5-5": 128000, "claude-haiku-4-5": 64000,
}
_OPENAI_CAPS = {
    "gpt-6.3-astra": 128000, "gpt-6.2-astra": 128000, "gpt-6.2-sol": 128000, "gpt-6.1-terra": 128000,
    "gpt-6.1-sol": 128000, "gpt-6-luna": 128000, "gpt-5.5": 128000, "gpt-5.4": 128000,
    "gpt-5.4-mini": 128000, "gpt-5.4-nano": 128000, "gpt-5.2": 128000, "gpt-5.1": 128000,
    "gpt-4.1": 32768, "gpt-4.1-mini": 32768, "gpt-4o": 16384, "gpt-4o-mini": 16384,
}
_GEMINI_CAPS = {
    "gemini-3.8-flash": 65536, "gemini-3.6-flash": 65536, "gemini-3.5-flash-lite": 65536,
    "gemini-3.1-pro-preview": 65536,
}
_OUTPUT_CAPS: Dict[str, Dict[str, int]] = {
    "anthropic": _CLAUDE_CAPS,
    "openai": _OPENAI_CAPS,
    "google": _GEMINI_CAPS,
    "groq": {"gpt-oss-120b": 65536, "gpt-oss-20b": 65536, "qwen3.8-27b": 16384, "minimax-m2.7": 131072},
    "deepseek": {"deepseek-flash": 393216, "deepseek-v4-pro": 393216},
}
FINCEPT_OUTPUT_CAP = 8192

# Asked for when the user set no limit and the request needs one anyway.
_CLAUDE_DEFAULT_LIMIT = 20000    # agno would send 8192, and the model's thinking counts toward it
_GATEWAY_DEFAULT_LIMIT = 16384   # some routes stop at 1024-4096; the full cap can exceed the credits
_DEEPSEEK_DEFAULT_LIMIT = 65536  # left alone it stops at 8K when the model does not think
_FINCEPT_DEFAULT_LIMIT = 4096    # answered in one piece behind a gateway that waits about a minute
_GATEWAYS = frozenset({"openrouter", "aihubmix", "astraflow", "astraflow_cn"})


def _load_prices() -> Dict[str, Dict[str, Any]]:
    """The providers of model_prices.json, which explains the fields. The terminal's
    chat reads the same file, so a chat and an agent never disagree about a price."""
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "model_prices.json")
    try:
        with open(path, encoding="utf-8") as f:
            return {name: entry for name, entry in json.load(f)["providers"].items() if entry["models"]}
    except (OSError, ValueError, KeyError, TypeError, AttributeError) as e:
        logger.warning("Model prices could not be read, every cost is reported as unknown: %s", e)
        return {}


_PRICES = _load_prices()

_SNAPSHOT = re.compile(r"-(?:latest|\d{8}|\d{4}-\d{2}-\d{2})$")


def normalize_provider(provider: Optional[str]) -> str:
    """The registry's name of a provider ("gemini", as Settings calls it, is "google")."""
    p = str(provider or "").strip().lower()
    return _PROVIDER_ALIASES.get(p, p)


def is_official_endpoint(provider: Optional[str], base_url: Optional[str]) -> bool:
    """True when requests go to the provider's own API: no address was set, or it
    is the provider's."""
    url = str(base_url or "").strip()
    if not url:
        return True
    host = urlparse(url if "://" in url else f"https://{url}").hostname or ""
    return bool(host) and host == _OFFICIAL_HOSTS.get(normalize_provider(provider))


def canonical_model(model_id: Optional[str]) -> str:
    """A model's own name: without a gateway's vendor prefix
    ("anthropic/claude-opus-5.6" -> "claude-opus-5-6") or a cloud host's prefix and
    version ("us.anthropic.claude-sonnet-4-5-20250929-v1:0")."""
    m = str(model_id or "").strip().lower().rsplit("/", 1)[-1]
    at = m.find("claude-")
    if at < 0:
        return m
    return re.sub(r"-v\d+(?::\d+)?$", "", m[at:]).replace(".", "-").replace("@", "-")


def claude_version(model: str) -> Optional[Tuple[int, int]]:
    """(major, minor) of a canonical Claude name, None when it has none."""
    # claude-opus-4-8, claude-sonnet-5, claude-sonnet-4-20250514 (a date is no minor version)
    found = re.match(r"claude-[a-z]+-(\d{1,2})(?:-(\d{1,2}))?(?!\d)", model)
    if not found:
        # claude-3-5-sonnet-20241022, claude-3-opus-20240229
        found = re.match(r"claude-(\d)(?:-(\d))?(?=-|$)", model)
    if not found:
        return None
    return int(found.group(1)), int(found.group(2) or 0)


def is_openai_reasoning(model_id: Optional[str]) -> bool:
    """OpenAI's reasoning families: no temperature, and the reply limit is only
    accepted as max_completion_tokens."""
    m = canonical_model(model_id)
    if re.match(r"o\d+(?:-|$)", m):
        return True
    family = re.match(r"gpt-(\d+)", m)
    return bool(family) and 5 <= int(family.group(1)) < 35  # gpt-35-turbo is Azure's name for gpt-3.5


def accepts_temperature(provider: Optional[str], model_id: Optional[str]) -> Optional[bool]:
    """Whether the model takes a temperature; None when that is not known, or when its
    provider advises to leave the default alone.

    ModelCatalog::takes_temperature (src/services/llm) has the same rules for the
    terminal's chat; both are tested with tests/temperature_cases.json.
    """
    p = normalize_provider(provider)
    if p == "fincept":
        return True  # Fincept's own API takes it, whatever model answers behind it
    m = canonical_model(model_id)
    if m.startswith("claude"):
        version = claude_version(m)
        # From Claude 4.7 on any value but the default is an error.
        return None if version is None else version < (4, 7)
    if is_openai_reasoning(m):
        return False
    if re.match(r"(?:chatgpt-4|gpt-4|gpt-3\.5|gpt-35|gpt-oss|gpt-audio)", m):
        return True
    gemini = re.match(r"gemini-(\d+)(?:\.(\d+))?", m)
    if gemini:
        version = int(gemini.group(1)), int(gemini.group(2) or 0)
        if version >= (3, 5):
            return False  # "silently ignored", and to be removed from requests
        return None if version >= (3, 0) else True  # Gemini 3: "keep defaults"
    if p == "minimax":
        return False  # fixed at 1
    if p == "kimi" and m.startswith("kimi-k3"):
        return False  # its documentation lists none
    return True if p in _TAKES_TEMPERATURE else None


def temperature_to_send(provider: Optional[str], model_id: Optional[str], wanted: Any) -> Optional[float]:
    """The temperature for a request, None to leave it out.

    A model that rejects the parameter never gets it. One we know nothing about
    gets it only when the user changed the setting: the untouched default must not
    turn into a refused request. Claude's scale ends at 1, that of most others at 2
    (tests/temperature_scale_cases.json, read by the terminal's test too).
    """
    if isinstance(wanted, bool) or not isinstance(wanted, (int, float)):
        return None
    accepts = accepts_temperature(provider, model_id)
    if accepts is False or (accepts is None and abs(wanted - APP_DEFAULT_TEMPERATURE) < 1e-9):
        return None
    if canonical_model(model_id).startswith("claude"):
        return min(wanted, 1.0)
    return min(wanted, _TEMPERATURE_ENDS.get(normalize_provider(provider), 2.0))


def _named(table: Dict[str, Any], model: str) -> Any:
    """The entry of this model or of the model it is a dated snapshot of. Names are
    compared whole: gpt-4o-mini is not a gpt-4o."""
    return table.get(model, table.get(_SNAPSHOT.sub("", model)))


def output_cap(provider: Optional[str], model_id: Optional[str]) -> Optional[int]:
    """Longest reply (tokens) the provider documents for the model, None when unknown."""
    p = normalize_provider(provider)
    if p == "fincept":
        return FINCEPT_OUTPUT_CAP
    return _named(_OUTPUT_CAPS.get(p, {}), canonical_model(model_id))


def reply_limit(provider: Optional[str], model_id: Optional[str], user_limit: Any) -> Optional[int]:
    """The reply limit (tokens) to send, None to send none.

    The user's own number wins and is lowered only to a documented cap. Without
    one the provider's default applies, except where a request must name a limit or
    the default is known to cut answers short.
    """
    p = normalize_provider(provider)
    cap = output_cap(p, model_id)
    if isinstance(user_limit, (int, float)) and not isinstance(user_limit, bool) and user_limit >= 1:
        return min(int(user_limit), cap) if cap else int(user_limit)
    if p == "fincept":
        return _FINCEPT_DEFAULT_LIMIT
    if p == "anthropic":
        return _CLAUDE_DEFAULT_LIMIT
    if p == "deepseek" and cap:
        return min(cap, _DEEPSEEK_DEFAULT_LIMIT)
    if p in _GATEWAYS:
        return _GATEWAY_DEFAULT_LIMIT
    return None


def _off_peak_share(rule: Dict[str, Any], at: datetime) -> float:
    """What a request at this time costs, as a share of the listed price."""
    if at.isoweekday() in rule["peak_weekdays"]:
        for start, end in rule["peak_utc_hours"]:
            if start <= at.hour < end:
                return 1.0
    return float(rule["share"])


def request_cost(provider: Optional[str], model_id: Optional[str], prompt: int, reply: int,
                 cache_read: int = 0, cache_write: int = 0, prompt_length: Optional[int] = None,
                 base_url: Optional[str] = None, at: Optional[datetime] = None) -> Optional[float]:
    """Dollars of one request at the provider's list price, None when that is not known.

    prompt counts every prompt token; cache_read and cache_write are the part of it
    that was served from, or written to, the provider's prompt cache. prompt_length
    is the length the price depends on when that is not the length of `prompt`; `at`
    is the time of the request (UTC), now when it is not given.

    Only the provider's own API has the provider's price: gateways, clouds and Fincept
    (credits, not dollars) are unknown here. src/services/llm/LlmCost.h does the same for
    the terminal's chats; both are tested with tests/request_cost_cases.json.
    """
    p = normalize_provider(provider)
    if p in _LOCAL_PROVIDERS:
        return 0.0
    entry = _PRICES.get(p)
    if not entry or not is_official_endpoint(p, base_url):
        return None
    length = prompt if prompt_length is None else prompt_length
    tier = next((t for t in _named(entry["models"], canonical_model(model_id)) or ()
                 if t.get("up_to") is None or length <= t["up_to"]), None)
    if tier is None:
        return None
    read = min(max(0, cache_read), prompt)
    written = min(max(0, cache_write), prompt - read)
    base = tier["prompt"]
    dollars = ((prompt - read - written) * base + read * tier.get("cache_read", base)
               + written * tier.get("cache_write", base) + reply * tier["reply"]) / 1_000_000
    if entry.get("off_peak"):
        dollars *= _off_peak_share(entry["off_peak"], at or datetime.now(timezone.utc))
    return dollars
