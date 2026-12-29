# Fincept Terminal：彭博终端的免费开源替代品

**Fincept Terminal** 是一款免费开源的金融终端，支持 Windows、macOS 和 Linux。一个桌面应用就能完成股票分析、AI 研究、策略回测、模拟交易和实盘交易、期权定价、投资组合风险管理，还能查经济数据。

[**下载**](https://github.com/Fincept-Corporation/FinceptTerminal/releases/latest) · [安装指南](../guides/install-fincept-terminal-windows-mac-linux.md) · [Enterprise](https://finceptterminal.ai/enterprise) · [Discord](https://discord.gg/ae87a8ygbN) · [English](../../README.md)

![开源股票分析软件 Fincept Terminal 的仪表盘界面](../../images/Dashboard.png)

## 它能做什么

| 任务 | 包含功能 | 指南 |
|---|---|---|
| 股票分析 | 公司财务数据、DCF 估值、选股器、图表、新闻 | [Bloomberg Terminal alternative](../guides/bloomberg-terminal-alternative.md) |
| AI 股票分析 | 37 个 AI 智能体、对话、使用自己的大模型密钥或通过 Ollama 运行本地模型 | [AI stock analysis](../guides/ai-stock-analysis-agents.md) |
| 量化交易 | 无需写代码的策略生成器、扫描器、券商 API | [Algo trading software](../guides/algorithmic-trading-software-broker-api.md) |
| 回测与模拟交易 | 五个回测引擎、滚动前推检验、蒙特卡罗模拟、虚拟账户 | [Backtesting software](../guides/backtesting-paper-trading-software.md) |
| 期权与投资组合 | 期权定价、希腊字母、波动率曲面、VaR、组合优化 | [Options pricing and DCF](../guides/options-pricing-dcf-portfolio-optimization.md) |
| 加密货币 | 14 家交易所、订单簿、Polymarket 和 Kalshi | [Crypto trading terminal](../guides/crypto-trading-terminal-prediction-markets.md) |
| 行情与经济数据 | 204 个数据连接器，其中 145 个不需要 API 密钥 | [Stock data](../guides/free-stock-market-data-api-python.md) · [Economic data](../guides/free-economic-data-api-fred-imf-world-bank.md) |
| Claude Code、Codex、Cursor | 内置 MCP 服务器，运行在你自己的电脑上 | [MCP server](../guides/mcp-server-stock-market-data.md) |

<sub>以上指南均为英文。</sub>

## 用它研究 A股和港股

- 股票代码：上海加 `.SS`（如 `600519.SS`），深圳加 `.SZ`，香港加 `.HK`（如 `0700.HK`）。
- 内置 AkShare 和 BaoStock 脚本，可获取 A股、基金、期货和宏观数据。详见 [AkShare A股数据指南](../guides/china-a-share-data-akshare.md)。
- 目前没有接入任何 A股券商。研究、回测和模拟交易（用虚拟资金练习）可以正常使用。
- 在中国大陆可能无法访问 Yahoo Finance。

## 安装

| 系统 | 安装文件 |
|---|---|
| Windows 10 / 11（x64） | `.exe` |
| macOS（Apple 芯片） | `.dmg` |
| Ubuntu 22.04+、Debian 12+ | `.deb` |
| 其他 Linux 发行版 | Flatpak |

所有安装文件都在 [Releases 页面](https://github.com/Fincept-Corporation/FinceptTerminal/releases/latest)。首次启动时，注册一个免费的 Fincept 账号并登录，应用会自动安装它自带的 Python。开发者如需从源码构建，请看 [GETTING_STARTED.md](../GETTING_STARTED.md)。

## 开源版还是 Enterprise？

本仓库是免费的 AGPL-3.0 版本，适合学习、个人使用和学术研究，每月发布一次。[Fincept Terminal Enterprise](https://finceptterminal.ai/enterprise) 是面向机构和专业人士的私有版本，提供自有数据、AI 积分和优先支持。最新价格见[价格页面](https://finceptterminal.ai/pricing)。

## 常见问题

**Fincept Terminal 免费吗？**
免费。只有当你自己选择接入某些数据或 AI 服务时，才需要为这些服务付费。

**它是真正的彭博终端吗？**
不是。它是一个独立项目，没有彭博的数据，也没有彭博的聊天功能，但可以用来做研究、分析和交易。

**需要会编程吗？**
不需要。如果你会 Python，可以添加自己的脚本。

**它是开源量化交易平台吗？**
是开源的。它带有无需写代码的策略生成器和五个回测引擎，可以当作量化交易软件和股票回测工具使用，但没有接入 A股券商。

**能用它做 AI 炒股吗？**
它提供 37 个 AI 智能体和对话功能，帮你做分析，可用自己的大模型密钥或本地模型。它没有接入 A股券商，A股部分只能做研究、回测和模拟交易。

## 数据从哪里来

**Fincept 拥有的是本仓库的代码，而不是你用它查看的市场数据。** 终端是运行在你电脑上的软件，Fincept 不通过它提供、出售或转售任何交易所价格数据。

- **价格来自你自己的数据源。** 行情、图表、订单簿和期权链——无论是 NSE、BSE 还是其他任何交易所——都由终端在你的设备上，直接从你选择的来源获取：你的券商账户、交易所的公开数据源，或 Yahoo Finance 等提供商，使用的是你自己的登录信息或 API 密钥。
- **各来源的数据受其自身规则约束。** 交易所和券商通常只允许数据供你本人使用。公开展示或转给他人，通常需要获得交易所的许可（NSE 的数据需向 NSE Data & Analytics 申请）。Kite Connect 等券商 API 仅供个人使用。
- **Fincept 账户功能**——登录、使用 Fincept 额度的 AI，以及（如你开启）同步你自己的自选列表和投资组合——会使用 Fincept 的服务器。

## 许可证

**AGPL-3.0-or-later**，全文见 [LICENSE](https://github.com/Fincept-Corporation/FinceptTerminal/blob/main/LICENSE)。

个人使用、学习与学术研究免费。AGPL-3.0 是**强传染性许可证，而非宽松许可证**：如果你分发修改过的版本，或将其作为他人可访问的服务运行，就必须以相同许可证公开你的修改。对大多数法务团队而言，讨论到这一条就结束了 —— 这也是企业选择 **[Enterprise](https://finceptterminal.ai/enterprise)** 的原因：它是专有软件，没有任何 copyleft 义务需要处理。不涉及分发的个人使用则没有任何义务。

对于本仓库，Fincept 不再出售单独的商业或学术许可证。商业、企业与高校需求由 **[Fincept Terminal Enterprise](https://finceptterminal.ai/enterprise)** 提供。

**商标。** “Fincept”、“Fincept Terminal” 及 Fincept 标识均为 Fincept Corporation 的商标。在任何分叉、衍生、改名或商业产品中使用，均须事先获得书面许可。

<sub>Bloomberg 和 Bloomberg Terminal 是 Bloomberg Finance L.P. 的商标。Fincept 与 Bloomberg 无任何关联。本页内容不构成投资建议。 · 英文原版：[README.md](../../README.md)</sub>
