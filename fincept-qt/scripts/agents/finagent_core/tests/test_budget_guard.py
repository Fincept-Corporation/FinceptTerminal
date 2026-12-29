"""The dollar budget of an agentic task: the provider's own price per model
request, "not known" instead of a guess, and the cap the user chose."""
import json
from types import SimpleNamespace
from unittest.mock import patch

import pytest

from finagent_core.agentic.budget import MAX_COST_ENV, BudgetGuard

M = 1_000_000


@pytest.fixture(autouse=True)
def _no_setting(monkeypatch):
    monkeypatch.delenv(MAX_COST_ENV, raising=False)


def guard(provider="openai", model="gpt-4o", base_url=None, **config):
    return BudgetGuard.from_config({"model": {"provider": provider, "model_id": model, "base_url": base_url}, **config})


def usage(prompt=0, reply=0, **more):
    return SimpleNamespace(input_tokens=prompt, output_tokens=reply, **more)


def run(prompt=0, reply=0, requests=(), model=None, content="", **more):
    """One agent run as agno returns it: the totals, and a message per model request."""
    messages = [SimpleNamespace(role="user", metrics=usage(), from_history=False)]
    messages += [SimpleNamespace(role="assistant", metrics=usage(p, r), from_history=False) for p, r in requests]
    return SimpleNamespace(metrics=usage(prompt, reply, **more), messages=messages, model=model, content=content)


