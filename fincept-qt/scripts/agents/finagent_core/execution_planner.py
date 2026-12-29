"""
ExecutionPlanner - Multi-step task planning for complex operations

Plans and orchestrates multi-step tasks with dependency management.
Similar to ValueCell's task planning capabilities.
"""

from typing import Dict, Any, Optional, List, Callable, Union
from dataclasses import dataclass, field
from enum import Enum
import ast
import logging
import json

logger = logging.getLogger(__name__)


# ── Condition sandbox ────────────────────────────────────────────────────────
# Branch conditions come from a plan built by an LLM, and the plan context is
# interpolated into them before evaluation. eval() with {"__builtins__": {}}
# does not contain that: `().__class__.__mro__[1].__subclasses__()` reaches the
# whole class hierarchy and from there os/subprocess, so a poisoned plan (or
# poisoned tool output interpolated into one) is arbitrary code execution.
#
# Conditions only ever need comparisons, boolean logic and arithmetic over
# context values, so the grammar is restricted to exactly that. Attribute
# access and calls are not in the allowlist, which removes the escape entirely
# rather than trying to blocklist its spellings.
_CONDITION_ALLOWED_NODES = (
    ast.Expression, ast.BoolOp, ast.UnaryOp, ast.Compare, ast.BinOp,
    ast.Name, ast.Load, ast.Constant, ast.List, ast.Tuple,
    ast.And, ast.Or, ast.Not, ast.USub, ast.UAdd,
    ast.Add, ast.Sub, ast.Mult, ast.Div, ast.FloorDiv, ast.Mod,
    ast.Eq, ast.NotEq, ast.Lt, ast.LtE, ast.Gt, ast.GtE,
    ast.In, ast.NotIn, ast.Is, ast.IsNot,
)


def _safe_eval_condition(condition: str, context: Dict[str, Any]) -> bool:
    """Evaluate a branch condition under a restricted grammar.

    Returns False for anything that fails to parse, uses disallowed syntax, or
    raises — the same failure behaviour the previous bare eval() had.
    """
    if not condition or not condition.strip():
        return False
    try:
        tree = ast.parse(condition, mode="eval")
    except SyntaxError:
        logger.warning("Condition rejected (syntax): %r", condition)
        return False

    for node in ast.walk(tree):
        if not isinstance(node, _CONDITION_ALLOWED_NODES):
            logger.warning("Condition rejected (%s not allowed): %r",
                           type(node).__name__, condition)
            return False
        if isinstance(node, ast.Name) and node.id.startswith("_"):
            logger.warning("Condition rejected (name %r): %r", node.id, condition)
            return False

    try:
        return bool(eval(compile(tree, "<condition>", "eval"),  # noqa: S307
                         {"__builtins__": {}}, context))
    except Exception as exc:
        logger.warning("Step condition could not be evaluated, step skipped error=%s", type(exc).__name__)
        return False


class StepStatus(Enum):
    """Status of a plan step"""
    PENDING = "pending"
    RUNNING = "running"
    COMPLETED = "completed"
    FAILED = "failed"
    SKIPPED = "skipped"


class StepType(Enum):
    """Type of step"""
    AGENT = "agent"           # Execute with an agent
    TOOL = "tool"             # Execute a tool directly
    CONDITION = "condition"   # Conditional branching
    PARALLEL = "parallel"     # Parallel execution
    LOOP = "loop"             # Loop execution
    WAIT = "wait"             # Wait for user input
    CHECKPOINT = "checkpoint" # Save state checkpoint


@dataclass
class PlanStep:
    """A single step in an execution plan"""
    id: str
    name: str
    step_type: StepType
    config: Dict[str, Any] = field(default_factory=dict)
    dependencies: List[str] = field(default_factory=list)
    status: StepStatus = StepStatus.PENDING
    result: Any = None
    error: Optional[str] = None

    def to_dict(self) -> Dict[str, Any]:
        return {
            "id": self.id,
            "name": self.name,
            "step_type": self.step_type.value,
            "config": self.config,
            "dependencies": self.dependencies,
            "status": self.status.value,
            "result": self.result if isinstance(self.result, (dict, list, str, int, float, bool, type(None))) else str(self.result),
            "error": self.error
        }


