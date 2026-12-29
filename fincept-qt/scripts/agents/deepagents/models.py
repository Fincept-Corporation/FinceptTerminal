"""
models.py — LangChain model creation from Fincept LLM config.

Single responsibility:
  - Take a config dict with llm_provider/llm_api_key/llm_model/llm_base_url
  - Return a BaseChatModel ready for deepagents / direct use
  - extract_text() handles both plain str and block-list responses (extended thinking)
"""

from __future__ import annotations

import importlib.util
import logging
from pathlib import Path
from typing import Any

logger = logging.getLogger(__name__)


def _load_model_facts():
    """finagent_core/model_facts.py by path: with scripts/agents on sys.path the folder
    this file is in would shadow the `deepagents` library."""
    path = Path(__file__).resolve().parent.parent / "finagent_core" / "model_facts.py"
    spec = importlib.util.spec_from_file_location("fincept_model_facts", path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


_facts = _load_model_facts()

# Anthropic, OpenAI, Google and Groq have a LangChain class of their own (create_model).
# Every other provider speaks the OpenAI chat format: ChatOpenAI at its address, which the
# terminal sends with the config. These are the ones it leaves out, being the only one.
_DEFAULT_ADDRESS = {
    "deepseek":   "https://api.deepseek.com/v1",
    "openrouter": "https://openrouter.ai/api/v1",
    "xai":        "https://api.x.ai/v1",
}

# Sent to a server that asks for no key. Without one ChatOpenAI takes OPENAI_API_KEY from
# the environment: the user's OpenAI key would go to another server.
_NO_KEY = "not-needed"


def create_model(config: dict[str, Any]):
    """
    Create a LangChain BaseChatModel from a Fincept LLM config dict.

    Config keys:
        llm_provider  : str   — provider name (anthropic, openai, google, ...)
        llm_api_key   : str   — API key
        llm_model     : str   — model name/id
        llm_base_url  : str   — optional custom base URL

    Returns:
        BaseChatModel instance.

    Raises:
        ValueError  if the address or the model of the provider is missing.
        ImportError if the required langchain-* package is not installed.
    """
    provider = _facts.normalize_provider(config.get("llm_provider"))
    api_key  = config.get("llm_api_key", "")
    model    = config.get("llm_model", "")
    base_url = config.get("llm_base_url") or None

    if not provider:
        raise ValueError("llm_provider is required in config")

    if provider == "anthropic":
        from langchain_anthropic import ChatAnthropic
        model = model or "claude-opus-5-6"
        kwargs: dict[str, Any] = {
            "api_key":    api_key,
            "model_name": model,
            # LangChain asks for 4096 tokens from a model it does not know yet, and the
            # model's thinking counts toward them.
            "max_tokens": _facts.output_cap(provider, model) or _facts.reply_limit(provider, model, None),
        }
        if base_url:
            kwargs["anthropic_api_url"] = base_url
        return ChatAnthropic(**kwargs)

    if provider == "openai":
        from langchain_openai import ChatOpenAI
        kwargs = {"api_key": api_key, "model": model or "gpt-6.2-sol"}
        if base_url:
            kwargs["base_url"] = base_url
        return ChatOpenAI(**kwargs)

    if provider == "google":
        from langchain_google_genai import ChatGoogleGenerativeAI
        return ChatGoogleGenerativeAI(
            google_api_key=api_key,
            model=model or "gemini-3.8-flash",
        )

    if provider == "groq":
        from langchain_groq import ChatGroq
        return ChatGroq(
            api_key=api_key,
            model_name=model or "openai/gpt-oss-120b",
        )

    from langchain_openai import ChatOpenAI
    url = base_url or _DEFAULT_ADDRESS.get(provider)
    if not url:
        raise ValueError(f"llm_base_url is required for provider '{provider}'")
    if not model:
        raise ValueError(f"llm_model is required for provider '{provider}'")
    if provider == "ollama" and not url.rstrip("/").endswith("/v1"):
        url = url.rstrip("/") + "/v1"  # its OpenAI-compatible API sits below the server's root
    return ChatOpenAI(api_key=api_key or _NO_KEY, model=model, base_url=url)


def supports_tool_calling(config: dict[str, Any]) -> bool:
    """Whether the deepagents library path (bind_tools / tool_calls) can be used: everywhere
    but with Fincept's own API, which takes no tools."""
    return _facts.normalize_provider(config.get("llm_provider")) not in ("", "fincept")


def extract_text(content: Any) -> str:
    """
    Extract plain text from a model response content value.

    Handles:
      - str                  — returned as-is
      - list of content blocks — extracts text from {"type": "text", "text": "..."} blocks,
                                 ignores thinking/redacted_thinking/tool_use blocks
      - anything else        — str() fallback
    """
    if isinstance(content, str):
        return content

    if isinstance(content, list):
        parts = [
            block["text"]
            for block in content
            if isinstance(block, dict) and block.get("type") == "text"
        ]
        return " ".join(parts)

    return str(content)
