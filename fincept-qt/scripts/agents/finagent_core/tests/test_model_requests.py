"""What reaches the provider's class: no temperature a model refuses, the reply
limit under the name it accepts, no invented value, and no key sent to another
company. The model classes are stand-ins that record their arguments."""
import importlib.util
import io
import json
import sys
import types
from pathlib import Path

import pytest

from finagent_core.registries.models_registry import ModelsRegistry

AGENTS_DIR = Path(__file__).resolve().parents[2]


class _Recorder:
    def __init__(self, **kwargs):
        self.kwargs = kwargs


@pytest.fixture
def made(monkeypatch):
    """made(provider, model, **settings) -> the arguments the model class got."""
    from finagent_core.registries import availability
    loaded = []

    def load_class(path):
        loaded.append(path)
        return _Recorder

    monkeypatch.setattr(availability, "load_class", load_class)
    # The gateway branch imports agno's class directly.
    openai_module = types.ModuleType("agno.models.openai")
    openai_module.OpenAIChat = type("GatewayChat", (_Recorder,), {})
    for name in ("agno", "agno.models"):
        monkeypatch.setitem(sys.modules, name, types.ModuleType(name))
    monkeypatch.setitem(sys.modules, "agno.models.openai", openai_module)
    for key in ("OPENAI_API_KEY", "ANTHROPIC_API_KEY"):
        monkeypatch.delenv(key, raising=False)

    def make(provider, model=None, **settings):
        settings.setdefault("api_key", "k")
        made_model = ModelsRegistry.create_model(provider=provider, model_id=model, **settings)
        make.cls = type(made_model).__name__
        make.path = loaded[-1]
        return made_model.kwargs

    return make


# ── temperature and reply limit ────────────────────────────────────────────

def test_current_claude_gets_no_temperature(made):
    got = made("anthropic", "claude-opus-5-6", temperature=0.7, max_tokens=None)
    assert "temperature" not in got
    assert got["max_tokens"] == 20000      # agno's own default, 8192, includes the thinking
    assert "timeout" not in got
    assert made.path.endswith("anthropic.Claude")


def test_older_claude_keeps_the_users_temperature(made):
    got = made("anthropic", "claude-opus-4-6", temperature=0.2, max_tokens=8000)
    assert got["temperature"] == 0.2 and got["max_tokens"] == 8000


def test_a_long_claude_reply_names_its_own_timeout(made):
    """The SDK refuses a one-piece reply that may take over ten minutes unless the
    client has a timeout of its own."""
    got = made("anthropic", "claude-opus-5-6", max_tokens=64000)
    assert got["max_tokens"] == 64000
    assert got["timeout"] == pytest.approx(1800)


def test_openai_reasoning_model(made):
    got = made("openai", "gpt-6.2-sol", temperature=0.7, max_tokens=5000)
    assert "temperature" not in got and "max_tokens" not in got
    assert got["max_completion_tokens"] == 5000


def test_openai_reasoning_model_behind_a_gateway(made):
    got = made("aihubmix", "gpt-6.2-sol", temperature=0.3, max_tokens=5000, base_url="https://aihubmix.com/v1")
    assert "temperature" not in got and "max_tokens" not in got
    assert got["max_completion_tokens"] == 5000


def test_nothing_set_means_nothing_sent(made):
    got = made("openai", "gpt-4o", temperature=None, max_tokens=None)
    assert not {"temperature", "max_tokens", "max_completion_tokens"} & set(got)


@pytest.mark.parametrize("provider,model,field", [
    ("google", "gemini-3.8-flash", "max_output_tokens"),
    ("gemini", "gemini-3.8-flash", "max_output_tokens"),
    ("xai", "grok-4.7", "max_completion_tokens"),
    ("cerebras", "gpt-oss-120b", "max_tokens"),
    ("meta", "llama-4", "max_completion_tokens"),             # the class has no max_tokens
    ("groq", "openai/gpt-oss-120b", "max_tokens"),
    ("openrouter", "openai/gpt-6.2-sol", "max_tokens"),
    ("mistral", "mistral-large-latest", "max_tokens"),
])
def test_the_limit_travels_under_the_name_the_class_has(made, provider, model, field):
    got = made(provider, model, max_tokens=1234)
    limits = {k: v for k, v in got.items() if k in ("max_tokens", "max_output_tokens", "max_completion_tokens")}
    assert limits == {field: 1234}


def test_perplexity_is_told_to_send_no_limit(made):
    """agno's class asks for 1024 tokens unless it is told None."""
    got = made("perplexity", "sonar-pro")
    assert got["max_tokens"] is None
    assert made("perplexity", "sonar-pro", max_tokens=3000)["max_tokens"] == 3000