@dataclass
class ExecutionPlan:
    """A complete execution plan"""
    id: str
    name: str
    description: str
    steps: List[PlanStep] = field(default_factory=list)
    context: Dict[str, Any] = field(default_factory=dict)
    status: StepStatus = StepStatus.PENDING
    current_step_index: int = 0

    def add_step(self, step: PlanStep) -> None:
        """Add a step to the plan"""
        self.steps.append(step)

    def get_ready_steps(self) -> List[PlanStep]:
        """Get steps that are ready to execute (dependencies met)"""
        completed_ids = {s.id for s in self.steps if s.status == StepStatus.COMPLETED}
        ready = []

        for step in self.steps:
            if step.status != StepStatus.PENDING:
                continue
            if all(dep in completed_ids for dep in step.dependencies):
                ready.append(step)

        return ready

    def get_step(self, step_id: str) -> Optional[PlanStep]:
        """Get step by ID"""
        for step in self.steps:
            if step.id == step_id:
                return step
        return None

    def is_complete(self) -> bool:
        """Check if plan is complete"""
        return all(s.status in (StepStatus.COMPLETED, StepStatus.SKIPPED) for s in self.steps)

    def has_failed(self) -> bool:
        """Check if any step has failed"""
        return any(s.status == StepStatus.FAILED for s in self.steps)

    def to_dict(self) -> Dict[str, Any]:
        return {
            "id": self.id,
            "name": self.name,
            "description": self.description,
            "steps": [s.to_dict() for s in self.steps],
            "context": self.context,
            "status": self.status.value,
            "current_step_index": self.current_step_index,
            "is_complete": self.is_complete(),
            "has_failed": self.has_failed()
        }


class PlanBuilder:
    """Builder for creating execution plans"""

    def __init__(self, plan_id: str, name: str, description: str = ""):
        self.plan = ExecutionPlan(
            id=plan_id,
            name=name,
            description=description
        )
        self._step_counter = 0

    def _next_id(self) -> str:
        self._step_counter += 1
        return f"step_{self._step_counter}"

    def add_agent_step(
        self,
        name: str,
        query: str,
        agent_config: Dict[str, Any] = None,
        dependencies: List[str] = None,
        step_id: str = None
    ) -> str:
        """Add an agent execution step"""
        step_id = step_id or self._next_id()
        step = PlanStep(
            id=step_id,
            name=name,
            step_type=StepType.AGENT,
            config={
                "query": query,
                "agent_config": agent_config or {}
            },
            dependencies=dependencies or []
        )
        self.plan.add_step(step)
        return step_id

    def add_tool_step(
        self,
        name: str,
        tool_name: str,
        tool_args: Dict[str, Any] = None,
        dependencies: List[str] = None,
        step_id: str = None
    ) -> str:
        """Add a tool execution step"""
        step_id = step_id or self._next_id()
        step = PlanStep(
            id=step_id,
            name=name,
            step_type=StepType.TOOL,
            config={
                "tool_name": tool_name,
                "tool_args": tool_args or {}
            },
            dependencies=dependencies or []
        )
        self.plan.add_step(step)
        return step_id

    def add_condition(
        self,
        name: str,
        condition: str,
        if_true: str,
        if_false: str,
        dependencies: List[str] = None,
        step_id: str = None
    ) -> str:
        """Add a conditional branch"""
        step_id = step_id or self._next_id()
        step = PlanStep(
            id=step_id,
            name=name,
            step_type=StepType.CONDITION,
            config={
                "condition": condition,
                "if_true": if_true,
                "if_false": if_false
            },
            dependencies=dependencies or []
        )
        self.plan.add_step(step)
        return step_id

    def add_parallel(
        self,
        name: str,
        step_ids: List[str],
        dependencies: List[str] = None,
        step_id: str = None
    ) -> str:
        """Add parallel execution of multiple steps"""
        step_id = step_id or self._next_id()
        step = PlanStep(
            id=step_id,
            name=name,
            step_type=StepType.PARALLEL,
            config={"parallel_steps": step_ids},
            dependencies=dependencies or []
        )
        self.plan.add_step(step)
        return step_id

    def add_checkpoint(
        self,
        name: str,
        save_keys: List[str] = None,
        dependencies: List[str] = None,
        step_id: str = None
    ) -> str:
        """Add a checkpoint to save state"""
        step_id = step_id or self._next_id()
        step = PlanStep(
            id=step_id,
            name=name,
            step_type=StepType.CHECKPOINT,
            config={"save_keys": save_keys or []},
            dependencies=dependencies or []
        )
        self.plan.add_step(step)
        return step_id

    def build(self) -> ExecutionPlan:
        """Build and return the plan"""
        return self.plan


