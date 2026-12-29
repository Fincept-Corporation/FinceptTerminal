# AI stock analysis with open-source AI agents

Fincept Terminal is free AI stock analysis software that runs on your desktop. You bring your own LLM key, or run a local LLM, and the agents read the market data already open in the terminal.

![AI stock analysis chat in Fincept Terminal](../../images/AIChat.png)

## What the AI can do

| Tool | Use it for |
|---|---|
| **AI Chat** | Ask about a stock, a filing, a chart or your portfolio |
| **Investor agents** | A second opinion in the style of a known investor |
| **Agent teams** | Several agents work on one question and combine their answers |
| **Alpha Arena** | Let several AI models trade against each other and compare the results |
| **AI Quant Lab** | Machine learning, factor discovery, reinforcement learning, forecasting |
| **Node Editor** | Put an AI agent inside an automated workflow |

## 37 ready-made agents

- **11 investors:** styles based on the published ideas of Warren Buffett, Benjamin Graham, Peter Lynch, Charlie Munger, Seth Klarman, Howard Marks, Joel Greenblatt, David Einhorn, Bill Miller, Jean-Marie Eveillard and Marty Whitman
- **6 economists:** capitalist, Keynesian, neoliberal, socialist, mixed-economy and mercantilist views
- **20 geopolitics analysts:** regions, world orders and Eurasian strategy

Each agent is a JSON entry, so you can edit one or [write your own](../../fincept-qt/scripts/agents/README.md).

## Supported AI models

| Type | Providers |
|---|---|
| **Your own key** | OpenAI, Anthropic Claude, Google Gemini, Azure OpenAI, Amazon Bedrock, Mistral, Cohere, xAI, DeepSeek, Qwen, Z.AI (GLM), Kimi, MiniMax, Groq, Cerebras, Together, Fireworks, NVIDIA NIM, Hugging Face, OpenRouter and others, or any service that speaks the OpenAI chat format |
| **Local LLM** | Ollama, LM Studio, vLLM, llama.cpp. Your prompts stay on your computer |
| **Coding agents** | Claude Code and Codex, through the [MCP server](mcp-server-stock-market-data.md) |

## Start in three steps

1. [Install Fincept Terminal](install-fincept-terminal-windows-mac-linux.md).
2. Add a provider and key in Settings, or start `ollama serve` for a local model.
3. Open **AI Chat** and ask: *"Compare the margins of Apple and Microsoft over five years."*

## Questions

**Is it free?** The software is. Cloud models bill you per token; a local model costs nothing to run.

**Is this an AI hedge fund?** No. It is a research tool. Agents can be wrong, so check their sources before you act. Test ideas with [backtesting and paper trading](backtesting-paper-trading-software.md) first.

**Which local LLM is best for stock analysis?** One that supports tool calling, in the largest size your memory allows.

[Back to Fincept Terminal](../../README.md) · [Bloomberg Terminal alternative](bloomberg-terminal-alternative.md)

<sub>The investor agents are not endorsed by the people named. Nothing here is investment advice.</sub>