def test_ollama_options(made):
    got = made("ollama", "llama3.3", temperature=0, max_tokens=700, base_url="http://box:11434")
    assert got["options"] == {"temperature": 0, "num_predict": 700}
    assert got["host"] == "http://box:11434" and "base_url" not in got


# ── addresses and keys ─────────────────────────────────────────────────────

def test_claude_at_its_own_address_uses_its_own_class(made):
    got = made("anthropic", "claude-opus-5-6", base_url="https://api.anthropic.com/v1")
    assert made.path.endswith("anthropic.Claude") and made.cls == "_Recorder"
    assert "base_url" not in got


def test_another_server_filed_under_anthropic(made):
    got = made("anthropic", "MiniMax-M4", temperature=0.7, max_tokens=None,
               base_url="https://api.minimax.io/anthropic")
    assert made.cls == "GatewayChat"
    assert got["base_url"] == "https://api.minimax.io/v1"
    assert "temperature" not in got and "max_tokens" not in got


def test_a_provider_without_an_address_is_refused(made):
    """OpenAIChat without a base_url talks to api.openai.com: the other provider's
    key must not go there."""
    with pytest.raises(RuntimeError, match="no base URL is set for provider 'kimi'"):
        made("kimi", "kimi-k3")
    got = made("kimi", "kimi-k3", base_url="https://api.moonshot.ai/v1")
    assert got["base_url"] == "https://api.moonshot.ai/v1"


@pytest.mark.parametrize("provider,address", [
    ("mistral", "https://api.mistral.ai/v1"),
    ("cohere", "https://api.cohere.ai/compatibility/v1"),
    ("cerebras", "https://api.cerebras.ai/v1"),
    ("huggingface", "https://router.huggingface.co/v1"),
])
def test_openai_compatible_providers_need_no_package_of_their_own(made, provider, address):
    got = made(provider, "some-model")
    assert made.path == "agno.models.openai.OpenAIChat"
    assert got["base_url"] == address and got["api_key"] == "k"
    assert got["role_map"]["system"] == "system"        # "developer" is OpenAI's own word


@pytest.mark.parametrize("provider,address", [
    ("qwen", "https://dashscope.aliyuncs.com/compatible-mode/v1"),   # another region than the class has
    ("zai", "https://api.z.ai/api/paas/v4"),
    ("siliconflow", "https://api.siliconflow.com/v1"),
    ("deepinfra", "https://api.deepinfra.com/v1/openai"),
    ("bedrock", "https://bedrock-runtime.eu-west-1.amazonaws.com/openai/v1"),
    ("my-server", "http://192.168.1.5:8000/v1"),
])
def test_the_address_from_settings_is_used_as_it_is(made, provider, address):
    got = made(provider, "some-model", base_url=address)
    assert got["base_url"] == address and made.cls == "_Recorder"


def test_azure_needs_the_users_address(made):
    with pytest.raises(RuntimeError, match="no base URL is set for provider 'azure'"):
        made("azure", "my-deployment")
    got = made("azure", "my-deployment", max_tokens=900, base_url="https://r.openai.azure.com/openai/v1")
    assert got["max_completion_tokens"] == 900 and "max_tokens" not in got


def test_a_server_without_a_key_never_gets_the_openai_key(made, monkeypatch):
    """The OpenAI client falls back to OPENAI_API_KEY when it is given none."""
    monkeypatch.setenv("OPENAI_API_KEY", "sk-the-users")
    for provider in ("my-server", "vllm", "mistral"):
        got = made(provider, "m", api_key=None, base_url="http://localhost:8000/v1")
        assert got["api_key"] == "not-needed", provider
    got = made("anthropic", "m", api_key=None, base_url="http://localhost:8000/v1")
    assert made.cls == "GatewayChat" and got["api_key"] == "not-needed"
    assert made("openai", "gpt-4o", api_key=None)["api_key"] == "sk-the-users"


def test_the_address_may_come_with_the_keys(made):
    got = made("kimi", "kimi-k3", api_key=None,
               api_keys={"kimi": "secret", "kimi_base_url": "https://api.moonshot.ai/v1"})
    assert got["base_url"] == "https://api.moonshot.ai/v1" and got["api_key"] == "secret"


def test_an_unknown_provider_needs_a_model(made):
    with pytest.raises(RuntimeError, match="no model is chosen for provider 'somebody'"):
        made("somebody", None, base_url="https://somebody.example/v1")