class ExecutionPlanner:
    """
    Orchestrates multi-step task execution.

    Features:
    - Plan creation and management
    - Step-by-step execution
    - Dependency resolution
    - Result aggregation
    - Error handling and recovery
    """

    def __init__(
        self,
        api_keys: Optional[Dict[str, str]] = None,
        model_config: Optional[Dict[str, Any]] = None,
        run_config: Optional[Dict[str, Any]] = None,
    ):
        self.api_keys = api_keys or {}
        # This run's config: agent steps use its access to the terminal's tools.
        self.run_config = run_config or {}
        # Resolved LLM (provider/model/key) applied to agent steps that do not
        # name their own model. None keeps the old behaviour (provider guessed
        # from api_keys inside CoreAgent).
        self.model_config = model_config or None
        self.plans: Dict[str, ExecutionPlan] = {}
        self.checkpoints: Dict[str, Dict[str, Any]] = {}

    def create_plan(
        self,
        plan_id: str,
        name: str,
        description: str = ""
    ) -> PlanBuilder:
        """Create a new plan builder"""
        return PlanBuilder(plan_id, name, description)

    def register_plan(self, plan: ExecutionPlan) -> None:
        """Register a plan for execution"""
        self.plans[plan.id] = plan

    def get_plan(self, plan_id: str) -> Optional[ExecutionPlan]:
        """Get plan by ID"""
        return self.plans.get(plan_id)

    def execute_plan(
        self,
        plan: ExecutionPlan,
        initial_context: Dict[str, Any] = None
    ) -> Dict[str, Any]:
        """
        Execute a complete plan.

        Args:
            plan: The execution plan
            initial_context: Initial context data

        Returns:
            Execution results
        """
        if initial_context:
            plan.context.update(initial_context)

        plan.status = StepStatus.RUNNING
        self.register_plan(plan)

        while not plan.is_complete() and not plan.has_failed():
            ready_steps = plan.get_ready_steps()

            if not ready_steps:
                # Deadlock detection
                logger.warning("No ready steps but plan not complete - possible deadlock")
                break

            for step in ready_steps:
                result = self._execute_step(step, plan)

                if step.status == StepStatus.FAILED:
                    break

        # From the steps, not from this run: a reloaded plan can already hold a
        # failed step, and a parallel step completes even when its child failed.
        if plan.is_complete():
            plan.status = StepStatus.COMPLETED
        elif plan.has_failed():
            plan.status = StepStatus.FAILED

        return plan.to_dict()

    def execute_step(
        self,
        plan_id: str,
        step_id: str
    ) -> Dict[str, Any]:
        """Execute a single step"""
        plan = self.get_plan(plan_id)
        if not plan:
            return {"success": False, "error": f"Plan not found: {plan_id}"}

        step = plan.get_step(step_id)
        if not step:
            return {"success": False, "error": f"Step not found: {step_id}"}

        result = self._execute_step(step, plan)
        return {
            "success": step.status == StepStatus.COMPLETED,
            "step": step.to_dict(),
            "result": result
        }

    def _execute_step(self, step: PlanStep, plan: ExecutionPlan) -> Any:
        """Execute a single step based on its type"""
        step.status = StepStatus.RUNNING
        # A step that runs again must not keep the outcome of its previous run.
        step.result = None
        step.error = None

        try:
            if step.step_type == StepType.AGENT:
                result = self._execute_agent_step(step, plan)
            elif step.step_type == StepType.TOOL:
                result = self._execute_tool_step(step, plan)
            elif step.step_type == StepType.CONDITION:
                result = self._execute_condition_step(step, plan)
            elif step.step_type == StepType.PARALLEL:
                result = self._execute_parallel_step(step, plan)
            elif step.step_type == StepType.CHECKPOINT:
                result = self._execute_checkpoint_step(step, plan)
            else:
                result = None

            step.result = result
            step.status = StepStatus.COMPLETED

            # Store result in context
            plan.context[f"{step.id}_result"] = result

            return result

        except Exception as e:
            step.status = StepStatus.FAILED
            step.error = str(e)
            logger.error(f"Step {step.id} failed: {e}")
            return None

    def _execute_agent_step(self, step: PlanStep, plan: ExecutionPlan) -> Any:
        """Execute an agent step"""
        from finagent_core.core_agent import CoreAgent

        from finagent_core.run_context import earlier_results, with_terminal_access

        query = step.config.get("query", "")
        # Copies — never mutate the plan's own step config.
        agent_config = with_terminal_access(step.config.get("agent_config") or {}, self.run_config)
        if self.model_config and not agent_config.get("model"):
            agent_config["model"] = self.model_config

        # Interpolate context into query
        asked = query
        query = self._interpolate(query, plan.context)
        if not str(query).strip():
            # A blank query would burn an LLM call on nothing; fail the step with
            # a message the planner UI shows next to it.
            raise ValueError("agent step has no query")

        # The results this step depends on. They only used to reach it through a
        # "{step_1_result}" placeholder, which no plan contains: "analyze the
        # collected data" was answered without any data.
        needed = [s for s in self._inputs_of(step, plan) if f"{{{s.id}_result}}" not in str(asked)]
        if needed:
            query = (f"{query}\n\nResults of the earlier steps this one builds on:\n\n"
                     f"{earlier_results([(s.name, s.result) for s in needed])}")

        agent = CoreAgent(api_keys=self.api_keys)
        response = agent.run(query, agent_config)
        # A failed run's content is the error text; raising marks the step
        # FAILED with that error instead of COMPLETED with the error as result.
        from finagent_core.run_errors import content_or_raise
        return content_or_raise(response, agent.get_response_content)

    @staticmethod
    def _inputs_of(step: PlanStep, plan: ExecutionPlan) -> List[PlanStep]:
        """The steps whose results `step` builds on: its dependencies, with the
        steps behind a checkpoint, branch or parallel group in place of those."""
        inputs: List[PlanStep] = []
        seen = {step.id}
        waiting = list(step.dependencies)
        while waiting:
            step_id = waiting.pop(0)
            source = plan.get_step(step_id)
            if source is None or step_id in seen:
                continue
            seen.add(step_id)
            if source.step_type in (StepType.AGENT, StepType.TOOL):
                if source.status == StepStatus.COMPLETED and source.result not in (None, ""):
                    inputs.append(source)
            else:
                waiting.extend([*(source.config.get("parallel_steps") or []), *source.dependencies])
        return inputs

    def _execute_tool_step(self, step: PlanStep, plan: ExecutionPlan) -> Any:
        """Execute a tool step"""
        tool_name = step.config.get("tool_name")
        tool_args = step.config.get("tool_args", {})

        # Interpolate context into args
        tool_args = {k: self._interpolate(v, plan.context) if isinstance(v, str) else v
                     for k, v in tool_args.items()}

        # Import and execute tool
        from finagent_core.registries import ToolsRegistry
        tools = ToolsRegistry.get_tools([tool_name])

        if not tools:
            raise ValueError(f"Tool not found: {tool_name}")

        return self._call_tool(tools[0], tool_name, tool_args)

    @staticmethod
    def _call_tool(tool: Any, tool_name: str, tool_args: Dict[str, Any]) -> Any:
        """Call a registry tool. A toolkit holds several functions: `function` in the
        step's arguments names the one to call. (A toolkit's description used to be
        returned as the result of the step.)"""
        functions = getattr(tool, "functions", None)
        if not functions:
            if callable(getattr(tool, "run", None)):
                return tool.run(**tool_args)
            raise ValueError(f"Tool '{tool_name}' cannot be called from a plan step")
        args = dict(tool_args)
        name = args.pop("function", None) or (next(iter(functions)) if len(functions) == 1 else None)
        if name not in functions:
            raise ValueError(f"Tool '{tool_name}' needs 'function' in its arguments, one of: "
                             f"{', '.join(functions)}")
        return functions[name].entrypoint(**args)

    def _execute_condition_step(self, step: PlanStep, plan: ExecutionPlan) -> str:
        """Execute a condition step and return the chosen branch"""
        condition = step.config.get("condition", "")
        if_true = step.config.get("if_true")
        if_false = step.config.get("if_false")

        # Simple condition evaluation using context
        condition = self._interpolate(condition, plan.context)

        result = _safe_eval_condition(condition, plan.context)

        next_step_id = if_true if result else if_false

        # Mark skipped branch
        skipped_id = if_false if result else if_true
        skipped_step = plan.get_step(skipped_id)
        if skipped_step:
            skipped_step.status = StepStatus.SKIPPED

        return next_step_id

    def _execute_parallel_step(self, step: PlanStep, plan: ExecutionPlan) -> List[Any]:
        """Execute parallel steps"""
        parallel_ids = step.config.get("parallel_steps", [])
        results = []

        # In real implementation, would use asyncio/threads
        for step_id in parallel_ids:
            parallel_step = plan.get_step(step_id)
            if parallel_step:
                result = self._execute_step(parallel_step, plan)
                results.append(result)

        return results

    def _execute_checkpoint_step(self, step: PlanStep, plan: ExecutionPlan) -> Dict[str, Any]:
        """Save a checkpoint"""
        save_keys = step.config.get("save_keys", [])

        checkpoint = {}
        if save_keys:
            for key in save_keys:
                if key in plan.context:
                    checkpoint[key] = plan.context[key]
        else:
            checkpoint = plan.context.copy()

        self.checkpoints[f"{plan.id}:{step.id}"] = checkpoint
        return checkpoint

    def _interpolate(self, text: str, context: Dict[str, Any]) -> str:
        """Interpolate context values into text"""
        if not isinstance(text, str):
            return text

        for key, value in context.items():
            placeholder = f"{{{key}}}"
            if placeholder in text:
                text = text.replace(placeholder, str(value))

        return text

    def restore_checkpoint(self, plan_id: str, step_id: str) -> Optional[Dict[str, Any]]:
        """Restore from a checkpoint"""
        key = f"{plan_id}:{step_id}"
        return self.checkpoints.get(key)

    # =========================================================================
    # Plan Templates for Common Tasks
    # =========================================================================

    @staticmethod
    def stock_analysis_plan(symbol: str) -> ExecutionPlan:
        """Create a stock analysis plan"""
        builder = PlanBuilder(
            plan_id=f"stock_analysis_{symbol}",
            name=f"Stock Analysis: {symbol}",
            description=f"Comprehensive analysis of {symbol}"
        )

        # Parallel data fetching
        fetch_price = builder.add_agent_step(
            name="Fetch Price Data",
            query=f"Get current price, 52-week high/low, and recent price history for {symbol}",
            agent_config={"tools": ["yfinance"]}
        )

        fetch_fundamentals = builder.add_agent_step(
            name="Fetch Fundamentals",
            query=f"Get P/E ratio, EPS, revenue, and other key fundamentals for {symbol}",
            agent_config={"tools": ["yfinance"]}
        )

        fetch_news = builder.add_agent_step(
            name="Fetch News",
            query=f"Get recent news and headlines for {symbol}",
            agent_config={"tools": ["duckduckgo"]}
        )

        # Analysis (depends on data)
        analyze = builder.add_agent_step(
            name="Analyze Stock",
            query=f"""Based on the data collected, provide a comprehensive analysis of {symbol}:
            - Technical analysis (price trends, support/resistance)
            - Fundamental analysis (valuation, growth)
            - News sentiment
            - Overall recommendation""",
            agent_config={"reasoning": True},
            dependencies=[fetch_price, fetch_fundamentals, fetch_news]
        )

        # Checkpoint
        builder.add_checkpoint(
            name="Save Analysis",
            dependencies=[analyze]
        )

        return builder.build()

    @staticmethod
    def portfolio_rebalance_plan(portfolio_id: str) -> ExecutionPlan:
        """Create a portfolio rebalancing plan"""
        builder = PlanBuilder(
            plan_id=f"rebalance_{portfolio_id}",
            name=f"Portfolio Rebalance: {portfolio_id}",
            description="Analyze and rebalance portfolio"
        )

        # Fetch current positions
        fetch_positions = builder.add_agent_step(
            name="Fetch Positions",
            query=f"Get current positions and allocations for portfolio {portfolio_id}",
            agent_config={"tools": ["yfinance"]}
        )

        # Analyze risk
        analyze_risk = builder.add_agent_step(
            name="Analyze Risk",
            query="Analyze portfolio risk metrics: volatility, correlation, concentration",
            dependencies=[fetch_positions]
        )

        # Generate recommendations
        recommend = builder.add_agent_step(
            name="Generate Recommendations",
            query="Based on the analysis, generate rebalancing recommendations",
            agent_config={"reasoning": True},
            dependencies=[analyze_risk]
        )

        # Calculate trades
        calculate = builder.add_agent_step(
            name="Calculate Trades",
            query="Calculate specific trades needed to implement the recommendations",
            agent_config={"tools": ["calculator"]},
            dependencies=[recommend]
        )

        return builder.build()


