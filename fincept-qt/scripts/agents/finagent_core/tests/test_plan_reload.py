"""
Passing the JSON result of execute_plan back to execute_plan (issue #446).

Finished steps are not run again, so their result / error has to survive the
reload, and the plan status has to follow from the steps. No network, no LLM.
"""
import json
from types import SimpleNamespace
from unittest.mock import patch

import pytest

from finagent_core.execution_planner import execute_plan

NO_QUERY = "agent step has no query"


@pytest.fixture(autouse=True)
def _isolated_data(monkeypatch, tmp_path):
    monkeypatch.setenv("FINAGENT_DATA_DIR", str(tmp_path / "finagent"))
    monkeypatch.setenv("FINCEPT_AGENT_DATA_DIR", str(tmp_path / "agents"))


def _checkpoint(step_id, *deps):
    return {"id": step_id, "name": step_id, "step_type": "checkpoint",
            "config": {"save_keys": ["price"]}, "dependencies": list(deps)}


def _agent(step_id, query, *deps):
    return {"id": step_id, "name": step_id, "step_type": "agent",
            "config": {"query": query}, "dependencies": list(deps)}


def _plan(*steps, **context):
    return {"id": "p", "name": "Plan", "context": context, "steps": list(steps)}


def _run(plan):
    """execute_plan, with its answer sent through JSON as a caller would store it."""
    return json.loads(json.dumps(execute_plan(plan)))


def _answers(*texts):
    """Patch the model: one scripted answer per agent step; an exception is raised."""
    replies = [t if isinstance(t, Exception)
               else SimpleNamespace(status=SimpleNamespace(value="COMPLETED"), content=t) for t in texts]
    return patch("finagent_core.core_agent.CoreAgent.run", side_effect=replies)


def test_reload_of_a_finished_plan_changes_nothing():
    first = _run(_plan(_checkpoint("a"), _checkpoint("b", "a"), price=100))
    assert first["status"] == "completed"
    assert _run(first) == first


def test_completed_result_survives_when_a_step_is_appended():
    saved = _run(_plan(_checkpoint("a"), price=100))
    saved["context"]["price"] = 101
    saved["steps"].append(_checkpoint("b", "a"))
    again = _run(saved)
    assert [s["result"] for s in again["steps"]] == [{"price": 100}, {"price": 101}]
    assert again["context"]["a_result"] == {"price": 100}
    assert again["status"] == "completed"


def test_failed_plan_keeps_its_error_and_status():
    failed = _run(_plan(_agent("s", ""), _checkpoint("after", "s")))
    assert failed["status"] == "failed" and failed["steps"][0]["error"] == NO_QUERY
    assert _run(failed) == failed


def test_failed_child_of_a_parallel_step_fails_the_plan():
    parallel = {"id": "all", "name": "all", "step_type": "parallel", "config": {"parallel_steps": ["s"]}}
    # "s" waits for "all", so only the parallel step runs it.
    out = _run(_plan(parallel, _agent("s", "", "all")))
    assert [s["status"] for s in out["steps"]] == ["completed", "failed"]
    assert out["has_failed"] is True and out["status"] == "failed"


def test_retry_that_succeeds_drops_the_old_error():
    saved = _run(_plan(_agent("s", "")))
    saved["steps"][0].update(status="pending", config={"query": "q"})
    with _answers("fine"):
        out = _run(saved)
    step = out["steps"][0]
    assert (step["status"], step["result"], step["error"]) == ("completed", "fine", None)
    assert out["status"] == "completed" and out["has_failed"] is False


def test_rerun_that_fails_drops_the_old_result():
    from finagent_core.execution_planner import ExecutionPlanner, PlanBuilder
    builder = PlanBuilder("p", "Plan")
    step_id = builder.add_agent_step("Ask", "q")
    planner = ExecutionPlanner()
    with _answers("fine", RuntimeError("provider down")):
        assert planner.execute_plan(builder.build())["steps"][0]["result"] == "fine"
        step = planner.execute_step("p", step_id)["step"]
    assert (step["status"], step["result"], step["error"]) == ("failed", None, "provider down")


def test_outcome_of_a_step_that_has_not_run_is_ignored():
    # "b" can never run (its dependency does not exist): a leftover result on a
    # pending step must not be reported as if the step had produced it.
    stale = {**_checkpoint("b", "missing"), "status": "pending", "result": {"price": 1}, "error": "old"}
    step = _run(_plan(stale, price=100))["steps"][0]
    assert (step["status"], step["result"], step["error"]) == ("pending", None, None)
