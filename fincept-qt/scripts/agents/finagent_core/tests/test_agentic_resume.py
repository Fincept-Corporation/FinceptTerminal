"""
Resuming an agentic task after a clarifying question (issues #430 and #432).

The model is scripted (CoreAgent.run is patched); the runner, the structural
reflector and the SQLite task store are the real ones. No network, no LLM.
"""
import json
import sqlite3
from types import SimpleNamespace
from unittest.mock import patch

import pytest

from finagent_core.agentic.runner import AgenticRunner

ASK = "Could you please clarify which ticker to research?"
REPLAN = "WAIT — the plan is wrong. We need different steps instead."
DONE = "Finished. " + "Revenue, margins and valuation were reviewed in detail. " * 8
CONFIG = {"agentic": {"distill_skills": False}}
SYNTHESIS = "Synthesize all of the above"


@pytest.fixture(autouse=True)
def _isolated_data(monkeypatch, tmp_path):
    monkeypatch.setenv("FINAGENT_DATA_DIR", str(tmp_path / "finagent"))
    monkeypatch.setenv("FINCEPT_AGENT_DATA_DIR", str(tmp_path / "agents"))


def _plan(*names):
    return {"id": "p", "name": "Plan", "description": "", "steps": [
        {"id": n, "name": n, "step_type": "agent", "config": {"query": n}} for n in names]}


class Model:
    """Scripted CoreAgent.run: step replies by step name, everything else is DONE."""

    def __init__(self, plans, replies, fail_on=None):
        self.plans = list(plans)
        self.replies = replies
        self.fail_on = fail_on  # prompts containing this text fail once
        self.prompts = []

    def plan(self, *_args, **_kwargs):
        return {"success": True, "plan": self.plans.pop(0)}

    def run(self, prompt, _config=None, **_kwargs):
        self.prompts.append(prompt)
        if self.fail_on and self.fail_on in prompt:
            self.fail_on = None
            return SimpleNamespace(status=SimpleNamespace(value="ERROR"), content="provider down")
        text = next((r for name, r in self.replies.items() if f": {name}\n" in prompt and "Current step" in prompt),
                    DONE)
        return SimpleNamespace(status=SimpleNamespace(value="COMPLETED"), content=text)

    def steps(self):
        return [p for p in self.prompts if "Current step" in p]

    def synthesis(self):
        return [p for p in self.prompts if SYNTHESIS in p]


@pytest.fixture
def drive(tmp_path):
    db = str(tmp_path / "tasks.db")

    def call(model, action):
        """Run `action` on a fresh runner — a new process in the terminal."""
        with patch("finagent_core.execution_planner.generate_dynamic_plan", side_effect=model.plan), \
             patch("finagent_core.core_agent.CoreAgent.run", side_effect=model.run):
            return action(AgenticRunner(api_keys={}, db_path=db))

    call.db = db
    return call


def _start(goal="Value my largest holding."):
    return lambda r: r.start_task(goal, CONFIG)


def _reply(task_id, answer):
    def action(r):
        r.state_mgr.save_answer(task_id, answer)
        return r.resume_task(task_id)
    return action


def _row(db, task_id):
    with sqlite3.connect(db) as c:
        c.row_factory = sqlite3.Row
        return dict(c.execute("SELECT * FROM agent_tasks WHERE id=?", (task_id,)).fetchone())


def test_replanned_task_resumes_at_its_next_step(drive):
    # One checkpoint of the first plan + one of the replacement: the second plan
    # looked exhausted on resume and BUILD_REPORT never ran (#430).
    model = Model([_plan("INITIAL_RESEARCH"), _plan("CHECK_TICKER", "BUILD_REPORT")],
                  {"INITIAL_RESEARCH": REPLAN, "CHECK_TICKER": ASK})
    first = drive(model, _start())
    assert first["paused_for_input"] is True and len(model.steps()) == 2

    result = drive(model, _reply(first["task_id"], "NVDA"))
    steps = model.steps()
    assert result["success"] is True and len(steps) == 3
    assert "BUILD_REPORT" in steps[2] and "NVDA" in steps[2]
    row = _row(drive.db, first["task_id"])
    assert row["status"] == "completed" and len(json.loads(row["steps_json"])) == 3


def test_second_replan_moves_the_offset(drive):
    model = Model([_plan("A"), _plan("B", "UNUSED"), _plan("C", "D")], {"A": REPLAN, "B": REPLAN, "C": ASK})
    first = drive(model, _start())
    result = drive(model, _reply(first["task_id"], "NVDA"))
    assert result["success"] is True
    assert [n for p in model.steps() for n in "ABCD" if f": {n}\n" in p] == ["A", "B", "C", "D"]


def test_plan_saved_before_the_offset_existed_still_resumes(drive):
    model = Model([_plan("FIRST", "SECOND")], {"FIRST": ASK})
    first = drive(model, _start())
    assert "checkpoint_offset" not in json.loads(_row(drive.db, first["task_id"])["plan_json"])
    drive(model, _reply(first["task_id"], "NVDA"))
    assert len(model.steps()) == 2 and "SECOND" in model.steps()[1]


def test_reply_to_the_last_step_reaches_synthesis(drive):
    model = Model([_plan("ONLY")], {"ONLY": ASK})
    first = drive(model, _start())
    result = drive(model, _reply(first["task_id"], "NVDA"))
    assert result["success"] is True and len(model.steps()) == 1
    assert len(model.synthesis()) == 1 and "NVDA" in model.synthesis()[0]
    assert _row(drive.db, first["task_id"])["query"] == "Value my largest holding."


def test_reply_used_by_a_step_is_not_repeated_in_synthesis(drive):
    model = Model([_plan("FIRST", "SECOND")], {"FIRST": ASK})
    first = drive(model, _start())
    drive(model, _reply(first["task_id"], "NVDA"))
    assert "NVDA" in model.steps()[1] and "NVDA" not in model.synthesis()[0]


@pytest.mark.parametrize("names,fail_on,used_in", [
    (("ONLY",), SYNTHESIS, "synthesis"),
    (("ONLY", "SECOND"), ": SECOND\n", "steps"),
])
def test_reply_survives_a_failed_resume(drive, names, fail_on, used_in):
    # The reply is cleared from the DB when a resume starts; a resume that failed
    # before using it lost it, and the next one completed without it.
    model = Model([_plan(*names)], {"ONLY": ASK})
    first = drive(model, _start())
    model.fail_on = fail_on
    failed = drive(model, _reply(first["task_id"], "NVDA"))
    assert failed["success"] is False and _row(drive.db, first["task_id"])["pending_answer"] == "NVDA"

    result = drive(model, lambda r: r.resume_task(first["task_id"]))
    assert result["success"] is True and "NVDA" in getattr(model, used_in)()[-1]
    assert _row(drive.db, first["task_id"])["pending_answer"] is None
