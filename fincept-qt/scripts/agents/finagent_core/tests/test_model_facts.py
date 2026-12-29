"""What a model accepts and costs: known models by the provider's documentation,
everything else unknown instead of guessed."""
import json
import os
import re
from datetime import datetime
from pathlib import Path

import pytest

from finagent_core import model_facts as facts


def _cases(name):
    with open(Path(__file__).with_name(name), encoding="utf-8") as f:
        return json.load(f)


@pytest.mark.parametrize("case", _cases("temperature_cases.json"), ids=lambda c: c["provider"] + "/" + c["model"])
def test_accepts_temperature(case):
    """tests/tst_model_catalog.cpp holds the terminal's chat to the same cases."""
    assert facts.accepts_temperature(case["provider"], case["model"]) is case["takes"]


@pytest.mark.parametrize("case", _cases("temperature_scale_cases.json"),
                         ids=lambda c: f"{c['provider']}/{c['model']} {c['wanted']}")
def test_a_temperature_stays_on_the_providers_scale(case):
    """tests/tst_model_catalog.cpp reads the same cases."""
    assert facts.temperature_to_send(case["provider"], case["model"], case["wanted"]) == case["sent"]


@pytest.mark.parametrize("provider,model,expected", [
    # the names only the agents use: other clouds, other spellings of a provider
    ("claude", "claude-opus-5-6", False),
    ("aws", "us.anthropic.claude-sonnet-4-5-20250929-v1:0", True),
    ("aws", "global.anthropic.claude-opus-5-6", False),
    ("azure", "gpt-35-turbo", True),
    ("vertexai", "gemini-4-neon", False),
    ("fincept", "claude-opus-5-6", True),              # Fincept's own API decides, not the model
    ("mistral", "mistral-large-latest", True),
    ("qwen", "qwen3.7-plus", True),                    # the name in Settings
    (None, None, None),
])
def test_accepts_temperature_by_other_names(provider, model, expected):
    assert facts.accepts_temperature(provider, model) is expected


def test_temperature_is_never_sent_to_a_model_that_refuses_it():
    for wanted in (0, 0.0, 0.2, 0.7, 1.0, 2):
        assert facts.temperature_to_send("anthropic", "claude-opus-5-6", wanted) is None
        assert facts.temperature_to_send("openai", "gpt-6.2-sol", wanted) is None


def test_temperature_of_an_unknown_model_follows_the_user():
    # 0.7 is what the terminal stores when nobody chose: not a wish
    assert facts.temperature_to_send("novita", "their-model", 0.7) is None
    assert facts.temperature_to_send("novita", "their-model", 0.2) == 0.2
    assert facts.temperature_to_send("novita", "their-model", 0) == 0   # 0 is a wish
    assert facts.temperature_to_send("gemini", "gemini-3.1-pro-preview", 0.7) is None  # "keep defaults"
    assert facts.temperature_to_send("openai", "gpt-4o", 0.7) == 0.7     # known to accept
    assert facts.temperature_to_send("openai", "gpt-4o", 1.8) == 1.8
    assert facts.temperature_to_send("anthropic", "claude-opus-4-6", 1.8) == 1.0  # the end of its scale


@pytest.mark.parametrize("wanted", [None, "0.3", True, [], {}])
def test_temperature_that_is_no_number_is_left_out(wanted):
    assert facts.temperature_to_send("openai", "gpt-4o", wanted) is None


@pytest.mark.parametrize("provider,model,user,expected", [
    ("anthropic", "claude-opus-5-6", 60000, 60000),
    ("anthropic", "claude-haiku-4-5", 100000, 64000),        # lowered to what the model can do
    ("anthropic", "claude-next", 200000, 200000),            # unknown model: the user knows better
    ("openai", "gpt-6.2-sol", 256, 256),
    ("fincept", "whatever", 50000, 8192),
    # nothing set
    ("anthropic", "claude-opus-5-6", None, 20000),
    ("anthropic", "claude-next", 0, 20000),
    ("fincept", "whatever", None, 4096),
    ("deepseek", "deepseek-flash", None, 65536),
    ("deepseek", "deepseek-next", None, None),
    ("openrouter", "x-ai/grok-4.7", None, 16384),
    ("openai", "gpt-6.2-sol", None, None),
    ("gemini", "gemini-3.8-flash", None, None),
    ("groq", "openai/gpt-oss-120b", None, None),
    ("somebody", "their-model", None, None),
    # no usable number
    ("openai", "gpt-4o", -5, None),
    ("openai", "gpt-4o", 0, None),
    ("openai", "gpt-4o", True, None),
    ("openai", "gpt-4o", "4096", None),
])
def test_reply_limit(provider, model, user, expected):
    assert facts.reply_limit(provider, model, user) == expected


