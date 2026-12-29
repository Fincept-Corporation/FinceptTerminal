# Fincept Terminal：彭博終端機的免費開源替代方案

**Fincept Terminal** 是一套免費開源的金融終端機，支援 Windows、macOS 和 Linux。一個桌面應用程式就能做股票分析、AI 研究、策略回測、模擬交易與實盤交易、選擇權定價、投資組合風險控管，也能查經濟數據。

[**下載**](https://github.com/Fincept-Corporation/FinceptTerminal/releases/latest) · [安裝指南](../guides/install-fincept-terminal-windows-mac-linux.md) · [Enterprise](https://finceptterminal.ai/enterprise) · [Discord](https://discord.gg/ae87a8ygbN) · [English](../../README.md)

![開源股票分析軟體 Fincept Terminal 的儀表板畫面](../../images/Dashboard.png)

## 可以用來做什麼

| 工作 | 包含功能 | 指南 |
|---|---|---|
| 股票分析 | 公司財報、DCF 估值、選股器、圖表、新聞 | [Bloomberg Terminal alternative](../guides/bloomberg-terminal-alternative.md) |
| AI 股票分析 | 37 個 AI 代理、對話功能、使用自己的 LLM 金鑰或透過 Ollama 執行本機模型 | [AI stock analysis](../guides/ai-stock-analysis-agents.md) |
| 程式交易 | 不用寫程式的策略產生器、掃描器、券商 API | [Algo trading software](../guides/algorithmic-trading-software-broker-api.md) |
| 回測與模擬交易 | 五種回測引擎、移動視窗驗證 (walk-forward)、蒙地卡羅模擬、虛擬帳戶 | [Backtesting software](../guides/backtesting-paper-trading-software.md) |
| 選擇權與投資組合 | 選擇權定價、Greeks、波動率曲面、VaR、投資組合最佳化 | [Options pricing and DCF](../guides/options-pricing-dcf-portfolio-optimization.md) |
| 加密貨幣 | 14 家交易所、委託簿、Polymarket 與 Kalshi | [Crypto trading terminal](../guides/crypto-trading-terminal-prediction-markets.md) |
| 行情與經濟數據 | 204 個資料連接器，其中 145 個不需 API 金鑰 | [Stock data](../guides/free-stock-market-data-api-python.md) · [Economic data](../guides/free-economic-data-api-fred-imf-world-bank.md) |
| Claude Code、Codex、Cursor | 內建 MCP 伺服器，在你自己的電腦上執行 | [MCP server](../guides/mcp-server-stock-market-data.md) |

<sub>以上指南皆為英文。</sub>

## 用來研究台股、港股和美股

- 台股代號加上 `.TW`（例如 `2330.TW`），港股加上 `.HK`（例如 `0700.HK`）。
- 台股資料 (TWSE/TPEX) 可參考[社群頁面](../../fincept-qt/docs/translations/README.zh-TW.md)。
- 目前沒有串接任何台灣券商。研究、回測和模擬交易（用虛擬資金練習）都可以使用。
- 美股下單可依你的帳戶，透過 Alpaca 或 Interactive Brokers 進行。它也可以當作美股分析工具使用。

## 安裝

| 系統 | 安裝檔 |
|---|---|
| Windows 10 / 11（x64） | `.exe` |
| macOS（Apple 晶片） | `.dmg` |
| Ubuntu 22.04+、Debian 12+ | `.deb` |
| 其他 Linux 發行版 | Flatpak |

所有安裝檔都在 [Releases 頁面](https://github.com/Fincept-Corporation/FinceptTerminal/releases/latest)。第一次啟動時，註冊免費的 Fincept 帳號並登入，程式會自動安裝自己的 Python。開發者若要從原始碼建置，請看 [GETTING_STARTED.md](../GETTING_STARTED.md)。

## 開源版還是 Enterprise？

本儲存庫是免費的 AGPL-3.0 版本，適合學習、個人使用和學術研究，每月發布一次。[Fincept Terminal Enterprise](https://finceptterminal.ai/enterprise) 是給公司和專業人士的私有版本，提供自有資料、AI 點數和優先支援。目前價格請見[價格頁面](https://finceptterminal.ai/pricing)。

## 常見問題

**Fincept Terminal 免費嗎？**
免費。只有在你自己選擇串接某些資料或 AI 服務時，才需要付那些服務的費用。

**這是真正的彭博終端機嗎？**
不是。這是獨立的專案，沒有彭博的資料，也沒有彭博的聊天功能，但可以做研究、分析和交易。

**需要會寫程式嗎？**
不需要。如果你會 Python，可以加入自己的腳本。

**可以用 AI 選股嗎？**
你可以用選股器篩選股票，再請 AI 代理協助分析，使用自己的 LLM 金鑰或本機模型都行。分析結果不是投資建議。

**它是量化交易平台嗎？**
它有不用寫程式的策略產生器、五種回測引擎和虛擬帳戶。想找程式交易軟體或回測軟體的人可以試試，但目前沒有串接台灣券商。

## 資料從哪裡來

**Fincept 擁有的是本儲存庫的程式碼，而不是你用它查看的市場資料。** 終端機是在你電腦上執行的軟體，Fincept 不透過它提供、販售或轉售任何交易所價格資料。

- **價格來自你自己的資料來源。** 報價、圖表、委託簿與選擇權鏈——無論是 NSE、BSE 或其他任何交易所——都由終端機在你的裝置上，直接從你選擇的來源取得：你的券商帳戶、交易所的公開資料來源，或 Yahoo Finance 等供應商，使用的是你自己的登入資訊或 API 金鑰。
- **各來源的資料受其自身規則約束。** 交易所與券商通常只允許資料供你本人使用。公開展示或轉給他人，通常需要取得交易所的授權（NSE 的資料需向 NSE Data & Analytics 申請）。Kite Connect 等券商 API 僅供個人使用。
- **Fincept 帳戶功能**——登入、使用 Fincept 點數的 AI，以及（若你開啟）同步你自己的自選清單與投資組合——會使用 Fincept 的伺服器。

## 授權條款

**AGPL-3.0-or-later**，全文見 [LICENSE](https://github.com/Fincept-Corporation/FinceptTerminal/blob/main/LICENSE)。

個人使用、學習與學術研究免費。AGPL-3.0 是**強傳染性授權，而非寬鬆授權**：若你散布修改過的版本，或將其作為他人可存取的服務執行，就必須以相同授權公開你的修改。對多數法務團隊而言，討論到這一條就結束了 —— 這也是企業選擇 **[Enterprise](https://finceptterminal.ai/enterprise)** 的原因：它是專有軟體，沒有任何 copyleft 義務需要處理。不涉及散布的個人使用則沒有任何義務。

對於本儲存庫，Fincept 不再販售單獨的商業或學術授權。商業、企業與大專院校需求由 **[Fincept Terminal Enterprise](https://finceptterminal.ai/enterprise)** 提供。

**商標。** 「Fincept」、「Fincept Terminal」及 Fincept 標誌均為 Fincept Corporation 的商標。在任何分支、衍生、改名或商業產品中使用，皆須事先取得書面許可。

<sub>Bloomberg 和 Bloomberg Terminal 是 Bloomberg Finance L.P. 的商標。Fincept 與 Bloomberg 沒有任何關係。本頁內容不構成投資建議。 · 英文原版：[README.md](../../README.md)</sub>
