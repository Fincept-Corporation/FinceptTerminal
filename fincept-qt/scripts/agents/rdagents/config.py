"""
config.py — LiteLLM / rdagent LLM config wiring for Fincept rdagents.

rdagent uses environment variables for its LLM backend (LiteLLMAPIBackend).
This module translates the Fincept LLM config dict into the correct env vars
so any provider (OpenAI, Anthropic, MiniMax, DeepSeek, Azure, etc.) works.

LiteLLM takes OpenAI, Claude and Gemini by name. Every other provider is asked in the
OpenAI chat format at its own address: "openai/<model>" with OPENAI_API_BASE.

Key env vars rdagent and litellm read:
  CHAT_MODEL              — model name passed to litellm
  OPENAI_API_KEY          — API key (ANTHROPIC_API_KEY / GEMINI_API_KEY for those two)
  OPENAI_API_BASE         — the provider's address (ANTHROPIC_API_BASE for Claude)
  CHAT_TEMPERATURE        — sent with every request (rdagent's own default is 0.5)
  CHAT_MAX_TOKENS         — reply limit (Claude only)
  EMBEDDING_MODEL         — embedding model (optional)
"""

from __future__ import annotations

import importlib.util
import os
from pathlib import Path
from typing import Any


def _load_model_facts():
    """finagent_core/model_facts.py by path: scripts/agents is not on sys.path here."""
    path = Path(__file__).resolve().parent.parent / "finagent_core" / "model_facts.py"
    spec = importlib.util.spec_from_file_location("fincept_model_facts", path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


_facts = _load_model_facts()


# Providers litellm has under their own name: (model prefix, key variable, address variable)
_NATIVE: dict[str, tuple[str, str, str]] = {
    "openai":    ("", "OPENAI_API_KEY", "OPENAI_API_BASE"),
    "anthropic": ("anthropic/", "ANTHROPIC_API_KEY", "ANTHROPIC_API_BASE"),
    "google":    ("gemini/", "GEMINI_API_KEY", "GEMINI_API_BASE"),
}

# The addresses the terminal leaves out because they are the provider's only one.
_DEFAULT_ADDRESS: dict[str, str] = {
    "groq":       "https://api.groq.com/openai/v1",
    "deepseek":   "https://api.deepseek.com/v1",
    "openrouter": "https://openrouter.ai/api/v1",
    "xai":        "https://api.x.ai/v1",
}

# A server on this computer asks for no key, but the OpenAI client wants one.
_NO_KEY = "not-needed"

_ALL_VARIABLES = ("CHAT_MODEL", "CHAT_TEMPERATURE", "CHAT_MAX_TOKENS", "EMBEDDING_MODEL",
                  *(name for _, key, address in _NATIVE.values() for name in (key, address)))

# Default embedding model
_DEFAULT_EMBEDDING = "text-embedding-3-small"


def apply_llm_config(config: dict[str, Any]) -> dict[str, str]:
    """
    Translate Fincept LLM config dict into rdagent env vars.

    Sets os.environ in place so rdagent's LiteLLMAPIBackend picks them up.

    Args:
        config: Dict with keys: llm_provider, llm_api_key, llm_model,
                llm_base_url (optional), llm_embedding_model (optional)

    Returns:
        Dict of env vars that were set (for logging/debugging).
    """
    provider = _facts.normalize_provider(config.get("llm_provider") or "openai")
    api_key  = config.get("llm_api_key") or ""
    model    = config.get("llm_model") or "gpt-6.2-sol"
    base_url = (config.get("llm_base_url") or _DEFAULT_ADDRESS.get(provider, "")).rstrip("/")

    env_vars: dict[str, str] = {}

    def put(name: str, value: str) -> None:
        env_vars[name] = os.environ[name] = value

    # --- Model name, key and address ---
    prefix, key_variable, address_variable = _NATIVE.get(provider, ("openai/", *_NATIVE["openai"][1:]))
    if provider == "ollama" and base_url and not base_url.endswith("/v1"):
        base_url += "/v1"  # its OpenAI-compatible API sits below the server's root
    # "openai/gpt-oss-120b" at Groq is that model's whole name there: only litellm's own
    # prefixes are not doubled.
    put("CHAT_MODEL", model if provider in _NATIVE and model.startswith(prefix) else prefix + model)
    put(key_variable, api_key or (_NO_KEY if base_url else ""))
    if base_url:
        put(address_variable, base_url)
    else:
        os.environ.pop(address_variable, None)  # the one of an earlier call

    # --- What the model accepts ---
    # rdagent puts its temperature into every request. Models that take none refuse
    # any value but 1, their default.
    if not _facts.accepts_temperature(provider, model):
        put("CHAT_TEMPERATURE", "1")
    # LiteLLM asks for 4096 tokens from a Claude it does not know yet, thinking included.
    if _facts.canonical_model(model).startswith("claude") and not os.environ.get("CHAT_MAX_TOKENS"):
        put("CHAT_MAX_TOKENS", str(_facts.reply_limit("anthropic", model, None)))

    # --- Embedding model ---
    put("EMBEDDING_MODEL", config.get("llm_embedding_model", _DEFAULT_EMBEDDING))

    return env_vars


def clear_llm_config() -> None:
    """Remove rdagent LLM env vars (call between tasks if needed)."""
    for key in _ALL_VARIABLES:
        os.environ.pop(key, None)
