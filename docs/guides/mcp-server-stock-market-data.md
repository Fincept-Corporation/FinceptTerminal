# MCP server for stock market data: Claude Code, Codex, Gemini CLI, Cursor

Fincept Terminal has a built-in MCP server (Model Context Protocol). It lets your AI agent open screens, read tables and charts, and run finance scripts in a terminal that is running on your own computer. It is free and open source.

## What an agent can do

| Tool | Job |
|---|---|
| `ui_overview`, `ui_snapshot` | See which screens are open and what they contain |
| `ui_open`, `ui_workspace` | Open a screen, for example equity research for `AAPL`, and arrange panels |
| `ui_read` | Read a table, chart or text as data |
| `ui_act`, `ui_invoke` | Click, type and select |
| `ui_wait`, `ui_screenshot` | Wait for data, take a picture |
| `python` | Run the bundled scripts: Yahoo Finance, SEC EDGAR, FRED, IMF, World Bank, AkShare, valuation, statistics |

Ten tools keep the prompt small, and they still reach every screen and more than 200 data connectors.

## Connect your agent

1. [Install Fincept Terminal](install-fincept-terminal-windows-mac-linux.md), start it and sign in.
2. Open **Settings › AI Agents (MCP)** and look for **Terminal MCP Server**.
3. Pick your client and copy the ready-made command. For Claude Code it looks like this:

```bash
claude mcp add --transport http fincept_community http://127.0.0.1:41720/mcp \
  -H "Authorization: Bearer <your token>" -s user
```

It works with Claude Code, OpenAI Codex, Gemini CLI, Cursor, VS Code, Windsurf and Claude Desktop.

## Example prompts

- *"Open equity research for SAP.DE and summarise the last five years of margins."*
- *"Get US CPI from FRED and the euro area rate from the ECB, then compare them."*
- *"Read my watchlist and list the stocks that fell more than 3% today."*
- *"Backtest a 20/50 moving average on SHOP.TO and explain the drawdown."*

## Security

- The server listens on `127.0.0.1` only, so other computers cannot reach it.
- Every request needs your access token. You can replace the token at any time.
- The terminal asks you before an agent places orders, moves money, spends credits or deletes data. **Auto mode** switches these questions off, so leave it off unless you accept that risk.
- You can also make the server look-only.

## Questions

**Is this a hosted stock market API?** No. It runs inside the desktop app, and the app must be open. Fincept also has a [hosted MCP server](https://finceptterminal.ai/docs) for Enterprise plans.

**Does it cover the Indian stock market?** Yes: NSE and BSE symbols such as `RELIANCE.NS`, and data from your connected broker.

**Can I use a local LLM?** Yes, with any MCP client that supports one.

[Back to Fincept Terminal](../../README.md) · [AI stock analysis agents](ai-stock-analysis-agents.md) · [Free stock market data APIs](free-stock-market-data-api-python.md) · [Economic data APIs](free-economic-data-api-fred-imf-world-bank.md)
