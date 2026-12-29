# FinAgent Core - Pure Agno Implementation

Single configurable agent system for the entire terminal.

## Architecture

```
CoreAgent (single instance)
    ↓
Agno Agent (built from config by CoreAgent)
```

## Components

### 1. **CoreAgent** (`core_agent.py`)
Single agent instance that recreates itself when config changes.

```python
from finagent_core import CoreAgent

agent = CoreAgent(api_keys={"OPENAI_API_KEY": "sk-..."})

config = {
    "model": {
        "provider": "openai",
        "model_id": "gpt-6.2-sol",
        "temperature": 0.7
    },
    "instructions": "You are a portfolio analyst",
    "tools": ["yfinance", "calculator"]
}

response = agent.run("Analyze AAPL", config)
```

## Configuration Schema

```json
{
  "model": {
    "provider": "openai|anthropic|google|groq|ollama|deepseek",
    "model_id": "gpt-6.2-sol",
    "temperature": 0.7,
    "max_tokens": 4096
  },
  "name": "Agent Name",
  "instructions": "System prompt...",
  "tools": ["yfinance", "calculator", "duckduckgo"],
  "memory": true,
  "output_format": "markdown|text|json",
  "knowledge": {
    "path": "docs/",
    "vector_db": {"type": "pgvector", "url": "..."},
    "embedder": {"type": "openai"}
  },
  "storage": {
    "type": "sqlite|postgres",
    "db_file": "sessions.db"
  }
}
```

## Usage from the Qt/C++ app

`src/services/agents/AgentService*.cpp` runs `main.py --stdin` (plus `--stream`
for token streaming) and writes ONE JSON payload to its stdin — API keys travel
there, never on the command line:

```bash
echo '{"action": "run",
       "api_keys": {"ANTHROPIC_API_KEY": "sk-..."},
       "params": {"query": "Analyze NVDA stock"},
       "config": {"model": {"provider": "anthropic", "model_id": "claude-opus-5-6"},
                  "instructions": "Portfolio analyst"}}' \
  | python agents/finagent_core/main.py --stdin
```

The full action list is in `main()`'s docstring.

### What comes back

The last stdout line is one JSON object: `{"success": true, "response": "..."}` or
`{"success": false, "error": "..."}`. Two optional lists say what the run had to do
without: `warnings` (everything) and `limitations` (what the terminal shows under
the answer: not a swap for a free tool that did the same job).

With `--stream`, these lines come first. Nothing else may be on stdout: print
through `stream_text.print_to_host()`, logs go to stderr.

| Line | Meaning |
|------|---------|
| `THINKING:` | what the run is doing, who in a team is working |
| `TOOL:` / `TOOL_RESULT:` | a tool call begins / ended, e.g. `ui_read(ref=t1)`, `ui_read done (0.4 s)` |
| `TOKEN:` | the next piece of the answer |
| `DONE:` / `ERROR:` | the whole answer / why there is none |
| `AGENTIC_EVENT:` | progress of an agentic task (`agentic/events.py`) |

### What a step gets from its run (`run_context.py`)

- **The terminal's tools.** The terminal puts its bridge address, a token for this run
  and the tool catalogue into `config`. Plan steps, routed queries and agentic steps
  use the run's own; every team member brings its own, bound to its tool policy.
- **Earlier results.** A plan step sees the results of the steps in its
  `dependencies`, and of no others.
- **The conversation.** The agent chat sends its last turns as `config.history`.

MCP servers chosen for an agent are started by `tools/mcp_servers.py`, unless the
terminal already runs them and offers their tools through the bridge.

## Supported Models

Any model id of a supported provider works; these are examples (December 2026).
`temperature` and `max_tokens` are the user's wishes: `model_facts.py` decides which
of them a model can be sent, and under which name.

| Provider | Models |
|----------|--------|
| OpenAI | gpt-6.2-sol, gpt-6.3-astra, gpt-6.1-terra, gpt-6-luna |
| Anthropic | claude-opus-5-6, claude-sonnet-5-6, claude-haiku-5-5, claude-fable-5-2 |
| Google | gemini-3.8-flash, gemini-4-carbon |
| Groq | openai/gpt-oss-120b, openai/gpt-oss-20b |
| Ollama | llama3.3, mistral, mixtral (local) |
| DeepSeek | deepseek-flash, deepseek-v4-pro |

Every other provider in Settings, and a server the user added there, is asked in the OpenAI
chat format at the `base_url` the terminal sends with the model.

## Supported Tools

**Finance:**
- yfinance, financial_datasets

**Search:**
- duckduckgo, tavily

**Development:**
- python, calculator, file, shell

**Knowledge:**
- knowledge (RAG)

**100+ more available** via `agno.tools.*`

## Benefits

✅ **Single Agent** - One instance for entire terminal
✅ **Dynamic Config** - Changes behavior per tab
✅ **Full Agno** - Leverages all framework features
✅ **No Static Code** - Pure framework, no custom executors
✅ **Extensible** - Easy to add tools, models, knowledge

## Next Steps

1. Frontend sends config + query
2. CoreAgent adapts and responds
3. Tab-specific configs stored in DB (future)

## Persona Isolation (2026-04-18)

Each persona (Buffett, Ackman, Munger, etc.) runs inside its own
`PersonaRuntime` with private SQLite files for sessions, memory, knowledge,
and agentic memory. State never leaks across personas.

### On-disk layout

```
<FINAGENT_DATA_DIR>/users/<user_id>/personas/<agent_id>/
    ├── sessions.db         # Agno SqliteStorage
    ├── memory.db           # Agno SqliteMemoryDb
    ├── knowledge/          # vector store
    └── agentic_memory.db   # AgenticMemoryModule SQLite
```

`FINAGENT_DATA_DIR` defaults to
`%LOCALAPPDATA%/com.fincept.terminal/finagent` on Windows and
`$XDG_DATA_HOME/com.fincept.terminal/finagent` (or `~/.local/share/...`)
elsewhere.

### Tuning

- `FINAGENT_RUNTIME_CACHE_SIZE` — max `PersonaRuntime` instances kept in
  memory (default 8). LRU-evicted when exceeded; DB files persist on disk.

### Migration from the pre-2026-04-18 layout

The old shared files at
`<FINAGENT_DATA_DIR>/agent_memory.db` and `agent_storage.db` are **not read
and not deleted** by the new code. They remain on disk for rollback safety.
Delete them manually once you are happy with the new per-persona setup:

```
rm <FINAGENT_DATA_DIR>/agent_memory.db
rm <FINAGENT_DATA_DIR>/agent_storage.db
rm <current-working-dir>/memories_*.db
```

Until 29 December 2026 the streaming runs (agent chat, Agents tab) kept their
memories and sessions in one store for all personas,
`<FINCEPT_AGENT_DATA_DIR>/agent_memory.db` and `agent_storage.db`. They now use the
persona's own files like every other run. The old two are not read any more: they do
not say reliably which persona a memory belongs to.

### JSON: no changes required

Every persona JSON continues to work unchanged. If a persona specifies
`memory.db_path`, `storage.db_path`, or `knowledge.path`, JSON wins. If it
omits them, per-persona defaults are derived from `(user_id, agent_id)`.
