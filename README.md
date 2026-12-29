# Fincept Terminal: free, open-source Bloomberg Terminal alternative

**Fincept Terminal** is a free, open-source financial terminal for Windows, macOS and Linux. One native desktop app covers stock research, AI analysis, backtesting, paper and live trading, options pricing, portfolio risk and economic data. It is written in C++20 and Qt6 with built-in Python, and it is not an Electron app.

[**Download**](https://github.com/Fincept-Corporation/FinceptTerminal/releases/latest) · [Install guide](docs/guides/install-fincept-terminal-windows-mac-linux.md) · [Manual](https://finceptterminal.ai/manual) · [Enterprise](https://finceptterminal.ai/enterprise) · [Discussions](https://github.com/Fincept-Corporation/FinceptTerminal/discussions) · [Discord](https://discord.gg/ae87a8ygbN)

<sub>English · [Deutsch](docs/translations/README.de.md) · [Español](docs/translations/README.es.md) · [Français](docs/translations/README.fr.md) · [Italiano](docs/translations/README.it.md) · [हिन्दी](docs/translations/README.hi.md) · [Bahasa Indonesia](docs/translations/README.id.md) · [日本語](docs/translations/README.ja.md) · [한국어](docs/translations/README.ko.md) · [简体中文](docs/translations/README.zh-CN.md) · [繁體中文](docs/translations/README.zh-TW.md)</sub>

<div align="center">

[![License: AGPL-3.0](https://img.shields.io/badge/license-AGPL--3.0-C06524)](https://github.com/Fincept-Corporation/FinceptTerminal/blob/main/LICENSE)
[![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus)](https://isocpp.org/)
[![Qt6](https://img.shields.io/badge/Qt-6-41CD52?logo=qt&logoColor=white)](https://www.qt.io/)
[![Python](https://img.shields.io/badge/Python-3.11+-3776AB?logo=python&logoColor=white)](https://www.python.org/)
[![Hits](https://hits.sh/github.com/Fincept-Corporation/FinceptTerminal.svg?label=Visits)](https://hits.sh/github.com/Fincept-Corporation/FinceptTerminal/)

<a href="https://trendshift.io/repositories/17028" target="_blank"><img src="https://trendshift.io/api/badge/repositories/17028" alt="Fincept-Corporation%2FFinceptTerminal | Trendshift" style="width: 250px; height: 55px;" width="250" height="55"/></a>

[![GitHub Stars](https://img.shields.io/github/stars/Fincept-Corporation/FinceptTerminal?style=social)](https://github.com/Fincept-Corporation/FinceptTerminal/stargazers)
[![GitHub Forks](https://img.shields.io/github/forks/Fincept-Corporation/FinceptTerminal?style=social)](https://github.com/Fincept-Corporation/FinceptTerminal/network/members)
[![GitHub Watchers](https://img.shields.io/github/watchers/Fincept-Corporation/FinceptTerminal?style=social)](https://github.com/Fincept-Corporation/FinceptTerminal/watchers)
[![GitHub Release](https://img.shields.io/github/v/release/Fincept-Corporation/FinceptTerminal?color=brightgreen&logo=github)](https://github.com/Fincept-Corporation/FinceptTerminal/releases)
[![GitHub Issues](https://img.shields.io/github/issues/Fincept-Corporation/FinceptTerminal)](https://github.com/Fincept-Corporation/FinceptTerminal/issues)

[![X](https://img.shields.io/badge/-X-000000?style=flat-square&logo=x&logoColor=white)](https://x.com/finceptcorp) [![Twitter](https://img.shields.io/badge/-Twitter-1DA1F2?style=flat-square&logo=twitter&logoColor=white)](https://twitter.com/intent/tweet?text=Check%20out%20FinceptTerminal&url=https%3A//github.com/Fincept-Corporation/FinceptTerminal/) [![LinkedIn](https://img.shields.io/badge/-LinkedIn-0077B5?style=flat-square&logo=linkedin&logoColor=white)](https://www.linkedin.com/sharing/share-offsite/?url=https%3A//github.com/Fincept-Corporation/FinceptTerminal/) [![Facebook](https://img.shields.io/badge/-Facebook-1877F2?style=flat-square&logo=facebook&logoColor=white)](https://www.facebook.com/sharer/sharer.php?u=https%3A//github.com/Fincept-Corporation/FinceptTerminal/) [![Reddit](https://img.shields.io/badge/-Reddit-FF4500?style=flat-square&logo=reddit&logoColor=white)](https://www.reddit.com/r/finceptTerminal/) [![WhatsApp](https://img.shields.io/badge/-WhatsApp-25D366?style=flat-square&logo=whatsapp&logoColor=white)](https://api.whatsapp.com/send?text=Check%20out%20FinceptTerminal%3A%20https%3A//github.com/Fincept-Corporation/FinceptTerminal/) [![Telegram](https://img.shields.io/badge/-Telegram-26A5E4?style=flat-square&logo=telegram&logoColor=white)](https://t.me/finceptTerminalcorp)

</div>

> [!IMPORTANT]
> ### Fincept Terminal **Enterprise**: the private edition for professionals
> Real-time data · multi-agent AI research · live brokers and algo execution · priority support
>
> **Exclusive $15** · **Exclusive+ $30** · **Exclusive Pro $45** per user for 30 days. Nothing renews by itself. <sub>Prices until 31 December 2026; [current prices](https://finceptterminal.ai/pricing).</sub>
>
> [![Get Enterprise](https://img.shields.io/badge/Get_Enterprise_%E2%86%92-C06524?style=for-the-badge)](https://finceptterminal.ai/enterprise/signup) &nbsp; [![Compare plans](https://img.shields.io/badge/Compare_plans-1F2328?style=for-the-badge)](https://finceptterminal.ai/pricing)

> [!TIP]
> ### Quantcept: an AI research desk in your browser
> Markets, backtests, portfolios and watchlists. Free plan without a card, 30-day passes from $3.
>
> [![Start free](https://img.shields.io/badge/Start_free_%E2%86%92-0E7490?style=for-the-badge)](https://quantcept.io/register) &nbsp; [![See the desk](https://img.shields.io/badge/See_the_desk-1F2328?style=for-the-badge)](https://quantcept.io)

https://github.com/user-attachments/assets/f8fbabf2-400b-4d66-9e9c-565c8bda5a50

<table>
  <tr>
    <td align="center" width="25%"><a href="https://raw.githubusercontent.com/Fincept-Corporation/FinceptTerminal/main/images/Dashboard.png"><img src="https://raw.githubusercontent.com/Fincept-Corporation/FinceptTerminal/main/images/Dashboard.png" alt="Fincept Terminal dashboard, an open-source financial terminal with market widgets" width="100%"/></a><br/><sub><b>Dashboard</b></sub></td>
    <td align="center" width="25%"><a href="https://raw.githubusercontent.com/Fincept-Corporation/FinceptTerminal/main/images/Markets.png"><img src="https://raw.githubusercontent.com/Fincept-Corporation/FinceptTerminal/main/images/Markets.png" alt="Global stock markets, indices, forex and commodities on one screen" width="100%"/></a><br/><sub><b>Markets</b></sub></td>
    <td align="center" width="25%"><a href="https://raw.githubusercontent.com/Fincept-Corporation/FinceptTerminal/main/images/EquityResearch.png"><img src="https://raw.githubusercontent.com/Fincept-Corporation/FinceptTerminal/main/images/EquityResearch.png" alt="Equity research screen with DCF valuation and financial statements" width="100%"/></a><br/><sub><b>Equity Research</b></sub></td>
    <td align="center" width="25%"><a href="https://raw.githubusercontent.com/Fincept-Corporation/FinceptTerminal/main/images/EquityTrading.png"><img src="https://raw.githubusercontent.com/Fincept-Corporation/FinceptTerminal/main/images/EquityTrading.png" alt="Stock trading screen with broker order entry and paper trading" width="100%"/></a><br/><sub><b>Equity Trading</b></sub></td>
  </tr>
  <tr>
    <td align="center" width="25%"><a href="https://raw.githubusercontent.com/Fincept-Corporation/FinceptTerminal/main/images/Portfolio.png"><img src="https://raw.githubusercontent.com/Fincept-Corporation/FinceptTerminal/main/images/Portfolio.png" alt="Portfolio tracker with risk analytics and optimization" width="100%"/></a><br/><sub><b>Portfolio</b></sub></td>
    <td align="center" width="25%"><a href="https://raw.githubusercontent.com/Fincept-Corporation/FinceptTerminal/main/images/News.png"><img src="https://raw.githubusercontent.com/Fincept-Corporation/FinceptTerminal/main/images/News.png" alt="Financial news feed in the desktop terminal" width="100%"/></a><br/><sub><b>News</b></sub></td>
    <td align="center" width="25%"><a href="https://raw.githubusercontent.com/Fincept-Corporation/FinceptTerminal/main/images/AIChat.png"><img src="https://raw.githubusercontent.com/Fincept-Corporation/FinceptTerminal/main/images/AIChat.png" alt="AI stock analysis chat with your own LLM key" width="100%"/></a><br/><sub><b>AI Chat</b></sub></td>
    <td align="center" width="25%"><a href="https://raw.githubusercontent.com/Fincept-Corporation/FinceptTerminal/main/images/Economics.png"><img src="https://raw.githubusercontent.com/Fincept-Corporation/FinceptTerminal/main/images/Economics.png" alt="Economic data charts from FRED, IMF and World Bank" width="100%"/></a><br/><sub><b>Economics</b></sub></td>
  </tr>
  <tr>
    <td align="center" width="25%"><a href="https://raw.githubusercontent.com/Fincept-Corporation/FinceptTerminal/main/images/Backtesting.png"><img src="https://raw.githubusercontent.com/Fincept-Corporation/FinceptTerminal/main/images/Backtesting.png" alt="Backtesting results for a trading strategy" width="100%"/></a><br/><sub><b>Backtesting</b></sub></td>
    <td align="center" width="25%"><a href="https://raw.githubusercontent.com/Fincept-Corporation/FinceptTerminal/main/images/AlgoTrading.png"><img src="https://raw.githubusercontent.com/Fincept-Corporation/FinceptTerminal/main/images/AlgoTrading.png" alt="Algorithmic trading strategy builder and scanner" width="100%"/></a><br/><sub><b>Algo Trading</b></sub></td>
    <td align="center" width="25%"><a href="https://raw.githubusercontent.com/Fincept-Corporation/FinceptTerminal/main/images/NodeEditor.png"><img src="https://raw.githubusercontent.com/Fincept-Corporation/FinceptTerminal/main/images/NodeEditor.png" alt="No-code visual workflow editor for trading automation" width="100%"/></a><br/><sub><b>Node Editor</b></sub></td>
    <td align="center" width="25%"><a href="https://raw.githubusercontent.com/Fincept-Corporation/FinceptTerminal/main/images/CodeEditor.png"><img src="https://raw.githubusercontent.com/Fincept-Corporation/FinceptTerminal/main/images/CodeEditor.png" alt="Python code editor for quant research" width="100%"/></a><br/><sub><b>Code Editor</b></sub></td>
  </tr>
  <tr>
    <td align="center" width="25%"><a href="https://raw.githubusercontent.com/Fincept-Corporation/FinceptTerminal/main/images/QuantLab.png"><img src="https://raw.githubusercontent.com/Fincept-Corporation/FinceptTerminal/main/images/QuantLab.png" alt="AI Quant Lab with machine learning and factor discovery" width="100%"/></a><br/><sub><b>AI Quant Lab</b></sub></td>
    <td align="center" width="25%"><a href="https://raw.githubusercontent.com/Fincept-Corporation/FinceptTerminal/main/images/QuantLib.png"><img src="https://raw.githubusercontent.com/Fincept-Corporation/FinceptTerminal/main/images/QuantLib.png" alt="QuantLib suite for quantitative finance" width="100%"/></a><br/><sub><b>QuantLib Suite</b></sub></td>
    <td align="center" width="25%"><a href="https://raw.githubusercontent.com/Fincept-Corporation/FinceptTerminal/main/images/Screener.png"><img src="https://raw.githubusercontent.com/Fincept-Corporation/FinceptTerminal/main/images/Screener.png" alt="Stock screener with fundamental filters" width="100%"/></a><br/><sub><b>Equity Screener</b></sub></td>
    <td align="center" width="25%"><a href="https://raw.githubusercontent.com/Fincept-Corporation/FinceptTerminal/main/images/RelationshipMap.png"><img src="https://raw.githubusercontent.com/Fincept-Corporation/FinceptTerminal/main/images/RelationshipMap.png" alt="Company relationship map" width="100%"/></a><br/><sub><b>Relationship Map</b></sub></td>
  </tr>
  <tr>
    <td align="center" width="25%"><a href="https://raw.githubusercontent.com/Fincept-Corporation/FinceptTerminal/main/images/Derivatives.png"><img src="https://raw.githubusercontent.com/Fincept-Corporation/FinceptTerminal/main/images/Derivatives.png" alt="Options pricing calculator with Greeks" width="100%"/></a><br/><sub><b>Derivatives</b></sub></td>
    <td align="center" width="25%"><a href="https://raw.githubusercontent.com/Fincept-Corporation/FinceptTerminal/main/images/SurfaceAnalytics.png"><img src="https://raw.githubusercontent.com/Fincept-Corporation/FinceptTerminal/main/images/SurfaceAnalytics.png" alt="3D implied volatility surface" width="100%"/></a><br/><sub><b>Surface Analytics</b></sub></td>
    <td align="center" width="25%"><a href="https://raw.githubusercontent.com/Fincept-Corporation/FinceptTerminal/main/images/Geopolitics.png"><img src="https://raw.githubusercontent.com/Fincept-Corporation/FinceptTerminal/main/images/Geopolitics.png" alt="Geopolitical risk monitor" width="100%"/></a><br/><sub><b>Geopolitics</b></sub></td>
    <td align="center" width="25%"><a href="https://raw.githubusercontent.com/Fincept-Corporation/FinceptTerminal/main/images/MAAnalytics.png"><img src="https://raw.githubusercontent.com/Fincept-Corporation/FinceptTerminal/main/images/MAAnalytics.png" alt="M&amp;A model with LBO, DCF and merger analysis" width="100%"/></a><br/><sub><b>M&amp;A Analytics</b></sub></td>
  </tr>
</table>

---

## What you can do with it

| Task | What is included | Guide |
|---|---|---|
| **Replace paid terminals** | 50+ screens for markets, research, news and trading | [Bloomberg Terminal alternative](docs/guides/bloomberg-terminal-alternative.md) |
| **AI stock analysis** | 37 AI agents, chat, agent teams, local LLMs through Ollama | [AI stock analysis and agents](docs/guides/ai-stock-analysis-agents.md) |
| **Connect Claude Code or Codex** | Built-in MCP server on your own computer | [MCP server for stock market data](docs/guides/mcp-server-stock-market-data.md) |
| **Algorithmic trading** | Strategy builder, scanners, broker APIs in the US, Europe and India | [Algo trading software](docs/guides/algorithmic-trading-software-broker-api.md) |
| **Backtesting and paper trading** | Five engines, walk-forward tests, Monte Carlo, simulated orders | [Backtesting and paper trading](docs/guides/backtesting-paper-trading-software.md) |
| **Options, DCF and risk** | Options pricing, Greeks, volatility surface, DCF model, VaR | [Options pricing, DCF, portfolio optimization](docs/guides/options-pricing-dcf-portfolio-optimization.md) |
| **Crypto and prediction markets** | 14 exchanges, order book, Polymarket and Kalshi | [Crypto trading terminal](docs/guides/crypto-trading-terminal-prediction-markets.md) |
| **Stock market data** | Yahoo Finance, SEC EDGAR, Polygon, Alpha Vantage and more | [Free stock market data APIs](docs/guides/free-stock-market-data-api-python.md) |
| **Economic data** | FRED, IMF, World Bank, ECB, Eurostat, central banks | [Free economic data APIs](docs/guides/free-economic-data-api-fred-imf-world-bank.md) |
| **China markets** | A-shares, Hong Kong, funds and futures through AkShare | [China A-share data](docs/guides/china-a-share-data-akshare.md) |
| **Alternative data** | Ship tracking, satellite images, conflict and trade data | [Satellite, maritime and geopolitical data](docs/guides/satellite-maritime-geopolitical-data.md) |

The data catalogue holds **205 connectors**; 144 of them work without an API key.

---

## Install

<!-- DOWNLOAD-TABLE-START -->
Latest release: **v4.5.4** — [View all releases](https://github.com/Fincept-Corporation/FinceptTerminal/releases/tag/v4.5.4)

| Platform | Download | Run |
|----------|----------|-----|
| **Windows x64** | [FinceptTerminal-Windows-x64-setup.exe](https://github.com/Fincept-Corporation/FinceptTerminal/releases/download/v4.5.4/FinceptTerminal-4.5.4-windows-x64-setup.exe) | Run installer → launch `FinceptTerminal.exe` |
| **Linux x64 (Flatpak, any distribution)** | [FinceptTerminal-Linux-x86_64.flatpak](https://github.com/Fincept-Corporation/FinceptTerminal/releases/download/v4.5.4/FinceptTerminal-4.5.4-linux-x86_64.flatpak) | `flatpak install --user ./FinceptTerminal-*.flatpak` |
| **Linux x64 (Ubuntu 22.04+ / Debian 12+)** | [FinceptTerminal-Linux-x64.deb](https://github.com/Fincept-Corporation/FinceptTerminal/releases/download/v4.5.4/FinceptTerminal-4.5.4-linux-x64.deb) | `sudo apt install ./FinceptTerminal-*.deb` |
| **macOS Apple Silicon** | [FinceptTerminal-macOS-arm64.dmg](https://github.com/Fincept-Corporation/FinceptTerminal/releases/download/v4.5.4/FinceptTerminal-4.5.4-macos-arm64-setup.dmg) | Open DMG → drag to Applications |
<!-- DOWNLOAD-TABLE-END -->

First start: create a free Fincept account, sign in, and let the setup install its own Python. Step by step: [install guide for Windows, macOS and Linux](docs/guides/install-fincept-terminal-windows-mac-linux.md).

**Build from source:** [developer setup](docs/GETTING_STARTED.md). The toolchain is pinned: CMake 3.27.7, Ninja 1.11.1, Qt 6.8.3, Python 3.11.9.

---

## Open source or Enterprise?

Use the open build to learn, for personal investing and for academic research. Use [Enterprise](https://finceptterminal.ai/enterprise) if you are a firm, or if the terminal is how you earn.

| | Open source (this repo) | **Enterprise** |
|---|---|---|
| **Licence** | AGPL-3.0, strong copyleft | Proprietary, no copyleft to manage |
| **Cost** | Free, plus your own data and LLM bills | Paid per user for 30 or 90 days |
| **Data** | Fetched on your machine from your own sources and API keys | Private datasets, deeper history, point-in-time |
| **AI** | Bring your own LLM key | 700–5,000 credits included · agent teams and deep research from Exclusive+ |
| **Trading** | Paper and live trading through your broker | 31 brokers, live strategies, bracket and sliced orders on the plans that include them |
| **Runs on** | Desktop app | Desktop app and browser · workflows keep running while your computer is off |
| **Support** | Community | Priority support |

[See Enterprise](https://finceptterminal.ai/enterprise) · [Full comparison](https://finceptterminal.ai/comparison) · [Pricing](https://finceptterminal.ai/pricing) · [Book a walkthrough](https://calendly.com/nikultilak/fincept-terminal-demo)

Enterprise needs its own account; free Fincept logins do not sign in to it. The open terminal's account is free, or Pro at $10/month for monthly cloud credits, higher API limits and priority support.

---

## Questions

**Is Fincept Terminal free?** Yes. The open-source edition is free under AGPL-3.0. You pay only for data or AI services that you choose to connect.

**Is there an open-source Bloomberg Terminal?** Not from Bloomberg. Fincept Terminal is an independent open-source alternative for research, analysis and trading. It does not include Bloomberg's data or chat network.

**Which stock markets work?** Any market your data source covers. Through Yahoo Finance that includes the United States, Canada, the United Kingdom, Germany, France, Italy, Spain, India, Japan, Hong Kong, China, Taiwan, South Korea, Singapore and Indonesia. See the [exchange symbol list](docs/guides/free-stock-market-data-api-python.md#stock-exchange-symbols).

**Does it run on Mac and Linux?** Yes: Apple Silicon Macs, Ubuntu, Debian, and any other Linux distribution through Flatpak.

**Can I use a local LLM?** Yes, through Ollama, LM Studio, vLLM or llama.cpp. OpenAI, Anthropic, Gemini, Azure OpenAI, Amazon Bedrock, Mistral, xAI, DeepSeek, Qwen, OpenRouter and 18 more work with your own key, and so does any service that speaks the OpenAI chat format.

---

## Where the data comes from

**Fincept owns the code in this repository — not the market data you view with it.** The terminal is software that runs on your computer. Fincept does not supply, sell or resell exchange price data through it.

- **Prices come from your own sources.** Quotes, charts, order books and option chains — for NSE, BSE or any other exchange — are fetched by the terminal on your machine, directly from the source you pick: your broker account, an exchange's public feed, or a provider such as Yahoo Finance, using your own login or API key.
- **Each source's rules apply to its data.** Exchanges and brokers usually allow their data for your own use only. Showing it publicly or passing it on to others normally needs a licence from the exchange (for NSE, from NSE Data & Analytics). Broker APIs such as Kite Connect are for personal use.
- **Fincept account features** — sign-in, AI on Fincept credits and, if you switch it on, sync of your own watchlists and portfolios — use Fincept's servers.

---

## Contributing

This repo **stays public and will not be deleted**. It ships **one release a month**, because the team's daily work is on Enterprise. Issues and pull requests are still reviewed. New data connectors, AI agents, analytics modules, C++ screens and documentation are welcome.

[Contributing guide](docs/CONTRIBUTING.md) · [C++ guide](docs/CPP_CONTRIBUTOR_GUIDE.md) · [Python guide](docs/PYTHON_CONTRIBUTOR_GUIDE.md) · [Architecture](docs/ARCHITECTURE.md) · [Report a bug](https://github.com/Fincept-Corporation/FinceptTerminal/issues) · [Request a feature](https://github.com/Fincept-Corporation/FinceptTerminal/discussions)

**Also from Fincept:** [Fincept Data API](https://finceptterminal.ai/docs), REST access to market and economic data, and [Quantcept](https://quantcept.io), an AI research desk for markets.

---

## License

**AGPL-3.0-or-later**, full text in [LICENSE](LICENSE).

Free for personal use, learning and academic research. AGPL-3.0 is **strong copyleft, not permissive**: distribute a modified build, or run one as a service other people reach, and you must publish your changes under the same licence. For most legal teams that is the row that ends the discussion — which is why firms take **[Enterprise](https://finceptterminal.ai/enterprise)**, which is proprietary and carries no copyleft obligations to manage. Personal, non-distributed use carries no obligations.

Fincept no longer sells a separate commercial or academic licence for this repository. Commercial, enterprise and university needs are served by **[Fincept Terminal Enterprise](https://finceptterminal.ai/enterprise)**.

### Code signing policy

Free code signing provided by [SignPath.io](https://about.signpath.io), certificate by [SignPath Foundation](https://signpath.org), for Windows releases after 4.5.4. See the [code signing policy](docs/CODE_SIGNING_POLICY.md).

**Trademarks.** "Fincept", "Fincept Terminal" and the Fincept logo are trademarks of Fincept Corporation. Use in any forked, derivative, rebranded or commercial product requires prior written permission.

Bloomberg and Bloomberg Terminal are trademarks of Bloomberg Finance L.P. Fincept is not affiliated with Bloomberg.

Nothing in this software is investment advice. Security reports and questions: [support@finceptterminal.ai](mailto:support@finceptterminal.ai) · [Terms](https://finceptterminal.ai/terms) · [Privacy](https://finceptterminal.ai/privacy)

© 2025–2026 Fincept Corporation. All rights reserved.

---

<div align="center">
<a href="https://star-history.dera.page/#Fincept-Corporation/FinceptTerminal&Date">
 <picture>
   <source media="(prefers-color-scheme: dark)" srcset="https://star-history.dera.page/svg?repos=Fincept-Corporation/FinceptTerminal&type=Date&theme=dark" />
   <source media="(prefers-color-scheme: light)" srcset="https://star-history.dera.page/svg?repos=Fincept-Corporation/FinceptTerminal&type=Date" />
   <img alt="Star History Chart" src="https://star-history.dera.page/svg?repos=Fincept-Corporation/FinceptTerminal&type=Date" />
 </picture>
</a>
</div>