# =========================================================================
# Dynamic LLM-based Plan Generation
# =========================================================================

_PLAN_GENERATION_SYSTEM_PROMPT = """You are an expert financial analyst AI that creates structured execution plans.
Given a user's analysis request, generate a step-by-step execution plan as a JSON object.

The plan must follow this exact JSON schema:
{
  "name": "Human-readable plan title",
  "description": "Brief description of what this plan does",
  "steps": [
    {
      "id": "step_1",
      "name": "Step Name",
      "step_type": "agent",
      "query": "The specific prompt/query this step will execute",
      "tools": ["yfinance", "duckduckgo"],
      "dependencies": [],
      "reasoning": false
    }
  ]
}

Rules:
- step_type must be one of: agent, tool, checkpoint
- tools can include: yfinance, duckduckgo, calculator, edgar, trafilatura
- dependencies is a list of step IDs that must complete before this step. A step sees the results
  of the steps in this list and of no others, so list every step whose result it needs
- Set reasoning=true for analysis/synthesis steps that require deep thinking
- Keep steps focused — each step should do one clear thing
- Use parallel steps (empty dependencies) for independent data fetching
- Final steps should synthesize earlier results
- Return ONLY valid JSON, no markdown fences, no extra text"""


def generate_dynamic_plan(query: str, api_keys: Dict[str, str] = None, caller_config: Dict[str, Any] = None,
                          on_run: Optional[Callable[[str, Any], None]] = None) -> Dict[str, Any]:
    """
    Use an LLM to dynamically generate an execution plan from a natural language query.
    Returns an ExecutionPlan dict ready for display and execution.

    When the model cannot be reached (no model configured, bad key, provider
    down) the result is {"success": False, "error": ...}: it used to be a
    canned "Stock Analysis: AAPL" plan reported as success, whatever was asked.
    When the model answers but not with a usable plan, the result is a
    single-step plan that runs the request as asked, flagged with a `warning`.

    `on_run(prompt, run)` gets the model's answer whether the plan is usable or
    not, for a caller that counts what the call cost.
    """
    import time, re as _re
    from finagent_core.run_errors import run_error_text, explain_llm_error
    api_keys = api_keys or {}
    caller_config = caller_config or {}
    raw = ""

    try:
        from finagent_core.core_agent import CoreAgent

        agent = CoreAgent(api_keys=api_keys)

        # Use active_llm model from caller if available (user's configured LLM)
        config: Dict[str, Any] = {
            "instructions": _PLAN_GENERATION_SYSTEM_PROMPT,
            "markdown": False,
            "reasoning": False,
        }
        if caller_config.get("model"):
            config["model"] = caller_config["model"]

        prompt = (
            f"Create an execution plan for the following financial analysis request:\n\n"
            f"{query}\n\n"
            f"Return ONLY the JSON plan object, no markdown fences, no extra text."
        )

        response = agent.run(prompt, config)
    except Exception as e:
        # Model construction/connection errors are failures, never a
        # substitute plan.
        logger.error(f"Dynamic plan generation failed: {type(e).__name__}: {e}")
        return {"success": False, "error": explain_llm_error(f"Plan generation failed: {e}"),
                "error_kind": "planning_failed"}

    run_err = run_error_text(response)
    if run_err:
        return {"success": False, "error": run_err, "error_kind": "model_unavailable"}
    if on_run:
        on_run(prompt, response)
    raw = agent.get_response_content(response) or ""

    try:
        # Strip markdown fences (```json ... ``` or ``` ... ```)
        raw = raw.strip()
        raw = _re.sub(r"^```(?:json)?\s*", "", raw)
        raw = _re.sub(r"\s*```$", "", raw.strip())
        raw = raw.strip()

        # If still not starting with {, try to extract JSON object
        if not raw.startswith("{"):
            m = _re.search(r"\{.*\}", raw, _re.DOTALL)
            if m:
                raw = m.group(0)

        plan_spec = json.loads(raw)

        # Build ExecutionPlan from LLM output
        plan_id = f"dynamic_{int(time.time())}"
        builder = PlanBuilder(
            plan_id=plan_id,
            name=plan_spec.get("name", "Custom Analysis Plan"),
            description=plan_spec.get("description", query),
        )

        # First pass: add all steps, collect id mapping
        step_id_map: Dict[str, str] = {}
        for i, s in enumerate(plan_spec.get("steps", []), start=1):
            logical_id = s.get("id", f"step_{i}")
            tools = s.get("tools", [])
            agent_cfg: Dict[str, Any] = {}
            if tools:
                agent_cfg["tools"] = tools
            if s.get("reasoning"):
                agent_cfg["reasoning"] = True

            # Resolve dependencies to builder step IDs
            deps = [step_id_map[d] for d in s.get("dependencies", []) if d in step_id_map]

            step_type = s.get("step_type", "agent")
            if step_type == "checkpoint":
                real_id = builder.add_checkpoint(
                    name=s.get("name", f"Step {i}"),
                    dependencies=deps,
                )
            else:
                real_id = builder.add_agent_step(
                    name=s.get("name", f"Step {i}"),
                    query=s.get("query", ""),
                    agent_config=agent_cfg,
                    dependencies=deps,
                )

            step_id_map[logical_id] = real_id

        plan = builder.build()
    except (ValueError, AttributeError, TypeError, KeyError) as e:
        # The model answered, but not with a plan we can use (json.JSONDecodeError
        # is a ValueError; AttributeError/TypeError = wrong JSON shape).
        logger.error(f"LLM returned an unusable plan: {e}; raw output was: {raw[:300]!r}")
        return _single_step_plan(query, "The model did not return a valid plan.")

    if not plan.steps:
        return _single_step_plan(query, "The model's plan had no steps.")
    return {"success": True, "plan": plan.to_dict(), "generated_by": "llm"}