def test_a_mini_model_is_not_priced_as_its_big_namesake():
    g = guard(model="gpt-4o-mini", budget={"max_tokens": M})
    g.record_llm_call("q", run(2 * M, M // 10))
    assert g.cost_used == pytest.approx(0.30 + 0.06)  # it used to cost $6 here and stop the task
    assert g.breach() == "tokens"
    assert g.cost_known


def test_current_claude_is_priced():
    g = guard("anthropic", "claude-sonnet-5", budget={"max_cost_usd": 5})
    g.record_llm_call("q", run(M, M // 10))
    assert g.cost_used == pytest.approx(2 + 1)
    assert g.breach() is None
    g.record_llm_call("q", run(M, 0))
    assert g.breach() == "cost"  # 5 of 5 dollars


@pytest.mark.parametrize("provider,model,base_url", [
    ("openai", "gpt-next", None),
    ("fincept", "MiniMax-M2.7", None),
    ("anthropic", "claude-opus-5-6", "https://gateway.example.com/v1"),
    ("", "", None),
])
def test_an_unknown_price_is_not_guessed(provider, model, base_url):
    g = guard(provider, model, base_url, budget={"max_tokens": M})
    g.record_llm_call("q", run(400_000, 400_000))
    shot = g.snapshot()
    assert shot["cost_known"] is False and shot["cost_used"] == 0
    assert g.breach() is None          # no dollars to compare with the cap
    g.record_llm_call("q", run(200_000, 0))
    assert g.breach() == "tokens"      # the other caps still hold


def test_a_local_model_is_known_to_cost_nothing():
    g = guard("ollama", "llama3.3", "http://localhost:11434")
    g.record_llm_call("q", run(5000, 500))
    g.record_llm_call("q", SimpleNamespace(content="no usage reported"))
    assert g.cost_known and g.cost_used == 0


def test_long_prompt_price_depends_on_each_request_not_on_their_sum():
    # gpt-6.2-sol costs twice as much beyond 272K prompt tokens
    rounds = [(100_000, 1000)] * 4
    g = guard(model="gpt-6.2-sol")
    g.record_llm_call("q", run(400_000, 4000, rounds))
    assert g.cost_used == pytest.approx(0.4 * 2 + 0.004 * 10)
    g = guard(model="gpt-6.2-sol")
    g.record_llm_call("q", run(300_000, 1000, [(300_000, 1000)]))
    assert g.cost_used == pytest.approx(0.3 * 4 + 0.001 * 15)


def test_requests_without_a_message_are_still_paid():
    g = guard(model="gpt-6.2-sol")
    g.record_llm_call("q", run(150_000, 3000, [(100_000, 1000)]))
    assert g.tokens_used == 153_000
    assert g.cost_used == pytest.approx(0.15 * 2 + 0.003 * 10)


def test_messages_from_an_earlier_run_are_not_paid_twice():
    r = run(1000, 100, [(1000, 100)])
    r.messages.insert(0, SimpleNamespace(role="assistant", metrics=usage(900_000, 9000), from_history=True))
    g = guard(model="gpt-4o")
    g.record_llm_call("q", r)
    assert g.cost_used == pytest.approx(0.001 * 2.5 + 0.0001 * 10)


def test_a_reported_cost_beats_the_price_list():
    g = guard("openrouter", "x/y")
    g.record_llm_call("q", run(1000, 100, cost=0.0123))
    g.record_llm_call("q", run(1000, 100, cost=0.0))  # a free model reports zero
    assert g.cost_known and g.cost_used == pytest.approx(0.0123)


def test_thinking_and_cached_tokens_are_billed():
    g = guard("gemini", "gemini-3.1-pro-preview")
    g.record_llm_call("q", run(1000, 100, reasoning_tokens=900))
    assert g.tokens_used == 2000
    assert g.cost_used == pytest.approx(0.001 * 2 + 0.001 * 12)
    g = guard("anthropic", "claude-opus-5-6")
    g.record_llm_call("q", run(1000, 100, cache_read_tokens=5000, cache_write_tokens=2000))
    assert g.tokens_used == 8100
    assert g.cost_used == pytest.approx((1000 * 4 + 5000 * 0.20 + 2000 * 5 + 100 * 20) / 1e6)
    g = guard("openai", "gpt-6.2-sol")  # both are part of the totals there
    g.record_llm_call("q", run(1000, 100, cache_read_tokens=800, reasoning_tokens=60))
    assert g.tokens_used == 1100
    assert g.cost_used == pytest.approx((200 * 2 + 800 * 0.10 + 100 * 10) / 1e6)


def test_groks_thinking_is_only_in_the_total():
    g = guard("xai", "grok-4.3")
    g.record_llm_call("q", run(32, 9, total_tokens=151, reasoning_tokens=110))  # the example of its documentation
    assert g.tokens_used == 151
    assert g.cost_used == pytest.approx((32 * 1.25 + 119 * 2.5) / 1e6)


def test_an_estimate_is_only_a_lower_bound():
    g = guard()
    g.record_llm_call("x" * 4000, SimpleNamespace(content="y" * 400, metrics=None))
    assert g.tokens_used == 1100
    assert g.cost_used == pytest.approx(0.001 * 2.5 + 0.0001 * 10)
    assert not g.cost_known


def test_the_critic_is_priced_as_the_model_it_is():
    config = {"agentic": {"distill_model": {"provider": "openai", "model_id": "gpt-4o-mini"}}}
    g = guard("anthropic", "claude-opus-5-6", **config)
    g.record_llm_call("q", run(M // 2, 0, model="gpt-4o-mini"))
    assert g.cost_used == pytest.approx(0.075) and g.cost_known
    g.record_llm_call("q", run(1000, 0, model="something-else"))  # its provider is not known
    assert g.cost_used == pytest.approx(0.075) and not g.cost_known


def test_a_model_the_registry_chose_is_priced():
    g = guard("anthropic", "")
    g.record_llm_call("q", run(M // 10, 0, model="claude-opus-5-6"))
    assert g.cost_used == pytest.approx(0.4) and g.cost_known


# ── the cap ────────────────────────────────────────────────────────────────

def test_the_users_cap_applies_unless_the_task_has_its_own(monkeypatch):
    assert guard().max_cost_usd == 25.0
    monkeypatch.setenv(MAX_COST_ENV, "12.50")
    assert guard().max_cost_usd == 12.5
    assert guard(budget={"max_steps": 6}).max_cost_usd == 12.5
    assert guard(budget={"max_cost_usd": None}).max_cost_usd == 12.5
    assert guard(budget={"max_cost_usd": 0.5}).max_cost_usd == 0.5


@pytest.mark.parametrize("value", ["", "abc", "0", "-3", "nan", "inf"])
def test_a_broken_setting_keeps_the_default_cap(monkeypatch, value):
    monkeypatch.setenv(MAX_COST_ENV, value)
    assert guard().max_cost_usd == 25.0


def test_the_default_caps_leave_room_for_a_big_task():
    g = guard(model="gpt-4o")
    for _ in range(100):  # a hundred steps of 50,000 tokens each
        g.record_llm_call("q", run(45_000, 5_000))
        g.record_step()
    assert g.breach() is None and g.cost_used > 16


# ── a whole task ───────────────────────────────────────────────────────────

PLAN = json.dumps({"name": "Plan", "steps": [{"id": "s1", "name": "Look up", "query": "look up"}]})
NEW_PLAN_NEEDED = "WAIT — the plan is wrong. We need different steps instead."


def drive(tmp_path, monkeypatch, answers, **budget):
    """One task on the real runner and planner. `answers` = (text, prompt tokens, reply tokens) of
    each model call, in order."""
    from finagent_core.agentic.runner import AgenticRunner
    monkeypatch.setenv("FINAGENT_DATA_DIR", str(tmp_path / "finagent"))
    monkeypatch.setenv("FINCEPT_AGENT_DATA_DIR", str(tmp_path / "agents"))
    runs = iter([SimpleNamespace(status=SimpleNamespace(value="COMPLETED"), content=text, model="gpt-4o",
                                 messages=[], metrics=usage(prompt, reply)) for text, prompt, reply in answers])
    events = []
    runner = AgenticRunner(api_keys={}, db_path=str(tmp_path / "tasks.db"),
                           emit=lambda kind, payload: events.append((kind, payload)))
    config = {"model": {"provider": "openai", "model_id": "gpt-4o"}, "budget": budget,
              "agentic": {"distill_skills": False}}
    with patch("finagent_core.core_agent.CoreAgent.run", side_effect=lambda *_a, **_k: next(runs)):
        return runner.start_task("Value my largest holding.", config), events


def test_every_model_call_of_a_task_is_counted(tmp_path, monkeypatch):
    result, events = drive(tmp_path, monkeypatch, [
        (PLAN, 100_000, 10_000),                                     # $0.35
        (NEW_PLAN_NEEDED, 200_000, 0),                               # $0.50
        (PLAN, 100_000, 10_000),                                     # $0.35
        ("Too short to be sure.", 200_000, 0),                       # $0.50
        ('{"decision": "continue", "reason": "fine"}', 40_000, 0),   # $0.10, the review of that step
        ("The final answer.", 0, 20_000),                            # $0.20
    ])
    assert result["response"] == "The final answer."
    assert result["budget"]["cost_used"] == pytest.approx(2.00) and result["budget"]["cost_known"]
    assert result["budget"]["tokens_used"] == 680_000
    assert [p["budget"]["cost_used"] for k, p in events if k == "step_start"] == pytest.approx([0.35, 1.20])
    assert dict(events)["done"]["budget"]["cost_used"] == pytest.approx(2.00)  # what the terminal shows at the end


@pytest.mark.parametrize("plan", [PLAN, "Sure! First I would look it up."])
def test_a_plan_over_the_cap_stops_the_task_before_its_first_step(tmp_path, monkeypatch, plan):
    _, events = drive(tmp_path, monkeypatch, [(plan, 100_000, 10_000)], max_cost_usd=0.30)
    kinds = [k for k, _ in events]
    assert kinds[-1] == "budget_stop" and "step_start" not in kinds
    assert events[-1][1]["breach"] == "cost"


STEP = ("Too short to be sure.", 200, 19)
REVIEW = ('{"decision": "continue", "reason": "fine"}', 324, 17)
REVIEW_REPLAN = ('{"decision": "replan", "reason": "wrong source"}', 324, 17)
FINAL = ("The final answer.", 256, 49)


@pytest.mark.parametrize("max_tokens,answers,used", [
    (500, [(PLAN, 231, 64), STEP], 514),                     # not reviewed
    (800, [(PLAN, 231, 64), STEP, REVIEW], 855),             # reviewed, not answered
    (800, [(PLAN, 231, 64), STEP, REVIEW_REPLAN], 855),      # not planned again
])
def test_a_reached_cap_stops_before_the_next_model_call(tmp_path, monkeypatch, max_tokens, answers, used):
    """Issue #447: only the start of a step looked at the budget."""
    # A call beyond `answers` would end the task with an "error" event.
    result, events = drive(tmp_path, monkeypatch, answers, max_tokens=max_tokens)
    kind, payload = events[-1]
    assert kind == "budget_stop" and payload["breach"] == "tokens" and payload["at_step"] == 1
    assert result["success"] is False and result["budget"]["tokens_used"] == used
    assert payload["budget"] == result["budget"]


def test_an_answer_that_crosses_the_cap_is_kept(tmp_path, monkeypatch):
    result, events = drive(tmp_path, monkeypatch, [(PLAN, 231, 64), STEP, REVIEW, FINAL], max_tokens=900)
    assert result["success"] is True and result["response"] == "The final answer."
    assert result["budget"]["tokens_used"] == 1160 and events[-1][0] == "done"


def test_the_last_allowed_step_is_still_reviewed_and_answered(tmp_path, monkeypatch):
    result, _ = drive(tmp_path, monkeypatch, [(PLAN, 231, 64), STEP, REVIEW, FINAL], max_steps=1)
    assert result["success"] is True and result["budget"]["steps_used"] == 1


def test_a_stopped_task_can_be_resumed_to_its_answer(tmp_path, monkeypatch):
    from finagent_core.agentic.runner import AgenticRunner
    result, _ = drive(tmp_path, monkeypatch, [(PLAN, 231, 64), STEP], max_tokens=500)
    runner = AgenticRunner(api_keys={}, db_path=str(tmp_path / "tasks.db"))
    task = runner.state_mgr.get_task(result["task_id"])
    assert task["status"] == "failed_budget" and len(task["steps"]) == 1
    final = SimpleNamespace(status=SimpleNamespace(value="COMPLETED"), content=FINAL[0], model="gpt-4o",
                            messages=[], metrics=usage(*FINAL[1:]))
    with patch("finagent_core.core_agent.CoreAgent.run", return_value=final) as run:
        resumed = runner.resume_task(result["task_id"])
    assert resumed["response"] == "The final answer." and run.call_count == 1  # the step is not paid for twice


def test_the_critic_hands_over_its_model_calls():
    from finagent_core.agentic.reflector import Reflector
    config = {"model": {"provider": "anthropic", "model_id": "claude-opus-5-6"},
              "agentic": {"reflector_model": {"provider": "openai", "model_id": "gpt-4o-mini"}}}
    g = BudgetGuard.from_config(config)
    verdict = SimpleNamespace(status=SimpleNamespace(value="COMPLETED"), model="gpt-4o-mini", messages=[],
                              content='{"decision": "continue", "reason": "fine"}', metrics=usage(M // 2, 0))
    with patch("finagent_core.core_agent.CoreAgent.run", return_value=verdict):
        decision = Reflector(api_keys={}, on_run=g.record_llm_call).assess(
            query="q", plan={}, step={}, step_result={"response": "Too short to be sure."}, prior_results=[],
            config=config, budget_snapshot=g.snapshot())
    assert decision.source == "llm-critic" and decision.reason == "fine"
    assert g.cost_used == pytest.approx(0.075) and g.cost_known


def test_snapshot_keys():
    """The terminal reads these (AgenticTasksPanel, LocalAgentPort.h)."""
    assert set(guard().snapshot()) == {"tokens_used", "max_tokens", "cost_used", "cost_known", "max_cost_usd",
                                       "wall_s", "max_wall_s", "steps_used", "max_steps"}


def test_with_the_real_agent_library():
    """The shapes above are agno's own."""
    pytest.importorskip("agno")
    from agno.metrics import MessageMetrics, RunMetrics
    from agno.models.message import Message
    from agno.run.agent import RunOutput
    old = Message(role="assistant", content="before", metrics=MessageMetrics(input_tokens=10**6), from_history=True)
    first = Message(role="assistant", content="", metrics=MessageMetrics(input_tokens=200_000, output_tokens=10))
    last = Message(role="assistant", content="done", metrics=MessageMetrics(input_tokens=200_000, output_tokens=90))
    out = RunOutput(content="done", model="gpt-6.2-sol", messages=[old, Message(role="user", content="q"), first, last],
                    metrics=RunMetrics(input_tokens=400_000, output_tokens=100))
    g = guard(model="gpt-6.2-sol")
    g.record_llm_call("q", out)
    assert g.tokens_used == 400_100
    assert g.cost_used == pytest.approx(0.4 * 2 + 0.0001 * 10) and g.cost_known


# ── the cost hook uses the same prices ─────────────────────────────────────

def test_cost_hook():
    from finagent_core.modules.hooks_module import CostTrackingHook
    hook = CostTrackingHook(budget_limit=1.0)
    call = {"usage": {"input_tokens": M, "output_tokens": M}, "provider": "openai", "model": "gpt-4o-mini"}
    assert hook.execute(None, call).success
    assert hook.get_total_cost() == pytest.approx(0.75)
    assert hook.execute(None, {**call, "model": "gpt-next"}).success
    summary = hook.get_usage_summary()
    assert summary["total_cost"] == pytest.approx(0.75) and summary["unpriced_requests"] == 1
    assert not hook.execute(None, call).success  # 1.50 of 1.00
