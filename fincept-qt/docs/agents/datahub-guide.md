# Live data for agents

How an agent that is connected to the terminal reads live values: quotes, positions, news, option chains, vessel tracks.

The terminal moves its data over an internal hub (topics such as `market:quote:AAPL`). Agents have no tools for the hub itself: the `datahub_*` tools described here before were removed together with the per-screen tools. An agent has the ten core tools (`src/mcp/core/`) and two ways to a value.

## 1. Read it where a person does

What an open screen shows is subscribed at the hub, so it stays current for as long as the screen is open.

| You want | Calls |
|---|---|
| To know what is open already | `ui_overview` |
| One symbol's price, chart, fundamentals | `ui_open(symbol="AAPL")`, then `ui_read` on the element |
| A table: positions, orders, a watchlist, an option chain | `ui_open(screen=…)`, then `ui_read(ref=…, columns=[…], format="json")` |
| The points of a chart | `ui_read(ref=<the chart>)` |
| How a value moves | `ui_act(steps=[{read}, {wait, until:"time", timeout_ms:5000}, {read}])` |
| To know when new data is in | `ui_wait(until="idle")` after opening, or `ui_wait(until="text", …)` |

`ui_open` without arguments lists the screens and what each is for.

**Look at the age of a value before using it.** Screens say when a price is delayed, saved, or from the last session, and why something is missing. Pass that on with the number.

## 2. Ask the source with a script

`python(action="search", …)` finds a data script, `info` shows its commands, `run` starts it. The script asks the source itself (or its own short-lived cache), not the hub. A run of more than about 25 seconds answers with a job id: go on with `python(action="status", …)`.

Use it for what no screen shows, for a longer history, or to process figures.

## Who has which tools

| Caller | Tools |
|---|---|
| External agents (Settings › AI Agents (MCP)), AI Chat | all ten |
| Python agents | no `ui_act`, `ui_invoke`, `ui_open`, `ui_workspace` |
| Chat mode | the same, and no `python` |

Without `ui_open` an agent can read only what is open already.

## For developers

Topics, producers and lifetimes are in [`DATAHUB_TOPICS.md`](../DATAHUB_TOPICS.md). When an agent cannot make sense of something on a screen, give the widget an `accessibleName` instead of adding a tool (see `CLAUDE.md`, section M).