def _single_step_plan(query: str, why: str) -> Dict[str, Any]:
    """Plan of one agent step that runs the user's request as written.

    Used only when the model is reachable but its plan could not be parsed.
    (The previous fallback built a canned stock-analysis plan for the first
    upper-case word in the query — "AAPL" when there was none — and presented
    it as the plan for whatever was asked.)
    """
    import time
    builder = PlanBuilder(
        plan_id=f"single_step_{int(time.time())}",
        name="Answer the request directly",
        description=query,
    )
    builder.add_agent_step(name="Answer the request", query=query)
    return {
        "success": True,
        "plan": builder.build().to_dict(),
        "generated_by": "single_step_fallback",
        "warning": f"{why} Running the request as a single step instead.",
    }


# Entry points for C++ commands
def create_stock_analysis_plan(symbol: str) -> Dict[str, Any]:
    """Create a stock analysis plan"""
    plan = ExecutionPlanner.stock_analysis_plan(symbol)
    return plan.to_dict()


def execute_plan(
    plan_dict: Dict[str, Any],
    api_keys: Dict[str, str] = None,
    config: Optional[Dict[str, Any]] = None,
) -> Dict[str, Any]:
    """Execute a plan from dict.

    `config` is the optional caller config; its `model` block (the user's
    resolved LLM) is applied to every agent step that does not carry its own,
    and its access to the terminal's tools to all of them.
    """
    # Reconstruct plan from dict
    plan = ExecutionPlan(
        id=plan_dict["id"],
        name=plan_dict["name"],
        description=plan_dict.get("description", ""),
        context=plan_dict.get("context", {})
    )

    for step_dict in plan_dict.get("steps", []):
        try:
            step_type = StepType(step_dict["step_type"])
        except (KeyError, ValueError):
            # An unknown/missing type used to escape as a bare ValueError
            # ("'run' is not a valid StepType"). Return a clean failure the
            # caller can show instead.
            valid = ", ".join(t.value for t in StepType)
            return {
                "success": False,
                "error": (f"Step '{step_dict.get('name', step_dict.get('id', '?'))}' has an invalid type "
                          f"{step_dict.get('step_type')!r} (valid: {valid})"),
            }
        status = StepStatus(step_dict.get("status", "pending"))
        step = PlanStep(
            id=step_dict["id"],
            name=step_dict["name"],
            step_type=step_type,
            config=step_dict.get("config", {}),
            dependencies=step_dict.get("dependencies", []),
            status=status,
            # Finished steps are not run again, so their outcome has to come
            # from the saved plan. Any other status has no outcome yet.
            result=step_dict.get("result") if status == StepStatus.COMPLETED else None,
            error=step_dict.get("error") if status == StepStatus.FAILED else None,
        )
        plan.add_step(step)

    model_config = (config or {}).get("model") if isinstance(config, dict) else None
    planner = ExecutionPlanner(api_keys=api_keys, model_config=model_config,
                               run_config=config if isinstance(config, dict) else None)
    return planner.execute_plan(plan)


def get_plan_status(plan_id: str) -> Dict[str, Any]:
    """Get plan status"""
    # In a real implementation, this would retrieve from storage
    return {"success": False, "error": "Plan not found - use execute_plan instead"}