def test_every_catalogued_default_is_offered():
    for name, entry in ModelsRegistry.MODEL_CATALOG.items():
        default = entry.get("default_model")
        if default and entry.get("models"):
            assert default in entry["models"], name


# ── the settings the terminal hands over ───────────────────────────────────

def _config_after_main(monkeypatch, active_llm, model=None):
    from finagent_core import main as entry
    seen = {}

    def dispatch(action, api_keys, params, config):
        seen.update(config)
        return {"success": True}

    monkeypatch.setattr(entry, "dispatch_action", dispatch)
    payload = {"action": "run", "active_llm": active_llm, "config": {"model": model} if model else {}}
    monkeypatch.setattr(sys, "stdin", io.StringIO(json.dumps(payload)))
    entry.main(["--stdin"])
    return seen["model"]


def test_main_invents_no_setting(monkeypatch):
    model = _config_after_main(monkeypatch, {"provider": "openai", "model_id": "gpt-6.2-sol", "api_key": "k"})
    assert "temperature" not in model and "max_tokens" not in model


def test_main_keeps_what_the_user_set(monkeypatch):
    model = _config_after_main(monkeypatch, {"provider": "openai", "model_id": "gpt-4o", "temperature": 0.0,
                                             "max_tokens": 900})
    assert model["temperature"] == 0.0 and model["max_tokens"] == 900


def test_an_agents_own_settings_fill_what_the_host_left_out(monkeypatch):
    model = _config_after_main(monkeypatch, {"provider": "openai", "model_id": "gpt-4o"},
                               model={"provider": "x", "model_id": "y", "temperature": 0.1, "max_tokens": 700})
    assert (model["provider"], model["model_id"]) == ("openai", "gpt-4o")
    assert model["temperature"] == 0.1 and model["max_tokens"] == 700


@pytest.mark.parametrize("limit", [0, -1, "4096", None])
def test_main_drops_a_limit_that_is_none(monkeypatch, limit):
    model = _config_after_main(monkeypatch, {"provider": "openai", "model_id": "gpt-4o", "max_tokens": limit})
    assert "max_tokens" not in model


@pytest.mark.parametrize("given,used", [
    ("https://api.minimax.io/anthropic", "https://api.minimax.io/v1"),
    ("https://api.deepinfra.com/v1/openai", "https://api.deepinfra.com/v1/openai"),
    ("https://api.z.ai/api/paas/v4", "https://api.z.ai/api/paas/v4"),
])
def test_main_keeps_an_address_that_ends_in_openai(monkeypatch, given, used):
    model = _config_after_main(monkeypatch, {"provider": "x", "model_id": "m", "base_url": given})
    assert model["base_url"] == used


# ── the other agent frameworks ─────────────────────────────────────────────

def _load(path, name):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def test_deep_agents_models(monkeypatch):
    anthropic = types.ModuleType("langchain_anthropic")
    anthropic.ChatAnthropic = _Recorder
    google = types.ModuleType("langchain_google_genai")
    google.ChatGoogleGenerativeAI = _Recorder
    openai = types.ModuleType("langchain_openai")
    openai.ChatOpenAI = _Recorder
    for m in (anthropic, google, openai):
        monkeypatch.setitem(sys.modules, m.__name__, m)
    models = _load(AGENTS_DIR / "deepagents" / "models.py", "fincept_deepagents_models")

    got = models.create_model({"llm_provider": "anthropic", "llm_api_key": "k", "llm_model": "claude-opus-5-6"})
    assert got.kwargs["max_tokens"] == 128000 and "temperature" not in got.kwargs
    got = models.create_model({"llm_provider": "anthropic", "llm_api_key": "k", "llm_model": "claude-next"})
    assert got.kwargs["max_tokens"] == 20000
    # Settings calls Google's provider "gemini".
    config = {"llm_provider": "gemini", "llm_api_key": "k", "llm_model": "gemini-3.8-flash"}
    assert models.supports_tool_calling(config)
    assert models.create_model(config).kwargs["model"] == "gemini-3.8-flash"
    with pytest.raises(ValueError, match="llm_model is required"):
        models.create_model({"llm_provider": "deepseek", "llm_api_key": "k"})
    # Every provider of the terminal, and the user's own servers, by the address it sends.
    got = models.create_model({"llm_provider": "kimi", "llm_api_key": "k", "llm_model": "kimi-k3",
                               "llm_base_url": "https://api.moonshot.ai/v1"}).kwargs
    assert got == {"api_key": "k", "model": "kimi-k3", "base_url": "https://api.moonshot.ai/v1"}
    got = models.create_model({"llm_provider": "ollama", "llm_model": "qwen3",
                               "llm_base_url": "http://localhost:11434"}).kwargs
    assert got["base_url"] == "http://localhost:11434/v1" and got["api_key"] == "not-needed"
    assert models.create_model({"llm_provider": "xai", "llm_api_key": "k",
                                "llm_model": "grok-4.7"}).kwargs["base_url"] == "https://api.x.ai/v1"
    with pytest.raises(ValueError, match="llm_base_url is required for provider 'my-server'"):
        models.create_model({"llm_provider": "my-server", "llm_model": "m"})
    assert not models.supports_tool_calling({"llm_provider": "fincept"})