@pytest.mark.parametrize("case", _cases("request_cost_cases.json"), ids=lambda c: c["name"])
def test_what_a_request_costs(case):
    """tests/tst_llm_cost.cpp holds the terminal's chat to the same cases."""
    at = datetime.fromisoformat(case["at"].replace("Z", "+00:00")) if "at" in case else None
    cost = facts.request_cost(case["provider"], case["model"], case["prompt"], case["reply"],
                              case.get("cache_read", 0), case.get("cache_write", 0),
                              base_url=case.get("base_url"), at=at)
    if case["usd"] is None:
        assert cost is None
    else:
        assert cost == pytest.approx(case["usd"], rel=1e-9, abs=1e-15)


def test_the_length_that_decides_the_price_can_be_another():
    # Requests without a figure of their own: many short ones are not one long one.
    assert facts.request_cost("anthropic", "claude-haiku-5-5", 300000, 0, prompt_length=0) == pytest.approx(0.03)
    assert facts.request_cost(None, None, 10, 10) is None


def test_the_price_file():
    path = os.path.join(os.path.dirname(facts.__file__), "model_prices.json")
    with open(path, encoding="utf-8") as f:
        providers = json.load(f)["providers"]
    for name, entry in providers.items():
        assert entry["host"] == facts._OFFICIAL_HOSTS[name]
        for model, tiers in entry["models"].items():
            assert model == facts.canonical_model(model), model
            limits = [t.get("up_to") for t in tiers]
            assert limits[-1] is None and None not in limits[:-1] and limits[:-1] == sorted(limits[:-1]), model
            for t in tiers:
                assert 0 < t["prompt"] <= t["reply"], model
                assert 0 < t.get("cache_read", t["prompt"]) <= t["prompt"] <= t.get("cache_write", t["prompt"]), model


def test_without_the_file_no_price_is_known(monkeypatch):
    monkeypatch.setattr(facts.json, "load", lambda f: {"providers": 5})
    assert facts._load_prices() == {}
    monkeypatch.setattr(facts, "_PRICES", {})
    assert facts.request_cost("openai", "gpt-4o", 10, 10) is None


@pytest.mark.parametrize("provider,url,expected", [
    ("anthropic", None, True),
    ("anthropic", "", True),
    ("anthropic", "https://api.anthropic.com", True),
    ("anthropic", "https://api.anthropic.com/v1/", True),
    ("anthropic", "api.anthropic.com", True),
    ("anthropic", "https://api.minimax.io/anthropic", False),
    ("anthropic", "https://api.anthropic.com.example.org/v1", False),
    ("openai", "https://api.openai.com/v1", True),
    ("openai", "https://my-proxy/v1", False),
    ("gemini", "https://generativelanguage.googleapis.com/v1beta", True),
    ("somebody", "https://somebody.example/v1", False),
])
def test_official_endpoint(provider, url, expected):
    assert facts.is_official_endpoint(provider, url) is expected


def test_provider_names():
    assert facts.normalize_provider(" Gemini ") == "google"
    assert facts.normalize_provider("Moonshot") == "kimi"
    assert facts.normalize_provider("groq") == "groq"
    assert facts.normalize_provider(None) == ""


def test_reply_caps_match_the_terminals_own_table():
    """src/services/llm/ModelCatalog.cpp holds the same limits for AI Chat."""
    source = Path(__file__).resolve().parents[4] / "src" / "services" / "llm" / "ModelCatalog.cpp"
    if not source.exists():
        pytest.skip("the C++ sources are not next to the scripts")
    rows = re.findall(r'\{"([a-z]+)", "([^"]+)", (\d+),', source.read_text(encoding="utf-8"))
    assert len(rows) > 30
    # 0 = the terminal knows the model but not its limit
    cpp = {(facts.normalize_provider(p), facts.canonical_model(m)): int(cap) for p, m, cap in rows if int(cap)}
    py = {(p, m): cap for p, table in facts._OUTPUT_CAPS.items() for m, cap in table.items()}
    assert py == cpp