@pytest.mark.parametrize("provider,model,temperature,limit", [
    ("anthropic", "claude-opus-5-6", "1", "20000"),
    ("openai", "gpt-6.2-sol", "1", None),
    ("openai", "gpt-4o", None, None),
    ("groq", "openai/gpt-oss-120b", None, None),
])
def test_rd_agent_settings(monkeypatch, provider, model, temperature, limit):
    """rdagent sends temperature 0.5 with every request unless told otherwise."""
    config = _load(AGENTS_DIR / "rdagents" / "config.py", "fincept_rdagents_config")
    env = {}
    monkeypatch.setattr(config.os, "environ", env)
    config.apply_llm_config({"llm_provider": provider, "llm_api_key": "k", "llm_model": model})
    assert env.get("CHAT_TEMPERATURE") == temperature
    assert env.get("CHAT_MAX_TOKENS") == limit
    config.clear_llm_config()
    assert env == {}


@pytest.mark.parametrize("given,expected", [
    ({"llm_provider": "openai", "llm_model": "gpt-4o"}, {"CHAT_MODEL": "gpt-4o", "OPENAI_API_KEY": "k"}),
    ({"llm_provider": "gemini", "llm_model": "gemini-3.8-flash"},
     {"CHAT_MODEL": "gemini/gemini-3.8-flash", "GEMINI_API_KEY": "k"}),
    ({"llm_provider": "anthropic", "llm_model": "claude-opus-5-6"},
     {"CHAT_MODEL": "anthropic/claude-opus-5-6", "ANTHROPIC_API_KEY": "k"}),
    # "openai/…" is part of the model's name at Groq
    ({"llm_provider": "groq", "llm_model": "openai/gpt-oss-120b"},
     {"CHAT_MODEL": "openai/openai/gpt-oss-120b", "OPENAI_API_KEY": "k",
      "OPENAI_API_BASE": "https://api.groq.com/openai/v1"}),
    ({"llm_provider": "kimi", "llm_model": "kimi-k3", "llm_base_url": "https://api.moonshot.ai/v1"},
     {"CHAT_MODEL": "openai/kimi-k3", "OPENAI_API_KEY": "k", "OPENAI_API_BASE": "https://api.moonshot.ai/v1"}),
    ({"llm_provider": "ollama", "llm_model": "qwen3", "llm_api_key": "", "llm_base_url": "http://localhost:11434"},
     {"CHAT_MODEL": "openai/qwen3", "OPENAI_API_KEY": "not-needed", "OPENAI_API_BASE": "http://localhost:11434/v1"}),
])
def test_rd_agent_asks_every_provider_at_its_own_address(monkeypatch, given, expected):
    config = _load(AGENTS_DIR / "rdagents" / "config.py", "fincept_rdagents_config")
    env = {"OPENAI_API_BASE": "https://left.over/v1"}
    monkeypatch.setattr(config.os, "environ", env)
    config.apply_llm_config({"llm_api_key": "k", **given})
    names = ("CHAT_MODEL", "OPENAI_API_KEY", "OPENAI_API_BASE", "ANTHROPIC_API_KEY", "GEMINI_API_KEY")
    seen = {k: v for k, v in env.items() if k in names}
    if given["llm_provider"] in ("anthropic", "gemini"):
        seen.pop("OPENAI_API_BASE", None)                # not read for them
    assert seen == expected


def test_rd_agent_keeps_an_exported_limit(monkeypatch):
    config = _load(AGENTS_DIR / "rdagents" / "config.py", "fincept_rdagents_config")
    env = {"CHAT_MAX_TOKENS": "9000"}
    monkeypatch.setattr(config.os, "environ", env)
    config.apply_llm_config({"llm_provider": "anthropic", "llm_api_key": "k", "llm_model": "claude-opus-5-6"})
    assert env["CHAT_MAX_TOKENS"] == "9000"
